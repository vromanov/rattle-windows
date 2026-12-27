# 2. Generated files are built, not committed

## Question

The build needs generated files: the list of wrappers that the compiler asks the DLL for, and `blobs.rt`, the machine
code of the C layer. Are they committed?

## Decision

The build makes them: the first compiler writes the wrappers, and GCC makes the machine code from `emu.c`. The
`blobs.rt` that upstream commits stays as upstream has it, and the build writes over its copy.

## Why

A committed copy can differ from its source, and nothing says so. Built, it can't. The C layer's tests run over
exactly the bytes that go into the compiler.

## Rejected

Committing `blobs.rt` after each change of `emu.c`, as upstream does. Then a compiler built without GCC would have the
change, but the two could differ.
