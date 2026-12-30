//! The one place Rust declares the C kernel API it calls (docs/44-rust.md, "bindings").
//! Everything here is `unsafe` to call; the safe wrappers live in the sibling modules.

extern "C" {
    /// kernel/src/heap.h: 16-byte-aligned allocation, NULL on failure.
    pub fn kmalloc(size: usize) -> *mut u8;
    pub fn kfree(ptr: *mut u8);
    pub fn heap_used_bytes() -> u64;

    /// kernel/src/panic.h: printf-style console output (%s %c %d %u %x %p %%, l/ll modifiers).
    pub fn kprintf(fmt: *const u8, ...);

    /// kernel/src/rust_glue.c: wrappers over the inline functions in irqlock.h.
    pub fn helix_irq_save() -> u64;
    pub fn helix_irq_restore(flags: u64);

    /// kernel/src/rust_glue.c: stops the kernel with a message. Never returns.
    pub fn helix_rust_panic() -> !;
}
