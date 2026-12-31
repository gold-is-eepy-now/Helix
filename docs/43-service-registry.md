# 43. Service registry

Status: QEMU/TCG only (no `/dev/kvm`). Hand-written Helix glue (`kernel/src/service.c`); no
third-party code. The table is tiny and no permissively licensed code for it was looked for beyond
the earlier Phase C search, so this is generated code, and says so.

## What it is

Until now a ring-3 process could only get a service's channel from whoever spawned it
(docs/41 added passing one later over a channel you already hold). The registry gives a
capability a **name**: one process publishes a handle under, say, `blk.disk1`, and any other
process can ask for it by name. This is what a supervisor and automatic restart will build on:
a restarted service re-registers the same name and clients look it up again.

Three syscalls (numbers 54-56, appended; no existing number changed):

| Call | Meaning |
| --- | --- |
| `SYS_SERVICE_REGISTER` (54) `(name, handle, rights)` | publish the capability in `handle`; the caller keeps its handle |
| `SYS_SERVICE_LOOKUP` (55) `(name, rights)` | new handle to it with `rights`, or -1 |
| `SYS_SERVICE_UNREGISTER` (56) `(name)` | remove the name |

## Rules (the capability part)

- Registering needs DUPLICATE on the handle, and `rights` must be a non-empty subset of the
  rights the handle holds. That subset is a **ceiling** stored with the name.
- A lookup asks for a non-empty subset of the ceiling. Nobody can get more than the registrant
  chose to publish, and the registrant could never publish more than it held.
- Names are 1-23 characters from `a-z 0-9 . _ -`. A taken name is refused, not replaced.
- Eight names at most. The registry keeps its own reference to the object, so a service object
  lives until it is unregistered even if the registrant exits.

## Tested

`/bin/svctest` (run `svctest` in the userland shell, or `exec /bin/svctest` from the kernel shell)
registers a channel, starts `/bin/svcchild` which holds no handle to it and reaches it only by
name, and checks: a send through the looked-up handle arrives, a read-only lookup cannot send,
lookups above the ceiling, unknown names and bad names fail, registration refusals (taken,
empty, upper case, space, over-long, empty rights, unknown bits, unknown handle, no DUPLICATE,
wider rights), a full table, slot reuse, lookup after unregistering, and that the kernel object
count is back to where it started. All passed under TCG. I did not build a deliberately broken
kernel to confirm each check can fail.

## Authority and ownership (0.5.128)

- **Two authority bits** (authority.h, the pledge-style mask from docs/37): `AUTH_SVCREG` (0x80)
  gates register and unregister, `AUTH_SVCUSE` (0x100) gates lookup. `AUTH_ALL` is now 0x1ff.
  Every process still starts with all bits, so nothing shipped is confined yet; a process that
  calls `pledge` without them can no longer touch names. A refused call returns -1 and leaves the
  table unchanged.
- **Owner tracking.** A name records the pid of the async process (`spawn`) that registered it,
  and `proc_finish` drops every name that pid owns, so a dead service's name no longer lingers.
  `svctest` checks it: a child registers `svc.owned` and exits without unregistering, and the
  parent's lookup then fails. A process started by execve (`exec` from the kernel shell, or a
  program run from the userland shell) has no pid, so its names have no owner and stay until
  unregistered; `svctest` unregisters its own for that reason.

## Honest limits

- The authority bits only help once something drops them. Today every process holds them, so any
  process can still register, look up or unregister any name (the ring-3 test shows the bits
  work when a process narrows itself).
- Owner tracking covers spawn-started processes only (see above). A process that execs a new
  program inherits no ownership.
- Nothing stops one process from unregistering another's name while both hold `AUTH_SVCREG`:
  names are not tied to the registrant's right to remove them.
- No notification when a name appears or changes; a client whose lookup fails must retry.
- A flat namespace of eight names; no hierarchy, no per-user names.
- Since 0.5.131 the block service uses it: `/bin/vblkdrv` registers `blk0` and the `rsvc` client looks
  it up (docs/40-block-service.md). The register call needs INSPECT on the handle as well as DUPLICATE
  (it reads the rights with `handle_inspect`); the driver's channel handle is granted both. The only
  client is still the kernel shell, so no second ring-3 process has looked `blk0` up.
- Checked under QEMU/TCG only. No deliberately broken kernel was built to prove each new check
  can fail.
