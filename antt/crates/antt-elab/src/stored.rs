// Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.

//! Proof terms that an earlier run found, so that a run doesn't search for them again (`CheckOptions::stored`).
//!
//! None of it is trusted. A term stands for the body of one sealed definition. The statement is today's, the names in the
//! term mean today's items, and the kernel checks it as it checks what a search found. A term that does not read back, or
//! that the kernel refuses, costs the search that would have run without it. What the definition rests on is computed from
//! the term, as always.

/// What a search took, in checking steps of elaboration: all of the definition's, and its largest task's, which is what a
/// limit on steps is held against.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Searched {
    pub steps: u64,
    pub largest_task: u64,
}

/// A store of bodies, by the kernel's name of the sealed definition. A store may leave out of its key what moves without
/// the definition moving, such as the number of a module's piece.
pub trait StoredProofs: Send + Sync + std::fmt::Debug {
    /// Whether this module's sealed definitions are proofs that may come from the store. A module that states something
    /// may not: only today's text says what is to be proved.
    fn takes(&self, module: &str) -> bool;
    /// The body that is held for `name`, as `antt_text::binary` wrote it.
    fn find(&self, name: &str) -> Option<Vec<u8>>;
    /// The kernel admitted `name` with this body. `searched`: what this run's search for it took; none, if the body was
    /// the one that the store gave, whose count then stands.
    fn keep(&self, name: &str, body: Vec<u8>, searched: Option<Searched>);
    /// The most steps that a task of the search for `name` may take, if the store sets a limit for it. A limit says
    /// when a search ends, never what the kernel accepts.
    fn limit(&self, name: &str) -> Option<u64>;
    /// The search for `name` ended at the limit that [`StoredProofs::limit`] set.
    fn stopped(&self, name: &str, limit: u64);
    /// Whether the run allows a proof to rest on this axiom. A body that rests on another one is not kept: it would
    /// fail every later run that takes it.
    fn allows(&self, axiom: &str) -> bool;
    /// Whether the kernel took the body that was held for `name`.
    fn said(&self, name: &str, taken: bool);
}
