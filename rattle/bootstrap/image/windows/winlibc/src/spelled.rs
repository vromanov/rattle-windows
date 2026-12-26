//! Whether a path names each file and folder below a root as the disk spells it.
//!
//! Windows also opens a file by another spelling: another case, a dot or a space at the end, a short 8.3 name, a
//! stream, a device. Linux refuses all of these. So a checker takes a file only if every part of its path below the
//! root is the very name in the folder above it, and if the same holds for where each link on the way leads.
//!
//! No folder is listed: the system is asked for one name at a time, and a process asks for each folder on the way once. A
//! folder that was found as spelled is remembered. Every check asks anew for the last name of its path, and for files,
//! links and refusals, which are never remembered: so a file that is renamed, made or removed, and a link that is changed,
//! are seen at once.
//!
//! What a running process does not see: a folder on the way, that it remembers, is renamed to another spelling, or is
//! replaced by a link whose text Linux would refuse. It goes on taking the old name for that folder, which Linux by then
//! would not.

use std::collections::HashSet;
use std::ffi::{OsStr, OsString, c_void};
use std::io;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Component, Path, PathBuf, Prefix};
use std::sync::{LazyLock, PoisonError, RwLock};

/// As many links as Linux follows in one path, those in the texts of the links among them.
const MOST_LINKS: u32 = 40;

const DIRECTORY: u32 = 0x10;
const REPARSE_POINT: u32 = 0x400;
const SYMLINK: u32 = 0xa000_000c;
const JUNCTION: u32 = 0xa000_0003;

#[repr(C)]
struct FindData {
    attributes: u32,
    times: [u32; 6],
    size: [u32; 2],
    reparse_tag: u32,
    reserved: u32,
    name: [u16; 260],
    short_name: [u16; 14],
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn FindFirstFileW(path: *const u16, data: *mut FindData) -> *mut c_void;
    fn FindClose(search: *mut c_void) -> i32;
}

/// What the folder above holds under exactly `name`.
struct Entry {
    is_folder: bool,
    is_link: bool,
    /// It was not asked for now.
    remembered: bool,
}

/// The folders found as spelled that are no links: each as the folder above, made absolute, and the very name in it.
static FOLDERS: LazyLock<RwLock<HashSet<PathBuf>>> = LazyLock::new(Default::default);
/// No more are remembered; a folder beyond them is asked for each time.
const MOST_FOLDERS: usize = 1 << 16;

/// `path` with the verbatim prefix, under which the system takes long paths and changes no name.
fn verbatim(folder: &Path) -> io::Result<OsString> {
    // (`folder` is the current folder or one whose names have been found, so that this changes none of them)
    let full = std::path::absolute(if folder.as_os_str().is_empty() { Path::new(".") } else { folder })?;
    let text = full.as_os_str();
    let out = match full.components().next() {
        Some(Component::Prefix(p)) if p.kind().is_verbatim() => text.to_os_string(),
        Some(Component::Prefix(p)) => match p.kind() {
            Prefix::UNC(..) => {
                let mut out = OsString::from(r"\\?\UNC");
                out.push(OsString::from_wide(&text.encode_wide().skip(1).collect::<Vec<_>>()));
                out
            }
            _ => {
                let mut out = OsString::from(r"\\?\");
                out.push(text);
                out
            }
        },
        _ => text.to_os_string(),
    };
    Ok(out)
}

impl FindData {
    fn name(&self) -> &[u16] {
        &self.name[..self.name.iter().position(|&c| c == 0).unwrap_or(self.name.len())]
    }
}

/// What the system opens for `name` in `folder`, under whatever spelling it has there.
fn find(folder: &Path, name: &OsStr) -> Option<FindData> {
    let wanted: Vec<u16> = name.encode_wide().collect();
    // (no name on the disk has these; `*` and `?` would make the question a pattern, and `:` names a stream)
    if wanted.iter().any(|&c| c < 32 || "<>:\"|?*".encode_utf16().any(|bad| bad == c)) {
        return None;
    }
    let mut query: Vec<u16> = verbatim(folder).ok()?.encode_wide().collect();
    if query.last() != Some(&u16::from(b'\\')) {
        query.push(u16::from(b'\\'));
    }
    query.extend_from_slice(&wanted);
    query.push(0);
    // SAFETY: an all-zero `FindData` is a value of it, `query` ends in 0, and `data` is written in full or not at all.
    let mut data: FindData = unsafe { std::mem::zeroed() };
    let search = unsafe { FindFirstFileW(query.as_ptr(), &mut data) };
    if search as isize == -1 {
        return None;
    }
    // SAFETY: `search` is open, and closed once.
    unsafe { FindClose(search) };
    Some(data)
}

/// The entry `name` of `folder`. `None`: the folder holds no file of that very name. `on_the_way`: a part of the path
/// follows, so that a remembered folder answers.
fn entry(folder: &Path, name: &OsStr, on_the_way: bool) -> Option<Entry> {
    // A name of the pack is compared byte for byte, and nothing on the disk hides it. A name that the pack lacks, and
    // one in another case, is asked of the disk as before.
    if let Some(node) = crate::pack::pack().and_then(|pack| pack.find(&folder.join(name))) {
        let is_folder = matches!(node, crate::pack::Node::Folder(_));
        return Some(Entry { is_folder, is_link: false, remembered: false });
    }
    // (absolute, so that it means the same after the current folder changes; the name is added as it was asked for)
    let known_as = std::path::absolute(if folder.as_os_str().is_empty() { Path::new(".") } else { folder }).ok()?.join(name);
    if on_the_way && FOLDERS.read().unwrap_or_else(PoisonError::into_inner).contains(&known_as) {
        return Some(Entry { is_folder: true, is_link: false, remembered: true });
    }
    let data = find(folder, name)?;
    if !name.encode_wide().eq(data.name().iter().copied()) {
        return None;
    }
    let is_link = data.attributes & REPARSE_POINT != 0 && matches!(data.reparse_tag, SYMLINK | JUNCTION);
    let is_folder = data.attributes & DIRECTORY != 0;
    if is_folder && !is_link {
        let mut folders = FOLDERS.write().unwrap_or_else(PoisonError::into_inner);
        if folders.len() < MOST_FOLDERS {
            folders.insert(known_as);
        }
    }
    Some(Entry { is_folder, is_link, remembered: false })
}

/// Why nothing was found in `folder`, which was not asked for now: it may be a file by now, which Linux tells apart.
fn gone_from(folder: &Path) -> io::Error {
    let now = folder.parent().zip(folder.file_name()).and_then(|(above, name)| find(above, name));
    match now {
        Some(data) if data.attributes & (DIRECTORY | REPARSE_POINT) == 0 => io::ErrorKind::NotADirectory.into(),
        _ => io::ErrorKind::NotFound.into(),
    }
}

/// A link's text without the prefix that the system puts before an absolute target.
fn plain_target(target: PathBuf) -> PathBuf {
    let wide: Vec<u16> = target.as_os_str().encode_wide().collect();
    for prefix in [r"\\?\", r"\??\"] {
        let prefix: Vec<u16> = prefix.encode_utf16().collect();
        if let Some(rest) = wide.strip_prefix(&prefix[..]) {
            return PathBuf::from(OsString::from_wide(rest));
        }
    }
    target
}

/// `followed`: the links met so far on the way of one path.
fn walk(base: &Path, path: &Path, followed: &mut u32, follow_last: bool) -> io::Result<()> {
    let not_found = || io::Error::from(io::ErrorKind::NotFound);
    // What lies above `base` is spelled as the caller has it.
    let (mut at, rest) = match path.strip_prefix(base) {
        Ok(rest) if !base.as_os_str().is_empty() => (base.to_path_buf(), rest),
        _ => (PathBuf::new(), path),
    };
    let (mut at_is_folder, mut at_is_link, mut at_is_remembered) = (true, false, false);
    let mut parts = rest.components().peekable();
    while let Some(part) = parts.next() {
        match part {
            Component::Prefix(_) | Component::RootDir => at.push(part),
            Component::CurDir => {}
            Component::ParentDir => {
                if !at_is_folder {
                    return Err(io::ErrorKind::NotADirectory.into());
                }
                // Linux goes up from where a link leads, Windows from where it stands: the two can name different files.
                if at_is_link {
                    return Err(not_found());
                }
                match at.components().next_back() {
                    Some(Component::Normal(_)) => drop(at.pop()),
                    // (the root is its own parent)
                    Some(Component::RootDir) => {}
                    _ => at.push(".."),
                }
                at_is_remembered = true;
            }
            Component::Normal(name) => {
                if !at_is_folder {
                    return Err(io::ErrorKind::NotADirectory.into());
                }
                let Some(found) = entry(&at, name, parts.peek().is_some()) else {
                    return Err(if at_is_remembered { gone_from(&at) } else { not_found() });
                };
                at_is_remembered = found.remembered;
                let folder = at.clone();
                at.push(name);
                at_is_link = found.is_link;
                at_is_folder = found.is_folder;
                if found.is_link && (follow_last || parts.peek().is_some()) {
                    if *followed == MOST_LINKS {
                        return Err(io::Error::other("too many links in a path"));
                    }
                    let target = plain_target(std::fs::read_link(&at)?);
                    *followed += 1;
                    match target.is_absolute() {
                        true => walk(Path::new(""), &target, followed, true)?,
                        false => walk(&folder, &folder.join(&target), followed, true)?,
                    }
                    // (a link to a file may stand where a folder is wanted only if it leads to one)
                    at_is_folder = std::fs::metadata(&at).is_ok_and(|it| it.is_dir());
                }
            }
        }
    }
    Ok(())
}

/// `Ok` if Linux would find what `path` names: each part below `base` stands on the disk under exactly that name.
/// What lies above `base` may be spelled as Windows allows. An empty `base` holds every part to its name.
///
/// `NotFound`: some part has no file of that very name. `NotADirectory`: a part on the way is a file.
pub fn check(base: &Path, path: &Path) -> io::Result<()> {
    walk(base, path, &mut 0, true)
}

/// [`check`] for what stands at `path` itself: a link there is not followed, so that its text is not looked at.
pub fn check_itself(base: &Path, path: &Path) -> io::Result<()> {
    walk(base, path, &mut 0, false)
}

/// `path` with each part that exists written as the disk has it, and otherwise as it is. Links stay. For what a user typed.
pub fn as_on_disk(path: &Path) -> PathBuf {
    let mut at = PathBuf::new();
    for part in path.components() {
        let Component::Normal(name) = part else {
            at.push(part);
            continue;
        };
        let spelled = find(&at, name).map(|data| OsString::from_wide(data.name()));
        at.push(spelled.as_deref().unwrap_or(name));
    }
    at
}
