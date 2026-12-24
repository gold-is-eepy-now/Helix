# 31 — x86-64 floating-point state

**Status:** baseline x87/SSE2 context preservation implemented; tested under
QEMU/TCG. AVX/XSAVE and real-hardware validation are not implemented.

## Why the kernel saves this state

x86-64 floating-point instructions use architectural state separate from the
general-purpose registers in `thread_context_t`. If one process blocks and the
scheduler resumes another process without saving that state, the second process
can overwrite the first process's x87 stack, SSE registers, or control words.
When the first process resumes, it would continue with the wrong values.

The kernel therefore saves and restores the x87/MMX/SSE state at each actual
thread switch. Kernel C remains compiled with general-purpose registers only;
the `fxsave64` and `fxrstor64` instructions are issued explicitly by the
x86-64 architecture layer.

## CPU initialization and state format

`arch_fpu_init()` runs after the GDT is installed and before ring-3 programs
start. It checks CPUID leaf 1 for x87 FPU, FXSAVE, SSE, and SSE2 support. If any
required feature is absent, boot stops instead of running user binaries that
may fault on floating-point instructions.

Initialization sets these control bits:

- `CR0.MP` and `CR0.NE`, for the expected x87 wait and exception behavior.
- Clears `CR0.EM` and `CR0.TS`, so floating-point and FXSAVE instructions can
  execute without emulation or a task-switched exception.
- `CR4.OSFXSR` and `CR4.OSXMMEXCPT`, enabling OS use of FXSAVE-managed SSE state
  and SSE exception reporting.

The saved image is the Intel-defined 512-byte FXSAVE format, aligned to 16
bytes. It includes the x87 register stack and control/status, MMX state, MXCSR,
and XMM registers. A clean image captured at boot initializes new threads and
fresh nested process images.

Helix targets baseline x86-64 user code, where SSE2 is available. The current
image does not include AVX/YMM or later XSAVE-managed registers. User C builds
may use ordinary x87/SSE2 instructions; the kernel build still prohibits FPU
and SIMD code so scheduler helpers cannot accidentally change the state being
saved.

## Thread and process behavior

Each `thread_t` owns an aligned `arch_fpu_state_t`. The scheduler pairs the
FPU operation with all three switching paths:

1. Voluntary yield and blocking waits save the outgoing state and restore the
   next thread before assembly loads its integer context.
2. Timer preemption saves the interrupted kernel thread's state and restores
   the incoming thread before resuming its interrupt context.
3. A thread that has never run receives the clean state captured at boot.

Since 0.5.117 ring-3 processes run with interrupts enabled and can be switched out by the timer
(docs/28-processes.md, "Ring-3 preemption"), as well as at a blocking/yielding syscall or exit. The
interrupt handler is built without SSE, so the process's live x87/SSE registers are intact when
`thread_yield` saves them into its kernel thread's FPU image. `/bin/fputest` passes with preemption
on (full suite run), but it is not a test built to be interrupted mid-computation.

Synchronous `execve` is special: it runs the child on the caller's existing
kernel thread. The launcher copies the caller's live FPU image to an aligned
local save area, resets the hardware to the clean initial state for the child,
then restores the caller image when the child exits. This keeps nested programs
from inheriting or corrupting their caller's floating-point state.

## Regression coverage

`/bin/fputest` is built with normal baseline x86-64 floating-point support. It
uses inline assembly to keep an x87 value and an XMM0 pattern live across:

- A blocking timer syscall, which lets another ready thread run before the
  original process resumes.
- A nested `execve` that runs the same executable in a child mode and changes
  both register values before returning.

`tests/shell-test.py` checks both results and requires `fputest: PASS`. This is
QEMU/TCG coverage only; the MacBook 7,1, iMac 11,2, and other physical hardware
have not been tested.

## Remaining work

- Add AVX and other extended state only with CPUID/XSAVE feature validation,
  per-CPU enablement, and an appropriately sized/aligned save area.
- Add floating-point math routines and tests to the userspace C library.
- Enable ring-3 preemption only after interrupt entry/exit also preserves the
  interrupted user FPU image safely.
- Validate on physical Intel hardware before claiming support beyond QEMU.
