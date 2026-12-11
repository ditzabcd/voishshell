# Voish Shell

A lightweight command shell written in C11 for Linux, with interactive editing,
job control, pipelines, and scripting. The executable is named `voish`; the
current version is **1.1.0**.

Voish has no bundled daemon, telemetry, network client, or persistent helper.
It is not a complete POSIX or Bash implementation; see the limitations below.

This repository distributes source code, tests, and documentation. Build the
executable locally for your machine. It contains no prebuilt binaries or GitHub
Actions workflows.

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

## Build on Linux

You need a C11 compiler, GNU Make, libc development headers, and Git to clone
the repository. No readline library, Node.js, Bun, or Python is needed to build
or run Voish. Python and Bash are optional test dependencies.

Install the build tools using the command for your distribution:

**Arch Linux / EndeavourOS / Manjaro**

```sh
sudo pacman -S --needed base-devel git
```

**Debian / Ubuntu / Linux Mint (including Ubuntu in WSL 2)**

```sh
sudo apt update
sudo apt install build-essential git
```

**Fedora**

```sh
sudo dnf install gcc make glibc-devel git
```

**Alpine Linux** (as root, or with your configured privilege tool)

```sh
apk add build-base git
```

The non-Arch recipes list the standard build prerequisites; they have not been
tested in separate distribution environments.

Clone, compile, and run:

```sh
git clone https://github.com/ditzabcd/voishshell.git
cd voishshell
make -j2
./voish --version
./voish -c 'printf "hello from Voish\n"'
./voish
```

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

```sh
voish
voish -c 'printf "hello\n"'
voish ./script.voish
printf 'echo hello\n' | voish
```

## Tests

Tests are optional and run locally; there is no CI workflow. They require
Python 3 (standard library only), Bash as the differential reference, and
common Linux utilities. The PTY suite needs an environment that permits
pseudoterminals. Sanitizer tests additionally need compiler support for
AddressSanitizer and UndefinedBehaviorSanitizer.

```sh
make test
make test-heredoc
make test-runtime
make test-sanitize
```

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
