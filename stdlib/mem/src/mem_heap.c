// mem_heap.c — heap-using mem functions: alloc, realloc, alloc_aligned,
// free (it's also a heap fn — it's the partner to alloc), to_string,
// from_string, hash_string. These are physically separate from mem.c so the
// freestanding build can omit them entirely. Linking this file into a
// freestanding binary would drag in malloc/realloc/aligned_alloc/free
// from libc, which is exactly what we want to avoid.

#define _POSIX_C_SOURCE 200809L
#include <quadrate/mem/mem.h>
#include <quadrate/rt/array.h>
#include <quadrate/rt/qd_struct.h>
#include <quadrate/rt/runtime.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MEM_ERR_OK 1
#define MEM_ERR_ALLOC 2
#define MEM_ERR_INVALID_ARG 3

// What malloc gave is raw memory, which the slot says so retains and releases skip it
static int push_ok(qd_context* ctx, void* address) {
	qd_push_p(ctx, address);
	return qd_push_i(ctx, MEM_ERR_OK);
}

// Stack signature: ( bytes:i64 -- address:ptr )!
int usr_mem_alloc(qd_context* ctx) {
	int64_t bytes;
	qd_args(ctx, "mem::alloc", "i", &bytes);
	if (bytes < 0) {
		return qd_fail(ctx, MEM_ERR_INVALID_ARG, "mem::alloc: negative byte count");
	}
	void* ptr = malloc((size_t)bytes);
	if (ptr == NULL && bytes > 0) {
		return qd_fail(ctx, MEM_ERR_ALLOC, "mem::alloc: out of memory");
	}
	return push_ok(ctx, ptr);
}

// Stack signature: ( address:ptr new_bytes:i64 -- new_address:ptr )!
int usr_mem_realloc(qd_context* ctx) {
	void* ptr;
	int64_t new_bytes;
	qd_args(ctx, "mem::realloc", "pi", &ptr, &new_bytes);
	if (new_bytes < 0) {
		return qd_fail(ctx, MEM_ERR_INVALID_ARG, "mem::realloc: negative byte count");
	}
	void* new_ptr = realloc(ptr, (size_t)new_bytes);
	if (new_ptr == NULL && new_bytes > 0) {
		return qd_fail(ctx, MEM_ERR_ALLOC, "mem::realloc: out of memory");
	}
	return push_ok(ctx, new_ptr);
}

// Stack signature: ( alignment:i64 bytes:i64 -- address:ptr )!
int usr_mem_alloc_aligned(qd_context* ctx) {
	int64_t alignment;
	int64_t bytes;
	qd_args(ctx, "mem::alloc_aligned", "ii", &alignment, &bytes);
	if (bytes < 0 || alignment < 1) {
		return qd_fail(ctx, MEM_ERR_INVALID_ARG, "mem::alloc_aligned: negative size or alignment below 1");
	}
	if ((alignment & (alignment - 1)) != 0) {
		return qd_fail(ctx, MEM_ERR_INVALID_ARG, "mem::alloc_aligned: alignment is not a power of two");
	}
	size_t align = (size_t)alignment;
	if (align < sizeof(void*)) {
		align = sizeof(void*);
	}
	// aligned_alloc wants a size that is a multiple of the alignment
	size_t size = (size_t)bytes;
	if (size % align != 0) {
		size = ((size / align) + 1) * align;
	}
	void* ptr = aligned_alloc(align, size);
	if (ptr == NULL && bytes > 0) {
		return qd_fail(ctx, MEM_ERR_ALLOC, "mem::alloc_aligned: out of memory");
	}
	return push_ok(ctx, ptr);
}

// Stack signature: ( buffer:ptr length:i64 -- text:str )
// All `length` bytes, a NUL among them included
int usr_mem_to_string(qd_context* ctx) {
	void* buffer;
	int64_t length;
	qd_args(ctx, "mem::to_string", "pi", &buffer, &length);
	if (buffer == NULL) {
		qd_fatal_raise(ctx, "mem::to_string", "Null pointer");
	}
	if (length < 0) {
		qd_fatal_raise(ctx, "mem::to_string", "Negative length");
	}
	return qd_push_s_len(ctx, (const char*)buffer, (size_t)length);
}

// Stack signature: ( text:str -- buffer:ptr length:i64 )
// All of the string, past a NUL byte too; the buffer is the caller's to mem::free
int usr_mem_from_string(qd_context* ctx) {
	qd_string_t* text;
	qd_args(ctx, "mem::from_string", "s", &text);
	const size_t length = qd_string_length(text);
	// One byte at least, so an empty string gets a buffer rather than a null that reads as failure
	void* buffer = malloc(length > 0 ? length : 1);
	if (!buffer) {
		qd_string_release(text);
		qd_fatal_raise(ctx, "mem::from_string", "Out of memory");
	}
	memcpy(buffer, qd_string_data(text), length);
	qd_string_release(text);
	qd_push_p(ctx, buffer);
	return qd_push_i(ctx, (int64_t)length);
}

// --- Keyed string hash ---
//
// SipHash-1-3 under a random key, for hash tables. Without a key anyone can work out strings that
// share a hash, and a table filled with those takes quadratic time.

// The key, drawn on first use. Zero is "not drawn yet".
static _Atomic uint64_t hash_key[2];

static uint64_t rotl64(uint64_t x, int n) {
	return (x << n) | (x >> (64 - n));
}

static uint64_t random_word(void) {
	uint64_t word = 0;
	FILE* f = fopen("/dev/urandom", "rb");
	if (f != NULL) {
		setvbuf(f, NULL, _IONBF, 0);
		const size_t got = fread(&word, 1, sizeof(word), f);
		fclose(f);
		if (got == sizeof(word)) {
			return word;
		}
	}
	// No entropy device, as in a bare chroot: the clock and where the program was loaded are
	// weaker, but a hash has no way to fail
	struct timespec now = {0, 0};
	clock_gettime(CLOCK_REALTIME, &now);
	word ^= ((uint64_t)now.tv_sec << 30) ^ (uint64_t)now.tv_nsec;
	word ^= rotl64((uint64_t)(uintptr_t)&word, 32) ^ (uint64_t)(uintptr_t)&hash_key;
	word = (word ^ (word >> 30)) * 0xbf58476d1ce4e5b9u;
	word = (word ^ (word >> 27)) * 0x94d049bb133111ebu;
	return word ^ (word >> 31);
}

// Threads that race to draw a word all end up with the one stored first
static uint64_t hash_key_word(int i) {
	uint64_t word = atomic_load_explicit(&hash_key[i], memory_order_relaxed);
	if (word == 0) {
		uint64_t drawn = random_word();
		if (drawn == 0) {
			drawn = 1;
		}
		if (atomic_compare_exchange_strong(&hash_key[i], &word, drawn)) {
			word = drawn;
		}
	}
	return word;
}

static void sip_round(uint64_t v[4]) {
	v[0] += v[1];
	v[1] = rotl64(v[1], 13) ^ v[0];
	v[0] = rotl64(v[0], 32);
	v[2] += v[3];
	v[3] = rotl64(v[3], 16) ^ v[2];
	v[0] += v[3];
	v[3] = rotl64(v[3], 21) ^ v[0];
	v[2] += v[1];
	v[1] = rotl64(v[1], 17) ^ v[2];
	v[2] = rotl64(v[2], 32);
}

uint64_t qd_mem_siphash13(const void* data, size_t length, uint64_t k0, uint64_t k1) {
	const unsigned char* p = data;
	uint64_t v[4] = {
			k0 ^ 0x736f6d6570736575u, k1 ^ 0x646f72616e646f6du, k0 ^ 0x6c7967656e657261u, k1 ^ 0x7465646279746573u};
	size_t left = length;
	for (; left >= 8; left -= 8, p += 8) {
		// Native byte order: the hash never leaves the process
		uint64_t word;
		memcpy(&word, p, 8);
		v[3] ^= word;
		sip_round(v);
		v[0] ^= word;
	}
	// The last bytes, with the length on top
	uint64_t last = (uint64_t)length << 56;
	for (size_t i = 0; i < left; i++) {
		last |= (uint64_t)p[i] << (8 * i);
	}
	v[3] ^= last;
	sip_round(v);
	v[0] ^= last;
	v[2] ^= 0xff;
	sip_round(v);
	sip_round(v);
	sip_round(v);
	return v[0] ^ v[1] ^ v[2] ^ v[3];
}

// Stack signature: ( text:str -- hash:i64 )
int usr_mem_hash_string(qd_context* ctx) {
	qd_string_t* text;
	qd_args(ctx, "mem::hash_string", "s", &text);
	const uint64_t hash =
			qd_mem_siphash13(qd_string_data(text), qd_string_length(text), hash_key_word(0), hash_key_word(1));
	qd_string_release(text);
	// Without the sign bit, so that `%` gives an index
	return qd_push_i(ctx, (int64_t)(hash >> 1));
}

// --- Tagged slots: storing a value of any type in raw memory ---
//
// set_i64 and its siblings each know what they are moving. A container written over a type
// parameter does not: `Vec<T>` has one body for every T, and no way to ask what T is, so it
// stored everything through set_i64 and read everything back through get_i64. That is why
// Vec<f64> and Vec<str> read back 0 and Vec<SomeStruct> crashed.
//
// A tagged slot carries the type with the value: eight bytes of payload and eight of tag, the
// same shape the compiler already gives a generic struct field. The slot owns a reference to
// what it holds -- set_any takes over the one the push handed it, get_any takes a fresh one for
// the stack, and clear_any gives the slot's back -- so a string or a struct in a container stays
// alive exactly as long as the container does.
//
// A zeroed slot reads as the integer 0, which is what a freshly allocated (and zeroed) region
// has to look like: it owns nothing, so releasing it does nothing.

//
// A d128 is sixteen bytes and does not fit the payload, so the slot holds it boxed: a
// pointer to a copy of its own, freed with the slot. It used to be copied in whole, its
// upper half over the tag, and read back as its coefficient: 1.25d came out as 125.

#define MEM_ANY_TAG_OFFSET 8
#define MEM_ANY_SIZE 16 // mem::AnySize

// The tag is the value's stack type, and for a pointer its kind in the byte above it. The kind
// used to be dropped, so every element a container read back was a pointer of unknown kind,
// and each copy and release of it asked the registries what it was.
#define MEM_ANY_TYPE(tag) ((tag) & 0xff)
#define MEM_ANY_KIND(tag) ((uint8_t)(((tag) >> 8) & 0xff))

static void mem_release_ptr(void* p, uint8_t kind) {
	switch (kind) {
	case QD_PTR_RAW:
		break;
	case QD_PTR_STRUCT:
		qd_struct_release(p);
		break;
	case QD_PTR_ARRAY:
		qd_array_release(p);
		break;
	default:
		break;
	}
}

static void mem_retain_ptr(void* p, uint8_t kind) {
	switch (kind) {
	case QD_PTR_RAW:
		break;
	case QD_PTR_STRUCT:
		qd_struct_retain(p);
		break;
	case QD_PTR_ARRAY:
		qd_array_retain(p);
		break;
	default:
		break;
	}
}

static char* slot_at(qd_context* ctx, const char* op, void* address, int64_t offset) {
	if (address == NULL) {
		qd_fatal_raise(ctx, op, "Null pointer");
	}
	return (char*)address + offset;
}

static void mem_release_slot(char* slot) {
	int64_t tag;
	memcpy(&tag, slot + MEM_ANY_TAG_OFFSET, sizeof(tag));
	void* held;
	memcpy(&held, slot, sizeof(held));
	if (held == NULL) {
		return;
	}
	const int64_t type = MEM_ANY_TYPE(tag);
	if (type == (int64_t)QD_STACK_TYPE_STR) {
		qd_string_release((qd_string_t*)held);
	} else if (type == (int64_t)QD_STACK_TYPE_PTR) {
		mem_release_ptr(held, MEM_ANY_KIND(tag));
	} else if (type == (int64_t)QD_STACK_TYPE_D128) {
		free(held);
	}
}

// Stack signature: ( value:any address:ptr offset:i64 -- )
int usr_mem_set_any(qd_context* ctx) {
	qd_stack_element_t value;
	void* address;
	int64_t offset;
	qd_args(ctx, "mem::set_any", "vpi", &value, &address, &offset);
	if (address == NULL) {
		if (value.type == QD_STACK_TYPE_STR) {
			qd_string_release(value.value.s);
		} else if (value.type == QD_STACK_TYPE_PTR) {
			mem_release_ptr(value.value.p, value.ptr_kind);
		}
		qd_fatal_raise(ctx, "mem::set_any", "Null pointer");
	}
	char* slot = (char*)address + offset;

	// The eight bytes the slot keeps: the value itself, or for a d128 its box
	uint64_t payload = 0;
	if (value.type == QD_STACK_TYPE_D128) {
		qd_d128_t* box = malloc(sizeof(qd_d128_t));
		if (!box) {
			qd_fatal_raise(ctx, "mem::set_any", "Out of memory");
		}
		*box = value.value.d;
		memcpy(&payload, &box, sizeof(box));
	} else {
		memcpy(&payload, &value.value, sizeof(payload));
	}

	mem_release_slot(slot);
	int64_t tag = (int64_t)value.type;
	if (value.type == QD_STACK_TYPE_PTR) {
		tag |= (int64_t)value.ptr_kind << 8;
	}
	memcpy(slot, &payload, sizeof(payload));
	memcpy(slot + MEM_ANY_TAG_OFFSET, &tag, sizeof(tag));
	return 0;
}

// Stack signature: ( address:ptr offset:i64 -- value:any )
int usr_mem_get_any(qd_context* ctx) {
	void* address;
	int64_t offset;
	qd_args(ctx, "mem::get_any", "pi", &address, &offset);
	const char* slot = slot_at(ctx, "mem::get_any", address, offset);
	int64_t tag;
	memcpy(&tag, slot + MEM_ANY_TAG_OFFSET, sizeof(tag));
	const uint8_t kind = MEM_ANY_KIND(tag);
	tag = MEM_ANY_TYPE(tag);

	if (tag == (int64_t)QD_STACK_TYPE_FLOAT) {
		double value;
		memcpy(&value, slot, sizeof(value));
		return qd_push_f(ctx, value);
	}
	if (tag == (int64_t)QD_STACK_TYPE_STR) {
		qd_string_t* value;
		memcpy(&value, slot, sizeof(value));
		return value ? qd_push_s_ref(ctx, value) : qd_push_s(ctx, ""); // the push retains
	}
	if (tag == (int64_t)QD_STACK_TYPE_PTR) {
		void* value;
		memcpy(&value, slot, sizeof(value));
		mem_retain_ptr(value, kind);
		return qd_push_ptr_kind(ctx, value, kind);
	}
	if (tag == (int64_t)QD_STACK_TYPE_D128) {
		const qd_d128_t* box;
		memcpy(&box, slot, sizeof(box));
		return qd_push_d(ctx, *box);
	}
	int64_t value;
	memcpy(&value, slot, sizeof(value));
	return qd_push_i(ctx, value);
}

// Stack signature: ( address:ptr offset:i64 -- )
// Release whatever the slot holds and zero it
int usr_mem_clear_any(qd_context* ctx) {
	void* address;
	int64_t offset;
	qd_args(ctx, "mem::clear_any", "pi", &address, &offset);
	char* slot = slot_at(ctx, "mem::clear_any", address, offset);
	mem_release_slot(slot);
	memset(slot, 0, 16);
	return 0;
}

// --- Counted slots: tagged slots that go with the last reference to them ---

/** Laid out as the Quadrate struct `Slots`: two fields, each on an 8-byte boundary */
typedef struct {
	_Alignas(8) void* base;
	_Alignas(8) int64_t count;
} mem_slots_t;

// Runs when the last reference goes, wherever that is: a struct field, a local, a stack slot
static void slots_destroy(void* data) {
	mem_slots_t* slots = data;
	char* base = slots->base;
	if (base == NULL) {
		return;
	}
	for (int64_t i = 0; i < slots->count; i++) {
		mem_release_slot(base + (i * MEM_ANY_SIZE));
	}
	free(base);
}

// Stack signature: ( count:i64 -- slots:Slots )!
int usr_mem_new_slots(qd_context* ctx) {
	int64_t count;
	qd_args(ctx, "mem::new_slots", "i", &count);
	if (count < 0 || count > INT64_MAX / MEM_ANY_SIZE) {
		return qd_fail(ctx, MEM_ERR_INVALID_ARG, "mem::new_slots: slot count out of range");
	}
	mem_slots_t* slots = qd_struct_alloc_typed(sizeof(mem_slots_t), slots_destroy, "mem::Slots");
	if (slots == NULL) {
		return qd_fail(ctx, MEM_ERR_ALLOC, "mem::new_slots: out of memory");
	}
	if (count > 0) {
		slots->base = calloc((size_t)count, MEM_ANY_SIZE);
		if (slots->base == NULL) {
			qd_struct_release(slots);
			return qd_fail(ctx, MEM_ERR_ALLOC, "mem::new_slots: out of memory");
		}
		slots->count = count;
	}
	qd_push_struct(ctx, slots);
	return qd_push_i(ctx, MEM_ERR_OK);
}

// Stack signature: ( slots:Slots -- shared:i64 )
int usr_mem_slots_shared(qd_context* ctx) {
	void* slots;
	qd_args(ctx, "mem::slots_shared", "p", &slots);
	if (slots == NULL) {
		return qd_push_i(ctx, 0);
	}
	// One reference is the argument's own, one is the place it was read from
	const size_t holders = atomic_load(&qd_struct_get_header(slots)->refcount);
	qd_struct_release(slots);
	return qd_push_i(ctx, holders > 2);
}
