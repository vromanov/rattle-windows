# antt.dll: the checker of proofs for a compiler on Windows

On Linux the checker, AnTT, is linked into the compiler. That is what [`../main.rs`](../main.rs) gathers.
On Windows it is a DLL beside `rattle.exe`, and this folder holds what the DLL has of its own.

`coil dll` assembles a tree of these files, AnTT, the sources of the facade and the allocator. It has the compiler
write `antt.shims`, the list of wrappers that the compiler asks for. Then Cargo builds the tree. The paths in
`Cargo.toml` and in `lib.rs` are those of that tree, so Cargo doesn't build this folder where it lies.

| Here | What it is |
|---|---|
| `Cargo.toml`, `Cargo.lock` | the manifest of the DLL, the root of the assembled tree |
| `lib.rs` | gathers the wrappers, and answers how the disk spells a file's name |
| `facade/` | the manifest of the facade's sources, `rattle/compiler/antt-facade/src` |
| `winlibc/` | the part of the `libc` crate that AnTT uses, made of Windows calls, with its tests |
| `pack/`, `steps/` | the format of a pack and a reader of it, written in Rattle and proved, and the step counter it uses |
| `mimalloc/` | a stand-in for the allocator that AnTT's command line asks for: Windows' own heap |

A pack is one file that holds the files of a toolchain. The reader that the DLL runs is `winlibc/src/pack.rs`. It is
written after `pack/src/lib.rt` and reads the same format, but no proof covers it.

Test `winlibc` with `cargo test` in its folder. Two of the tests write a pack with `pack/write.py` and need `python`.
