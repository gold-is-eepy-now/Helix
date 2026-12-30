/* rust_glue.c — the C side of the Rust part of the kernel (docs/44-rust.md). Helix glue. */
#include "rust_glue.h"

#include "irqlock.h"
#include "panic.h"

#ifdef HELIX_RUST

extern uint32_t helix_rust_selftest(uint32_t *checks_out);

/* Called by the Rust panic handler. There is no message: the handler is built without core's
 * formatting machinery being exercised, and a panic in Rust means a kernel bug either way. */
__attribute__((noreturn)) void helix_rust_panic(void) {
    panic("panic in Rust code");
}

/* The kernel's one-CPU lock for Rust (rust/helix-rs/src/irqlock.rs): irqlock.h functions are
 * static inline, so Rust calls these out-of-line copies. */
uint64_t helix_irq_save(void) { return (uint64_t)irqlock_save(); }
void helix_irq_restore(uint64_t flags) { irqlock_restore((unsigned long)flags); }

bool rust_enabled(void) { return true; }

int rust_selftest(uint32_t *checks) {
    uint32_t failed = helix_rust_selftest(checks);
    return (int)failed;
}

#else

bool rust_enabled(void) { return false; }
int rust_selftest(uint32_t *checks) { if (checks != NULL) *checks = 0; return -1; }

#endif
