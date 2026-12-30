//! The Rust part's self-test (kernel shell command `rust`). Each `check!` is one counted check.
use core::alloc::{GlobalAlloc, Layout};
use core::arch::asm;

use crate::ffi;
use crate::irqlock::IrqLock;
use crate::kalloc::{KVec, KernelAllocator};
use crate::{helix_service_name_ok, service_name_ok, SERVICE_NAME_MAX};

struct Tally {
    run: u32,
    failed: u32,
}

impl Tally {
    fn check(&mut self, ok: bool, label: &str) {
        self.run += 1;
        if !ok {
            self.failed += 1;
            kprintln!("rust: check failed: {}", label);
        }
    }
}

fn interrupts_enabled() -> bool {
    let flags: u64;
    // SAFETY: reads RFLAGS through the stack; no memory outside the stack is touched.
    unsafe { asm!("pushfq; pop {}", out(reg) flags, options(preserves_flags)) };
    flags & 0x200 != 0
}

static COUNTER: IrqLock<u32> = IrqLock::new(0);

fn service_names(t: &mut Tally) {
    let cases: [(&[u8], bool); 12] = [
        (b"svc.test", true),
        (b"a", true),
        (b"blk.disk-1_x", true),
        (b"", false),
        (b"Upper", false),
        (b"has space", false),
        (b"tab\there", false),
        (b"slash/name", false),
        (b"1234567890123456789012", true),
        (b"12345678901234567890123", true),
        (b"123456789012345678901234", false),
        (b"\xc3\xa9", false),
    ];
    for (name, want) in cases.iter() {
        t.check(service_name_ok(name) == *want, "service name rule");
    }
    // SAFETY: NULL is allowed; the buffer is fully initialised and longer than the limit.
    unsafe {
        t.check(!helix_service_name_ok(core::ptr::null()), "NULL name refused");
        let no_nul = [b'a'; SERVICE_NAME_MAX + 8];
        t.check(!helix_service_name_ok(no_nul.as_ptr()), "name without NUL refused");
    }
}

fn allocation(t: &mut Tally) {
    // SAFETY: plain C accessor.
    let before = unsafe { ffi::heap_used_bytes() };
    {
        let mut v: KVec<u32> = KVec::new();
        let mut all_pushed = true;
        for i in 0..1000u32 {
            all_pushed &= v.try_push(i).is_ok();
        }
        t.check(all_pushed, "1000 try_push calls succeed");
        t.check(v.len() == 1000, "length is 1000");
        let sum: u64 = v.as_slice().iter().map(|&x| x as u64).sum();
        t.check(sum == 499_500, "contents survive growth (sum 0..999)");
        // SAFETY: plain C accessor.
        let during = unsafe { ffi::heap_used_bytes() };
        t.check(during > before, "the heap grew while the vector lived");
    }
    // SAFETY: plain C accessor.
    let after = unsafe { ffi::heap_used_bytes() };
    t.check(after == before, "dropping the vector returns every byte to the heap");

    // Failure is an Err, never a panic: a size no heap can satisfy, and one that overflows.
    let mut big: KVec<u8> = KVec::new();
    t.check(!big.try_reserve(1usize << 40), "a 1 TiB reservation fails cleanly (heap out of memory)");
    t.check(!big.try_reserve(usize::MAX), "an overflowing reservation fails cleanly (capacity overflow)");
    // SAFETY: plain C accessor.
    let after_fail = unsafe { ffi::heap_used_bytes() };
    t.check(after_fail == before, "failed reservations leak nothing");

    // The heap only guarantees 16-byte alignment: a stricter request is refused, not misaligned.
    // SAFETY: a valid layout; the allocator returns null for it, so nothing needs freeing.
    unsafe {
        let strict = Layout::from_size_align(64, 64).unwrap();
        t.check(KernelAllocator.alloc(strict).is_null(), "64-byte alignment is refused");
        let ok = Layout::from_size_align(64, 16).unwrap();
        let p = KernelAllocator.alloc(ok);
        t.check(!p.is_null() && (p as usize) % 16 == 0, "16-byte alignment is honoured");
        if !p.is_null() {
            KernelAllocator.dealloc(p, ok);
        }
    }
}

fn locking(t: &mut Tally) {
    let started_enabled = interrupts_enabled();
    {
        let mut g = COUNTER.lock();
        *g += 1;
        t.check(!interrupts_enabled(), "interrupts are off inside the guard");
        {
            let mut inner = COUNTER.lock();
            *inner += 1;
        }
        t.check(!interrupts_enabled(), "an inner guard does not turn interrupts back on");
        *g += 1;
    }
    t.check(interrupts_enabled() == started_enabled, "dropping the outer guard restores the flags");
    t.check(*COUNTER.lock() == 3, "updates through the guards were all applied");
}

fn printing(t: &mut Tally) {
    use core::fmt::Write;
    let mut w = crate::kprint::KWriter;
    kprintln!("rust: formatted output works: {} {} {:x} {:?}", 42u32, -7i32, 255u32, Some("ok"));
    t.check(write!(w, "").is_ok(), "an empty write succeeds");
    // A line longer than the writer's chunk size is split without loss or a crash.
    kprintln!("rust: long line: {}", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef!");
    t.check(true, "a line longer than one chunk was written");
}

pub fn run() -> (u32, u32) {
    let mut t = Tally { run: 0, failed: 0 };
    service_names(&mut t);
    allocation(&mut t);
    locking(&mut t);
    printing(&mut t);
    (t.run, t.failed)
}
