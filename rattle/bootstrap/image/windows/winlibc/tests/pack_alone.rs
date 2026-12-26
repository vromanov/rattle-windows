//! The pack answers from its own bytes: nothing of the disk is asked about what it holds, not even about the folder of
//! the program that reads it. A sandbox may grant that program's file and not its folder.
//!
//! The test runs a copy of itself from a folder that denies being asked about, and that copy reads the pack. It works in
//! Cargo's folder for tests' files, or in `$PACK_ALONE`, and needs `python` for `pack/write.py`.

use libc::files;
use std::path::{Path, PathBuf};
use std::process::Command;

const CHILD: &str = "PACK_ALONE_CHILD";

fn icacls(folder: &Path, words: &[&str]) {
    let made = Command::new("icacls").arg(folder).args(words).output().unwrap();
    assert!(made.status.success(), "icacls {}: {}", folder.display(), String::from_utf8_lossy(&made.stderr));
}

/// Gives the rights back, also when the test fails.
struct Denied {
    outer: PathBuf,
    inner: PathBuf,
}

impl Drop for Denied {
    fn drop(&mut self) {
        let me = std::env::var("USERNAME").unwrap();
        // The outer one first: while it denies a listing, the inner one can't be asked about.
        icacls(&self.outer, &["/remove:d", &me]);
        icacls(&self.inner, &["/remove:d", &me]);
    }
}

fn in_the_child(root: &Path) {
    let program = std::env::current_exe().unwrap();
    let refused = std::fs::metadata(program.parent().unwrap()).unwrap_err();
    assert_eq!(refused.kind(), std::io::ErrorKind::PermissionDenied, "the folder answers, so this shows nothing");

    let file = root.join(r"a\b.txt");
    assert_eq!(files::metadata(&file).expect("a file of the pack").len(), 3);
    assert!(files::is_dir(root.join("a")), "a folder of the pack");
    assert!(files::symlink_metadata(&file).unwrap().is_file());
    assert_eq!(files::File::open(&file).unwrap().metadata().unwrap().len(), 3);
    let kinds: Vec<bool> = files::read_dir(root.join("a")).unwrap().map(|it| it.unwrap().file_type().unwrap().is_dir()).collect();
    assert_eq!(kinds, [false, true]);
}

#[test]
fn the_pack_asks_nothing_about_the_folder_of_its_program() {
    if let Some(root) = std::env::var_os(CHILD) {
        return in_the_child(Path::new(&root));
    }
    let work = std::env::var_os("PACK_ALONE").map_or_else(|| PathBuf::from(env!("CARGO_TARGET_TMPDIR")).join("pack-alone"), PathBuf::from);
    let (root, pack) = (work.join("external"), work.join("pack.bin"));
    let (outer, inner) = (work.join("outer"), work.join(r"outer\inner"));
    let _ = std::fs::remove_dir_all(&work);
    std::fs::create_dir_all(root.join(r"a\c")).unwrap();
    std::fs::write(root.join(r"a\b.txt"), "abc").unwrap();
    let writer = Path::new(env!("CARGO_MANIFEST_DIR")).join(r"..\pack\write.py");
    let made = Command::new("python").arg("-I").arg(writer).arg(&root).arg(&pack).output().unwrap();
    assert!(made.status.success(), "{}", String::from_utf8_lossy(&made.stderr));
    std::fs::remove_dir_all(&root).unwrap();

    std::fs::create_dir_all(&inner).unwrap();
    let program = inner.join("alone.exe");
    std::fs::copy(std::env::current_exe().unwrap(), &program).unwrap();
    let me = std::env::var("USERNAME").unwrap();
    let denied = Denied { outer: outer.clone(), inner: inner.clone() };
    icacls(&inner, &["/deny", &format!("{me}:(RA,RD)")]);
    icacls(&outer, &["/deny", &format!("{me}:(RD)")]);
    let child = Command::new(&program)
        .args(["--exact", "the_pack_asks_nothing_about_the_folder_of_its_program", "--nocapture"])
        .env(CHILD, &root)
        .env("RATTLE_PACK", &pack)
        .env("RATTLE_PACK_ROOT", &root)
        .output()
        .unwrap();
    drop(denied);
    let said = String::from_utf8_lossy(&child.stdout).into_owned() + &String::from_utf8_lossy(&child.stderr);
    assert!(child.status.success() && said.contains("1 passed"), "{said}");
    std::fs::remove_dir_all(&work).unwrap();
}
