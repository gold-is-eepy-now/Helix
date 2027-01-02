# 47 - TCP sockets for ring 3 (Helix Web M1, first slice)

Status: works under QEMU/TCG with the emulated e1000 only. Client connections only. No real NIC.

## Why
Before this, ring 3 could ping and resolve a name and nothing else. A browser, TLS library or
HTTP client in userspace needs to open several connections and wait on whichever has data.

## The call
A socket is a kernel object (`OBJECT_TYPE_SOCKET`) reached through a handle, so rights, handle
passing and `SYS_PLEDGE` apply to it. One system call, **57 `SYS_SOCKET(op, ...)`**, does
everything; no existing number changed. It needs `AUTH_INET`.

| op | arguments | result | handle right |
| --- | --- | --- | --- |
| 1 create | - | handle (READ, WRITE, DUPLICATE, INSPECT) | - |
| 2 connect | handle, IPv4 (first octet high), port, timeout ms | 0, -1 failed, -2 still connecting | WRITE |
| 3 send | handle, buffer, length (1..16384), timeout ms | length, or -1 | WRITE |
| 4 recv | handle, buffer, capacity (at most 4096 per call), timeout ms | bytes, 0 peer closed, -1, -2 nothing yet | READ |
| 5 poll | entries {handle, events, revents}, count (1..16), timeout ms | entries with revents | READ |

- Timeouts are capped at 60 s. A timeout of 0 means "do not wait" for connect, recv and poll.
  After -2 from connect, call it again or poll for `OUT`.
- poll: `IN` 1, `OUT` 2 as requested; `ERR` 4 and `HUP` 8 are reported even if not requested.
  A handle that is not a readable socket reports `ERR`.
- A send that times out or fails breaks the socket: the stream position is unknown.
- Closing the last handle, including by process exit, closes the TCP connection.
- The wrappers are `helix_sock_*` in `userspace/libhelix.h`.

## Changes under it
`net_tcp.c` gained nonblocking forms (`connect_start`, `connect_poll`, `recv_nb`, `status`); the
blocking connect and receive are now loops over them. Limits rose from 4 to **16 connections**
and the receive window from 8 to **16 KiB**. Closing a connection whose peer had already closed
no longer waits a full second for a second FIN.

## Tests
`/bin/socktest <port>` against a small server in `tests/shell-test.py`: refused connect, three
connections at once whose replies arrive in reverse order, try-again and timed receive, 256 KiB
down and 64 KiB up compared by checksum, peer close, rights, kernel-address and wrong-object
refusals, `AUTH_INET`. `socktest <port> slots` opens all 16 and exits without closing, twice.
Negative control: with the destructor not closing, the second run gets 0 connections.

## Not done
- **Send blocks.** There is no send buffer, so a send waits for the acknowledgement, and it holds
  the network lock: other sockets wait behind it. The same applies to close (up to 1 s).
- Waiting is a yield loop in the system call, not a sleep with wake-up: a waiting process uses CPU.
- No listen or accept from ring 3, no UDP sockets, no IPv6, no socket options.
- Not tested: connect to an address that never answers, a reset in mid-stream, two processes
  using sockets at the same time, loss or reordering on the ring-3 path.
- Still no window scaling, SACK or TIME_WAIT; out-of-order segments are dropped.
- Hand-written Helix code. No outside socket layer was looked for or used.

## An unexplained test failure
One `make test` run of this change failed: after `heap` in the userland shell, `exit` was never
reported ("userland shell exits with status 0"), and the kernel-shell checks after it timed out.
The same steps by hand worked, and the next two full runs passed (535 checks), one of them from
`make clean`. No serial transcript of the failing run was kept, so the cause is unknown. That step
comes before any socket check, which does not rule this change out.
