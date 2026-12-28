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

## What this does not give you
- There is no service registry or name lookup: the kernel shell hands the channel over at spawn.
  Handles still cannot be sent over a channel at run time, so a second client cannot find it.
- One client at a time, and the client is kernel code, not a ring-3 process.
- No automatic restart: if the driver dies, the client times out (5 s) and that is all. The kernel shell command `rsvc recover` shows a manual recovery and restart (docs/42-crash-recovery.md).
  After a failed run the DMA frames are deliberately leaked (the device may still use them).
- A sector costs 64 channel round trips: this is a protocol demonstration, not a fast path.
- A device error after a request was accepted reports status 2 for a write and for a read (the
  read data is then not sent); the client only handles the success path in `rsvc`.
- Hand-written glue on top of the existing `blksvc` protocol; no outside code was used.
