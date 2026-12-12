<div align="center">

# Voish Shell

**A small Linux shell. Everyday commands, without a background service.**

C11 · Version 1.1.0 · GPL-3.0-only · Source builds

[Get started](#get-started) · [50 distro guide](#50-distro-installation-directory) · [Usage](#use-voish) · [Uninstall](#uninstall) · [Troubleshooting](#troubleshooting)

</div>

---

Voish runs programs, pipelines, background jobs, and scripts. Its built-in
editor provides history, Tab completion, UTF-8 cursor movement, and multiline
paste. It needs no readline/ncurses library, language runtime, or bundled daemon.

| For daily work | For a small system | For scripting |
| --- | --- | --- |
| Edit commands, complete paths, recall history | Build against the system libc; no persistent helper | Use variables, functions, loops, pipes, and redirection |

> **Support status:** Arch Linux x86-64 is verified locally. The 50 entries below
> are distro/variant installation guides; other systems are not separately
> tested. Voish implements a subset of POSIX/Bash behavior.

This repository contains source, tests, and documentation. There are no prebuilt
binaries or GitHub Actions workflows. See [limitations](#compatibility-and-limitations)
before using Voish for an existing script.

## Get started

### 1. Install your distro's build tools

Choose **one** command for your installed system. These install prerequisites;
the next step builds Voish itself.

| System | Command |
| --- | --- |
| **Arch Linux** and compatible derivatives | `sudo pacman -S --needed base-devel git` |
| **Void Linux** | `sudo xbps-install -S base-devel git` |
| **Alpine Linux** — run as root | `apk add build-base git` |
| Debian / Ubuntu and derivatives | `sudo apt update && sudo apt install build-essential git` |
| Fedora / current enterprise RPM systems | `sudo dnf install gcc make glibc-devel git` |
| openSUSE Leap / Tumbleweed | `sudo zypper install gcc make glibc-devel git` |

For other systems, find your entry in the [50 distro directory](#50-distro-installation-directory).
Use a supported release with its own official repositories. Keep rolling systems
up to date through their normal full-upgrade procedure; avoid partial upgrades.
If `sudo` is unavailable, run the package command from a root shell without
`sudo`, or use your configured privilege tool.

### 2. Download, build, and try

Run as your regular user:

```sh
git clone https://github.com/ditzabcd/voishshell.git
cd voishshell
make -j2
./voish --version
./voish
```

`make -j2` compiles with two parallel jobs. `./voish` starts the shell from the
checkout; type `exit` or press Ctrl-D on empty input to leave. You can use it
this way without installing it. On NixOS/Guix, build inside the development
environment described [below](#other-toolchains).

### 3. Choose where to install

**System installation** — available at `/usr/local/bin/voish`:

```sh
sudo make install
voish --version
```

**User installation** — no root needed:

```sh
make install PREFIX="$HOME/.local"
"$HOME/.local/bin/voish" --version
```

Choose one location. Add `$HOME/.local/bin` to your existing PATH configuration
to invoke a user installation as `voish`. To use it immediately by name in your
current shell:

```sh
export PATH="$HOME/.local/bin:$PATH"
```

Installation copies the executable. It does not change your login shell, edit
`/etc/shells`, alter startup files, or enable a service. In a root shell, use
`make install` instead of `sudo make install`.

## Use Voish

After installation, use `voish`; before installation, use `./voish` from the
checkout.

| Task | Command |
| --- | --- |
| Open an interactive shell | `voish` |
| Run one command and exit | `voish -c 'printf "hello\n"'` |
| Run a script file | `voish ./example.voish` |
| Read commands from standard input | `printf 'echo hello\n' \| voish` |
| Show the version | `voish --version` |
| Leave the shell | `exit`, or Ctrl-D on empty input |

### Commands, pipes, and files

Inside Voish, programs work through your normal PATH. The distro supplies
external commands; Voish launches them.

```sh
pwd
ls
cd ..
printf '%s\n' arch void alpine | sort
```

The pipe sends three lines to `sort`. To create or overwrite a file and read it:

```sh
printf 'hello from Voish\n' > voish-example.txt
cat voish-example.txt
```

Use `>>` instead of `>` to append. External tools such as `ls`, `cat`, and
`sort` must be installed on your system.

### Scripts and jobs

Save this as `example.voish`, then run `voish ./example.voish`:

```sh
for distro in Arch Void Alpine; do
    printf 'Hello, %s!\n' "$distro"
done
```

For job control, run these commands inside an interactive Voish session:

```sh
sleep 30 &
jobs
fg
```

`&` starts a background job, `jobs` lists it, and `fg` brings it forward. Ctrl-Z
suspends a foreground job; `bg` resumes it in the background. Ctrl-C interrupts
the foreground job or cancels editable input.

### Keyboard reference

| Key | Action |
| --- | --- |
| Left / Right, Ctrl-B / Ctrl-F | Move backward / forward by a UTF-8 character |
| Home / End, Ctrl-A / Ctrl-E | Move to the start / end of the editable input |
| Up / Down | Browse command history |
| Tab | Complete commands or paths; list ambiguous matches |
| Backspace / Delete | Delete before / at the cursor |
| Ctrl-K / Ctrl-U | Delete cursor-to-end / start-to-cursor |
| Ctrl-W | Delete the preceding word |
| Ctrl-L | Clear and redraw input |
| Ctrl-D | Exit on empty input; otherwise delete at the cursor |

In terminals supporting bracketed paste, pasted newlines stay editable until
Enter. Wrapping, tabs, and character display widths are tracked separately
from byte offsets; a viewport follows the cursor through tall input. The buffer
holds up to 65,535 bytes. An oversized bracketed paste is truncated and the
remaining paste is consumed through its terminator. Unicode width follows libc;
complex emoji/grapheme behavior can vary by terminal.

## Configure your shell

Edit `~/.voishrc` using supported syntax, for example:

```sh
alias ll='ls -lh'
alias ..='cd ..'
export EDITOR=vi
```

Choose an editor installed on your system. Start a new Voish session to read
the configuration. If `~/.voishrc` is absent, Voish tries
`${XDG_CONFIG_HOME:-$HOME/.config}/voish/config`. History uses the private
`~/.voish_history` file.

Ordinary `-c`, script, and piped sessions skip interactive config. Login mode
(`voish -l`) additionally reads `/etc/profile` and `~/.profile`; these must use
syntax Voish supports. To launch Voish from a terminal emulator, set its command
to your installed executable's absolute path, or launch `voish` from your
existing shell.

## Build and update with Make

Run Make commands from the cloned `voishshell` directory.

| Command | What it does |
| --- | --- |
| `make` | Build using the default C11/O2 flags |
| `make -j2` | Build with two parallel jobs |
| `make clean` | Remove the checkout's executable and object files; keep installed copies |
| `make CC=gcc` / `make CC=clang` | Choose an installed compiler |
| `make release` | Clean, then build with O3/LTO and GNU-compatible linker options |
| `make install` | Copy to the selected prefix; default `/usr/local` |
| `make uninstall` | Remove the executable from the selected prefix |

Run `make clean` before switching compilers or build flags. `make release`
requires a compatible toolchain; the default build is the usual starting point.
Packagers can stage files with `make install DESTDIR=/path/to/staging PREFIX=/usr`.

To update an existing checkout with no uncommitted local changes:

```sh
git pull --ff-only &&
make clean &&
make -j2 &&
./voish --version
```

Then install using the **same prefix** as before:

```sh
# System installation:
sudo make install
```

Or, for a user installation:

```sh
make install PREFIX="$HOME/.local"
```

Exit running Voish sessions before replacing their installed executable; use
another shell or terminal for the install step. Open a fresh session afterwards.
Record `git rev-parse --short HEAD` when diagnosing a build: the version string
can remain the same across source revisions.

## Uninstall

Leave Voish and switch any terminal command you configured back to your existing
shell. If you manually changed your login shell separately, restore it before
removing Voish. The installation steps above do not change it.

From the checkout, use the command matching your installation:

**System installation:**

```sh
sudo make uninstall
```

**User installation:**

```sh
make uninstall PREFIX="$HOME/.local"
```

A custom prefix needs the same value used during installation. If the checkout
is gone, remove only the installed file at its known location, for example
`sudo rm /usr/local/bin/voish` or `rm "$HOME/.local/bin/voish"` for the matching
installation.

Uninstall keeps your configuration, history, source checkout, and build tools.
If you also want to discard your Voish settings/history, remove only the files
you used: `~/.voishrc`, `~/.voish_history`, and the fallback config path described
above. Review or back them up first. `make clean` cleans build output; it is
not an uninstall command.

## 50 distro installation directory

Find your system, follow its linked toolchain recipe, then use the shared
[build and install steps](#get-started). Voish's features and uninstall commands
stay the same; package managers, libc, and installation environments differ.
The count includes named distro variants and release tracks.

### Arch, Void, and Alpine

| # | Distribution | Focus / difference | Recipe |
| --- | --- | --- | --- |
| 1 | Arch Linux | Minimal rolling system; locally verified x86-64 | [Pacman](#get-started) |
| 2 | Void Linux | Independent rolling system; glibc or musl, runit | [XBPS notes](#void-and-alpine-notes) |
| 3 | Alpine Linux | Minimal musl/BusyBox system and containers | [APK notes](#void-and-alpine-notes) |
| 4 | EndeavourOS | Arch-based desktop with guided installation | [Pacman](#get-started) |
| 5 | Manjaro | Arch-derived desktop with its own repositories | [Pacman](#get-started) |
| 6 | CachyOS | Performance-focused Arch derivative | [Pacman](#get-started) |
| 7 | Garuda Linux | Arch-based desktop and gaming tools | [Pacman](#get-started) |
| 8 | Artix Linux | Arch-derived system with alternative init choices | [Pacman](#get-started) |
| 9 | Archcraft | Window-manager-oriented desktop | [Pacman](#get-started) |
| 10 | BlackArch Linux | Arch-based security tooling | [Pacman](#get-started) |

### Debian and Ubuntu family

<details>
<summary><strong>20 distributions and variants — APT recipe</strong></summary>

Install prerequisites with `sudo apt update && sudo apt install build-essential git`.

| # | Distribution / variant | Focus / difference | Recipe |
| --- | --- | --- | --- |
| 11 | Debian | General-purpose desktop and server base | [APT](#get-started) |
| 12 | Ubuntu | General-purpose desktop and server | [APT](#get-started) |
| 13 | Linux Mint | Familiar desktop based on Ubuntu | [APT](#get-started) |
| 14 | Pop!_OS | Desktop and workstation environment | [APT](#get-started) |
| 15 | Zorin OS | Desktop aimed at accessible migration | [APT](#get-started) |
| 16 | elementary OS | Curated desktop environment | [APT](#get-started) |
| 17 | MX Linux | Debian desktop and administration tools | [APT](#get-started) |
| 18 | antiX | Lightweight Debian-based system | [APT](#get-started) |
| 19 | Devuan | Debian derivative with alternative init choices | [APT](#get-started) |
| 20 | Kali Linux | Security assessment environment | [APT](#get-started) |
| 21 | Parrot OS | Security and development environment | [APT](#get-started) |
| 22 | Raspberry Pi OS | Debian-derived board OS; architecture unverified | [APT](#get-started) |
| 23 | Peppermint OS | Lightweight Debian/Devuan-based desktop | [APT](#get-started) |
| 24 | Q4OS | Debian desktop, including Trinity choices | [APT](#get-started) |
| 25 | SparkyLinux | Debian desktop with multiple editions | [APT](#get-started) |
| 26 | Linux Lite | Lightweight Ubuntu-based desktop | [APT](#get-started) |
| 27 | Bodhi Linux | Ubuntu-based Moksha desktop | [APT](#get-started) |
| 28 | Lubuntu | Ubuntu flavour with LXQt | [APT](#get-started) |
| 29 | Xubuntu | Ubuntu flavour with Xfce | [APT](#get-started) |
| 30 | Kubuntu | Ubuntu flavour with KDE Plasma | [APT](#get-started) |

</details>

### Fedora, enterprise Linux, and openSUSE

<details>
<summary><strong>10 distributions and release tracks — DNF / Zypper recipes</strong></summary>

DNF: `sudo dnf install gcc make glibc-devel git`.
Zypper: `sudo zypper install gcc make glibc-devel git`.

| # | Distribution / variant | Focus / difference | Recipe |
| --- | --- | --- | --- |
| 31 | Fedora | Current Linux desktop and development tools | [DNF](#get-started) |
| 32 | Nobara Linux | Fedora-derived desktop and gaming environment | [DNF](#get-started) |
| 33 | Ultramarine Linux | Fedora-based desktop | [DNF](#get-started) |
| 34 | CentOS Stream | Enterprise Linux development base | [DNF](#get-started) |
| 35 | Rocky Linux | Enterprise Linux-compatible system | [DNF](#get-started) |
| 36 | AlmaLinux | Enterprise Linux-compatible system | [DNF](#get-started) |
| 37 | Red Hat Enterprise Linux | Registered/enabled development repositories needed | [DNF](#get-started) |
| 38 | Oracle Linux | Enterprise system; current DNF releases | [DNF](#get-started) |
| 39 | openSUSE Leap | Stable openSUSE release track | [Zypper](#get-started) |
| 40 | openSUSE Tumbleweed | Rolling openSUSE release track | [Zypper](#get-started) |

For atomic/immutable editions, use the distro's supported development container
or toolbox. Build, install, and run inside that environment. This does not
install Voish as the host shell.

</details>

### Other toolchains

<details>
<summary><strong>10 independent/source-based distributions — dedicated recipes</strong></summary>

| # | Distribution | Focus / difference | Recipe |
| --- | --- | --- | --- |
| 41 | Mageia | Independent RPM desktop/server system | [URPMI](#mageia) |
| 42 | OpenMandriva Lx | Independent RPM desktop; DNF-capable releases | [DNF](#get-started) |
| 43 | Gentoo Linux | Source-based system with a selected toolchain | [Portage](#gentoo-and-calculate) |
| 44 | Calculate Linux | Gentoo-based desktop/server system | [Portage](#gentoo-and-calculate) |
| 45 | NixOS | Declarative system with Nix development shells | [Nix](#nixos) |
| 46 | GNU Guix System | Declarative system with Guix environments | [Guix](#gnu-guix-system) |
| 47 | Slackware Linux | Traditional Linux; development packages required | [Slackpkg](#slackware) |
| 48 | Salix | Slackware-based desktop | [Slapt-get](#salix) |
| 49 | Solus | Independent desktop distribution | [Eopkg](#solus) |
| 50 | postmarketOS | Alpine-based mobile system; device/architecture unverified | [APK notes](#void-and-alpine-notes) |

#### Mageia

```sh
sudo urpmi gcc make glibc-devel git
```

#### Gentoo and Calculate

```sh
sudo emerge --ask sys-devel/gcc dev-build/make dev-vcs/git
```

The system set should already provide the selected libc and Linux headers.
Keep the toolchain consistent with your profile.

#### NixOS

With a configured nixpkgs channel:

```sh
nix-shell -p stdenv git
```

Build and run inside this environment. A user-prefix install is possible, but
does not register its store dependencies as garbage-collection roots. Keep
those dependencies available. No Nix package definition/module is supplied.

#### GNU Guix System

```sh
guix shell gcc-toolchain gnu-make git coreutils
```

Build and run inside this environment. As with NixOS, a manually installed
binary does not register its store dependencies for garbage collection. No
Guix package definition is supplied.

#### Slackware

Run as root with configured official mirrors:

```sh
slackpkg update
slackpkg install gcc binutils make glibc kernel-headers git
```

A full installation normally has these tools. Minimal installations also need
their dependencies; Slackpkg does not resolve them like APT.

#### Salix

```sh
sudo slapt-get --update
sudo slapt-get --install gcc binutils make glibc kernel-headers git
```

#### Solus

```sh
sudo eopkg install -c system.devel
sudo eopkg install git
```

Use your release's equivalent development component if its package tooling
changes. After any recipe, return to [build and install](#get-started).

</details>

### Void and Alpine notes

**Void:** `base-devel` selects the libc development package for the installed
glibc/musl variant. Build natively on that variant. Voish needs no runit service.

**Alpine:** `build-base` supplies its native musl toolchain. Use root only for
package/system installation, then compile as a regular user. On diskless systems,
arrange persistence through Alpine's normal configuration. Optional test fixtures
can need GNU utilities in addition to BusyBox. The same APK route applies to
postmarketOS in a writable development environment; mobile terminals and CPU
architectures need their own verification.

### A distro not listed here?

Install a **C11 compiler, GNU Make, libc development headers/startup objects,
linker, Git, and an `install` utility** using that system's package manager.
Then follow the shared build, usage, and removal instructions. Voish does not
depend on a desktop or init system.

Use a native build for your architecture and libc. A glibc executable is not a
universal musl binary; Nix/Guix loaders also have their own store paths. On WSL 2,
follow your distro's Linux recipe inside WSL. Native Windows, macOS, and BSD
are not currently supported or verified.

Package names/repositories can vary by release. Use your distro's documentation
when they differ; these recipes are not official Voish distro packages.

## Troubleshooting

| Problem | Check |
| --- | --- |
| Missing `cc`, `make`, or C headers | Install the matching build tools; enter the Nix/Guix environment if applicable |
| A package cannot be found | Check the release's official repositories and development packages |
| HTTPS certificate error when cloning | Check system time and CA certificates; keep verification enabled |
| Permission denied during install | Use the user prefix or your configured root privilege tool |
| `voish` not found after user install | Run `"$HOME/.local/bin/voish"`; check PATH |
| File exists but a copied binary cannot run | Rebuild on the target libc/architecture; check its loader |
| Reinstall reports `Text file busy` | Exit sessions using that executable and install from another shell |
| Characters or paste render differently | Check UTF-8 locale, font, terminal/multiplexer, and bracketed-paste support |
| Script needs Bash extensions | Invoke `bash ./script.sh`; check limitations below |
| Uninstall did not remove a copy | Use the original prefix and check `command -v voish` for another installation |

Report the distro/release, architecture, compiler, terminal, source commit,
exact input, and expected/actual output in the [issue tracker](https://github.com/ditzabcd/voishshell/issues).

## Tests and measured footprint

The recorded Arch x86-64 build measured **166,160 bytes** for the executable,
about **2 MiB idle RSS**, and no idle children or CPU ticks over a 250 ms sample.
These are host-specific measurements, not guarantees for every toolchain.

Tests are optional. They need Python 3 (standard library only), Bash as a
reference, common Linux utilities, PTY access, and `/proc` for resource checks.
Sanitizers also need the compiler's ASan/UBSan support. Install these separately
from the minimal runtime/build requirements.

| Command | Coverage |
| --- | --- |
| `make test` | Differential behavior against Bash |
| `make test-heredoc` | Redirection and heredocs |
| `make test-terminal` | Screen/cursor state, multiline paste, wrapping, and repeat |
| `make test-runtime` | Adversarial input, job control, PTYs, and resources |
| `make test-sanitize` | Differential, adversarial, and screen suites under ASan/UBSan |

Recorded results: **187 differential passes, 0 failures**, 25 expected differences,
6 unsupported cases, 163 adversarial inputs, 10 runtime PTY checks, and 13 screen
scenarios. Default, sanitizer, and O3/LTO builds were checked. See
[BUILD-VERIFICATION.md](BUILD-VERIFICATION.md), [the audit](tests/AUDIT.md), and
[CONTRIBUTING.md](CONTRIBUTING.md) for evidence and scope.

## Compatibility and limitations

Voish supports command execution, quotes, variables, command/arithmetic
substitution, globbing, brace expansion, pipelines, redirection, heredocs,
functions, conditionals, loops, aliases, history, and basic job control.

<details>
<summary><strong>Syntax and builtin reference</strong></summary>

- Quotes: single/double quotes, `$'...'`, comments, line continuations, `~`.
- Parameters: `${x:-d}`, `${x:=d}`, `${x#p}`, `${x##p}`, `${x%p}`, `${x%%p}`,
  `${x/a/b}`, `${x//a/b}`, `${#x}`; field splitting and `IFS`.
- Substitutions: `$()`, backticks, `$((...))` with assignments/ternary operators.
- Operators: pipelines (including compound stages), `;`, `&&`, `||`, `&`, `!`.
- Input/output: redirection, here-strings, quoted/unquoted heredocs, `<<-`.
- Flow: `if`, `for`, `while`, `until`, `case` with `;&`/`;;&`, subshells, brace
  groups, functions, `local`, `return`.
- Options/tests: `set -e`, `-u`, `-x`, `-o pipefail`, `set --`, `shift`, and
  `[[ ... ]]` string/glob/regex/numeric/file tests.
- Builtins: `exit`, `exec`, `cd`, `pwd`, `echo`, `printf` (including `%q`),
  `history`, `export`, `unset` (including `-f`), `clear`, `true`, `false`, `:`,
  `type`, `command`, `alias`, `unalias`, `source`, `.`, `jobs`, `fg`, `bg`, `set`,
  `shift`, `return`, `local`, `eval`, `hash`, `read`, `getopts`, `trap` (EXIT),
  `wait`, `break`, `continue`, `time`.

</details>

Voish is not a full POSIX/Bash implementation. Missing features include arrays,
explicit file-descriptor redirection (`3>file`, `exec 3>&1`), process substitution,
non-EXIT signal traps, arithmetic commands (`((expression))`), and C-style `for`.
Immediate same-line alias expansion and diagnostic wording can differ from Bash.

Expansion has nesting limits; a word/command substitution is limited to 65,535
bytes, arguments to 255, pipeline stages to 64, and redirections per command to
32. Tests do not establish exhaustive Bash, terminal-protocol, emoji/grapheme,
or asynchronous-output compatibility.

Use Bash explicitly for scripts needing it. Voish never retries partially
executed input in Bash. Executable text files without a shebang use the
conventional `/bin/sh` ENOEXEC fallback before their contents are executed.

## Further reading

[Arch package management](https://wiki.archlinux.org/title/Pacman) ·
[Void handbook](https://docs.voidlinux.org/xbps/index.html) ·
[Alpine package management](https://docs.alpinelinux.org/user-handbook/0.1a/Working/apk.html) ·
[Debian reference](https://www.debian.org/doc/manuals/debian-reference/ch02.en.html) ·
[Fedora docs](https://docs.fedoraproject.org/) ·
[openSUSE docs](https://doc.opensuse.org/)

## License

Copyright (C) 2026 ditzabcd and contributors.

Licensed under **GNU GPL version 3 only** (`GPL-3.0-only`). You may redistribute
and modify Voish under those terms. It is provided without warranty; see
[LICENSE](LICENSE).
