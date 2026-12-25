#!/usr/bin/env python3
"""Compile (and optionally run) the Quadrate code blocks embedded in the docs and the playground.

Doc examples drift: they are written by hand, never executed, and rot silently whenever the
language changes underneath them. Three separate rounds of "the doc example does not compile"
have been fixed by hand; this makes it mechanical.

Scope: fenced ```quadrate / ```qd blocks that are complete programs (they define `fn main`),
which are compiled and run; and blocks that are nothing but whole declarations, which are a
compilation unit already and are compiled with an empty `fn main` appended. Bare fragments --
`point <<x`, a lone signature, a snippet that references variables from surrounding prose --
are not checked, because there is no sound way to synthesise the context they assume, unless the
page supplies it (`page-context` below) or they document a result (see Documented results). So
this gate is a floor, not a ceiling.

In an .html page, the blocks are the entries of its `const examples = { name: `...`, }` table:
the programs the playground offers.

In a .json page, docs/api/language.json, the blocks are the strings of each entry's `examples`.
All of them are compiled, fragments too, except one with a `skip` marker. An entry whose examples
build on something says so beside them: `context` is a list of declarations, `setup` a list of
statements for the top of `fn main`.

Markers, written either as a `//` comment on any line of the block, or -- to keep them out of
the rendered page -- as an HTML comment on the line immediately before the opening fence:

    // doccheck: skip <reason>     do not check this block at all
    // doccheck: compile-only      compile it, but do not run it
    // doccheck: no-compare <reason>
                                   run it, but do not compare the results its comments state
                                   (see Documented results, below)
    // doccheck: expect-error      compilation MUST fail (for examples that demonstrate a
                                   diagnostic); the check fails if it compiles cleanly
    // doccheck: continues         compile it after the nearest declaration-only block above it
                                   in the same file. A tutorial page declares something in one
                                   block and uses it in the next few; without this those blocks
                                   are fragments and go unchecked, which is where doc rot
                                   collects.

    <!-- doccheck: page-setup math::Vec3 { x = 1.0 y = 2.0 z = 2.0 } -> v3 -->
                                   file-level: a value the page's fragments are written
                                   against, bound at the top of the wrapper's `fn main`. A
                                   reference page says `v3 length`, not a constructor and then
                                   `length`.

    <!-- doccheck: page-context use json -->
                                   file-level: every fragment on this page is compiled with
                                   these lines in front of it and the body wrapped in `fn main`.
                                   A fragment that leaves values on the stack is fine -- it is
                                   compiled again with as many `drop`s as the diagnostic says it
                                   left, so a one-line example does not have to consume its own
                                   result.

    <!-- doccheck: skip fragment shown piece by piece in the prose -->
    ```qd
    fn main() {
    ```

Always give `skip` a reason: it is the difference between "this example is prose" and "this
example is broken and someone silenced it".

Documented results
------------------
With --run, a comment that states a result is compared with what the program really does. One
that does not is prose, and ignored. The difference is in how it is written:

    40 2 + print nl          // 42                after code that prints: what the line printed
    3 day_name print nl      // "Wednesday"       text output goes in quotes
    3.99 cast<i64> print nl  // 3 (truncates)     an explanation may follow the value
    print nl print nl        // 20 then 10        one value per line; also `20, 10`
    5 dup * print nl         // 5 * 5 = 25        arithmetic, then the result
    0 3 1 for i { i print }  // prints: 012       `prints:` takes the rest as text, and marks a
                                                  line that prints through a call
    3 4 +                    // 7                 after code that does not print: the top of the
    5 fn { 1 + } fn { 2 * } bi  // 6 10           stack, last value on top
    [1 2 3] fn { dup * } map    // [1 4 9]        brackets are an array
    [1 2 3] len -> n         // 3                 after `-> name`: the value bound
    1 2 swap                 // Stack: [2, 1]     `Stack:` is everything on the stack; it may
                                                  also stand on a line of its own
    // Output: 0 1 2, one per line                on its own line: everything printed since the
                                                  last checked result. The text may instead
                                                  follow on the next comment lines; after the
                                                  program, it is the program's whole output

A value is a number, a quoted string, `null`, `inf`, `nan` or an array of those. An explanation
after it starts with `(`, `--`, `—`, `;`, or `-`, `:` or `,` and a word. Anything else --
`// buf`, `// first element`, `// push 3`, `// e.g. 1700000000` -- is prose. So is any comment
outside a function body, or on a line that is not a whole statement. The report says how many
comments on printing lines were read as prose, and --verbose lists them.

A fragment on a page with no page-context is normally skipped. When it documents a result it is
wrapped in `fn main`, with a `use` for each module it names, and checked like the others.

Output that differs from run to run -- a time, a random value, an address, the order of a map --
is written as prose (`// e.g. 1700000000`), or the block is marked, beside any other marker:

    // doccheck: no-compare <reason>    compile and run it, but do not compare its results

Usage:
    tools/check_docs.py [--quad PATH] [--run] [--jobs N] [--verbose] [PATHS...]

Exit status is non-zero if any checked block fails.
"""

import argparse
import concurrent.futures
import dataclasses
import decimal
import json
import os
import re
import subprocess
import sys
import tempfile

FENCE = re.compile(r"^([ \t]*)```(quadrate|qd)[ \t]*$(.*?)^[ \t]*```[ \t]*$", re.S | re.M)
MARKERS = r"(skip|compile-only|expect-error|continues|no-compare)"
MARKER = re.compile(r"//\s*doccheck:\s*" + MARKERS + r"\b")
# Same marker in an HTML comment just above the fence, so it stays out of the rendered page.
PRE_MARKER = re.compile(r"\s*<!--\s*doccheck:\s*" + MARKERS + r"\b.*?-->\s*$")
# A file-level preamble every fragment on the page is compiled with. The stdlib reference pages
# are generated from `@example` lines in the module source, so each is a one-line fragment that
# only makes sense against its own module: `"Hello" base64::encode`. One line at the top of the
# page supplies the `use`, and `gen_docs.sh` emits it.
PAGE_CONTEXT = re.compile(r"<!--\s*doccheck:\s*page-context[ \t]+(.*?)-->\s*$", re.M)
# Values the page's fragments are written against, declared once and bound at the top of the
# wrapper's `fn main`. A reference page's examples say `v3 length`, not a Vec3 constructor and
# then `length`; this is what lets them stay that short and still be compiled.
PAGE_SETUP = re.compile(r"<!--\s*doccheck:\s*page-setup[ \t]+(.*?)-->\s*$", re.M)
# The playground's example programs: a table of template literals, `name: `...`,`.
EXAMPLES = re.compile(r"^[ \t]*const examples = \{\n(.*?)^[ \t]*\};", re.S | re.M)
EXAMPLE = re.compile(r"^[ \t]*\w+: `((?:[^`\\]|\\.)*)`", re.S | re.M)
# "Function 'main' declares 0 output(s) but body leaves 3 value(s) on the stack"
LEFTOVER = re.compile(r"declares 0 output\(s\) but body leaves (\d+) value")

PLAYGROUND = "tools/playground/templates/index.html"
LANGUAGE_JSON = "docs/api/language.json"


def page_context(path):
    """The preamble every fragment on this page is compiled with, if the page declares one."""
    src = open(path, encoding="utf-8").read()
    return "\n".join(m.group(1).strip() for m in PAGE_CONTEXT.finditer(src))


def page_setup(path):
    """The bindings every fragment on this page is compiled with, inside `fn main`."""
    src = open(path, encoding="utf-8").read()
    return "\n".join("\t" + m.group(1).strip() for m in PAGE_SETUP.finditer(src))


@dataclasses.dataclass
class Block:
    path: str
    line: int        # of the opening fence
    body: str
    body_line: int   # of the first line of `body`
    markers: set
    context: str = ""    # the declarations a `continues` block builds on
    preamble: str = ""   # page-context
    setup: str = ""      # page-setup


def find_examples(path, src):
    """Yield a Block for each program in the playground's table of examples."""
    table = EXAMPLES.search(src)
    examples = list(EXAMPLE.finditer(src, table.start(1), table.end(1))) if table else []
    if not examples:   # moved or rewritten: say so, rather than check nothing
        sys.exit(f"check_docs: no `const examples = {{ ... }}` table in {path}")
    for m in examples:
        body = re.sub(r"\\(.)", lambda e: ESCAPES.get(e.group(1), e.group(1)), m.group(1), flags=re.S)
        line = src.count("\n", 0, m.start(1)) + 1
        yield Block(path, line, body, line, set(MARKER.findall(body)))


def find_json_examples(path, src):
    """Yield a Block for each string in the `examples` of the page's entries."""
    pos, found = 0, False
    for section in json.loads(src).values():
        for entry in section if isinstance(section, list) else []:
            context = "\n".join(entry.get("context", []))
            for body in entry.get("examples", []):
                # The file is in the order json reads it, so the next such string is this one.
                pos = src.index(json.dumps(body, ensure_ascii=False), src.index('"examples"', pos)
                                if body is entry["examples"][0] else pos) + 1
                line = src.count("\n", 0, pos) + 1
                found = True
                # A preamble, if an empty one, is what has a fragment compiled.
                yield Block(path, line, body, line, set(MARKER.findall(body)), context=context,
                            preamble="\n", setup="\n".join(entry.get("setup", [])))
    if not found:   # moved or rewritten: say so, rather than check nothing
        sys.exit(f"check_docs: no `examples` in {path}")


def find_blocks(path):
    """Yield a Block for each fenced Quadrate block on the page."""
    src = open(path, encoding="utf-8").read()
    if path.endswith(".json"):
        yield from find_json_examples(path, src)
        return
    if path.endswith(".html"):
        yield from find_examples(path, src)
        return
    for m in FENCE.finditer(src):
        indent, body = m.group(1), m.group(3)
        if indent:  # strip the common indent of a nested fence (e.g. inside a list item)
            body = "".join(
                line[len(indent):] if line.startswith(indent) else line
                for line in body.splitlines(keepends=True)
            )
        line_no = src.count("\n", 0, m.start()) + 1
        markers = set(MARKER.findall(body))
        # and the HTML comments on the lines immediately preceding the fence
        for line in reversed(src[: m.start()].rstrip("\n").split("\n")):
            mk = PRE_MARKER.match(line)
            if not mk:
                break
            markers.add(mk.group(1))
        stripped = body.lstrip("\n")
        yield Block(path, line_no, stripped, line_no + len(body) - len(stripped), markers)


def is_program(body):
    return re.search(r"^\s*(pub\s+)?fn\s+main\s*\(", body, re.M) is not None


# A line that opens a top-level declaration, at column 0. An indented line is inside a body.
DECL_OPENER = re.compile(
    r"^(pub\s+)?(inline\s+)?(fn|def|struct|packed\s+struct|enum|const|var|use|import|type|test)\b"
)


# The same, for a fragment that goes on to use what it declares. An anonymous function that
# begins a statement is not a declaration.
FRAGMENT_DECL = re.compile(
    r"^(pub\s+)?(inline\s+)?((fn|def)\s+(\([^)]*\)\s*)?[A-Za-z_]\w*\s*[<(]"
    r"|(struct|packed\s+struct|enum|const|var|use|type)\s+[A-Za-z_])"
)


def split_declarations(body):
    """Split a fragment into its declarations, which go outside `fn main`, and the rest."""
    declarations, statements = [], []
    depth, declaring = 0, False
    for line in body.splitlines():
        code = re.sub(r'"(?:[^"\\]|\\.)*"', "", split_comment(line)[0])
        if depth == 0:
            declaring = FRAGMENT_DECL.match(code) is not None
        depth += code.count("{") - code.count("}")
        (declarations if declaring else statements).append(line)
    return "\n".join(declarations), "\n".join(statements)


def is_declarations_only(body):
    """True when every top-level line is part of a declaration.

    Such a block is a compilation unit already -- it lacks only an entry point -- so appending
    an empty `fn main` makes it checkable. This is what catches a broken signature on a page
    that shows no whole program: the front page's `def double(x:i64 -- result:i64) { 2 * }`
    underflowed, because naming `x` consumes it, and nothing checked it for a year.

    A block with a loose statement at top level (`point <<x`, a line of stack shuffling) is a
    fragment that assumes context from the prose, and stays skipped.
    """
    depth = 0
    saw_declaration = False
    for raw in body.splitlines():
        line = raw.rstrip()
        stripped = line.strip()
        if not stripped or stripped.startswith("//"):
            continue
        if depth == 0:
            if not DECL_OPENER.match(line):  # matched against column 0, not the stripped line
                return False
            saw_declaration = True
        depth += line.count("{") - line.count("}")
        if depth < 0:
            return False
    return saw_declaration and depth == 0


# ---------------------------------------------------------------------------------------------
# Documented results: reading them
# ---------------------------------------------------------------------------------------------

NUMBER = re.compile(r"[-+]?(?:0[xX][0-9a-fA-F]+|0[bB][01]+|\d+(?:\.\d+)?(?:[eE][-+]?\d+)?)")
# What may follow a value: the end, or the start of an explanation.
GLOSS = re.compile(r"\s*(?:$|\(|--(?:\s|$)|—|;|[-:,]\s+[^\W\d])")
ARITHMETIC = re.compile(r"[-+*/%().\d\s]*[-+*/%][-+*/%().\d\s]*=\s*(?=[-\d])")
PRINTS = re.compile(r"\b(?:print|nl|dump|fmt::print\w*)(?![\w:])")
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0"}


@dataclasses.dataclass
class Num:
    text: str


@dataclasses.dataclass
class Str:
    value: str
    text: str


@dataclasses.dataclass
class Word:   # null, inf, nan
    text: str


@dataclasses.dataclass
class Arr:
    items: list


@dataclasses.dataclass
class Expect:
    line: int        # index into the block's lines
    kind: str        # "printed", "stack" or "output"
    text: str        # as documented, for the message
    want: list       # printed/output: the acceptable texts. stack: the values
    exact: bool = False   # stack: these are all the values there are
    whole: bool = False   # output: of the whole program, not since the last result


def parse_value(s, i):
    """Read the value at s[i:]. Returns (value, end), or None if there is none there."""
    if s[i:i + 1] == '"':
        j, out = i + 1, []
        while j < len(s) and s[j] != '"':
            if s[j] == "\\" and j + 1 < len(s):
                j += 1
                if s[j] == "x" and re.match(r"[0-9a-fA-F]{2}", s[j + 1:]):
                    out.append(chr(int(s[j + 1:j + 3], 16)))
                    j += 2
                else:
                    out.append(ESCAPES.get(s[j], s[j]))
            else:
                out.append(s[j])
            j += 1
        return (Str("".join(out), s[i:j + 1]), j + 1) if j < len(s) else None
    if s[i:i + 1] == "[":
        values, j = parse_values(s, i + 1)
        return (Arr(values), j + 1) if s[j:j + 1] == "]" else None
    m = re.compile(r"(?:null|[-+]?inf|nan)\b").match(s, i)
    if m:
        return Word(m.group()), m.end()
    m = NUMBER.match(s, i)
    # `64-byte`, `2x` and `3.x` are words that begin with a digit, not numbers
    if m and not re.compile(r"[\w.%/*]|-\w").match(s, m.end()):
        return Num(m.group()), m.end()
    return None


def parse_values(s, i=0):
    """Read values separated by spaces or commas. Returns (values, index after the last one)."""
    values, end = [], i
    while True:
        j = re.compile(r"\s*,?\s*" if values else r"\s*").match(s, end).end()
        got = parse_value(s, j)
        if not got or (values and j == end):
            break
        values.append(got[0])
        end = got[1]
    return values, re.compile(r"\s*").match(s, end).end() if s[end:].lstrip()[:1] == "]" else end


def after_arithmetic(text):
    """`25` for `5 * 5 = 25`. Not for `30 (5 + 10 = 15, doubled)`, where the value is first."""
    values, pos = parse_values(text)
    if values and GLOSS.match(text, pos):
        return text
    m = ARITHMETIC.match(text)
    return text[m.end():] if m else text


def parse_printed(text, explicit=False):
    """The texts a printing line may have printed to match `text`, or None if it is prose.

    An `explicit` one follows `prints:` or `Output:`, and is a result whatever it looks like.
    """
    text = text.strip()
    m = re.match(r"(.*?),? one per line\b", text)
    if m:
        items = m.group(1).split()
        return ["\n".join(items)] if items else None
    if not explicit:
        text = after_arithmetic(text)
    # `20 then 10`
    values, pos = [], 0
    while True:
        got = parse_value(text, pos)
        if not got:
            break
        values.append(got[0])
        pos = got[1]
        then = re.compile(r" then ").match(text, pos)
        if not then:
            break
        pos = then.end()
    if len(values) > 1 and got and GLOSS.match(text, pos):
        return ["\n".join(show_printed(v) for v in values)]
    # `1 2 3`, `25, 25`, `"text"`
    values, pos = parse_values(text)
    if values and GLOSS.match(text, pos):
        raw = text[:pos]
        if len(values) == 1:
            return [show_printed(values[0])] + ([raw] if isinstance(values[0], Arr) else [])
        shown = [show_printed(v) for v in values]
        return [raw, "\n".join(shown)] if "," in raw else [raw, " ".join(shown)]
    # `{"a":1}` and `"a":1,"b":2`: JSON, which is values and punctuation and no bare words
    m = re.match(r'(?:"(?:[^"\\]|\\.)*"|[-\d.]+|\b(?:true|false|null)\b|[\[\]{}:,])+', text)
    if m and re.match(r'[{\["]', text) and re.fullmatch(r"\s*(?:\(.*)?", text[m.end():]):
        return [m.group()]
    return [text] if explicit and text else None


def show_printed(v):
    """`v` as `print` writes it."""
    if isinstance(v, Str):
        return v.value
    if isinstance(v, Arr):
        return "[" + " ".join(show_printed(x) for x in v.items) + "]"
    return v.text


def parse_stack(text):
    """The values `text` says are on top of the stack, or None if it is prose."""
    text = after_arithmetic(text)
    values, pos = parse_values(text)
    return values if values and GLOSS.match(text, pos) else None


def split_comment(line):
    """Split a source line into (code, comment). The comment is None if there is none."""
    i = 0
    while i < len(line):
        c = line[i]
        if c == '"':
            i += 1
            while i < len(line) and line[i] != '"':
                i += 2 if line[i] == "\\" else 1
        elif line.startswith("//", i):
            return line[:i].rstrip(), line[i + 2:].strip()
        i += 1
    return line.rstrip(), None


# Tokens the region scan needs: strings whole (their braces are text), names, and brackets.
TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[\w:]+|[^\s\w]')


class Regions:
    """Where in a block a statement may be added: which bracket each line begins and ends in.

    `start[i]` and `end[i]` are the open brackets, outermost first, as (kind, line, name). The
    kind is "main", "fn" or "code" for a body of statements, "switch" for a list of arms, and
    "other" for anything else: a struct, a struct literal, an array.
    """

    def __init__(self, lines, inside_main):
        self.start, self.end, self.low = [], [], []
        self.main_open = self.main_close = None   # (line, column) of main's braces
        stack = [("main", -1)] if inside_main else []
        prev = []   # tokens before this one, enough to tell what a brace opens
        for n, line in enumerate(lines):
            self.start.append(tuple(stack))
            low = len(stack)
            code = split_comment(line)[0]
            for m in TOKEN.finditer(code):
                t = m.group()
                if t in "{[(":
                    kind = self.kind(prev, stack) if t == "{" else "other"
                    stack.append((kind, n))
                    if kind == "main":
                        self.main_open = (n, m.end())
                elif t in "}])" and stack:
                    if stack.pop()[0] == "main":
                        self.main_close = (n, m.start())
                    low = min(low, len(stack))
                prev.append(t)
            self.end.append(tuple(stack))
            self.low.append(low)

    @staticmethod
    def kind(prev, stack):
        last = prev[-1] if prev else ""
        before = prev[-2] if len(prev) > 1 else ""
        if last in ("fn", "def"):
            return "fn"
        if last == ")" or (last == "!" and before == ")"):
            depth = 0
            for i in range(len(prev) - 1, -1, -1):
                depth += (prev[i] == ")") - (prev[i] == "(")
                if depth == 0 and prev[i] == "(":
                    break
            named_main = prev[max(i - 2, 0):i] == ["fn", "main"]
            return "main" if named_main and not stack else "fn"
        if last in ("if", "else", "loop", "defer") or before in ("for", "test"):
            return "code"
        if last == "switch":
            return "switch"
        if stack and stack[-1][0] == "switch":
            return "code"
        return "other"

    def statement_start(self, n):
        """The line where the statement that ends on line `n` begins, or None.

        Usually `n`. A struct literal over several lines ends in `} <<x print nl // 1`, and
        begins where its brace was opened.
        """
        if not self.is_code(self.end[n]):
            return None
        first = n
        while self.low[first] < len(self.end[n]) or not self.is_code(self.start[first]):
            opened = self.start[first][self.low[first]:] or self.start[first][-1:]
            if not opened or opened[0][1] < 0 or opened[0][1] >= first:
                return None
            first = opened[0][1]
        return first if self.start[first] == self.end[n] else None

    @staticmethod
    def is_code(stack):
        return bool(stack) and stack[-1][0] in ("main", "fn", "code")

    @staticmethod
    def in_main(stack):
        return [k for k, *_ in stack if k in ("main", "fn")] == ["main"]


def find_results(lines, regions, program):
    """Read the documented results out of a block.

    Returns (expectations, prose), where `prose` is the indexes of the printing lines whose
    comment is not a result.
    """
    found, prose = [], []
    n = 0
    while n < len(lines):
        code, comment = split_comment(lines[n])
        at, n = n, n + 1
        if comment is None or comment.startswith("doccheck:"):
            continue
        inside = regions.is_code(regions.end[at])
        if not code.strip():
            m = re.match(r"Output:\s*(.*)", comment)
            if m and (inside or (program and not regions.end[at])):
                if m.group(1):
                    want = parse_printed(m.group(1), explicit=True)
                    text = m.group(1)
                else:
                    text = []
                    while n < len(lines) and re.match(r"\s*//", lines[n]):
                        text.append(re.sub(r"^\s*// ?", "", lines[n]).rstrip())
                        n += 1
                    text = "\n".join(text)
                    want = [text] if text else None
                if want:
                    found.append(Expect(at, "output", text, want, whole=not inside))
                continue
            m = re.match(r"Stack:\s*(\[.*)", comment)
            values = parse_stack(m.group(1)) if m and inside else None
            if values and len(values) == 1 and isinstance(values[0], Arr):
                found.append(Expect(at, "stack", comment, values[0].items,
                                    exact=regions.in_main(regions.end[at])))
            continue
        if regions.statement_start(at) is None:
            continue

        # `Stack: [1, 2]`, which may follow a description and be followed by `Output: 3`
        rest, stated = comment, False
        m = re.search(r"(?:^|\s)Stack:\s*", rest)
        if m:
            stack_text, _, output = re.sub(r"\s+Output:\s*", "\0", rest[m.end():]).partition("\0")
            values = parse_stack(stack_text)
            if values and len(values) == 1 and isinstance(values[0], Arr):
                values = values[0].items
            if values is not None:
                found.append(Expect(at, "stack", stack_text, values,
                                    exact=regions.in_main(regions.end[at])))
                stated = True
            if output:
                found.append(Expect(at, "printed", output, parse_printed(output, explicit=True)))
            if stated or output:
                continue

        prints = PRINTS.search(re.sub(r'"(?:[^"\\]|\\.)*"', '""', code)) is not None
        m = re.match(r"[Pp]rints:?\s+", rest)
        if m:
            want = parse_printed(rest[m.end():], explicit=":" in m.group())
        elif prints:
            want = parse_printed(rest)
        else:
            values = parse_stack(rest)
            # what `-> a -> b` bound is not on the stack; only a single name can be looked at
            bound = re.findall(r"->\s*\w+", re.sub(r'"(?:[^"\\]|\\.)*"|\([^()]*\)', "", code))
            if values and not (code_binds(code) and (len(values) != 1 or len(bound) != 1)):
                found.append(Expect(at, "stack", rest, values))
            continue
        if want:
            found.append(Expect(at, "printed", rest, want))
        elif prints:
            prose.append(at)
    return found, prose


def code_binds(code):
    """The name a line ends by binding (`... -> n`), or None."""
    m = re.search(r"->\s*([A-Za-z_]\w*)$", code)
    return m.group(1) if m else None


# ---------------------------------------------------------------------------------------------
# Documented results: comparing them
# ---------------------------------------------------------------------------------------------

# What the instrumented program prints around the output of a line: \x01, a letter, the number
# of the expectation, \x02. B begins and E ends a printing line or a stack probe, V ends one
# value of a probe, O stands where an `Output:` comment does.
EVENT = re.compile("\x01([BEVO])(\\d+)\x02")
BOTTOM = "doccheck-bottom"   # lies under everything main has, so `Stack:` can see it is all


def event(letter, k):
    return f'"\\x01{letter}{k}\\x02" print'


def instrument(lines, regions, expects):
    """The block with a probe at each expectation, one line for one line."""
    out = [split_comment(line)[0] if any(e.line == n for e in expects) else line
           for n, line in enumerate(lines)]
    prefix, suffix = {}, {}
    exact = any(e.exact for e in expects)
    for k, e in enumerate(expects):
        if e.kind == "output":
            if not e.whole:
                suffix.setdefault(e.line, []).append(event("O", k))
        elif e.kind == "printed":
            first = regions.statement_start(e.line)
            prefix.setdefault(first, []).append(event("B", k))
            # ahead of the stack probe a line may also have, which prints too
            suffix.setdefault(e.line, []).insert(0, event("E", k))
        else:
            count = len(e.want) + e.exact
            names = [f"doccheck_{k}_{i}" for i in range(count)]
            bound = code_binds(out[e.line])
            probe = ([bound] if bound else []) + [f"-> {name}" for name in reversed(names)]
            probe.append(event("B", k))
            for name in names:
                probe += [name, "dump", event("V", k)]
            probe.append(event("E", k))
            if not bound:
                probe += names   # put them back
            suffix.setdefault(e.line, []).append(" ".join(probe))
    if exact and regions.main_open:
        # by position, last first, so neither moves the other
        for (n, col), text in ((regions.main_close, "drop "), (regions.main_open, f' "{BOTTOM}"')):
            out[n] = out[n][:col] + text + out[n][col:]
    for n, probes in suffix.items():
        out[n] += " " + " ".join(probes)
    for n, probes in prefix.items():
        out[n] = " ".join(probes) + " " + out[n]
    return "\n".join(out), exact


def read_events(output, count):
    """Split an instrumented program's output by expectation: a list of the texts for each.

    A line runs as often as its function is called, and what a call prints belongs to the
    caller's line as well as to its own.
    """
    got = [[] for _ in range(count)]
    values = [[] for _ in range(count)]
    opened = []            # [k, text], innermost last
    since = whole = ""     # printed since the last result, and in all
    pos = 0

    def write(text):
        nonlocal since, whole
        for o in opened:
            o[1] += text
        since += text
        whole += text

    for m in EVENT.finditer(output):
        write(output[pos:m.start()])
        pos = m.end()
        letter, k = m.group(1), int(m.group(2))
        if letter == "B":
            opened.append([k, "", since, whole, [o[1] for o in opened]])
        elif letter == "O":
            got[k].append(since)
            since = ""
        else:
            top = opened[-1]
            if letter == "V":   # what a probe dumps is not the program's output
                values[k].append(top[1][:-1] if top[1].endswith("\n") else top[1])
                top[1] = ""
                since, whole = top[2], top[3]
                for o, text in zip(opened, top[4]):
                    o[1] = text
            else:
                opened.pop()
                if values[k]:
                    got[k].append(values[k])
                    values[k] = []
                else:
                    got[k].append(top[1])
                    since = ""
    write(output[pos:])
    for o in opened:   # the program ended inside the line
        got[o[0]].append(o[1])
    return got, whole


def same_text(want, got):
    """Compare printed text. The newline or space that ends it need not be documented."""
    if want.endswith("\n"):
        return got in (want, want + "\n")
    return want.rstrip() == got.rstrip() if want.strip() else want == got.rstrip("\n")


def as_number(text):
    try:
        if re.match(r"[-+]?0[xXbB]", text):
            return decimal.Decimal(int(text, 0))
        return decimal.Decimal(text)
    except (ValueError, decimal.InvalidOperation):
        return None


def same_value(want, got):
    """Compare a documented value with a dumped one, `type:value`."""
    kind, _, text = got.partition(":")
    if isinstance(want, Str):
        # dump puts quotes around a string that has a space or the like in it
        return kind == "string" and text in (want.value, f'"{want.value}"')
    if isinstance(want, Word):
        return kind != "string" and text == want.text
    if isinstance(want, Arr):
        return kind == "ptr" and text == show_dumped(want)
    if kind == "int":
        return re.search(r"[.eE]", want.text) is None and as_number(want.text) == as_number(text) \
            or want.text[:2].lower() == "0x" and int(want.text, 0) == int(text)
    if kind == "float":   # dumped to six significant digits
        return "%g" % float(as_number(want.text)) == text
    return kind == "d128" and as_number(want.text) == as_number(text)


def show_dumped(v):
    """`v` as `dump` writes it inside an array: no quotes, floats to six significant digits."""
    if isinstance(v, Arr):
        return "[" + " ".join(show_dumped(x) for x in v.items) + "]"
    if isinstance(v, Num):
        return "%g" % float(v.text) if re.fullmatch(r"[^xXbB]*[.eE][^xXbB]*", v.text) \
            else str(int(v.text, 0) if v.text[:1] != "0" or v.text[1:2] in tuple("xXbB") else int(v.text))
    return show_printed(v)


def compare(expects, output, body_line):
    """Yield (line, message) for each documented result the output does not bear out."""
    got, whole = read_events(output, len(expects))
    for k, e in enumerate(expects):
        line = body_line + e.line
        runs = [whole] if e.whole else got[k]
        if not runs:
            yield line, f"the line with this result never ran\n  documented: {e.text}"
            continue
        if e.kind == "stack":
            for values in runs:
                shown = " ".join("(nothing)" if BOTTOM in v else v for v in values)
                want = e.want
                if e.exact:
                    ok = values[0] == f"string:{BOTTOM}"
                    values = values[1:]
                    if ok:
                        shown = " ".join(values) or "(empty)"
                    else:
                        shown += "   (there is more on the stack, or less, than documented)"
                else:
                    ok = True
                if not (ok and all(map(same_value, want, values))):
                    yield line, ("the stack is not what the comment says\n"
                                 f"  expected: {e.text}\n  actual:   {shown}")
                    break
            continue
        # A line that runs several times prints the documented text each time, or in all.
        for tries in (runs, ["".join(runs)]):
            if all(any(same_text(w, r) for w in e.want) for r in tries):
                break
        else:
            bad = next(r for r in runs if not any(same_text(w, r) for w in e.want))
            what = "the output" if e.kind == "output" else "what the line prints"
            yield line, (f"{what} is not what the comment says\n"
                         f"  expected: {show_text(e.text if len(e.want) > 1 else e.want[0])}\n"
                         f"  actual:   {show_text(bad)}")


def show_text(text):
    text = text.rstrip("\n")
    return "(nothing)" if not text else text.replace("\n", "\n            ")


# ---------------------------------------------------------------------------------------------
# Checking a block
# ---------------------------------------------------------------------------------------------

@dataclasses.dataclass
class Result:
    status: str              # "ok", "skip" or "fail"
    failures: list = dataclasses.field(default_factory=list)   # (line, message)
    detail: str = ""         # output, for --verbose
    compared: int = 0        # documented results compared
    uncompared: int = 0      # documented results a marker opted out
    prose: list = dataclasses.field(default_factory=list)      # lines read as prose


def build(quad, td, source):
    """Write `source` to a temp file and compile it. Returns (returncode, output, exe)."""
    src = os.path.join(td, "doc.qd")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(source)
    exe = os.path.join(td, "doc")
    cp = subprocess.run([quad, "build", src, "-o", exe], capture_output=True, text=True, timeout=120)
    return cp.returncode, (cp.stdout + cp.stderr), exe


def run_program(exe, cwd):
    """Run a compiled example. Returns (stdout, None), or (None, what went wrong)."""
    try:
        # stdin is closed: an example that reads input should be marked compile-only rather
        # than blocking the run forever. cwd is the temp dir so an example that writes a
        # file (file-processing.md writes output.txt) cannot litter the working tree.
        rp = subprocess.run(
            [exe], capture_output=True, encoding="utf-8", errors="replace", timeout=60,
            stdin=subprocess.DEVNULL, cwd=cwd,
        )
    except subprocess.TimeoutExpired:
        return None, "run timed out after 60s (mark it `compile-only` if it loops or waits for input)"
    if rp.returncode != 0:
        return None, f"exited {rp.returncode}\n{EVENT.sub('', rp.stdout + rp.stderr).strip()}"
    return rp.stdout, None


def wrap(block, body, drops=0, bottom=False):
    """A fragment as a program: the page's preamble, and the statements of `body` in `fn main`."""
    declarations, body = split_declarations(body)
    return (block.preamble + "\n\n" + declarations + "\n\nfn main() {\n" + (f'"{BOTTOM}"\n' if bottom else "")
            + (block.setup + "\n" if block.setup else "") + body + "\n"
            + "\tdrop\n" * (drops + bottom) + "}\n")


def check(quad, block, run):
    """Compile a block, run it if it is to be run, and compare its documented results."""
    markers = block.markers
    if "skip" in markers:
        return Result("skip")

    def fail(message):
        return Result("fail", [(block.line, message)])

    context = ""
    if "continues" in markers:
        if not block.context:
            return fail("`doccheck: continues` with no declaration-only block above it")
        context = block.context.rstrip() + "\n\n"
    whole = context + block.body
    program = is_program(whole)
    declarations_only = not program and is_declarations_only(whole)
    fragment = not program and not declarations_only

    # What the block says it does. Only one that runs can be held to it.
    lines = block.body.splitlines()
    expects, prose, regions = [], [], None
    if run and not declarations_only and "expect-error" not in markers:
        regions = Regions(lines, inside_main=fragment)
        expects, prose = find_results(lines, regions, program)
    documented = len(expects)
    if markers & {"no-compare", "compile-only"}:
        expects, prose = [], []
    result = Result("ok", compared=len(expects), uncompared=documented - len(expects),
                    prose=[block.body_line + n for n in prose])

    if fragment and not block.preamble:
        if not expects:
            result.status = "skip"
            return result
        # Nothing says what to compile it against, but it documents a result, so it is meant
        # to stand alone. The modules it names are all that can be missing.
        code = "\n".join(re.sub(r'"(?:[^"\\]|\\.)*"', "", split_comment(l)[0]) for l in lines)
        uses = sorted(set(re.findall(r"(?<![\w:])([a-z]\w*)::", code)))
        block = dataclasses.replace(block, preamble="\n".join(f"use {u}" for u in uses))

    with tempfile.TemporaryDirectory(prefix="qddoc_") as td:
        if declarations_only:
            # An entry point, so the unit links. Nothing calls what the block declares, so
            # this compiles it and never runs it.
            source = whole + "\n\nfn main() {\n}\n"
        elif fragment:
            source = wrap(block, whole)
        else:
            source = whole

        try:
            rc, out, exe = build(quad, td, source)
            drops = 0
            if fragment and rc != 0:
                # A one-line example is written to show what it produces, not to consume it.
                # The diagnostic says how many values were left; give them back and retry.
                m = LEFTOVER.search(out)
                if m:
                    drops = int(m.group(1))
                    rc = 0
                    if not expects:   # the instrumented build below has the same drops
                        rc, out, exe = build(quad, td, wrap(block, whole, drops))
            if "expect-error" in markers:
                return fail("expected a compile error, but it compiled cleanly") if rc == 0 else result
            if rc != 0:
                return fail(out.strip())

            # The instrumented build below stands in for this one.
            if run and program and not expects and "compile-only" not in markers:
                stdout, error = run_program(exe, td)
                if error:
                    return fail(error)
                result.detail = stdout.strip()
            if not expects:
                return result

            probed, exact = instrument(lines, regions, expects)
            rc, out, exe = build(
                quad, td, wrap(block, context + probed, drops, exact) if fragment else context + probed)
            if rc != 0:
                if fragment and drops:
                    plain_rc, plain_out, _ = build(quad, td, wrap(block, whole, drops))
                    if plain_rc != 0:
                        return fail(plain_out.strip())
                return fail("could not look at the documented results: the block compiles, but not\n"
                            "with probes for them. A `//` comment may give more values than there\n"
                            f"are on the stack.\n{EVENT.sub('', out).strip()}")
        except subprocess.TimeoutExpired:
            return fail("compile timed out after 120s")
        stdout, error = run_program(exe, td)
        if error:
            return fail(error)
        result.detail = EVENT.sub("", stdout).strip()
        result.failures = list(compare(expects, stdout, block.body_line))
        if result.failures:
            result.status = "fail"
        return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("paths", nargs="*", default=None)
    ap.add_argument("--quad", default="dist/bin/quad", help="path to the quad driver")
    ap.add_argument("--run", action="store_true",
                    help="also execute each compiled program and compare its documented results")
    ap.add_argument("--jobs", "-j", type=int, default=os.cpu_count() or 1,
                    help="blocks to check at once (default: one per CPU)")
    ap.add_argument("--verbose", "-v", action="store_true")
    args = ap.parse_args()

    def expand(p):
        if os.path.isdir(p):
            out = []
            for root, _, files in os.walk(p):
                out.extend(os.path.join(root, f) for f in files if f.endswith(".md"))
            return out
        return [p]

    paths = [q for p in (args.paths or ["docs/docs", PLAYGROUND, LANGUAGE_JSON]) for q in expand(p)]
    paths.sort()

    quad = os.path.abspath(args.quad)
    if not os.path.exists(quad):
        sys.exit(f"check_docs: no quad driver at {quad} (run `make debug` first)")

    blocks = []
    for path in paths:
        # The nearest declaration-only block above, for `doccheck: continues` to build on.
        context = ""
        preamble = page_context(path)
        setup = page_setup(path)
        for block in find_blocks(path):
            if path.endswith(".json"):   # its context came with it
                if block.context:
                    block.markers.add("continues")
                blocks.append(block)
                continue
            block.context, block.preamble, block.setup = context, preamble, setup
            blocks.append(block)
            if not block.markers & {"skip", "continues"} and is_declarations_only(block.body):
                context = block.body

    checked = failed = marked = fragments = compared = uncompared = prose = 0
    # The work is in the compiler's processes, so threads are enough. Reported in page order.
    with concurrent.futures.ThreadPoolExecutor(max(args.jobs, 1)) as pool:
        for block, r in zip(blocks, pool.map(lambda b: check(quad, b, args.run), blocks)):
            compared += r.compared
            uncompared += r.uncompared
            prose += len(r.prose)
            if args.verbose:
                for line in r.prose:
                    print(f"{block.path}:{line}: read as prose, not compared")
            if r.status == "skip":
                if "skip" in block.markers:
                    marked += 1
                else:
                    fragments += 1
                continue
            checked += 1
            if r.status == "fail":
                failed += 1
                for line, message in r.failures:
                    print(f"{block.path}:{line}: FAIL")
                    for text in message.splitlines():
                        print(f"    {text}")
            elif args.verbose:
                print(f"{block.path}:{block.line}: ok" + (f"\n    {r.detail}" if r.detail else ""))

    verb = "checked" if not args.run else "compiled and ran"
    print(f"check_docs: {verb} {checked} block(s), {failed} failed, {marked + fragments} skipped "
          f"({marked} marked skip, {fragments} fragments)")
    if args.run:
        print(f"check_docs: compared {compared} documented result(s); {uncompared} opted out "
              f"(no-compare, compile-only), {prose} comment(s) on printing lines read as prose")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
