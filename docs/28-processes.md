# 28 - Concurrent ring-3 processes (M10)

Status: implemented, tested under QEMU/TCG only (`/bin/conctest` in `make test`).

## Model
Each process is a `proc_t` (address space, page list, brk, handle table, file table, env,
kernel stack). `usermode_spawn_async` builds one and runs it on a new kernel thread
(`proc_thread_main`). The globals the syscall code reads (`g_active`, `g_brk`, the handle and
file tables) always describe the running process; a thread switch hook (`proc_switch`) saves
them into the outgoing process and loads the incoming one's, switches the address space and
sets the TSS kernel stack. `execve` (synchronous) still runs the child on the caller's thread.

## Syscalls
- `SYS_SPAWN` (42): `path, argv, envp, inherit_handle, rights` -> pid or -1.
- `SYS_WAIT` (43): `pid` -> exit status; blocks, reaps; an unknown or already-waited pid fails.

## Capabilities
The inherited handle needs the DUPLICATE right and `rights` must be a non-empty subset of the
rights held (`handle_transfer`). The child finds it at `HELIX_INHERITED_HANDLE` (0x10001).
Negative control: removing both checks makes the conctest DUPLICATE and rights checks fail.

## First service: /bin/blksvc
A block service in ring 3 (`userspace/bin/blksvc.c`): its 16-sector disk lives only in its own
address space and clients reach it through one channel handle, so the protocol is the whole
interface. Channels carry one 64-bit word, so a 512-byte sector is 64 messages (slow, and a
reason to add shared memory). It is memory, not hardware: no real driver is isolated yet.
Negative control: a service that discards writes fails the read-back checks in `blksvctest`.

## Limits (honest list)
- Cooperative: ring 3 runs with interrupts masked, so a process that never blocks starves the rest.
- Async thread stacks (32 KiB) and `thread_t` are never reclaimed; unwaited zombies leak;
  at most 16 unwaited processes.
- Baseline x87/SSE2 state is saved per kernel thread with FXSAVE/FXRSTOR; AVX/XSAVE is not
  enabled, there is no `<math.h>` implementation yet, and this has only been tested in QEMU.
- No shared memory or process kill. Synchronous `execve` uses its caller's kernel thread and
  explicitly saves/resets/restores the caller's FPU image around the nested child.

See [docs/31-fpu-state.md](31-fpu-state.md) for the FPU/SSE state format, switch path, and
`/bin/fputest` coverage.
