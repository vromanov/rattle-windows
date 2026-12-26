//! Touches more lazy memory than a job allows. It must end with the shim's message and status 137, never go on.

fn main() {
    let len = 8usize << 30;
    unsafe {
        let p = libc::mmap(std::ptr::null_mut(), len, 3, 0x22, -1, 0).cast::<u8>();
        assert_ne!(p.cast(), libc::MAP_FAILED);
        (0..len).step_by(4096).for_each(|at| p.add(at).write_volatile(1));
    }
    println!("ACCEPTED: all was written");
}
