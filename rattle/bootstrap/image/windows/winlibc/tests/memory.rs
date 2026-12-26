//! What AnTT counts on: fresh and given-back pages read as zero, an opened range may be written, only whole mappings go.

use libc::*;

const GIB: usize = 1 << 30;
const RW: c_int = PROT_READ | PROT_WRITE;

unsafe fn map(len: usize, protect: c_int) -> *mut u8 {
    let p = unsafe { mmap(std::ptr::null_mut(), len, protect, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) };
    assert_ne!(p, MAP_FAILED);
    p.cast()
}

#[test]
fn a_large_mapping_costs_nothing_until_touched_and_reads_as_zero() {
    unsafe {
        let p = map(512 * GIB, RW);
        for at in [0, 4095, 65536, GIB, 512 * GIB - 1] {
            assert_eq!(p.add(at).read(), 0);
            p.add(at).write(7);
            assert_eq!(p.add(at).read(), 7);
        }
        assert_eq!(munmap(p.cast(), 512 * GIB), 0);
    }
}

#[test]
fn what_is_given_back_reads_as_zero_and_its_neighbours_stay() {
    unsafe {
        let p = map(1 << 20, RW);
        std::ptr::write_bytes(p, 9, 1 << 20);
        assert_eq!(madvise(p.add(4096).cast(), 8192, MADV_FREE), 0);
        assert_eq!((p.add(4095).read(), p.add(12288).read()), (9, 9));
        assert!((4096..12288).all(|k| p.add(k).read() == 0));
        assert_eq!(munmap(p.cast(), 1 << 20), 0);
    }
}

#[test]
fn an_opened_prefix_may_be_written_and_grows() {
    unsafe {
        let p = map(GIB, PROT_NONE);
        assert_eq!(mprotect(p.cast(), 1 << 26, RW), 0);
        p.add((1 << 26) - 1).write(1);
        assert_eq!(mprotect(p.add(1 << 26).cast(), 1 << 26, RW), 0);
        p.add((1 << 27) - 1).write(2);
        assert_eq!((p.add((1 << 26) - 1).read(), p.add((1 << 27) - 1).read()), (1, 2));
        assert_eq!(munmap(p.cast(), GIB), 0);
    }
}

#[test]
fn a_mapping_is_made_at_the_address_or_not_at_all_and_goes_whole() {
    unsafe {
        let p = map(1 << 16, RW);
        let taken = mmap(p.cast(), 1 << 16, RW, MAP_PRIVATE, -1, 0);
        assert_eq!(taken, MAP_FAILED);
        assert_eq!(mmap(p.add(4096).cast(), 4096, RW, MAP_PRIVATE, -1, 0), MAP_FAILED);
        assert_eq!(munmap(p.cast(), 4096), -1);
        assert_eq!(munmap(p.cast(), 1 << 16), 0);
    }
}

#[test]
fn this_process_is_alive_and_a_folder_keeps_its_identity_through_a_rename() {
    assert_eq!(unsafe { kill(std::process::id() as i32, 0) }, 0);
    let dir = std::env::temp_dir().join(format!("winlibc-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("a")).unwrap();
    let held = open_folder(&dir.join("a")).unwrap();
    let was = file_identity(&held).unwrap();
    std::fs::rename(dir.join("a"), dir.join("b")).unwrap();
    std::fs::create_dir(dir.join("a")).unwrap();
    assert_eq!(file_identity(&open_folder(&dir.join("b")).unwrap()), Some(was));
    assert_ne!(file_identity(&open_folder(&dir.join("a")).unwrap()), Some(was));
    drop(held);
    std::fs::remove_dir_all(dir).unwrap();
}
