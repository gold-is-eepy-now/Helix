# 41 - Handle transfer over channels (M10, Phase C slice 4)

Status: works under QEMU/TCG only (`/bin/xfertest` in `make test`).

## What exists
- **`SYS_CHANNEL_SEND_HANDLE` (52)** `(chan, word, timeout_ms, handle, rights)`: like a channel send,
  and the message also carries a capability. Needs WRITE on the channel and DUPLICATE on `handle`;
  `rights` must be a non-empty subset of the rights the handle holds (a capability can be passed on,
  never widened). The sender keeps its own handle.
- **`SYS_CHANNEL_RECV_HANDLE` (53)** `(chan, &word, timeout_ms, &handle)`: receives the word and, if the
  sender attached one, a new handle in the receiver's table with exactly the chosen rights (0 if
  the message carried none). Needs READ.
- **Kernel side:** `channel_send_object_timeout` / `channel_recv_object_timeout`. The sender holds
  its own reference to the object while parked; at hand-over the receiver is given a NEW reference
  (so a sender that times out, or exits, cannot leave a dangling pointer or a leaked reference).
  The receiver's handle is made in the receiver's own context after it wakes, because the hand-over
  can run in either process's thread.
- A receiver that uses the plain `SYS_CHANNEL_RECV` gets the word; the capability is dropped.
- Works for any object type: channels, shared-memory regions, and so on.

## Evidence
`/bin/xfertest` starts `/bin/xferchild` with one channel and then, while both run, sends it: a channel
with read and write (the child writes through it and the parent reads the word), the same channel
read-only (the child's send is refused), a message with a handle to a plain receiver (dropped), and a
shared-memory region (the child maps it, reads the parent's data and writes back). Refused: a handle
without DUPLICATE, rights wider than held, no rights, unknown rights bits, an unknown handle or
channel, a channel without WRITE, a send with no receiver (times out), a receive with nothing to
receive (times out).

## Things to know
- If the receiver's handle table is full the message (word and capability) is lost and the call fails.
- Reference counts were checked by reading the code and by the timeout cases above; there is no
  automatic leak check (no object-count assertion) in this test.
- This is not a service registry. A client still needs some channel to the service to ask for
  one; the kernel shell or a parent must hand the first channel over at spawn.
- A latent hazard found on the way: `helix_syscall` in `userspace/libhelix.h` has no memory clobber,
  so a wrapper that passes pointers as integers must add a compiler barrier (the new receive
  wrapper does; `-O2` had constant-folded the received values to 0 before that). Other wrappers
  that write through pointers were not audited.
- Hand-written glue on top of the existing rendezvous channel and `handle_*` API.
