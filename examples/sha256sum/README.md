# sha256sum

Compute SHA-256 hash of files, or of standard input.

## Run

```bash
quad run sha256sum.qd -- FILE...
quad run sha256sum.qd < input.txt
quad run sha256sum.qd -- -c SHA256SUMS
```

## Features

- `crypto::sha256` over a file's bytes, read whole with `io::read_file`, standard
  input the same way from `/dev/stdin`
- Checking a checksum file split with `strings::lines`, each kind of report a word of its own
- Command-line flags with `flag::either`, read once into globals
- An unknown option is refused with exit status 1; short flags are given one by one, `-b -z` and not `-bz`
- Stack code throughout: no `def`, and no local but the flags' globals and a failure count
