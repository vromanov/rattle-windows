// Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.

//! The store of found proofs (`RATTLE_FOUND`) and axioms. What a proof rests on comes from its term, never from the
//! store. So a stored term that rests on an axiom which the run doesn't allow is told by the audit, and a run keeps none.
//!
//! `RATTLE_SEARCH_LIMIT` ends the search of a goal that the store has steps for, and leaves the store as it is.
//!
//! The store is named in the environment, so each check runs in a process of its own: this test program, again.

use std::process::Command;

use antt_facade::Files;
use antt_facade::Path;
use antt_facade::Project;

const LEM: &str = "Prim.Axiom.lem";
/// The store takes the proofs of modules of this name, as a compiler gives it to those that its tactic finds.
const MODULE: [&str; 2] = ["Own", "answers"];
const HEAD: &str = "from Prim.Axiom use lem\nfrom Prim.Native.Nat use ℕ, zero\n\n\
    choose : Dec ⊥ → ℕ\nchoose (yes bottom) = absurd bottom\nchoose (no _) = zero\n\npub pick : ℕ\n";
const WITH_THE_AXIOM: &str = "pick = choose (lem ⊥ (λ x y. absurd x))\n";
const WITHOUT: &str = "pick = zero\n";

#[test]
#[ignore = "one check of the tests below, which name its text and its store in the environment"]
fn one_check() {
    let get = |name| std::env::var(name).unwrap();
    let (mut project, mut path, mut files) = <(Project, Path, Files)>::default();
    MODULE.iter().for_each(|it| path.push(*it));
    let head = HEAD.replace("pick : ℕ", &format!("pick : {}", get("FOUND_TYPE")));
    files.add("Lib.antt", &format!("{head}{}", get("FOUND_BODY")), 0);
    project.export(&path);
    project.add_files(&path, files);
    get("FOUND_AXIOMS").split_whitespace().for_each(|it| project.accept_axiom(it));

    let report = antt_facade::check(project, &get("FOUND_CACHE"), 2);
    match report.is_accepted() {
        true => println!("RESULT accepted"),
        false => println!("RESULT {}", report.error(0).message()),
    }
}

struct Said {
    result: String,
    /// the proofs that the store gave
    taken: u32,
    /// all that the check said beside the result
    lines: String,
    store: Vec<u8>,
}

#[derive(Default)]
struct Run<'a> {
    body: &'a str,
    /// of `pick`; empty: `ℕ`
    of_type: &'a str,
    axioms: &'a [&'a str],
    /// `RATTLE_SEARCH_LIMIT`
    limit: Option<&'a str>,
}

/// What a check says with the store of the test `test`.
fn check(test: &str, turn: u32, run: Run) -> Said {
    let folder = std::env::temp_dir().join(format!("antt-found-{}-{test}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let store = folder.join("found.store");
    let mut command = Command::new(std::env::current_exe().unwrap());
    command
        .args(["one_check", "--exact", "--ignored", "--nocapture"])
        .env("RATTLE_FOUND", &store)
        .env("FOUND_CACHE", folder.join(turn.to_string()))
        .env("FOUND_BODY", run.body)
        .env("FOUND_TYPE", if run.of_type.is_empty() { "ℕ" } else { run.of_type })
        .env("FOUND_AXIOMS", run.axioms.join(" "))
        .env_remove("RATTLE_SEARCH_LIMIT");
    if let Some(limit) = run.limit {
        command.env("RATTLE_SEARCH_LIMIT", limit);
    }
    let done = command.output().unwrap();
    let out = String::from_utf8_lossy(&done.stdout);
    let lines = String::from_utf8_lossy(&done.stderr).into_owned();
    let after = |text: &str, mark: &str| text.split_once(mark).map(|it| it.1.to_string());
    let result = after(&out, "RESULT ").unwrap_or_else(|| panic!("{out}{lines}"));
    let counts = after(&lines, "FOUND\t").unwrap_or_else(|| panic!("{out}{lines}"));
    let taken = counts.split('\t').next().unwrap().parse().unwrap();
    let store = std::fs::read(store).unwrap_or_default();
    Said { result, taken, lines, store }
}

#[test]
fn a_proof_that_rests_on_an_axiom_that_is_not_allowed_is_not_kept() {
    let said = check("kept", 0, Run { body: WITH_THE_AXIOM, ..Run::default() });
    assert!(said.result.contains(LEM), "{}", said.result);
    let said = check("kept", 1, Run { body: WITHOUT, ..Run::default() });
    assert!(said.result.starts_with("accepted"), "{}", said.result);
}

#[test]
fn the_audit_tells_the_axiom_of_a_stored_proof() {
    let said = check("told", 0, Run { body: WITH_THE_AXIOM, axioms: &[LEM], ..Run::default() });
    assert!(said.result.starts_with("accepted"), "{}", said.result);
    // (the text no longer rests on the axiom: only the stored term does)
    let said = check("told", 1, Run { body: WITHOUT, ..Run::default() });
    assert!(said.taken > 0, "{}", said.result);
    assert!(said.result.contains(LEM), "{}", said.result);
}

#[test]
fn a_search_limit_ends_a_search_and_leaves_the_store() {
    let whole = check("limit", 0, Run { body: WITHOUT, ..Run::default() });
    assert!(whole.result.starts_with("accepted"), "{}", whole.result);

    // (the stored `ℕ` doesn't fit the new type, so `pick` is searched, with one step)
    let other = Run { body: "pick = yes\n", of_type: "Dec ⊥", ..Run::default() };
    let stopped = check("limit", 1, Run { limit: Some("0,1"), ..other });
    assert!(stopped.result.contains("stopped at its limit of 1 steps"), "{}{}", stopped.result, stopped.lines);
    assert!(stopped.lines.contains("LIMIT\tOwn-answers.pick\t1"), "{}", stopped.lines);
    assert_eq!(stopped.store, whole.store);

    // With room, the same search ends by itself.
    let ended = check("limit", 2, Run { body: "pick = zero\n", of_type: "ℕ", limit: Some("1,100000"), ..Run::default() });
    assert!(ended.result.starts_with("accepted") && !ended.lines.contains("LIMIT"), "{}{}", ended.result, ended.lines);
    assert_eq!(ended.store, whole.store);
}
