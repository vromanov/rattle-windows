# Rattle for Windows, built and checked on Windows

A fork of [qubitpage/rattle-windows](https://github.com/qubitpage/rattle-windows) at commit `31a6c67`, which is
itself a fork of [anthropics/rattle](https://github.com/anthropics/rattle). It adds the checker of proofs for
Windows, and builds it and the compiler on Windows. It is not affiliated with either project, and nothing of it was
sent to them.

Rattle is Anthropic's Rust-like language: a function states promises about what it does, and the checker, AnTT,
proves them. The port that this forks makes Windows programs with a compiler that is built on Linux, and its Windows
download compiles without proving. Here two commands build `rattle.exe` and `antt.dll` from these sources, so a
proof is checked on Windows with no Linux at all:

```
> coil dll . out
...
FOLDER/out/antt.dll: SHA-256 e9c7943e5d388125408e82dd581f74560aadb1c30e4ad5dfbff9645936625654
> coil rattle . out
...
FOLDER/out/rattle.exe: SHA-256 fd3cc0e684e08f2b70f03b4f184550e2deb5539a5566d74fcfa15f62821e3ae8
```

## What it adds

| Addition | What you get |
|---|---|
| `antt.dll` | the checker of proofs as a Windows DLL beside `rattle.exe` |
| the two builds | the same bytes from whatever folder you build in, and no path of your computer in them |
| a pack | the checker can read the files of a toolchain from one mapped file, not from tens of thousands |
| file calls of several threads | a step that reads files on several threads no longer waits on one lock |
| names as on Linux | the compiler reads a source file only under its own name, not under another letter case |
| a map of functions | `FILE.exe.map` beside a program that calls DLLs, for a profiler |

The builds are two commands of [Coil](https://github.com/vromanov/rattle-coil), the tool that proves and builds
Rattle on Windows.

## Build

You need:

- Windows 11 on x64, with Developer Mode on, since the sources hold symbolic links;
- Git, Python 3 as `python`, and Rust `nightly-2026-08-15` through `rustup`;
- the Build Tools of Visual Studio with the C++ workload: Cargo links with them, and the C runtime comes from them;
- GCC 13.2.0 of WinLibs, `winlibs-x86_64-posix-seh-gcc-13.2.0-mingw-w64msvcrt-11.0.1-r4.zip` from
  [its release](https://github.com/brechtsanders/winlibs_mingw/releases), SHA-256
  `32959c4557378df2766bb0909126ec920df4688c444fd7f8bd0ad3b3ad97d776`. Unpack it so that `mingw64\bin\gcc.exe` lies
  in Coil's home, or name its `mingw64` folder in `COIL_MINGW`;
- Coil with a toolchain. The toolchain's `rattle.exe` builds the first compiler. Coil has no release yet, so today
  only people who have one can build;
- 17 GB of free memory, about 4 GB of free disk on a drive with clusters of 4 KB, and about 40 minutes.
  Larger clusters cost much more, since most files are small: with 1 MiB it is about 145 GB.

Two names in the sources hold `*`, which Windows doesn't allow, so the checkout leaves those two files out. It
leaves out the mathematics library too, which is large and which no build reads:

```
git clone -c core.autocrlf=false -c core.symlinks=true -c core.longpaths=true -c core.protectNTFS=false --no-checkout https://github.com/vromanov/rattle-windows
cd rattle-windows
git sparse-checkout set --no-cone "/*" "!/antt/mathlib/" "!pushout_iso*.antt"
git checkout main
```

Then build, with the output in any folder:

```
coil dll . out
coil rattle . out
```

Neither command downloads. If Cargo says that a crate is missing, run `cargo +nightly-2026-08-15 fetch --locked` in
the folder that the message names, and run the command again.

`out` then holds `antt.dll`, `rattle.exe`, the map of its functions `rattle.exe.map`, `blobs.rt` and the logs. Both
programs run on a clean Windows 11: they carry their C runtime, and each command refuses its program if it imports
a DLL that such a Windows may lack.

## Use

The two programs are the compiler and the checker of a Coil toolchain. In a checkout of Coil, with this folder as
the port:

```
coil lay tests/toolchain.txt PATH-OF-THIS-CHECKOUT PATH-OF-out
coil prepare FOLDER-THAT-lay-NAMED
```

`prepare` proves the standard library once, and takes about 9 minutes and 14 GB of memory. Then `coil build`,
`coil exe` and the other commands work with these programs.

## What is proved, and what isn't

- **The rules of the checker are upstream's.** No file of AnTT's kernel or of its terms is changed. The changes to
  AnTT are in how it reads files and how it calls the system.
- **The compiler's changes are not proved.** Upstream proves its compiler on Linux. Those proofs were not run on the
  sources of this fork.
- **The reader of a pack** is written in Rattle and proved, in `rattle/bootstrap/image/windows/pack`. The DLL runs a
  hand-written twin of it in Rust, which no proof covers.
- **The C layer** that answers Linux's system calls on Windows is tested, not proved: `coil rattle` runs its cases
  and a fuzzer over names and calls before it uses it.
- **The same bytes** from two folders is what was measured, not a proof.

## Limits

- Tried on Windows 11 on x64 alone. The Linux build of the upstream sources was not run with these changes.
- The first compiler comes from a toolchain: these sources don't bootstrap from nothing.
- `coil rattle` runs each compiler in Coil's sandbox. Nobody has reviewed all of the port's sources, so run the
  compiler you built in a sandbox too.

## Test

`coil rattle` tests the layer itself. The rest, from the root of the checkout:

```
coil all rattle/bootstrap/image/windows        # the pack's reader and the step counter: proofs and planted bugs
cd out\dll-tree\winlibc                         # after coil dll . out
cargo +nightly-2026-08-15 test                 # the stand-in for libc
```

## News from upstream

```
git remote add upstream https://github.com/qubitpage/rattle-windows
git fetch upstream
git merge upstream/main
```

Then build and test again.

## More

- The port's own README, with its guides for Windows and Android: [README-QUBITPAGE.md](README-QUBITPAGE.md).
  Anthropic's: [README-ANTHROPIC.md](README-ANTHROPIC.md).
- Changes: [CHANGELOG.md](CHANGELOG.md). Contributing: [CONTRIBUTING.md](CONTRIBUTING.md). Security:
  [SECURITY.md](SECURITY.md).
- License: the [Apache License 2.0](LICENSE), as upstream. [NOTICE](NOTICE) says what this fork changed.
- Questions, bugs and ideas about this fork: open an issue here, not at the projects that it forks. Maintained by
  [@vromanov](https://github.com/vromanov).
