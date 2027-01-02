# CLAUDE.md — guidance for AI agents working on Helix OS

This file is for any AI assistant (Claude or otherwise) contributing to Helix.
Read it fully before making changes.

## What Helix is

A from-scratch x86_64 operating system. Its **native** architecture is built on
object handles, capability-based security, message passing, and isolated driver
services. It is **not** Unix internally. Linux/BSD compatibility is a future
runtime layer, never the foundation.

## The one rule that matters

**Never pretend something works.** If you did not build it and boot it, do not
say it works. If a command failed, show the real output. If a subsystem is a
stub, say it is a stub. Honesty about state is more important than looking
productive.

## MelDev branch exception

The `MelDev` branch is the project owner's personal branch for experiments. On
`MelDev`, the compile-and-boot requirements in "Milestone discipline", "Build and
test", and "The required sequence after every change" do not apply. Changes made
there may be unverified.

The honesty rule above still applies on `MelDev`. Say what was and was not built
or run, and do not describe unverified work as working.

## Milestone discipline

Before touching code, read [ROADMAP.md](ROADMAP.md). Work on the current
milestone; do not skip ahead. Every change must:

1. Compile.
2. Boot in QEMU (`make test`).
3. Be documented.
4. Leave the repository working.
5. Be explained.

When a build or boot fails: show the error, explain it, fix it, explain the fix.

## Build and test

```sh
make                     # build build/helix.img
make BUILD_DIR=/tmp/hb test   # build + boot headlessly and verify the banner
```

- `make test` is the source of truth for "does it boot". Never claim a boot
  without running it.
- In sandboxes where the working directory is a network mount, build out of
  tree with `BUILD_DIR=/tmp/...` or another local path: compilers and QEMU need
  a real filesystem, and produced binaries cannot be executed from a mount.
- QEMU in constrained sandboxes may need less RAM: `QEMU_MEM=512 make test`.

### The required sequence after every change

Every change, however small, must pass this exact sequence before it is
reported as done. Run it from the repository root, with the cross compiler on
`PATH`:

```sh
make clean && make test CC=x86_64-elf-gcc && make iso CC=x86_64-elf-gcc
```

- It must exit 0. Warnings are reported; a new warning in code you touched
  should be fixed, not ignored.
- `make test` runs the shell suite (`tests/shell-test.py`), the USB suite
  (`tests/usb-test.py`) and the HID unit tests. All must pass. Do not report a
  pass for a check you did not see pass.
- A failing build or test is reported with the real output. Do not describe a
  failure as "expected" or "unrelated" without showing why.

### Virtualisation: KVM when available, TCG otherwise

The tests boot Helix in QEMU (`qemu-system-x86_64`, machine `q35`, OVMF
firmware from `OVMF_CODE` / `OVMF_VARS_SRC`). Use hardware acceleration when
the host has it:

- If `/dev/kvm` exists and is writable, QEMU uses KVM. Pass `-accel kvm` (or
  let the harness detect it) for speed. Check with `ls -l /dev/kvm`.
- If `/dev/kvm` is absent, as in most sandboxes and containers, QEMU falls
  back to TCG software emulation. That is slower but correct. Do not treat the
  missing KVM as a build failure, and do not skip the tests because of it.
- Whichever accelerator runs, say which one in the report (for example,
  "make test passed under TCG, no /dev/kvm"). Never claim a KVM result on a
  TCG run.
- Hardware-specific behaviour (USB on the 2010 iMac 11,2) is not proven by
  either accelerator. QEMU results are evidence for the emulated controllers
  only.

### Housekeeping after every change

Each change that alters the kernel or the build bumps the version identity in
`kernel/src/version.h`. All four fields move together:

| Field | Rule | Example |
| --- | --- | --- |
| `HELIX_VERSION` | `MAJOR.MINOR.PATCH-dev.YYYYMMDD`; bump PATCH for each change | `0.5.5-dev.20261104` |
| `HELIX_CODENAME` | a new single word when a milestone or significant change lands; otherwise keep it | `Recall` |
| `HELIX_BUILD_DATE` | the current date, `YYYY-MM-DD`, matching the `dev.` date | `2026-11-04` |
| the development build string | the `dev.YYYYMMDD` part is the build string; it must match the build date | `dev.20261104` |

Also, in the same change:

- Update the docs the change affects: `README.md` status table,
  `ROADMAP.md`, `docs/*.md` for the subsystem, and the "Current state" list in
  this file. Do not list anything as implemented that was not built and booted.
- Add a shell command to `docs/02-shell.md`'s command table if you added one.
- Re-run the required sequence after the version bump, so the build the user
  receives carries the new version.
- Leave the working tree explained: list the files changed and the test results.
  Commit or push only when asked.

## Coding rules

- C11 freestanding. **No host libc in the kernel.** Since 0.5.129 a small part of the x86_64 kernel is Rust
  (`rust/helix-rs`, `no_std`, `core` only, called through a C ABI; see docs/44-rust.md). New code follows the
  language policy below. `tools/setup-rust.sh` prepares the toolchain; `RUST=0` builds without it.
- No floating point / SIMD in the kernel.
- Fixed-width integer types only (`uint32_t`, `int64_t`, ...).
- Keep modules small and single-purpose; comment the *why*.
- The kernel `Makefile` globs `kernel/src/*.c`; new files are picked up
  automatically.

## Language policy (project owner, 2026-12-30)

C stays the foundational language. Rust takes ownership of increasingly substantial subsystems,
and is used for anything the kernel does not need in order to boot.

**C remains responsible for:** the existing kernel foundations; boot and initialisation;
architecture-specific code; interrupt handling; the existing memory management; the existing
hardware support.

**Rust is available for:** new device drivers; networking components; filesystem
implementations; kernel services; memory-sensitive components; userland utilities and
applications.

How to apply it:

- New code in the Rust-available areas should be Rust once the groundwork it needs exists (see
  "What exists (0.5.130) and what does not" in docs/44-rust.md). Until then say so rather than writing C by
  default or faking the groundwork.
- Existing C in those areas (the network stack, ext4, FAT32, the current drivers) stays C until
  someone deliberately replaces it, with the same tests passing. Do not rewrite working C only
  to change language.
- Anything the kernel needs to boot stays C: if the system cannot reach a shell without it, it is
  not a Rust candidate.
- The code-source rule still applies: look for human-made, permissively licensed code (including
  `no_std` Rust crates) and adapt it before generating anything. Record source, author and
  licence in the file header and `third-party/NOTICE`.
- Every `unsafe` block carries a `SAFETY:` comment; the C boundary lives in one place per
  subsystem, not scattered through the code.
- Rust is part of the build (`RUST=1`); `RUST=0` stays a supported way to build a kernel that
  boots, but it will lose whatever Rust owns.

## Layout

- `kernel/` — the kernel (C, freestanding). `src/`, `include/`, `linker.ld`.
- `drivers/` — native driver services (planned).
- `runtime/` — user-space runtimes, incl. future Linux/BSD layers (planned).
- `userspace/` — native programs and libraries (planned).
- `rust/` — the Rust part of the kernel (`rust/helix-rs`, docs/44-rust.md).
- `tools/` — image builder and QEMU runner.
- `tests/` — automated boot tests.
- `docs/` — vision, boot chain, architecture.

## Current state (update this when milestones land)

- **Implemented:** UEFI boot via Limine, x86_64 long-mode kernel entry, serial
  console (with ANSI colour and input), framebuffer text console (with cursor
  and colour), PS/2 keyboard input, the `helixsh` interactive shell, a command
  table of kernel-resident programs, TSC-calibrated uptime, a wall clock
  (Limine boot timestamp with a CMOS RTC fallback) for the `date` and `time`
  commands, Limine-backed
  memory map, CPU identification via CPUID, a bitmap physical frame allocator,
  a kernel heap (`kmalloc`/`kfree`), `panic()`/`kprintf()`, a freestanding
  string library, **our own four-level page tables (`vmm_map`/`vmm_unmap`/
  `vmm_protect`)**, an **IDT with readable CPU exception handlers**, and a
  **100 Hz PIT timer interrupt** (PIC remapped; LAPIC LINT0 opened for the
  8259).
- **Implemented:** the object manager with rights-bearing kernel handles
  (`object_*`/`handle_*`) and capability objects with derivation, revocation,
  and the unified `capability_allows()` authority gate (`capability_*`) — M5
  and M6, machine-tested via the `objtest` and `captest` shell commands.
- **Implemented:** kernel threads with a round-robin scheduler and timer
  preemption via saved context switches — M7, machine-tested via the boot and
  shell suites.
- **Implemented (M8 timeouts, QEMU-tested only):** `channel_send_timeout`/`channel_recv_timeout` and
  `thread_block_until`: a timer tick wakes timed waiters, and only READY threads are scheduled. Checked by the `ipctest` shell command in `tests/shell-test.py`.
- **Implemented (M8 ring-3 channel ABI, QEMU/TCG-tested only):** `SYS_CHANNEL_CREATE`, `SYS_CHANNEL_SEND` and `SYS_CHANNEL_RECV` take object handles from a per-process handle table (`uhandle.c`), check rights, check the receive buffer with `usermem_valid()`, and take a timeout in ms. Tested by `/bin/chantest` in the userland shell: create, timed receive expiry, rights refusal, kernel-address refusal, unknown and closed handles. The cross-process rendezvous is tested by `/bin/conctest`. Not tested: a same-instant timeout race. Object ids are not capabilities: `SYS_OBJECT_LOOKUP`, `SYS_HANDLE_CREATE` and `SYS_OBJECT_CREATE` are refused from ring 3, and `chantest` probes that.
- **Implemented (M10 concurrent ring-3 processes and device regions, QEMU/TCG-tested only):** `SYS_SPAWN` (42) / `SYS_WAIT` (43) run ring-3 processes on their own kernel threads (cooperative; `/bin/conctest`), `/bin/blksvc` is a block service in ring 3 backed by memory (`/bin/blksvctest`), and `SYS_DEVICE_MAP` (44) maps a device-region capability into a process and `SYS_DEVICE_INFO` (45) reports its physical address to a holder of INSPECT (kernel shell `devtest`). The raw `SYS_ALLOC`/`FREE`/`MAP`/`UNMAP`/`THREAD_CREATE`/`THREAD_EXIT` calls are refused from ring 3. `/bin/vblkdrv` is a virtio-blk driver running in ring 3 on a second virtio disk (kernel shell `rdrv`; handshake, virtqueue, DMA reads and writes, also checked from the host side), a test driver with no IOMMU; in service mode (kernel shell `rsvc`) it answers block requests over a channel, but there is no automatic restart and the client is the kernel shell (the channel is found by registry name since 0.5.131, below). See docs/28-processes.md, docs/29-device-capabilities.md and docs/30-ring3-driver.md.
- **Implemented (input subsystem, QEMU/host-unit-tested only):** input devices are `OBJECT_TYPE_INPUT_DEVICE` objects (`input_device.c`, bounded queues in `input_queue.c`, capabilities, handle rights, removal). PS/2 keyboard/mouse and USB HID interfaces (one device per interface; per-interface decoder state) publish events; `input_next_key`/`input_next_pointer` in `input.c` are what the shell and desktop read. Shell commands `input` and `input selftest`. `usb_host.c` no longer resets EHCI controllers when no UHCI companion exists. Not tested on the MacBook Air 7,2 or the iMac 11,2; there is no EHCI driver and the xHCI driver is discovery only. See docs/34-input-subsystem.md and docs/35-input-usb-audit.md.
- **Implemented (M10 interrupt delivery to ring 3, QEMU/TCG-tested only):** `OBJECT_TYPE_IRQ` (`irq.c`) is a capability for one 8259 line; `SYS_IRQ_WAIT` (48) and `SYS_IRQ_ACK` (49) let a holder sleep until the line fires (the ISR counts it and masks the line until acked). `/bin/vblkdrv` completes six virtio-blk requests by interrupt under `rdrv`. 8259 only (no IOAPIC/MSI), no port I/O, no DMA isolation, counter plus wake-up rather than a channel message. See docs/38-irq-delivery.md.
- **Implemented (M10 port I/O for ring 3, QEMU/TCG-tested only):** `OBJECT_TYPE_IOPORT` (`ioport.c`) is a capability for a range of I/O ports; `SYS_IOPORT_IN` (50) and `SYS_IOPORT_OUT` (51) read and write 1, 2 or 4 bytes inside it through the kernel (rights and range checked; ring 3 has no I/O privilege). The kernel refuses ranges over the PICs, PIT, ELCR and PCI configuration. Tested by `iotest`/`/bin/iotest` on the CMOS ports only; no real driver uses it yet. See docs/39-port-io.md.
- **Implemented (M10 block service in ring 3, QEMU/TCG-tested only):** `/bin/vblkdrv` with a channel handle speaks the `/bin/blksvc` word protocol against the real second virtio disk, using its device, DMA and interrupt capabilities; kernel shell `rsvc` is the client (read, write, refusals, quit). One service, one client, started by the kernel shell on demand, registered as `blk0` since 0.5.131: no supervisor, no automatic restart; manual crash recovery since 0.5.126 (see below). See docs/40-block-service.md.
- **Implemented (M10 run-time handle transfer, QEMU/TCG-tested only):** `SYS_CHANNEL_SEND_HANDLE` (52) and `SYS_CHANNEL_RECV_HANDLE` (53) carry a word and a capability over a channel. The sender needs DUPLICATE on the handle and can only pass a non-empty subset of its rights; the receiver gets a new handle with exactly those rights, the sender keeps its own, and a plain receive drops the capability. Tested by `/bin/xfertest` and `/bin/xferchild` (a channel read-write and read-only, a shared-memory region, and the refusals). A full receiver handle table loses the message. A name registry exists since 0.5.127 (below). See docs/41-handle-transfer.md.
- **Implemented (M10 crash recovery for the block service, QEMU/TCG-tested only):** `rsvc recover` makes `/bin/vblkdrv` fault on purpose (a test hook, op 4), the client times out, the kernel clears the device's PCI bus-master bit (`virtio_quiesce`) and only then frees the DMA frames, and a fresh driver serves a full client run; two rounds, frames and objects counted back to the start. The kernel shell restarts the driver by hand: no supervisor, no automatic restart, no IOMMU. Only a CPU-exception crash was tested; a hung driver is not detected. See docs/42-crash-recovery.md.
- **Implemented (ring-3 TCP client sockets, QEMU/TCG-tested only):** `OBJECT_TYPE_SOCKET` handles and one system call, 57 `SYS_SOCKET(op, ...)` (create, connect, send, recv, poll), needing `AUTH_INET`; 16 connections, 16 KiB window. Connect, receive and poll can be nonblocking; **send blocks** and holds the network lock; waiting is a yield loop; no ring-3 listen, UDP sockets or IPv6. Tested by `/bin/socktest` against a host server. See docs/47-sockets.md.
- **Implemented (M10 supervisor for the block driver, QEMU/TCG-tested only):** kernel shell `rsvc supervise` owns the driver's capabilities and process; a request with no reply makes it check whether `blk0` is still registered (a dead driver's name is dropped by the kernel), and if not it reaps the driver, stops the device's DMA, restarts the driver and retries within a restart budget, giving up when the budget is spent (checked, with a negative control). A hung driver (name still registered) is reported, not stopped: there is no kill call, and that branch is untested. A command, not a background service; the client is the kernel shell. See docs/45-supervisor.md.
- **Implemented (M10 service registry, QEMU/TCG-tested only):** `SYS_SERVICE_REGISTER` (54), `SYS_SERVICE_LOOKUP` (55) and `SYS_SERVICE_UNREGISTER` (56) bind a capability to a name (eight names, `[a-z0-9._-]`, a rights ceiling the registrant sets; lookups can only take a subset). Tested by `/bin/svctest` and `/bin/svcchild`, where the child holds no handle and finds the channel by name. Since 0.5.128 register/unregister need `AUTH_SVCREG` and lookup needs `AUTH_SVCUSE` (`AUTH_ALL` is 0x1ff; every process still starts with all bits), and a name is dropped when the spawn-started process that registered it exits (execve-started processes have no pid, so their names are unowned). Any process holding the bits can still unregister any name. Since 0.5.131 `/bin/vblkdrv` registers its channel as `blk0` and the `rsvc` client (still the kernel shell) looks it up by name; the name is withdrawn on a clean quit and dropped by the kernel after a crash (checked in `rsvc` and `rsvc recover`). See docs/43-service-registry.md and docs/40-block-service.md.
- **Implemented (Rust pilot, QEMU/TCG-tested only):** `rust/helix-rs` is a `no_std` static library (only `core`, built from source for a custom no-SSE, no-red-zone, kernel-code-model target) linked into the x86_64 kernel by `kernel/Makefile` (`RUST=1` by default, `RUST=0` opts out; `tools/setup-rust.sh` prepares the toolchain). The service-name rule in `service.c` is the Rust function `helix_service_name_ok`. Since 0.5.130 the Rust part also has `alloc` over `kmalloc` (fallible APIs only: built with `no_global_oom_handling`, so `Vec::push`/`Box::new` do not compile), one `ffi.rs` bindings module, `IrqLock<T>` over the one-CPU interrupt-off lock, and `kprint!`; kernel shell `rust` runs the 30-check self-test. Written by Claude, not adapted from human-made code (an exception to the owner's code-source rule, made because the owner asked to try Rust). Still no Rust driver, no registration path and no Rust userland target. The build needs rustc 1.97, network access to GitHub for the library source, and `RUSTC_BOOTSTRAP=1`; not tried with a nightly or in CI. See docs/44-rust.md.
- **Implemented (M10 shared memory, QEMU/TCG-tested only):** `SYS_SHM_CREATE` (46) gives a ring-3 process up to 256 pages of zeroed, physically contiguous shared memory as a device-region handle (READ|WRITE|DUPLICATE|INSPECT); the process maps it with `SYS_DEVICE_MAP` and passes it to a child at spawn with reduced rights. A mapping keeps the region alive until the mapping process exits, and the frames are freed when the last reference goes (16 MiB global cap). `/bin/shmtest` and `/bin/shmchild` check data both ways, rights, and freeing (kernel shell `shm`). Handles can also be sent over a channel at run time since 0.5.125 (docs/41-handle-transfer.md). See docs/33-shared-memory.md.
- **Implemented (libm, CPython port step, QEMU/TCG-tested only):** vendored double-precision openlibm (`third-party/openlibm`) built as `libm.a` with a `sqrtsd` `sqrt`, linked only into `/bin/mathtest`, which checks 663 cases against host reference values (`tools/gen-mathtest.py`). Not yet used by any other program; no CPython build exists yet. See docs/32-libm.md.
- **Implemented (kernel locking, QEMU/TCG-tested only):** kernel threads are now really preempted by the timer (a wrong CS selector in `thread_tick` had disabled this since M7). The heap, the frame allocator and the event log are protected by short interrupt-off sections (`irqlock.h`) and checked by `heaptest` (and by a deliberately widened-race build, `KERNEL_EXTRA_CFLAGS=-DHEAP_RACE_PROBE`, which fails without the lock). Finished threads are reaped (`thread_reap`): stacks are pooled/reused or freed, and `thread_exit_current` no longer frees the running thread (`threadtest`). The object list, reference counts, handle tables and the async process list are masked too and checked by `objstress` (also with a widened-race build). A ring-3 CPU exception now ends only that process (`faulttest`, `/bin/faultprog`); the loader no longer runs preemptibly inside a new address space (`thread_preempt_disable`). ext4 is serialised since 0.5.118 (preemption off around each operation, `ext4stress`); the network stack is serialised since 0.5.119 (`net_lock`, `netstress`; ICMP, UDP lookups and TCP connect failures are exercised concurrently, not TCP data transfer); a full process table reclaims the oldest finished unwaited process (its status is lost; `zombietest`), no parent tracking; ring-3 processes are preempted since 0.5.117 (`preempttest`); thread stacks have an unmapped guard page and the double fault has its own stack since 0.5.120 (`guardtest`; the overflow itself was checked by hand). See docs/28-processes.md.
- **Implemented (ring-3 preemption, QEMU/TCG-tested only):** processes enter ring 3 with interrupts enabled and the timer switches threads from inside the interrupt handler, so a process that never blocks no longer starves the others. System calls are still not preempted. Checked by `preempttest`/`/bin/preempttest` (a spinner against a 50 ms sleeper). See docs/28-processes.md.
- **Implemented (authority mask, QEMU/TCG-tested only):** ring-3 processes carry an `AUTH_*` mask (adapted from OpenBSD pledge, ISC; `third-party/NOTICE`) that `SYS_PLEDGE` (47) can only narrow and children inherit; `syscall_dispatch` refuses file, network, input, spawn and `OBJECT_COUNT` calls that lack the bit. Tested by `authtest`/`/bin/authtest`. Every process still starts with all bits, so nothing shipped is confined yet. See docs/37-syscall-audit.md.
- **Implemented (console escape sequences, QEMU/TCG-tested only):** the framebuffer console understands an ANSI subset from ring-3 output: cursor forward/back, erase to end of line, 16 foreground and background colours; everything else is swallowed. Checked by `/bin/anstest` and screenshot pixel counts in `tests/shell-test.py`. Cursor movement and erase were checked by eye only. See docs/02-shell.md.
- **Implemented (userland shell line editing and command prediction, QEMU/TCG + host-unit-tested only):** `/bin/sh` edits lines with an adaptation of linenoise (BSD-2-Clause, `userspace/shell/linenoise.c`; cursor movement, Ctrl keys, 64-line history, fixed 80 columns) and shows the likely rest of the line in grey after the cursor (newest matching history line, then `/bin` and built-in names for the first word, from hand-written `userspace/shell/suggest.c`, 21 host checks in `tests/suggest-unit.c`); Right, End, Ctrl-E or Tab accepts it, Tab on a first word cycles command names. The grey colour was seen in the byte stream, not asserted by a screenshot check. See docs/02-shell.md.
- **Implemented (M9 timer sleep and C library checks, QEMU/TCG-tested only):** `SYS_SLEEP_MS` (39) parks the caller on the scheduler deadline; `SYS_UPTIME_MS` (40) returns ms since boot. `SYS_TIME` (41) reads the wall clock. `/bin/libctest` checks the libc subset (strings, ctype, `strtol`/`strtoul` limits, `qsort`/`bsearch`, `time`/`gmtime`/`mktime`, `setjmp`/`longjmp`, `fseek`/`ftell`) and the sleep against the uptime clock.
- **Implemented (M9):** `int $0x80` syscalls, ring-3 entry and exit,
  a console input syscall, an ELF64 loader for static `ET_EXEC` images, process
  teardown on exit, userland file I/O on the ext4 root (`open`/`read`/`write`/
  `close`/`lseek`, a per-process descriptor table, checked user pointers), a real
  `brk` heap, nested `execve` (spawn and wait) with argc/argv, `/bin` installed at
  boot from embedded programs (`/bin/init`, `/bin/sh`, `/bin/args`), and PID 1
  (`/bin/init`) starting `/bin/sh`, and a libc subset for ring-3 programs.
  Machine-tested.
- **Implemented:** shell output redirection (`>`, `>>`) and input redirection
  (`<`) in the kernel shell — a console capture sink collects the command's
  output and the shell writes it to ext4 with shared path resolution — plus
  ext4-backed `cat`/`ls`, machine-tested via `tests/shell-test.py`.
- **Implemented (environment, M9):** `envp` on the initial stack, libc
  `getenv`/`setenv`/`unsetenv`, kernel-shell `export`/`unset`, `/bin/env`.
  Machine-tested.
- **Implemented (shell scripting, QEMU-tested):** `sh <file>` runs a helixsh
  script (comments, blank lines, variables via `export`/`unset`/`$VAR`,
  `if`/`then`/`else`/`fi`, `test` predicates including `[ ... ]`); status
  tracking (`true`/`false`/builtin/program). `kernel/src/shell_script.c`,
  machine-tested via `tests/shell-test.py`. See docs/02-shell.md "Scripts".
- **Implemented (kernel event log):** `klog` ring of scheduler, syscall, process,
  shell, input and exception events; `log` command; dumped on CPU exceptions.
  Machine-tested.
- **Implemented (graphics, step 1, QEMU-tested only):** a virtio 1.0 PCI transport
  (`kernel/src/virtio.c`) and the virtio-gpu display list (`virtio_gpu.c`, shell `gpu`).
  The desktop still draws to the UEFI GOP framebuffer. See docs/12-graphics.md.
- **Implemented (M10 virtio-blk driver, QEMU/TCG-tested only):** `kernel/src/virtio_blk.c`
  registers the block device `vblk1` on the virtio transport (shell `vblk`, `vblk selftest`,
  `fat vblk1 ...`). Polled, one device, no flush, kernel-resident. The transport now gives each
  mapping its own MMIO window (two virtio devices used to share BAR 4's window). See
  docs/23-virtio-blk.md.
- **Implemented (accounts and sign-in, QEMU-tested only):** user accounts in
  `/etc/users` (PBKDF2-HMAC-SHA256 hashes, RDRAND salts; `users`, `mkusr`, `su`,
  `passwd`, `whoami`) and a graphical sign-in screen that `desktop` shows first.
  SHA-256 checked against published vectors on the host (`tests/sha256-unit.c`).
- **Implemented (boot to sign-in, QEMU-tested only):** with a framebuffer, boot goes
  to the sign-in screen (`ui.c`) after holding the boot log on screen for 15 seconds, so it can be read on a machine with no keyboard. Ctrl+Alt+T (Ctrl+T on serial) opens the TUI
  shell on screen and returns. Esc on the desktop signs out. Without a framebuffer, the
  serial shell runs as before.
- **Implemented (ACPI tables and PCI listing, QEMU-tested only):** the RSDP from Limine, the XSDT/RSDT and FADT (with the DSDT), each table's checksum; `acpi` and `pci` shell commands. No AML interpreter yet. See docs/16-acpi.md.
- **Implemented (SPI, controller detect and init, QEMU-tested only for the absent path):** generic SPI layer (`spi.c`) and the Intel LPSS GSPI controller 8086:9CE6 (`intel_lpss_gspi.c`): BAR0, reset, readback verification, polled 8-bit transfers. No transfer has run on hardware; the Air is untested. Clock rate fixed at the slowest SCR. See docs/17-spi.md.
- **Implemented (Apple top-case, read-only probe, QEMU-tested only for the refusal path):** `topcase` clocks one 256-byte frame from the keyboard with no commands sent; the CRC variant is unconfirmed. Not run on the Air. See docs/18-topcase.md.
- **Implemented (AHCI SATA, stage 1, read-only, QEMU-tested only):** finds the AHCI controller by class, maps ABAR, initialises each implemented port, identifies disks, and reads sectors with READ DMA EXT as `sataN` block devices; `disk` lists them and checks the sector 0 signature. No writes. Not run on the Macs. See docs/20-ahci.md.
- **Implemented (FAT32, stage 1, read-only):** `kernel/src/fat32.c` mounts a FAT32 volume at a given LBA of a block device (whole-device images only; no MBR/GPT parsing, no writes, not in the file tree). Long names, subdirectories, cluster chains. `fat` shell command. Host test (`tests/fat32-test.sh`, 110 checks on mkfs.fat/mtools images) and QEMU checks on a second disk. Written from the Microsoft FAT specification. See docs/21-fat32.md.
- **Implemented (USB mass storage, read-only, QEMU-tested only):** UHCI bulk transfers (`usb_host.c`) and a Bulk-Only Transport + SCSI driver (`usb_storage.c`: INQUIRY, TEST UNIT READY, REQUEST SENSE, READ CAPACITY(10), READ(10)) that registers `usbN` block devices; `disk` lists them and `fat usb0 ...` reads a FAT32 stick. Tested in `tests/usb-test.py` with QEMU usb-storage on a root port and behind a hub. No writes, no hot-plug, no real USB stick or iMac test. Written from the public BOT and SCSI specifications. See docs/22-usb-storage.md.
- **Implemented (xHCI, read-only discovery, QEMU-tested with qemu-xhci):** finds the controller by class, maps its registers, reads ports; writes nothing. HCIVERSION read 0x0000 under QEMU, not yet explained. See docs/19-xhci.md.
- **Implemented (USB controller listing, read-only):** every USB controller in PCI config space is printed at boot with its IDs and BAR0. See docs/07-usb.md.
- **Implemented (desktop, basic, QEMU-tested only):** `desktop` command: blue
  Windows-7-style wallpaper (cached gradient), glass window frames with rounded
  corners, taskbar with Start orb, desktop, My Computer (an Explorer-style window: folders, a file preview, Up, New folder, New file, Copy, Edit, Delete), Network (ping and name lookup), Settings (a light and dark theme, in memory), About, Terminal, Text Editor and Browser windows (the Browser loads plain http:// pages and shows them as text, numbers every hyperlink so it can be followed with Alt+L or a click, and draws the BMP and PPM pictures the page names; the Terminal runs kernel shell
  commands and `exec <path>`, output shown in the window; keyboard-only programs
  are refused), taskbar with clock, Start menu, pointer
  driven by a PS/2 mouse (QEMU's default) or a USB mouse; dragging a title bar moves an outline and redraws the window on release; pointer moves redraw only the arrow; typing in the Text Editor redraws only its window. No compositor; not
  tested on real hardware.
- **Implemented (desktop redesign, slice 2, QEMU-tested only):** five themes (Aero Blue default, Aero Dark, Classic, Light, Dark) cycled from Settings or `t`; taskbar with hover, running dots, minimised-window buttons, tray glyphs (drawn, not live) and Show Desktop; Start menu with pinned, recent and all-programs lists, a search box, and places plus Shut Down; right-click desktop menu (Refresh, Settings, About Helix); minimise, maximise and restore for windows; double-click a title bar to maximise; resize from the bottom-right grip (200x120 minimum); Alt+Tab focuses the next window and Alt+F4 closes the focused one (PS/2 keyboard); solid window shadows. Translucency and blur are not done (no backbuffer). Not tested on real hardware.
- **Implemented (userland line editor, QEMU-tested only):** `/bin/edit FILE`, a ring-3 line editor (add, insert, replace, delete, print, save, quit) that reads and writes the file through the ordinary file calls.
- **Implemented (network, stage 1, QEMU-tested only):** Intel e1000 driver
  (`kernel/src/e1000.c`): PCI discovery, MMIO, descriptor rings, raw frame
  send/receive. The `net` command shows the MAC, link and counters; `net test`
  gets an ARP reply from QEMU's gateway. See docs/10-network.md.
- **Implemented (network, stages 2–3, QEMU-tested only):** Ethernet framing, ARP with
  a 16-entry cache, IPv4 send/receive with checksum and subnet routing, ICMP echo.
  The kernel-shell `ping <a.b.c.d>` and the ring-3 `/bin/ping` (via `SYS_NET_PING`) get
  replies from the QEMU gateway 10.0.2.2, with microsecond round-trip times. Not
  verified to the internet: this host's ICMP policy stops QEMU's user network from
  forwarding echo requests.
- **Implemented (network, stages 6–7, QEMU-tested only):** UDP with bound ports, a DNS
  A-record client (`nslookup`, ring-3 `/bin/nslookup` via `SYS_NET_RESOLVE`), and a DHCP
  client (`dhcp`) that replaces the static address when run. DNS over UDP to the internet
  is checked by hand (`github.com` resolves). No DHCP at boot or renewal.
- **Implemented (network, stage 8, QEMU-tested only):** TCP client (`kernel/src/net_tcp.c`):
  connect, in-order receive with a window, go-back-N send, close. Kernel `tcpget`
  fetched a 16 KB page from a host web server under QEMU. Passive open added
  (`net_tcp_listen`/`net_tcp_accept`, `tcplisten`): the suite connects from the host through
  QEMU's hostfwd and gets a reply. Ring-3 client sockets since 0.5.133 (below). See docs/10-network.md.
  Loss recovery (RFC 5681 congestion window, fast retransmit on three duplicate ACKs,
  timeout restart) is tested with `netdrop` and `tcpsend`: the suite sends 64 KB with every
  5th segment skipped and checks the host gets every byte. No SACK yet.
- **Implemented (network, stages 9–10, QEMU-tested only):** HTTP/1.1 GET client
  (`kernel/src/net_http.c`: Content-Length, chunked, redirects reported) with kernel
  `fetch`, and a desktop Browser window that shows plain http:// pages as text (checked
  with QEMU screenshots, not by the suite). No HTTPS yet.
- **Implemented (scrollbar API, host unit-tested):** `kernel/src/scrollbar.c` gives every
  window one vertical scrollbar to share — rows in (`scroll_state_t`), geometry, stepping,
  paging and click handling out. The Browser's and the Terminal's scrollbars now run through
  it (`scrollbar_geometry`/`scrollbar_click`); the theme colours stay in `desktop.c`. The
  Terminal follows the output until you scroll away (Up/Down or a click on its bar); the next
  Enter or typed character jumps back to the end. Tested on
  the host by `tests/scrollbar-unit.c` (22 checks) in `make test`, and the Terminal bar was
  driven under QEMU (scrollback, arrow keys, clicks). The thumb cannot be dragged
  yet, and the Text Editor and the explorer list still scroll without a bar.
- **Implemented (browser links and pictures, host unit-tested):** the Browser numbers every
  `<a href>` as `[N]` and follows it with Alt+L plus digits, or with a click on the row
  (`br_link_at`/`browser_follow_link`), and fetches, decodes and draws the `<img src>`
  pictures the page names (uncompressed 24/32-bit BMP and binary PPM, `kernel/src/image.c`).
  Link and image extraction is `html_to_text_ex()` in `kernel/src/html_text.c`. Tested on the
  host by `tests/browser-unit.c` (37 checks); not yet checked against a live page in QEMU.
- **Implemented (LC-1, Linux compat):** `compat/include/linux/*` headers (types, slab, spinlock, atomic, mutex, module_init, printk) and a self-test driver run at boot. See docs/08-linux-compat.md.
- **Implemented (Mac/Darwin compat):** `mac-darwin-compat/` subsystem with 64-bit Mach-O loader, Darwin BSD & Mach trap translation, Darwin process runtime (`darwin_runtime.c`), Darwin `launchd` PID 1 daemon with plist service loading and `launchctl` CLI (`launchd.c`), Mac-like case-insensitive filesystem, extended attributes (xattr), property list (.plist) engine, .app bundle resolution, CLI tools (`sw_vers`, `defaults`, `plutil`, `uname`, `otool`, `open`, `launchctl`), and AppKit/Cocoa GUI translation to Helix X11 server (`Calculator.app`, `TextEdit.app`), machine-tested (157 checks).
- **Implemented (DoneJS compat):** `donejs-compat/` freestanding C11 JavaScript runtime ported for Helix OS, featuring AST tree-walking interpreter, CommonJS modules (`require`), standard library (`path`, `fs`, `process`, `util`, `assert`, `events`, `buffer`, `os`, `stream`), Promises, microtasks, timers (`setTimeout`), and event loop draining. Machine-tested (hosted suite).
- **Implemented (Apple T2):** a clean-room driver for the Apple T2 security SoC
  (iBridge2, up to iBridge2,15): PCI discovery of the BCE mailbox function
  (106b:1801), BAR4 mailbox mapping, the firmware protocol-version handshake,
  a device object with a `Device.Control` capability, and the `t2info` shell
  command. Hosted unit tests cover the mailbox wire format; QEMU boot proves
  the "no T2 present" path. SEP key services, disk-encryption integration,
  Apple Secure Boot verification and real-hardware testing are not done. See
  docs/09-apple-t2.md.
- **Not implemented:** floating point and `<math.h>` (user code is built without
  SSE/x87 and the kernel does not save FPU state), priorities and fairness beyond round-robin, `fork` (by design), time zones and stdio buffering (the libc subset in
  `userspace/libc` passes `/bin/libctest`; the M9 exit gate passed for the
  single-process model; M10 then added cooperative concurrent processes, see ROADMAP.md), the `installer` / live install
  environment (needs a disk driver and partitioning), isolated driver services,
  the TODO items still open on the MelDev branch list (see the TODO file the
  project owner keeps): full CLI app port to userspace, desktop-test through
  the X server, more file-explorer associations, desktop-API video drivers,
  C desktop APIs to userspace, DoneJS desktop package, Win32/.NET compatibility,
  and running Linux/Darwin/DoneJS apps, a network stack above the HTTP client
  (HTTPS and TLS, a general sockets API), a real graphics stack (the desktop is
  a basic framebuffer demo with no compositor), POSIX translation layer.
  a network stack above the HTTP client (HTTPS and TLS, a general sockets API),
  a real graphics stack (the desktop is a basic framebuffer demo with no
  compositor), POSIX translation layer.

Do not write documentation or commit messages that imply unimplemented systems
exist.

## Teaching mode

The project owner is learning systems programming. When making a change, briefly
explain: what is being built, why, any new C or x86 concepts, and how to test it.
Keep explanations concrete and tied to the code.
