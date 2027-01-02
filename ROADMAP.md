# Helix OS — Roadmap

This roadmap is deliberately incremental. Each milestone is small enough to
finish, boot, and document. **Do not start a milestone before its prerequisites
are complete, boot-tested, and documented.** A later milestone may be completed
early when it is independently useful, but that does not close unfinished work
in an earlier milestone. The kernel does not become more real by writing more
code faster; it becomes more real by always working.

Legend: ✅ done · 🚧 in progress · ⛔ not started

---

## M0 — Repository and toolchain ✅

- Project skeleton, build system, QEMU/UEFI test harness.
- Reproducible `make test` that proves a boot.

## M1 — Boot and console ✅

- UEFI boot via Limine on x86_64.
- Kernel entry in long mode.
- Serial console + framebuffer text console.
- Banner: `HELIX OS / Native Object Kernel / Boot successful.`
- Safe halt loop.

**Out of scope (intentionally):** networking, USB, GUI, filesystems, package
management.

## M2 — Interactive shell ✅

The kernel stops being a silent demo and becomes something you can drive by
typing.

- Input: serial (COM1) polling + PS/2 keyboard (scancode set 1, US layout).
- Line editor: printable chars, Backspace, Ctrl-C, Ctrl-L, Enter.
- Console gains an ANSI-on-serial, packed-RGB-on-framebuffer colour API, a
  visible cursor on the framebuffer, `clear`, `backspace`, `puts/putc/cursor`.
- Real time source: TSC calibrated against the PIT (channel 2, mode 0) so we
  have millisecond uptime without interrupts.
- Memory map from Limine: total / usable RAM and a row-by-row range table.
- CPU identification: vendor (CPUID 0) and brand (CPUID 0x80000002–4).
- Firmware detection (UEFI vs BIOS) via the Limine firmware-type request.
- Kernel-resident command table (`help`, `sysinfo` / `neofetch`, `cpu`, `mem`,
  `uptime`, `version`, `echo`, `calc`, `clear`, `halt`, `reboot`).
- `sysinfo` renders a Neofetch-style panel beside a small ASCII logo with
  coloured logo strands and labelled values.
- Automated test harness (`tests/shell-test.py`) connects over the serial
  Unix socket, types real commands and verifies real responses.

Adding a new "program" is two steps: write a function with the command
signature and add one row to `helix_commands` in `kernel/src/commands.c`.

**Out of scope (intentionally):** dynamic memory, interrupts, scheduling,
user space, ELF loading, real filesystems, command history / completion.

---

## M3 — Kernel runtime foundations and memory management ✅

The kernel becomes a real program that owns physical and virtual memory.

**Runtime foundations** (the scaffolding everything else uses):

- ✅ Panic machinery: `panic()` prints and halts instead of hanging silently.
- ✅ `kprintf`-style formatter (`%s %c %d %u %x %p`, `l`/`ll` modifiers).
- ✅ A freestanding string/memory library (`memcpy`, `memset`, `strlen`, ...).
- ✅ A consistent `[helix]` boot-log prefix.

**Physical memory:**

- ✅ A bitmap physical frame allocator over the Limine memory map, with
  single-frame and contiguous-run allocation, and statistics (`pmm` command).

**Kernel heap:**

- ✅ `kmalloc` / `kzalloc` / `kfree`: first-fit free list with splitting and
  coalescing, growing on demand by requesting contiguous frames from the PMM
  and accessing them through the Limine higher-half direct map.
- ✅ Self-test (`memtest` command) that allocates, pattern-checks and frees.

**M3 exit-gate implementation:**

- ✅ A dynamically sized frame bitmap based on the highest usable physical
  address; its backing frames are reserved and counted in allocator stats.
- ✅ A dedicated 32 KiB kernel stack with an unmapped guard page and NX
  mappings; deliberate reads and execution attempts fault and recover through
  the M4 page-fault handler.

**M3 exit gate (passed):** the PMM sizes its bitmap from the boot memory map
without silently truncating usable memory; allocator statistics account for
its backing storage. The dedicated stack has an unmapped guard page and NX
mapping. QEMU reports and recovers from deliberate boundary and execute
faults; all 38 shell checks pass.

**Sequencing note:** page tables were pulled forward into M4 and are complete.
M5 object and handle APIs were started early; work now continues at M6.

## M4 — Interrupts, exceptions, timers and paging ✅

- ✅ Our own page tables: `vmm_map` / `vmm_unmap` / `vmm_protect` / `vmm_get_mapping`,
  walking the four levels, allocating tables from the PMM, splitting 2 MiB
  huge pages, and flushing the TLB with `invlpg`.
- ✅ IDT with assembly stubs for the 32 CPU exceptions and 16 IRQs, a uniform
  interrupt frame, and readable exception reports (vector, name, error code,
  RIP/CS/RFLAGS, CR2 for page faults).
- ✅ PIC remap to vectors 32–47, plus mask/unmask/EOI helpers.
- ✅ PIT channel 0 at 100 Hz driving IRQ0, with a tick counter and derived
  uptime.
- ✅ Local-APIC routing so 8259 interrupts reach the CPU (LINT0 ExtINT, TPR 0).
- ✅ New commands: `vmtest`, `ticks`, `swint`, `pitcount`, `fault`.
- ✅ The boot and shell suite covers the M4 paging, timer, and exception paths;
  M3, M5 and initial M6 checks have since expanded it to 45 checks.

**Still to do:** APIC/IOAPIC timers; per-process address spaces (needs the
object manager).

## M5 — The object manager ✅

- ✅ The first real Helix concept: a global object table.
- ✅ Object types with reference counting.
- ✅ Rights-bearing handles with stale-handle rejection and rights-reducing
  duplication; the current kernel handle table is ready to move into processes.
- ✅ A native kernel API for create, lookup/open, close, and inspect.
- ✅ `objtest` self-test exercises multiple types, rights, duplication, invalid
  handles, and final-reference destruction; automated QEMU coverage added.
- ✅ Ownership and single-CPU synchronization assumptions documented; process-
  owned handle tables and concurrent synchronization remain sequenced with M7.

**M5 exit gate:** a kernel self-test creates and looks up multiple object types,
duplicates and closes handles, rejects invalid handles and rights, and proves
objects are destroyed exactly when their final reference is released. Document
handle ownership and the synchronization assumptions before introducing
concurrent callers in M7.

## M6 — Capabilities ✅

- ✅ Capability objects bind a target object to an explicit rights subset.
- ✅ Derivation only reduces rights; revoking a parent invalidates its subtree.
- ✅ Unified `capability_allows()` authority gate (live, unrevoked, rights and
  type check) behind `capability_resolve()`; creation rejects zero granted
  rights; derivation from a revoked parent fails.
- ✅ `captest` rejects rights enlargement, zero granted rights, derivation from
  a revoked parent, missing-handle resolution, revoke of an already-revoked
  capability, and insufficient derived rights; verifies subtree revocation.
- ✅ Capability transfer over channels (sequenced with M8; channels landed in
  M8, transfer semantics are the follow-on work).
- 🚧 Migrate privileged operations to require capabilities and establish
  least-privilege defaults as those operations are added.

**M6 exit gate:** passed. Self-tests prove rights cannot be enlarged by
derivation, revoked capabilities and descendants cannot resolve their targets,
and capability checks reject missing or insufficient capabilities. Channel
transfer is sequenced as the follow-on work after M8's rendezvous channels.

## M7 — Threads and scheduler ✅

- Kernel threads, then user threads. ✅ **Done (this milestone).**
- Context switching. ✅ **Done (this milestone).**
- A simple round-robin or priority scheduler. ✅ **Done (this milestone).**
- Per-CPU run queues. ⬜ planned.

The kernel now has two threads: the boot thread (owns the guarded NX kernel
stack) and a demo round-robin partner that yields in a loop. Context switches
restore the full register set, `rip`, `rsp`, and RFLAGS from a saved context
(`thread_context_t` + `thread_switch_to`/`thread_switch_load` in
`kernel/arch/x86_64/thread_switch.S`), so resuming is an `iretq`-equivalent operation.
Timer preemption rebuilds the interrupted thread's context from the interrupt
frame and hands the run queue to the next thread.

> **Correction (0.5.101).** Until 0.5.101 this did not actually happen for kernel
> threads. `thread_tick` compared the interrupted CS with a hard-coded `0x08`, but the
> kernel runs on Limine's GDT where the 64-bit code selector is `0x28`, so the test never
> matched and a running kernel thread was never preempted (it only switched when it
> yielded or blocked). The earlier "machine-tested" wording covered the cooperative paths.
> Fixed by reading CS at `thread_init`; `heaptest` now counts real timer switches
> (`thread_preempt_count()`) and fails if there are none. Turning preemption on exposed
> and fixed three races: unlocked heap and PMM, and a `klog` dump that chased its own
> head. Ring-3 processes are still not preempted (see docs/28-processes.md).

## M8 — IPC and channels ✅

- ✅ Channels as first-class objects.
- ✅ Synchronous message passing between kernel threads via rendezvous
  (park/notify) channels backed by the scheduler.
- ✅ Blocking receive and send with timeouts (`channel_recv_timeout`,
  `channel_send_timeout`, in 10 ms ticks), and wake-ups tied to the scheduler
  (`thread_block_until`, `thread_wake`, `thread_sleep_ms`). The timer tick wakes
  timed waiters; an idle CPU sleeps with `hlt` until the next interrupt.
- ✅ The scheduler only switches to READY threads. Before this change a yield
  could resume a thread parked inside a rendezvous.

**M8 exit gate:** passed, as checked by `tests/shell-test.py`. The boot line
`[thread] receiver got value=42 ok=1` (the rendezvous demo) and the `ipctest`
command (an empty receive times out, a timed-out send leaves nothing pending, a
sleeping sender wakes a parked receiver) are both checked. Not covered: a sender
and receiver timing out at the same instant.

**Ring-3 channel ABI (handle-based).** `SYS_CHANNEL_CREATE` (38), `SYS_CHANNEL_SEND`
and `SYS_CHANNEL_RECV` take a channel handle, not a raw pointer. Each process has its
own handle table (`kernel/src/uhandle.c`), saved and restored around nested `execve`
like the file-descriptor table. Send and receive check the handle's rights
(`OBJECT_RIGHT_WRITE` / `OBJECT_RIGHT_READ`), and a receive buffer must pass
`usermem_valid()`, so a kernel address is refused. Both calls take a timeout in
milliseconds (`HELIX_CHANNEL_WAIT_FOREVER` waits without one). The
`chantest` program (`userspace/bin/chantest.c`) runs these checks from ring 3, and
`tests/shell-test.py` checks its results in the userland shell.

Design choices made: each process has its own handle table; a process blocked in a
channel call idles the CPU rather than switching to kernel threads.

Tested under QEMU/TCG only (not KVM, not on hardware): creating a channel, a timed
receive that expires, a send with no receiver failing at once, a read-only handle
refused for send, a kernel address refused as a receive buffer, a handle not in the
table refused, and a closed handle refused.

Not tested: a sender and receiver timing out at the same instant. (The successful ring-3
rendezvous between two processes is now tested by `/bin/conctest`, added in M10.)

**Object ids are no longer capabilities.** `SYS_OBJECT_LOOKUP` (15), `SYS_HANDLE_CREATE`
(11) and `SYS_OBJECT_CREATE` (18) now return an error. Before this, a process could turn
any global object id into a handle with any rights, and could make the kernel allocate
objects of any size. `chantest` probes object ids 1 to 256 and checks that none can be
looked up or turned into a handle. Not tested on the unfixed kernel: that the probe fails
there. Object creation from user space is simply gone for now, so a native way to create
objects through handles is still to be designed.

## M9 — User space ✅

- ✅ System-call entry via `int $0x80` (DPL 3 gate), the native ABI.
- ✅ Ring-3 entry and exit: a TSS for ring-3 traps, a per-process address space,
  and a test program (`usermode`) that writes a line and exits with status 7.
- ✅ Console input syscall (`SYS_READ_INPUT`, fd 0): a ring-3 program polls the
  serial port and keyboard, with arrow keys decoded on both paths.
- ✅ ELF64 loader for static `ET_EXEC` x86_64 images: each `PT_LOAD` segment is
  mapped into a new address space with its own permissions (W, NX), bss zeroed.
- ✅ `init` (PID 1) runs at boot in ring 3, from an embedded ELF
  (`userspace/init.c`), and exits with status 0 before the shell starts.
- ✅ Process teardown: on exit a process's frames and page tables are freed.
  Repeated runs of the same ELF leave the allocated-frame count unchanged
  (checked in `tests/shell-test.py`).
- ✅ Console output from userland: `helix_write_fd` writes to the console
  through the temporary debug-write syscall.
- ✅ Userland file I/O on the ext4 root: `SYS_OPEN`, `SYS_CLOSE`, `SYS_LSEEK`,
  and real `SYS_READ`/`SYS_WRITE` through a per-process descriptor table (16
  entries, console on 0–2). User pointers are checked against the page tables
  before the kernel touches them (`usermem.c`). Checked in `tests/shell-test.py`
  by `write`, `cat` and a missing-path open in the userland shell.
- ✅ Real `brk`: a per-process heap at `0x10000000`, up to 2 MiB, mapped zeroed as
  it grows and freed at exit. `libhelix` has `helix_malloc`/`helix_free_mem` on
  top of it. Checked by the `heap` command and by a frame-count test.
- ✅ `execve(path, argv)` runs a program from the root as a child and waits for
  it (no fork: the caller resumes with the child's exit status). Nesting is
  capped at 8. The caller's address space, pages, heap, descriptors and kernel
  stack pointer are saved and restored around the child.
- ✅ `argc`/`argv` on the stack at entry; `libhelix`'s `_start` passes them to
  `main`.
- ✅ `/bin` is installed on the root at boot from programs embedded in the
  kernel: `/bin/init`, `/bin/sh`, `/bin/args` (`kernel/src/userbin.c`).
- ✅ `/bin/init` (PID 1) is started by the kernel after USB, starts `/bin/sh`
  and waits for it. The first prompt at boot is the userland shell; `exit`
  returns to the kernel shell.
- ✅ The userland shell runs `/bin/<word>` for any command it has no built-in
  for, with the rest of the line as argv.
- ✅ A C runtime for ring-3 programs: `libhelix` (syscalls, `_start` with argv,
  `helix_spawn`, brk-backed malloc) under a libc subset in `userspace/libc` with
  headers in `userspace/include`: `string.h`, `stdlib.h` (malloc/calloc/realloc/
  free, exit, strtol), `stdio.h` (printf family, puts/fputs/fgets, fopen/fclose
  over files, unbuffered), `unistd.h`/`fcntl.h` (read/write/open/close/lseek),
  `errno.h`. `/bin/args` uses `printf`. No fork.
- ✅ Environment: the kernel passes `envp` on the initial stack after argv;
  `getenv`, `setenv`, `unsetenv`; kernel-shell `export`/`unset`; `/bin/env`
  prints the environment. Default `PATH=/bin` and `HOME=/`. Machine-tested
  (`tests/shell-test.py`).
- ✅ Timer-based sleep and an uptime clock: `SYS_SLEEP_MS` (39) parks the caller on
  the scheduler's deadline (capped at 60 s) instead of spinning; `SYS_UPTIME_MS`
  (40) returns ms since boot in 10 ms steps. `sleep()` in libc now uses the
  syscall. Tested by `/bin/libctest` in the userland shell, which also checks
  that the uptime clock advances by the full wait.
- ✅ C library checks from ring 3 (`/bin/libctest`): `strdup`, `strndup`,
  `strstr` (found, missing, empty needle), and `fopen`/`fseek`/`ftell`/`fgetc`
  on a file on the root. These were already implemented; this is their first
  machine test.

- ✅ `setjmp`/`longjmp` (x86-64 assembly; saves rbx, rbp, r12-r15, rsp and the return
  address), and `mktime` (UTC, normalises out-of-range fields). Tested in
  `/bin/libctest`; the `mktime` expected value was computed independently with Python.

`strtol` and `strtoul` clamp on overflow and set `ERANGE`, reject a bad base with
`EINVAL`, and follow C for base 0 (`0x` hex, leading `0` octal). `time.h` has `time()`
(`SYS_TIME`, 41: the CMOS clock plus uptime), UTC `gmtime`, and `mktime`, checked
against fixed dates including a leap day and a time before 1970. The wall-clock read
was only seen working under QEMU's emulated clock, not on real hardware. `qsort` is a
heapsort: in place, no allocation, NOT stable.

**M9 exit gate:** passed for the single-process model, checked by `tests/shell-test.py`
under QEMU/TCG. The earlier gate said only "a complete C library", which cannot be
checked, so it is restated here as criteria. All hold:

1. A ring-3 program starts from the userland shell with argv and envp, runs, and exits
   with a status, and its frames and page tables are freed (frame count unchanged).
2. It can use files on the root, a brk heap, the console, a timer-based sleep, and the
   wall clock and uptime clock.
3. The C library subset (string, stdlib, stdio on files, ctype, time/UTC, setjmp, errno)
   passes `/bin/libctest` in ring 3.
4. User pointers are validated, and a process cannot forge a handle (`chantest`).

Deferred on purpose, not done:
- **`<math.h>` and extended FPU state.** Baseline x87/SSE2 is enabled for
  userspace and saved per kernel thread with FXSAVE/FXRSTOR; `/bin/fputest`
  checks blocking-syscall and nested-exec preservation under QEMU. AVX/XSAVE,
  a math library, and real-hardware validation remain outstanding.
- **Concurrent ring-3 processes.** Moved to M10 and done there (see M10, docs/28-processes.md).
- **`fork`.** A design choice: Helix starts programs with spawn, not fork.
- Time zones (`localtime`, `strftime`), `clock_gettime`, and stdio buffering
  (`setvbuf`, `freopen`).

## M10 — Driver framework and isolated drivers 🚧

- ✅ Native driver interface and driver registration (`driver_t`, `driver_register`).
- ✅ Block-device objects. The ramdisk and the kernel-resident virtio-blk
  driver are registered through the in-kernel driver path.
- ✅ Apple T2 BCE mailbox driver (PCI `106b:1801`), firmware protocol
  handshake, device-object control capability and `t2info` command. SEP key
  services and physical T2 validation remain outstanding
  (see [docs/09-apple-t2.md](docs/09-apple-t2.md)).
- ✅ Concurrent ring-3 processes: `SYS_SPAWN` (42), `SYS_WAIT` (43),
  inherited handles with rights-subset and DUPLICATE checks, and
  `/bin/conctest`. Ring-3 processes receive timer-driven preemption since
  0.5.117. Baseline x87/SSE2 state is preserved per kernel thread; AVX/XSAVE
  is not enabled. Thread stacks are reaped/recycled. The async-process table
  is limited to 16 records; when full, spawn may reclaim the oldest finished,
  unclaimed process record and lose its exit status. QEMU/TCG only. See
  [docs/28-processes.md](docs/28-processes.md) and
  [docs/31-fpu-state.md](docs/31-fpu-state.md).
- 🚧 Ring-3 service and driver experiments:
  - `/bin/blksvc` owns a 16-sector RAM disk in its own address space and
    serves clients over a channel. It demonstrates the service shape, not
    hardware access.
  - Interrupt delivery to ring 3 (0.5.122): `OBJECT_TYPE_IRQ`, `SYS_IRQ_WAIT` (48),
    `SYS_IRQ_ACK` (49); `vblkdrv` completes requests by interrupt. 8259 only,
    QEMU/TCG only ([docs/38-irq-delivery.md](docs/38-irq-delivery.md)).
  - Port I/O for ring 3 (0.5.123): `OBJECT_TYPE_IOPORT`, `SYS_IOPORT_IN` (50),
    `SYS_IOPORT_OUT` (51); tested on the CMOS ports only, QEMU/TCG
    ([docs/39-port-io.md](docs/39-port-io.md)).
  - Block service in ring 3 (0.5.124): `vblkdrv` serves sector reads and writes of the
    second virtio disk over a channel, with the kernel shell as client; not a registry,
    no automatic restart ([docs/40-block-service.md](docs/40-block-service.md)).
  - Run-time handle transfer (0.5.125): `SYS_CHANNEL_SEND_HANDLE` (52) and
    `SYS_CHANNEL_RECV_HANDLE` (53); rights can only narrow; tested between two ring-3
    processes ([docs/41-handle-transfer.md](docs/41-handle-transfer.md)).
  - Service registry (0.5.127): `SYS_SERVICE_REGISTER/LOOKUP/UNREGISTER` (54-56), eight
    names, rights ceiling per name; `/bin/svctest` finds a channel by name from a child that
    holds no handle to it. 0.5.128 added `AUTH_SVCREG`/`AUTH_SVCUSE` and release of a spawn-started
    process's names when it exits ([docs/43-service-registry.md](docs/43-service-registry.md)).
  - Supervisor (0.5.132): `rsvc supervise` restarts a crashed block driver by itself within a per-call
    budget and gives up when it is spent; frames, objects and names return to the start. A hung driver
    is detected (name still registered) but cannot be stopped: no kill call, untested
    ([docs/45-supervisor.md](docs/45-supervisor.md)).
  - Block service by name (0.5.131): `/bin/vblkdrv` registers its channel as `blk0` and the `rsvc`
    client looks it up instead of using the channel it made; the name is withdrawn on a clean quit and
    dropped by the kernel after a crash (checked, with a negative control). The client is still the
    kernel shell; no supervisor or automatic restart ([docs/40-block-service.md](docs/40-block-service.md)).
  - Language policy (owner, 2026-12-30): C stays foundational (boot, architecture code, interrupts,
    existing memory management and hardware support); Rust is for new drivers, networking,
    filesystems, kernel services, memory-sensitive components and userland, and for anything not
    needed to boot. Groundwork still missing is listed in [docs/44-rust.md](docs/44-rust.md).
  - Rust groundwork (0.5.130): `alloc` over the kernel heap with fallible-only APIs, a single
    bindings module, `IrqLock<T>` and `kprint!`, 30 self-test checks with a negative control.
    No Rust driver or userland target yet ([docs/44-rust.md](docs/44-rust.md)).
  - Rust pilot (0.5.129): a `no_std` Rust library is linked into the x86_64 kernel and owns the
    service-name rule; `rust` shell command and a negative control show it is in the path. One
    function, generated code, QEMU/TCG only ([docs/44-rust.md](docs/44-rust.md)).
  - Crash recovery for the block service (0.5.126): `rsvc recover` kills the driver on
    purpose, the client times out, the kernel stops the device's bus mastering and takes
    the DMA frames back, and a fresh driver serves again. The kernel shell does the
    restarting by hand; there is no supervisor and no registry. QEMU/TCG only
    ([docs/42-crash-recovery.md](docs/42-crash-recovery.md)).
  - `/bin/vblkdrv` is a one-shot ring-3 virtio-blk test driver. The kernel
    grants register and DMA-region handles; the process negotiates the device,
    submits polled I/O and exits after the test. The host-side disk check
    verifies that the I/O crossed the guest boundary
    ([docs/30-ring3-driver.md](docs/30-ring3-driver.md)).
  - Neither is a persistent service that registers a device and serves other
    clients. There is no IOMMU, so
    device DMA is not isolated from arbitrary physical memory.
- ✅ Kernel-resident virtio-blk driver on the virtio 1.0 transport. It registers
  `vblk1`; the `fat` command reads FAT32 from it and `vblk selftest`
  writes, verifies and restores sectors. Polled, one device, QEMU/TCG-tested.
- ✅ Shared memory: `SYS_SHM_CREATE` creates a device-region-backed region
  that can be mapped by multiple processes and inherited at spawn. Lifetime
  follows handles and mappings. QEMU/TCG-tested. It is not yet used by
  `blksvc`, and handles cannot be transferred over an established channel
  ([docs/33-shared-memory.md](docs/33-shared-memory.md)).
- 🚧 Device-region capabilities: `OBJECT_TYPE_DEVICE_REGION`,
  `SYS_DEVICE_MAP` (44) and `SYS_DEVICE_INFO` (45) allow a process to map a
  kernel-granted MMIO or DMA region subject to READ/WRITE/INSPECT rights.
  Ring 3 cannot create a region or name an arbitrary physical address.
  Remaining gaps include a general DMA request API, IOMMU protection,
  a complete
  device-control capability policy
  ([docs/29-device-capabilities.md](docs/29-device-capabilities.md)).
- 🚧 The adapters in `runtime/optional_drivers/` are stubs, not working
  upstream Linux drivers.

**M10 exit gate:** not passed. Ring-3 process execution, shared memory,
device-region mapping and a one-shot ring-3 virtio-blk test exist. The missing
pieces are a persistent isolated driver-service lifecycle, runtime handle
transfer, port I/O, DMA isolation and a complete device authority
model.

## M11 — Storage and filesystems 🚧

- ✅ Block-device objects.
- 🚧 A native object filesystem: a small in-memory boot filesystem, not a full design.
- ✅ ext4 read/write driver with extents, 64-bit group descriptors, filetype, flex_bg, extra_isize.
- ✅ ext4 mount from ramdisk block device as root filesystem.
- ✅ UNIX-like shell commands: cd, pwd, ls, cat, mkdir, rmdir, touch, rm, cp, mv, df, uname, whoami, chmod, chown, find.
- 🚧 FAT32 stage 1: read-only driver (`kernel/src/fat32.c`, `fat` command, docs/21-fat32.md). Long names, subdirectories, cluster chains; checked against mkfs.fat/mtools images on the host and on a second QEMU disk. No writes, no partition tables, not mounted into the file tree.
- 🚧 Installer script: `tools/install.sh` exists; its population of /etc, /var and /home was not re-verified in this audit.

- 🚧 AHCI (SATA) stage 1: read-only disk access, QEMU-tested only (`disk` command, docs/20-ahci.md). Writes and hardware tests are still to do.

**M11 exit gate:** partly passed. ext4 read/write and root mount work. FAT32 reads work
(whole-device, read-only). AHCI reads work under QEMU only.

## M12 — Networking and graphics 🚧

- 🚧 Network-interface objects and a partial native network stack:
  e1000, Ethernet, ARP, IPv4, ICMP, UDP, DNS, DHCP, TCP client and listener,
  and TCP loss recovery/congestion control. The TCP implementation has no
  SACK, window scaling or TIME_WAIT, and ring-3 sockets are client-only. The HTTP/1.1 client supports
  plain HTTP only; the desktop Browser renders text, numbered links and basic
  BMP/PPM images. Network and browser paths are QEMU-tested; physical NIC
  support is not claimed. See [docs/10-network.md](docs/10-network.md).
- 🚧 TLS 1.3 cryptographic and client-handshake code exists, including
  ChaCha20-Poly1305, X25519, SHA-256 and HKDF. It is not integrated with
  `net_http.c`; certificate-chain and CertificateVerify validation are not
  implemented. HTTPS is not supported.
- 🚧 Display-surface objects and a virtio-GPU 2D presentation path exist:
  resource creation, backing attachment, scanout, transfer and flush. The
  framebuffer falls back to GOP when the virtio-GPU path is unavailable.
- 🚧 A desktop compositor is implemented and used by the desktop when the
  framebuffer format and memory requirements allow it. It uses off-screen
  layers, alpha blending, soft shadows, a back buffer and damage tracking.
  Without compositor support the desktop falls back to direct framebuffer
  drawing. This is QEMU-tested; it is not a general-purpose GPU stack.
  See [docs/12-graphics.md](docs/12-graphics.md).
- 🚧 Desktop applications include My Computer, Network, Settings, Terminal,
  Text Editor, Browser and About. The desktop has multiple themes, wallpapers,
  window controls, taskbar, Start menu, file browsing and basic text editing.
  The desktop Browser supports plain HTTP, text display, numbered links and
  BMP/PPM images; it is not a modern browser engine. QEMU-tested only.
- 🚧 My Computer provides basic browsing and file operations over the ext4
  root. Network exposes ping and name lookup. The Terminal runs kernel-shell
  commands and can execute native ring-3 programs. The Text Editor edits files
  in the root filesystem.
- ✅ Kernel event log (`log` command): a 512-event ring of scheduler, syscall,
  process, shell, input and exception events, printed automatically on a CPU
  exception. Machine-tested (`tests/shell-test.py`).
- ✅ Input-device objects.

**Helix Web (planned, 2026-12-31):** the audit and architecture proposal for a native HTTPS
browser are in [docs/46-helix-web.md](docs/46-helix-web.md). Nothing in it is built; the first
step is a sockets API for ring 3 (its M1). First slice in 0.5.133: client TCP sockets behind one
system call (57) with multi-socket poll, 16 connections; send still blocks, no ring-3 listen
([docs/47-sockets.md](docs/47-sockets.md)).

**M12 exit gate:** not passed. The native network stack still lacks a complete sockets
API and several protocol features; HTTPS is not integrated; graphics and
desktop functionality remain QEMU-focused and incomplete.

---

## M13 — USB host and HID input 🚧

- ✅ PCI bus scan for USB host controllers (UHCI, with EHCI companion routing).
- ✅ Root ports, with hubs on root ports and devices behind hubs.
- ✅ HID boot-protocol keyboard and mouse, decoded to the same events as PS/2.
- ✅ `usb` shell command and a QEMU test that proves input from a hub-attached keyboard.
- 🚧 Verification on real hardware (2010 iMac 11,2). The iMac may have EHCI only (no UHCI companions), which would need an EHCI driver with split transactions: docs/35-input-usb-audit.md.
- ✅ Input subsystem: input devices as objects, bounded queues, one common consumer path for PS/2 and USB (docs/34). QEMU- and unit-tested only.
- ⛔ EHCI driver, xHCI driver (rings, enumeration, transfers), USB hot-plug, AppleSPI keyboard protocol, GPIO and AML for the Air.
- ✅ Sign-in screen USB status line (controllers, devices, keyboard and mouse report counts).
- ✅ USB mass storage, read-only: UHCI bulk transfers, Bulk-Only Transport and SCSI READ(10) (`usb_storage.c`, docs/22-usb-storage.md). QEMU-tested only, on a root port and behind a hub.
- ⛔ Hot-plug, hub status-change interrupts, mouse wheel, USB storage writes, EHCI/xHCI data paths.

---

## Compatibility track (much later)

These sit **above** the kernel and translate Unix behaviour into Helix's native
object system. They are not allowed to distort the native design.

- **ELF loader** for Linux/BSD binaries (distinct from the native loader in M9).
- **POSIX layer**: file descriptors, `fork`/`exec`, signals, mapped onto
  handles, objects and channels.
- **Linux runtime**: a Linux syscall translation layer.
- **BSD runtime**: a BSD syscall translation layer.
- **Mac/Darwin compatibility experiment** (`mac-darwin-compat`): Mach-O parsing, selected Darwin/Mach syscall translation scaffolding, a Mac-like filesystem model, plist/bundle parsing and small CLI/GUI examples. Arbitrary macOS binary loading, linking, framework compatibility and third-party application execution are not demonstrated.
- **DoneJS runtime experiment** (`donejs-compat`): a freestanding C11 AST-based JavaScript interpreter with language/runtime feature work and hosted tests. Full ECMAScript/Node/DoneJS compatibility and end-to-end execution of real DoneJS applications on Helix are not demonstrated.

---

## Non-goals (for now)

- Linux or BSD driver compatibility. A clean native driver interface comes
  first.
- SMP on every milestone. Get one CPU rock-solid before adding more.
- Being fast. Be correct, then be fast.
- Security-hardening details before there is anything to secure.

## Doom experiment

| DoomGeneric source imported (GPL-2.0-or-later)                  | ✅ upstream revision pinned              |
| Optional IWAD passed as Limine module                           | ✅ `DOOM_WAD=/path/to/doom1.wad`          |
| Helix framebuffer + keyboard event primitives                   | ✅ groundwork                            |
| Doom runtime, WAD reader, input/timing glue                     | ⛔ in progress                            |
| Launch Doom from Helix shell and play under QEMU                | ⛔ not yet working                        |

## Audio

- Native Intel HDA playback supports a direct output pin to DAC route and
  48 kHz signed 16-bit stereo PCM. `audiotest` plays a short tone.
- `make audio-test` verifies repeated playback through QEMU's WAV backend
  and rejection when no controller is present. See
  [the HDA notes](docs/36-hda-audio.md).
- General codec routing, userspace playback, mixing, capture and physical
  MacBook 7,1 and iMac 11,2 validation remain open.

## Idea, not started: a real HTML/CSS engine for the Browser window

Candidates considered 2026-12-28 (licences from memory, verify before use): NetSurf's parsing
libraries (libhubbub, libcss, libdom, libparserutils; believed MIT, small C, fixed-point) under the
existing Browser window. Not chosen: GNOME Web/Epiphany (GPL-3.0-or-later, needs WebKitGTK, GTK4 and
glibc), Ladybird (C++23, needs threads, sockets, TLS, floating point), Servo (Rust, GPU path), the
NetSurf browser itself (GPL-2.0). Prerequisites: a fuller libc, a sockets API and HTTPS/TLS (M12).
