# virtio-blk

The virtio block device is QEMU's paravirtual disk. Helix drives it with
`kernel/src/virtio_blk.c`, on the same virtio 1.0 PCI transport that virtio-gpu uses
(`kernel/src/virtio.c`). It registers one block device, `vblk1`, so everything that takes
a block device works on it: the `fat` command today, filesystem mounts later.

## What it does

- Finds the device by PCI ID: `1af4:1042` (modern), then `1af4:1001` (QEMU's default
  transitional device, which also speaks virtio 1.0).
- Negotiates only `VIRTIO_F_VERSION_1`. No optional features.
- Reads the capacity (in 512-byte sectors) from the device configuration, and registers
  `vblk1` with that many 512-byte blocks.
- Polls for completion. There are no interrupts.

## How a request works

Each request is a chain of two descriptors:

| Direction | Read request | Write request |
|-----------|--------------|---------------|
| Device reads | 16-byte header | 16-byte header + 512 bytes of data |
| Device writes | data + 1 status byte | 1 status byte |

The transport copies through one 4 KiB bounce buffer, so a request is capped: a read carries
at most 5 sectors, a write 1. `blk_read` and `blk_write` split larger transfers into several
requests. A status byte other than 0 stops the transfer, and the call returns how many
sectors had completed.

Bounds are checked first: a read or write that starts at or runs past the last sector
returns 0 and sends nothing to the device.

## Limits (on purpose)

One device (the first found), one queue, one request in flight, polled, not safe for
concurrent callers. No flush, because `VIRTIO_BLK_F_FLUSH` is not negotiated: QEMU then
treats the disk as write-through. No read-only flag and no multi-queue.

It runs in the kernel. It is not an isolated driver service: that needs concurrent ring-3
processes (M10).

## Commands

```
vblk                 size of the disk
vblk selftest        write patterns to the last 8 sectors, read them back, restore them
fat vblk1 info       the FAT32 volume on it, if it has one
```

The selftest reads 8 sectors (two requests: 5 and 3), writes them with one 5-sector call and
three single-sector calls, reads them back, restores the originals and compares, then checks
that two out-of-range reads are refused. It changes the disk only if the machine fails
part-way.

## A bug the transport had

`virtio.c` used to give each BAR a fixed virtual window chosen by BAR number. Two virtio
devices both use BAR 4, so the second would have remapped the first's registers onto itself.
Each mapping now takes the next free window, and the window base moved so it no longer
overlaps the Intel LPSS window. `tests/shell-test.py` runs with virtio-gpu and virtio-blk
together; with the old behaviour the virtio-blk checks fail.

## Testing

`tests/shell-test.py` attaches a second FAT32 image (label `VIRTIOFAT`, different file
contents from the SATA one) as `-device virtio-blk-pci,disable-legacy=on` and checks the size,
the volume label, a checksum of a 100000-byte file against the host, the selftest, and that
the volume and virtio-gpu still work afterwards. Run under QEMU/TCG only: not on real hardware,
and not with KVM.
