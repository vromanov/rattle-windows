# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/). This file lists what the fork changed. The port's own history is in
[README-QUBITPAGE.md](README-QUBITPAGE.md) and in the commits.

## [Unreleased]

### Added

- `antt.dll`: the checker of proofs as a Windows DLL, so that proofs are checked on Windows.
- `rattle.exe` and `antt.dll` are built on Windows, the same bytes from any folder. They need no DLL that a clean
  Windows 11 may lack.
- `FILE.exe.map`: where each function of a program that calls DLLs lies.
- A pack: the checker reads a toolchain's files from one mapped file.

### Changed

- Calls on files of several threads run beside each other in the layer for Linux's system calls.
- Each output of a step is written beside its place and then renamed, so no reader sees half a file.
- On Windows the compiler reads a source file only under its own name.
