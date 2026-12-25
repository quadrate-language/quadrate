# Bad indexing and integer division by zero: a fallible form beside the abort

Status: **proposal**, 2026-12-25. Nothing here is implemented; it needs the decisions listed at the
end. Tracks R50 in `TODO.md`.

`nth`, `set`, `/` and `%` stay as they are: a bad index or a zero divisor is a bug in the program,
and stops it. A new module, `checked`, has the same four operations as ordinary fallible functions,
for the places where the index or the divisor is *data* and a bad one is something to handle.

```qd
use checked

def share(totals:[]i64 i:i64 people:i64 -- each:i64)! {
	totals i checked::nth? people checked::div?
}

fn main() {
	[90 60] 5 3 share switch {
		Ok { print nl }
		checked::ErrIndex { drop "no such total" print nl }
		checked::ErrDivZero { drop "nobody to share with" print nl }
		_ { drop "failed" print nl }
	}
}
```

## What happens today

Reproduced on this branch in compiled code (`quadc`) and in the interpreter (`qd_interp_eval`).
"Aborts" is a message, a stack trace and exit status 1. The interpreter ends the evaluation with the
same message instead and keeps its context.

| operation | bad argument | compiled | interpreter |
|---|---|---|---|
| `nth` on an array or a `str` | index below 0 or past the end | aborts | error |
| `set` | index below 0 or past the end | aborts | error |
| `/`, `%` on `i64` | divisor 0 | aborts; a literal `0` is a compile error | error, literal or not |
| `bits::shl`, `bits::shr` | count outside 0..63 | aborts | error, as `__shl`; the `bits::` names do not resolve |
| `[n]T` | negative `n` | aborts | error |
| `call` | an entry of `[n]fn(...)` never filled | aborts | not reachable: such an array is refused |
| `panic` | a computed code of 0 | aborts | error |

An enclosing `!` makes no difference: `def at(xs:[]i64 i:i64 -- r:i64)! { xs i nth }` aborts from
inside `9 at ok if`, and a `defer` registered before the abort does not run.

These are defined for every argument, and are not part of the problem: `/` on `f64` and `d128`
(`inf` or NaN, §12.1), including an `i64` zero beside a float; `-9223372036854775808 -1 /`, which
wraps; `strings::char_at`, which gives `NotAChar`.

The standard library raises the same way for some bad values: `math::sqrt`, `ln`, `log2`, `log10`,
`asin`, `acos`, `acosh`, `atanh` and `fac` outside their domain, `time::sleep` with a negative
duration, `strings::split` with an empty delimiter, `signal` and `log` with an unknown constant,
and the `mem` words on a null pointer. The other raises are type errors, stack underflow and
overflow, and out of memory. None of those is in R50.

Two things found on the way matter to the choice:

- **`nth!` and `nth?` already compile, and the suffix does nothing.** The parser puts it on any
  instruction, and only `call` and the combinators check it. `A 9 nth?` in a fallible function
  reads as if it propagates, and aborts. On a function that is not fallible the same suffix is an
  error.
- **The interpreter has no error channel.** `"boom" 7 panic 99` goes on and pushes `99`, `!` and `?`
  are ignored, and a call to a fallible function leaves no status, so `0 h ok` fails with "'ok'
  needs 1 value". Anything defined in terms of `ok` or `?` has nothing to agree with there yet.

## How the aborts are raised

There are three ways in, all ending in the same place:

- The runtime words call `qdrt_fatal_raise` (`lib/rt/src/runtime.c:90`): `check_index` and `qd_nth`
  in `array.c`, `qd_div` and `qd_mod` in `runtime_ops.c`.
- Code generation emits its own test where it does the arithmetic inline
  (`emitDivisorZeroCheck`, `emitCheckedShift` and `emitFatalError` in `generator_inline.cc`).
- A native version of a function reading a string calls `qd_string_nth`, which raises.

If a recovery point is armed on the context, all three put the message on the context and
`longjmp` to it (the inline tests through `qd_fatal_recover`). Otherwise they print and exit.

### Can the recovery point serve the language?

No. It suits a host that throws away the evaluation, and not code that carries on:

- **It leaks what compiled frames hold.** A compiled function keeps its locals in its C frame, and
  releases them in its return block. `longjmp` skips that block. A compiled function holding a 1 MB
  array that divides by zero, recovered 200 times from a host, took peak memory from 31 MB to
  231 MB: every array was lost.
- **What the raising word popped is safe.** `array_raise` releases the array and the value first,
  and values still on the Quadrate stack can be dropped by `qd_stack_truncate`. It is only the
  frames in between that are lost. The interpreter does not have the problem, because its frames
  live in the interpreter and `runGuarded` drops them.
- **It skips every `defer`** in those frames, against §6.7. The probe's `defer` never ran.
- **It left the call stack wrong.** `call_stack_depth` went from 0 to 200 in the same probe, one
  entry per recovery, so later stack traces would name functions that are gone. Since fixed:
  unwinding restores the depth saved by `qd_recovery_arm`.
- **There is one jump buffer per context.** Nested recovery has to save and restore it, as
  `runGuarded` does, and each fallible call would pay for a `setjmp`.
- **A freestanding program has no `setjmp`**, and its `qd_fatal_raise` halts.

Making it correct means a list of cleanups kept at run time, or unwind tables: a second way out of
every function, beside the return block that `panic` and `?` already use. The error channel does
this correctly today, so whatever is chosen should go through it.

## The options

### A. Separate fallible variants (recommended)

The words stay; fallible functions with the same meaning are added.

They need no compiler or runtime change. All four are a few lines of Quadrate, `nth` and `set` as
generic functions. The module below was compiled and run as a local module, for `i64` and `str`
elements, with every call-site form the example uses:

```qd
pub const ErrIndex = 2
pub const ErrDivZero = 3

pub def nth<T>(xs:[]T i:i64 -- x:T)! {
	i 0 < i xs len >= or if { $"index {i} out of bounds" ErrIndex panic }
	xs i nth
}

pub def set<T>(xs:[]T i:i64 x:T -- )! {
	i 0 < i xs len >= or if { $"index {i} out of bounds" ErrIndex panic }
	xs i x set
}

pub fn div(a:i64 b:i64 -- q:i64)! {
	dup 0 == if { "division by zero" ErrDivZero panic }
	/
}

pub fn mod(a:i64 b:i64 -- r:i64)! {
	dup 0 == if { "division by zero" ErrDivZero panic }
	%
}
```

Failure goes through `panic`, so locals are released and `defer`s run: 200 failed `checked::nth`
calls on 1 MB arrays peaked at 4 MB. A module may use builtins' names, since it is called qualified
(§7.7).

### B. Make the existing words fallible

`xs i nth!`, `a b /!`. One word per operation, and nothing can be missed. The price is every use:

- `stdlib/` and `examples/` have 82 `nth`, 28 `set`, 125 `/` and 48 `%`, and each needs a `!`, a `?`
  or a status test. Most are loops whose index is in range by construction, where `!` says nothing.
- A bare `xs i nth` would change its stack effect by one status. On an `[]i64` some old code would
  still type-check and read the status as the element.
- `/` would be fallible for `i64` and not for `f64`, so whether `a b /` needs a suffix would depend
  on its operands' types, and in a generic function would not be known.
- A combinator's function value may not be fallible (§7.7), so a `?` in `fn { 2 % 0 == } filter`
  has nowhere to go.
- A `?` makes the enclosing function fallible, and a fallible function has no native version.

### C. Route the abort to the error channel inside a fallible function

`nth` in a function marked `!` behaves like `nth?`; elsewhere it aborts. Code generation can do this
without `longjmp`, by branching to the return block as `panic` does, with non-raising forms of the
runtime words. No source changes. But:

- The same word means two things depending on the enclosing signature. Moving `xs i nth` into a
  helper that is not fallible turns a caught error back into an abort.
- Every existing fallible function changes silently. An indexing bug in one now aborts with the
  line; it would become an ordinary failure, which a caller's `_` arm takes for bad input.
- The callee cannot declare it. Its error code has to be one no module uses, and modules number
  their own from 2.
- Combinator bodies and `fn { }` are not fallible, so inside `each` it would still abort.

### D. Keep the abort and document it as deliberate

Say in §12 that a bad index and a zero divisor are errors in the program, like a type error, and
that a program checks first. This costs nothing and is honest about today. It leaves each program to
write the check by hand, and the check is easy to get wrong: the negative half of it is the half
that is forgotten. As a rule it is right, and A builds on it.

### Side by side

| | A. variants | B. words fallible | C. routed | D. documented |
|---|---|---|---|---|
| existing source | unchanged | every use edited | compiles; fallible functions change meaning | unchanged |
| cost where not used | none | a status test per use, and lost native versions | a branch per use in fallible functions | none |
| cost where used | a fallible call, below | the same or less if inlined | a branch | a check by hand |
| compiled and interpreter | the interpreter refuses all modules by name, so no difference is silent | needs an error channel in the interpreter | the same | already agree |
| freestanding | `div` and `mod` should work; arrays are not there | works, through codegen | works, through codegen | halts, as now |
| size | a small module, its tests and docs | parser, validator, both codegen paths, combinators, a tree-wide migration | validator, both codegen paths, runtime, interpreter | a paragraph |
| R67 | `[]T` gains a catchable read | `nth!` lines up with `get!` | no change at the call site | no change |

### Runtime cost

User time per iteration at `-O2`, best of five, 3 million iterations on an x86-64 Mac that was busy
with other builds, so read the ratios and not the digits:

| loop body | ns |
|---|---|
| `A i 4 % nth` | 124 |
| the same with a checked `nth` in Quadrate, called with `!` | 280 |
| `i 7 /` | 18 |
| the same with a checked `div`, called with `!` | 66 |
| calling `f`, which divides | 13 |
| calling `f!`, the same body marked fallible | 56 |

A checked operation costs two to four times the plain one, which rules it out as the only spelling
and is fine as one that is asked for. The last pair is what B and a careless use of `?` pay: a
function that becomes fallible loses its native version, here a factor of about four, whether or
not anything fails. If the variants turn up in hot code they can be lowered inline later without
changing what they mean.

### R67

R67 is the split between `[]T` and `ct::Vec`, whose `get!` and `set!` already `panic` on a bad index.
With A, both have a fallible read of the same shape, `xs i checked::nth!` and `v i get!`, and "the
abort cannot be caught" goes from its list. The rest stays: the names differ, `Vec::set!` returns the
vector where `checked::set` returns nothing (R65), and `Vec` has no aborting read. `Vec` panics with
code 1, so matching both with one `switch` label would need it to use the same constant. A does not
get in the way of merging the two later; B would settle it for `nth` alone, at the cost above.

## Recommendation

**A, with D's paragraph in the specification.** The two meanings are both real. In `sort`, a bad
index is a bug, and stopping at the line is the most useful thing the program can do. In a program
reading an index from a file, it is input. The writer knows which, so the writer should say so, at
the call, in the form the language already has for operations that can fail.

The standard library has taken this route before. `strings::substring` used to abort on a bad range
and is now fallible, beside `strings::slice`, which cannot fail; `strings::char_at` was fallible and
became total, because scanners had to call it with `!` and one missing check killed the host.

Before, each caller writes the check and picks the code:

```qd
def share(totals:[]i64 i:i64 people:i64 -- each:i64)! {
	i 0 < i totals len >= or if { "no such total" 2 panic }
	people 0 == if { "nobody to share with" 3 panic }
	totals i nth people /
}
```

After:

```qd
use checked

def share(totals:[]i64 i:i64 people:i64 -- each:i64)! {
	totals i checked::nth? people checked::div?
}
```

And where the index cannot be wrong, nothing changes:

```qd
0 -> Sum
0 Xs len 1 for i { Sum Xs i nth + -> Sum }
```

## If accepted

1. `stdlib/checked` with the four functions, both constants, tests for each call-site form, and its
   generated reference page.
2. Specification: §12.1 and §12.5 say the abort is deliberate, cannot be caught in the program, and
   point to `checked`. The learn pages on arrays and on error handling show it.
3. A compile error for `!` or `?` on a builtin that is not fallible, with a hint naming `checked` for
   these four. Without it, `nth?` is the first thing a reader tries, and it silently does nothing.
   This is a bug whichever option is chosen.
4. Close R50, and take the uncatchable abort out of R67.

## Open questions

1. **Is A the right rule?** That is: does a plain `nth` or `/` on bad data stay a bug that stops the
   program, even inside a fallible function? Everything else follows from this.
2. **Where do they live?** This proposes one module, `checked`. The alternatives are builtins with
   new names, which every program would then be barred from using (§7.7), or the modules that exist,
   `math::div` and something for arrays, which has no module today.
3. **What do they carry?** Codes 2 and 3 in the module follow the convention (§10.4), but collide in
   number with other modules' codes when an error is propagated through several, as all module codes
   do. Should these be predefined beside `Ok` and `Err` instead, and should `ct::Vec` use them?
4. **How far does it go?** `[]T` only, or `str` as well, which `nth` also reads and `char_at` covers
   with a sentinel? Shift counts, a negative array size and the `math` domain errors could follow
   the same pattern. This proposes none of them until something needs one.
5. **Should float division have a checked form?** This proposes not: `inf` is defined, and
   `math::is_finite` tests for it. `checked::div` takes `i64` only.
6. **Does the interpreter get an error channel?** Not needed for A. Without it, no fallible function
   works there, which is a gap of its own.

## Not in scope

- Catching type errors, stack overflow or running out of memory.
- Changing the embedding API's recovery point. It remains the way a host survives a script.
- Merging `[]T` and `ct::Vec` (R67), or the mutation conventions (R65).
