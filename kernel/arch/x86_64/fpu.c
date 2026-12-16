/* fpu.c — x86-64 FPU/SSE enablement and context preservation.
 *
 * This architecture layer enables the legacy x87/SSE state instructions and
 * provides the 512-byte FXSAVE image used by the generic thread scheduler.
 * Kernel C is built with general-purpose registers only, so floating-point
 * registers are used by ring-3 code and touched here only at explicit save,
 * restore, and initialization boundaries. AVX/XSAVE state is intentionally
 * outside this first implementation; userspace is compiled for baseline x86-64.
 */
#include "fpu.h"

#include <stddef.h>
#include <stdint.h>

#include "kstring.h"

#define CPUID_FPU   (1u << 0)
#define CPUID_FXSR  (1u << 24)
#define CPUID_SSE   (1u << 25)
#define CPUID_SSE2  (1u << 26)

#define CR0_MP      (1ULL << 1)
#define CR0_EM      (1ULL << 2)
#define CR0_TS      (1ULL << 3)
#define CR0_NE      (1ULL << 5)

#define CR4_OSFXSR      (1ULL << 9)
#define CR4_OSXMMEXCPT  (1ULL << 10)

/* The Intel-defined FXSAVE image is exactly 512 bytes and must begin at a
 * 16-byte boundary. It is the clean initial state copied into every thread. */
static arch_fpu_state_t g_initial_state;
static bool g_fpu_ready;

_Static_assert(sizeof(arch_fpu_state_t) == 512,
               "x86 FXSAVE image must be 512 bytes");
_Static_assert(_Alignof(arch_fpu_state_t) >= 16,
               "x86 FXSAVE image must be 16-byte aligned");

/*
 * Read CPUID leaf 1's EDX feature bits so arch_fpu_init can reject processors
 * that cannot execute the save/restore instructions or baseline SSE2 code.
 *
 * Parameters: none; leaf 1 is selected in EAX and ECX is cleared by CPUID.
 * Returns: the raw 32-bit EDX feature mask from CPUID leaf 1.
 * Side effects: clobbers the architectural CPUID output registers only.
 * Memory ownership: none; all register values are returned by value.
 * Failure: CPUID is guaranteed on the x86-64 processors supported by Helix.
 */
static uint32_t cpu_features_edx(void)
{
    uint32_t eax = 1;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;

    __asm__ volatile("cpuid"
                     : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     :
                     : "memory");
    (void)ebx;
    (void)ecx;
    return edx;
}

/*
 * Enable the processor's legacy x87/SSE register state and record the default
 * state used for new threads and fresh process images.
 *
 * The kernel is compiled without FPU/SIMD instructions, so it does not need
 * to save floating-point registers around ordinary C calls. Instead, the
 * scheduler calls arch_fpu_switch exactly when ownership moves to another
 * thread. FXSAVE/FXRSTOR also preserve MXCSR and the x87 control/status words.
 *
 * Parameters: none.
 * Returns: true after feature validation and initialization, false if required
 *          x86-64 FPU/SSE support is unavailable.
 * Side effects: updates CR0 and CR4, initializes the current FPU state, and
 *               captures the initial 512-byte register image.
 * Memory ownership: `g_initial_state` is static and remains owned by this file.
 * Failure: the caller must stop boot if false; user binaries are built with
 *          baseline x86-64 floating-point instructions enabled.
 */
bool arch_fpu_init(void)
{
    uint32_t features = cpu_features_edx();
    const uint32_t required = CPUID_FPU | CPUID_FXSR | CPUID_SSE | CPUID_SSE2;

    if ((features & required) != required) {
        return false;
    }

    uint64_t cr0;
    uint64_t cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

    /* MP enables the expected WAIT/FWAIT behavior. NE selects native x87
     * exception reporting. EM and TS must be clear before FXSAVE/FXRSTOR or
     * userspace floating-point instructions can execute without #NM/#UD. */
    cr0 |= CR0_MP | CR0_NE;
    cr0 &= ~(CR0_EM | CR0_TS);
    cr4 |= CR4_OSFXSR | CR4_OSXMMEXCPT;
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");

    /* Reset x87 control/status and set the architectural default MXCSR. The
     * bootloader's floating-point state is not part of Helix's process ABI. */
    /* The kernel compiler's target disables x87, so keep this explicit
     * architectural reset opaque and expose only its memory side effect. */
    __asm__ volatile("fninit" : : : "memory");
    const uint32_t default_mxcsr = 0x1F80u;
    __asm__ volatile("ldmxcsr %0" : : "m"(default_mxcsr) : "memory");
    __asm__ volatile("fxsave64 %0" : "=m"(g_initial_state) : : "memory");

    g_fpu_ready = true;
    return true;
}

/*
 * Initialize a thread's saved FPU image to the clean state captured at boot.
 *
 * Parameters: `state` points to 512 bytes of 16-byte-aligned storage.
 * Returns: nothing.
 * Side effects: copies the initial x87/SSE control and register state into the
 *               caller-owned buffer; it does not change live CPU registers.
 * Memory ownership: the caller retains and later frees the buffer with its
 *                   containing thread object.
 * Failure: callers must invoke this only after arch_fpu_init succeeds.
 */
void arch_fpu_state_init(arch_fpu_state_t *state)
{
    if (state == NULL || !g_fpu_ready) {
        return;
    }
    memcpy(state, &g_initial_state, sizeof(*state));
}

/*
 * Save the current CPU's live x87, MMX, and SSE register state into the
 * supplied architectural FXSAVE image. The scheduler calls this at the point
 * where a thread is about to stop owning the processor's floating-point unit.
 *
 * Parameters: `state` is a non-NULL, 16-byte-aligned 512-byte destination.
 * Returns: nothing.
 * Side effects: writes the FXSAVE control, status, tag, MXCSR, and register
 *              fields into `state`; live CPU state is not modified.
 * Memory ownership: storage remains owned by the caller (normally thread_t).
 * Failure: a NULL pointer or a call before successful initialization is a
 *          no-op. Callers must provide the alignment required by FXSAVE.
 */
void arch_fpu_save(arch_fpu_state_t *state)
{
    if (state == NULL || !g_fpu_ready) {
        return;
    }
    __asm__ volatile("fxsave64 %0" : "=m"(*state) : : "memory");
}

/*
 * Restore a saved x87, MMX, and SSE register image as the current CPU state.
 * The scheduler uses this immediately before resuming the incoming thread.
 *
 * Parameters: `state` points to a valid, 16-byte-aligned 512-byte FXSAVE image.
 * Returns: nothing.
 * Side effects: replaces live x87, MMX, MXCSR, and XMM register state with the
 *               values stored in `state`.
 * Memory ownership: the function only reads caller-owned storage and retains
 *                   no pointer after it returns.
 * Failure: a NULL pointer or a call before successful initialization is a
 *          no-op. An invalid image is outside this interface's contract.
 */
void arch_fpu_restore(const arch_fpu_state_t *state)
{
    if (state == NULL || !g_fpu_ready) {
        return;
    }
    __asm__ volatile("fxrstor64 %0" : : "m"(*state) : "memory");
}

/*
 * Transfer FPU ownership between two kernel threads without allowing their
 * register images to overlap. This operation is paired with the scheduler's
 * integer context switch while interrupts are disabled.
 *
 * Parameters: `outgoing` receives the live CPU image; `incoming` is the saved
 *              image that should become live. Both must be aligned images.
 * Returns: nothing.
 * Side effects: writes `outgoing`, then replaces the live CPU state from
 *               `incoming`.
 * Memory ownership: both buffers remain owned by the scheduler/thread objects.
 * Failure: NULL buffers or calls before arch_fpu_init are safe no-ops.
 */
void arch_fpu_switch(arch_fpu_state_t *outgoing,
                     const arch_fpu_state_t *incoming)
{
    if (!g_fpu_ready || outgoing == NULL || incoming == NULL) {
        return;
    }
    arch_fpu_save(outgoing);
    arch_fpu_restore(incoming);
}

/*
 * Replace the current live FPU/SSE registers with Helix's clean initial image.
 * Synchronous exec uses this before entering a child on the caller's kernel
 * thread, preventing the child from inheriting its parent's register values.
 *
 * Parameters: none.
 * Returns: nothing.
 * Side effects: overwrites live CPU x87, MMX, MXCSR, and XMM state.
 * Memory ownership: reads the architecture layer's permanent initial image.
 * Failure: does nothing before successful arch_fpu_init; afterward the image
 *          is always available and aligned.
 */
void arch_fpu_reset(void)
{
    if (!g_fpu_ready) {
        return;
    }
    arch_fpu_restore(&g_initial_state);
}
