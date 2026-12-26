// Copyright 2026 Anthropic PBC
// SPDX-License-Identifier: Apache-2.0
// Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.

//! Gathers what the compiler calls. Stage 1 writes the two files that this names.

#![no_main]

mod allocator;
mod memory;

#[path = "antt.shims"]
mod shims;

// This object has `main`, and a table of the shims.
#[link(name = "rattle.imports", kind = "static", modifiers = "+verbatim")]
unsafe extern "C" {}

#[global_allocator]
static ALLOCATOR: allocator::Allocator = allocator::Allocator;

/// The module loader asks whether `path`, a file below `base`, is spelled as the disk has it. Linux opens a file under
/// that name alone, so the answer is always yes. On Windows antt.dll answers.
#[unsafe(no_mangle)]
pub extern "C" fn rattle_antt_spelled(_base: *const u8, _base_len: usize, _path: *const u8, _path_len: usize) -> u32 {
    0
}
