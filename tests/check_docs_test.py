#!/usr/bin/env python3
"""Tests for tools/check_docs.py: which comments are results, and that a wrong one is caught.

Usage: check_docs_test.py [path to quad]   (default: dist/bin/quad)
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHECK_DOCS = os.path.join(ROOT, "tools", "check_docs.py")
QUAD = os.path.join(ROOT, "dist", "bin", "quad")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True

import check_docs  # noqa: E402


def results(body, fragment=False):
    """(line, kind, text) of each documented result in a block, and the lines read as prose."""
    lines = body.splitlines()
    regions = check_docs.Regions(lines, inside_main=fragment)
    found, prose = check_docs.find_results(lines, regions, not fragment)
    return [(e.line, e.kind, e.text) for e in found], prose


class Reading(unittest.TestCase):
    def test_printed(self):
        for text, want in {
            "42": "42",
            "3 (truncates)": "3",
            "0 -- a real Point": "0",
            "10 — untouched": "10",
            "3, not 4": "3",
            "2.50": "2.50",
            '"Hello, World!"': "Hello, World!",
            r'"int:42\n" (its own newline)': "int:42\n",
            "20 then 10 (20 set aside)": "20\n10",
            '0 then "" (the empty string)': "0\n",
            "5 * 5 = 25": "25",
            "(5+1)*10 = 60": "60",
            "30 (5+10=15, 15*2=30)": "30",
            "1 2 3": "1 2 3",
            "0 1 2, one per line": "0\n1\n2",
            '"a":1,"b":2': '"a":1,"b":2',
            '{"a":1}': '{"a":1}',
            "[1,2,3]": "[1,2,3]",
            "25, 25": "25\n25",
        }.items():
            self.assertIn(want, check_docs.parse_printed(text) or [], text)

    def test_prose(self):
        for text in ("decimal", "This prints a greeting", "e.g. 1700000000", "Works: x is in scope",
                     "64-byte aligned buf", "8 raw bytes", "1/3 2/3 2/3", "\\n is newline",
                     "first element", "b", "(x2-x1)^2", "0o755", "-> 3", ""):
            self.assertIsNone(check_docs.parse_printed(text), text)
            self.assertIsNone(check_docs.parse_stack(text), text)

    def test_where_results_may_stand(self):
        found, prose = results('''\
const Limit = 10   // 10
struct P {
	x:i64 = 1      // 1
}
fn f( -- n:i64) {
	1              // 1
}
fn main() {
	f print nl     // 1
	P {
		x = 5      // 5
	} <<x print nl // 5
	"http://a" print nl
	2 print nl     // the number two
	// 3
	f if {         // 1
	}
	// Output: 1 5 2
}
// Output:
// 1
// 5
''')
        self.assertEqual(found, [
            (5, "stack", "1"), (8, "printed", "1"), (11, "printed", "5"),
            (17, "output", "1 5 2"), (19, "output", "1\n5")])
        self.assertEqual(prose, [13])

    def test_stack_and_output_on_one_line(self):
        found, _ = results("print   // Pop & print Stack: [1, 2]     Output: 3", fragment=True)
        self.assertEqual(found, [(0, "stack", "[1, 2]"), (0, "printed", "3")])

    def test_calls_print_only_when_the_comment_says_so(self):
        self.assertEqual(results("greet call  // prints: Hello", True)[0],
                         [(0, "printed", "prints: Hello")])
        self.assertEqual(results("greet call  // 1", True)[0], [(0, "stack", "1")])


class Checking(unittest.TestCase):
    """End to end, with the real compiler."""

    def check(self, *blocks):
        with tempfile.TemporaryDirectory() as td:
            page = os.path.join(td, "page.md")
            with open(page, "w", encoding="utf-8") as fh:
                fh.write("\n\n".join(blocks) + "\n")
            cp = subprocess.run([sys.executable, CHECK_DOCS, "--quad", QUAD, "--run", page],
                                capture_output=True, text=True, timeout=300)
            return cp.returncode, cp.stdout.replace(page, "page.md") + cp.stderr

    @staticmethod
    def block(body, before=""):
        return f"{before}```qd\n{body}\n```"

    def assert_passes(self, compared, *blocks):
        rc, out = self.check(*blocks)
        self.assertEqual(rc, 0, out)
        self.assertIn(f"compared {compared} documented result(s)", out)
        return out

    def assert_fails(self, body, line, expected, actual):
        rc, out = self.check(self.block(body))
        self.assertEqual(rc, 1, out)
        self.assertIn(f"page.md:{line}: FAIL", out)
        self.assertRegex(out, r"expected: " + re.escape(expected) + r"\n")
        self.assertRegex(out, r"actual:   " + re.escape(actual) + r"\n")

    def test_right_results_pass(self):
        self.assert_passes(
            15,
            self.block('''\
fn show(n:i64 -- ) { print nl }
fn twice(n:i64 -- r:i64) {
	2 *
}
fn main() {
	1 2 3          // Stack: [1, 2, 3]
	drop           // Stack: [1, 2]
	print nl       // 2
	print nl       // 1
	// Stack: []
	7 show         // prints: 7
	"a b" print nl // "a b"
	1 2 print nl print nl  // 2 then 1
	0 3 1 for i { i print nl }
	// Output: 0 1 2, one per line
}'''),
            self.block('3 4 + // 7\n3.0 4 / // 0.75\n"a b" // "a b"'),
            self.block("[1 2 3] fn { dup * } map  // [1 4 9]"),
            self.block("struct P { x:i64 }\n\nP { x = 3 } -> p\np <<x // 3"),
            self.block('use strings\n\n"ab" strings::upper print // "AB"'),
        )

    def test_wrong_printed_result(self):
        self.assert_fails("fn main() {\n\n\t40 2 + print nl  // 43\n}", 4, "43", "42")

    def test_wrong_result_in_a_fragment_that_prints(self):
        self.assert_fails("3 4 + print  // 8", 2, "8", "7")

    def test_wrong_stack_result(self):
        self.assert_fails("1 2 swap  // 1 2", 2, "1 2", "int:2 int:1")

    def test_a_string_is_not_a_number(self):
        self.assert_fails("42 cast<str>  // 42", 2, "42", "string:42")

    def test_wrong_array(self):
        self.assert_fails("[1 2] fn { dup * } map  // [1 5]", 2, "[1 5]", "ptr:[1 4]")

    def test_stack_must_be_all_of_it(self):
        rc, out = self.check(self.block("1 2 3 drop  // Stack: [2]"))
        self.assertEqual(rc, 1, out)
        self.assertIn("there is more on the stack", out)

    def test_wrong_program_output(self):
        self.assert_fails('fn main() {\n\t"a" print nl\n}\n// Output:\n// b', 5, "b", "a")

    def test_line_that_never_runs(self):
        rc, out = self.check(self.block("fn main() {\n\t0 if {\n\t\t1 print nl  // 1\n\t}\n}"))
        self.assertEqual(rc, 1, out)
        self.assertIn("page.md:4: FAIL", out)
        self.assertIn("never ran", out)

    def test_no_compare_opts_out_and_is_counted(self):
        body = "fn main() {\n\t1 print nl  // 2\n}"
        for block in (self.block(body, "<!-- doccheck: no-compare varies -->\n"),
                      self.block("// doccheck: no-compare varies\n" + body)):
            out = self.assert_passes(0, block)
            self.assertIn("1 opted out", out)

    def test_no_compare_goes_with_continues(self):
        out = self.assert_passes(
            0, self.block("fn one( -- n:i64) { 1 }"),
            self.block("fn main() {\n\tone print nl  // 2\n}",
                       "<!-- doccheck: continues -->\n<!-- doccheck: no-compare varies -->\n"))
        self.assertIn("compiled and ran 2 block(s)", out)

    def test_continues_can_be_a_fragment(self):
        self.assert_passes(1, self.block("enum Color { Red Green }"),
                           self.block("Color::Green print nl  // 1", "<!-- doccheck: continues -->\n"))

    def check_page(self, text, name="page.html"):
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, name)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            r = subprocess.run([sys.executable, CHECK_DOCS, "--quad", QUAD, "--run", path],
                               capture_output=True, encoding="utf-8", cwd=ROOT)
        return r.returncode, r.stdout + r.stderr

    def test_playground_examples(self):
        good = 'good: `fn main() {\n\t"a\\\\n" print  // "a\\\\n"\n}`,\n'
        bad = "bad: `def f(n:i64) {\n}\nfn main() {\n}`,\n"
        rc, out = self.check_page("<script>\nconst examples = {\n" + good + "};\n</script>\n")
        self.assertEqual(rc, 0, out)
        self.assertIn("compiled and ran 1 block(s)", out)
        self.assertIn("compared 1 documented", out)
        rc, out = self.check_page("<script>\nconst examples = {\n" + good + bad + "};\n</script>\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("page.html:6: FAIL", out)
        self.assertIn("requires '--' separator", out)

    def test_json_examples(self):
        def page(*examples):
            return json.dumps({"name": "x", "keywords": [
                {"name": "a", "examples": ["1 2 +"]},
                {"name": "b", "context": ["use math", "struct P { x:f64 }"],
                 "setup": ["P { x = 4.0 } -> Pt"], "examples": list(examples)},
            ]}, indent=2)
        good = ["Pt <<x math::sqrt  // 2.0", "def get(p:P -- x:f64) { p <<x }"]
        rc, out = self.check_page(page(*good), "page.json")
        self.assertEqual(rc, 0, out)
        self.assertIn("compiled and ran 3 block(s)", out)
        self.assertIn("compared 1 documented", out)
        text = page(*good, "Pt @x", "Pt <<x  // 5.0")
        rc, out = self.check_page(text, "page.json")
        self.assertEqual(rc, 1, out)
        for bad in ("Pt @x", "// 5.0"):   # a fragment that states no result is compiled too
            line = next(n for n, s in enumerate(text.splitlines(), 1) if bad in s)
            self.assertIn(f"page.json:{line}: FAIL", out)
        self.assertIn("2 failed", out)

    def test_json_without_examples(self):
        rc, out = self.check_page('{"keywords": []}', "page.json")
        self.assertEqual(rc, 1, out)
        self.assertIn("no `examples`", out)

    def test_html_without_examples(self):
        rc, out = self.check_page("<p>nothing</p>\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("no `const examples", out)

    def test_skips_are_counted(self):
        out = self.assert_passes(
            0, self.block("x y +  // sum"),
            self.block("nonsense  // 7", "<!-- doccheck: skip made up -->\n"))
        self.assertIn("2 skipped (1 marked skip, 1 fragments)", out)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        QUAD = os.path.abspath(sys.argv.pop(1))
    unittest.main()
