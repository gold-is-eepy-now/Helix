//! Helix kernel, Rust part. Written by Claude for this tree (generated code, not adapted from a
//! human-made source: an exception to the project's "human-made code first" rule, made because
//! the project owner asked for Rust to be tried; see docs/44-rust.md).
//!
//! `no_std`, no allocator, no floating point: only `core`, built for the kernel target with no
//! SSE and no red zone. The C kernel calls in through the plain C ABI below.
#![no_std]
// vec_push_within_capacity: the fallible push KVec needs (unstable; RUSTC_BOOTSTRAP=1 allows it).
#![feature(vec_push_within_capacity)]
// alloc_error_handler: the link needs an out-of-memory handler even though, with
// no_global_oom_handling, no API that could call it compiles.
#![feature(alloc_error_handler)]

extern crate alloc;

pub mod ffi;
#[macro_use]
pub mod kprint;
pub mod irqlock;
pub mod kalloc;
mod selftest;

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    // SAFETY: a plain C function with no arguments that never returns.
    unsafe { ffi::helix_rust_panic() }
}

/// Required by the linker and unreachable by construction (see kalloc.rs): every allocation path
/// that could end here is compiled out by `--cfg no_global_oom_handling`.
#[alloc_error_handler]
fn alloc_failed(_layout: core::alloc::Layout) -> ! {
    // SAFETY: a plain C function with no arguments that never returns.
    unsafe { ffi::helix_rust_panic() }
}

/// Longest service name including the terminating NUL; must equal SERVICE_NAME_MAX in service.h.
pub(crate) const SERVICE_NAME_MAX: usize = 24;

fn name_byte_ok(c: u8) -> bool {
    c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'.' || c == b'_' || c == b'-'
}

/// The same rule as the C `name_ok` it replaced: 1..SERVICE_NAME_MAX-1 bytes from [a-z0-9._-].
pub(crate) fn service_name_ok(name: &[u8]) -> bool {
    !name.is_empty() && name.len() < SERVICE_NAME_MAX && name.iter().all(|&c| name_byte_ok(c))
}

/// C entry point for service.c. `name` is a NUL-terminated string or NULL.
///
/// # Safety
/// `name` must be NULL or point to a NUL-terminated string. The scan stops at the first NUL or
/// after SERVICE_NAME_MAX bytes, whichever comes first, so a missing NUL cannot make this read
/// past the first SERVICE_NAME_MAX bytes.
#[no_mangle]
pub unsafe extern "C" fn helix_service_name_ok(name: *const u8) -> bool {
    if name.is_null() {
        return false;
    }
    let mut buf = [0u8; SERVICE_NAME_MAX];
    let mut n = 0usize;
    while n < SERVICE_NAME_MAX {
        let c = *name.add(n);
        if c == 0 {
            return service_name_ok(&buf[..n]);
        }
        buf[n] = c;
        n += 1;
    }
    false // no NUL within the limit: too long
}

/// Self-test run by the kernel shell command `rust`. Returns the number of failed checks and
/// stores the number of checks run in `*checks_out`.
#[no_mangle]
pub extern "C" fn helix_rust_selftest(checks_out: *mut u32) -> u32 {
    let (run, failed) = selftest::run();
    if !checks_out.is_null() {
        // SAFETY: the caller passed a valid pointer to a u32.
        unsafe { *checks_out = run };
    }
    failed
}
