# Architecture decisions

CONFIRMED: all compiled modules, public types, build targets and existing tests
were inspected. lexer.c, environment.c, signals.c and the C test files were empty.
Bash 5.3 is the local behavioral reference.

CONFIRMED root causes: dry validation expands [[ ]] operands; pipeline parsing
expands stages in the parent; compound pipelines execute their right side in the
parent. All variables use setenv, losing export attributes. Loop/control flags
affect dry parsing. Heredoc text is expanded during source rewriting. Arithmetic
contains unchecked overflow, division and shifts. Parameter trimming copies
unbounded values into small buffers. Command substitution overwrites parent status.
Wait ignores operands and reaped status. Source lacks return and argument scope.
EXIT trap overwrites exit status. Noninteractive startup loads prompt/history data.
Terminal input buffers discard subsequent commands; Ctrl-C loses cancellation.
Completion does on-demand scans but fails to escape filenames. Existing tests
mostly grep stdout and use fixed temporary paths.

Decisions: retain recursive grammar and repair it incrementally; activate the
environment module with explicit export attributes; centralize pipeline isolation
and waiting. Make validation side-effect free. Keep unsupported Bash extensions
explicit: never retry partly executed input silently. No new runtime dependencies.
Central tests compare stdout, stderr, status and file effects in isolated temporary
directories with timeouts. Unknown differences fail. Passing the suite does not
establish full Bash compatibility.

## Decision ledger and implementation review

CONFIRMED: discovery covered every compiled module, header, build target and
existing regression before the component repairs. Local Bash experiments resolved
behavioral questions about exported/local values, pipeline scope, expansion order,
return/wait status, and terminal signals; no external API dependency was added.

| Decision | Alternatives and evidence | Tradeoff |
| --- | --- | --- |
| Retain recursive grammar/evaluator | Replacing it with command-pattern dispatch would lose nested grammar; differential cases exercise nested commands | Incremental repairs preserve structure; grammar completeness still has a small token-level state tracker |
| Private variable/export store | libc environment alone cannot distinguish private values from exported values; environment cases reproduce this | Small linked store for changed names; inherited exports remain in environ |
| Execute raw pipeline token spans in children | Parent expansion and right-stage execution leaked effects in baseline cases | Stage-local expansion and state; process isolation costs a fork per stage |
| Native deferred heredoc tokens | Eager temporary-source rewriting ran substitutions in skipped branches | Bodies expand only during execution; temporary files supply seekable input without pipe-capacity deadlocks |
| Bounded lazy arithmetic/expansion | Old evaluator overflowed and evaluated skipped branches; adversarial nesting caused stack overflow | Explicit depth/size limits, unsigned wrap arithmetic, logarithmic exponentiation |
| Stream scripts without stdio read-ahead | Legacy heredoc batch repeated commands after fork when shared script offsets were rewound | Unbuffered script reads favor correctness and stdin ownership over bulk-read throughput |
| Isolate tests and require full effects comparison | Old grep-only checks missed wrong status/state and used shared /tmp files | Python standard library is a testing dependency only |

VERIFIED review categories and evidence:

| Category | Review result |
| --- | --- |
| Correctness | Differential grammar, expansion, execution and builtin checks pass |
| Architecture | Existing grammar retained; stage scanning separated from execution; disabled migration implementations removed |
| Edge cases | Deep nested variables/arithmetic share depth limits; malformed input and self-modifying functions exercised |
| Error handling | Syntax/expansion failures preserve status and suppress unintended validation side effects; allocation/fork/disk errors source-reviewed |
| Concurrency | Pipeline waiting, background chains, wait operands, stopped jobs and bg/fg exercised |
| Security | History verifies owner and regular-file type; no-follow/nonblocking opens reject symlinks/FIFOs; history mode 0600 |
| Performance | Startup samples, idle CPU/RSS/processes measured; prompt/history initialization limited to interactive sessions |
| Resources | Saved/script descriptors close on exec; idle has only standard descriptors; sanitizer suites pass |
| Compatibility | 218 differential cases classify pass/fail/unsupported/expected difference independently |
| Coverage | Seven legacy scripts, 163 adversarial inputs and ten PTY checks supplement differential cases |
| Maintainability | Empty environment module activated, arithmetic isolated, obsolete pipeline/heredoc/arithmetic blocks removed |
| Hardcoding | Constants are explicit limits; PATH defaults and standard shell files are intentional; test-only temporary paths have portable fallbacks |
| Regression | Default, sanitizer and release builds exercised; retained alias behavior is an explicit expected difference |

VERIFIED: requirements, repository discovery, behavioral research, architecture,
implementation, clean build, relevant tests, regressions, source review and
documented constants have been checked. No failing case remains in the included
suite. This is a bounded review, not a claim of exhaustive Bash behavior or
fault-injection coverage; unsupported features and test limits remain documented.

## Source publication decisions — 2026-12-11

CONFIRMED: the owner selected a public `ditzabcd/voishshell` repository and
GPL-3.0 licensing. Publication includes source, tests, and documentation only.

| Decision | Evidence and reason | Tradeoff |
| --- | --- | --- |
| Preserve the shell implementation | Hashes recorded before packaging cover all C sources and headers | Publication does not add OS ports or new shell behavior |
| Use GPL-3.0-only | Explicit owner choice; full GPL v3 text included in LICENSE and the project license declared in README | Contributions must use compatible terms |
| Ignore binaries, objects, caches, and workflows | Explicit source-only publication requirement | Users compile locally and run checks manually |
| Use `/bin/sh` for Make recipes | Recipes use shell syntax compatible with the standard shell; the default build need not depend specifically on Bash | Bash remains the optional differential-test reference |
| Document Linux as the target | Existing verification is on Arch Linux x86-64; full runtime checks use Linux `/proc` | Other distro recipes are guidance, not tested portability claims |
| Use a repository-local GitHub noreply author address | Publishing the initial source commit does not require exposing a personal email | Global Git identity settings remain unchanged |

VERIFIED: packaging review covers correctness of build instructions, preservation
of the implementation, OS and toolchain boundaries, build/install error handling,
unchanged concurrency, text-only contents and credential-pattern scanning,
preserved performance/resource behavior, test dependencies, contribution guidance,
intentional repository URLs, and the source hashes used to check regressions.

## Multiline terminal editing — 2026-12-13

CONFIRMED: discovery traced `terminal_readline`, raw-mode input, bracketed paste,
UTF-8 boundaries, history, completion output, prompts, and the PTY suite.
The old redraw clears only one physical line and prints the buffer plus its
prefix to position the cursor. Neither operation tracks newline/wrapped rows.

VERIFIED protocol reference: XTerm Control Sequences, CUU/CUD/CHA, ED/EL,
DECAWM, bracketed paste (https://invisible-island.net/xterm/ctlseqs/ctlseqs.html).
CR does not return to the start of a multiline edit; EL does not clear other rows.

| Decision | Reason and evidence | Tradeoff |
| --- | --- | --- |
| Track physical input coordinates and a bounded viewport | Newlines, wrapping and wide characters invalidate byte-count cursor positioning | Layout scans are linear in the bounded input size; no full-screen buffer or runtime library |
| Move the terminal cursor without reprinting unchanged text | Key repeat must not reproduce buffer contents or scroll the screen | Crossing the visible viewport requires a repaint |
| Paint each visible row once; explicitly normalize right-margin wrapping | A byte prefix is not a terminal cursor address | Terminal width is read with ioctl; standard 80x24 fallback only when unavailable |
| Consume complete CSI/SS3 and bracketed-paste framing | Unsupported sequences and over-capacity paste must not leak into editable commands | Input remains limited to VOISH_MAX_INPUT; excess paste bytes are discarded through its terminator |
| Check screen cells and cursor through a small test-only VT model | Existing PTY tests checked execution, not what remained visible | Python standard library only; emulator covers the controls used by these tests |

INFERRED architecture gate: retain the existing editor, buffer and history;
add only local layout state and libc character-width handling. Tests must first
reproduce baseline screen corruption, then verify rendering, execution, editing,
repeat, wrapping, Unicode, capacity and resource behavior on the fix.

VERIFIED: the screen regression fails on the installed pre-fix binary immediately
after three-line paste: the first two lines are displayed twice. The fixed build
passes 13 screen scenarios, including sustained repeat, 100 deterministic mixed
edits, wide/combining characters, tabs, CRLF, exact margins at 20/32/80 columns,
viewport scrolling, history, completion output and over-capacity paste framing.
The same 13 scenarios pass under ASan/UBSan. Differential results remain
187 pass, 0 fail, 6 unsupported and 25 expected differences; 163 adversarial
inputs and the original ten PTY checks also pass.

VERIFIED resource comparison: 20 arrow movements on a three-line input produce
80 bytes of cursor controls instead of 2,300 bytes of redraw output (96.5% less).
The default binary grows from 161,672 to 166,160 bytes, remains libc-only, and
has no idle children, sockets, or CPU ticks during the 250ms observation. Idle
RSS in this run is 2,028 KiB versus 2,020 KiB for the previous installed binary.
Timing samples vary with concurrent compiler/test load; they do not establish
a startup speed improvement.

VERIFIED final review: correctness and regression are covered by screen and
execution tests; architecture retains the buffer/history/editor; edge cases
cover wrapping, UTF-8 and capacity; allocation, locale lifetime, descriptor and
terminal restoration paths were reviewed; signal/job-control checks pass;
paste cannot spill excess bytes into command execution; output and memory remain
bounded; no new process, service or runtime dependency was added. Protocol
constants (escape timeout, tab stops and fallback terminal size) are explicit.
The test-only VT model covers the controls exercised here, not every terminal
protocol, emoji grapheme cluster or asynchronous external-output scenario.

CONFIRMED publication review: the new PTY capacity test previously inferred
completion from a quiet output interval. Its command-result check now waits
for the expected marker within the existing deadline. This changes test
synchronization only and retains all capacity/no-execution assertions.
