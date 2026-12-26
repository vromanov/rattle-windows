//! A path below the pack's root is answered from the pack, byte for byte; every other one from the disk.
//!
//! One test, since a process reads `RATTLE_PACK` once. It works in Cargo's folder for tests' files, or in `$PACK_TEST`, and
//! needs `python` for `pack/write.py`.

use libc::{files, spelled};
use std::io::{ErrorKind, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

fn put(at: &Path, text: &str) {
    std::fs::create_dir_all(at.parent().unwrap()).unwrap();
    std::fs::write(at, text).unwrap();
}

fn names(folder: &Path) -> Vec<String> {
    let entries = files::read_dir(folder).unwrap();
    let mut all: Vec<String> = entries.map(|it| it.unwrap().file_name().into_string().unwrap()).collect();
    all.sort();
    all
}

#[test]
fn the_pack_answers_below_its_root_and_the_disk_elsewhere() {
    let work = std::env::var_os("PACK_TEST").map_or_else(|| PathBuf::from(env!("CARGO_TARGET_TMPDIR")).join("pack-test"), PathBuf::from);
    let (root, pack) = (work.join("external"), work.join("pack.bin"));
    let _ = std::fs::remove_dir_all(&work);
    put(&root.join(r"a\Lib.antt"), "packed text");
    put(&root.join(r"a\b\C.oantt"), "0123456789");
    put(&root.join(r"a\.hidden"), "h");
    put(&root.join(r"a\empty"), "");
    let writer = Path::new(env!("CARGO_MANIFEST_DIR")).join(r"..\pack\write.py");
    let made = std::process::Command::new("python").arg("-I").arg(writer).arg(&root).arg(&pack).output().unwrap();
    assert!(made.status.success(), "{}", String::from_utf8_lossy(&made.stderr));

    // The stage as a step leaves it: the packed files are gone, what it wrote is there, and one file of the pack's name.
    std::fs::remove_dir_all(&root).unwrap();
    put(&root.join(r"a\written\w.txt"), "written");
    put(&root.join(r"a\Lib.antt"), "what the disk says");
    put(&root.join(r"a\b\new.txt"), "new");
    // SAFETY: this test binary has one test, and no other thread reads the environment yet.
    unsafe {
        std::env::set_var("RATTLE_PACK", &pack);
        std::env::set_var("RATTLE_PACK_ROOT", &root);
    }
    let a = root.join("a");

    // The pack's bytes, not the disk's.
    assert_eq!(files::read_to_string(a.join("Lib.antt")).unwrap(), "packed text");
    assert_eq!(files::read(a.join(r"b\C.oantt")).unwrap(), b"0123456789");
    assert_eq!(files::bytes_of(a.join("empty")), Some(&b""[..]));
    assert!(files::in_pack(&a) && files::in_pack(a.join(".hidden")));
    assert!(!files::in_pack(a.join("written")) && !files::in_pack(&work));

    // A name in another case, or with what Windows would trim, is not in the pack, and the check of names refuses it.
    for wrong in [r"a\lib.antt", r"A\Lib.antt", r"a\Lib.antt.", r"a\Lib.antt ", r"a\b\c.oantt", r"a\B\C.oantt",
                  r"a\Lib.antt::$DATA", r"a\LIB~1.ANT"] {
        let path = root.join(wrong);
        assert!(!files::in_pack(&path), "{wrong} is found");
        assert_eq!(spelled::check(&root, &path).unwrap_err().kind(), ErrorKind::NotFound, "{wrong} passes");
    }
    for right in [r"a\Lib.antt", r"a\b\C.oantt", r"a\b\new.txt", r"a\written\w.txt"] {
        spelled::check(&root, &root.join(right)).unwrap_or_else(|e| panic!("{right}: {e}"));
    }
    let through = spelled::check(&root, &a.join(r"Lib.antt\x")).unwrap_err();
    assert_eq!(through.kind(), ErrorKind::NotADirectory);

    // A listing has each name once: the pack's and those that only the disk has.
    assert_eq!(names(&a), [".hidden", "Lib.antt", "b", "empty", "written"]);
    assert_eq!(names(&a.join("b")), ["C.oantt", "new.txt"]);
    assert_eq!(names(&a.join("written")), ["w.txt"]);
    for entry in files::read_dir(&a).unwrap() {
        let entry = entry.unwrap();
        let folder = ["b", "written"].iter().any(|it| entry.file_name() == *it);
        assert_eq!(entry.file_type().unwrap().is_dir(), folder, "{:?}", entry.path());
        assert_eq!(entry.path(), a.join(entry.file_name()));
    }
    assert_eq!(files::read_dir(a.join("Lib.antt")).err().unwrap().kind(), ErrorKind::NotADirectory);
    assert_eq!(files::read_dir(a.join("none")).err().unwrap().kind(), ErrorKind::NotFound);

    assert_eq!(files::metadata(a.join("Lib.antt")).unwrap().len(), 11);
    assert!(files::is_dir(&a) && !files::is_file(&a) && files::is_file(a.join(r"b\C.oantt")));
    assert_eq!(files::read(&a).unwrap_err().kind(), ErrorKind::IsADirectory);
    assert_eq!(files::read(a.join("none")).unwrap_err().kind(), ErrorKind::NotFound);

    // As the system names a file of the disk.
    let disk = std::fs::canonicalize(a.join(r"b\new.txt")).unwrap();
    assert_eq!(files::canonicalize(a.join(r"b\C.oantt")).unwrap(), disk.with_file_name("C.oantt"));

    let mut file = files::File::open(a.join(r"b\C.oantt")).unwrap();
    assert_eq!(file.metadata().unwrap().len(), 10);
    let mut some = [0; 4];
    file.seek(SeekFrom::Start(3)).unwrap();
    file.read_exact(&mut some).unwrap();
    assert_eq!(&some, b"3456");
    file.read_exact_at(&mut some, 6).unwrap();
    assert_eq!(&some, b"6789");
    assert_eq!(file.read_exact_at(&mut some, 7).unwrap_err().kind(), ErrorKind::UnexpectedEof);
    assert_eq!(file.read_exact_at(&mut some, u64::MAX).unwrap_err().kind(), ErrorKind::UnexpectedEof);

    std::fs::remove_dir_all(&work).unwrap();
}
