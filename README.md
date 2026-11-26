# mpq-tools

[![CI](https://github.com/mbroemme/mpq-tools/actions/workflows/ci.yml/badge.svg)](https://github.com/mbroemme/mpq-tools/actions/workflows/ci.yml)
[![GitHub
release](https://img.shields.io/github/release/mbroemme/mpq-tools?style=flat&label=release&cacheSeconds=21600)](https://github.com/mbroemme/mpq-tools/releases)
[![GitHub
issues](https://img.shields.io/github/issues/mbroemme/mpq-tools?style=flat&label=issues&cacheSeconds=21600)](https://github.com/mbroemme/mpq-tools/issues)
[![GitHub
forks](https://img.shields.io/github/forks/mbroemme/mpq-tools?style=flat&label=forks&cacheSeconds=21600)](https://github.com/mbroemme/mpq-tools/network/members)
[![GitHub
stars](https://img.shields.io/github/stars/mbroemme/mpq-tools?style=flat&label=stars&cacheSeconds=21600)](https://github.com/mbroemme/mpq-tools/stargazers)
[![License:
GPL-2.0-or-later](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GitHub
downloads](https://img.shields.io/github/downloads/mbroemme/mpq-tools/total?style=flat&label=downloads&cacheSeconds=21600)](https://github.com/mbroemme/mpq-tools/releases)

Command-line utility for inspecting MoPaQ (MPQ) archives and extracting
their members.

## Overview

MPQ is a proprietary archive format created by Mike O'Brien in 1996 for
Diablo. Blizzard also used it in Diablo II, StarCraft, Warcraft II:
Battle.net Edition, Warcraft III, and World of Warcraft.

mpq-tools runs on Linux, macOS, FreeBSD, OpenBSD, NetBSD, Oracle Solaris,
illumos and Windows.

## Features

* Inspect and extract MPQ archives of format versions 1 through 4,
  including archives embedded at a non-zero file offset.
* Display archive and member metadata, including format version, offsets,
  member counts, sizes, and storage flags.
* List and extract all archive members or individually selected members
  by zero-based index. Extract can also select members by archive name.
* Extract compressed and encrypted members through libmpq, subject to the
  available decryption context.
* Stream archive members without requiring a complete member buffer in
  the utility.
* Preserve resolved member paths without replacing existing files.
* Publish extracted files from temporary output, preserving existing
  destinations if extraction fails before publication.
* Provide a unified command-line interface with consistent diagnostics and
  scriptable exit statuses.

## Requirements

Install the development files for [libmpq](https://github.com/mbroemme/libmpq)
0.9.0 or later. CI uses commit `2ff8f71f8c193dfeea8b414f3e787696ca6d855b`.

## Building

Run the commands for your platform from the mpq-tools source directory.
Installation includes the `mpq` command and its manual page.

Autotools builds use `pkg-config` to locate libmpq. For a Git checkout,
install GNU Autoconf and Automake and run `sh autogen.sh` to generate
`configure`. Generated source distributions already include `configure`,
so skip the bootstrap command.

For a private libmpq installation, add the directory containing
`libmpq.pc` to `PKG_CONFIG_PATH`. If you use a shared library, make sure
the runtime loader can find it too. For example, with libmpq installed
under `${HOME}/.local` on Linux:

```sh
export PKG_CONFIG_PATH="${HOME}/.local/lib/pkgconfig${PKG_CONFIG_PATH:+:${PKG_CONFIG_PATH}}"
export LD_LIBRARY_PATH="${HOME}/.local/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
pkg-config --atleast-version=0.9.0 libmpq
```

### Unix (Autotools)

Install a C compiler, GNU make and pkg-config using the instructions
for your system below. Install the libmpq development files separately.

On Linux, use the commands as shown. On FreeBSD, OpenBSD, NetBSD,
OmniOS and Oracle Solaris, use `gmake` and `gmake install` in place of
`make` and `make install`.

```sh
sh autogen.sh
./configure --prefix="${HOME}/.local"
make
make install
"${HOME}/.local/bin/mpq" --version
```

Add `${HOME}/.local/bin` to `PATH` to run `mpq` from any directory.

#### Debian or Ubuntu

```sh
sudo apt install build-essential autoconf automake pkg-config
```

#### Fedora

```sh
sudo dnf install gcc make autoconf automake pkgconf-pkg-config
```

#### openSUSE

```sh
sudo zypper install gcc make autoconf automake pkg-config
```

#### Arch Linux

```sh
sudo pacman -S --needed base-devel
```

#### FreeBSD

The base system includes Clang. Install the build tools as root.

```sh
pkg install autoconf automake gmake pkgconf
```

#### OpenBSD

Use the base compiler and `pkg-config`. Install the tools as root.
This example uses Autoconf 2.72 and Automake 1.19.

```sh
pkg_add autoconf%2.72 automake%1.19 gmake
```

In your build shell, select the installed versions and include the
package directories in the compiler and linker search paths.

```sh
export AUTOCONF_VERSION=2.72
export AUTOMAKE_VERSION=1.19
export CPPFLAGS="-I/usr/local/include ${CPPFLAGS:-}"
export LDFLAGS="-L/usr/local/lib ${LDFLAGS:-}"
```

#### NetBSD

Use the base compiler. Install the build tools as root using pkgsrc
binary packages.

```sh
pkg_add autoconf automake gmake pkgconf
```

Add the pkgsrc tools to your build shell's search path.

```sh
export PATH="/usr/pkg/bin:${PATH}"
```

#### OmniOS (illumos)

Install GCC, the system headers and build tools with administrative
privileges.

```sh
pkg install developer/gcc14 system/header developer/build/autoconf \
  developer/build/automake developer/build/gnu-make developer/pkg-config
```

Select GCC and the native utilities in your build shell.

```sh
export PATH="/usr/bin:/usr/gnu/bin:${PATH}"
export CC=gcc
```

#### Oracle Solaris

Install GCC, the system headers and build tools with administrative
privileges.

```sh
pkg install developer/gcc-14 system/header developer/build/autoconf \
  developer/build/automake developer/build/gnu-make developer/build/pkg-config
```

Select GCC and the GNU and XPG4 utilities in your build shell.

```sh
export PATH="/usr/gnu/bin:/usr/xpg4/bin:${PATH}"
export CC=gcc
```

### macOS (Apple toolchain with Autotools)

Install Apple's Command Line Tools with `xcode-select --install` if
needed. With Homebrew, install `pkg-config` and the tools for Git builds:

```sh
brew install pkgconf autoconf automake
```

With a matching libmpq development installation, build and install
using Apple Clang and `/usr/bin/make`.

```sh
sh autogen.sh
CC=/usr/bin/clang ./configure --prefix="${HOME}/.local"
/usr/bin/make
/usr/bin/make install
"${HOME}/.local/bin/mpq" --version
```

Add `${HOME}/.local/bin` to `PATH` to run `mpq` from any directory.

### Windows

mpq-tools supports two native Windows builds. Use CMake with Microsoft
Visual C++ (MSVC) or Autotools with MinGW-w64. Both produce `mpq.exe`
with the same `info`, `list` and `extract` commands.

Choose a libmpq build that matches your compiler and target architecture.
The examples below use Visual Studio x64 and MSYS2 UCRT64 respectively.

#### MSVC (CMake)

CMake builds require the native Microsoft Visual C compiler. Install
CMake 3.21 or later, the Visual Studio C++ build tools with C11 support
and a Windows SDK that supports C11.

Use Developer PowerShell and a shared libmpq installation built with MSVC
for the same target architecture. See the [libmpq MSVC build instructions]
for the dependency setup.

For x64, set `$libmpq` to your libmpq prefix. The example assumes its
DLLs are in `bin`. Add any separate codec DLL directories to `PATH` or
place the DLLs beside the installed `mpq.exe`.

```powershell
$libmpq = "$HOME\libmpq-install"
cmake -S . -B build-msvc -A x64 "-DCMAKE_PREFIX_PATH=$libmpq"
cmake --build build-msvc --config Release --parallel
cmake --install build-msvc --config Release --prefix install-msvc
$env:PATH = "$libmpq\bin;$env:PATH"
.\install-msvc\bin\mpq.exe --version
```

[libmpq MSVC build instructions]: https://github.com/mbroemme/libmpq/blob/2ff8f71f8c193dfeea8b414f3e787696ca6d855b/README.md#msvc-cmake

#### MinGW-w64 (Autotools)

Open the MSYS2 UCRT64 shell and install the build tools:

```sh
pacman -S --needed make autoconf-wrapper automake-wrapper \
  mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf
```

Install a matching UCRT64 build of libmpq separately. Keep its DLL and
the matching codec DLLs on `PATH`. For a private prefix, add its `bin`
directory to `PATH` and its `lib/pkgconfig` directory to `PKG_CONFIG_PATH`.

```sh
export ACLOCAL_PATH="/ucrt64/share/aclocal${ACLOCAL_PATH:+:${ACLOCAL_PATH}}"
sh autogen.sh
./configure --prefix="${HOME}/.local"
make
make install
"${HOME}/.local/bin/mpq.exe" --version
```

Add `${HOME}/.local/bin` to the shell's `PATH` to run `mpq` directly.

## Usage

```text
mpq [OPTIONS] COMMAND
mpq info [OPTIONS] ARCHIVE...
mpq list [OPTIONS] ARCHIVE
mpq extract [OPTIONS] ARCHIVE
mpq -h | --help
mpq -v | --version
```

Use `mpq --help` or `mpq --version` on its own. For help with a command,
run `mpq COMMAND --help` or `mpq COMMAND -h`.

Place global options before the command and command options before the
archive paths. Use `--` after the command to end option parsing before a
path that starts with a hyphen. A lone `-` is a literal archive path.

Long options that take an argument accept either a space or an equals sign
between the option and its argument.

On Windows, use ASCII for commands, options and index digits. Wildcards
are literal. Archive paths, external listfile paths and explicit member
names must be representable without loss in the active Windows ANSI code
page. The extraction directory can contain Unicode characters outside
that code page.

Use `--verbose` before the command for operation and selection details.
Diagnostics and verbose output go to stderr. Requested data, help and
version information go to stdout. See [mpq(1)](docs/man1/mpq.1) for the
full option descriptions and more examples.

### mpq info

Show the format, archive offset, member count, packed and unpacked sizes
and savings for one or more archives.

```sh
mpq info first.mpq second.mpq
```

For MPQ v4, the raw MD5 chunk size describes a storage setting. It does
not indicate that checksums were verified.

### mpq list

List all members, select individual indexes or supply an external
listfile to resolve filenames.

```sh
mpq list archive.mpq
mpq list -i 0 -i 2 archive.mpq
mpq list --listfile names.txt archive.mpq
mpq --verbose list archive.mpq
```

Use `-i INDEX` or `--index INDEX` with an unsigned 32-bit decimal index.
Index 0 selects the first member. Repeat the option to list members in
the order given. Indexes can change if the archive is rebuilt.

The table shows each member's index, offset relative to the archive start,
packed and unpacked sizes, savings, flags and filename. The summary shows
how many members were listed and how many names were resolved. Repeated
selections count each time.

External listfiles must use the filename encoding expected by the archive.
An initial UTF-8 byte order mark (BOM) is ignored.
UTF-16 listfiles are unsupported.

Use one filename per line in each external listfile. Repeat
`--listfile PATH` to search files in order before the archive's neutral
`(listfile)`. The first matching candidate appears in the `Filename`
column. Unresolved members get a generated name such as `file000000.bin`.
A resolved candidate can differ from the original filename. The listing
escapes control and non-ASCII bytes as `\xHH`, doubles backslashes and
shows a lone hyphen as `\x2D`.

### mpq extract

Without selectors, `mpq extract` extracts all members in index order.
By default, it writes files in the current directory using the member
index padded to at least six digits, starting with `file000000.bin`.
Each successful extraction replaces any file of the same generated name.

```sh
mpq extract -i 0 -i 2 archive.mpq
mpq extract --name large.bin archive.mpq
mpq extract -i 1 --listfile names.txt archive.mpq
mpq extract --quiet -i 0 -i 2 archive.mpq
```

The first command writes `file000000.bin` and `file000002.bin`. Selecting
by name also produces an index-based filename. The `.bin` extension does
not identify the payload type.

Use `-i INDEX` or `--index INDEX` with the zero-based index from `mpq list`.
Use `-n NAME` or `--name NAME` for a literal archive name.
Quote shell metacharacters to pass them literally. libmpq defines lookup
semantics for each archive format. A missing or ambiguous name fails the
operation. Use an index to disambiguate. Repeat and mix name and index
selectors in the desired order. Default extraction processes repeated
selections each time.

Direct name selection needs no listfile. In the default mode, `mpq` reads
listfiles only when you supply `--listfile PATH`. For numeric selection or
extraction of all members, a verified name can help recover a missing
decryption seed. Listfiles supply names without selecting members.

Use `-q` or `--quiet` after `extract` to suppress successful extraction
notices. Quiet and verbose are mutually exclusive.

#### Preserving member paths

With `--preserve-paths`, `mpq` never replaces an existing entry, even
when it falls back to a generated filename.

```sh
mkdir output
mpq extract --preserve-paths -C output archive.mpq
```

Use `-C DIR` or `--directory DIR` with `--preserve-paths` to select an
existing directory. The default is the current directory. Relative archive
and listfile paths still refer to the working directory.

`mpq` reads the internal listfile automatically after any explicit
listfiles. It uses the first matching name as the output path. If no
mapping exists, it uses the name supplied with `--name` or falls back to
the generated filename. Both slashes and backslashes separate directories.
Before writing, `mpq` rejects unsafe, duplicate or conflicting paths,
including names that differ only in ASCII case. It creates missing
intermediate directories.

Use a trusted local directory tree. Keep the archive, working directory,
destination hierarchy and mounts stable throughout extraction. With
`--preserve-paths`, `mpq` rejects symbolic links at the selected directory
and along member paths below it. On Windows, it also rejects junctions and
other reparse points there. Mounts, including Linux bind mounts, can
redirect output. If in doubt, start with an empty private directory
without unexpected mounts.

#### Writing files

Both modes stream each member to a temporary file and publish it only
after successful decoding and closure of both streams. Unless quiet,
`mpq` prints `Extracted:` followed by the relative output path on success.
Extraction stops on the first failure. Earlier files and new directories
can remain in place.

The directory must permit temporary file creation and publication.
Replacement can require space for both old and new content and can change
the inode and metadata. On POSIX, the published file inherits the temporary
file's restrictive mode, normally `0600`. If extraction fails, `mpq` tries
to remove its temporary file and reports cleanup failures. Abnormal
termination can leave temporary files behind.

## Limitations

Resolved extraction requires compatible local storage. On Unix-like
systems, the destination must support hard links. Remote filesystems
and concurrent changes to the destination tree are unsupported.

On Windows, use an ordinary relative path or a full local drive path for
the destination. Avoid parent navigation, device names, trailing spaces
or periods, and paths beyond the ordinary Windows length limit. UNC and
extended-length paths are unsupported. Resolved member paths must use
printable ASCII on all platforms. On Windows, a short name that refers
to a different directory spelling is rejected in a member path. A rare
name collision can briefly expose an empty destination before extraction
stops. If cleanup fails, the empty file may remain.

The utility provides read-only archive operations. Archive and compression
support depends on the linked libmpq. Extraction uses its public streaming
interface in a single pass with applicable sector checks. Ordinary streaming
does not automatically validate logical whole-file CRC32 or MD5 attributes.
The CLI provides no explicit integrity or signature verification.

## Documentation

Use `man mpq` for the installed manual. See [`mpq(1)`](docs/man1/mpq.1)
for the source.

## Contributing

Report problems through [GitHub Issues](https://github.com/mbroemme/mpq-tools/issues).
Include the command, both version numbers shown by `--version`, and the
output you observed. Provide a minimal reproducible example when possible
and avoid uploading copyrighted game archives. Testing against existing
archives and reporting reproducible failures helps the project.

## Authors

Maik Broemme initiated mpq-tools. The developers include:

* Maik Broemme
* Tilman Sauerbeck
* Forrest Voight
* Georg Lukas

## Thanks

Thanks to the contributors whose earlier work helped make mpq-tools possible:

* Ladislav Zezula for creating StormLib.
* Marko Friedemann for the initial StormLib port to Linux.
* Tom Amigo for early work deciphering the MoPaQ format.
* ShadowFlare for the ShadowFlare MPQ API.
* Justin Olbrantz (Quantam) for creating a client using that API.

## Licensing

The utilities and manual pages are distributed under the GNU General
Public License, version 2 or any later version (GPL-2.0-or-later).
See [COPYING](COPYING) for the license text.
