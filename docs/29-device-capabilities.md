# 29 - Device capabilities (M10)

Status: first slice, tested under QEMU/TCG only (kernel shell `devtest`, run by `make test`).

## What exists
- **Device region** (`kernel/src/device.c`): an `OBJECT_TYPE_DEVICE_REGION` object holding a
  physical base, a length (both page multiples) and whether the pages are uncached. Its own object
  type, so a handle to any other device object is never read as a region.
- **`SYS_DEVICE_MAP(handle, va, pages, writable)`** (44): maps the first `pages` pages of the region
  at `va` in the caller. Needs READ on the handle, and WRITE when `writable`. Refused for: an
  unaligned `va`, a range outside the device window (0x20000000..0x30000000), a range whose
  endpoint would overflow, more pages than the region has, a range already mapped, a handle of
  another type, or an unknown handle. The kernel checks the start address and compares the mapping
  length with the remaining window size, avoiding wraparound from a high user address into the
  allowed range. Pages are user, non-executable, and cache-disabled for registers. Frames belong to
  the device: process exit frees page tables only, not the mapped frames.
- **`SYS_DEVICE_INFO(handle, out)`** (45): writes `{physical address, length}` of the region. Needs the
  INSPECT right, so a handle granted only READ/WRITE can map memory and never learns where it is.
  A driver needs the address to give a device. `devtest` checks it against the kernel's value on
  four physically contiguous pages (a DMA-style buffer) and that a handle without INSPECT, a bad
  output pointer and a non-region handle are refused.
- **Granting**: ring 3 cannot create a region or name a physical address. Kernel code creates one
  and hands a process its first handle with `usermode_spawn_async_from` (the handle comes from a
  kernel-side table, with a rights subset). `/bin/devtest` shows the three cases.
- **Raw calls closed**: `SYS_ALLOC`, `SYS_FREE`, `SYS_MAP`, `SYS_UNMAP`, `SYS_THREAD_CREATE` and
  `SYS_THREAD_EXIT` took kernel pointers or raw physical addresses and could be called from ring 3.
  They now fail there (they are still used by kernel threads). Before this, a user program could
  map any physical frame or start a thread at an address of its choice in ring 0.

The first real user of these calls is `/bin/vblkdrv` (docs/30-ring3-driver.md).

## What `devtest` proves, and what it does not
- A read-only handle on the virtio-blk common configuration page lets a ring-3 process read the
  device status register and see 0x0F, which is real device state (QEMU's model), while a writable
  mapping with that handle is refused.
- A read-write handle on a RAM page lets the process write, and the kernel sees the data.
- The MMIO case passes a high canonical address whose one-page endpoint would wrap to zero;
  `SYS_DEVICE_MAP` refuses it before touching the shared kernel page tables.
- It does not show that a driver can run in ring 3: there is no DMA memory, no port I/O
  (interrupt delivery came later: docs/38), and no IOMMU. A ring-3 driver that can program a DMA-capable device can make the
  device read or write any memory, so isolation against a hostile driver is NOT provided yet.
- Not tested on real hardware.

## Found on the way
`object_create` only accepted types up to `OBJECT_TYPE_CAPABILITY`, so `device_create()` and other
callers using `OBJECT_TYPE_DEVICE` get NULL today. That is unchanged; only `DEVICE_REGION` was added
to the allowed set. Whether to open the rest is a separate decision.
