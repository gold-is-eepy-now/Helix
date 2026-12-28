# 33 — Shared memory between processes

Ring-3 driver services were moving one sector as 64 one-word channel messages. This adds the
missing piece: memory two processes can both see.

## Interface

- `SYS_SHM_CREATE(pages)` (46, `helix_shm_create`) returns a handle to 1..256 pages of zeroed,
  physically contiguous RAM, or -1. The handle holds READ, WRITE, DUPLICATE and INSPECT.
- It is an ordinary device-region object, so `SYS_DEVICE_MAP` (44) maps it and `SYS_DEVICE_INFO`
  (45) reports its physical address (INSPECT only, which a child can be denied).
- A process passes it to a child with `helix_spawn_async(..., handle, rights)`; the child gets a
  subset of the parent's rights, and a handle without DUPLICATE cannot be passed.

## Lifetime

A mapping is not a handle, so the kernel makes a process that maps a region hold a reference to it
until the process exits (`usermode_hold_object`, up to 8 regions per process). The frames are freed
when the last handle is closed and every mapping process has exited. Without that, closing the
creating handle could free memory another process still maps. A global cap of 4096 pages (16 MiB)
stops a loop of creates from exhausting RAM.

## Tests

`/bin/shmtest` (run by the shell suite through `exec /bin/shmtest`) checks size limits, zero fill,
two mappings of one region, data parent to child and back, READ-only and no-INSPECT children, the
DUPLICATE rule, and that a mapping still works after the last handle is closed. The kernel shell
`shm` command prints the live shared pages and the allocator's frame count; the suite runs shmtest
twice and requires the same frame count after both runs. Without the frame free in `shm_destroy`
that check fails (I ran that negative control; my first version of the check only watched a
counter that is updated in the same function, and did not catch it).

## Not done

- Sharing at spawn is no longer the only way: since 0.5.125 a handle can be sent over a channel at run time (docs/41-handle-transfer.md).
- `blksvc` and `vblkdrv` do not use it yet; the next step is a service that moves sectors through it.
- One-way mapping: no unmap syscall, and a process cannot choose where in the window to map beyond
  the existing 0x20000000 window rules. QEMU/TCG only (no /dev/kvm), not tested on hardware.
