# Contributing to Voish

Open an issue for a reproducible bug, or send a pull request with a focused
change. Include the Linux distribution, architecture, compiler version, Voish
version, the command that failed, and the expected and actual behavior. Remove
credentials and private file contents from examples.

## Build and check locally

```sh
make -j2
make test
make test-heredoc
make test-runtime
make test-terminal
make test-sanitize
```

The build needs a C11 compiler, GNU Make, and libc development headers. Tests
also need Python 3, Bash, and common Linux utilities; the sanitizer target needs
compiler sanitizer support. There are no third-party Python packages to install.

`tests/compatibility.py` compares Voish with Bash in isolated temporary
directories. Bash is a test reference, not a runtime fallback for failed Voish
commands. Expected diagnostic differences and unsupported features are reported
separately from passing cases.

`tests/runtime.py` checks malformed inputs, interactive terminal behavior, and
Linux process/resource usage. Its full mode requires `/proc`, `ldd`, and working
pseudoterminals. Run the harnesses instead of invoking the legacy `.voish`
fixtures directly: the harness isolates their historical temporary filenames.

`tests/terminal_rendering.py` checks screen contents and cursor positions over
a PTY, including multiline paste, sustained arrow repeat, wrapping, UTF-8,
editing, history, completion and paste capacity. Its small VT screen model uses
only the Python standard library and is not part of the shell binary.

The repository intentionally has no GitHub Actions workflows. Run checks
manually and include the relevant results in your pull request. Historical
results and their limits are in [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md)
and [tests/AUDIT.md](tests/AUDIT.md).

## Scope and style

- Follow the surrounding C style and preserve warning-free compilation.
- Keep runtime dependencies minimal and preserve terminal/process cleanup.
- Add a regression case when fixing shell behavior. Exercise stdout, stderr,
  exit status, and filesystem or environment effects where relevant.
- Document unsupported syntax; do not silently retry commands in another shell.
- Keep generated binaries, object files, caches, credentials, and local reports
  out of commits.

By contributing, you agree that your contribution is licensed under the
project's GPL-3.0-only license. See [LICENSE](LICENSE).
