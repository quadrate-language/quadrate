/**
 * @file test_strings.c
 * @brief Unit tests for the qdstrings string library
 */

#define _POSIX_C_SOURCE 200809L

#include <quadrate/rt/array.h>
#include <quadrate/rt/context.h>
#include <quadrate/rt/qd_string.h>
#include <quadrate/rt/runtime.h>
#include <quadrate/rt/stack.h>
#include <quadrate/strings/strings.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <unit-check/uc.h>

static qd_context* create_test_context(void) {
	return qd_create_context(256);
}

static void destroy_test_context(qd_context* ctx) {
	qd_free_context(ctx);
}

TEST(StrLenTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_len(ctx); // the builtin `len`, which replaced strings::len

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(QD_STACK_TYPE_INT, elem.type, "result should be int");
	ASSERT_EQ(5, (int)elem.value.i, "length should be 5");

	destroy_test_context(ctx);
}

TEST(StrLenEmptyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	qd_len(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "empty string length should be 0");

	destroy_test_context(ctx);
}

TEST(StrConcatTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, " world");
	usr_strings_concat(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(QD_STACK_TYPE_STR, elem.type, "result should be string");
	ASSERT_STR_EQ("hello world", qd_string_data(elem.value.s), "concat result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrConcatEmptyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "");
	usr_strings_concat(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello", qd_string_data(elem.value.s), "concat with empty");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrContainsTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "world");
	usr_strings_contains(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "should contain substring");

	destroy_test_context(ctx);
}

TEST(StrContainsNotFoundTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "xyz");
	usr_strings_contains(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "should not contain substring");

	destroy_test_context(ctx);
}

TEST(StrStartsWithTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "hello");
	usr_strings_starts_with(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "should start with prefix");

	destroy_test_context(ctx);
}

TEST(StrEndsWithTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "world");
	usr_strings_ends_with(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "should end with suffix");

	destroy_test_context(ctx);
}

TEST(StrUpperTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "Hello World");
	usr_strings_upper(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("HELLO WORLD", qd_string_data(elem.value.s), "uppercase result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrLowerTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "Hello World");
	usr_strings_lower(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello world", qd_string_data(elem.value.s), "lowercase result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrTrimTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "  hello world  ");
	usr_strings_trim(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello world", qd_string_data(elem.value.s), "trimmed result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrCompareEqualTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_s(ctx, "hello");
	usr_strings_compare(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "equal strings should return 0");

	destroy_test_context(ctx);
}

TEST(StrCompareLessTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "abc");
	qd_push_s(ctx, "abd");
	usr_strings_compare(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(-1, (int)elem.value.i, "less than should return -1");

	destroy_test_context(ctx);
}

TEST(StrCompareGreaterTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "abd");
	qd_push_s(ctx, "abc");
	usr_strings_compare(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "greater than should return 1");

	destroy_test_context(ctx);
}

TEST(StrSubstringTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_i(ctx, 6); // start
	qd_push_i(ctx, 5); // length
	usr_strings_substring(ctx);

	// Pop status code first
	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OK, (int)status_elem.value.i, "substring should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("world", qd_string_data(elem.value.s), "substring result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrCharAtTest) {
	qd_context* ctx = create_test_context();

	// Total, so it pushes the codepoint alone -- no status word above it.
	qd_push_s(ctx, "hello");
	qd_push_i(ctx, 1);
	usr_strings_char_at(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ('e', (int)elem.value.i, "char at index 1 should be 'e'");

	destroy_test_context(ctx);
}

TEST(StrCharAtOutOfBoundsTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_i(ctx, 99);
	usr_strings_char_at(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(STRINGS_NOT_A_CHAR, (int)elem.value.i, "past the end should be NotAChar");

	qd_push_s(ctx, "hello");
	qd_push_i(ctx, -1);
	usr_strings_char_at(ctx);

	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(STRINGS_NOT_A_CHAR, (int)elem.value.i, "a negative index should be NotAChar");

	destroy_test_context(ctx);
}

TEST(StrSubstringOutOfBoundsTest) {
	qd_context* ctx = create_test_context();

	// Returns its documented error rather than aborting, so the caller's switch can run.
	qd_push_s(ctx, "hi");
	qd_push_i(ctx, 99);
	qd_push_i(ctx, 1);
	usr_strings_substring(ctx);

	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OUT_OF_BOUNDS, (int)status_elem.value.i, "start past the end is an error");

	qd_push_s(ctx, "hi");
	qd_push_i(ctx, -1);
	qd_push_i(ctx, 1);
	usr_strings_substring(ctx);

	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OUT_OF_BOUNDS, (int)status_elem.value.i, "a negative start is an error");

	destroy_test_context(ctx);
}

TEST(StrSplitEmptyDelimiterTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "a,b");
	qd_push_s(ctx, "");
	usr_strings_split(ctx);

	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_INVALID_ARG, (int)status_elem.value.i, "an empty delimiter is an error");

	destroy_test_context(ctx);
}

TEST(StrIndexOfTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "world");
	usr_strings_index_of(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(6, (int)elem.value.i, "index of 'world' should be 6");

	destroy_test_context(ctx);
}

TEST(StrIndexOfNotFoundTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "xyz");
	usr_strings_index_of(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(-1, (int)elem.value.i, "not found should return -1");

	destroy_test_context(ctx);
}

TEST(StrFromCharTest) {
	qd_context* ctx = create_test_context();

	qd_push_i(ctx, 'A');
	usr_strings_from_char(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("A", qd_string_data(elem.value.s), "should create 'A' string");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrReplaceTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "world");
	qd_push_s(ctx, "universe");
	usr_strings_replace(ctx);

	// Pop status code first
	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OK, (int)status_elem.value.i, "replace should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello universe", qd_string_data(elem.value.s), "replace result");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrSplitTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "a,b,c");
	qd_push_s(ctx, ",");
	usr_strings_split(ctx);

	// Pop status code first
	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OK, (int)status_elem.value.i, "split should succeed");

	// The array alone: it carries its own length, so nothing is pushed beside it.
	qd_stack_element_t ptr_elem;
	qd_stack_pop(ctx->st, &ptr_elem);
	ASSERT_EQ(QD_STACK_TYPE_PTR, ptr_elem.type, "result should be ptr");
	ASSERT_EQ(0, (int)ctx->st->size, "split pushes the array and nothing beside it");

	// split returns a real Quadrate array now, so the elements are readable and
	// releasing the array releases them.
	qd_array_t* parts = (qd_array_t*)ptr_elem.value.p;
	ASSERT_EQ(1, qd_array_is_valid(parts), "split result should be a valid array");
	ASSERT_EQ(3, (int)qd_array_length(parts), "should have 3 parts");
	qd_string_t** elems = (qd_string_t**)parts->data.p;
	ASSERT_STR_EQ("a", qd_string_data(elems[0]), "first part");
	ASSERT_STR_EQ("b", qd_string_data(elems[1]), "second part");
	ASSERT_STR_EQ("c", qd_string_data(elems[2]), "third part");
	qd_array_release(parts);

	destroy_test_context(ctx);
}

TEST(StrJoinTest) {
	qd_context* ctx = create_test_context();

	// join takes the same array shape strings::split produces. This test used to
	// build a char** -- the shape join *used* to expect -- while split produced
	// qd_string_t**; each test exercised one half of an incompatible pair, which
	// is why neither caught that split|join returned garbage.
	qd_array_t* parts = qd_array_create(3, QD_ARRAY_TYPE_STR);
	parts->data.p[0] = qd_string_create("a");
	parts->data.p[1] = qd_string_create("b");
	parts->data.p[2] = qd_string_create("c");
	parts->length = 3;

	// The stack is handed a reference of its own, which join gives back
	qd_array_retain(parts);
	qd_push_array(ctx, parts);
	qd_push_s(ctx, ",");
	usr_strings_join(ctx);

	// Pop status code first
	qd_stack_element_t status_elem;
	qd_stack_pop(ctx->st, &status_elem);
	ASSERT_EQ(STRINGS_ERR_OK, (int)status_elem.value.i, "join should succeed");

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("a,b,c", qd_string_data(elem.value.s), "join result");

	qd_string_release(elem.value.s);
	qd_array_release(parts);

	destroy_test_context(ctx);
}

/* Forward declarations for functions not yet in the public header */
int usr_strings_is_empty(qd_context* ctx);
int usr_strings_is_blank(qd_context* ctx);
int usr_strings_equals_ignore_case(qd_context* ctx);
int usr_strings_pad_left(qd_context* ctx);
int usr_strings_pad_right(qd_context* ctx);
int usr_strings_center(qd_context* ctx);
int usr_strings_capitalize(qd_context* ctx);
int usr_strings_title(qd_context* ctx);
int usr_strings_trim_prefix(qd_context* ctx);
int usr_strings_trim_suffix(qd_context* ctx);
int usr_strings_split_n(qd_context* ctx);
int usr_strings_replace_first(qd_context* ctx);
int usr_strings_insert(qd_context* ctx);
int usr_strings_remove_range(qd_context* ctx);
int usr_strings_truncate(qd_context* ctx);int usr_strings_is_numeric(qd_context* ctx);
int usr_strings_is_alpha(qd_context* ctx);
int usr_strings_is_alphanumeric(qd_context* ctx);
int usr_strings_is_ascii(qd_context* ctx);
int usr_strings_is_lowercase(qd_context* ctx);
int usr_strings_is_uppercase(qd_context* ctx);
int usr_strings_char_count(qd_context* ctx);
int usr_strings_slice(qd_context* ctx);

/* ---------- repeat ---------- */

TEST(StrRepeatTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "ab");
	qd_push_i(ctx, 3);
	usr_strings_repeat(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("ababab", qd_string_data(elem.value.s), "repeat 'ab' 3 times");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrRepeatZeroTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "x");
	qd_push_i(ctx, 0);
	usr_strings_repeat(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("", qd_string_data(elem.value.s), "repeat 'x' 0 times");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- reverse ---------- */

TEST(StrReverseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	usr_strings_reverse(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("olleh", qd_string_data(elem.value.s), "reverse 'hello'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrReverseEmptyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	usr_strings_reverse(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("", qd_string_data(elem.value.s), "reverse empty string");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

TEST(StrReverseSingleCharTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "a");
	usr_strings_reverse(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("a", qd_string_data(elem.value.s), "reverse single char");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- trim_left ---------- */

TEST(StrTrimLeftTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "  hello  ");
	usr_strings_trim_left(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello  ", qd_string_data(elem.value.s), "trim_left '  hello  '");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- trim_right ---------- */

TEST(StrTrimRightTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "  hello  ");
	usr_strings_trim_right(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("  hello", qd_string_data(elem.value.s), "trim_right '  hello  '");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- count ---------- */

TEST(StrCountTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello hello hello");
	qd_push_s(ctx, "hello");
	usr_strings_count(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(3, (int)elem.value.i, "count 'hello' in 'hello hello hello'");

	destroy_test_context(ctx);
}

TEST(StrCountNonOverlappingTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "aaa");
	qd_push_s(ctx, "aa");
	usr_strings_count(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "non-overlapping count 'aa' in 'aaa'");

	destroy_test_context(ctx);
}

/* ---------- last_index_of ---------- */

TEST(StrLastIndexOfTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world hello");
	qd_push_s(ctx, "hello");
	usr_strings_last_index_of(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(12, (int)elem.value.i, "last_index_of 'hello'");

	destroy_test_context(ctx);
}

TEST(StrLastIndexOfNotFoundTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "xyz");
	usr_strings_last_index_of(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(-1, (int)elem.value.i, "last_index_of not found");

	destroy_test_context(ctx);
}

TEST(StrLastIndexOfOverlappingTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "aaa");
	qd_push_s(ctx, "aa");
	usr_strings_last_index_of(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "last_index_of 'aa' in 'aaa'");

	destroy_test_context(ctx);
}

/* ---------- truncate ---------- */

TEST(StrTruncateSuffixDoesNotFitTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	qd_push_i(ctx, 3);
	qd_push_s(ctx, "...");
	usr_strings_truncate(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hel", qd_string_data(elem.value.s), "truncate leaves out a suffix that does not fit");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- index_of_from ---------- */

TEST(StrIndexOfFromTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello hello");
	qd_push_s(ctx, "hello");
	qd_push_i(ctx, 1);
	usr_strings_index_of_from(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(6, (int)elem.value.i, "index_of_from 'hello' starting at 1");

	destroy_test_context(ctx);
}

/* ---------- is_empty ---------- */

TEST(StrIsEmptyTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	usr_strings_is_empty(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_empty on empty string");

	destroy_test_context(ctx);
}

TEST(StrIsEmptyFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "a");
	usr_strings_is_empty(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_empty on non-empty string");

	destroy_test_context(ctx);
}

/* ---------- is_blank ---------- */

TEST(StrIsBlankWhitespaceTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "  ");
	usr_strings_is_blank(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_blank on whitespace");

	destroy_test_context(ctx);
}

TEST(StrIsBlankEmptyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	usr_strings_is_blank(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_blank on empty string");

	destroy_test_context(ctx);
}

TEST(StrIsBlankFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "a");
	usr_strings_is_blank(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_blank on non-blank string");

	destroy_test_context(ctx);
}

TEST(StrIsBlankUnicodeSpacesTest) {
	qd_context* ctx = create_test_context();

	/* Two no-break spaces (U+00A0) around an ASCII one. Stepping a byte at a time decoded
	 * the second byte of the first on its own, which is not a space. */
	qd_push_s(ctx, "\xc2\xa0 \xc2\xa0");
	usr_strings_is_blank(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_blank on no-break spaces");

	destroy_test_context(ctx);
}

/* ---------- split_n ---------- */

TEST(StrSplitNEmptyDelimiterTest) {
	qd_context* ctx = create_test_context();

	/* The whole string as the one part, then the status: nothing else. A stray count used to
	 * sit between them. */
	qd_push_s(ctx, "a,b");
	qd_push_s(ctx, "");
	qd_push_i(ctx, 2);
	usr_strings_split_n(ctx);

	ASSERT_EQ(2, (int)qd_stack_size(ctx->st), "the parts and the status");
	qd_stack_element_t status, parts;
	qd_stack_pop(ctx->st, &status);
	qd_stack_pop(ctx->st, &parts);
	ASSERT_EQ(QD_STACK_TYPE_INT, status.type, "status on top");
	ASSERT_EQ(QD_STACK_TYPE_PTR, parts.type, "the parts below it");
	ASSERT_EQ(1, (int)qd_array_length((qd_array_t*)parts.value.p), "one part");

	qd_array_release((qd_array_t*)parts.value.p);
	destroy_test_context(ctx);
}

/* ---------- equals_ignore_case ---------- */

TEST(StrEqualsIgnoreCaseTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "Hello");
	qd_push_s(ctx, "hello");
	usr_strings_equals_ignore_case(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "equals_ignore_case 'Hello' vs 'hello'");

	destroy_test_context(ctx);
}

TEST(StrEqualsIgnoreCaseFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "abc");
	qd_push_s(ctx, "def");
	usr_strings_equals_ignore_case(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "equals_ignore_case 'abc' vs 'def'");

	destroy_test_context(ctx);
}

/* ---------- pad_left ---------- */

TEST(StrPadLeftTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hi");
	qd_push_i(ctx, 5);
	qd_push_s(ctx, "0");
	usr_strings_pad_left(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("000hi", qd_string_data(elem.value.s), "pad_left 'hi' to 5 with '0'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- pad_right ---------- */

TEST(StrPadRightTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hi");
	qd_push_i(ctx, 5);
	qd_push_s(ctx, ".");
	usr_strings_pad_right(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hi...", qd_string_data(elem.value.s), "pad_right 'hi' to 5 with '.'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- center ---------- */

TEST(StrCenterTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hi");
	qd_push_i(ctx, 6);
	qd_push_s(ctx, "-");
	usr_strings_center(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("--hi--", qd_string_data(elem.value.s), "center 'hi' to 6 with '-'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- pad overflow ---------- */

// A width whose padding does not fit in size_t raises rather than allocating a wrapped size
static void pad_expect_overflow(int (*pad)(qd_context*), const char* op) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hi");
	qd_push_i(ctx, INT64_MAX);
	qd_push_s(ctx, "\xF0\x9F\x98\x80"); // four bytes
	if (setjmp(*qd_recovery_buf(ctx)) == 0) {
		qd_recovery_arm(ctx);
		pad(ctx);
		qd_recovery_disarm(ctx);
		ASSERT(0, "an overflowing width raises");
	} else {
		ASSERT(strstr(qd_error_message(ctx), "Result size overflow") != NULL, "it says why");
		ASSERT(strstr(qd_error_message(ctx), op) != NULL, op);
	}

	destroy_test_context(ctx);
}

TEST(StrPadOverflowTest) {
	pad_expect_overflow(usr_strings_pad_left, "strings::pad_left");
	pad_expect_overflow(usr_strings_pad_right, "strings::pad_right");
	pad_expect_overflow(usr_strings_center, "strings::center");
}

/* ---------- capitalize ---------- */

TEST(StrCapitalizeTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	usr_strings_capitalize(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("Hello world", qd_string_data(elem.value.s), "capitalize 'hello world'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- title ---------- */

TEST(StrTitleTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	usr_strings_title(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("Hello World", qd_string_data(elem.value.s), "title 'hello world'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- trim_prefix ---------- */

TEST(StrTrimPrefixTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, "hello ");
	usr_strings_trim_prefix(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("world", qd_string_data(elem.value.s), "trim_prefix 'hello ' from 'hello world'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- trim_suffix ---------- */

TEST(StrTrimSuffixTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_s(ctx, " world");
	usr_strings_trim_suffix(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello", qd_string_data(elem.value.s), "trim_suffix ' world' from 'hello world'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- replace_first ---------- */

TEST(StrReplaceFirstTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "aaa");
	qd_push_s(ctx, "a");
	qd_push_s(ctx, "b");
	usr_strings_replace_first(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("baa", qd_string_data(elem.value.s), "replace_first 'a' with 'b' in 'aaa'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- insert ---------- */

TEST(StrInsertTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "helo");
	qd_push_i(ctx, 3);
	qd_push_s(ctx, "l");
	usr_strings_insert(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello", qd_string_data(elem.value.s), "insert 'l' at pos 3 in 'helo'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- remove_range ---------- */

TEST(StrRemoveRangeTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_i(ctx, 5);
	qd_push_i(ctx, 6);
	usr_strings_remove_range(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello", qd_string_data(elem.value.s), "remove_range from 5 len 6");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

/* ---------- is_numeric ---------- */

TEST(StrIsNumericTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "12345");
	usr_strings_is_numeric(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_numeric '12345'");

	destroy_test_context(ctx);
}

TEST(StrIsNumericFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "12a45");
	usr_strings_is_numeric(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_numeric '12a45'");

	destroy_test_context(ctx);
}

TEST(StrIsNumericEmptyTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "");
	usr_strings_is_numeric(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_numeric empty string");

	destroy_test_context(ctx);
}

/* ---------- is_alpha ---------- */

TEST(StrIsAlphaTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	usr_strings_is_alpha(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_alpha 'hello'");

	destroy_test_context(ctx);
}

TEST(StrIsAlphaFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello1");
	usr_strings_is_alpha(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_alpha 'hello1'");

	destroy_test_context(ctx);
}

/* ---------- is_alphanumeric ---------- */

TEST(StrIsAlphanumericTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello123");
	usr_strings_is_alphanumeric(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_alphanumeric 'hello123'");

	destroy_test_context(ctx);
}

TEST(StrIsAlphanumericFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello!");
	usr_strings_is_alphanumeric(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_alphanumeric 'hello!'");

	destroy_test_context(ctx);
}

/* ---------- is_ascii ---------- */

TEST(StrIsAsciiTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	usr_strings_is_ascii(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_ascii 'hello'");

	destroy_test_context(ctx);
}

/* ---------- is_lowercase ---------- */

TEST(StrIsLowercaseTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	usr_strings_is_lowercase(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_lowercase 'hello'");

	destroy_test_context(ctx);
}

TEST(StrIsLowercaseFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "Hello");
	usr_strings_is_lowercase(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_lowercase 'Hello'");

	destroy_test_context(ctx);
}

/* ---------- is_uppercase ---------- */

TEST(StrIsUppercaseTrueTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "HELLO");
	usr_strings_is_uppercase(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(1, (int)elem.value.i, "is_uppercase 'HELLO'");

	destroy_test_context(ctx);
}

TEST(StrIsUppercaseFalseTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "Hello");
	usr_strings_is_uppercase(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(0, (int)elem.value.i, "is_uppercase 'Hello'");

	destroy_test_context(ctx);
}

/* ---------- byte_len ---------- */

TEST(StrByteLenTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello");
	usr_strings_byte_len(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(5, (int)elem.value.i, "byte_len 'hello'");

	/* len counts characters, byte_len counts the encoding: the two part company here. */
	qd_push_s(ctx, "h\xc3\xa9llo");
	usr_strings_byte_len(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(6, (int)elem.value.i, "byte_len 'hello' with an e-acute");

	qd_push_s(ctx, "h\xc3\xa9llo");
	qd_len(ctx);
	qd_stack_pop(ctx->st, &elem);
	ASSERT_EQ(5, (int)elem.value.i, "len of the same string");

	destroy_test_context(ctx);
}

/* ---------- slice ---------- */

TEST(StrSliceTest) {
	qd_context* ctx = create_test_context();

	qd_push_s(ctx, "hello world");
	qd_push_i(ctx, 0);
	qd_push_i(ctx, 5);
	usr_strings_slice(ctx);

	qd_stack_element_t elem;
	qd_stack_pop(ctx->st, &elem);
	ASSERT_STR_EQ("hello", qd_string_data(elem.value.s), "slice 0..5 of 'hello world'");

	qd_string_release(elem.value.s);
	destroy_test_context(ctx);
}

int main(void) {
	return UC_PrintResults();
}
