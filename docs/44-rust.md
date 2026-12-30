# 44. Rust in the kernel (pilot)

Status: QEMU/TCG only (no `/dev/kvm`). One function. Generated code.

## What this is

`rust/helix-rs` is a `#![no_std]` static library linked into the x86_64 kernel. It owns one
rule: what a valid service name is (`helix_service_name_ok`, called from `service.c` in place of
the C function it replaced). The kernel shell command `rust` runs a 14-check self-test inside the
Rust library. The i686 kernel (`kernel-i686`) is a separate tree and has no Rust.

It is a pilot: enough to learn what Rust costs in this build, not a port.

## Where the code came from

I wrote it. It is not adapted from a human-made source, which is an exception to the project
owner's rule (use human-made, permissively licensed code, generate only as a last resort). The
owner asked for Rust to be tried, and no human-made Rust code was searched for beyond the earlier
discussion. A later step that fits the rule better is to adapt a permissively licensed `no_std`
crate (for example for networking), after checking its licence and that it builds for this target.

## How it is built

- **Target.** `rust/helix-rs/x86_64-helix-kernel.json` matches the C kernel's flags: no MMX/SSE/AVX
  (`+soft-float`), no red zone, code model `kernel`, static relocation, `panic=abort`.
- **`core` from source.** There is no prebuilt standard library for a custom target, so cargo
  builds `core` and `compiler_builtins` itself (`-Zbuild-std`), which needs the library source.
  `RUSTC_BOOTSTRAP=1` lets a stable compiler accept the `-Z` flags. This is unsupported by the
  Rust project in the sense that it is a nightly feature on stable; a Rust update can break it.
- **Toolchain setup.** `tools/setup-rust.sh` makes the library source available: first
  `rustup component add rust-src`, and where that host is unreachable (it was blocked in the
  session this was built in) a sparse GitHub checkout of `library/` at your rustc's tag, linked
  into the toolchain directory. It never changes this repository.
- **Makefile.** `kernel/Makefile` builds `libhelix_rs.a` into the build directory and adds it to
  the kernel link. `RUST=0` builds the kernel without Rust (`service.c` then uses the C rule, and
  `rust` prints "not built"). If cargo or the library source is missing, the build stops and says
  to run the setup script or use `RUST=0`. `make test RUST=0` makes the suite expect "not built".
- **Memory functions.** `core` calls `memcpy`/`memcmp`; the kernel's own `kstring.c` provides
  them. The Rust build does not use the `compiler-builtins-mem` feature.
- **Panics.** The panic handler calls `helix_rust_panic` in `rust_glue.c`, which calls the
  kernel `panic()`. There is no message: it says only that Rust code panicked.

## What was checked

- The Rust archive and the final kernel contain 0 references to SSE/AVX/MMX registers
  (`objdump -d | grep`). Red-zone avoidance comes from the target flag; I did not inspect the
  generated code for it.
- `rust` reports `PASS (14 checks, 0 failed)`, and `/bin/svctest` passes: its name-refusal checks
  (empty, upper case, space, over-long) now go through the Rust function.
- Negative control: with the Rust rule deliberately broken (it accepted upper case), both `rust`
  (`FAIL`, 1 failed) and `svctest` (`a name with upper-case letters is refused: FAILED`) failed.
  The correct code was restored before the full test run.

## Language policy (project owner, 2026-12-30)

C stays the foundation; Rust takes ownership of increasingly substantial subsystems.

| C remains responsible for | Rust is available for |
| --- | --- |
| existing kernel foundations | new device drivers |
| boot and initialisation | networking components |
| architecture-specific code | filesystem implementations |
| interrupt handling | kernel services |
| existing memory management | memory-sensitive components |
| existing hardware support | userland utilities and applications |

Rule of thumb: Rust for anything the kernel does not need to boot. Existing working C is not
rewritten just to change language; it is replaced deliberately, with the same tests passing. The
rules in CLAUDE.md still apply (human-made code first, honest status, full test sequence).

## What exists (0.5.130) and what does not

Built and tested under QEMU/TCG (kernel shell `rust`, 30 checks):

1. **An allocator.** `alloc` is built and `kalloc.rs` is the `#[global_allocator]` over
   `kmalloc`/`kfree` (refusing alignment above the heap's 16 bytes). **Allocation failure policy:**
   the crate is built with `--cfg no_global_oom_handling` (as Rust-for-Linux does), so
   `Vec::push`, `Box::new`, `vec!` and `format!` do not compile. Only fallible calls exist, so
   running out of memory is an `Err` the caller handles, never a panic. `KVec<T>` exposes
   `try_push`/`try_reserve`. The self-test checks growth, that dropping returns every byte to the
   heap, and that a 1 TiB and an overflowing reservation fail cleanly and leak nothing. No
   `Box`/`Rc`/`String` wrapper exists yet (`Box::try_new` is unstable).
2. **A bindings module.** `ffi.rs` is the only place that declares C functions (`kmalloc`,
   `kfree`, `kprintf`, `heap_used_bytes`, the irq-lock pair, the panic hook). Only these few are
   bound; a subsystem that needs more adds them there.
3. **Locking.** `IrqLock<T>` wraps the kernel's one-CPU interrupt-off section (`irqlock.h`) in a
   guard that restores the saved flags on drop and nests. It is correct on one CPU only (it is not
   a spinlock) and the guard must not be held across anything that blocks.
4. **Output.** `kprint!`/`kprintln!` give `core::fmt` formatting through `kprintf("%s")` without
   allocating.

Still missing before Rust can own a driver, a network component or a filesystem:

- **Registration:** a way for a Rust component to plug in the way the C drivers do (`driver.c`,
  the object manager), and bindings for objects, handles, channels and the frame allocator.
- **A userland target** for ring-3 Rust: its own target spec, a syscall crate over `int $0x80`, and
  embedding the binaries in `/bin`.
- **Crate sourcing:** licences and `no_std`/target support of candidate crates (networking,
  filesystems, virtio) checked before adoption. Nothing is adopted; all Rust so far is generated.
- Fallible wrappers beyond `KVec` (`Box`, strings, maps), and a decision on `Arc`/`Rc`.

## Honest limits

- It is one small, pure function. It shows the toolchain works, not that Rust improves speed
  (Rust and C compile to similar machine code) or that it finds bugs here.
- Stability benefits appear where Rust can express an invariant C cannot: parsers, tables and
  protocol logic. Hardware access, page tables and context switches still need `unsafe`.
- The build now depends on a Rust toolchain and, in a sandbox like this one, GitHub access for
  the library source. Not tried: a nightly toolchain, other rustc versions (built with 1.97.0),
  Windows or macOS hosts, CI.
- `RUSTC_BOOTSTRAP=1` and `-Zbuild-std` are unstable interfaces.
- The kernel image grew; I did not measure by how much against a C-only build.
- The allocator and the lock wrapper were checked in QEMU only, with a negative control (a no-op
  `dealloc` and a no-op guard drop made 3 checks fail). Nothing exercises them from an interrupt
  handler or from two threads at once.
- `alloc_error_handler` and `vec_push_within_capacity` are unstable features, enabled the same
  way as `-Zbuild-std` (`RUSTC_BOOTSTRAP=1`).
