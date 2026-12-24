# 03 — CPython compatibility audit

**Audit date:** 2026-12-16

**CPython baseline:** 3.15.3, the latest stable maintenance release on the
audit date. Update this pin if porting starts after a newer stable maintenance
release is available.

**Port status:** Not investigated by building CPython; no interpreter or
CPython patch set exists in Helix.

This document compares CPython's platform needs with the current source tree.
It is a compatibility report, not a claim that CPython runs. The source audit
covered `ROADMAP.md`, the native syscall ABI, the x86-64 user-mode loader,
`userspace/libc`, the runtime prototype, and the networking interfaces.

The target is a **native CPython port** using Helix's own process, file, memory,
and network interfaces. A Linux personality remains a separate compatibility
project; Linux syscall translation is not a prerequisite for native Helix
applications and is not currently capable of running Linux binaries.

## Compatibility matrix

Statuses describe the implementation found in the repository. “Tested” means
the named Helix functionality has a test; it does not mean CPython itself has
passed that test.

| CPython requirement | Helix state | Status | Remaining work |
|---|---|---|---|
| x86-64 C toolchain | Kernel and userspace build with the x86-64 ELF toolchain and GNU C11 mode. A CPython build has not been attempted. | Not investigated | Build a C11 hello-world using the intended user ABI, then configure CPython. |
| Floating point | Ring-3 programs use baseline x87/SSE2. The kernel saves per-thread state with FXSAVE/FXRSTOR, including across blocking syscalls and nested `execve`; `/bin/fputest` checks register preservation under QEMU. AVX/XSAVE are not implemented. A vendored openlibm (double precision only) is linked into `/bin/mathtest` as `libm.a` and checked against host reference values; it is not yet linked into any other program. See [docs/32-libm.md](32-libm.md). | In development | Test IEEE 754 arithmetic and NaN behavior under the Helix ABI, then add and test the math functions required by the selected CPython configuration. CPython 3.15 requires IEEE 754 floating point and NaN support. See [docs/31-fpu-state.md](31-fpu-state.md). |
| C runtime and libc | A freestanding Helix libc subset implements allocation on `brk`, common strings, formatted and file I/O, environment handling, integer parsing, UTC time conversion, `setjmp`, and other utilities. `/bin/libctest` checks a subset under QEMU. | In development | Expand conforming C interfaces, error handling and allocator capacity; add math-library functionality and evaluate a reusable libc before growing a Helix-only implementation further. |
| Process creation | Native `spawn` and `wait` run concurrent, isolated processes. `execve` is a Helix run-child-and-wait operation, not POSIX replace-current-image semantics. No `fork`, `pipe`, or signal interface. | In development | Add only the process and descriptor operations required by CPython and its tests; keep native `spawn` semantics intact. |
| File descriptors and filesystem | Ring-3 programs have descriptor-based read/write/close/seek/open on the ext4 root. Path operations include stat, listdir, mkdir, unlink, rmdir and truncate. Some libc wrappers exist and are QEMU-tested. | In development | Implement and test POSIX-compatible descriptor behavior, `fstat`, directory iteration, path/cwd operations, permissions and required error semantics. |
| Virtual memory | A process gets a static ELF image, stack, and a `brk` heap capped at 2 MiB. There is no POSIX `mmap`/`munmap`/`mprotect` API for applications. | Blocked | Design process-owned mappings with permissions and safe unmap/protect behavior; grow beyond the fixed heap limit. |
| Threads and synchronization | Kernel scheduling exists. Ring-3 processes are preempted by the timer (since 0.5.117) and also switch at blocking calls, yield, or exit. M10 concurrent processes have separate address spaces; this is not shared-address-space threading. | Blocked | Provide preemptible user threads with shared mappings, thread-local storage, join/exit, mutexes, condition variables and atomics. Add a blocking primitive appropriate to Helix; Linux `futex` is not inherently required by a native port. |
| ELF and dynamic linking | The native loader accepts x86-64 static `ET_EXEC` images. It does not load `ET_DYN`, an interpreter, shared libraries, or extension modules. | Blocked | Static built-in modules can be an initial porting strategy; add a dynamic loader and shared objects for runtime-loaded extensions later. |
| Time | Native `time()`, uptime and timer-based sleep exist; UTC `gmtime`/`mktime` are in libc. There is no general `clock_gettime` API or timezone implementation. | In development | Add monotonic and wall-clock interfaces with defined resolution and error behavior. |
| Networking | Kernel Ethernet/IP/UDP/DNS/DHCP/TCP pieces exist. Ring-3 has ping and name-resolution calls, but no socket or `select` API. HTTPS is not available to userspace. | In development | Add a userspace socket interface and readiness/wait support; TLS, certificate trust and Python `ssl` need separate validation. |
| CPython interpreter and tests | No CPython build, startup, script, import, standard-library, extension, or upstream test has been run on Helix. | Not investigated | Start only after the relevant runtime gates below are met; record each test result separately. |

## What the existing “Linux runtime” does

`runtime/` is a compatibility prototype, not a Linux execution environment:

- `linux_syscall.c` contains a small syscall-number mapping table. Unmapped
  numbers return `ENOSYS`; mapped numbers do not by themselves implement Linux
  syscall semantics.
- Helix does not currently intercept a Linux program's `syscall` instruction
  and dispatch it through this table. The runtime entry point initializes the
  tables and then spins; it does not launch a guest program.
- `runtime/elf_loader.c` validates some ELF header fields, but its mapping
  helper is a placeholder and it does not copy segments or establish a usable
  process image.
- `runtime/runtime_test.c` checks table numbers and descriptor bookkeeping;
  those checks are not an execution test for a Linux or BSD binary.

Therefore neither a Linux-built CPython nor a musl-linked Linux executable is
currently supported by this runtime. Do not infer Linux driver, syscall, or
binary compatibility from the presence of the translation tables.

## C library and POSIX boundary

The existing `userspace/libc` is useful native Helix code, but it is not a
complete hosted C library or POSIX layer. The current application headers and
syscalls provide useful pieces including `malloc`/`free`, formatted I/O,
`open`/`read`/`write`/`close`/`lseek`, environment variables, `time`, `sleep`,
and native `spawn`/`wait`. Several interfaces use Helix-specific behavior or
names, and missing behavior includes floating-point math, `mmap`, descriptor
duplication, pipes, `fstat`, signals, sockets, and full process semantics.

Do not treat Linux syscall compatibility as the default route to CPython.
musl is designed around Linux system calls; using it would require a working
Linux ABI personality or substantial adaptation. A libc choice is still open:
compare the maintenance cost, porting interfaces, licensing, and required
POSIX surface of candidate libraries against extending the native runtime.
Keep any selected third-party libc separate from Helix-specific wrappers.

## CPython port strategy

The official CPython porting guide describes its advice as rough tips for a
new platform. It recommends first proving the compiler/toolchain with a
hello-world, then using the Unix `configure` build to produce `pyconfig.h`,
`config.c`, and a `Makefile`. Until dynamic extension loading works, modules
needed by the interpreter can be compiled in. The guide also suggests
temporarily omitting `Modules/posixmodule.c`, using `-S` to skip `site.py`,
and working toward a prompt before filling out `os` behavior. These are
bring-up techniques, not a claim that modern CPython has no POSIX needs.

The current CPython 3.15 build documentation requires a C11 compiler,
IEEE 754 floating point with NaN support, and thread support. Baseline
x87/SSE2 execution and context preservation now exist, but arithmetic edge
cases, NaN behavior and a math library still need tests; user-thread support
also remains an early gate. A native port need
not implement Linux syscall numbers: it needs a supported C runtime and the
platform functions enabled in `pyconfig.h` and CPython's Unix modules.

Recommended incremental gates:

1. **Toolchain gate:** build and run C11 user programs with floating-point
   arithmetic and NaN edge cases under the Helix ABI. `/bin/fputest` currently
   covers register preservation, not this complete gate.
2. **Runtime gate:** extend and test allocation, strings, standard I/O,
   descriptor and errno behavior; define the minimum POSIX compatibility
   surface CPython's selected configuration needs.
3. **Concurrency gate:** implement and test user threads, shared memory,
   TLS and synchronization before enabling CPython thread support.
4. **Static interpreter gate:** configure pinned CPython 3.15.3 for Helix,
   use built-in modules where needed, initially omit the `posix` module and
   try `-S`; validate a prompt, expressions, exceptions, and a script.
5. **Filesystem and process gate:** incrementally implement `os`/`io` file
   behavior and process operations that CPython tests demonstrate are needed.
6. **Dynamic module gate:** add shared-library loading and a small native
   extension test before claiming extension-module support.
7. **Network and package gate:** add sockets, readiness waits, TLS and
   certificate handling before testing `socket`, `ssl`, or package installs.
8. **Regression gate:** run relevant CPython tests, document skipped tests and
   failures, then expand the supported-module matrix from observed behavior.

`fork()` is not a prerequisite to claim native CPython support by itself.
Helix can keep its native spawn model and implement a suitable `posix_spawn`
or subprocess path if CPython's selected modules and tests require it. Likewise,
dynamic linking, networking, SQLite, and package installation are later gates,
not prerequisites for the first constrained interpreter prompt.

## Standard-library tracking

No Python standard-library module is currently claimed as supported. The
following table records concrete dependencies to validate when the interpreter
port starts.

| Module or group | Status | Main dependency or test needed |
|---|---|---|
| `sys`, `io`, `json` | Not investigated | Interpreter startup, stream behavior, import and script tests. |
| `os`, `pathlib` | Blocked | A tested POSIX path/file interface and the configured `posix` module. |
| `math` | In development | A double-precision libm exists and passes `/bin/mathtest` under QEMU/TCG; CPython's `math` module needs float/long-double and `tgamma`-style gaps reviewed and the interpreter itself. |
| `time`, `datetime` | In development | Clock and sleep APIs beyond the current seconds/uptime subset. |
| `threading` | Blocked | Shared-address-space user threads, TLS and synchronization. |
| `socket`, `select` | Blocked | Userspace sockets and readiness waiting. |
| `subprocess`, `multiprocessing` | Blocked | Process creation, descriptor inheritance, pipes, wait and (for multiprocessing modes) shared state. |
| `ssl` | Blocked | Sockets, TLS integration, certificate validation and trust data. |
| `sqlite3` | Not investigated | SQLite dependency, file locking and the CPython extension build. |
| Native extension modules | Blocked | Dynamic shared-object loading, relocations, symbol resolution and ABI tests. |

## Sources

- [CPython 3.15.3 source release](https://www.python.org/downloads/release/python-3153/)
- [CPython repository](https://github.com/python/cpython)
- [CPython Developer's Guide: Porting and platform support](https://devguide.python.org/developer-workflow/porting/)
- [Python 3.15 configure and build requirements](https://docs.python.org/3.15/using/configure.html)
- [musl supported platforms](https://wiki.musl-libc.org/supported-platforms)
- [musl x86-64 syscall interface](https://git.musl-libc.org/cgit/musl/tree/arch/x86_64/syscall_arch.h)
