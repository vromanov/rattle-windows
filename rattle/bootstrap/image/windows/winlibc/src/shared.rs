//! Files that several processes use at once.
//!
//! While a process removes a file, or puts another in its place, Windows refuses that name to everyone else, with the
//! error that it also gives to those who have no right to a file. That lasts about a millisecond: 1.3 ms was the longest
//! of 118 refusals, with six processes on four files. Linux never answers so, and its callers take the error as final.
//! So here the call is made again for a while.

use std::io;
use std::path::Path;
use std::time::Duration;

const ERROR_ACCESS_DENIED: i32 = 5;
const ERROR_SHARING_VIOLATION: i32 = 32;

/// The waits double from one millisecond on: half a second in all.
const WAITS: u32 = 9;

/// Asks for the file at `path`, and again while the refusal may be another process's work on it.
pub fn patiently<T>(path: &Path, mut ask: impl FnMut() -> io::Result<T>) -> io::Result<T> {
    for wait in 0..WAITS {
        match ask() {
            // (a folder in a file's place is refused with the same error, and stays)
            Err(e) if may_pass(&e) && !path.is_dir() => std::thread::sleep(Duration::from_millis(1 << wait)),
            said => return said,
        }
    }
    ask()
}

fn may_pass(e: &io::Error) -> bool {
    matches!(e.raw_os_error(), Some(ERROR_ACCESS_DENIED | ERROR_SHARING_VIOLATION))
}

/// `std::fs::remove_file`.
pub fn remove_file(path: impl AsRef<Path>) -> io::Result<()> {
    let path = path.as_ref();
    patiently(path, || std::fs::remove_file(path))
}

/// `std::fs::rename`.
pub fn rename(from: impl AsRef<Path>, to: impl AsRef<Path>) -> io::Result<()> {
    let (from, to) = (from.as_ref(), to.as_ref());
    patiently(to, || std::fs::rename(from, to))
}
