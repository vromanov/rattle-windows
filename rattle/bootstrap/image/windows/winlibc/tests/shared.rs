//! Two processes may use one folder at once. While one of them removes a file or puts another in its place, Windows
//! answers the other for about a millisecond as if it had no right to that name. No caller sees that answer.

#![cfg(windows)]

use libc::{files, shared};
use std::io::ErrorKind::NotFound;
use std::time::{Duration, Instant};

#[test]
fn nobody_is_refused_a_file_that_another_replaces_or_removes() {
    let dir = std::env::temp_dir().join(format!("antt-shared-{}", std::process::id()));
    std::fs::create_dir_all(&dir).expect("made");
    let (dir_of_all, end) = (&dir, Instant::now() + Duration::from_secs(5));
    std::thread::scope(|scope| {
        for me in 0..6 {
            scope.spawn(move || {
                let mut round = 0;
                while Instant::now() < end {
                    round += 1;
                    let (path, new) = (dir_of_all.join(format!("m{}", round % 4)), dir_of_all.join(format!("new{me}")));
                    std::fs::write(&new, [7; 60_000]).expect("written");
                    let steps = [
                        ("rename", shared::rename(&new, &path)),
                        ("read", files::read(&path).map(drop)),
                        ("open", files::File::open(&path).map(drop)),
                        ("remove", shared::remove_file(&path)),
                    ];
                    for (what, said) in steps {
                        // (another thread may have removed it before)
                        if let Err(e) = said.or_else(|e| if e.kind() == NotFound { Ok(()) } else { Err(e) }) {
                            panic!("{what}, round {round}: {e}");
                        }
                    }
                }
            });
        }
    });
    std::fs::remove_dir_all(&dir).expect("removed");
}

/// What stays refused is told at once where that can be known, and soon in every case.
#[test]
fn what_stays_refused_is_told() {
    let dir = std::env::temp_dir().join(format!("antt-shared-folder-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("inner")).expect("made");
    let from = Instant::now();
    for _ in 0..20 {
        assert!(files::read(dir.join("inner")).is_err(), "a folder is no file");
        assert!(shared::remove_file(dir.join("inner")).is_err(), "a folder is no file");
        assert_eq!(files::read(dir.join("none")).expect_err("nothing is there").kind(), NotFound);
    }
    assert!(from.elapsed() < Duration::from_millis(500), "{:?}", from.elapsed());
    std::fs::remove_dir_all(&dir).expect("removed");
}
