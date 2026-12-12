# Voish 1.1.0 verification — 2026-12-11

VERIFIED on Linux with GNU Bash 5.3.20(1)-release as the behavioral reference.
These results describe the included tests, not complete Bash compatibility.

## Results

| Check | Result |
| --- | --- |
| Clean C11/O2 build, `-Wall -Wextra -Wpedantic` | Passed, no source warnings |
| Bash differential suite, 218 cases | 187 pass, 0 fail, 25 expected differences, 6 unsupported |
| Heredoc/redirection subset | 20 pass |
| Adversarial inputs | 163 completed without crashes, hangs, or sanitizer findings |
| Interactive PTY checks | 10 pass |
| Noninteractive startup smoke checks | Command, script, and stdin modes skip config/profile/history effects |
| AddressSanitizer + UndefinedBehaviorSanitizer, leak detection enabled | Differential and adversarial suites passed |
| Separate O3/LTO/stripped executable | Differential and runtime suites passed |

The 25 expected differences comprise 24 diagnostics whose wording differs and
one retained behavior: immediate same-line alias expansion. Diagnostic cases
must still match stdout, exit status, filesystem effects, timeout state, and
whether stderr is present. Unsupported cases are reported separately and do not
count as compatible. Unexpected timeouts or signal deaths fail, except the
explicit unsupported signal-trap probe that intentionally sends SIGUSR1.

The original 160-case baseline exposed 56 failures. The suite was expanded while
repairing components; its final counts therefore use a larger denominator.

## Method and scope

Each shell receives a separate temporary working directory and HOME, a controlled
environment and locale, and the same input. The harness captures stdout, stderr,
status, file bytes, symlink targets, and permission modes. Tests observe exported
variables through child commands and verify that private/temporary/local values
remain scoped. Temporary root paths and stdin executable names are normalized.
The original batch script's `ls` fixture timestamps are fixed for comparison.

Every differential execution has a five-second timeout and process-group cleanup.
All seven existing `.voish` regression scripts run through this harness; their
historical fixed `/tmp` filenames are rewritten inside isolated fixture copies.
Original scripts are retained. Empty historical C test files provide no coverage.

PTY tests cover queued input, multiline cancellation, foreground Ctrl-C,
Ctrl-Z/bg/fg, filename completion with spaces, bracketed paste, restored terminal
flags, history mode 0600, and rejection of history symlinks/FIFOs. Adversarial
tests include malformed grammar, deep expansion/recursion, arithmetic overflow,
huge exponents, large substitution output, and function replacement/unsetting.

## Resource measurements

VERIFIED for the default O2 executable on this host, using 60 fresh `-c ':'`
processes; timings include Python process creation and waiting and are not a
portable latency guarantee:

| Measurement | Value |
| --- | --- |
| Startup median | 1.756 ms |
| Startup p95 | 2.513 ms |
| Interactive idle RSS | 2,028 KiB |
| Idle CPU over 250 ms | 0 scheduler ticks |
| Idle child processes | 0 |
| Idle descriptors | stdin, stdout, stderr only; no sockets |
| Default executable | 161,672 bytes |
| Dynamic dependencies | libc and system ELF loader |

The separate O3/LTO executable measured 1.567 ms median, 1.647 ms p95,
2,040 KiB idle RSS, and 159,144 bytes. Its idle process/CPU/descriptor checks also
passed. The default workspace executable remains the O2 build.

Source review confirms no runtime network client, telemetry, daemon, persistent
helper, or automatic Bash retry. Completion directory scans occur on Tab.
Noninteractive startup skips prompt/history/config work; explicit login mode
still reads profiles. External commands and user startup files can run their own
programs. No shell default was changed; no installation, commit, or push occurred.

The preceding statement records the original runtime audit. Source publication
preparation is recorded separately below.

## Reproduce

```sh
make clean
make -j2
make test
make test-heredoc
make test-runtime
make test-sanitize
```

For machine-readable results:

```sh
python3 tests/compatibility.py --json /tmp/opencode/voish-final.json
python3 tests/runtime.py --json /tmp/opencode/voish-runtime-final.json
```

Use any writable report path when `/tmp/opencode` is unavailable. Fixtures prefer
that directory when present, otherwise the standard temporary directory. Build
requirements are a C11 compiler, make and libc; tests additionally use Python 3
standard library, Bash, and common Linux utilities. Sanitizers are test-only.
`make release` provides the O3/LTO/stripped build; LTO may report serial worker
compilation depending on compiler configuration.

## Repairs and changed files

CONFIRMED root causes and architecture decisions are recorded in
[tests/AUDIT.md](tests/AUDIT.md). The principal repairs are:

- `src/environment.c`, `include/voish.h`: separate shell values and export
  attributes, including local and temporary restoration.
- `src/parser.c`, `src/arithmetic.c`: deferred expansion/heredocs, lexer-based
  input completeness, quoting/splitting/globbing repairs, bounded lazy arithmetic
  and parameter expansion.
- `src/shell.c`, `src/executor.c`: validate without effects, isolate all pipeline
  stages, preserve flow/status, stream scripts without inherited stdio offsets,
  close saved/script descriptors on exec, preserve `exec` redirections, and remove
  superseded migration code.
- `src/builtins.c`, `src/jobs.c`: positional/source/function scope, read/wait,
  break/continue, EXIT status, completed-job status and foreground recovery.
- `src/main.c`, `src/terminal.c`: interactive-only initialization, typeahead,
  cancellation, signal handling, and terminal restoration.
- `src/history.c`, `src/completion.c`: private safe history access/compaction,
  reject nonregular history inputs, preserve completion directory metadata and
  escape inserted filename characters.
- `Makefile`, `tests/compatibility.py`, `tests/runtime.py`: centralized isolated
  regressions, sanitizer and PTY/resource targets.
- `README.md`, `BUILD-VERIFICATION.md`, `tests/AUDIT.md`: supported scope,
  decisions, measurements, and review evidence.

## Deliberate boundaries

Arrays, process substitution, arbitrary descriptor redirection, non-EXIT signal
traps, arithmetic commands, and C-style arithmetic loops remain unsupported.
Invoke Bash explicitly for those scripts. Options, expansion combinations, job
control, locale behavior, error wording and resource limits are not exhaustively
Bash-compatible. Interactive and resource checks are Linux-specific. Allocation,
fork, disk-full and terminal-driver failures were source-reviewed rather than
exhaustively fault-injected. These limits remain explicit and are not counted as
passing feature implementations.

## Source publication checks — 2026-12-11

VERIFIED before the initial GitHub publication on Arch Linux x86-64, using
GCC 16.2.1 and GNU Make 4.4.1:

- All 14 C source/header hashes match the implementation before packaging.
- A fresh, isolated default build succeeds without source warnings; the version
  reports `voish 1.1.0`, and command/variable/pipeline smoke checks succeed.
- All 163 adversarial runtime cases complete without a crash or hang.
- `DESTDIR` installation creates the expected executable with mode 0755;
  matching uninstallation removes it from the staging directory.
- The optional O3/LTO release build succeeds and reports the correct version.
  GCC emits the informational serial-LTRANS worker warning already noted above.
- Full GPL v3 license text matches the GitHub canonical GPL-3.0 license text
  after whitespace normalization.
- The publication index contains 33 text files. Executables, object files,
  Python caches, local credential files, and workflows are excluded. Scanning
  found no private-key, GitHub/provider-token, credential-URL, or personal-home
  path patterns in the indexed contents.

Make recipes in these publication checks explicitly use the installed Voish.
The Makefile default now uses `/bin/sh`; no runtime C code was changed. The
full Bash differential and PTY results at the top are the earlier implementation
verification, not additional reruns during packaging. Other Linux distributions,
architectures, WSL, and non-Linux operating systems were not tested here.

## Multiline editor fix — 2026-12-13

VERIFIED: the previous installed binary duplicates the first two rows after a
three-line paste in the new PTY screen test. The repaired editor tracks display
rows/columns independently from buffer byte offsets, moves the cursor directly
for unchanged input, and paints a bounded visible viewport only on content or
viewport changes. Paste framing is drained even when the input limit is reached.

- Default C11/O2 and separate O3/LTO builds pass 13 screen scenarios from
  `make test-terminal`, including sustained arrow repeat, mixed editing,
  Unicode/tabs, multiline history/completion, exact margins, large pastes and
  over-capacity paste framing.
- ASan/UBSan with leak detection pass those same scenarios, 163 adversarial
  inputs, and the differential suite (187 pass, 0 fail, 25 expected differences,
  6 unsupported). The original ten runtime PTY checks also pass.
- Default binary: 166,160 bytes, versus 161,672 previously; no new linked
  libraries. Idle RSS: 2,028 KiB; zero child processes, sockets or CPU ticks over
  the 250ms observation. Startup median in 60 samples was 2.277 ms; concurrent
  verification load makes comparison with historical timings inconclusive.
- Twenty arrow movements on a three-line input write 80 bytes instead of 2,300
  bytes, a 96.5% reduction in terminal output for that case.

The tested O2 binary was installed atomically at `/usr/local/bin/voish`; its
previous version was backed up under `/root/voish-backups/20261213-005003/`.
Existing shell processes keep their original executable until replaced or
closed. Source synchronization and README updates are recorded below.

## Source synchronization and installation guide — 2026-12-13

VERIFIED: README describes the shell's functions, editing keys, startup files,
source builds, installation/removal, updates, and the purpose of each test
target. It includes exactly 20 distinct distribution recipes. Local Markdown
links/anchors and GitHub-rendered tables were checked. These recipes do not
extend the tested OS matrix: direct execution remains Arch Linux x86-64 only.

CONFIRMED: a pre-publication test rerun exposed a timing-sensitive assertion in
the new PTY harness: command completion was assumed after 40ms without output.
The capacity recovery check now waits for its actual output marker with the
existing overall timeout, rather than assuming completion from output silence.
The runtime binary is unchanged by this test synchronization adjustment.
