//! What `spelled::check` takes and what it refuses. Each refused path opens on Windows without the check.

#![cfg(windows)]

use libc::spelled::{as_on_disk, check, check_itself};
use std::io::ErrorKind::{NotADirectory, NotFound};
use std::os::windows::fs::{symlink_dir, symlink_file};
use std::path::{Path, PathBuf};

struct Tree(PathBuf);

impl Tree {
    fn new(name: &str) -> Tree {
        let root = std::env::temp_dir().join(format!("antt-spelled-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("Src").join("inner")).expect("made");
        std::fs::write(root.join("Src").join("inner").join("LongModuleName.antt"), "x").expect("written");
        std::fs::write(root.join("Src").join("a.rs"), "x").expect("written");
        Tree(root)
    }

    fn says(&self, path: &str) -> Result<(), std::io::ErrorKind> {
        let below = check(&self.0, &self.0.join(path)).map_err(|e| e.kind());
        // (the whole path goes another way first: it has to say the same)
        let whole = check(Path::new(""), &self.0.join(path)).map_err(|e| e.kind());
        assert_eq!(whole, below, "the whole path of {path}");
        below
    }
}

impl Drop for Tree {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

#[test]
fn only_the_name_that_the_disk_has() {
    let tree = Tree::new("names");
    for good in ["Src/a.rs", "Src/inner/LongModuleName.antt", "Src/inner/../a.rs", "Src/./a.rs", "Src"] {
        assert_eq!(tree.says(good), Ok(()), "{good}");
    }
    for bad in [
        "src/a.rs", "Src/A.rs", "Src/a.RS", "Src/Inner/LongModuleName.antt", "Src./a.rs", "Src /a.rs", "Src/a.rs.", "Src/a.rs ",
        "Src/a.rs::$DATA", "Src::$INDEX_ALLOCATION/a.rs", "Src/a.rs:s", "Src/nul", "Src/con", "Src/*.rs", "Src/a?rs",
        "Src/missing/../a.rs", "Src/missing",
    ] {
        assert_eq!(tree.says(bad), Err(NotFound), "{bad}");
    }
    for through_a_file in ["Src/a.rs/b", "Src/a.rs/../a.rs"] {
        assert_eq!(tree.says(through_a_file), Err(NotADirectory), "{through_a_file}");
    }
}

#[test]
fn a_short_name_is_no_name() {
    let tree = Tree::new("short");
    let short = tree.0.join("Src").join("inner").join("LONGMO~1.ANT");
    // (a volume may make no short names, and then there is nothing to refuse)
    if short.is_file() {
        assert_eq!(tree.says("Src/inner/LONGMO~1.ANT"), Err(NotFound));
    }
}

#[test]
fn what_lies_above_the_root_may_be_spelled_as_windows_allows() {
    let tree = Tree::new("above");
    let other = PathBuf::from(tree.0.to_str().expect("UTF-8").to_uppercase());
    assert!(check(&other, &other.join("Src").join("a.rs")).is_ok());
    // With no root every part is held to its name, until the path has been written as the disk has it.
    let typed = other.join("SRC").join("A.RS");
    assert!(check(Path::new(""), &typed).is_err());
    assert!(check(Path::new(""), &as_on_disk(&typed)).is_ok());
    assert_eq!(as_on_disk(Path::new("nothing./HERE ")), Path::new("nothing./HERE "));
}

#[test]
fn a_link_is_followed_by_the_names_in_its_text() {
    let tree = Tree::new("links");
    let src = tree.0.join("Src");
    let made = [
        symlink_dir("inner", src.join("right")),
        symlink_dir("Inner", src.join("wrong")),
        symlink_file("a.rs", src.join("file")),
        symlink_file("A.rs", src.join("wrongfile")),
        symlink_dir(tree.0.join("Src").join("inner"), src.join("whole")),
        symlink_dir(tree.0.join("Src").join("INNER"), src.join("wholewrong")),
        symlink_file("loop", src.join("loop")),
    ];
    assert!(made.iter().all(Result::is_ok), "symbolic links need developer mode here: {made:?}");
    for good in ["Src/right/LongModuleName.antt", "Src/file", "Src/whole/LongModuleName.antt"] {
        assert_eq!(tree.says(good), Ok(()), "{good}");
        assert!(std::fs::read(tree.0.join(good)).is_ok(), "{good}");
    }
    for bad in ["Src/wrong/LongModuleName.antt", "Src/wrongfile", "Src/wholewrong/LongModuleName.antt"] {
        assert!(std::fs::read(tree.0.join(bad)).is_ok(), "PREMISE: Windows reads {bad}");
        assert_eq!(tree.says(bad), Err(NotFound), "{bad}");
    }
    assert!(tree.says("Src/loop").is_err());
    // What stands at the last name is there, wherever its text leads.
    for (path, taken) in [("Src/wrongfile", true), ("Src/Wrongfile", false), ("Src/wrong/LongModuleName.antt", false)] {
        assert_eq!(check_itself(Path::new(""), &tree.0.join(path)).is_ok(), taken, "the whole path of {path}");
    }
    assert!(check_itself(&tree.0, &tree.0.join("Src/wrongfile")).is_ok());
    assert!(check_itself(&tree.0, &tree.0.join("Src/Wrongfile")).is_err());
    assert!(check_itself(&tree.0, &tree.0.join("Src/wrong/LongModuleName.antt")).is_err());
    // Linux would go up from `inner`, Windows from where the link stands.
    assert_eq!(tree.says("Src/right/../a.rs"), Err(NotFound));
}

#[test]
fn a_path_past_260_characters() {
    let tree = Tree::new("long");
    let deep = ["m".repeat(100), "n".repeat(100), "o".repeat(100)];
    let folder = deep.iter().fold(tree.0.join("Src"), |at, name| at.join(name));
    std::fs::create_dir_all(&folder).expect("made");
    std::fs::write(folder.join("z.rs"), "x").expect("written");
    let relative = format!("Src/{}/z.rs", deep.join("/"));
    assert_eq!(tree.says(&relative), Ok(()));
    assert_eq!(tree.says(&relative.to_uppercase()), Err(NotFound));
}

#[test]
fn in_a_folder_where_case_counts_both_names_are_their_own() {
    let tree = Tree::new("case");
    let folder = tree.0.join("cs");
    std::fs::create_dir(&folder).expect("made");
    let switched = std::process::Command::new("fsutil.exe")
        .args(["file", "setCaseSensitiveInfo"])
        .arg(&folder)
        .arg("enable")
        .status();
    assert!(switched.is_ok_and(|it| it.success()), "the switch needs no rights");
    std::fs::write(folder.join("a.rs"), "low").expect("written");
    std::fs::write(folder.join("A.rs"), "high").expect("written");
    assert_eq!((tree.says("cs/a.rs"), tree.says("cs/A.rs")), (Ok(()), Ok(())));
    assert_eq!(tree.says("cs/a.RS"), Err(NotFound));
}

/// `..` out of a relative path leads back to where the path started. (The tests run in the folder of this package.)
#[test]
fn two_dots_after_a_relative_folder() {
    let says = |base: &str, path: &str| {
        libc::spelled::check(Path::new(base), Path::new(path)).map_err(|e| e.kind())
    };
    for base in ["", "tests"] {
        assert_eq!(says(base, "tests/../src/lib.rs"), Ok(()), "below `{base}`");
        assert_eq!(says(base, "tests/../SRC/lib.rs"), Err(NotFound), "below `{base}`");
        assert_eq!(says(base, "tests/../cargo.toml"), Err(NotFound), "below `{base}`");
    }
    assert_eq!(says("", "src/../../winlibc/Cargo.toml"), Ok(()));
    assert_eq!(says("src", "src/../../winlibc/Cargo.toml"), Ok(()));
    assert_eq!(says("", "../winlibc/src/../Cargo.toml"), Ok(()));
    assert_eq!(says("", "src/../../WINLIBC/Cargo.toml"), Err(NotFound));
}

/// Linux follows 40 links in one path, however they are spread along it. Windows would go on to 63.
#[test]
fn the_links_of_a_whole_path_are_counted() {
    let tree = Tree::new("many-links");
    std::fs::write(tree.0.join("z.rs"), "x").expect("written");
    symlink_dir(&tree.0, tree.0.join("d")).expect("developer mode");
    let through = |links: usize| format!("{}z.rs", "d/".repeat(links));
    assert_eq!(tree.says(&through(40)), Ok(()));
    assert!(tree.says(&through(41)).is_err(), "41 links");
    // (the system itself opens it: the check is what refuses)
    assert!(std::fs::read(tree.0.join(through(41))).is_ok());
}

/// A folder on the way is asked for once; the last name of a path, and every file and link, each time.
#[test]
fn a_folder_is_asked_for_once_and_a_file_each_time() {
    let tree = Tree::new("remembered");
    let rename = |from: &str, to: &str| std::fs::rename(tree.0.join(from), tree.0.join(to)).expect("renamed");
    let file = "Src/inner/LongModuleName.antt";
    assert_eq!(tree.says(file), Ok(()));
    // a file that is renamed is seen at once
    rename(file, "Src/inner/longmodulename.antt");
    assert_eq!(tree.says(file), Err(NotFound));
    rename("Src/inner/longmodulename.antt", file);
    assert_eq!(tree.says(file), Ok(()));
    // so is a folder that is what is asked for
    assert_eq!(tree.says("Src/inner"), Ok(()));
    rename("Src/inner", "Src/Inner");
    assert_eq!(tree.says("Src/inner"), Err(NotFound));
    // a remembered folder on the way is not: this is the case that a running process does not see
    assert_eq!(tree.says(file), Ok(()));
    assert_eq!(tree.says("Src/inner/longmodulename.antt"), Err(NotFound), "the file in it is asked for");
    // (its new spelling is found by asking, so both are taken from now on)
    assert_eq!(tree.says("Src/Inner/LongModuleName.antt"), Ok(()));
    // once the folder is gone, or is a file, the answer is Linux's again
    std::fs::remove_dir_all(tree.0.join("Src/Inner")).expect("removed");
    assert_eq!(tree.says(file), Err(NotFound));
    std::fs::write(tree.0.join("Src/inner"), "x").expect("written");
    assert_eq!(tree.says(file), Err(NotADirectory));
}

#[test]
fn a_refusal_is_not_remembered_and_neither_is_a_link() {
    let tree = Tree::new("anew");
    assert_eq!(tree.says("Src/later/b.rs"), Err(NotFound));
    std::fs::create_dir(tree.0.join("Src/later")).expect("made");
    std::fs::write(tree.0.join("Src/later/b.rs"), "x").expect("written");
    assert_eq!(tree.says("Src/later/b.rs"), Ok(()));
    let link = tree.0.join("Src/to");
    symlink_dir("inner", &link).expect("developer mode");
    assert_eq!(tree.says("Src/to/LongModuleName.antt"), Ok(()));
    std::fs::remove_dir(&link).expect("removed");
    symlink_dir("Inner", &link).expect("made again");
    assert_eq!(tree.says("Src/to/LongModuleName.antt"), Err(NotFound));
}

#[test]
fn many_threads_at_once_get_the_same_answers() {
    let tree = Tree::new("threads");
    for i in 0..50 {
        std::fs::create_dir_all(tree.0.join(format!("Src/m{i}/n"))).expect("made");
        std::fs::write(tree.0.join(format!("Src/m{i}/n/f.rs")), "x").expect("written");
    }
    let tree = &tree;
    std::thread::scope(|scope| {
        for thread in 0..8 {
            scope.spawn(move || {
                for turn in 0..400 {
                    let i = (turn * (thread + 1)) % 50;
                    assert_eq!(tree.says(&format!("Src/m{i}/n/f.rs")), Ok(()));
                    assert_eq!(tree.says(&format!("Src/M{i}/n/f.rs")), Err(NotFound));
                    assert_eq!(tree.says(&format!("Src/m{i}/N/f.rs")), Err(NotFound));
                }
            });
        }
    });
}
