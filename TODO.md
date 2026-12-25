# TODO

What is open. Finished work is not kept here: `CHANGELOG.md` has the prose and git has the
history. The `R<n>` identifiers come from full reviews of the language surface -- R1-R47 from
2026-09-17, R48-R85 from 2026-09-21 -- and are stable, so they can be referred to while working
through them.

## Language design

- [ ] **Sum types / tagged unions.** `enum` gives bare ints and `struct` gives records, but there
      is no "one of these". That absence is why `Ok`/`Err` share their values with `false`/`true`
      and why `null` is `0` — four spellings each of 0 and 1 — and a `Result<T, E>`-shaped
      variant type would let much of that be deleted rather than maintained. A draft is in
      `design/sum-types.md`.
      **Both arguments filed for it have since been withdrawn, each by an implementation that
      turned out not to need the feature.** The first was `stdlib/json`, which had no `parse` at
      all: it has one as of 2026-09-19. A JSON value is a tagged union in the abstract, but a
      `struct Value { kind:i64 … }` with a payload field per kind is what every C and Go parser
      writes, it costs 88 bytes a node, and the `kind` tag is checked in exactly the places a
      `match` would have been. The `(value, found)` pair *was* the real cost, and it was paid off
      without the feature: the accessors are fallible (`as_int!`, `get!`) and report `ErrType`,
      `ErrKey`, `ErrIndex`, so nothing on a `Value` returns a bare flag beside its value. (The
      flat accessors that scan the text, `json::get_int` and its siblings, still do.)
      The second was the error channel — R24, closed 2026-09-20, see the `error` entry in
      `CHANGELOG.md` — which `stdlib/error` answered the same way and in forty lines of Quadrate:
      the control flow already exists and is enforced, and what was missing was a payload type,
      which a refcounted struct already is.
      So what is left is the spelling of 0 and 1, not a blocked use case.
      Deliberately **not** adding: interfaces/traits (generics see 5 uses, not under strain),
      slices/iterators (`len`/`nth`/`append`/`set` over `[]T` is the right level),
      `comptime`/const-generics. Labeled `break` will bite eventually with nested `for`, but not yet.
      **Open question**: twice the concrete case dissolved on contact with a real implementation,
      and both times what replaced it was a struct with a tag field. What would a third candidate
      have to look like to survive that — and if none presents itself, is this an item or a
      preference?

- [ ] **R55 -- the stack model is not carrying its weight.** Counted over `examples/` and
      `stdlib/` (`cmd/` has no `.qd` files), comments and strings left out: 2300 `->` bindings
      against 894 uses of every stack-shuffling word combined (`drop` 256, `dup` 228, `swap` 174,
      `over` 60, `rot` 38, `nip` 37, `dup2` 29, `pick` 28, `drop2` 23, `rrot` 13, `tuck` 8). That
      is under three to one, where it was nearly twenty to one when this was filed, but named
      locals still outnumber the stack words. It is worth deciding about deliberately, because
      the stack is what forced the old `while` design (R54, now `while`/`until` inside `loop`)
      and the branch depth-matching rules of §6.1.1. Either the stack words get good enough that
      locals become the exception, or the costs of pretending get paid down.
      **Decided for the stack, 2026-11-01:** stack variables, `fn { }`, builtin combinators,
      and inputs on the stack by default with `def` to bind them (`design/def.md`). What
      is left is the code: the migration kept every binding function binding, so about 1,600
      said `def`, and 302 still do. `quadlint`'s `needless-binding` rule finds no more that are
      plainly a `fn`; which of the rest read better as stack code is a per-function judgement,
      best made module by module.

- [ ] **R58 -- still four spellings of 0 and of 1.** `Ok` no longer means two things: it is
      the status `0` everywhere, as a value and as a case label, since a fallible call's status
      became the error code. What is left is the overlap of the predefined constants:

          Ok false ==    // 1
          Ok null ==     // 1
          Err true ==    // 1

      `null == false == Ok == 0` keeps `p null ==` and `p false ==` indistinguishable, so a null
      check and a boolean test are the same program, and `Ok false ==` reads as nonsense while
      being true. One trap is closed: an `if` straight after a fallible call, which would read
      the status `Ok` as false, is a compile error that asks for `ok` or `fail` first. This is
      the concrete surface of the sum-type item above.

- [ ] **R60 -- `<` carries four jobs and explicit generic instantiation misparses into one of
      them.** Comparison, generic parameter lists, `cast<T>`/`sizeof<T>`, and the `<<`/`>>`
      field operators. The bill is paid twice: the shifts had to become the words `bits::shl`
      and `bits::shr` because `<<`/`>>` were spent on field access, and a call cannot name its
      type arguments:

          def id<T>(x:T -- y:T) { x }
          5 id<i64>
          // Undefined identifier 'i64'; did you mean 'id'?
          // Type error in '<': Stack underflow (requires 2 values)

      It parses as `id` `<` `i64` `>`. Struct construction supports `Box<i64> { ... }` and
      function calls do not, and neither error says so.

- [ ] **R61 -- `--` is both the signature separator and decrement.** `fn f(a:i64--b:i64)`
      compiles, `x--` decrements, and the two readings are distinguished only by whether the
      parser is inside a signature. With the sign that belongs to a numeric literal (§2.4),
      this makes `-` the most context-dependent character in the grammar.

- [ ] **R62 -- `*T` means "nullable T", not "pointer to T", and is named as the latter.**

          struct N { v:i64 next:N  }   // N { next = null } -> expects N, got ptr
          struct N { v:i64 next:*N }   // accepted

      Structs are already references (§3.2.1), so `*` adds nothing pointer-shaped; what it
      actually does is admit `null`. §3.6.2 now says a `*T` field holds a `T` or `null`, but
      §5.6 still calls it "Pointer type", and the difference from a bare `N` is not stated:
      §3.2.1 says `null` is accepted where either is declared, which is true of a parameter
      `n:N` and not of a field. `*T` is a field type only, so a parameter cannot say which it
      wants. Either rename it to what it does or drop it and make nullability explicit some
      other way.

- [ ] **R64 -- string interpolation takes a name and nothing else.** A hole holds an identifier
      or a module-qualified one, as §2.3.4 and Appendix A now say:

          $"result={X + Y}"   // Undefined identifier 'X + Y'
          $"result={P <<v}"   // Undefined identifier 'P <<v'
          $"{{literal}}"      // Undefined identifier '{literal'

      No field access, no arithmetic, no call with arguments -- and no escape for a literal `{`
      in a `$"..."` string: `{{` opens a hole and `\{` keeps its backslash, so a brace has to
      come in through a local holding `"{"`. Whether the holes should take expressions is open;
      the escape gap needs closing either way.

- [ ] **R65 -- four mutation conventions, one per container operation.** `>>field` returns the
      receiver; `append` returns the array; `set` returns nothing; `sort::ints` mutates in place
      and returns nothing; `Vec::push!` writes through the receiver and returns it. Every one
      needs a different call-site shape, and none of the differences carries meaning.

- [ ] **R66 -- `->` both declares and assigns, and an unused local is silent.**

          0 -> counter
          5 -> countr     // typo: silently a new local, no warning
          counter print nl

      compiles clean. An unused *parameter* is a warning (`Unused parameter 'y'`), so the two
      halves of the same idea are policed differently. A rebind that does not match an existing
      local is the single most likely typo in the language and nothing reports it.

## Correctness and safety

Found 2026-09-21. Each of these was reproduced against `quad 0.5.0`; the programs are short
enough to be inlined here.

- [ ] **R50 -- bad indexing and integer division by zero cannot be caught.** `A 9 nth`, `set`
      with a bad index and `10 Z /` (`0 -> Z`) all abort with a clear message and a stack trace,
      and `10 0 /` is a compile error, but `panic` is the only failure a program can catch. The
      aborts are not routed through the error channel that `ok`/`fail`/`switch`/`!`/`?` read,
      even inside a fallible function, so the index or divisor check has to be written by hand
      beforehand. Float division by zero is meanwhile defined as `inf` (§12.1), so the same
      operator has a fatal case and a total case depending on operand type.

- [ ] **R51 -- a receiver method can shadow a builtin instruction, including `drop`.**

          struct A { v:i64 }
          fn (a:A) drop( -- ) { "not dropped" print nl }
          fn main() { A { v = 1 } -> a  a drop  "end" print nl }

      prints `not dropped` and leaks the reference. The same works for `dup`, `print` and
      `len`. Core stack words dispatching on the type of the top of stack means a library can
      silently break memory management for its callers by defining a method with an unlucky
      name. Method names are also in a single global namespace -- `v length` needs no module
      qualifier -- so there is nothing scoping the collision either.

## Standard library

- [ ] **R67 -- two array types with incompatible APIs.** Built-in `[]T` gives
      `append`/`nth`/`len`, automatic lifetime, non-fallible, an uncatchable abort when out of
      bounds (R50). `ct::Vec<T>` gives `push!`/`get!`/`length`, manual `release`, fallible, a
      catchable `panic` when out of bounds. Neither is a superset. A reader has to know
      which one they hold before they can read any line that touches it.

- [ ] **R68 -- "length" is spelled two ways.** Builtin `len` for arrays and strings, and a
      `length` method on `Vec`, `Map` and the other `ct` containers. Related to the array item
      above, which is the same seam from the other side.

- [ ] **R69 -- `sort` is monomorphic in a language that has generics.** `ints`, `ints_desc`,
      `floats`, `floats_desc`, `strings`, `strings_desc`, `is_sorted`, `is_sorted_floats`, and
      `by`/`is_sorted_by`/`lower_bound_by` all fixed to `[]i64` -- while the builtin
      combinators (`map`, `filter`, `fold`, `any`, `all`, `find`) take an array of any type.
      Also `sort::strings` reads as the `strings` module and `sort::min`/`max` shadow the reading
      of `math::min`/`max`.

- [ ] **R70 -- generic methods use their type parameter before declaring it.**

          pub def (v:Vec<T>) push<T>(elem:T -- v2:Vec<T>)!

      The receiver mentions `T` to the left of the `<T>` that introduces it. Nothing else in
      the grammar reads right-to-left like this.

- [ ] **R71 -- `ct::Vec` has no constructor and requires manual release.** Callers write
      `Vec<i64> { data = null len = 0 cap = 0 }` by hand and must remember `release`, in a
      language whose §11 promises automatic reference counting. A `Vec<T> new` plus a
      destructor would remove both. `release` is idempotent now, so releasing twice is a no-op
      rather than a double free, but nothing stops a caller forgetting it entirely.

## Specification

The spec is stamped **0.5.0**, the release it describes. What is left is where it still does
not describe it.

- [ ] **R75 -- `var` has no prose section anywhere.** §5 runs 5.1 through 5.9 with no entry for
      it; what there is comes as `var_decl` in Appendix A and asides in other sections (§2.3.3 on
      names, §3.1.1 and §3.6.2 on types, §3.5.1 on `null`, §7.7 on builtin names). Module-level
      mutable state in a language with threads needs initialisation order, visibility and
      thread-safety written down.

## Deferred

- [ ] Package registry — searchable index instead of raw Git URLs.
- [ ] (Stretch) Inline asm — `asm("lgdt (%rdi)")` style. Port I/O, `cli`, `sti` and `hlt` are
      words in the `sys` module now; anything else privileged (loading the GDT and IDT, interrupt
      entry) lives in a `.S` file called via FFI, which works fine. This is quality-of-life for
      short sequences, so kernel code can stay in `.qd`.
