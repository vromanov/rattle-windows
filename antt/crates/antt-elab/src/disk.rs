//! The files that a check reads. On Windows some of them come from a pack (`libc::files`), not from the disk. The
//! names are those of `std::fs`. So are those of the calls that take a file away from a cache, which Windows refuses for
//! a moment while another check is at the same file (`libc::shared`).

#[cfg(windows)]
pub use libc::{files::*, shared::{remove_file, rename}};

#[cfg(not(windows))]
pub use std::fs::{DirEntry, File, FileType, Metadata, ReadDir, canonicalize, metadata, read, read_dir,
                  read_to_string, remove_file, rename, symlink_metadata};

#[cfg(not(windows))]
mod plain {
    use std::path::Path;

    pub fn in_pack(_: impl AsRef<Path>) -> bool {
        false
    }
    pub fn bytes_of(_: impl AsRef<Path>) -> Option<&'static [u8]> {
        None
    }
    pub fn is_file(path: impl AsRef<Path>) -> bool {
        path.as_ref().is_file()
    }
    pub fn is_dir(path: impl AsRef<Path>) -> bool {
        path.as_ref().is_dir()
    }
    pub fn exists(path: impl AsRef<Path>) -> bool {
        path.as_ref().exists()
    }
}

#[cfg(not(windows))]
pub use plain::*;
