# `runtime/` — compatibility prototypes and native runtime build

This directory contains an **incomplete Linux/BSD compatibility prototype**
and build rules for Helix's native userspace library. The presence of syscall
tables and an ELF parser does not mean Linux or BSD binaries can run on Helix.
The compatibility prototype currently has no executable launch path.

## Linux/BSD compatibility prototype

- `linux_syscall.c` and `bsd_syscall.c` hold small syscall-number mappings to
  native Helix syscall numbers. Unsupported calls return `ENOSYS`; a number
  mapping alone does not translate argument layouts, file semantics, signals,
  or process behavior.
- `linux_runtime_main.c` initializes the translation tables and then waits in
  a loop. It does not receive a guest program or dispatch that program's
  syscalls.
- `elf_loader.c` checks some ELF headers and walks loadable-segment headers,
  but mapping is a placeholder: it does not allocate or map the segments,
  copy the image, or create a runnable process context.
- `runtime_test.c` checks table lookups and descriptor bookkeeping. It does not
  load or execute a Linux/BSD ELF binary.

Consequently, this code cannot currently launch Linux/BSD applications,
statically linked musl programs, or Linux drivers. The table is a starting
point for a future compatibility implementation, not an ABI support claim.

## Native Helix userspace library

The build also creates `userspace/libhelix.a` from `userspace/libhelix.c` and
the freestanding subset in `userspace/libc/`. This library targets Helix's
native `int $0x80` syscall ABI and is used by native ring-3 programs. It is not
a general-purpose POSIX libc; see [the CPython compatibility audit](../docs/03-cpython-requirements.md)
for the current runtime gaps.

## Build and checks

```sh
make              # build the compatibility prototype and libhelix.a
make test         # check syscall-number mappings and descriptor bookkeeping
make clean        # remove generated objects and binaries
```

The runtime check does not boot Helix or execute a compatibility binary. The
top-level `make test` also includes kernel/QEMU tests; its overall result must
be read from that test run rather than inferred from this standalone check.

The build uses `x86_64-elf-gcc` for Helix ELF programs by default. Passing
`CC=` explicitly selects a compiler for host-side checks where supported.
