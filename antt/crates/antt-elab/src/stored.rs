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

/// The installed items by their names without what only the division of a module into pieces puts there. A run that only
/// checks divides a large module otherwise than one that builds, and a function that is added can move the pieces: a
/// stored term that names an item as the other run did still means it.
#[derive(Debug, Default)]
pub(crate) struct ByForm {
    /// up to which id the definitions, the data types and the records have been read
    read: [usize; 3],
    /// the names with pieces, by their form; none where two have one form
    pieced: std::collections::BTreeMap<String, Option<String>>,
}

/// `Rattle-m-contracts-'.piece'0_0_0_2.T` and `Rattle-m-contracts.piece'45.T` are both `Rattle-m-contracts.T`.
fn form(name: &str) -> String {
    let parts = name.split('.').filter(|it| !it.starts_with("piece'"));
    let parts = parts.map(|it| it.strip_suffix("-'").unwrap_or(it));
    parts.collect::<Vec<_>>().join(".")
}

impl ByForm {
    fn add(&mut self, name: &str) {
        let form = form(name);
        if form != name {
            let only = self
                .pieced
                .entry(form)
                .or_insert_with(|| Some(name.to_string()));
            only.take_if(|it| it.as_str() != name);
        }
    }

    /// The installed name of this form, if exactly one is: a name is never guessed. `has_plain`: an item bears the form
    /// itself.
    fn only(&self, form: &str, has_plain: bool) -> Option<String> {
        match (has_plain, self.pieced.get(form)) {
            (true, None) => Some(form.to_string()),
            (false, Some(one)) => one.clone(),
            _ => None,
        }
    }

    /// Takes in what was installed since the last call.
    fn read(&mut self, globals: &antt_terms::Globals) {
        let (defs, datas, records) = (globals.defs(), globals.datas(), globals.records());
        let [def, data, record] = self.read;
        defs.from(def).flatten().for_each(|it| self.add(&it.name));
        let sorts = datas.from(data).flatten().flat_map(|it| &it.sorts);
        sorts.for_each(|it| self.add(&it.name));
        records.from(record).flatten().for_each(|it| self.add(&it.name));
        self.read = [defs.len(), datas.len(), records.len()];
    }

    /// For each item that `bytes` name and none here bears: the one installed name of the same form, if there is one.
    pub(crate) fn stand_ins(
        &mut self,
        globals: &antt_terms::Globals,
        bytes: &[u8],
    ) -> Vec<(String, String)> {
        let here = |it: &str| globals.lookup(it).is_some() || globals.lookup_data(it).is_some();
        let named = antt_text::binary::names_in(bytes).map(|it| it.1);
        let mut missing = named.unwrap_or_default();
        missing.retain(|it| !here(it));
        if !missing.is_empty() {
            self.read(globals);
        }
        let found = missing.into_iter().filter_map(|name| {
            let form = form(&name);
            let stand_in = self.only(&form, here(&form))?;
            Some((name, stand_in))
        });
        found.collect()
    }
}

#[cfg(test)]
mod tests {
    use super::{ByForm, form};

    #[test]
    fn a_form_leaves_out_pieces_and_layers() {
        assert_eq!(
            form("m-contracts-'.piece'0_0_0_2.T"),
            form("m-contracts.piece'45.T")
        );
        assert_eq!(form("m-contracts.piece'45.T"), "m-contracts.T");
    }

    #[test]
    fn a_name_that_fits_two_installed_ones_is_not_taken() {
        let mut names = ByForm::default();
        names.add("m.piece'1.T");
        assert_eq!(names.only("m.T", false), Some("m.piece'1.T".to_string()));
        assert_eq!(names.only("m.T", true), None, "the plain name fits too");
        names.add("m.piece'2.T");
        assert_eq!(names.only("m.T", false), None, "two pieces fit");
        assert_eq!(names.only("m.U", true), Some("m.U".to_string()));
        assert_eq!(names.only("m.U", false), None);
    }
}
