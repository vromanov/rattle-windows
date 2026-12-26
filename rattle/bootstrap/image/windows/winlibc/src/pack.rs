//! The pack: a toolchain's files in one mapped file, so that a start asks Windows for none of them.
//!
//! The format, and the reader that is proved, are in `pack/src/lib.rt`. This reads the same, in as little code as can be:
//! entries of 32 bytes after a header of 32 (name offset and length, kind, first child or file offset, number of children
//! or file length), a folder's children side by side. Anything that doesn't fit is no entry.
//!
//! `RATTLE_PACK` names the file, and `RATTLE_PACK_ROOT` the folder that its root stands for. Without them there is no
//! pack. A name that the pack lacks, or has in another case, is not in the pack: the caller then asks the disk.
//!
//! A path is taken as written, part by part. Nothing is trimmed or folded as Windows would: a part either is a name of
//! the pack, byte for byte, or it is not.

use std::ffi::{OsStr, c_void};
use std::os::windows::ffi::OsStrExt;
use std::path::{Component, Path, PathBuf};
use std::sync::LazyLock;

const HEADER: usize = 32;
const ENTRY: usize = 32;

/// What a path names in the pack.
#[derive(Clone, Copy)]
pub enum Node {
    File(&'static [u8]),
    /// The entry of a folder: `children` lists it.
    Folder(usize),
}

pub struct Pack {
    bytes: &'static [u8],
    /// The parts of the folder that the root stands for, from the drive on.
    root: Vec<Vec<u16>>,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateFileW(name: *const u16, access: u32, share: u32, security: *const c_void, how: u32, flags: u32,
                   like: *const c_void) -> *mut c_void;
    fn GetFileSizeEx(file: *mut c_void, size: *mut u64) -> i32;
    fn CreateFileMappingW(file: *mut c_void, security: *const c_void, protect: u32, high: u32, low: u32,
                          name: *const u16) -> *mut c_void;
    fn MapViewOfFile(mapping: *mut c_void, access: u32, high: u32, low: u32, size: usize) -> *const u8;
    fn CloseHandle(handle: *mut c_void) -> i32;
}

/// The whole file, mapped to be read, for the life of the process.
fn map(path: &OsStr) -> Option<&'static [u8]> {
    let name: Vec<u16> = path.encode_wide().chain([0]).collect();
    // SAFETY: `name` ends in 0. Each handle is checked and closed; the view outlives them and is never unmapped. The
    // file is opened with no sharing for writing, so that no other process changes what the view shows.
    unsafe {
        let file = CreateFileW(name.as_ptr(), 0x8000_0000, 1 | 4, std::ptr::null(), 3, 0, std::ptr::null());
        if file as isize == -1 {
            return None;
        }
        let mut size = 0;
        let mapping = match GetFileSizeEx(file, &mut size) {
            0 => std::ptr::null_mut(),
            _ => CreateFileMappingW(file, std::ptr::null(), 2, 0, 0, std::ptr::null()),
        };
        CloseHandle(file);
        if mapping.is_null() {
            return None;
        }
        let view = MapViewOfFile(mapping, 4, 0, 0, 0);
        CloseHandle(mapping);
        (!view.is_null()).then(|| std::slice::from_raw_parts(view, usize::try_from(size).unwrap_or(0)))
    }
}

/// The parts of a full path: the drive or share, then each name. `.` is left out. `None` for `..`, which the caller asks
/// the disk about.
fn parts(path: &Path) -> Option<Vec<Vec<u16>>> {
    let mut found = Vec::new();
    for part in path.components() {
        match part {
            Component::Prefix(prefix) => {
                // (the same drive with and without `\\?\`)
                let text: Vec<u16> = prefix.as_os_str().encode_wide().collect();
                let verbatim: Vec<u16> = r"\\?\".encode_utf16().collect();
                found.push(text.strip_prefix(&verbatim[..]).unwrap_or(&text).to_vec());
            }
            Component::RootDir | Component::CurDir => {}
            Component::ParentDir => return None,
            Component::Normal(name) => found.push(name.encode_wide().collect()),
        }
    }
    Some(found)
}

/// The pack that the process was given, or `None`.
pub fn pack() -> Option<&'static Pack> {
    static PACK: LazyLock<Option<Pack>> = LazyLock::new(|| {
        let file = std::env::var_os("RATTLE_PACK")?;
        let root = parts(Path::new(&std::env::var_os("RATTLE_PACK_ROOT")?))?;
        let bytes = map(&file)?;
        bytes.starts_with(b"RTPACK1\0").then_some(Pack { bytes, root })
    });
    PACK.as_ref()
}

impl Pack {
    /// The number in `width` bytes at `at`, below 2³².
    fn number(&self, at: usize, width: usize) -> Option<usize> {
        let mut all = [0; 8];
        all[..width].copy_from_slice(self.bytes.get(at..at.checked_add(width)?)?);
        u32::try_from(u64::from_le_bytes(all)).ok().map(|it| it as usize)
    }

    /// Name, kind, first and length of the entry.
    fn entry(&self, index: usize) -> Option<(&'static [u8], usize, usize, usize)> {
        let at = HEADER.checked_add(index.checked_mul(ENTRY)?)?;
        let (name_at, name_length) = (self.number(at, 4)?, self.number(at + 4, 4)?);
        let name = self.bytes.get(name_at..name_at.checked_add(name_length)?)?;
        Some((name, self.number(at + 8, 8)?, self.number(at + 16, 8)?, self.number(at + 24, 8)?))
    }

    fn node(&self, index: usize) -> Option<Node> {
        match self.entry(index)? {
            (_, 0, at, length) => self.bytes.get(at..at.checked_add(length)?).map(Node::File),
            (_, 1, _, _) => Some(Node::Folder(index)),
            _ => None,
        }
    }

    /// The names in the folder of this entry, each with whether it is a folder, in the order of their bytes.
    pub fn children(&self, folder: usize) -> impl Iterator<Item = (usize, &'static str, bool)> + '_ {
        let (first, count) = match self.entry(folder) {
            Some((_, 1, first, count)) => (first, count),
            _ => (0, 0),
        };
        let held = self.bytes.len() / ENTRY;
        (first..first.saturating_add(count).min(held)).filter_map(|index| {
            let (name, kind, _, _) = self.entry(index)?;
            Some((index, std::str::from_utf8(name).ok()?, kind == 1))
        })
    }

    fn child(&self, folder: usize, name: &[u8]) -> Option<usize> {
        let (_, kind, first, count) = self.entry(folder)?;
        if kind != 1 {
            return None;
        }
        let held = self.bytes.len() / ENTRY;
        (first..first.saturating_add(count).min(held)).find(|&index| self.entry(index).is_some_and(|it| it.0 == name))
    }

    /// What `path`, full or from the current folder, names. `None`: nothing in the pack; ask the disk.
    pub fn find(&self, path: &Path) -> Option<Node> {
        let full: PathBuf;
        let path = if path.is_absolute() {
            path
        } else {
            full = std::env::current_dir().ok()?.join(path);
            &full
        };
        let parts = parts(path)?;
        let below = parts.strip_prefix(&self.root[..])?;
        let mut at = 0;
        for part in below {
            at = self.child(at, String::from_utf16(part).ok()?.as_bytes())?;
        }
        self.node(at)
    }
}
