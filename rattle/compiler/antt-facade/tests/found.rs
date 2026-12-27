// Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.

//! The store of found proofs (`RATTLE_FOUND`) and axioms. What a proof rests on comes from its term, never from the
//! store. So a stored term that rests on an axiom which the run doesn't allow is told by the audit, and a run keeps none.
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
    files.add("Lib.antt", &format!("{HEAD}{}", get("FOUND_BODY")), 0);
    project.export(&path);
    project.add_files(&path, files);
    get("FOUND_AXIOMS").split_whitespace().for_each(|it| project.accept_axiom(it));

    let report = antt_facade::check(project, &get("FOUND_CACHE"), 2);
    match report.is_accepted() {
        true => println!("RESULT accepted"),
        false => println!("RESULT {}", report.error(0).message()),
    }
}

/// What a check of `body` says with the store of the test `test`, and the proofs that the store gave to it.
fn check(test: &str, turn: u32, body: &str, axioms: &[&str]) -> (String, u32) {
    let folder = std::env::temp_dir().join(format!("antt-found-{}-{test}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let done = Command::new(std::env::current_exe().unwrap())
        .args(["one_check", "--exact", "--ignored", "--nocapture"])
        .env("RATTLE_FOUND", folder.join("found.store"))
        .env("FOUND_CACHE", folder.join(turn.to_string()))
        .env("FOUND_BODY", body)
        .env("FOUND_AXIOMS", axioms.join(" "))
        .output()
        .unwrap();
    let out = String::from_utf8_lossy(&done.stdout);
    let errors = String::from_utf8_lossy(&done.stderr);
    let after = |text: &str, mark: &str| text.split_once(mark).map(|it| it.1.to_string());
    let result = after(&out, "RESULT ").unwrap_or_else(|| panic!("{out}{errors}"));
    let counts = after(&errors, "FOUND\t").unwrap_or_else(|| panic!("{out}{errors}"));
    (result, counts.split('\t').next().unwrap().parse().unwrap())
}

#[test]
fn a_proof_that_rests_on_an_axiom_that_is_not_allowed_is_not_kept() {
    let (result, _) = check("kept", 0, WITH_THE_AXIOM, &[]);
    assert!(result.contains(LEM), "{result}");
    let (result, _) = check("kept", 1, WITHOUT, &[]);
    assert!(result.starts_with("accepted"), "{result}");
}

#[test]
fn the_audit_tells_the_axiom_of_a_stored_proof() {
    let (result, _) = check("told", 0, WITH_THE_AXIOM, &[LEM]);
    assert!(result.starts_with("accepted"), "{result}");
    // (the text no longer rests on the axiom: only the stored term does)
    let (result, taken) = check("told", 1, WITHOUT, &[]);
    assert!(taken > 0, "{result}");
    assert!(result.contains(LEM), "{result}");
}
