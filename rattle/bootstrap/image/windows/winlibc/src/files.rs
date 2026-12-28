//! What a check reads: a path below the pack's root is answered from the pack, every other one from the disk.
//!
//! The names are those of `std::fs`, so that a caller changes a path only. A file of the pack is read from the mapping.
//! A folder's listing is the pack's names, then those that only the disk has. A name that the pack lacks, or has in
//! another case, is asked of the disk; a file on the disk never hides one of the pack. Writes do not come here.

use std::ffi::OsString;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

use crate::pack::{Node, pack};
use crate::shared::patiently;

fn packed(path: &Path) -> Option<Node> {
    pack()?.find(path)
}

/// Whether the pack answers for `path`.
pub fn in_pack(path: impl AsRef<Path>) -> bool {
    packed(path.as_ref()).is_some()
}

/// The bytes of a file of the pack. They stay where they are for the life of the process.
pub fn bytes_of(path: impl AsRef<Path>) -> Option<&'static [u8]> {
    match packed(path.as_ref())? {
        Node::File(bytes) => Some(bytes),
        Node::Folder(_) => None,
    }
}

/// What stands at a path, as `std::fs::FileType` answers. It is this module's own type because std's can't be made but
/// from a file of the disk, and an entry of the pack is answered with nothing asked of the system.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct FileType(Kind);

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
enum Kind {
    Disk(std::fs::FileType),
    PackedFile,
    PackedFolder,
}

impl FileType {
    pub fn is_file(&self) -> bool {
        match self.0 {
            Kind::Disk(it) => it.is_file(),
            Kind::PackedFile => true,
            Kind::PackedFolder => false,
        }
    }
    pub fn is_dir(&self) -> bool {
        match self.0 {
            Kind::Disk(it) => it.is_dir(),
            Kind::PackedFolder => true,
            Kind::PackedFile => false,
        }
    }
    /// The pack holds no links.
    pub fn is_symlink(&self) -> bool {
        matches!(self.0, Kind::Disk(it) if it.is_symlink())
    }

    fn of_disk(it: std::fs::FileType) -> FileType {
        FileType(Kind::Disk(it))
    }
}

fn a_folder() -> io::Error {
    io::ErrorKind::IsADirectory.into()
}

pub struct Metadata {
    kind: FileType,
    len: u64,
}

impl Metadata {
    pub fn file_type(&self) -> FileType {
        self.kind
    }
    pub fn is_file(&self) -> bool {
        self.kind.is_file()
    }
    pub fn is_dir(&self) -> bool {
        self.kind.is_dir()
    }
    pub fn len(&self) -> u64 {
        self.len
    }
    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    fn of_node(node: Node) -> Metadata {
        match node {
            Node::File(bytes) => Metadata { kind: FileType(Kind::PackedFile), len: bytes.len() as u64 },
            Node::Folder(_) => Metadata { kind: FileType(Kind::PackedFolder), len: 0 },
        }
    }

    fn of_disk(it: std::fs::Metadata) -> Metadata {
        Metadata { kind: FileType::of_disk(it.file_type()), len: it.len() }
    }
}

pub fn metadata(path: impl AsRef<Path>) -> io::Result<Metadata> {
    match packed(path.as_ref()) {
        Some(node) => Ok(Metadata::of_node(node)),
        None => std::fs::metadata(path).map(Metadata::of_disk),
    }
}

/// The pack holds no links, so what stands at its path is what it names.
pub fn symlink_metadata(path: impl AsRef<Path>) -> io::Result<Metadata> {
    match packed(path.as_ref()) {
        Some(node) => Ok(Metadata::of_node(node)),
        None => std::fs::symlink_metadata(path).map(Metadata::of_disk),
    }
}

pub fn is_file(path: impl AsRef<Path>) -> bool {
    metadata(path).is_ok_and(|it| it.is_file())
}

pub fn is_dir(path: impl AsRef<Path>) -> bool {
    metadata(path).is_ok_and(|it| it.is_dir())
}

pub fn exists(path: impl AsRef<Path>) -> bool {
    metadata(path).is_ok()
}

pub fn canonicalize(path: impl AsRef<Path>) -> io::Result<PathBuf> {
    let path = path.as_ref();
    if packed(path).is_none() {
        return std::fs::canonicalize(path);
    }
    // (as the system gives it for a file of the disk: full, and with the prefix under which no name is changed)
    let full = std::path::absolute(path)?.into_os_string();
    let mut wide = std::os::windows::ffi::OsStrExt::encode_wide(&full[..]).peekable();
    if full.as_encoded_bytes().starts_with(br"\\") {
        return Ok(full.into());
    }
    let mut out: Vec<u16> = r"\\?\".encode_utf16().collect();
    out.extend(&mut wide);
    Ok(<OsString as std::os::windows::ffi::OsStringExt>::from_wide(&out).into())
}

/// A file to read.
#[derive(Debug)]
pub enum File {
    Disk(std::fs::File),
    Packed(io::Cursor<&'static [u8]>),
}

impl File {
    pub fn open(path: impl AsRef<Path>) -> io::Result<File> {
        match packed(path.as_ref()) {
            Some(Node::File(bytes)) => Ok(File::Packed(io::Cursor::new(bytes))),
            Some(Node::Folder(_)) => Err(a_folder()),
            None => patiently(path.as_ref(), || std::fs::File::open(path.as_ref())).map(File::Disk),
        }
    }

    pub fn metadata(&self) -> io::Result<Metadata> {
        match self {
            File::Disk(file) => file.metadata().map(Metadata::of_disk),
            File::Packed(all) => Ok(Metadata::of_node(Node::File(all.get_ref()))),
        }
    }

    /// Fills `to` from the byte `at` on, without a place in the file that threads would share.
    pub fn read_exact_at(&self, mut to: &mut [u8], mut at: u64) -> io::Result<()> {
        match self {
            File::Packed(it) => {
                let all: &[u8] = it.get_ref();
                let from = usize::try_from(at).ok().and_then(|at| all.get(at..));
                let some = from.and_then(|it| it.get(..to.len())).ok_or(io::ErrorKind::UnexpectedEof)?;
                to.copy_from_slice(some);
                Ok(())
            }
            File::Disk(file) => {
                while !to.is_empty() {
                    match std::os::windows::fs::FileExt::seek_read(file, to, at) {
                        Ok(0) => return Err(io::ErrorKind::UnexpectedEof.into()),
                        Ok(more) => {
                            to = &mut to[more..];
                            at += more as u64;
                        }
                        Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                        Err(e) => return Err(e),
                    }
                }
                Ok(())
            }
        }
    }
}

impl Read for File {
    fn read(&mut self, to: &mut [u8]) -> io::Result<usize> {
        match self {
            File::Disk(file) => file.read(to),
            File::Packed(all) => all.read(to),
        }
    }
    fn read_to_end(&mut self, to: &mut Vec<u8>) -> io::Result<usize> {
        match self {
            File::Disk(file) => file.read_to_end(to),
            File::Packed(all) => all.read_to_end(to),
        }
    }
}

impl Seek for File {
    fn seek(&mut self, to: SeekFrom) -> io::Result<u64> {
        match self {
            File::Disk(file) => file.seek(to),
            File::Packed(all) => all.seek(to),
        }
    }
}

pub fn read(path: impl AsRef<Path>) -> io::Result<Vec<u8>> {
    match packed(path.as_ref()) {
        Some(Node::File(bytes)) => {
            let mut all = Vec::new();
            all.try_reserve_exact(bytes.len())?;
            all.extend_from_slice(bytes);
            Ok(all)
        }
        Some(Node::Folder(_)) => Err(a_folder()),
        None => patiently(path.as_ref(), || std::fs::read(path.as_ref())),
    }
}

pub fn read_to_string(path: impl AsRef<Path>) -> io::Result<String> {
    match packed(path.as_ref()) {
        Some(_) => String::from_utf8(read(path)?).map_err(|_| io::ErrorKind::InvalidData.into()),
        None => patiently(path.as_ref(), || std::fs::read_to_string(path.as_ref())),
    }
}

/// An entry of a listing, as `std::fs::DirEntry` answers.
pub struct DirEntry {
    path: PathBuf,
    name: OsString,
    kind: io::Result<FileType>,
}

impl DirEntry {
    pub fn path(&self) -> PathBuf {
        self.path.clone()
    }
    pub fn file_name(&self) -> OsString {
        self.name.clone()
    }
    /// Of the entry itself: a link is one, and is not followed.
    pub fn file_type(&self) -> io::Result<FileType> {
        match &self.kind {
            Ok(kind) => Ok(*kind),
            Err(e) => Err(e.kind().into()),
        }
    }

    fn of_disk(it: std::fs::DirEntry) -> DirEntry {
        DirEntry { path: it.path(), name: it.file_name(), kind: it.file_type().map(FileType::of_disk) }
    }
}

pub type ReadDir = std::vec::IntoIter<io::Result<DirEntry>>;

pub fn read_dir(path: impl AsRef<Path>) -> io::Result<ReadDir> {
    let path = path.as_ref();
    let (Some(pack), Some(node)) = (pack(), packed(path)) else {
        let disk = std::fs::read_dir(path)?.map(|it| it.map(DirEntry::of_disk));
        return Ok(disk.collect::<Vec<_>>().into_iter());
    };
    let Node::Folder(folder) = node else {
        return Err(io::ErrorKind::NotADirectory.into());
    };
    let mut all = Vec::new();
    let mut names = std::collections::HashSet::new();
    for (_, name, is_folder) in pack.children(folder) {
        let kind = Ok(FileType(if is_folder { Kind::PackedFolder } else { Kind::PackedFile }));
        names.insert(OsString::from(name));
        all.push(Ok(DirEntry { path: path.join(name), name: name.into(), kind }));
    }
    // (the folder may stand on the disk too, with what was written there)
    match std::fs::read_dir(path) {
        Ok(disk) => {
            for it in disk {
                match it {
                    Ok(it) if names.contains(&it.file_name()) => {}
                    it => all.push(it.map(DirEntry::of_disk)),
                }
            }
        }
        Err(e) if e.kind() == io::ErrorKind::NotFound => {}
        Err(e) => return Err(e),
    }
    Ok(all.into_iter())
}
