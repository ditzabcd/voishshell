# Voish Shell

**A small C11 shell for Linux. Built for everyday terminal work.**

Voish runs commands, connects pipelines, manages foreground/background jobs,
and executes shell scripts. Its built-in editor supports history, completion,
UTF-8 cursor movement, and multiline paste. The executable is named `voish`;
the current version is **1.1.0**.

[Features](#what-voish-does) · [20 Linux distributions](#install-build-tools-on-20-linux-distributions) ·
[Build](#compile-and-try-voish) · [Install](#install-or-uninstall) ·
[Editing](#interactive-editing) · [Tests](#tests) · [Limitations](#known-limitations)

Voish has no bundled daemon, telemetry, network client, or persistent helper.
It is not a complete POSIX or Bash implementation; see the limitations below.

This repository distributes source code, tests, and documentation. Build the
executable locally for your machine. It contains no prebuilt binaries or GitHub
Actions workflows.

## What Voish does

| Feature | Use it for |
| --- | --- |
| Interactive shell | Launch programs, navigate directories, and work in a terminal |
| Built-in line editor | Edit commands with arrows, Home/End, Backspace/Delete, history, and Tab completion |
| Multiline paste | Paste several command lines, review/edit them, then press Enter to execute |
| Pipelines and redirection | Connect commands with `\|`, read/write files, and use heredocs |
| Job control | Run jobs with `&`, suspend with Ctrl-Z, and resume with `bg` or `fg` |
| Scripting | Use variables, functions, conditionals, loops, and supported shell expansions |
| Interactive startup config | Put supported aliases, exports, or startup commands in `~/.voishrc` |

No readline/ncurses library, language runtime, or background service is required.
The default build links to libc and the system loader. In the latest local
verification, the executable was **166,160 bytes**, interactive idle RSS was
about **2 MiB**, and no idle child processes or CPU ticks were observed over
250 ms. These are measurements on one host, not guarantees for every distro or
toolchain. See [verification details](BUILD-VERIFICATION.md).

## Operating systems

| Environment | Status |
| --- | --- |
| Arch Linux, x86-64 | Build and runtime checks verified |
| Other Linux distributions / CPU architectures | Native build instructions below; not separately verified |
| Windows with WSL 2 | Use the Linux instructions inside your WSL distribution; not separately verified |
| Native Windows, macOS, BSD | Not currently supported or verified |

The default build uses the local compiler's target architecture. It does not
download a toolchain, install packages, or change your default shell. Linux
runtime/resource tests use `/proc`, `ldd`, and a pseudoterminal.

## Install build tools on 20 Linux distributions

You need a C11 compiler, GNU Make, libc development headers, and Git to clone
the repository. No readline library, Node.js, Bun, or Python is needed to build
or run Voish. Python and Bash are optional test dependencies.

Voish provides the same shell features on each distribution; the commands below
install that distribution's build prerequisites, not Voish itself. Follow the
shared [compile](#compile-and-try-voish) and [install](#install-or-uninstall)
steps afterwards. Use a supported distribution release with configured package
repositories. Update your system through its normal maintenance procedure first;
avoid partial upgrades on rolling distributions.

| # | Distribution | Install compiler, Make, libc headers, and Git |
| --- | --- | --- |
| 1 | Arch Linux | `sudo pacman -S --needed base-devel git` |
| 2 | EndeavourOS | `sudo pacman -S --needed base-devel git` |
| 3 | Manjaro | `sudo pacman -S --needed base-devel git` |
| 4 | CachyOS | `sudo pacman -S --needed base-devel git` |
| 5 | Garuda Linux | `sudo pacman -S --needed base-devel git` |
| 6 | Artix Linux | `sudo pacman -S --needed base-devel git` |
| 7 | Debian | `sudo apt update && sudo apt install build-essential git` |
| 8 | Ubuntu | `sudo apt update && sudo apt install build-essential git` |
| 9 | Linux Mint | `sudo apt update && sudo apt install build-essential git` |
| 10 | Pop!_OS | `sudo apt update && sudo apt install build-essential git` |
| 11 | Zorin OS | `sudo apt update && sudo apt install build-essential git` |
| 12 | Kali Linux | `sudo apt update && sudo apt install build-essential git` |
| 13 | MX Linux | `sudo apt update && sudo apt install build-essential git` |
| 14 | Fedora | `sudo dnf install gcc make glibc-devel git` |
| 15 | Nobara Linux | `sudo dnf install gcc make glibc-devel git` |
| 16 | Rocky Linux | `sudo dnf install gcc make glibc-devel git` |
| 17 | AlmaLinux | `sudo dnf install gcc make glibc-devel git` |
| 18 | openSUSE Leap | `sudo zypper install gcc make glibc-devel git` |
| 19 | openSUSE Tumbleweed | `sudo zypper install gcc make glibc-devel git` |
| 20 | Alpine Linux | `apk add build-base git` (run as root) |

On Alpine, use a root shell or your configured privilege tool; `sudo` is not
assumed to be installed. Alpine uses musl rather than glibc, and a separate musl
build has not been verified. Voish does not require systemd, Sway, or a specific
desktop environment. The distro recipes describe standard native build tools;
only **Arch Linux x86-64** has been tested here. Package availability can vary
with the distribution release and enabled repositories.

For WSL 2, run the matching distro commands **inside Linux**, then continue below.
These are source-build instructions, not official distro packages.

## Compile and try Voish

The following steps are shared by all 20 distributions:

```sh
git clone https://github.com/ditzabcd/voishshell.git
cd voishshell
make -j2
./voish --version
./voish -c 'printf "hello from Voish\n"'
./voish
```

`git clone` downloads the source, `make -j2` compiles with two parallel jobs,
`--version` checks the executable, and `./voish` starts an interactive session.
Building does not install or launch any service. You can stop here and keep
running `./voish` directly from the checkout.

Exit the interactive shell with `exit` or Ctrl-D. For a clean rebuild, run
`make clean` before `make -j2`. To select a compiler, use `make CC=gcc` or
`make CC=clang` after installing it. Run `make clean` when changing compilers
or build flags. You can select Voish for Make recipes with
`make SHELL=/absolute/path/to/voish` if it is already installed.

An optional optimized build is available with `make release`. It requires a
GCC-compatible Linux toolchain with LTO and GNU-compatible linker options;
use the default build if your toolchain does not support these options.

## Install or uninstall

Install to `/usr/local/bin/voish`:

```sh
sudo make install
```

Or install for your user without root:

```sh
make install PREFIX="$HOME/.local"
"$HOME/.local/bin/voish" --version
```

Add `$HOME/.local/bin` to your PATH if you want to invoke that installation as
`voish`. Installation does not run `chsh`, edit `/etc/shells`, create an
autostart entry, or change any startup file.

Uninstall using the matching prefix:

```sh
sudo make uninstall
# For the user installation instead:
make uninstall PREFIX="$HOME/.local"
```

Packagers can stage installation with
`make install DESTDIR=/path/to/staging PREFIX=/usr`.

## Run

| Command | Behavior |
| --- | --- |
| `voish` | Open an interactive shell when stdin and stdout are terminals |
| `voish -c 'printf "hello\n"'` | Execute a command and exit |
| `voish ./script.voish` | Execute a script file |
| `printf 'echo hello\n' \| voish` | Read commands from standard input |
| `voish -l` | Start a login shell and additionally read login profiles |
| `voish --version` | Print the installed version |

If Voish is not installed yet, replace `voish` with `./voish` in the checkout.

## Interactive editing

| Key | Action |
| --- | --- |
| Left / Right, Ctrl-B / Ctrl-F | Move one UTF-8 character backward / forward |
| Home / End, Ctrl-A / Ctrl-E | Move to the start / end of the whole editable input |
| Backspace / Delete | Delete the character before / at the cursor |
| Up / Down | Browse command history |
| Tab | Complete a command or filename; list ambiguous matches |
| Ctrl-K / Ctrl-U | Delete from cursor to end / from start to cursor |
| Ctrl-W | Delete the preceding word |
| Ctrl-L | Clear and redraw the editable input |
| Ctrl-C | Cancel input or interrupt the foreground job |
| Ctrl-D | Exit on empty input; otherwise delete the character at the cursor |

In terminals supporting bracketed paste, pasted newlines remain in the editable
buffer until you press Enter. Arrow repeat moves the cursor without reprinting
unchanged input. Newlines, wrapping, tabs, and character display widths are
accounted for separately from byte offsets. If input is taller than the terminal,
the visible area follows the cursor; the buffer remains intact up to its limit.
Input is limited to 65,535 bytes; an oversized bracketed paste is truncated and
its remaining bytes are consumed through the paste terminator, not executed.
Unicode width follows libc; complex emoji/grapheme behavior can vary by terminal.

## Update an existing installation

From your existing checkout, with no uncommitted local changes:

```sh
git pull --ff-only &&
make clean &&
make -j2 &&
./voish --version &&
sudo make install
```

For a user installation, replace the last command with
`make install PREFIX="$HOME/.local"`. Open a new terminal afterwards: an existing
shell process keeps running the previous executable. If you installed the optional
test dependencies, run `make test && make test-terminal && make test-runtime`
before installing. The version string alone does not identify a source revision;
use `git rev-parse --short HEAD` to record the checkout you built.

## Tests

Tests are optional and run locally; there is no CI workflow. They require
Python 3 (standard library only), Bash as the differential reference, and
common Linux utilities. The PTY suite needs an environment that permits
pseudoterminals. Sanitizer tests additionally need compiler support for
AddressSanitizer and UndefinedBehaviorSanitizer.

Optional test packages, installed separately from the minimal build tools:

| Distribution family | Additional packages |
| --- | --- |
| Arch / Artix and derivatives | `sudo pacman -S --needed python bash` |
| Debian / Ubuntu and derivatives | `sudo apt install python3 bash` |
| Fedora / Nobara / Rocky / AlmaLinux | `sudo dnf install python3 bash libasan libubsan` |
| openSUSE | `sudo zypper install python3 bash` |
| Alpine (root) | `apk add python3 bash coreutils findutils diffutils util-linux` |

Sanitizer library packages depend on compiler/distribution versions; install
the matching ASan/UBSan libraries if the compiler reports them missing. Minimal
images may also need GNU utilities used by the fixtures. These commands are
prerequisite guidance, not a record of cross-distro test runs.

```sh
make test
make test-heredoc
make test-runtime
make test-terminal
make test-sanitize
```

| Target | What it checks |
| --- | --- |
| `make test` | Behavior against Bash: stdout, stderr, status, environment, and file effects |
| `make test-heredoc` | Redirection and heredoc subset |
| `make test-runtime` | Adversarial inputs, job control, PTY handling, and Linux resource usage |
| `make test-terminal` | Visible screen/cursor state after multiline paste, repeat, wrapping, and editing |
| `make test-sanitize` | Differential, adversarial, and terminal-screen checks under ASan/UBSan |

Latest verified results: **187 differential passes, 0 failures**, 25 expected
differences, 6 unsupported cases, 163 adversarial inputs, 10 runtime PTY checks,
and 13 terminal-screen scenarios. Default, sanitizer, and O3/LTO builds were
checked; see [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md) for scope and evidence.

See [CONTRIBUTING.md](CONTRIBUTING.md) for test details and contribution guidance.

## Implemented

- command execution with shell PATH lookup, private variables, export attributes,
  and temporary environment assignments
- single/double quotes, `$'...'`, comments, line continuations, `~` expansion
- parameter expansion: `${x:-d}`, `${x:=d}`, `${x#p}`, `${x##p}`, `${x%p}`,
  `${x%%p}`, `${x/a/b}`, `${x//a/b}`, `${#x}`
- command substitution with `$()` and backticks
- arithmetic expansion `$((...))` including assignment and ternary operators
- brace expansion, glob expansion, field splitting and `IFS`
- pipelines (including compound stages such as `{ ...; } | cmd` and
  `cmd | while read ...`) and `;`, `&&`, `||`, `&`, `!`
- input/output/error redirection and here-strings (`<<<`)
- heredocs with `<<WORD`, `<<'WORD'`, `<<"WORD"`, `<<-WORD`, and variable/
  command expansion in unquoted bodies
- `if / then / elif / else / fi`, `for`, `while`, `until`, `case` (including
  `;&` and `;;&`), subshells and brace groups
- shell functions, `local`, and `return`
- `set -e`, `set -u`, `set -x`, `set -o pipefail`, `set --`, `shift`
- `[[ ... ]]` with string, glob, regex (`=~`), numeric and file tests
- builtins: `exit`, `exec`, `cd`, `pwd`, `echo`, `printf` (including `%q`),
  `history`, `export`, `unset` (including `-f`), `clear`, `true`, `false`,
  `:`, `type`, `command`, `alias`, `unalias`, `source`, `.`, `jobs`, `fg`,
  `bg`, `set`, `shift`, `return`, `local`, `eval`, `hash`, `read`, `getopts`,
  `trap` (EXIT), `wait`, `break`, `continue`, and `time`
- history, aliases, basic job control, and tab completion

## Known limitations

Voish is not a full POSIX or Bash shell. The following are not implemented:

- arrays (`a=(x y)`, `${a[0]}`)
- explicit file-descriptor redirection (`3>file`, `exec 3>&1`)
- process substitution (`<(cmd)`, `>(cmd)`)
- signal traps other than `EXIT`
- arithmetic commands (`((expression))`) and C-style `for ((...))`

Immediate same-line alias expansion intentionally differs from Bash. Error
diagnostics can use different wording. Arithmetic and expansion have nesting
limits; a word/command substitution is limited to 65,535 bytes, arguments to 255,
pipeline stages to 64, and redirections per command to 32. The implementation
does not cover all Bash options, builtins, expansion rules, or job-control edges.

Invoke Bash explicitly for scripts needing its extensions:

```sh
bash ./requires-bash.sh
bash -c 'a=(one two); printf "%s\n" "${a[1]}"'
```

Voish never retries failed or partially executed input in Bash automatically.
Executable text files without a shebang use the conventional `/bin/sh` ENOEXEC
fallback before any of their contents have been executed.

## Startup and verification

Interactive sessions read `~/.voishrc`, or otherwise
`${XDG_CONFIG_HOME:-$HOME/.config}/voish/config`, and use a private
`~/.voish_history`. Login mode additionally reads `/etc/profile` and `~/.profile`;
those files must use supported syntax. Ordinary `-c`, script, and piped-stdin
sessions skip interactive config, prompt lookup, history, and completion scans.
Completion scans directories only when requested with Tab.

The differential suite compares stdout, stderr, status, exported-environment
observations, and file bytes/modes in isolated temporary directories, with
timeouts and process cleanup. Known diagnostic differences and unsupported
features are reported separately. PTY checks cover typeahead, interrupts,
stop/bg/fg, completion, paste, terminal restoration, and history handling.

See [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md) for measured results and
[tests/AUDIT.md](tests/AUDIT.md) for the architecture review. Passing these tests
does not establish full Bash compatibility. No daemon, telemetry, network client,
or persistent helper is included; runtime linking requires only libc and the
system loader.

The build and tests do not change the system or default shell.

## License

Copyright (C) 2026 ditzabcd and contributors.

Voish is free software licensed under the **GNU General Public License,
version 3 only** (`GPL-3.0-only`). You may redistribute and modify it under
those terms. It is provided without any warranty, including the implied
warranties of merchantability or fitness for a particular purpose.
See [LICENSE](LICENSE) for the full terms.
