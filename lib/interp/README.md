# interp

Interpreted execution of Quadrate source.

## Overview

Parses with the front-end (`lib/qc`) and walks the AST, calling runtime
operations (`lib/rt`) directly. No LLVM, no code generation, no toolchain at run
time.

`lib/qd` compiles through LLVM, which is the right trade for code that runs many
times and the wrong one for code a person is typing. Use `lib/qd` for the first
and this for the second; both can share one context.

## Key functions

- `qd_interp_create()` - Create an interpreter with a context of its own
- `qd_interp_attach()` - Create an interpreter over an existing context
- `qd_interp_eval()` - Parse and execute source against the persistent stack
- `qd_interp_error()` - Message from the most recent failure
- `qd_interp_depth()` - Number of values on the stack
- `qd_interp_peek()` - Read a stack value without removing it
- `qd_interp_register()` - Make a C function callable by name from source
- `qd_interp_destroy()` - Destroy the interpreter

## Example

```c
qd_interp* interp = qd_interp_create(1024);

qd_interp_eval(interp, "2 3 +");

qd_interp_value value;
if (qd_interp_peek(interp, 0, &value)) {
    printf("%s\n", value.text);   // 5
}

qd_interp_destroy(interp);
```

The stack persists across calls, which is what a prompt needs:

```c
qd_interp_eval(interp, "2");
qd_interp_eval(interp, "3");
qd_interp_eval(interp, "+");      // 5
```

## Errors

Interpreted code is typed by people and is wrong all the time, so nothing here
ends the process. Arity is checked before an instruction runs, and everything
else — type mismatch, division by zero, an out-of-range `pick` — executes inside
a recovery point, so the runtime unwinds to the interpreter instead of calling
`_exit(1)`. See the `RecoverableErrors` group in `rt/runtime.h`.

```c
if (!qd_interp_eval(interp, "1 0 /")) {
    printf("%s\n", qd_interp_error(interp));   // div: Division by zero
}
```

## Native functions

`qd_interp_register()` makes a C function callable by name, which is how an
embedder exposes its own capabilities to code a user types.

```c
static int beep(qd_context* ctx, void* userdata) {
    (void)ctx; (void)userdata;
    sound_the_buzzer();
    return 0;               // non-zero raises an error
}

qd_interp_register(interp, "hw::beep", "( -- )", beep, NULL);
qd_interp_eval(interp, "hw::beep");
```

Names may be scoped (`hw::beep`) or plain (`beep`). The signature's inputs are
counted so the stack is checked before the call, the same guard builtins get;
pass `NULL` to skip it. Registering a name twice replaces the earlier entry.

`lib/qd` offers the same capability through `qd_register_function()`, but has to
generate C stubs and link them so `dlopen` can resolve the symbols, which is why
it needs a compiler and linker present at run time. Here it is a name lookup
while walking the tree — nothing is compiled. The function pointer type is
structurally identical to `qd_native_fn`, so one C function can be registered
with either API without a cast.

## Declarations

Source that declares something is parsed as a program; anything else is parsed
as the body of one. A leading `fn`, `const`, `struct`, `enum`, `use`, `type` or
`test` decides which, so an error always concerns what the caller meant to write.

```c
qd_interp_eval(interp, "fn double(x:i64 -- r:i64) { 2 * }");  // defines
qd_interp_eval(interp, "5 double");                           // 10
```

A leading `fn (` is the exception, since it opens a method when a name follows
the receiver and an anonymous function when the body does. Only the first
declares; the second is a value, and is refused as one rather than read as a
malformed method.

`qd_interp_undeclare()` removes a declaration again, and a name that shadowed a
registered native becomes that native once more. Each declaration owns the parse
its body lives in, so replacing or removing one releases it rather than
accumulating for the life of the interpreter.

A declared name shadows a registered native of the same name, so a program can
replace a host capability deliberately.

## Names

`-> X` binds the top of the stack to a name, and the name pushes a copy back.
Bindings belong to the body they appear in, so a called function cannot see its
caller's names. The top-level ones persist across evaluations, as the stack
does.

A `fn` leaves its inputs on the stack for the body to read positionally, and the
names in its signature document them — the rule the type checker states, so a
body written for this tier compiles unchanged:

```c
qd_interp_eval(interp, "fn area(w:i64 h:i64 -- a:i64) { * }");
qd_interp_eval(interp, "3 4 area");                     // 12
```

A body that needs a value more than once binds it itself:

```c
qd_interp_eval(interp, "fn norm2(x:i64 y:i64 -- r:i64) { -> Y -> X  X X * Y Y * + }");
```

`const` and `enum` declare values rather than words. A constant is stored as
written, so its spelling decides its type, and an enum's variants are reachable
as `Colour::Red` — including as `switch` case labels.

## Fallible functions

A function marked `!` works as specification §10 has it: `panic` leaves it at once, a bare call
leaves its results and a status, and `?` passes the failure on. `!` on a call that fails ends the
evaluation, where a compiled program would exit:

```c
qd_interp_eval(interp, "fn half(x:i64 -- r:i64)! { dup 2 % if { \"odd\" 7 panic } 2 / }");
qd_interp_eval(interp, "3 half");       // 0 7: a zero result and the status
qd_interp_eval(interp, "3 half!");      // false; qd_interp_error() is "half: odd"
```

A registered native that returns non-zero ends the evaluation whether or not `!` follows it, so `?`
on one is refused. Calling a native clears the error `err` reads.

## Execution limits

Interpreted code is typed by people, who write unbounded loops, and nothing can
interrupt a running evaluation. A walk that exceeds a step budget therefore
fails rather than running forever:

```c
qd_interp_set_step_limit(interp, 5000000);   // 0 removes the limit
```

The default is tuned so the wait is about a second on a Cortex-A53. Recursion is
bounded separately, since each level costs a C stack frame in the walk.

## Coverage

Builtin instructions, literals, registered native functions, control flow
(`if`/`else`, `loop`, `for`, `break`, `continue`, `return`, `switch`), named
locals and parameters, `const` and `enum` declarations, `cast<T>`, array
literals and Quadrate-defined functions, fallible ones included. The bitwise words are there as
`bits::and`, `bits::shl` and so on, with no `use bits`.

`defer`, structs, methods, anonymous functions and module imports are not
interpreted. Each is refused by name — `a method cannot be interpreted yet` —
rather than failing silently or reporting the parse it happened to break. A
declaration is refused before anything is recorded, so a program that mixes a
method in with functions leaves none of itself behind. Imports in particular
cannot mean anything on a device with no package resolution, so they should keep
refusing clearly.

A `for` counts in floats if any of its three bounds is a float, and the other
bounds are converted into that domain — the same rule the compiled tier follows.
A step of 0 is an error.

## Constraints

`longjmp` does not run destructors, so nothing between the recovery point and a
runtime call may hold an object that needs one. The walk uses references and
trivially destructible locals only, and changes to it must keep to that.
