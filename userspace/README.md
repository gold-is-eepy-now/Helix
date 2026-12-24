# Native userspace

The kernel embeds a set of static ELF64 ring-3 programs from
`userspace/bin/` into the boot image. At boot, the kernel installs those
programs under `/bin`. The native shell is in `userspace/shell/`; the
freestanding API library and C-library subset are in the top level of this
directory and in `libc/`.

## Native runtime

`libhelix.c` / `libhelix.h` wrap Helix's native syscall ABI. The library is
freestanding and is linked with the subset in `libc/`; it is not a complete
POSIX libc.

The current API includes:

| Area | Examples |
| --- | --- |
| Memory | allocation, mapping, unmapping and `brk` wrappers |
| Handles | get, duplicate, close |
| Channels | create, send, receive |
| Processes | spawn, wait, exit, yield, sleep |
| Shared memory | create a device-region-backed shared-memory object |
| Device regions | map a granted region and inspect its physical address when the handle permits it |
| I/O | console read/write and basic file operations |
| C library | a freestanding subset of string, stdio, stdlib, time and related functions |

The exact syscall numbers, signatures and rights are defined in
`libhelix.h`, `kernel/src/syscall.h` and the subsystem documents. A handle
cannot be created from an arbitrary object ID; user programs receive handles
from kernel setup, channel creation or explicit inheritance.

## Programs embedded in the image

The list of embedded programs is maintained as `USER_BIN_NAMES` in
`kernel/Makefile`. It includes the native shell support tools and tests for
arguments, environment, files, channels, concurrent processes, device
capabilities, shared memory, FPU state, authority narrowing and ring-3
preemption.

Examples include:

- `/bin/ls`, `cat`, `mkdir`, `touch`, `cp`, `find` and `edit`
- `/bin/ping` and `/bin/nslookup`
- `/bin/conctest`, `/bin/shmtest`, `/bin/devtest`, `/bin/fputest`,
  `/bin/authtest` and `/bin/preempttest`
- `/bin/blksvc` and `/bin/vblkdrv`, which are driver/service experiments

These programs are built as static ELF64 binaries and embedded by the kernel
build. Their presence does not mean every subsystem they test is complete.

## Additional applications in `apps/`

`userspace/apps/` contains a separate set of optional application sources
built by `make userspace-apps` through `runtime/Makefile`. They are not the
same as the embedded `userspace/bin/` programs and are not automatically
installed into the boot image by the kernel's `USER_BIN_NAMES` list.

These application sources are prototypes. For example, the current standalone
browser source contains simulated example pages rather than a general web
fetch/render engine; the desktop browser is a separate kernel-side application.
The app list should be assessed individually rather than treated as a finished
desktop application suite.

## Build

From the repository root:

```sh
make userspace-apps
```

To build the native library through the runtime Makefile:

```sh
make -C runtime libhelix
```

See [../ROADMAP.md](../ROADMAP.md) and the relevant documents under
[../docs/](../docs/) for current test coverage and limitations.
