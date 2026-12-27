#!/usr/bin/env python3
"""Tests for tools/check_wrap_vulns.py: what it reports, and that an audit that failed isn't green.

The databases are replaced with canned replies, so this needs no network.

Usage: check_wrap_vulns_test.py
"""

import contextlib
import io
import os
import sys
import tempfile
import unittest
import urllib.parse
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True

import check_wrap_vulns  # noqa: E402

COMMIT = "0123456789abcdef0123456789abcdef01234567"
GIT = f"[wrap-git]\nurl = https://example.com/lib.git\nrevision = {COMMIT}\n"
FILE = "[wrap-file]\ndirectory = lib-1.0\n"


def nvd(*ids):
    """An NVD reply with these CVEs."""
    return {"vulnerabilities": [
        {"cve": {"id": i, "descriptions": [{"lang": "en", "value": f"about {i}"}]}} for i in ids]}


class Audit(unittest.TestCase):
    def audit(self, wraps, replies, reviewed=None):
        """Run main() on {name: contents}, each fetch taking the next reply (raised if an exception).

        Returns the exit status and the output; self.requests has the (url, body) of each fetch.
        """
        self.requests = []
        replies = iter(replies)

        def fetch(url, body=None):
            # A copy: query_osv changes the body it sent to ask for the next page.
            self.requests.append((url, None if body is None else dict(body)))
            reply = next(replies, None)
            if reply is None:
                self.fail(f"unexpected request: {url} {body}")
            if isinstance(reply, Exception):
                raise reply
            return reply

        out = io.StringIO()
        with tempfile.TemporaryDirectory() as work:
            paths = []
            for name, contents in wraps.items():
                paths.append(os.path.join(work, name + ".wrap"))
                with open(paths[-1], "w", encoding="utf-8") as f:
                    f.write(contents)
            with mock.patch.object(check_wrap_vulns, "fetch", fetch), \
                    mock.patch.object(check_wrap_vulns, "REVIEWED", reviewed or {}), \
                    mock.patch.object(sys, "argv", ["check_wrap_vulns.py", *paths]), \
                    contextlib.redirect_stdout(out):
                status = check_wrap_vulns.main()
        self.assertIsNone(next(replies, None), "a reply was never asked for")
        return status, out.getvalue()

    def test_git_nothing_known(self):
        status, out = self.audit({"lib": GIT}, [{}])
        self.assertEqual(status, 0, out)
        self.assertIn("lib.wrap: none known", out)
        self.assertEqual(self.requests, [(check_wrap_vulns.OSV_URL, {"commit": COMMIT})])

    def test_git_second_page(self):
        status, out = self.audit({"lib": GIT}, [
            {"next_page_token": "page2"},
            {"vulns": [{"id": "OSV-2026-1", "summary": "overflow"}]},
        ])
        self.assertEqual(status, 1, out)
        self.assertIn("OSV-2026-1: overflow", out)
        self.assertEqual([body for _, body in self.requests],
                         [{"commit": COMMIT}, {"commit": COMMIT, "page_token": "page2"}])

    def test_git_first_page_is_kept(self):
        status, out = self.audit({"lib": GIT}, [
            {"vulns": [{"id": "OSV-2026-1", "details": "no summary"}], "next_page_token": "page2"},
            {},
        ])
        self.assertEqual(status, 1, out)
        self.assertIn("OSV-2026-1: no summary", out)

    def test_revision_not_a_commit(self):
        for revision in ("main", "v1.0", COMMIT[:12], "g" * 40):
            with self.subTest(revision):
                status, out = self.audit({"lib": GIT.replace(COMMIT, revision)}, [])
                self.assertEqual(status, 2, out)
                self.assertIn("NOT CHECKED", out)

    def test_file_nothing_known(self):
        status, out = self.audit({"lib": FILE}, [nvd()])
        self.assertEqual(status, 0, out)
        self.assertIn("lib.wrap: none known", out)
        self.assertEqual(self.requests, [(check_wrap_vulns.NVD_URL + "?keywordSearch=lib", None)])

    def test_file_every_keyword_is_searched(self):
        status, out = self.audit({"mpdecimal": FILE}, [nvd(), nvd("CVE-2026-1")])
        self.assertEqual(status, 1, out)
        self.assertIn("CVE-2026-1: about CVE-2026-1", out)
        asked = [urllib.parse.parse_qs(urllib.parse.urlsplit(url).query)["keywordSearch"]
                 for url, _ in self.requests]
        self.assertEqual(asked, [["mpdecimal"], ["libmpdec"]])

    def test_file_reviewed(self):
        reviewed = {"lib": {"CVE-2026-1": "fixed in 0.9"}}
        status, out = self.audit({"lib": FILE}, [nvd("CVE-2026-1")], reviewed)
        self.assertEqual(status, 0, out)
        self.assertNotIn("CVE-2026-1", out)

        status, out = self.audit({"lib": FILE}, [nvd("CVE-2026-1", "CVE-2026-2")], reviewed)
        self.assertEqual(status, 1, out)
        self.assertNotIn("CVE-2026-1", out)
        self.assertIn("CVE-2026-2", out)

    def test_file_reviewed_for_another_wrap(self):
        status, out = self.audit({"lib": FILE}, [nvd("CVE-2026-1")],
                                 {"other": {"CVE-2026-1": "not built"}})
        self.assertEqual(status, 1, out)
        self.assertIn("CVE-2026-1", out)

    def test_lookup_fails(self):
        for wrap in (GIT, FILE):
            with self.subTest(wrap):
                status, out = self.audit({"lib": wrap}, [OSError("no route")])
                self.assertEqual(status, 2, out)
                self.assertIn("lib.wrap: NOT CHECKED", out)

    def test_second_page_fails(self):
        status, out = self.audit({"lib": GIT}, [{"next_page_token": "page2"}, OSError("no route")])
        self.assertEqual(status, 2, out)
        self.assertIn("NOT CHECKED", out)

    def test_nvd_reply_without_results(self):
        status, out = self.audit({"lib": FILE}, [{"message": "try later"}])
        self.assertEqual(status, 2, out)
        self.assertIn("NOT CHECKED", out)

    def test_not_a_wrap(self):
        status, out = self.audit({"lib": "[provide]\nlib = lib_dep\n"}, [])
        self.assertEqual(status, 2, out)
        self.assertIn("NOT CHECKED", out)

    def test_failure_does_not_stop_the_audit(self):
        status, out = self.audit({"a": GIT, "b": GIT}, [OSError("no route"), {}])
        self.assertEqual(status, 2, out)
        self.assertIn("a.wrap: NOT CHECKED", out)
        self.assertIn("b.wrap: none known", out)

        # Something found outranks something unchecked.
        status, out = self.audit({"a": GIT, "b": GIT},
                                 [OSError("no route"), {"vulns": [{"id": "OSV-2026-1"}]}])
        self.assertEqual(status, 1, out)
        self.assertIn("a.wrap: NOT CHECKED", out)
        self.assertIn("OSV-2026-1", out)


if __name__ == "__main__":
    unittest.main()
