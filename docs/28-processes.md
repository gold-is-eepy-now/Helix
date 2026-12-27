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

## Current limits

- Ring-3 processes have timer-driven preemption since 0.5.117. The scheduler is
  single-CPU and round-robin, with no priorities or SMP support.
- Kernel execution on behalf of a process (including system-call handling) is
  not generally preempted. The built-in usermode test program is also outside
  the asynchronous process model.
- Thread stacks and thread records are reaped and recycled by `thread_reap()`;
  the virtual stack address range is not reused. Async process records are
  limited to 16. When the table is full, spawn can reclaim the oldest finished
  process that nobody has waited for; that process's exit status is lost.
- Shared memory is implemented through `SYS_SHM_CREATE` and device-region
  mappings; see [docs/33-shared-memory.md](33-shared-memory.md). Handles can
  be inherited at spawn, but cannot be transferred over an established channel.
- There is no process-kill syscall, parent/child process tree, process groups
  or signal model.
- Baseline x87/SSE2 state is saved per kernel thread with FXSAVE/FXRSTOR.
  AVX/XSAVE is not enabled. The process/FPU tests are QEMU/TCG-tested, not
  validated on physical hardware.

See [docs/31-fpu-state.md](31-fpu-state.md) for the FPU/SSE state format, switch path, and
`/bin/fputest` coverage.

## Kernel locking and preemption (0.5.101)

Helix is single-CPU. Kernel threads are now really preempted by the 100 Hz timer (before 0.5.101
the check that allows a switch compared CS against the wrong selector and never passed; see the
correction in ROADMAP.md M7). The only lock is "mask interrupts for a short section"
(`kernel/src/irqlock.h`); nesting is safe, it is not an SMP lock, and nothing may block or yield
inside one.

| Shared state | Protection | Test |
| --- | --- | --- |
| Kernel heap (`heap.c`) | `kmalloc`/`kfree` mask interrupts; `kfree` only coalesces physically adjacent blocks | `heaptest` |
| Physical frame allocator (`pmm.c`) | alloc/free mask interrupts | `heaptest` (heap grows through it) |
| Event ring (`klog.c`) | slot claim masks interrupts; `klog_dump` fixes its window once | `log` check in the suite |
| Object list, reference counts (`object.c`) | create/lookup/retain/release mask interrupts; the destroy callback runs unmasked | `objstress` |
| Handle tables (`object.c`) | create/get/duplicate/transfer/close/inspect mask interrupts per call; the final release runs unmasked | `objstress` |
| Async process list (`usermode.c`) | spawn and wait mask interrupts around list edits | `/bin/conctest` (no dedicated race test) |
| Run queue, channels, input queues | `thread_critical_enter/exit` (already) | `ipctest`, `input selftest` |

ext4 has been serialised since 0.5.118 and the network stack since 0.5.119 (next two sections). Still-open
concurrency audit items: the kernel-shell and desktop UI state, and anything else not listed in the table.
Kernel thread stacks have guard pages since 0.5.120. The process's address space and per-process tables
are switched by `proc_switch`; user code can be preempted while running, but
syscall handling runs with interrupts masked, so the process-global syscall
state is not switched halfway through a syscall. The scheduler is single-CPU.
Zombie records are not reclaimed immediately on exit: when the async-process
table fills, spawn reclaims the oldest finished, unclaimed record. There is no
parent tracking, and the reclaimed process's exit status is lost. `objstress` result with `-DOBJECT_RACE_PROBE` (reference-count update widened): without the
masks it fails on handle slots, the reference count and destruction (515 preemptions); with them it
passes (719 preemptions), all under QEMU/TCG.

### ext4 locking (0.5.118)

ext4 shares state no single call protects: the static sector buffer in `dev_io`, the cached
superblock, group descriptors and inode in `ext4_fs_t`, and read-modify-write sequences on bitmaps.
Every public `ext4_*` entry point now runs its `_locked` body with `thread_preempt_disable()` /
`thread_preempt_enable()` around it (a nesting counter, so `ext4_readdir` callbacks that call back
into ext4 are fine). Nothing in ext4 blocks, so one operation finishes before another thread's
begins. Interrupts stay on; the cost is that other threads wait for a whole operation. It depends on
the block device being polled: a device driver that parks the thread inside a read would break the
assumption.

`ext4stress` (kernel shell, in the suite) runs three threads that each create, write (at an odd
offset), read back, check and unlink a file 1500 times while the timer preempts them, then checks the
free block and inode counts. A build with `-DEXT4_RACE_PROBE` widens the window in `dev_io`: with the
lock it passes (17 preemptions in the run measured), with `ext4_lock`/`ext4_unlock` made empty it
fails (bad data and free counts that do not return). QEMU/TCG only.

The stress test also found two older ext4 bugs, fixed in the same change, neither related to
concurrency (one thread reproduces them): deleting the first entry of a directory block left an unused
slot that `dir_walk` never offered to `dir_add_entry`, so each create after such a delete grew the
directory by a block and the space was never returned (4 blocks lost per create/delete cycle); and
an unused slot could keep the old name and length of the entry deleted there, so a later create
of that name was refused as "already exists".

### Thread stack guard pages (0.5.120)

Kernel thread stacks (2 pages, from a bump pointer) used to be packed back to back, so a thread
that overflowed its stack wrote silently into the top of the neighbouring stack. Each stack now has
an unmapped guard page below it (`stack_alloc` in `thread.c`; the virtual range is never reused, so
the hole stays). A thread that runs off its stack hits the guard, but the CPU then cannot push the
page-fault frame either and raises a double fault; on the same stack that would triple-fault and
reset QEMU with nothing printed. The double fault now runs on its own 16 KiB stack (IST1 in the TSS,
`gdt.c`; vector 8's gate in `idt.c`) and goes through the normal exception report.

`guardtest` (in the suite) checks that the page under a fresh stack is unmapped, that two stacks
are a stack plus a guard apart, and that touching the guard faults. The overflow itself is checked by
hand, not by the suite: a scratch build with a thread recursing until it fell off its stack ended in
"exception 8" (double fault) with the event log dumped, rather than a silent reset. (That run showed
the start of the report; I did not read the register dump to the end.) Not guarded: the boot stack
already had its own guard (`stacktest`); the process kernel stacks of async processes are
thread stacks and are covered; stack sizes are unchanged (8 KiB, so deep call chains are still
unlikely to fit and there is still no overflow check beyond the guard).

### Network locking (0.5.119)

The network stack shares the e1000 transmit and receive rings (`g_tx_tail`, `g_rx_next`, the frame
buffers), the ARP cache, the TCP connection and listener tables, the UDP slots and static segment
buffers. Every public entry point (`net_tcp_*`, `net_udp_*`, `net_ping`, `net_dns_resolve`,
`net_dhcp_configure`, `net_http_get`, `net_arp_*`, `net_poll`, `net_set_config`) takes one lock,
`net_lock()` in `kernel/src/net_lock.c`, through a generated `_locked` wrapper (the same layout as
ext4). Input handlers are only reached from `net_poll`, so they run under it.

Unlike ext4 this is not a preempt-off section, because network calls wait for replies by polling for
hundreds of milliseconds. The lock records its owner: the owner stays preemptible, the same thread
can take the lock again (an echo reply is sent from inside `net_poll`), and any other thread that
finds it taken calls `thread_yield()` until it is free. It must not be taken from an interrupt
handler, and it assumes the owner keeps running; a thread that vanished while holding it would hang
the network.

`netstress` (in the suite, needs the QEMU user network): two threads ping the gateway 60 times each,
one polls the receive ring, one takes the lock for 60 ms so the others must queue, one makes TCP
connects to a closed port (each must fail) and one does DNS lookups of a missing name (each must come
back "not found"). Build with
`-DNET_RACE_PROBE` (via `KERNEL_EXTRA_CFLAGS`) and the e1000 transmit path holds a half-built
descriptor open across a timer tick: with the lock all 12 pings in that run were answered, with the
lock disabled one run lost 4 of 12 and a later one answered none (it varies run to run) and the UDP lookups failed too (the TCP failure-path check did not
catch anything without the lock). Default build: 120 of 120 answered. The TCP and UDP checks only
cover failure paths (no server for a success path), so they are weaker than the ping check. QEMU/TCG
only.

### Ring-3 preemption (0.5.117)

Processes started by `execve` or `SYS_SPAWN` now enter ring 3 with interrupts enabled (RFLAGS
`0x202`, passed to `usermode_run`). When the 100 Hz timer interrupts ring 3 and the thread has used
its quantum, `thread_tick` calls `thread_yield()` from inside the interrupt handler. That is an
ordinary kernel call chain on the thread's own kernel stack, which already holds the user context
the CPU pushed, so another thread simply runs; when this one is scheduled again the handler
returns and `iretq` resumes the process. `proc_switch` saves and loads the address space and
per-process tables as it already did for blocking system calls. The PIC EOI is sent before
`thread_tick`, so a switch inside it does not stop the timer.

What stays unpreemptible: system calls (interrupt gates, so kernel code on a process's behalf runs
with interrupts masked), and the built-in `usermode` test program (no process record, still `0x002`).
The check is `preempttest`: `/bin/preempttest` starts a spinner that never blocks and checks that its
own 50 ms sleep takes under 300 ms. With the flag forced back to `0x002` the test does not pass (the
run produced no result line and was killed by the harness timeout after 120 s, a hang rather than a
clean FAIL). QEMU/TCG only; the quantum is `THREAD_QUANTUM_TICKS`, there are no priorities.

### Zombie reclaim (0.5.106)

Async processes are kept in a table of 16 until someone calls wait. Helix has no parent links, so
a process nobody waits for used to stay there, finished, forever: after 16 unwaited spawns every
further spawn failed until reboot. Now, when the table is full, spawn reclaims the oldest finished
process that no wait has claimed (`async_reap_zombie`). **Its exit status is lost** (a later wait on
that pid returns -1). `usermode_wait` claims its process atomically, so the reaper cannot free a
record a waiter is using, and a second wait on the same pid now fails. Tested by `zombietest`; a
scratch build with the reaper disabled fails it. This does not add parent tracking, process groups
or SIGCHLD-style notification. QEMU/TCG only.

### Authority mask (0.5.105)

Ring-3 processes carry a pledge-style authority mask; see docs/37-syscall-audit.md.

### Ring-3 faults (0.5.104)

Before 0.5.104 every CPU exception was a kernel panic, including one raised by a ring-3 process: a
user program that wrote through a NULL pointer stopped the whole machine. `isr_handler` now checks
the RPL in the pushed CS: an exception from ring 3 while a process is running calls
`usermode_fault`, which logs one line (`[proc] killed by CPU exception N at rip=... cr2=...`) and
takes the ordinary exit path with status `USERMODE_FAULT_STATUS_BASE (0x1000) + vector`. That path
unwinds to `launch()`/`proc_finish`, which frees the address space, pages and handles. A ring-0
exception, or one with no process running, still panics (it is a kernel bug).

`faulttest` (`/bin/faultprog`) checks page faults (NULL, kernel address, stack overflow), #UD, #GP
(privileged instruction, port I/O) and #DE, each next to a healthy neighbour: the right status, the
right fault address, the neighbour finishing normally, a new process running afterwards, and no
growth in frames, heap or objects (2156 frames before and after). Not covered by
this fault test: long-running CPU-bound scheduling (covered separately by
`/bin/preempttest`), double faults, faults inside a system call on the
process's behalf, and machine checks.

Turning on kernel preemption exposed a worse bug, fixed in the same change. The loader
(`proc_build`, the setup half of `launch`, `usermode_run_test`) switches into the new process's
address space on whatever thread called it. `proc_switch` gives a kernel thread (no process) the
kernel's address space whenever it is switched back in, so a timer tick during the load left the
rest of it running on the wrong address space: the new process came out with pages missing (it died
fetching its first instruction) and user pages were written into the kernel's own page tables.
`thread_preempt_disable/enable` (a counter; the timer still counts time and wakes sleepers but does
not switch) now brackets those sections. Evidence under QEMU/TCG: a normal build hit it only now
and then, so `-DPROC_RACE_PROBE` makes the loader spin for several ticks inside the window. With the
probe and without the guard every spawned process dies at its entry point and `faulttest` fails;
with the guard it passes. Turning the ring-3 handling off (scratch build) makes the first crash a
kernel panic.

### Thread lifecycle (0.5.102)

A thread cannot free the stack it runs on, so ending a thread only marks it DONE and parks it
(`thread_finish_current`; `thread_exit_current` is now the same call. It used to unlink and free the
running thread and then return on that freed thread's stack). `thread_reap`, called by every
`thread_create`, unlinks DONE threads that are not running. A reaped thread keeps its mapped stack
in a pool of up to 16 and is reused for the next thread with the same stack size; beyond that the
stack frames go back to the frame allocator and the struct to the heap. The virtual range of a
freed stack is not reused. `threadtest` checks reuse, frame return, run-queue cleanup and both exit
paths; with reaping disabled 7 of its 9 checks fail.

`thread_create_for(entry, stack, user_data)` sets the process pointer before the thread is visible:
`spawn_async` used to set it afterwards, so a timer tick in that gap could start the child with no
process. Still open: a process that faults in ring 3 is handled by the exception path, not audited
here. Async-process kernel stacks are recycled through the thread reaper.
Finished process records that nobody waits for can remain until the
async-process table fills; a later spawn then reclaims the oldest finished,
unclaimed record (see "Zombie reclaim" above).

`heaptest` runs three kernel threads that allocate, fill, verify and free random-size blocks for a
few seconds and checks: real preemptions happened, no block was handed to two threads, and the
heap's links and byte accounting are intact (`heap_check()`). The race window in `kmalloc` is a few
instructions, too small to hit reliably at 100 Hz, so the test alone does not prove the lock is
needed. Building with `KERNEL_EXTRA_CFLAGS=-DHEAP_RACE_PROBE` makes `kmalloc` spin between choosing
and claiming a block. Result on that build under QEMU/TCG: without the lock the workers never
finish (the heap list is corrupted; 2997 preemptions); with the lock it passes (1359 preemptions).
