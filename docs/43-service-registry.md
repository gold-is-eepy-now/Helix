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

## Honest limits

- **No authority check.** Any process can register, look up or unregister any name: there is no
  `AUTH_*` bit for services yet (adding one changes `AUTH_ALL`, which `authtest` depends on).
  A hostile process could unregister or squat on a name. This is the main thing to fix before
  anything shipped depends on it.
- No owner tracking: names are not removed when the registrant exits. Whoever recovers a dead
  service must unregister it by hand (the kernel shell cannot yet; ring-3 programs can).
- No notification when a name appears or changes; a client that fails a lookup must retry.
- A flat namespace of eight names; no hierarchy, no per-user names.
- The block service (`rsvc`) does not use the registry yet; the kernel shell still hands it
  its channel at spawn.
