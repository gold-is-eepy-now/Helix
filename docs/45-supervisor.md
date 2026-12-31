# 45 - A supervisor for the block driver (M10, Phase C slice 7)

Status: works under QEMU/TCG only (`rsvc supervise` in `make test`). A first supervisor, not a
service manager.

## What exists
- `rsvc supervise` (kernel shell) runs a `sup_t` that owns the ring-3 block driver's capabilities and
  process. A client call (`sup_call`) sends one request. If the reply does not come, the supervisor
  decides what happened:
  - the driver's name `blk0` is gone: the driver died (the kernel drops a dead spawn-started process's
    names, docs/43). The supervisor reaps it, stops the device's DMA (`virtio_quiesce`), frees the
    frames, starts a new driver, waits for it to register and retries. Each call has a restart budget.
  - the name is still registered: the driver is alive but silent (hung). The call returns -2. There
    is no kill call yet, so the supervisor cannot stop it. This branch is written but **not tested**.
- Checked by the command (and by 9 checks in `tests/shell-test.py`):
  - A: read OK, the crash hook kills the driver (no restarts allowed: the call fails and the name is
    gone), the next request restarts the driver by itself and is answered with the right data
    (restarts = 1), a refused request (lba past the end) is an answer and costs no restart, and the
    restarted driver quits cleanly with exit 0.
  - B: a request that kills the driver every time stops after 2 restarts; the last dead driver is
    reaped and its device stopped (exit 4110, a page fault).
  - Frames, objects and registry names are back to their starting values after both scenarios.
- Negative control: with the quiesce skipped, the dead drivers' DMA frames stay leaked and the last
  check fails (16 frames, four crashed drivers).

## What this does not give you
- No hung-driver recovery (above). No kill primitive, no watchdog timer.
- It is a command, not a background service: the supervisor runs while `rsvc supervise` runs, and the
  client is the same kernel-shell code. No ring-3 client, no boot-time start.
- One service, one name, a fixed restart budget per call, no back-off.
- The start-up steps repeat those in `rdrv_once` (commands.c) on purpose, so the older tested paths
  were not touched. They should be merged later.
- Hand-written glue; no outside code was used.
