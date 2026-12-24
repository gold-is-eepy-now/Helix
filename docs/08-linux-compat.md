# 08 — Linux driver compatibility layer

## Current status

**This is an early compatibility-layer prototype, not a working Linux driver
port.** The current source tree contains a small set of Linux-style headers in
`compat/include/linux/`, kernel-side helper/self-test source in
`compat/src/`, and placeholder transport adapters under
`runtime/optional_drivers/`.

The top-level kernel build compiles sources from `kernel/src/` and
`kernel/arch/x86_64/`; it does not currently compile the files in
`compat/src/`. The optional Ethernet, Wi-Fi, graphics and sound adapters are
stubs: for example, the Ethernet registration and transmit functions do not
connect to a real Helix network device, and the Wi-Fi/graphics/audio adapters
contain simulated or no-op operations. They are not upstream Linux drivers.

The separate `runtime/` Linux/BSD prototype contains syscall-number mapping
tables and an ELF parser scaffold. Its own README documents that it has no
executable launch path and cannot run Linux/BSD binaries. These two efforts
must not be conflated: neither currently provides general Linux application or
hardware-driver compatibility.

## What is present in the tree

| Component | Current contents | What it does not prove |
| --- | --- | --- |
| `compat/include/linux/` | Initial headers for types, atomics, errno, init, kernel logging, modules, mutexes, slab allocation and spinlocks | That upstream driver code compiles or links |
| `compat/src/compat_core.c` | Wrappers around Helix heap allocation and an initcall runner | That it is integrated into the normal kernel build |
| `compat/src/hello_compat.c` | A Linux-header-style self-test for allocation, locking, atomics and logging | Hardware access or a real Linux driver |
| `runtime/linux_syscall.c`, `bsd_syscall.c` | Small syscall-number mapping tables | Complete syscall translation or ABI compatibility |
| `runtime/elf_loader.c` | Partial ELF header/segment inspection | Loading, mapping, relocation or execution of a guest binary |
| `runtime/optional_drivers/*.c` | Placeholder transport adapters | Working Ethernet, Wi-Fi, GPU or audio drivers |

## Longer-term design options

The project has discussed a LinuxKPI-style compatibility layer, a hosted Linux
kernel and Linux Kernel Library (LKL). These are design options, not current
capabilities. Any chosen route must be documented separately from the code
that exists today.

Before attempting real upstream drivers, Helix will need mature interfaces
for at least:

- interrupt registration and routing;
- locking, wait queues, timers and work queues;
- PCI BAR discovery and mapping;
- DMA allocation/mapping and a clear DMA security model;
- firmware loading;
- device registration, lifecycle and hot-plug;
- networking, graphics, storage and audio integration APIs.

The native Helix kernel already has its own networking, framebuffer/virtio-GPU,
USB/HID and storage implementations at varying levels of completeness. A
future Linux compatibility layer must adapt to those interfaces; it must not
claim that the existing native drivers are Linux drivers.

## Validation rule

A compatibility milestone is complete only when a real driver from a pinned
upstream source revision builds against the compatibility layer, initializes
against an emulated or physical device, performs meaningful I/O, and passes
negative/error-path tests. Header presence, a stub adapter or a hosted unit
test is not sufficient.
