# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/). This file lists what the fork changed. The port's own history is in
[README-QUBITPAGE.md](README-QUBITPAGE.md) and in the commits.

## [Unreleased]

### Added

- `rattle compile` writes `FILE.map` beside a program: where each item lies and which places name others.
- `antt.dll`: the checker of proofs as a Windows DLL, so that proofs are checked on Windows.
- `rattle.exe` and `antt.dll` are built on Windows. They import only DLLs that Windows 11 brings.
- `FILE.exe.map`: where each function of a program that calls DLLs lies.
- A pack: the checker reads a toolchain's files from one mapped file.
- With `RATTLE_FOUND` naming a file, `antt.dll` keeps the proofs that its searches found and starts from them the
  next time. The kernel checks each of them again, and a file that is damaged costs only the searches.
- With `RATTLE_SEARCH_LIMIT` set too, the search for a goal ends at a multiple of the steps that it took before, and
  the file is only read. Coil doesn't set it.
- With `RATTLE_TIMES` set, `antt.dll` says what the check of each declaration took, in time and in steps.

### Changed

- More goals are proved without a proof by hand. `grind` builds records field by field, also nested ones, and reads
  character and text literals. `cc` and `omega` try again what a spent clock had cut short, `omega` divides a numeral
  by 0, and `unfold … in` works over the result of a recursive call.
- The default tactic tries `grind` with the ruleset first, and then `grind_qf`. A trial of eight libraries takes a
  third fewer checking steps, and no goal that was proved stays open.
- Calls on files of several threads run beside each other in the layer for Linux's system calls.
- Each output of a step is written beside its place and then renamed, so no reader sees half a file.
- On Windows the compiler reads a source file only under its own name.

### Fixed

- Seven ways in which a made-up text could be read otherwise than written, or a verdict could leave something out. They
  come from the soundness record of [rattle-foundation](https://github.com/rattle-foundation/rattle), whose numbers
  these are: E172, E269, E291, E302 and R89 for operators, imports and unreadable files, C104 for the axioms of a
  module that another one passes on whole, C125 for old parts of a check that can't be moved away.
- A program that is given a pack that it can't open ends with the path and the reason. It went on without it.
- Two checks can share one cache on Windows, also an empty one. While one of them replaced a file, Windows refused it to
  the other for about a millisecond, and that check ended with "Access is denied". Now it asks again for up to half
  a second.
- `antt info C:/FOLDER/FILE.antt` works on Windows. The colon of the drive was taken for that before a line's number.
- All 207 test programs of AnTT's command line compile, on Windows too. Changes of this fork had left six of them behind,
  and three others linked files as only Unix does.
- The tests of AnTT's elaborator pass on Windows: 6,335 of 6,335. 31 failed, most of them because they compared paths
  written with `/`.
The layer that answers Linux's system calls under a program, 23 faults:

- A name means the file with exactly that name: `one.`, `one ` and `one` are three files. Long paths work.
  Only a name that starts as a device's does costs a question to Windows.
- `O_APPEND` adds at the end in one step, also across processes, and `F_SETFL` doesn't drop it in silence.
- A program gets all of its arguments and environment, or says why not.
- Standard input from `NUL` ends. `current_exe`, the temporary folder and `/dev/null` work.
- Removing and renaming work on read-only and hidden files and onto an empty folder, with Linux's error numbers.
- Pipes and sockets don't hang or name another error: non-blocking reads, poll, `EPIPE`, a refused datagram.
- Copies of descriptors do what the first one does, and no window message is dropped.
- A failed `fsync` or `madvise` is said.
- A toolchain's pack can't be removed or renamed by the program that reads it.
