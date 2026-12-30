//! Helix kernel, Rust part. Written by Claude for this tree (generated code, not adapted from a
//! human-made source: an exception to the project's "human-made code first" rule, made because
//! the project owner asked for Rust to be tried; see docs/44-rust.md).
//!
//! `no_std`, no allocator, no floating point: only `core`, built for the kernel target with no
//! SSE and no red zone. The C kernel calls in through the plain C ABI below.
#![no_std]

extern "C" {
    /// Provided by kernel/src/rust_glue.c: stops the kernel with a message. Never returns.
    fn helix_rust_panic() -> !;
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    // SAFETY: a plain C function with no arguments that never returns.
    unsafe { helix_rust_panic() }
}

/// Longest service name including the terminating NUL; must equal SERVICE_NAME_MAX in service.h.
const SERVICE_NAME_MAX: usize = 24;

fn name_byte_ok(c: u8) -> bool {
    c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'.' || c == b'_' || c == b'-'
}

/// The same rule as the C `name_ok` it replaced: 1..SERVICE_NAME_MAX-1 bytes from [a-z0-9._-].
fn service_name_ok(name: &[u8]) -> bool {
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

/// Self-test run by the kernel shell command `rust`. Returns the number of failed checks.
#[no_mangle]
pub extern "C" fn helix_rust_selftest(checks_out: *mut u32) -> u32 {
    let cases: [(&[u8], bool); 12] = [
        (b"svc.test", true),
        (b"a", true),
        (b"blk.disk-1_x", true),
        (b"", false),
        (b"Upper", false),
        (b"has space", false),
        (b"tab\there", false),
        (b"slash/name", false),
        (b"1234567890123456789012", true),   // 22 bytes
        (b"12345678901234567890123", true),  // 23 bytes: the longest allowed
        (b"123456789012345678901234", false), // 24 bytes: no room for the NUL
        (b"\xc3\xa9", false),                 // a non-ASCII byte
    ];
    let mut failed = 0u32;
    for (name, want) in cases.iter() {
        if service_name_ok(name) != *want {
            failed += 1;
        }
    }
    if !checks_out.is_null() {
        // SAFETY: the caller passed a valid pointer to a u32.
        unsafe { *checks_out = cases.len() as u32 + 2 };
    }
    // The C-string entry point: NULL, and a string with no NUL inside the limit.
    // SAFETY: NULL is allowed; the second buffer is fully initialised and longer than the limit.
    unsafe {
        if helix_service_name_ok(core::ptr::null()) {
            failed += 1;
        }
        let no_nul = [b'a'; SERVICE_NAME_MAX + 8];
        if helix_service_name_ok(no_nul.as_ptr()) {
            failed += 1;
        }
    }
    failed
}
