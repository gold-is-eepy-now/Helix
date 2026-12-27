# 39 - Port I/O for ring 3 (M10, Phase C slice 2)

Status: works under QEMU/TCG only (`iotest` in `make test`). No real driver uses it yet.

## What exists
- **I/O-port capability** (`kernel/src/ioport.c`, `OBJECT_TYPE_IOPORT`): a range `[base, base+count)`.
  Only kernel code creates one; a process gets a handle at spawn, with READ and/or WRITE.
- **`SYS_IOPORT_IN` (50)** `(handle, offset, size)` returns the value read, or -1 (UINT64_MAX).
  Needs READ. **`SYS_IOPORT_OUT` (51)** `(handle, offset, size, value)` returns 0 or -1. Needs WRITE.
  `size` is 1, 2 or 4; `offset` counts from the start of the range.
- **Why syscalls, not the TSS permission bitmap:** a ring-3 `in`/`out` faults (no I/O privilege, no
  bitmap). The kernel does the access after checking the handle's rights and the range. That is one
  system call per access, which is fine for control registers and slow for bulk data.
- **Reserved ports:** the kernel refuses to create a range that overlaps the 8259 PICs (0x20-0x21,
  0xA0-0xA1), the PIT (0x40-0x43), the PIC edge/level register (0x4D0-0x4D1) or PCI configuration
  (0xCF8-0xCFF), or that is empty or runs past 0xFFFF.

## Evidence
`/bin/iotest` holds the CMOS index and data ports (0x70-0x71). Selecting RTC registers 9 and 8 and
reading 0x71 gives the year and month the kernel read itself first. Refused: a read or write one
port past the range, an offset that would wrap, a 2-byte access at the last port, a size of 3, a
handle to a channel, an unknown handle, and a write through a READ-only handle. The kernel side also
checks that ranges over the PIC, PIT and PCI configuration, past 0xFFFF and empty ones are refused.

## What this does not give you
- Index/data port pairs are not atomic across two syscalls: another thread using the same pair
  (the kernel's own RTC read, for instance) can interleave. A holder that needs atomicity must be
  the only user of the range.
- The year/month comparison could match by coincidence; the test shows plumbing, not RTC accuracy.
- No real driver is converted yet; nothing grants port ranges outside the test.
- No DMA isolation. A device a driver controls through ports can still reach any memory.
- Hand-written glue; no existing code was adapted (the pattern is small and I found no
  permissively licensed code for this capability model).
