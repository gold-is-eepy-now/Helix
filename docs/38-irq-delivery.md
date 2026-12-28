# 38 - Interrupt delivery to ring 3 (M10, Phase C slice 1)

Status: works under QEMU/TCG only (`rdrv` in `make test`). Not run on real hardware, not run
under KVM. Not a finished driver framework: see "What this does not give you".

## What exists
- **Interrupt object** (`kernel/src/irq.c`, `OBJECT_TYPE_IRQ`): a capability for one 8259 PIC line
  (1..15). One object per line. Only kernel code can create one; a process gets a handle at spawn
  (`usermode_spawn_async_from`) with READ (wait) and/or WRITE (ack). The line starts masked.
- **ISR path** (`kernel/arch/x86_64/idt.c`): for every non-timer line the handler calls
  `irq_object_fire`. If an object owns the line it counts the interrupt, masks the line at the PIC
  and wakes the waiting thread; then the usual EOI is sent. Masking matters: a level-triggered PCI
  line is still asserted by the device and would re-enter at once.
- **`SYS_IRQ_WAIT` (48)** `(handle, timeout_ms)`: returns how many interrupts were counted since the
  last wait (>= 1), 0 on timeout (capped at 60 s), -1 for a bad handle, a handle of another type or a
  missing READ. One waiter at a time.
- **`SYS_IRQ_ACK` (49)** `(handle)`: unmask the line again (needs WRITE). The driver calls it after it
  has serviced the device. The first ack opens the line.
- **PIC cascade fix** (`pic.c`): unmasking a slave line (8..15) now also unmasks the master's
  cascade input IRQ2. Before, nothing needed this.
- **Level triggering** (`pic_set_level_trigger`, ELCR ports 0x4D0/0x4D1): set when an interrupt object is created. PCI lines are level-triggered; in the 8259's default edge mode a line that is already high gives no new edge.
- **Kernel-polled virtio devices** now set the PCI Interrupt Disable bit: the kernel never reads their ISR byte, so after one completion the line stayed asserted.
- **virtio probe** reports the PCI Interrupt Line and the virtio ISR-status offset.

## Evidence
- `/bin/vblkdrv` (given the third handle by `rdrv`) sleeps in `SYS_IRQ_WAIT` after every doorbell,
  reads the virtio ISR byte (that makes the device drop the line), acks, and checks the used ring.
  Six requests, six interrupts delivered, zero timeouts (PCI line 10 under q35).
  Checks: interrupt calls on a non-interrupt handle are refused; unmask works; every request was
  completed by a delivered interrupt.
- Negative result seen during development: with the line never unmasked, the driver got 0
  interrupts and 6 timeouts and the test failed. That was my bug (first ack missing); it shows the
  test does fail when delivery does not happen. I did not build a deliberately broken kernel
  variant for it.
- Without the interrupt capability (no routable line) `vblkdrv` polls as before.

## A bug the full suite found
The first version passed on a minimal QEMU setup and failed in `make test` (8 checks): the kernel's
own polled virtio-blk had left the shared PCI line asserted, and with the 8259 in edge mode the
ring-3 driver got one interrupt and then five timeouts. Reproduced with `vblk selftest` then `rdrv`
with e1000 and virtio-gpu present. Fixed by the two items above plus a driver loop that tolerates
wake-ups caused by another device. I did not test each fix alone, so I cannot say which one was
necessary.

## What this does not give you
- No port I/O for processes. No DMA request path and no IOMMU: a driver can still make its device
  read or write any memory.
- Wake-up latency was not measured. Interrupts that fire while nobody waits are counted, not queued
  as messages; this is a counter plus wake-up, not a channel message.
- 8259 only. Lines routed only through an IOAPIC or MSI are not covered; QEMU q35 also drives the
  8259 for this device, real machines may differ.
- Only the first spawned holder can wait; no sharing of a line between drivers, and no
  shared-line handling beyond masking.
- A driver that dies while the line is masked leaves it masked (destroy masks it deliberately).
- Not a service yet, no crash recovery, run-time handle transfer arrived later (docs/41).
- The code is Helix glue written for this change (design idea after seL4 IRQHandler and Zircon
  interrupt objects, which are public; no code copied). It is small, and I found no permissively
  licensed code that fits the capability model.
