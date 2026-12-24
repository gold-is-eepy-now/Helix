# Native driver framework and experiments

The `drivers/` directory is part of Helix's native driver-framework work.
The current system is **not yet a complete isolated userspace-driver
architecture**. Several experiments demonstrate pieces of the intended model;
the working production paths for the current build still include in-kernel
drivers.

## What exists

- The kernel has a native `driver_t` registration interface and block-device
  objects. The ramdisk and selected in-kernel drivers use kernel-side code.
- Device-region objects and `SYS_DEVICE_MAP` / `SYS_DEVICE_INFO` let a
  process map a kernel-granted MMIO or DMA region subject to handle rights.
- `SYS_SHM_CREATE` creates shared-memory regions that can be mapped by a
  process and inherited by a child with a reduced rights set.
- `/bin/blksvc` is a ring-3 channel service with a 16-sector RAM-backed disk.
  It demonstrates a service protocol and address-space separation; it does
  not control hardware.
- `/bin/vblkdrv` is a QEMU/TCG-tested, one-shot ring-3 virtio-blk driver
  experiment. The kernel grants it a device-register region and a contiguous
  DMA buffer. It negotiates the device, performs test I/O, verifies results
  and resets the device before exiting. It does not register a persistent
  block device or serve clients.

See [the device-capability notes](../docs/29-device-capabilities.md),
[the ring-3 driver experiment](../docs/30-ring3-driver.md) and
[shared memory](../docs/33-shared-memory.md) for exact interfaces and limits.

## What is not implemented

- A persistent userspace driver service manager and device discovery lifecycle.
- Runtime transfer of handles over channels.
- Interrupt delivery to ring-3 drivers.
- IOMMU-backed DMA isolation. A device programmed by a userspace driver can
  still DMA outside the memory region the process itself can map.
- A general DMA allocation/mapping API, port-I/O capability and a complete
  device-control capability policy.
- Hardware validation of the ring-3 virtio driver experiment.

The ring-3 virtio test is therefore evidence that a userspace process can
program one QEMU device through explicitly granted mappings; it is not evidence
that hostile drivers are safely sandboxed.

## Design direction

The long-term goal is to run suitable drivers as restricted userspace services,
with only the device and memory capabilities they need, and to expose devices
to clients through Helix objects and channels. The kernel will retain
mechanisms that require privilege or tight integration.

Linux/BSD driver compatibility is a separate future track. See
[../docs/08-linux-compat.md](../docs/08-linux-compat.md). The current native
driver experiments do not imply that upstream Linux or BSD drivers can run.
