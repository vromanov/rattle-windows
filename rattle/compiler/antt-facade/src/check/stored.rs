// Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.

//! The file of the proofs that an earlier check found (`antt_elab::stored`), named by `RATTLE_FOUND`. It is read at the
//! start and written at the end, and a line on stderr says how many of the proofs came from it. Nothing in it is trusted:
//! a file that can't be read, or one that is cut or damaged, costs searches.
//!
//! After the first line, an entry is the length of a name, the name, the steps of the search that found the body (all of
//! them, and those of its largest task, each in eight bytes), the length of the body and the body. Numbers have their lowest
//! byte first, and a length has four. A name is the kernel's without the number of its module's piece, which moves when a
//! function is added.

use antt_elab::stored::{Searched, StoredProofs};
use std::collections::{BTreeMap, BTreeSet};
use std::path::PathBuf;
use std::sync::Mutex;

const VARIABLE: &str = "RATTLE_FOUND";
/// `K,FLOOR`: see `Stored::limit`.
const LIMIT_VARIABLE: &str = "RATTLE_SEARCH_LIMIT";
/// Also how a caller learns that this program keeps nothing of a declaration whose body it wasn't handed, so that the
/// file can be lent to a run of a changed text: one that did ended at such a proof. It writes `1`.
const HEAD: &[u8] = b"rattle found proofs 2\n";
/// The part of a module's name that the compiler gives to the proofs that its default tactic finds. Their statements are
/// goals of another module, which only today's source makes.
const ANSWERS: &str = "-answers";
const PIECE: &str = "piece'";

#[derive(Debug, Clone)]
struct Entry {
    searched: Searched,
    body: Vec<u8>,
}

#[derive(Debug, Default)]
struct Seen {
    kept: BTreeMap<String, Entry>,
    asked: BTreeSet<String>,
    stopped: BTreeMap<String, u64>,
    taken: BTreeSet<String>,
    refused: BTreeSet<String>,
}

#[derive(Debug)]
pub(super) struct Stored {
    path: PathBuf,
    axioms: BTreeSet<String>,
    /// `LIMIT_VARIABLE`: a goal that the store has steps for is searched with at most so many times those, and at least
    /// so many. With it the file is read and not written: a run of a damaged text must not replace what a whole one found.
    limit: Option<(u64, u64)>,
    held: BTreeMap<String, Entry>,
    seen: Mutex<Seen>,
}

fn factor_and_floor(text: &str) -> Option<(u64, u64)> {
    let (factor, floor) = text.split_once(',')?;
    Some((factor.trim().parse().ok()?, floor.trim().parse().ok()?))
}

/// The next field of `rest`: a length and that many bytes.
fn field<'b>(rest: &mut &'b [u8]) -> Option<&'b [u8]> {
    let (length, after) = rest.split_first_chunk::<4>()?;
    let (field, after) = after.split_at_checked(u32::from_le_bytes(*length) as usize)?;
    *rest = after;
    Some(field)
}

fn number(rest: &mut &[u8]) -> Option<u64> {
    let (number, after) = rest.split_first_chunk::<8>()?;
    *rest = after;
    Some(u64::from_le_bytes(*number))
}

fn entry<'b>(rest: &mut &'b [u8]) -> Option<(&'b [u8], Entry)> {
    let name = field(rest)?;
    let searched = Searched {
        steps: number(rest)?,
        largest_task: number(rest)?,
    };
    let body = field(rest)?.to_vec();
    Some((name, Entry { searched, body }))
}

fn entries(bytes: &[u8]) -> BTreeMap<String, Entry> {
    let mut all = BTreeMap::new();
    let mut rest = bytes.strip_prefix(HEAD).unwrap_or_default();
    while let Some((name, entry)) = entry(&mut rest) {
        if let Ok(name) = std::str::from_utf8(name) {
            all.insert(name.to_string(), entry);
        }
    }
    all
}

/// The kernel's name without the number of the module's piece.
fn key(name: &str) -> String {
    let parts = name.split('.').filter(|it| !it.starts_with(PIECE));
    parts.collect::<Vec<_>>().join(".")
}

impl Stored {
    /// The store that the environment names, if it names one.
    pub(super) fn named(axioms: impl FnOnce() -> BTreeSet<String>) -> Option<Stored> {
        let path = PathBuf::from(std::env::var_os(VARIABLE)?);
        let held = std::fs::read(&path).map(|it| entries(&it)).unwrap_or_default();
        Some(Stored {
            path,
            axioms: axioms(),
            limit: std::env::var(LIMIT_VARIABLE).ok().and_then(|it| factor_and_floor(&it)),
            held,
            seen: Mutex::default(),
        })
    }

    fn seen(&self) -> std::sync::MutexGuard<'_, Seen> {
        self.seen.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    /// Writes what was held with what this check proved over it, and says the counts:
    /// `FOUND`, the proofs that came from the store, those of it that the kernel refused, and all proofs that the store
    /// was asked for.
    pub(super) fn end(&self) {
        let seen = self.seen();
        for (name, limit) in &seen.stopped {
            eprintln!("LIMIT\t{name}\t{limit}");
        }
        eprintln!("FOUND\t{}\t{}\t{}", seen.taken.len(), seen.refused.len(), seen.asked.len());
        if self.limit.is_some() {
            return;
        }
        let mut all = self.held.clone();
        all.extend(seen.kept.clone());
        let mut bytes = HEAD.to_vec();
        let put = |bytes: &mut Vec<u8>, field: &[u8]| {
            bytes.extend(u32::try_from(field.len()).unwrap_or(0).to_le_bytes());
            bytes.extend(field);
        };
        for (name, entry) in &all {
            put(&mut bytes, name.as_bytes());
            bytes.extend(entry.searched.steps.to_le_bytes());
            bytes.extend(entry.searched.largest_task.to_le_bytes());
            put(&mut bytes, &entry.body);
        }
        if let Err(error) = std::fs::write(&self.path, bytes) {
            eprintln!("antt: can't keep the proofs in {}: {error}", self.path.display());
        }
    }
}

impl StoredProofs for Stored {
    fn takes(&self, module: &str) -> bool {
        module.contains(ANSWERS)
    }

    fn find(&self, name: &str) -> Option<Vec<u8>> {
        let name = key(name);
        let found = self.held.get(&name).map(|it| it.body.clone());
        self.seen().asked.insert(name);
        found
    }

    fn keep(&self, name: &str, body: Vec<u8>, searched: Option<Searched>) {
        let name = key(name);
        let searched = searched.or_else(|| self.held.get(&name).map(|it| it.searched));
        let Some(searched) = searched else {
            return;
        };
        self.seen().kept.insert(name, Entry { searched, body });
    }

    fn limit(&self, name: &str) -> Option<u64> {
        let (factor, floor) = self.limit?;
        let healthy = self.held.get(&key(name))?.searched.largest_task;
        Some(healthy.saturating_mul(factor).max(floor))
    }

    fn stopped(&self, name: &str, limit: u64) {
        self.seen().stopped.insert(name.to_string(), limit);
    }

    fn allows(&self, axiom: &str) -> bool {
        self.axioms.contains(axiom)
    }

    fn said(&self, name: &str, taken: bool) {
        let mut seen = self.seen();
        match taken {
            true => seen.taken.insert(name.to_string()),
            false => seen.refused.insert(name.to_string()),
        };
    }
}
