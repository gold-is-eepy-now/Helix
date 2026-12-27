# Helix OS — Architecture and implementation status

This document describes both the architecture Helix is building and the parts
that are implemented on the `Dev` branch. It is not a promise that every
component in the target design already exists.

## Overview

Helix is a from-scratch x86-64 operating system with a native kernel and
userspace. Its design is **hybrid**: core mechanisms and several device drivers
currently live in the kernel, while user programs and early service/driver
experiments run at ring 3. The long-term direction is to move suitable device
and system policy into restricted userspace services.

Helix is not currently a pure microkernel. The in-kernel filesystem,
networking, USB and device-driver code are real parts of the present system.
The ring-3 driver work is experimental and does not yet replace those paths.

## Current implementation

| Area | Implemented today | Important limits |
| --- | --- | --- |
| Boot and CPU | Limine boot, x86-64 long mode, UEFI and legacy-BIOS build/test paths | QEMU/TCG is the main verification environment; physical-machine coverage is limited. |
| Memory | Physical frame allocator, kernel heap, owned page tables, per-process address spaces, mapping protection and guard pages | No SMP memory-management model; device and DMA isolation are incomplete. |
| Objects and handles | Kernel object manager, reference counting, per-process handles and rights checks | Not every kernel resource is represented by an object yet. |
| Capabilities | Revocable capability objects, rights reduction and capability checks | The process authority mask is an interim policy mechanism; it is not a complete least-privilege policy. |
| Scheduling | Round-robin kernel-thread scheduler, blocking waits and timer-driven preemption | Single CPU. Ring-3 code is preempted; kernel execution on behalf of a process is not generally preempted. |
| IPC | Synchronous rendezvous channels between threads/processes | Messages carry one 64-bit word. Handles can be inherited at process spawn, but cannot yet be transferred over a channel at runtime. |
| Processes | Static ELF64 ring-3 programs, asynchronous spawn/wait, process address-space switching, shared-memory regions | Process lifecycle and resource management remain limited; see [processes](28-processes.md). |
| Filesystems | ext4 read/write root filesystem; FAT32 and AHCI paths have narrower read-only support | No complete partitioned storage stack or general-purpose installer/storage service. |
| Networking | e1000, Ethernet, ARP, IPv4, ICMP, UDP, DNS, DHCP, TCP client/listener and plain HTTP client | No HTTPS in the browser/HTTP client, no sockets API, and several protocol limitations remain. |
| Graphics | GOP framebuffer, virtio-GPU 2D resource/scanout/flush path, desktop compositor with layers and damage tracking | QEMU-tested path; no general GPU acceleration or mature graphics API. |
| Input | PS/2 and UHCI HID input feed the input-device subsystem | EHCI is handoff-only, xHCI is discovery-only, Apple top-case support is a probe, and hardware validation remains incomplete. |
| Driver experiments | Device-region capabilities, shared memory and a one-shot ring-3 virtio-blk experiment | No complete persistent userspace driver service model, no IOMMU protection. Ring-3 interrupt delivery (8259 lines) and port I/O ranges exist, QEMU only (docs/38, docs/39). |

See [ROADMAP.md](../ROADMAP.md) for milestone status and exit criteria. The
subsystem documents linked below contain implementation details and test scope.

## Object and handle model

Helix has a kernel object manager. Objects have types, references and
operations; processes hold opaque handles to objects with explicit rights.
Handles are meaningful in the owning process's table and are not raw pointers.

Implemented examples include channels, capability objects, device regions and
input-device objects. Shared memory is represented through device-region
objects and mapped into processes. The object model is a core design direction,
but it is not accurate to say every resource in the current kernel is already
an object.

## Capabilities and authority

Capability objects can grant a subset of an object's rights and can be revoked.
Derivation can only reduce rights. Channel and device-region operations check
handle rights.

Ring-3 syscalls also use a pledge-style per-process authority mask. A child
inherits its creator's mask and can narrow it with `SYS_PLEDGE`; it cannot
widen it. Processes currently begin with the full mask, so the mechanism does
not mean applications are confined by default. Some ambient operations remain
outside the mask or have other limitations. See
[the syscall authority audit](37-syscall-audit.md).

## Scheduling and processes

The kernel has a single-CPU round-robin scheduler. Kernel threads are
preempted by the timer, and ring-3 processes are now timer-preempted as well.
The timer path switches away from a process while it is in user mode. System
calls and other kernel code executing on behalf of a process remain
non-preemptible.

Processes are loaded from static x86-64 ELF64 executables. The current
process API includes asynchronous spawn and wait, inherited handles, and
shared-memory regions. It is not a POSIX process model: there is no fork,
signals, process groups or runtime channel-handle transfer.

## IPC and driver direction

Channels provide synchronous rendezvous message passing. A message currently
contains one 64-bit word. Handle inheritance is supported when a process is
spawned, subject to DUPLICATE and rights-subset checks; handles cannot yet be
passed over an already-open channel.

The kernel still contains the working storage, network and USB drivers.
`/bin/blksvc` demonstrates a ring-3 service protocol backed by private RAM,
not hardware. `/bin/vblkdrv` programs a QEMU virtio-blk device from ring 3
using granted register and DMA-region handles, then exits. It is a one-shot
test driver, not a persistent registered block service. Without an IOMMU,
device DMA is not isolated from arbitrary physical memory.

## Userspace and compatibility

Native applications are static ELF64 programs linked against `libhelix` and a
small freestanding C library subset. This is not yet a complete POSIX libc.

The Linux/BSD runtime directories contain syscall-number tables and ELF-loader
scaffolding, not a working Linux/BSD executable launch path. The Linux
compatibility directory contains an initial set of compatibility headers and
a self-test source; it does not yet run upstream Linux drivers.

The Mac/Darwin and DoneJS directories are experimental compatibility projects.
Their parsers, translators, built-in examples and hosted tests must not be
interpreted as proof that arbitrary macOS or DoneJS applications run on Helix.

## Subsystem notes

- [Vision](00-vision.md)
- [Boot](01-boot.md)
- [Paging and interrupts](04-paging-interrupts.md)
- [Object manager](05-object-manager.md)
- [Capabilities](06-capabilities.md)
- [Linux driver compatibility research](08-linux-compat.md)
- [Networking](10-network.md)
- [Graphics](12-graphics.md)
- [Concurrent processes](28-processes.md)
- [Device capabilities](29-device-capabilities.md)
- [Ring-3 virtio-blk experiment](30-ring3-driver.md)
- [FPU state](31-fpu-state.md)
- [Shared memory](33-shared-memory.md)
- [Input subsystem](34-input-subsystem.md)
- [USB and hardware audit](35-input-usb-audit.md)
- [Syscall authority audit](37-syscall-audit.md)
