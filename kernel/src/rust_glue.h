/* rust_glue.h — what the C kernel knows about the Rust part (docs/44-rust.md). */
#ifndef HELIX_RUST_GLUE_H
#define HELIX_RUST_GLUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* True when the kernel was built with the Rust library (RUST=1, the default). */
bool rust_enabled(void);

/* Run the Rust self-test. Returns the number of failed checks, or -1 if Rust is not built in.
 * *checks gets the number of checks run. */
int rust_selftest(uint32_t *checks);

#endif
