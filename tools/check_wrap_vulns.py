#!/usr/bin/env python3
"""Look up the pinned Meson wraps in public vulnerability databases.

Neither Dependabot nor the usual audit tools read subprojects/*.wrap, so nothing
else watches these dependencies.

  - wrap-git:  the pinned commit is looked up in OSV (https://osv.dev).
  - wrap-file: a tarball has no commit to look up, so NVD is searched for CVEs
    mentioning the project by name. That search ignores versions: read each hit,
    and list it in REVIEWED if it does not affect the pinned version.

OSV answers the same for a commit with no known vulnerability and for a
repository it does not index, so "none known" is not proof that there are none.

Needs network access, which is why it is not part of `make tests`.

Usage: tools/check_wrap_vulns.py [WRAP...]    (default: subprojects/*.wrap)
Exit status: 0 nothing known, 1 vulnerabilities found, 2 a wrap was not checked.
"""

import configparser
import glob
import json
import os
import sys
import time
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

OSV_URL = "https://api.osv.dev/v1/query"
NVD_URL = "https://services.nvd.nist.gov/rest/json/cves/2.0"

# Names to search NVD for, where the wrap's own name is not enough.
NVD_KEYWORDS = {"mpdecimal": ["mpdecimal", "libmpdec"]}

# CVEs an NVD search returns that do not affect the pinned version, by wrap name:
# {"name": {"CVE-...": "why not"}}. Revisit them when the wrap is updated.
REVIEWED = {}

ATTEMPTS = 3


def fetch(url, body=None):
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"})
    for attempt in range(1, ATTEMPTS + 1):
        try:
            with urllib.request.urlopen(request, timeout=15) as response:
                return json.load(response)
        except (OSError, ValueError):
            if attempt == ATTEMPTS:
                raise
            time.sleep(3 * attempt)


def query_osv(commit):
    found = {}
    body = {"commit": commit}
    while True:
        reply = fetch(OSV_URL, body)
        for vuln in reply.get("vulns", []):
            found[vuln["id"]] = vuln.get("summary") or vuln.get("details", "")
        if not reply.get("next_page_token"):
            return found
        body["page_token"] = reply["next_page_token"]


def query_nvd(name):
    found = {}
    for keyword in NVD_KEYWORDS.get(name, [name]):
        reply = fetch(NVD_URL + "?" + urllib.parse.urlencode({"keywordSearch": keyword}))
        for item in reply["vulnerabilities"]:
            cve = item["cve"]
            if cve["id"] not in REVIEWED.get(name, {}):
                found[cve["id"]] = cve["descriptions"][0]["value"]
    return found


def check(path):
    """Return (what was looked up, {id: description})."""
    name = os.path.splitext(os.path.basename(path))[0]
    wrap = configparser.ConfigParser(interpolation=None)
    with open(path, encoding="utf-8") as f:
        wrap.read_file(f)
    if wrap.has_section("wrap-git"):
        commit = wrap["wrap-git"]["revision"]
        if len(commit) != 40 or set(commit) - set("0123456789abcdef"):
            raise ValueError(f"revision is not a full commit SHA: {commit}")
        return f"OSV, commit {commit[:12]}", query_osv(commit)
    if wrap.has_section("wrap-file"):
        return f"NVD, by name, for {wrap['wrap-file']['directory']}", query_nvd(name)
    raise ValueError("neither a wrap-git nor a wrap-file")


def main():
    paths = sys.argv[1:] or sorted(glob.glob(os.path.join(ROOT, "subprojects", "*.wrap")))
    if not paths:
        print("no wraps found", file=sys.stderr)
        return 2

    vulnerable = unchecked = False
    for path in paths:
        label = os.path.basename(path)
        try:
            source, found = check(path)
        except (OSError, ValueError, KeyError, configparser.Error) as e:
            print(f"{label}: NOT CHECKED: {e!r}")
            unchecked = True
            continue
        print(f"{label}: {len(found) or 'none'} known ({source})")
        for vuln_id, text in sorted(found.items()):
            print(f"  {vuln_id}: {' '.join(text.split())[:200]}")
        vulnerable = vulnerable or bool(found)
    return 1 if vulnerable else 2 if unchecked else 0


if __name__ == "__main__":
    sys.exit(main())
