# Rattle for Windows: write, prove and build on Windows alone

This repository holds Rattle's compiler and its checker of proofs for Windows, so that a program is proved and built
on Windows with no Linux at all.

It is a fork of [qubitpage/rattle-windows](https://github.com/qubitpage/rattle-windows) at commit `31a6c67`, which is
itself a fork of [anthropics/rattle](https://github.com/anthropics/rattle). Some changes to the checker come from
[rattle-foundation/rattle](https://github.com/rattle-foundation/rattle), under their authors' names. It is not
affiliated with any of these projects, and nothing of it was sent to them.

[Rattle](https://github.com/anthropics/rattle) is Anthropic's Rust-like language. A function states **promises** about
what it does, and the checker, AnTT, proves them for every input. The port that this forks makes Windows programs with
a compiler that is built on Linux, and its Windows download compiles without proving. Here two commands build the
compiler, `rattle.exe`, and the checker, `antt.dll`:

```
> coil dll . out
...
Cargo builds antt.dll, which takes a while: FOLDER/out/dll.log
FOLDER/out/antt.dll: SHA-256 9a2fc383f3a8d8c30033e8875567de1ad464200801887644da58d2df319aa9e3
> coil rattle . out
...
the layer: 188 of its cases pass, none fails. fuzz 1: 15145 names (3426 opened), 20000 calls, 0 changes outside the folder
...
FOLDER/out/rattle.exe: SHA-256 afb6137b9be406cbffacccc3ebc4ae5cfbc055e1fbb3cdec6043822a02c40b58
```

`coil` is [Coil](https://github.com/vromanov/rattle-coil), the tool that proves and builds Rattle on Windows. A
**crate** is one library or program, a folder with its sources and proofs. Coil's
[glossary](https://github.com/vromanov/rattle-coil/blob/main/docs/glossary.md) explains the other words of Rattle.

## What you can do with it

| You want to | Run |
|---|---|
| check the promises of a crate on Windows | `coil build CRATE` |
| make a Windows program of it | `coil exe CRATE hello.exe` |
| build the checker from its sources | `coil dll . out` |
| build the compiler from its sources | `coil rattle . out` |
| see where the functions of a program that calls DLLs lie, for a profiler | read `hello.exe.map` beside it |
| write windows, files and network code | follow the port's guides in [its README](README-QUBITPAGE.md) |

## Get started

You need:

- Windows 11 on x64, with Developer Mode on, since the sources hold symbolic links;
- Git, Python 3 as `python`, and Rust `nightly-2026-08-15` through `rustup`;
- the Build Tools of Visual Studio with the C++ workload: Cargo links with them, and the C runtime comes from them;
- GCC 13.2.0 of WinLibs, `winlibs-x86_64-posix-seh-gcc-13.2.0-mingw-w64msvcrt-11.0.1-r4.zip` from
  [its releases](https://github.com/brechtsanders/winlibs_mingw/releases), SHA-256
  `32959c4557378df2766bb0909126ec920df4688c444fd7f8bd0ad3b3ad97d776`. Unpack it so that `mingw64\bin\gcc.exe` lies
  in Coil's home, or name its `mingw64` folder in `COIL_MINGW`;
- Coil with a toolchain, from [its releases](https://github.com/vromanov/rattle-coil/releases). The toolchain's
  `rattle.exe` builds the first compiler;
- 17 GB of free memory, and about 4 GB of free disk on a drive with clusters of 4 KB. Larger clusters cost much
  more, since most files are small: with 1 MiB it is about 145 GB;
- about 40 minutes, and more than an hour on a busy computer.

Two names in the sources hold `*`, which Windows doesn't allow, so the checkout leaves those two files out. It
leaves out the mathematics library too, which is large and which no build reads:

```
git clone -c core.autocrlf=false -c core.symlinks=true -c core.longpaths=true -c core.protectNTFS=false --no-checkout https://github.com/vromanov/rattle-windows
cd rattle-windows
git sparse-checkout set --no-cone "/*" "!/antt/mathlib/" "!pushout_iso*.antt"
git checkout main
coil dll . out
coil rattle . out
```

Neither build downloads. If Cargo says that a crate is missing, run `cargo +nightly-2026-08-15 fetch --locked` in the
folder of the manifest that it names, and run the command again.

`out` then holds `antt.dll`, `rattle.exe`, the list of its functions `rattle.exe.map`, the C layer `blobs.rt` and the
logs of each step.

## How to use it

| Command | What it does |
|---|---|
| `coil dll FORK FOLDER` | builds `antt.dll` from this checkout into `FOLDER`, with about 10 GB of memory |
| `coil rattle FORK FOLDER` | builds `rattle.exe` and its map into the folder that `coil dll` filled, with about 17 GB of memory |

Both ask for the free room before they begin. `COIL_TOOLCHAIN` names the toolchain whose `rattle.exe` builds the
first compiler, and `CARGO_BUILD_JOBS` limits how many crates Cargo builds at once.

The two programs are the compiler and the checker of a Coil toolchain. In a checkout of Coil:

```
coil lay tests/toolchain.txt PATH-OF-THIS-CHECKOUT PATH-OF-out
coil prepare FOLDER-THAT-lay-NAMED
```

`prepare` proves the standard library once, in about 4 minutes. It asks for 12 GB of free memory, and takes up to
23 GB when they are free. Then `coil build`,
`coil exe` and the other commands work with these programs: see Coil's
[commands](https://github.com/vromanov/rattle-coil/blob/main/docs/commands.md).

## What is proved, and what isn't

A promise says what a function does for every input. This one is of the reader of a **pack**, one file that holds the
files of a toolchain:

```rust
pub fn piece(bytes: &[u8], at: usize, size: usize) -> Option<&[u8]>
    ensures { (found : _) → result ≡ Some found → found.now ≡ take size (drop at bytes.now) }
    ensures fits { (found : _) → result ≡ Some found → at + size ≤ length bytes.now }
    ensures none { result ≡ None → length bytes.now < at + size }
```

If it returns bytes, they are exactly the `size` bytes from `at`, and all of them lie in the input. If it returns
nothing, they don't fit. The promises stand in `rattle/bootstrap/image/windows/pack`, and Coil checks their proofs.
The DLL itself runs a twin of this reader written in Rust, which no proof covers.

The rest:

- **The rules of the checker are upstream's.** No file of AnTT's kernel or of its terms is changed. The changes to
  AnTT are in how it reads files, in how it calls the system, in how it finds proofs and in which texts it refuses:
  see the [changelog](CHANGELOG.md). It can start from the proofs that an earlier check found. The kernel checks each
  of them again, as it checks one that a search found.
- **The compiler's changes are not proved.** Upstream proves its compiler on Linux. Those proofs were not run on the
  sources of this fork.
- **The C layer** that answers Linux's system calls on Windows is tested, not proved: `coil rattle` runs its cases
  and a fuzzer over names and calls before it uses it. It cures
  23 faults of the port's layer, which the [changelog](CHANGELOG.md) lists.
- **The same bytes from any folder** is what the builds are made for. It was not measured for the sources as they are.

## Limits

- Tried on Windows 11 on x64 alone. The Linux build of the upstream sources was not run with these changes.
- Both programs import only DLLs that Windows 11 brings, and each command refuses its program otherwise. They were not
  tried on a freshly installed Windows.
- The first compiler comes from a toolchain: these sources don't bootstrap from nothing.
- Of the 1,538 tests of AnTT's command line that ran to the end on Windows, 43 fail. Most want paths with `/`, or files
  of Linux such as `/dev/full`. Two of the 207 test programs, `incremental_oracle` and `walks_oracle`, were stopped after
  10 minutes. Coil takes `antt.dll`, not the command line.
- `coil rattle` runs each compiler in Coil's sandbox. Nobody has reviewed all of the port's sources, so run the
  compiler that you built in a sandbox too.

## Build from source and test

`coil rattle` tests the C layer itself. The rest, from the root of the checkout:

```
coil all rattle/bootstrap/image/windows        # the pack's reader and the step counter: proofs and planted bugs
cd out\dll-tree\winlibc                        # after coil dll . out
cargo +nightly-2026-08-15 test                 # the part of libc made of Windows calls
```

The tests of AnTT's elaborator run on Windows with this fork's stand-ins for `libc` and `mimalloc`. In Git Bash, from
the root of the checkout:

```
cd antt
W=../rattle/bootstrap/image/windows
cargo +nightly-2026-08-15 test -p antt-elab --lib \
    --config "patch.crates-io.libc.path='$W/winlibc'" --config "patch.crates-io.mimalloc.path='$W/mimalloc'"
git checkout Cargo.lock                        # cargo wrote the stand-ins into it
```

6,335 tests pass, none fails, and 43 are marked to be left out. Don't add `--release`: some tests need the debug
assertions.

To take in what upstream changed, then build and test again:

```
git remote add upstream https://github.com/qubitpage/rattle-windows
git fetch upstream
git merge upstream/main
```

## Help, contributing, license

- Questions, bugs and ideas about this fork: open an issue here, not at the projects that it forks. Maintained by
  [@vromanov](https://github.com/vromanov).
- [CONTRIBUTING.md](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md), [security](SECURITY.md),
  [changes](CHANGELOG.md).
- [Apache License 2.0](LICENSE), as upstream. [NOTICE](NOTICE) says what this fork changed.
- The port's README is [README-QUBITPAGE.md](README-QUBITPAGE.md), Anthropic's is
  [README-ANTHROPIC.md](README-ANTHROPIC.md).

## The other repositories

- [rattle-coil](https://github.com/vromanov/rattle-coil): proves and builds Rattle on Windows.
- [rattle-base](https://github.com/vromanov/rattle-base): proved libraries for any program.
- [rattle-gui](https://github.com/vromanov/rattle-gui): an engine for windows with proved parts.
- [gui-hands](https://github.com/vromanov/gui-hands): works a window without a person, for tests.
- [diskmap](https://github.com/vromanov/diskmap): a program that shows what fills a disk.
- [langbench](https://github.com/vromanov/langbench): the same tasks in several languages, timed.
