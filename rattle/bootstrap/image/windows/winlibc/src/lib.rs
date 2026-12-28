//! What AnTT's four system files use of `libc`, on Windows.
//!
//! The one thing Linux does that Windows does not: a writable mapping costs nothing until it is touched. Here such a
//! mapping is only reserved, and a vectored exception handler commits a block on the first access. A refused commit ends
//! the process with a message of its own: it is never turned into a value that a check could accept.

#![cfg(windows)]
#![allow(non_camel_case_types, clippy::missing_safety_doc)]

pub mod files;
pub mod pack;
pub mod shared;
pub mod spelled;

use std::collections::BTreeMap;
use std::sync::{Once, RwLock};

pub use std::ffi::c_void;
pub type c_int = i32;
pub type c_ulong = u32;
pub type pid_t = i32;
pub type size_t = usize;
pub type sighandler_t = usize;

#[repr(C)]
pub struct rlimit {
    pub rlim_cur: u64,
    pub rlim_max: u64,
}
pub const RLIM_INFINITY: u64 = u64::MAX;
pub const RLIMIT_AS: c_int = 9;
pub const RLIMIT_DATA: c_int = 2;

pub const PROT_NONE: c_int = 0;
pub const PROT_READ: c_int = 1;
pub const PROT_WRITE: c_int = 2;
pub const MAP_PRIVATE: c_int = 0x02;
pub const MAP_ANONYMOUS: c_int = 0x20;
pub const MAP_ANON: c_int = MAP_ANONYMOUS;
pub const MAP_NORESERVE: c_int = 0x4000;
pub const MAP_FAILED: *mut c_void = usize::MAX as *mut c_void;
pub const MADV_FREE: c_int = 8;
pub const _SC_PAGESIZE: c_int = 30;

/// Windows codes, since `std::io::Error` reads them as such.
pub const ENOMEM: c_int = 8;
pub const EPERM: c_int = 5;
const EINVAL: u32 = 87;

pub const SIGABRT: c_int = 6;
pub const SIG_DFL: sighandler_t = 0;
pub const SIG_ERR: sighandler_t = usize::MAX;
pub const STDERR_FILENO: c_int = 2;

/// The status of a process that Windows refused memory: 128 + SIGKILL, as where Linux's out-of-memory killer ends one.
pub const OUT_OF_MEMORY_STATUS: u32 = 137;

const PAGE: usize = 4096;
/// Where a reservation may begin.
const GRANULE: usize = 1 << 16;
/// What one fault commits.
const BLOCK: usize = 1 << 16;

const MEM_COMMIT: u32 = 0x1000;
const MEM_RESERVE: u32 = 0x2000;
const MEM_DECOMMIT: u32 = 0x4000;
const MEM_RELEASE: u32 = 0x8000;
const PAGE_NOACCESS: u32 = 0x01;
const PAGE_READWRITE: u32 = 0x04;
const EXCEPTION_ACCESS_VIOLATION: u32 = 0xC000_0005;
const EXCEPTION_CONTINUE_EXECUTION: i32 = -1;
const EXCEPTION_CONTINUE_SEARCH: i32 = 0;
const STD_ERROR_HANDLE: u32 = -12i32 as u32;
const PROCESS_QUERY_LIMITED_INFORMATION: u32 = 0x1000;
const STILL_ACTIVE: u32 = 259;

#[repr(C)]
struct ExceptionRecord {
    code: u32,
    flags: u32,
    record: *mut ExceptionRecord,
    address: *mut c_void,
    parameters: u32,
    information: [usize; 15],
}

#[repr(C)]
struct ExceptionPointers {
    record: *const ExceptionRecord,
    context: *mut c_void,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn VirtualAlloc(at: *mut c_void, len: usize, kind: u32, protect: u32) -> *mut c_void;
    fn VirtualFree(at: *mut c_void, len: usize, kind: u32) -> i32;
    fn AddVectoredExceptionHandler(first: u32, handler: unsafe extern "system" fn(*const ExceptionPointers) -> i32) -> *mut c_void;
    fn SetLastError(code: u32);
    fn GetLastError() -> u32;
    fn GetStdHandle(which: u32) -> *mut c_void;
    fn WriteFile(file: *mut c_void, from: *const u8, len: u32, written: *mut u32, overlapped: *mut c_void) -> i32;
    fn GetCurrentProcess() -> *mut c_void;
    fn TerminateProcess(process: *mut c_void, status: u32) -> i32;
    fn OpenProcess(access: u32, inherit: i32, pid: u32) -> *mut c_void;
    fn GetExitCodeProcess(process: *mut c_void, status: *mut u32) -> i32;
    fn CloseHandle(handle: *mut c_void) -> i32;
    fn GetFileInformationByHandleEx(file: *mut c_void, class: i32, to: *mut c_void, size: u32) -> i32;
    fn GetModuleHandleExW(flags: u32, address: *const c_void, module: *mut *mut c_void) -> i32;
    fn GetModuleFileNameW(module: *mut c_void, name: *mut u16, size: u32) -> u32;
}

/// The file of the program or DLL that this code was loaded from: Linux's `/proc/self/exe`, for a library too.
pub fn own_image() -> Option<std::path::PathBuf> {
    use std::os::windows::ffi::OsStringExt;
    // (by an address inside the module, and without taking a reference to it)
    const FROM_ADDRESS: u32 = 0x4;
    const UNCHANGED_REFCOUNT: u32 = 0x2;
    let mut module = std::ptr::null_mut();
    // SAFETY: it writes to `module` alone, and the address is one of this module's code.
    let ok = unsafe { GetModuleHandleExW(FROM_ADDRESS | UNCHANGED_REFCOUNT, own_image as *const c_void, &mut module) };
    if ok == 0 {
        return None;
    }
    let mut name = vec![0u16; 1 << 15];
    // SAFETY: it writes at most `name.len()` units to `name`.
    let len = unsafe { GetModuleFileNameW(module, name.as_mut_ptr(), name.len() as u32) } as usize;
    (len > 0 && len < name.len()).then(|| std::ffi::OsString::from_wide(&name[..len]).into())
}

#[derive(Clone, Copy)]
struct Mapping {
    /// the bytes that were asked for, in whole pages
    len: usize,
    /// the bytes from the start that may be written; each block of them is committed on first access
    open: usize,
}

/// The reservations, by their first address.
static MAPPINGS: RwLock<BTreeMap<usize, Mapping>> = RwLock::new(BTreeMap::new());

fn mappings_below(all: &BTreeMap<usize, Mapping>, at: usize) -> Option<(usize, Mapping)> {
    all.range(..=at).next_back().map(|(&start, &it)| (start, it)).filter(|&(start, it)| at - start < it.len)
}

unsafe extern "system" fn commit_on_access(pointers: *const ExceptionPointers) -> i32 {
    // SAFETY: the system hands a valid record to a handler.
    let record = unsafe { &*(*pointers).record };
    // (0: a read, 1: a write; an attempt to run data is not ours)
    if record.code != EXCEPTION_ACCESS_VIOLATION || record.parameters < 2 || record.information[0] > 1 {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    let at = record.information[1];
    // SAFETY: it reads a number, and the handler must leave it as it was.
    let error = unsafe { GetLastError() };
    let found = MAPPINGS.read().ok().and_then(|all| mappings_below(&all, at));
    let Some((start, mapping)) = found.filter(|&(start, it)| at - start < it.open) else {
        // SAFETY: as above.
        unsafe { SetLastError(error) };
        return EXCEPTION_CONTINUE_SEARCH;
    };
    let from = (at / BLOCK * BLOCK).max(start);
    let to = (from + BLOCK).min(start + mapping.open);
    // SAFETY: the block lies in the part of a reservation of ours that was made writable.
    if unsafe { VirtualAlloc(from as *mut c_void, to - from, MEM_COMMIT, PAGE_READWRITE) }.is_null() {
        out_of_memory();
    }
    // SAFETY: as above.
    unsafe { SetLastError(error) };
    EXCEPTION_CONTINUE_EXECUTION
}

/// Allocates nothing.
fn out_of_memory() -> ! {
    say(b"antt: out of memory: Windows refused to commit memory that a check had touched; nothing is accepted\n");
    // SAFETY: it ends the process and touches no memory of ours.
    unsafe { TerminateProcess(GetCurrentProcess(), OUT_OF_MEMORY_STATUS) };
    std::process::abort()
}

fn say(what: &[u8]) -> isize {
    let mut written = 0;
    // SAFETY: it reads `what` for its own length.
    let ok = unsafe { WriteFile(GetStdHandle(STD_ERROR_HANDLE), what.as_ptr(), what.len() as u32, &mut written, std::ptr::null_mut()) };
    if ok == 0 { -1 } else { written as isize }
}

fn fail(code: u32) -> c_int {
    // SAFETY: it writes the thread's error number.
    unsafe { SetLastError(code) };
    -1
}

pub unsafe fn mmap(at: *mut c_void, len: usize, protect: c_int, _flags: c_int, _file: c_int, _offset: i64) -> *mut c_void {
    static HANDLER: Once = Once::new();
    HANDLER.call_once(|| {
        // SAFETY: the handler lives as long as the program; a library that holds it must stay loaded.
        let handler = unsafe { AddVectoredExceptionHandler(1, commit_on_access) };
        assert!(!handler.is_null(), "no handler for memory that is committed as it is touched");
    });
    let Some(len) = len.checked_next_multiple_of(PAGE).filter(|&len| len > 0) else {
        fail(EINVAL);
        return MAP_FAILED;
    };
    // At one address or nowhere. The system would round an address down, so such a one is refused.
    if at.addr() % GRANULE != 0 {
        fail(EINVAL);
        return MAP_FAILED;
    }
    let mut all = MAPPINGS.write().expect("the list of mappings");
    // SAFETY: a fresh reservation aliases nothing, and fails where its range is taken.
    let made = unsafe { VirtualAlloc(at, len, MEM_RESERVE, PAGE_NOACCESS) };
    if made.is_null() {
        return MAP_FAILED;
    }
    all.insert(made.addr(), Mapping { len, open: if protect & PROT_WRITE != 0 { len } else { 0 } });
    made
}

/// The parts of `at..at + len` that lie in one reservation each.
fn parts(all: &BTreeMap<usize, Mapping>, at: usize, len: usize) -> Option<Vec<(usize, usize)>> {
    let (mut from, to) = (at, at.checked_add(len)?);
    let mut found = Vec::new();
    while from < to {
        let (start, mapping) = mappings_below(all, from)?;
        let end = to.min(start + mapping.len);
        found.push((from, end - from));
        from = end;
    }
    Some(found)
}

/// Linux charges nothing for pages that are only made writable, so here too they are committed on first access. A range
/// that does not go on where the writable part ends is committed at once.
pub unsafe fn mprotect(at: *mut c_void, len: usize, protect: c_int) -> c_int {
    if protect != PROT_READ | PROT_WRITE {
        return fail(EINVAL);
    }
    let mut all = MAPPINGS.write().expect("the list of mappings");
    let Some((start, mapping)) = mappings_below(&all, at.addr()) else {
        return fail(EINVAL);
    };
    let from = at.addr() - start;
    let Some(to) = len.checked_next_multiple_of(PAGE).and_then(|len| from.checked_add(len)).filter(|&to| to <= mapping.len) else {
        return fail(EINVAL);
    };
    if from <= mapping.open {
        all.insert(start, Mapping { len: mapping.len, open: mapping.open.max(to) });
        return 0;
    }
    // SAFETY: the range lies in a reservation of ours.
    if unsafe { VirtualAlloc(at, len, MEM_COMMIT, PAGE_READWRITE) }.is_null() {
        return -1;
    }
    0
}

/// Whole reservations only, which may lie one behind another.
pub unsafe fn munmap(at: *mut c_void, len: usize) -> c_int {
    let mut all = MAPPINGS.write().expect("the list of mappings");
    let Some(end) = len.checked_next_multiple_of(PAGE).and_then(|len| at.addr().checked_add(len)) else {
        return fail(EINVAL);
    };
    let mut from = at.addr();
    let mut starts = Vec::new();
    while from < end {
        let Some(&Mapping { len, .. }) = all.get(&from) else {
            return fail(EINVAL);
        };
        starts.push(from);
        from += len;
    }
    if from != end {
        return fail(EINVAL);
    }
    for start in starts {
        all.remove(&start);
        // SAFETY: the start of a reservation of ours, which the caller gives up.
        if unsafe { VirtualFree(start as *mut c_void, 0, MEM_RELEASE) } == 0 {
            return -1;
        }
    }
    0
}

/// `MADV_FREE` alone: pages may then hold what they held, or zeros. They are decommitted here, and the next access
/// commits them anew, as zeros.
pub unsafe fn madvise(at: *mut c_void, len: usize, how: c_int) -> c_int {
    if how != MADV_FREE || at.addr() % PAGE != 0 {
        return fail(EINVAL);
    }
    let all = MAPPINGS.read().expect("the list of mappings");
    let Some(parts) = parts(&all, at.addr(), len) else {
        return fail(EINVAL);
    };
    // Only what was made writable can be committed anew.
    if !parts.iter().all(|&(from, len)| mappings_below(&all, from).is_some_and(|(start, it)| from + len - start <= it.open)) {
        return fail(EINVAL);
    }
    for (from, len) in parts {
        // SAFETY: the caller holds these pages alone and lets their content go.
        if unsafe { VirtualFree(from as *mut c_void, len, MEM_DECOMMIT) } == 0 {
            return -1;
        }
    }
    0
}

pub unsafe fn sysconf(name: c_int) -> i64 {
    if name == _SC_PAGESIZE { PAGE as i64 } else { -1 }
}

/// Windows has no limit on a process's address space or data that could be read this way. A job's limit on memory shows
/// at the commit, which is where it is met.
pub unsafe fn getrlimit(_of: c_int, limit: *mut rlimit) -> c_int {
    // SAFETY: the caller's.
    unsafe { limit.write(rlimit { rlim_cur: RLIM_INFINITY, rlim_max: RLIM_INFINITY }) };
    0
}

pub unsafe fn _exit(status: c_int) -> ! {
    // SAFETY: it ends the process and runs nothing more.
    unsafe { TerminateProcess(GetCurrentProcess(), status as u32) };
    std::process::abort()
}

pub unsafe fn write(file: c_int, from: *const c_void, len: usize) -> isize {
    if file != STDERR_FILENO {
        fail(EINVAL);
        return -1;
    }
    // SAFETY: the caller's.
    say(unsafe { std::slice::from_raw_parts(from.cast(), len) })
}

/// No handler is installed: an abort of Rust's on Windows raises no signal.
pub unsafe fn signal(_signal: c_int, _handler: sighandler_t) -> sighandler_t {
    SIG_DFL
}

pub unsafe fn raise(_signal: c_int) -> c_int {
    std::process::abort()
}

/// There are no process groups with a foreground.
pub unsafe fn tcgetpgrp(_file: c_int) -> pid_t {
    -1
}

pub unsafe fn getpgrp() -> pid_t {
    0
}

/// Signal 0 alone: whether the process exists.
pub unsafe fn kill(pid: pid_t, signal: c_int) -> c_int {
    if signal != 0 {
        return fail(EINVAL);
    }
    // SAFETY: it takes and returns plain numbers and a handle that is closed here.
    unsafe {
        let process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid as u32);
        if process.is_null() {
            return -1;
        }
        let mut status = 0;
        let read = GetExitCodeProcess(process, &mut status);
        CloseHandle(process);
        if read != 0 && status == STILL_ACTIVE { 0 } else { fail(3) }
    }
}

/// Holds a folder open, as `std::fs::File::open` does on Unix. It can still be renamed and removed.
pub fn open_folder(path: &std::path::Path) -> std::io::Result<std::fs::File> {
    use std::os::windows::fs::OpenOptionsExt;
    const BACKUP_SEMANTICS: u32 = 0x0200_0000;
    std::fs::OpenOptions::new().read(true).custom_flags(BACKUP_SEMANTICS).open(path)
}

/// The volume and the file's number on it: Unix's device and inode. A file that is held open keeps its number to itself.
pub fn file_identity(file: &std::fs::File) -> Option<(u64, u128)> {
    use std::os::windows::io::AsRawHandle;
    #[repr(C)]
    struct FileIdInfo {
        volume: u64,
        file: [u8; 16],
    }
    const FILE_ID_INFO: i32 = 18;
    let mut info = FileIdInfo { volume: 0, file: [0; 16] };
    // SAFETY: it writes at most the size of `info` to it, and the handle is open for the call.
    let ok = unsafe {
        GetFileInformationByHandleEx(file.as_raw_handle().cast(), FILE_ID_INFO, (&raw mut info).cast(), size_of::<FileIdInfo>() as u32)
    };
    (ok != 0).then_some((info.volume, u128::from_le_bytes(info.file)))
}
