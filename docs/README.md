# Documentation

Quadrate documentation built with [ProperDocs](https://properdocs.org/), the maintained
fork of MkDocs 1.x.

## Setup

```bash
cd docs
python -m venv .venv
source .venv/bin/activate
pip install --require-hashes -r requirements.lock
pip install --no-deps --no-build-isolation -e pygments-quadrate
```

`requirements.lock` pins every package the build uses, transitive ones and
setuptools included, with hashes. The docs site is built from exactly those
versions, so nothing PyPI serves on the day of a build reaches the live site.
To add or upgrade a dependency, edit `requirements.in` and regenerate the lock:

```bash
pip install pip-tools
pip-compile --generate-hashes --allow-unsafe --strip-extras -o requirements.lock requirements.in            # keep current pins
pip-compile --generate-hashes --allow-unsafe --strip-extras --upgrade -o requirements.lock requirements.in  # take new releases
```

`make docsaudit` from the repository root looks the packages pinned in both locks up
in public vulnerability databases. It installs `pip-audit` and its dependencies from
`audit-requirements.lock` into `build/docsaudit-venv`, so only Python 3 and network
access are needed. CI runs it weekly and on pull requests that change either lock. To
upgrade `pip-audit` and its dependencies, edit
`audit-requirements.in` and regenerate that lock with the same Python version as the
workflow:

```bash
pip-compile --generate-hashes --allow-unsafe --strip-extras --upgrade -o audit-requirements.lock audit-requirements.in
```

## Development

```bash
properdocs serve    # http://127.0.0.1:8000
```

## Build

```bash
properdocs build --strict    # Output in site/
```

`--strict` is what CI runs: it turns ProperDocs warnings -- a broken internal link, a
nav entry pointing at a file that does not exist -- into a failed build. `make docs`
from the repository root does the same.

## Examples are checked

`make docscheck` compiles and runs the ```` ```qd ```` and ```` ```quadrate ```` blocks, and compares
the results stated in their comments with what the code does. It does the same with the playground's
example programs (`tools/playground/templates/index.html`), and with the `examples` in
`api/language.json`, where an entry's `context` (declarations) and `setup` (statements) are what its
examples are compiled with. CI runs it. Write a result so that it is
recognised as one:

```qd
40 2 + print nl          // 42
3.99 cast<i64> print nl  // 3 (an explanation may follow the value)
3 day_name print nl      // "Wednesday"
print nl print nl        // 20 then 10
greet                    // prints: Hello
3 4 +                    // 7
1 2 swap                 // Stack: [2, 1]
[1 2 3] fn { dup * } map  // [1 4 9]
// Output: 0 1 2, one per line
```

- After code that prints, the comment is what the line printed. Text goes in quotes. A line that
  prints through a call says `prints:`.
- After other code, it is the value on top of the stack, or several with the top one last.
  `Stack: [...]` is the whole stack.
- `// Output:` on its own line is what was printed since the last result; after the program, it is
  the program's whole output, and may continue on the next comment lines.
- **Anything else is prose and is not checked**: `// Wednesday` without quotes, `// first element`.

For output that changes from run to run (a time, a random value, an address, the order of a map),
write prose, `// e.g. 1700000000`, or put a marker above the block:

```html
<!-- doccheck: no-compare the ids are random -->
```

The last lines of the report count the results compared, the ones opted out, and the blocks
skipped. `python3 tools/check_docs.py --run -v docs/docs/learn/2-stack` checks part of the docs and
lists the comments on printing lines it read as prose. The header of `tools/check_docs.py` has the
full rules and the other markers (`skip`, `compile-only`, `expect-error`, `continues`).

## Deployment

`.github/workflows/docs.yml` builds the site on every push to `master` that touches
`docs/`, and deploys it to GitHub Pages. Pull requests get the build without the
deploy, so a broken site is caught before it merges.

The workflow needs two things set once in the repository settings, and cannot set
them itself:

1. **Settings -> Pages -> Build and deployment -> Source: GitHub Actions.**
   With the default "Deploy from a branch" the workflow uploads an artifact that
   nothing publishes.
2. **Settings -> Pages -> Custom domain: `quad.r8.rs`**, plus a DNS CNAME record
   for `quad.r8.rs` pointing at `quadrate-language.github.io`. Until that is done
   the site is reachable at `https://quadrate-language.github.io/quadrate/` --
   every internal link is relative, so it works at either address.

`docs/CNAME` carries the domain into the built site so the setting survives a
redeploy. To publish under a subdomain instead, change that file and `site_url`
in `properdocs.yml` together.

**Before pointing the apex at Pages**: `quad.r8.rs/play/` is the playground, and
that is `tools/playground`, a Go server that runs submitted code in a Docker
sandbox. Pages serves static files only, so whatever host answers `/play/` today
still has to answer it -- either keep the apex where it is and give the docs a
subdomain, or move the playground to one.

## Structure

- `docs/` - Markdown source
- `pygments-quadrate/` - Syntax highlighter
- `gen_docs.sh` - Regenerates `docs/stdlib/*.md` and `api/*.json` from the `///`
  comments in the stdlib `.qd` sources and from `reference.def`. Run it after
  changing a documented signature; the generated files are checked in.
