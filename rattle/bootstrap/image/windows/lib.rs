//! The twin of bootstrap/image/main.rs: it gathers what the compiler calls. Each wrapper is `#[no_mangle]`, so the DLL
//! exports it by the name that the compiler imports.

#[path = "antt.shims"]
mod shims;

// The allocator of the Linux image, which lies beside this file in the assembled tree. With the heap of Windows a check is slower.
mod allocator;
#[global_allocator]
static ALLOCATOR: allocator::Allocator = allocator::Allocator;

/// Whether the module loader of rattle.exe may read `path`, a file below the folder `base` of a crate. 0: yes, each of its
/// names under `base` is as the disk spells it. 1: Linux would find no file there. 2: the path could not be looked at, or a
/// link on the way leads nowhere in particular, so that the loader must report it and not take the file as missing.
/// Both are UTF-8.
///
/// # Safety
/// Each pointer is of as many bytes as its length says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rattle_antt_spelled(base: *const u8, base_len: usize, path: *const u8, path_len: usize) -> u32 {
    // SAFETY: the caller's promise.
    let (base, path) = unsafe {
        (std::slice::from_raw_parts(base, base_len), std::slice::from_raw_parts(path, path_len))
    };
    let (Ok(base), Ok(path)) = (std::str::from_utf8(base), std::str::from_utf8(path)) else {
        return 2;
    };
    use std::io::ErrorKind::{NotADirectory, NotFound};
    match libc::spelled::check(std::path::Path::new(base), std::path::Path::new(path)) {
        Ok(()) => 0,
        Err(e) if matches!(e.kind(), NotFound | NotADirectory) => 1,
        Err(_) => 2,
    }
}
