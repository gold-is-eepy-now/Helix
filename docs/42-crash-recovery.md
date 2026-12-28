# 42. Crash recovery for the ring-3 block service

Status: QEMU/TCG only (no `/dev/kvm`), one device, test driver. Hand-written Helix glue; no
third-party code.

## What this slice does

`rsvc recover` (kernel shell) runs the block service from docs/40 and then kills it:

1. It starts `/bin/vblkdrv` in service mode and reads sector 5 through it.
2. It sends operation 4. That is a deliberate test hook in the driver: it writes to address 0 and
   takes a page fault. The kernel ends only that process (the ring-3 fault path from docs/28).
3. The client's wait for the reply times out (1.5 s). That is how a client notices a dead service.
4. The kernel stops the device from doing DMA by clearing the PCI bus-master bit
   (`virtio_quiesce`, read back to check). Only then does it free the 4 DMA frames. Before this
   slice the frames were leaked after any failure, because a device that is still mastering the bus
   could write into frames that had been reused.
5. The kernel's references to the capability objects are released. The IRQ object's destructor
   already masks its line, so the line is quiet until a new object is created.
6. The command starts a fresh driver. It resets the device itself (status 0), re-does the
   handshake, and serves a full client run (read, write, read back, refusals, quit).

It does this twice. The free frame count and the live object count are taken after one ordinary
warm-up run and compared after each crash and each restart; they must match exactly. The warm-up
exists because the very first run grew a pool by 8 frames (seen once); that is a one-off cost,
not a leak, and the repeated rounds are the evidence.

## New C / x86 ideas

- **Bus mastering.** A PCI device can only read or write RAM on its own if the command register's
  bus-master bit is set. Clearing it is the simplest way for the kernel to stop a runaway device
  without knowing anything about the device.
- **Why reset before reuse.** Freed memory goes back to the allocator. A device that still has a
  descriptor ring pointing at it would corrupt whoever gets the frames next.

## Honest limits

- Only a CPU-exception crash is tested. A driver that hangs (loops, or blocks forever) is not
  detected; there is no watchdog.
- No supervisor: the kernel shell command restarts the driver by hand. Nothing restarts it
  automatically and clients cannot reconnect on their own; the new run uses a new channel.
- No service registry, so a client cannot look the service up by name.
- No IOMMU. Clearing bus mastering is a stop, not isolation: until it is cleared a faulty device
  can DMA anywhere.
- A dead driver's in-flight request is lost; the client sees only a timeout.
- Clearing bus mastering does not reset the device. The next driver does that.
- Hardware is not tested at all.

Test: `rsvc recover` in the kernel shell with a second virtio disk attached; `tests/shell-test.py`
checks every line above.
