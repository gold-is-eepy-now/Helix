/* fpu.h — architecture contract for saving x87 and SSE user state.
 *
 * The generic scheduler owns one opaque FPU image per kernel thread. The
 * x86-64 implementation stores the architectural 512-byte FXSAVE area and
 * uses it to keep one process from changing another thread's floating-point
 * registers. The kernel itself remains compiled without FPU/SIMD instructions.
 */
#ifndef HELIX_FPU_H
#define HELIX_FPU_H

#include <stdbool.h>
#include <stdint.h>

/* FXSAVE/FXRSTOR require a 16-byte-aligned 512-byte memory area. Keep the
 * architectural format opaque to scheduler and process code. */
typedef struct __attribute__((aligned(16))) {
    uint8_t bytes[512];
} arch_fpu_state_t;

/* Enable the x86 FPU/SSE execution state and capture the initial register image.
 * Returns false when the processor lacks the required x86-64 FXSAVE/SSE2 features. */
bool arch_fpu_init(void);

/* Copy the initial architectural FPU state into a new thread's saved image. */
void arch_fpu_state_init(arch_fpu_state_t *state);

/* Save or restore the current CPU's x87 and SSE state. `state` must be non-NULL
 * and 16-byte aligned; callers use arch_fpu_state_t storage for this guarantee. */
void arch_fpu_save(arch_fpu_state_t *state);
void arch_fpu_restore(const arch_fpu_state_t *state);

/* Save the outgoing thread's FPU/SSE state and load the incoming thread's. */
void arch_fpu_switch(arch_fpu_state_t *outgoing,
                     const arch_fpu_state_t *incoming);

/* Restore the initial state for a newly launched process image. */
void arch_fpu_reset(void);

#endif /* HELIX_FPU_H */
