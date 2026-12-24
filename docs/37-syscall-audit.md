# 37 — Ring-3 syscall authority audit

**Current status:** a pledge-style per-process authority mask is implemented,
but it is an interim mechanism rather than a complete least-privilege policy.
The syscall dispatcher checks the required authority for selected operations;
`SYS_OPEN` is checked separately because its flags determine the requested
access.

## Authority model in the current code

The authority bits are defined in `kernel/src/authority.h`:

| Bit | Meaning |
| --- | --- |
| `AUTH_RPATH` | Path-based read/open, stat and directory listing |
| `AUTH_WPATH` | Path-based write/create/truncate |
| `AUTH_CPATH` | Directory creation and path removal |
| `AUTH_INET` | Network ping and DNS resolution |
| `AUTH_INPUT` | Reading console input |
| `AUTH_PROC` | Spawn, exec and wait |
| `AUTH_INFO` | Object-count information |

A new process inherits its creator's authority mask. `SYS_PLEDGE` (47) may
only remove bits; attempts to add authority are refused. The dispatcher uses
`authority_needed()` in `kernel/src/syscall.c` for stat/listdir, truncate,
mkdir/unlink/rmdir, network, input, spawn/exec/wait and object-count calls.
Open is checked in its handler according to its flags.

## Important limitations

- Processes currently start with the full `AUTH_ALL` mask unless their creator
  has already narrowed it. The kernel does not yet apply a least-privilege
  policy to every shipped program by default.
- The mask is path-class authority, not object-specific file capabilities.
  A process with read-path authority can read any path that the filesystem
  handler permits; it is not a per-file access-control system.
- `SYS_DEBUG_WRITE` is not covered by the authority mask and can still write
  to the console.
- `SYS_SHM_CREATE` is bounded by per-call and global resource limits, but is
  not gated by a dedicated authority bit.
- `SYS_WAIT` is authority-gated, but the current process model does not
  enforce parent-child ownership for every wait request.
- Handles cannot be transferred over an established channel. Handle
  inheritance currently occurs at process spawn.
- The authority mask supplements handle rights; it does not replace them.
  Channel, device-region and shared-memory paths also rely on handle rights.

## What has been tested

The kernel shell `authtest` and ring-3 `/bin/authtest` exercise narrowing,
refusal to widen, inheritance by children and denial of selected operations
after narrowing. The source describes a negative-control build in which the
authority gate is disabled and the test fails. The documented test environment
is QEMU/TCG; physical-hardware validation is not claimed.

## Next security work

1. Give shipped programs explicit, minimal initial authority masks.
2. Gate debug output and shared-memory allocation where appropriate.
3. Enforce process ownership and lifecycle rules for wait/reap operations.
4. Move filesystem and service access toward object/handle capabilities rather
   than broad path-class authority.
5. Add denial tests for every authority boundary and audit every syscall when
   new handlers are introduced.

The historical pre-mask syscall audit is useful background, but it should not
be read as the current dispatcher state. See `authority.h`, `syscall.c`,
`syscall_fs.c`, `syscall_net.c` and [the process notes](28-processes.md).
