/* fputest.c — ring-3 regression for x87/SSE state preservation.
 *
 * The native userspace build now emits baseline x86-64 floating-point code.
 * This program checks that an x87 value and an XMM register survive a blocking
 * syscall that lets another kernel thread run. It then checks that synchronous
 * exec starts with a clean FPU image and restores the caller's live image when
 * the child exits. The test uses inline assembly so the compiler cannot spill
 * the values to memory around the syscall being tested.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "libhelix.h"

static const double k_parent_value = 3.25;
static const double k_child_value = 9.5;
static const uint64_t k_parent_xmm = 0x1122334455667788ULL;
static const uint64_t k_child_xmm = 0xA5A55A5A01234567ULL;

/*
 * Exercise the scheduler's FPU switch path from a real ring-3 process.
 *
 * Parameters: none.
 * Returns: true when sleep succeeds and both the x87 stack value and XMM0
 *          retain the values held across the blocking syscall.
 * Side effects: invokes SYS_SLEEP_MS, which parks this process and allows a
 *               different ready thread to run before this process resumes.
 * Memory ownership: the expected and observed values are local test data.
 * Failure: a failed syscall or altered register image returns false.
 */
static bool state_survives_sleep(void)
{
    uint64_t result = SYS_SLEEP_MS;
    uint64_t duration_ms = 40;
    double observed_x87 = 0.0;
    uint64_t observed_xmm = 0;

    /* Keep the FP values live in hardware while int $0x80 blocks. The normal
     * kernel C code is built without SIMD instructions; only the scheduler's
     * explicit FXSAVE/FXRSTOR operations may replace this state. */
    __asm__ volatile(
        "fldl %[expected_x87]\n"
        "movq %[expected_xmm], %%xmm0\n"
        "int $0x80\n"
        "fstpl %[observed_x87]\n"
        "movq %%xmm0, %[observed_xmm]\n"
        : [result] "+a" (result),
          [observed_x87] "=m" (observed_x87),
          [observed_xmm] "=m" (observed_xmm)
        : "D" (duration_ms),
          [expected_x87] "m" (k_parent_value),
          [expected_xmm] "m" (k_parent_xmm)
        : "rcx", "r11", "xmm0", "st", "memory");

    return result == 0 && observed_x87 == k_parent_value
        && observed_xmm == k_parent_xmm;
}

/*
 * Run this same executable as a synchronous child that deliberately changes
 * x87 and XMM state, then returns to its parent.
 *
 * Parameters: `argc` and `argv` are the process entry arguments.
 * Returns: zero for the child path, or -1 when called without the child mode.
 * Side effects: writes test patterns into x87 and XMM0. The process launcher
 *                must keep them isolated from the caller's FPU image.
 * Memory ownership: uses read-only static test constants.
 * Failure: this helper has no expected runtime failure after process startup.
 */
static int run_clobber_child(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "clobber") != 0) {
        return -1;
    }

    __asm__ volatile(
        "fldl %[child_x87]\n"
        "movq %[child_xmm], %%xmm0\n"
        :
        : [child_x87] "m" (k_child_value),
          [child_xmm] "m" (k_child_xmm)
        : "xmm0", "st", "memory");
    return 0;
}

/*
 * Verify the caller's FP image is restored after nested SYS_EXECVE.
 *
 * Parameters: none.
 * Returns: true when the child exits successfully and both caller register
 *          values remain unchanged across the child process.
 * Side effects: synchronously runs `/bin/fputest clobber` through Helix's
 *               native execve syscall. The child has its own address space
 *               and temporarily runs on this kernel thread.
 * Memory ownership: argv and test values are static or stack-owned for the
 *                   duration of the syscall.
 * Failure: a failed child launch or a changed x87/XMM value returns false.
 */
static bool state_survives_nested_exec(void)
{
    static const char child_path[] = "/bin/fputest";
    static char *const child_argv[] = { (char *)"/bin/fputest", (char *)"clobber", NULL };
    uint64_t result = SYS_EXECVE;
    double observed_x87 = 0.0;
    uint64_t observed_xmm = 0;

    /* Unlike a C call wrapper, this one assembly block explicitly keeps the
     * test registers live through int $0x80 and reads them before any compiler
     * generated code can use a caller-saved floating-point register. */
    __asm__ volatile(
        "fldl %[expected_x87]\n"
        "movq %[expected_xmm], %%xmm0\n"
        "int $0x80\n"
        "fstpl %[observed_x87]\n"
        "movq %%xmm0, %[observed_xmm]\n"
        : [result] "+a" (result),
          [observed_x87] "=m" (observed_x87),
          [observed_xmm] "=m" (observed_xmm)
        : "D" (child_path),
          "S" (child_argv),
          "d" ((const char *const *)0),
          [expected_x87] "m" (k_parent_value),
          [expected_xmm] "m" (k_parent_xmm)
        : "rcx", "r11", "xmm0", "st", "memory");

    return result == 0 && observed_x87 == k_parent_value
        && observed_xmm == k_parent_xmm;
}

/*
 * Entry point for `/bin/fputest` and its nested child invocation.
 *
 * Parameters: `argc` is the number of arguments and `argv` is their vector.
 * Returns: zero on success, one if an FPU context-preservation check fails.
 * Side effects: prints a result for each check and may launch one child.
 * Memory ownership: does not retain the argument vector or allocate memory.
 * Failure: returns nonzero if any syscall or FPU/SSE state check fails.
 */
int main(int argc, char **argv)
{
    if (run_clobber_child(argc, argv) == 0) {
        return 0;
    }

    bool sleep_ok = state_survives_sleep();
    printf("fputest: x87/SSE survives a blocking syscall: %s\n",
           sleep_ok ? "ok" : "FAILED");

    bool nested_ok = state_survives_nested_exec();
    printf("fputest: nested exec restores the caller state: %s\n",
           nested_ok ? "ok" : "FAILED");

    bool all_ok = sleep_ok && nested_ok;
    printf("fputest: %s\n", all_ok ? "PASS" : "FAIL");
    return all_ok ? 0 : 1;
}
