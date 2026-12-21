# 37. Ring-3 syscall authority audit (0.5.105)

Status: the audit (sections 1-4) was read from the source. **Update 0.5.105:** an
authority mask now gates the file, network, input, spawn and `OBJECT_COUNT`
calls; see "Implemented in 0.5.105" at the end. The tables below describe the
state **before** that change. Findings below come from reading
`kernel/src/syscall.c`, `syscall_fs.c`, `syscall_net.c` and `ufile.c`. A row
that says "no check" means no check was found in those files; it is not a
claim that nothing else stops the call.

Phase F of the stabilisation task asks for least privilege and tests that prove
denial. This is the baseline that work starts from.

## How authority works today

There is **no general gate** in the syscall dispatcher. Each handler guards
itself, and the guards are of three kinds:

1. **Refused from ring 3** (`kernel_only_call()` or a hard `return UINT64_MAX`):
   the call exists for the kernel only.
2. **Handle rights**: the caller must hold a handle in its own per-process table
   (`uhandle.c`) with the needed rights. This is the capability model.
3. **Ambient authority**: the handler checks arguments only. Any ring-3 process
   may call it.

Kind 3 is the gap. Helix's native design is capability-based, but the calls
below behave like Unix: whoever runs may use them.

## Per-syscall findings

| # | Call | Authority today | Verdict |
| --- | --- | --- | --- |
| 2-7 | ALLOC, FREE, MAP, UNMAP, THREAD_CREATE, THREAD_EXIT | refused from ring 3 | ok |
| 11 | HANDLE_CREATE | hard-disabled | ok |
| 15, 16, 18, 19 | OBJECT_LOOKUP / RELEASE / CREATE / RETAIN | hard-disabled | ok (object ids are not capabilities) |
| 9, 10, 38 | CHANNEL_SEND / RECV / CREATE | handle rights, `usermem_valid()` on buffers | ok |
| 12-14 | HANDLE_CLOSE / DUPLICATE / GET | own handle table, rights checked | ok, not re-audited for DUPLICATE rights narrowing |
| 44, 45 | DEVICE_MAP, DEVICE_INFO | handle rights (INSPECT for INFO) | ok |
| 46 | SHM_CREATE | 256-page cap per call, 16 MiB global cap | bounded, but any process may create (resource, not authority, issue) |
| 17 | OBJECT_COUNT | **no check** | information leak: any process learns kernel object counts |
| 22 | READ_INPUT | **no check** (`input_getchar`) | any process can read the keyboard, including other users' sign-in |
| 26 | DEBUG_WRITE | **no check**, at most 256 bytes | any process can write the console |
| 20, 21, 27-35 | READ, WRITE, OPEN, CLOSE, LSEEK, STAT, LISTDIR, MKDIR, UNLINK, RMDIR, TRUNCATE | **no check**: path based, no uid, no capability | any process can read, write, delete anything on the ext4 root, including `/etc/users` (password hashes) |
| 36, 37 | NET_PING, NET_RESOLVE | only `net_ready()` and argument sanity | any process has network access |
| 25, 42, 43 | EXECVE, SPAWN, WAIT | **no check** on which path; SPAWN takes an `inherit`/`rights` mask | any process can start any binary; the WAIT handler passes the pid straight to `usermode_wait` with no parent check in `syscall.c` |
| 24 | BRK | bounded by the process heap limit | ok |
| 39-41 | SLEEP_MS, UPTIME_MS, TIME | none needed | ok |

## What this means

- **The capability architecture is real for channels, shared memory and device
  regions**, and those paths have tests that prove denial (`chantest`,
  `shmtest`, `devtest`).
- **It is not real for files, network, input or spawning.** A ring-3 driver
  service or any compromised program can read `/etc/users`, sniff keystrokes,
  and delete files. The accounts system (`/etc/users`, `su`) is enforced only
  in the kernel shell and the sign-in screen, not on syscalls.
- **No test currently proves denial for any of the ambient calls**, because
  they cannot be denied.

## Gaps ranked by risk

1. **File syscalls: no per-process authority.** Highest impact: password
   hashes and every binary are writable by any process.
2. **READ_INPUT: global keyboard.** Any program can capture sign-in.
3. **NET_PING / NET_RESOLVE: ambient network.**
4. **SPAWN / EXECVE / WAIT:** no restriction on path; WAIT on non-children.
5. **OBJECT_COUNT:** small leak, trivial to close.
6. **Handles cannot be sent over a channel at run time** (only at spawn), which
   blocks driver-service designs and is a prerequisite for Phase C.

## Proposed order of work (not started)

Smallest changes first, each with a test that proves denial:

1. `OBJECT_COUNT` and `DEBUG_WRITE`: refuse unless the process holds a right.
2. A per-process authority mask set at `SPAWN` time and only ever narrowed by a
   child (bits for FILE_READ, FILE_WRITE, NET, INPUT, SPAWN). The kernel shell
   and `/bin/init` start with all bits; children inherit a subset.
3. Check the mask in the file, network, input and spawn handlers.
4. Later: replace the mask with real handle-based capabilities once handle
   transfer over channels exists.

Step 2 adds a field to `proc_t` and needs a way to pass the mask at spawn. The
existing `SYS_SPAWN` arguments are (path, argv, envp, inherit, rights), but
`rights` there is the rights mask for the one inherited handle (checked as a
subset of the caller's), not a process authority mask, so it cannot be reused
as is. The mask could be inherited implicitly (child = parent, narrowed by an
explicit new call) to avoid changing the existing ABI. That design is not
decided; no syscall number may change silently.

## Implemented in 0.5.105 (QEMU/TCG only, no /dev/kvm)

Source: OpenBSD `pledge(2)` (ISC; `kern_pledge.c`, `pledge.h`), adapted as a design
and its "only permit reductions" rule. Attribution and licence text are in
`third-party/NOTICE` and the header of `kernel/src/authority.h`. Helix glue (mine,
not from OpenBSD): the bit set, the dispatcher table, the denial counter and
`SYS_PLEDGE`.

- `proc_t` holds an `authority` mask (`AUTH_RPATH`, `WPATH`, `CPATH`, `INET`,
  `INPUT`, `PROC`, `INFO`). A new process gets its creator's mask; kernel
  threads hold all bits.
- `syscall_dispatch` checks one table (`authority_needed`) before any handler;
  `SYS_OPEN` is checked in its handler because the flags decide read or write.
- New call `SYS_PLEDGE` (47, appended; no existing number changed): keep only
  the given bits. A request for a bit the process lacks fails and changes nothing.
- Tested by the kernel shell `authtest` and `/bin/authtest`: calls that work
  before narrowing fail after; widening is refused; a child starts narrowed; the
  kernel counted exactly eight refusals. A scratch build with the check forced
  open fails the test, so the test can detect the bug.

**What this does not do.** Every process still starts with all bits. `/bin/init`,
`/bin/sh` and every program they start are still unrestricted, so no shipped
program is confined yet and `/etc/users` is still readable and writable by default.
The mask is a mechanism; a policy that applies it is the next step. It is path
independent (a process with `RPATH` can read any file), `WAIT` is still not limited
to children, `DEBUG_WRITE` is still ungated, and the mask is a stopgap for
handle-based capabilities. Not run on hardware.
