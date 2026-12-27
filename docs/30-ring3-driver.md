# 30 - A virtio-blk driver in ring 3 (M10)

Status: works under QEMU/TCG (`rdrv` in `make test`, plus a host-side check of the disk file). Not
run on real hardware, not run under KVM.

## What runs where
- **Kernel** (`rdrv` in `kernel/src/commands.c`, `virtio_probe_layout` in `virtio.c`): finds the
  *second* virtio-blk device (the kernel's own driver opens only the first), turns on its PCI memory
  decoding and bus mastering, allocates four contiguous pages, and starts `/bin/vblkdrv` with two
  capabilities: the register BAR (READ|WRITE) and the 4-page buffer (READ|WRITE|INSPECT). It maps
  nothing of that device itself and never resets or configures it.
- **`/bin/vblkdrv`** (`userspace/bin/vblkdrv.c`): maps both regions (`SYS_DEVICE_MAP`), learns the
  buffer's physical address (`SYS_DEVICE_INFO`), then does everything a driver does: reset, the
  virtio 1.0 feature handshake, queue 0 setup (descriptors, avail and used rings inside the buffer),
  enable, DRIVER_OK, reads the capacity, issues requests (3-descriptor chains: header, 512 bytes of
  data, status byte), rings the doorbell and polls the used ring. It resets the device before it
  exits so the kernel can reuse the buffer.

## Evidence
- 17 checks printed by the driver, matched by the harness (handshake, queue, capacity 2048, a read
  of the marker sector the host wrote, a write and read-back, an error status for a read past the
  end, the device still working after the error, reset on exit).
- After QEMU exits the harness reads the disk file: sector 9 holds the driver's pattern, sectors 8
  and 10 are zeros and the marker sector is unchanged. That is evidence from outside the guest that
  the data really crossed the ring-3 driver's DMA.
- Negative control: pointing the write's data descriptor at the wrong address fails the read-back
  check, the driver's PASS, and the host-side sector 9 check.

## What this does not give you
- **No isolation against a hostile driver.** There is no IOMMU here: a driver that writes a wrong
  address into a descriptor can make the device read or write any physical memory. The capability
  model limits what a driver can *map*, not what the device it programs can *DMA to*.
- **Polled unless it holds an interrupt capability** (docs/38). Without one, ring 3 receives no interrupts, so the driver spins on the used ring with a bound
  (the driver gets no interrupts of its own). Since 0.5.117 the timer preempts it, so other ring-3
  processes do run while it spins; the bound is still an iteration count, not a time.
- **Not a service yet.** `vblkdrv` runs one fixed script and exits. It does not register a block
  device or serve other processes. Putting the `blksvc` channel protocol in front of it is the next
  step, and it is slow (64 one-word messages per sector) until ring 3 has shared memory.
- The kernel's `vblk1` driver is unchanged and still kernel-resident.
- Only a device the kernel hands over this way; no discovery or hot-plug for processes.
