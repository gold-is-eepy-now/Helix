# 40 - A block service in ring 3 (M10, Phase C slice 3)

Status: works under QEMU/TCG only (`rsvc` in `make test`). A service shape, not a service framework.

## What exists
- `/bin/vblkdrv` started with a fifth argument-pair (`serve`, the index of an inherited channel
  handle) finishes the virtio handshake as before and then, instead of its self-test, answers block
  requests on that channel. It uses only capabilities it was given: the device registers, the DMA
  buffer, the interrupt line and the channel.
- Protocol: the one `/bin/blksvc` uses (a channel carries one 64-bit word; a sector is 64 words).
  Request word `op << 60 | lba` (1 read, 2 write, 3 quit); status 0 accepted, 1 refused (unknown op
  or lba past the end of the real disk), 2 device error; a read is followed by 64 words, a write by
  64 words from the client and a final status.
- The kernel shell command `rsvc` spawns the driver with the four capabilities and is the client:
  it reads sector 5 (the host's marker), writes and reads back sector 20 (the host checks it afterwards from the disk file), checks a read past the end
  and an unknown operation are refused, checks the service still works, and quits it. The driver
  resets the device and exits 0.

## Registered by name (0.5.131)
- The driver registers its channel handle as `blk0` (ceiling READ|WRITE) once the device handshake is
  done, and checks that registering the same name again is refused. `rsvc` no longer uses the channel
  it created: it polls `service_lookup("blk0")` (up to 10 s), checks the object is that channel and the
  ceiling is READ|WRITE, and talks over what the registry returned.
- Before the start `rsvc` checks nothing is registered under `blk0`. After the driver is gone it checks
  the name is gone and the registry count is back to what it was: a clean quit withdraws the name
  itself; after a crash the kernel drops it because the driver was a spawn-started process (docs/43).
  A negative control (owner cleanup disabled) makes the crash-run check, the object count and the next
  run's start check fail.
- The channel handle given to the driver needs DUPLICATE and also INSPECT: the register call reads the
  handle's rights with `handle_inspect`, which needs INSPECT. `svctest` never showed this because it
  holds every right. This is a requirement of the existing syscall, left as it is.
- Still true: it is the kernel shell that looks the name up, so this exercises the registry and the
  owner cleanup with a real driver but does not yet show a second ring-3 client. No supervisor, no
  restart, one name.

## What this does not give you
- One client at a time, and the client is kernel code, not a ring-3 process. Since 0.5.131 the
  client finds the channel by name (below), but the kernel shell still creates it and hands it to
  the driver at spawn, and nothing but the kernel shell looks the name up yet.
- No automatic restart: if the driver dies, the client times out (5 s) and that is all. The kernel shell command `rsvc recover` shows a manual recovery and restart (docs/42-crash-recovery.md).
  After a failed run the DMA frames are deliberately leaked (the device may still use them).
- A sector costs 64 channel round trips: this is a protocol demonstration, not a fast path.
- A device error after a request was accepted reports status 2 for a write and for a read (the
  read data is then not sent); the client only handles the success path in `rsvc`.
- Hand-written glue on top of the existing `blksvc` protocol; no outside code was used.
