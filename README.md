# Voish Shell

**A small C11 shell for Linux, with a practical installation guide for 100 distributions and variants.**

Voish runs commands, connects pipelines, manages foreground/background jobs,
and executes shell scripts. Its built-in editor supports history, completion,
UTF-8 cursor movement, and multiline paste. The executable is named `voish`;
the current version is **1.1.0**.

[Features](#what-voish-does) · [Support status](#operating-systems) ·
[Arch / Void / Alpine](#start-here-arch-void-and-alpine) ·
[100 distro guide](#installation-directory-100-linux-distributions-and-variants) ·
[Build](#compile-and-try-voish) · [Install](#install-or-uninstall) ·
[Examples](#everyday-examples) · [Editing](#interactive-editing) ·
[Configuration](#configure-your-interactive-shell) ·
[Troubleshooting](#troubleshooting) · [Tests](#tests) · [Limitations](#known-limitations)

Start with your distro's build tools, compile the source, then choose a system
or user installation. **Arch Linux x86-64 is verified locally. The other entries
are installation guidance, not a claim that 100 systems have passed testing.**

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

Voish's role stays the same across distributions. It is useful for a small
terminal environment, daily command execution, and scripts using its supported
syntax. Your distribution supplies programs such as `git`, `ls`, and its package
manager; Voish launches them. Changing shells does not replace your desktop,
init system, package manager, or operating system.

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
| Other Linux distributions and variants in this guide | Build-tool recipes or environment setup; not separately verified |
| Void glibc / Void musl / Alpine musl | Separate libc environments; build and runtime tests still needed |
| Other CPU architectures | Native compilation guidance only; no separate verification |
| Windows with WSL 2 | Use the Linux instructions inside your WSL distribution; not separately verified |
| Native Windows, macOS, BSD | Not currently supported or verified |

The default build uses the local compiler's target architecture. It does not
download a toolchain, install packages, or change your default shell. Linux
runtime/resource tests use `/proc`, `ldd`, and a pseudoterminal.

The directory below counts named distributions and variants, including Ubuntu
flavours and openSUSE release tracks. They share several toolchains; they are
not 100 independent compatibility results. There is no official Voish package
in this repository for APT, Pacman, XBPS, APK, or RPM-based package managers.

## Start here: Arch, Void, and Alpine

You need a C11 compiler, GNU Make, libc development headers, and Git to clone
the repository. No readline library, Node.js, Bun, or Python is needed to build
or run Voish. Python and Bash are optional test dependencies.

Use the commands for your installed system only. Package installation requires
root privileges; compiling and trying Voish should use your regular account.
Where `sudo` is unavailable, run the package command from a root shell without
`sudo`, or use your configured privilege tool. Do not assume `sudo` or `doas`
is installed on a minimal system.

### Arch Linux

[Arch Linux](https://archlinux.org/) is a rolling distribution using Pacman and
glibc. Voish fits a minimal terminal or window-manager setup and does not depend
on any particular desktop. This is the locally verified platform.

On an up-to-date system:

```sh
sudo pacman -S --needed base-devel git
```

`base-devel` supplies the standard compilation tools. Maintain the system with
Arch's normal full-upgrade procedure; avoid partial upgrades. Next, follow
[compile and try](#compile-and-try-voish), then [install](#install-or-uninstall).
No AUR helper is needed.

### Void Linux

[Void Linux](https://voidlinux.org/) uses XBPS and runit, with separate glibc
and musl installations. Voish does not require systemd or a runit service.

```sh
sudo xbps-install -S base-devel git
```

Void's `base-devel` metapackage selects the libc development package for your
installed variant. Compile on that system using the shared
[build steps](#compile-and-try-voish), then choose an
[installation prefix](#install-or-uninstall). A binary built against glibc
should not be copied to a musl installation. Neither Void variant has been
verified by this project's local test record.

### Alpine Linux

[Alpine Linux](https://alpinelinux.org/) uses APK, musl libc, and BusyBox. It is
often used for minimal systems and containers. Voish needs a native musl build;
its basic runtime does not require Bash or Python.

Run as root:

```sh
apk add build-base git
```

Return to your regular account for the shared [build](#compile-and-try-voish).
Use a [user installation](#install-or-uninstall), or run `make install` as root
for `/usr/local/bin`. Alpine is documented but not separately tested. BusyBox
utilities may differ from GNU utilities used by the optional test fixtures.
On diskless Alpine, arrange persistence through Alpine's normal configuration;
files installed into a temporary root filesystem may disappear after reboot.

## Installation directory: 100 Linux distributions and variants

**How to use this directory:** find your system, open its linked recipe, install
the prerequisites, then follow [compile](#compile-and-try-voish) and
[install](#install-or-uninstall). Every row identifies both the distro's typical
role and the appropriate toolchain route. Only row 1 has a verified local run;
all other rows are unverified guidance.

Use a supported release with working official repositories. These are source
installation routes, not promises about every past release. If a derivative
changes its base or package names, use its current documentation and the
[manual requirements](#manual-toolchain-requirements). For WSL 2, perform these
steps inside your Linux distribution.

### Arch family and the two independent minimal distributions

| # | Distribution | Typical focus / installation note | Build-tool recipe |
| --- | --- | --- | --- |
| 1 | Arch Linux | Minimal rolling system; verified x86-64 | [Pacman](#arch-linux) |
| 2 | Void Linux | Independent rolling system; glibc or musl | [XBPS](#void-linux) |
| 3 | Alpine Linux | Minimal musl system and containers | [APK](#alpine-linux) |
| 4 | EndeavourOS | Arch-based desktop with guided installation | [Pacman](#arch-linux) |
| 5 | Manjaro | Arch-derived desktop with its own repositories | [Pacman](#arch-linux) |
| 6 | CachyOS | Performance-focused Arch derivative | [Pacman](#arch-linux) |
| 7 | Garuda Linux | Arch-based desktop and gaming tools | [Pacman](#arch-linux) |
| 8 | Artix Linux | Arch-derived system with alternative init choices | [Pacman](#arch-linux) |
| 9 | Archcraft | Small window-manager-oriented desktop | [Pacman](#arch-linux) |
| 10 | RebornOS | Arch-based desktop installation choices | [Pacman](#arch-linux) |
| 11 | Bluestar Linux | Arch-based KDE desktop | [Pacman](#arch-linux) |
| 12 | Crystal Linux | Arch-based desktop environment | [Pacman](#arch-linux) |
| 13 | Mabox Linux | Manjaro-based Openbox desktop | [Pacman](#arch-linux) |
| 14 | BlackArch Linux | Arch-based security tooling | [Pacman](#arch-linux) |
| 15 | Parabola GNU/Linux-libre | Free-software Arch derivative; use its own repositories | [Pacman](#arch-linux) |
| 16 | ArchBang | Minimal Arch-based live/installed environment | [Pacman](#arch-linux) |
| 17 | Archman GNU/Linux | Arch-based desktop | [Pacman](#arch-linux) |
| 18 | Obarun | Arch-related system with its own init/service stack | [Pacman](#arch-linux) |
| 19 | Omarchy | Opinionated Arch/Hyprland desktop setup | [Pacman](#arch-linux) |
| 20 | Athena OS | Security environment; this route is for its Arch-based edition | [Pacman](#arch-linux) |

Use each derivative's own repositories and upgrade instructions. Sharing Pacman
does not mean it is safe to mix repositories between these systems.

### Debian, Ubuntu, and related systems

| # | Distribution / variant | Typical focus / installation note | Build-tool recipe |
| --- | --- | --- | --- |
| 21 | Debian | General-purpose stable base for desktops and servers | [APT](#apt-debian-and-ubuntu-family) |
| 22 | Ubuntu | General-purpose desktop and server distribution | [APT](#apt-debian-and-ubuntu-family) |
| 23 | Linux Mint | Ubuntu-based desktop with familiar workflows | [APT](#apt-debian-and-ubuntu-family) |
| 24 | Pop!_OS | Desktop and workstation environment | [APT](#apt-debian-and-ubuntu-family) |
| 25 | Zorin OS | Desktop aimed at accessible migration | [APT](#apt-debian-and-ubuntu-family) |
| 26 | elementary OS | Curated desktop experience | [APT](#apt-debian-and-ubuntu-family) |
| 27 | MX Linux | Debian-based desktop and administration tools | [APT](#apt-debian-and-ubuntu-family) |
| 28 | antiX | Lightweight Debian-based system | [APT](#apt-debian-and-ubuntu-family) |
| 29 | Devuan | Debian-derived system with alternative init choices | [APT](#apt-debian-and-ubuntu-family) |
| 30 | Kali Linux | Security assessment environment | [APT](#apt-debian-and-ubuntu-family) |
| 31 | Parrot OS | Security and development environment | [APT](#apt-debian-and-ubuntu-family) |
| 32 | Raspberry Pi OS | Debian-derived system for Raspberry Pi; architecture unverified | [APT](#apt-debian-and-ubuntu-family) |
| 33 | Peppermint OS | Lightweight Debian/Devuan-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 34 | Q4OS | Debian-based desktop, including Trinity options | [APT](#apt-debian-and-ubuntu-family) |
| 35 | SparkyLinux | Debian-based desktop with multiple editions | [APT](#apt-debian-and-ubuntu-family) |
| 36 | SpiralLinux | Debian desktop installation configurations | [APT](#apt-debian-and-ubuntu-family) |
| 37 | BunsenLabs Linux | Lightweight Debian-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 38 | CrunchBang++ | Minimal Debian-based Openbox desktop | [APT](#apt-debian-and-ubuntu-family) |
| 39 | siduction | Debian unstable-based rolling desktop | [APT](#apt-debian-and-ubuntu-family) |
| 40 | Linux Lite | Ubuntu-based lightweight desktop | [APT](#apt-debian-and-ubuntu-family) |
| 41 | Bodhi Linux | Ubuntu-based Moksha desktop | [APT](#apt-debian-and-ubuntu-family) |
| 42 | Lubuntu | Ubuntu flavour with LXQt | [APT](#apt-debian-and-ubuntu-family) |
| 43 | Xubuntu | Ubuntu flavour with Xfce | [APT](#apt-debian-and-ubuntu-family) |
| 44 | Kubuntu | Ubuntu flavour with KDE Plasma | [APT](#apt-debian-and-ubuntu-family) |
| 45 | Ubuntu MATE | Ubuntu flavour with MATE | [APT](#apt-debian-and-ubuntu-family) |
| 46 | Ubuntu Budgie | Ubuntu flavour with Budgie | [APT](#apt-debian-and-ubuntu-family) |
| 47 | Ubuntu Studio | Ubuntu flavour for creative work | [APT](#apt-debian-and-ubuntu-family) |
| 48 | Ubuntu Unity | Ubuntu flavour with Unity | [APT](#apt-debian-and-ubuntu-family) |
| 49 | Ubuntu Cinnamon | Ubuntu flavour with Cinnamon | [APT](#apt-debian-and-ubuntu-family) |
| 50 | Ubuntu Kylin | Ubuntu flavour with localized desktop tools | [APT](#apt-debian-and-ubuntu-family) |
| 51 | KDE neon | Ubuntu base with KDE software | [APT](#apt-debian-and-ubuntu-family) |
| 52 | TUXEDO OS | Desktop tailored to TUXEDO computers | [APT](#apt-debian-and-ubuntu-family) |
| 53 | Linuxfx | Ubuntu-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 54 | Feren OS | Ubuntu-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 55 | Voyager Live | Desktop customization on its Debian/Ubuntu editions | [APT](#apt-debian-and-ubuntu-family) |
| 56 | Emmabuntüs | Debian-based desktop for reused computers | [APT](#apt-debian-and-ubuntu-family) |
| 57 | Escuelas Linux | Education-oriented desktop | [APT](#apt-debian-and-ubuntu-family) |
| 58 | wattOS | Lightweight Debian-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 59 | AV Linux | Debian/MX-based multimedia workstation | [APT](#apt-debian-and-ubuntu-family) |
| 60 | PureOS | Free-software Debian-derived system | [APT](#apt-debian-and-ubuntu-family) |
| 61 | Trisquel GNU/Linux | Free-software Ubuntu-derived system | [APT](#apt-debian-and-ubuntu-family) |
| 62 | Pardus | Debian-based desktop and institutional use | [APT](#apt-debian-and-ubuntu-family) |
| 63 | deepin | Debian-derived desktop distribution | [APT](#apt-debian-and-ubuntu-family) |
| 64 | UOS Desktop | Debian-derived desktop edition; other editions may differ | [APT](#apt-debian-and-ubuntu-family) |
| 65 | BOSS GNU/Linux | Debian-based localized desktop | [APT](#apt-debian-and-ubuntu-family) |
| 66 | Exe GNU/Linux | Devuan-based desktop | [APT](#apt-debian-and-ubuntu-family) |
| 67 | DietPi | Minimal Debian-based device/server environment | [APT](#apt-debian-and-ubuntu-family) |
| 68 | Armbian | Board-oriented Linux; Debian/Ubuntu images only | [APT](#apt-debian-and-ubuntu-family) |
| 69 | TurnKey Linux | Debian-based appliances; use a writable development environment | [APT](#apt-debian-and-ubuntu-family) |
| 70 | Whonix Workstation | Isolated workstation; follow its security model and keep its default shell | [APT](#apt-debian-and-ubuntu-family) |

### Fedora, enterprise RPM systems, and other RPM desktops

| # | Distribution / variant | Typical focus / installation note | Build-tool recipe |
| --- | --- | --- | --- |
| 71 | Fedora | Current Linux desktop and development tools | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 72 | Nobara Linux | Fedora-derived desktop and gaming environment | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 73 | Ultramarine Linux | Fedora-based desktop | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 74 | CentOS Stream | Continuously delivered enterprise development base | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 75 | Rocky Linux | Enterprise Linux-compatible server/workstation base | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 76 | AlmaLinux | Enterprise Linux-compatible server/workstation base | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 77 | Red Hat Enterprise Linux | Enterprise system; enabled subscription repositories required | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 78 | Oracle Linux | Enterprise Linux environment; use a current DNF release | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 79 | Amazon Linux 2023 | Cloud/server environment; this recipe targets AL2023 | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 80 | EuroLinux | Enterprise Linux-compatible environment | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 81 | VzLinux | Enterprise Linux-compatible environment | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 82 | openEuler | RPM-based server/development system | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 83 | Anolis OS | Enterprise RPM system; current DNF editions | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 84 | OpenCloudOS | Cloud-oriented RPM system | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 85 | ROSA Fresh | RPM desktop; use a release providing DNF and these package names | [DNF](#dnf-fedora-and-enterprise-rpm-family) |
| 86 | openSUSE Leap | Stable openSUSE release track | [Zypper](#zypper-opensuse-and-suse-family) |
| 87 | openSUSE Tumbleweed | Rolling openSUSE release track | [Zypper](#zypper-opensuse-and-suse-family) |
| 88 | openSUSE Slowroll | Slower rolling openSUSE track | [Zypper](#zypper-opensuse-and-suse-family) |
| 89 | SUSE Linux Enterprise Server | Enterprise system; development repositories may need activation | [Zypper](#zypper-opensuse-and-suse-family) |
| 90 | GeckoLinux | openSUSE-based desktop | [Zypper](#zypper-opensuse-and-suse-family) |
| 91 | Regata OS | openSUSE-based desktop and gaming environment | [Zypper](#zypper-opensuse-and-suse-family) |
| 92 | Mageia | Independent RPM desktop/server system | [URPMI](#urpmi-mageia) |
| 93 | OpenMandriva Lx | Independent RPM desktop; DNF-capable releases | [DNF](#dnf-fedora-and-enterprise-rpm-family) |

### Source-based and independent systems

| # | Distribution | Typical focus / installation note | Build-tool recipe |
| --- | --- | --- | --- |
| 94 | Gentoo Linux | Source-based system with user-selected toolchain | [Portage](#portage-gentoo-and-calculate) |
| 95 | Calculate Linux | Gentoo-based desktop/server environment | [Portage](#portage-gentoo-and-calculate) |
| 96 | NixOS | Declarative system; build inside a Nix development shell | [Nix](#nix-nixos) |
| 97 | GNU Guix System | Declarative system; build inside a Guix environment | [Guix](#guix-gnu-guix-system) |
| 98 | Slackware Linux | Traditional Linux system; development packages required | [Slackpkg](#slackpkg-slackware) |
| 99 | Salix | Slackware-based desktop with dependency-aware tools | [Slapt-get](#slapt-get-salix) |
| 100 | Solus | Independent desktop distribution | [Eopkg](#eopkg-solus) |

## Build-tool recipes

The three priority recipes are above: [Arch/Pacman](#arch-linux),
[Void/XBPS](#void-linux), and [Alpine/APK](#alpine-linux). The remaining recipes
install the same kinds of prerequisites using each family's package manager.
After any recipe, continue to [compile and try](#compile-and-try-voish).

### APT: Debian and Ubuntu family

```sh
sudo apt update && sudo apt install build-essential git
```

`build-essential` pulls in GCC, GNU Make, and libc development headers. Use the
repositories for your actual distro and release. Raspberry Pi OS, Armbian, and
other board-oriented systems compile for their installed architecture; the
x86-64 verification record does not establish ARM support.

### DNF: Fedora and enterprise RPM family

```sh
sudo dnf install gcc make glibc-devel git
```

This route covers conventional writable systems with DNF/DNF5 and matching RPM
package names. Enterprise releases may require registration or enabled
development repositories. ROSA/OpenMandriva and other independent RPM systems
can change package naming; resolve missing packages using their own tools.

For an atomic/immutable edition, use its supported development container or
toolbox instead of treating the host as a writable DNF system. Build, install,
and run Voish inside that environment; it does not become the host login shell.
For example, where Toolbox is already available:

```sh
toolbox create
toolbox enter
sudo dnf install gcc make glibc-devel git
```

These are optional user-invoked development tools, not Voish dependencies.

### Zypper: openSUSE and SUSE family

```sh
sudo zypper install gcc make glibc-devel git
```

SLES may need its matching development module/repositories enabled by the system
administrator. For a transactional or read-only edition, build in its supported
development environment rather than writing to the host root filesystem.

### URPMI: Mageia

```sh
sudo urpmi gcc make glibc-devel git
```

Use the official media configured for your Mageia release.

### Portage: Gentoo and Calculate

```sh
sudo emerge --ask sys-devel/gcc dev-build/make dev-vcs/git
```

An installed Gentoo/Calculate development system normally already has its
selected libc and Linux headers through the system set. Keep that toolchain
consistent with your profile; do not switch libc just to build Voish. The
default `make` target is preferable to assuming every profile supports LTO.

### Nix: NixOS

With a configured nixpkgs channel:

```sh
nix-shell -p stdenv git
```

This opens a development shell with the standard compiler environment and Git.
Compile and try Voish inside it, then use the user prefix below.
This README does not provide a Nix derivation or a `programs.voish` module.
Keep the build environment's store dependencies available: copying the binary
alone to a non-Nix system does not make it portable, and a manual user install
does not by itself register its Nix dependencies as garbage-collection roots.

### Guix: GNU Guix System

```sh
guix shell gcc-toolchain gnu-make git coreutils
```

This supplies GCC with its libc toolchain, GNU Make, Git, and the installation
utilities. Build and run within this environment,
then use a user prefix if desired. No Guix package definition is supplied.
Keep the required store items available; a manually copied binary does not
register its dependencies for garbage collection or become portable to other
systems.

### Slackpkg: Slackware

Run as root on a system with configured Slackware mirrors:

```sh
slackpkg update
slackpkg install gcc binutils make glibc kernel-headers git
```

A full Slackware installation normally includes these tools. On a minimal
installation, ensure their dependencies are present too; Slackpkg does not
resolve dependencies like APT. Return to your user account to compile.

### Slapt-get: Salix

```sh
sudo slapt-get --update
sudo slapt-get --install gcc binutils make glibc kernel-headers git
```

Use your Salix release's configured repositories, then build as a regular user.

### Eopkg: Solus

```sh
sudo eopkg install -c system.devel
sudo eopkg install git
```

The `system.devel` component supplies the native development toolchain. Package
manager/component names can change across future Solus releases; use the
equivalent development set if your release has migrated.

### Manual toolchain requirements

For a distro or release whose package names differ, install equivalents of:

| Requirement | Why it is needed |
| --- | --- |
| C11 compiler (`cc`, GCC, or Clang) | Compile Voish's C source |
| GNU Make (`make`) | Run the repository's build targets |
| libc development headers and startup objects | Compile and link against the installed libc |
| Linker and standard compiler tools | Produce a native Linux executable |
| Git and working certificate trust | Clone/update the HTTPS repository |
| `install` utility | Run `make install` |
| A terminal with a pseudoterminal | Use the interactive editor and job control |

The default build targets your local architecture and libc. It is not a static
universal binary. Voish does not require systemd, OpenRC, runit, Sway, X11, or
Wayland; those are host choices. An interactive terminal still needs to support
the escape sequences used by the editor.

## Compile and try Voish

After installing the prerequisites, use the same source-build steps for every
entry. On NixOS/Guix, stay inside the development environment described above.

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

If you use a root shell instead of `sudo`, run `make install` there from the
checkout. Build as your normal user first. On immutable/container systems, use
the installation location allowed by that environment.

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

## Everyday examples

These examples show the same Voish features on all distributions. External
commands still need to be installed by your distro.

**Run commands and connect a pipeline:**

```sh
voish -c 'printf "%s\n" arch void alpine | sort'
```

`printf` writes three lines, the pipe passes them to `sort`, and `sort` orders
them. `printf` is a Voish builtin here; `sort` is an external utility.

**Write and read a file:**

```sh
voish -c 'printf "hello from Voish\n" > voish-example.txt; cat voish-example.txt'
```

This creates or overwrites `voish-example.txt` in the current directory.

**Use a loop in a script:**

Save this as `example.voish`, then run `voish ./example.voish`:

```sh
for distro in Arch Void Alpine; do
    printf 'Hello, %s!\n' "$distro"
done
```

**Manage a job interactively:**

```sh
sleep 30 &
jobs
fg
```

Run those commands inside an interactive Voish session. `&` starts the job in
the background, `jobs` lists it, and `fg` brings it to the foreground. Ctrl-Z
suspends a foreground job; `bg` resumes a suspended job in the background.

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

## Configure your interactive shell

Create or edit `~/.voishrc` with supported shell syntax. For example:

```sh
alias ll='ls -lh'
alias ..='cd ..'
export EDITOR=vi
```

`ll` becomes a directory-listing shortcut, `..` moves to the parent directory,
and `EDITOR` tells programs which editor to launch. Choose an editor installed
on your system. Add `$HOME/.local/bin` to your existing PATH configuration if
you chose the user installation.

Interactive sessions prefer `~/.voishrc`; if it is absent, they try
`${XDG_CONFIG_HOME:-$HOME/.config}/voish/config`. History is stored privately in
`~/.voish_history`. Noninteractive `-c`, script, and piped sessions skip this
interactive configuration.

To try Voish in a terminal emulator, set that terminal's command to the absolute
path of your installation, such as `/usr/local/bin/voish`, or simply launch
`voish` from your existing shell. The install target does not change your login
shell. Login mode (`voish -l`) also reads system/user profiles, whose syntax must
be supported by Voish.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| `cc: not found` or `make: not found` | Install the toolchain recipe for your distro; on NixOS/Guix, enter the development shell first |
| Missing `stdio.h`, libc headers, or startup objects | Install the development files matching your installed libc and compiler |
| Package name cannot be found | Check your release's official repositories and the manual toolchain requirements; do not mix distro repositories |
| HTTPS clone fails with a certificate error | Check the system clock and distro CA certificate package; keep certificate verification enabled |
| `Permission denied` during installation | Use the user prefix or the appropriate root privilege tool |
| `voish: command not found` after user installation | Try `"$HOME/.local/bin/voish"` and add that directory to PATH |
| A copied executable says `not found` although the file exists | Rebuild on the target system; architecture or dynamic loader/libc may differ |
| An open terminal still behaves like the previous version | Exit it and start a new shell process; record the built commit, not just the version string |
| Non-ASCII characters render incorrectly | Use an installed UTF-8 locale and a suitable terminal font; libc and terminal width rules may differ |
| Arrow/paste behavior differs in a console or multiplexer | Use a terminal supporting the editor's ANSI sequences and bracketed paste; report the terminal and multiplexer versions |
| Tests fail in a container or minimal image | Check PTY access, Python/Bash, required utilities, and `/proc`; the full test environment is broader than the basic runtime |
| Bash-specific scripts fail | Run them explicitly with Bash and check the limitations below |

For a reproducible issue, include your distro/release, `uname -m`, compiler
version, terminal, `voish --version`, source commit, exact command, and expected
versus actual result. See [contribution guidance](CONTRIBUTING.md) and the
[issue tracker](https://github.com/ditzabcd/voishshell/issues).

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
| Void | `sudo xbps-install -S python3 bash coreutils findutils diffutils util-linux` |
| Debian / Ubuntu and derivatives | `sudo apt install python3 bash` |
| Fedora / Nobara / Rocky / AlmaLinux | `sudo dnf install python3 bash libasan libubsan` |
| openSUSE | `sudo zypper install python3 bash` |
| Alpine (root) | `apk add python3 bash coreutils findutils diffutils util-linux` |

Sanitizer library packages depend on compiler/distribution versions; install
the matching ASan/UBSan libraries if the compiler reports them missing. Minimal
images may also need GNU utilities used by the fixtures. These commands are
prerequisite guidance, not a record of cross-distro test runs.

For the other families, install Python 3, Bash, and the utilities required by
the fixtures through their own package manager. A container run establishes
behavior in that container, not full desktop, login, or hardware compatibility.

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

## Distribution documentation

Use the upstream documentation for release-specific package management and
development environment setup:

- [Arch package management](https://wiki.archlinux.org/title/Pacman)
- [Void package management](https://docs.voidlinux.org/xbps/index.html) and
  [base-devel package definition](https://github.com/void-linux/void-packages/blob/master/srcpkgs/base-devel/template)
- [Alpine package management](https://docs.alpinelinux.org/user-handbook/0.1a/Working/apk.html)
- [Debian development tools](https://www.debian.org/doc/manuals/debian-reference/ch02.en.html)
- [Fedora documentation](https://docs.fedoraproject.org/)
- [openSUSE documentation](https://doc.opensuse.org/)
- [Mageia documentation](https://wiki.mageia.org/en/Documentation)
- [Gentoo handbook](https://wiki.gentoo.org/wiki/Handbook:Main_Page)
- [NixOS development shells](https://nixos.org/manual/nixpkgs/stable/#sec-pkgs-mkShell)
- [Guix development environments](https://guix.gnu.org/manual/en/html_node/Invoking-guix-shell.html)
- [Slackware documentation](https://docs.slackware.com/)
- [Salix documentation](https://docs.salixos.org/)
- [Solus help center](https://help.getsol.us/)

Distribution descriptions help choose the right recipe; they do not imply
endorsement, an official package, or verified Voish compatibility.

## License

Copyright (C) 2026 ditzabcd and contributors.

Voish is free software licensed under the **GNU General Public License,
version 3 only** (`GPL-3.0-only`). You may redistribute and modify it under
those terms. It is provided without any warranty, including the implied
warranties of merchantability or fitness for a particular purpose.
See [LICENSE](LICENSE) for the full terms.
