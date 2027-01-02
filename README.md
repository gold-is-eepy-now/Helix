# Helix OS

**A from-scratch x86-64 operating system built around objects, handles,
capabilities and message passing — with its own native kernel and userspace.**

Helix is not Linux, BSD or Unix internally. It is an experimental, open-source
operating-system project intended to grow into a real, usable OS. Its native
architecture comes first; compatibility layers are guests that must adapt Unix
and other environments to Helix rather than define the kernel.

**Contributors are welcome.** Helix is developed in the open, with an emphasis
on learning, experimentation, documentation and testing.

> **Current development status — Dev branch, 0.5.117 (24 December 2026):**
> Helix boots and runs in QEMU/TCG. The kernel has virtual memory, objects and
> rights-bearing handles, capability operations, IPC channels, an ELF-based
> ring-3 userspace, concurrent processes, and timer-driven preemption of
> userspace processes. It also has working filesystem, networking, graphics,
> desktop and USB experiments at different levels of completeness.
>
> This is still an actively developed research OS, not a finished general-purpose
> desktop operating system. Milestones M10–M13 are not all complete. The latest
> Dev commit reports successful `make test`, `make iso`, `bios-test` and
> `i686-bios-test` runs under QEMU/TCG; it has not been verified on physical
> hardware as part of that test run.

---

## What works today

The table describes the state represented by the current `Dev` branch. “QEMU-tested”
does not imply that a feature has been validated on physical hardware.

| Area | Current status |
| --- | --- |
| Boot | UEFI boot through Limine; QEMU/OVMF is the primary development environment. |
| Kernel | Freestanding x86-64 kernel, long mode, physical frame allocator, kernel heap, owned page tables, guard pages and CPU exception reporting. |
| Console and shell | Serial and framebuffer consoles; interactive kernel shell, command history, scripting, redirection and ext4 file commands. |
| Objects and handles | Kernel object manager and rights-bearing handles are implemented. |
| Capabilities | Capability objects support rights reduction and revocation. This mechanism is implemented, but a complete least-privilege policy across every syscall and subsystem is still work in progress. |
| Threads and IPC | Kernel threads, scheduler and synchronous rendezvous channels are implemented. |
| Native userspace | Static ELF64 loading, ring-3 execution, syscall entry, a native runtime/libc subset, file I/O, `execve`, arguments and environment support. |
| Concurrent processes | `SYS_SPAWN`, `SYS_WAIT`, shared-memory objects and channel-based communication experiments exist. Ring-3 processes now receive timer-driven preemption; `/bin/preempttest` exercises a busy process alongside a sleeping process. QEMU/TCG-tested. |
| Process limitations | This is not yet a mature process model: the async process table holds 16 records; when full, spawn can reclaim the oldest finished, unclaimed record, losing its exit status. Thread records and kernel stacks are reaped/recycled, but freed stack virtual addresses are not reused. There is no process-kill syscall or parent/child model; AVX/XSAVE is not enabled, and kernel execution is not generally preempted. |
| Storage | ext4 read/write and root mounting from a ramdisk work. FAT32 is whole-device and read-only; AHCI/SATA access is read-only and QEMU-tested. |
| Networking | An e1000-based path and partial Ethernet/IP stack exist, including ARP, IPv4, ICMP, UDP, DNS, DHCP, TCP client/listener and an HTTP/1.1 client. The desktop browser can display plain HTTP pages as text. Ring-3 programs have client TCP sockets with poll (send blocks; no listen). HTTPS/TLS is not implemented. |
| Graphics | Virtio-GPU 2D resource setup, scanout and dirty-rectangle flush are implemented. The desktop uses off-screen layers, a back buffer and damage-tracked composition; it falls back to GOP framebuffer drawing when the virtio path is unavailable. See [docs/12-graphics.md](docs/12-graphics.md). |
| Desktop | A graphical sign-in flow and a Windows-inspired desktop with windows, taskbar, Start menu, themes, file browser, settings, terminal, text editor and basic browser are present. A basic layer compositor with a back buffer, alpha blending and damage tracking is integrated. The desktop is QEMU-tested, but it is not a production GUI or general-purpose graphics stack. |
| USB and HID | UHCI discovery, root ports/hubs, HID boot keyboard and mouse, and read-only USB mass storage are implemented for QEMU test configurations. EHCI/xHCI data paths, hot-plug and broader hardware validation remain incomplete. |
| Apple T2 | An experimental BCE mailbox driver and device-object integration exist for PCI ID `106b:1801`. SEP key services and real-device validation are outstanding. |
| Linux/BSD compatibility | Future compatibility runtimes are part of the longer-term plan. They are not currently complete operating environments. |
| Linux driver compatibility | Early compatibility-layer scaffolding and adapter outlines exist. They should not be mistaken for a working collection of Linux hardware drivers. |
| Mac/Darwin compatibility | `mac-darwin-compat` is an experimental compatibility project. Parser, loader and syscall-related work does not establish that arbitrary macOS applications or their GUI frameworks run on Helix. |
| DoneJS | `donejs-compat` is an experimental JavaScript-runtime project. Its presence does not imply full Node.js or DoneJS application compatibility on Helix. |

For milestone-by-milestone status and exit criteria, see [ROADMAP.md](ROADMAP.md).
The roadmap is the source of truth when a short README summary and a subsystem
document differ.

## Architecture and design

Helix is being built around a native object model rather than a Unix kernel
with a different skin.

- **Objects:** processes, threads, memory regions, devices, channels, storage
  volumes and display surfaces are represented as kernel objects.
- **Handles:** applications refer to objects through opaque handles with
  explicit rights.
- **Capabilities:** authority can be reduced and revoked. The mechanism exists;
  the security policy and complete syscall audit are still being developed.
- **Message passing:** channels provide a native communication mechanism between
  threads and processes.
- **Native userspace:** applications use Helix's own executable and syscall
  interfaces.
- **Isolated drivers:** the long-term design is to run drivers as restricted
  userspace services where practical. The current driver experiments do not yet
  amount to a complete isolated-driver architecture.
- **Compatibility above the kernel:** Linux, BSD, POSIX and other environments
  are intended to be implemented as layers over the native system.

Useful design notes:

- [Project vision](docs/00-vision.md)
- [Boot process](docs/01-boot.md)
- [Shell](docs/02-shell.md)
- [Paging and interrupts](docs/04-paging-interrupts.md)
- [Object manager](docs/05-object-manager.md)
- [Capabilities](docs/06-capabilities.md)
- [Linux compatibility research](docs/08-linux-compat.md)
- [Networking](docs/10-network.md)
- [Graphics](docs/12-graphics.md)
- [Process model](docs/28-processes.md)
- [Device capabilities](docs/29-device-capabilities.md)
- [Ring-3 driver experiment](docs/30-ring3-driver.md)
- [Shared memory](docs/33-shared-memory.md)

---

## Screenshots

The screenshots below are from QEMU on the `Dev` branch. They document an
earlier desktop snapshot (0.5.98-dev.20261217), so they may not show every
change in the current branch. The full screenshot list is in
[docs/23-desktop-dev.md](docs/23-desktop-dev.md).

| First boot: create an account | Sign-in | Desktop |
| --- | --- | --- |
| ![First boot](docs/images/dev-desktop/02-first-boot-create-account.png) | ![Sign-in](docs/images/dev-desktop/18-sign-in.png) | ![Desktop](docs/images/dev-desktop/05-desktop.png) |

| Start menu | Terminal | Settings |
| --- | --- | --- |
| ![Start menu](docs/images/dev-desktop/06-start-menu.png) | ![Terminal](docs/images/dev-desktop/09-terminal-help.png) | ![Settings](docs/images/dev-desktop/20-settings-aero-blue.png) |

### Desktop themes

| Helix Aero Blue | Helix Aero Dark | Helix Classic |
| --- | --- | --- |
| ![Aero Blue](docs/images/dev-desktop/20-settings-aero-blue.png) | ![Aero Dark](docs/images/dev-desktop/21-theme-aero-dark.png) | ![Classic](docs/images/dev-desktop/22-theme-classic.png) |

| Helix Light | Helix Dark |
| --- | --- |
| ![Light](docs/images/dev-desktop/23-theme-light.png) | ![Dark](docs/images/dev-desktop/24-theme-dark.png) |

### Wallpapers

The desktop includes 13 wallpaper choices. See
[docs/23-desktop-dev.md](docs/23-desktop-dev.md#wallpapers) for the full set.

| Theme default | Sunset Bright | Dusk Bright | Candy Dark |
| --- | --- | --- | --- |
| ![Theme default](docs/images/dev-wallpapers/w00-theme-default.png) | ![Sunset Bright](docs/images/dev-wallpapers/w01.png) | ![Dusk Bright](docs/images/dev-wallpapers/w05.png) | ![Candy Dark](docs/images/dev-wallpapers/w12.png) |

---

## Building and running

Helix is primarily developed and tested in QEMU with UEFI firmware.

### Requirements

- A C toolchain capable of producing x86-64 ELF binaries
- `make`, `curl`
- `qemu-system-x86_64` and UEFI firmware (OVMF/EDK2)
- `gdisk` (`sgdisk`) and `mtools` for disk-image creation

On Debian or Ubuntu:

```sh
sudo apt-get install build-essential qemu-system-x86 ovmf \
                     gdisk mtools curl
```

The repository also provides a dependency installer:

```sh
./install-dependencies-apt.sh
```

On macOS, install an x86-64 ELF cross-compiler and QEMU using the package
manager available on your system. Apple's default linker produces Mach-O, not
the ELF format required by the kernel.

For example, with an `x86_64-elf-gcc` toolchain:

```sh
make CC=x86_64-elf-gcc
make CC=x86_64-elf-gcc test
```

The LLVM toolchain is also supported where configured:

```sh
make TOOLCHAIN=llvm test
```

### Common commands

```sh
make             # build the bootable disk image
make kernel      # build the kernel ELF
make run         # boot in QEMU
make test        # run the automated QEMU shell tests
make iso         # build the UEFI ISO image
make bios-test   # run the BIOS boot test
make clean       # remove build output
```

Build output is placed in `build/` by default. To use another directory:

```sh
make BUILD_DIR=/tmp/helix-build test
```

The latest Dev commit reports successful QEMU/TCG runs of `make test`,
`make iso`, `bios-test` and `i686-bios-test`. Check the build output and
current scripts for the exact requirements of your host environment.

### Optional Linux-driver experiments

The `runtime/optional_drivers/` directory contains early adapter outlines and
build targets. These are not complete Linux drivers and do not currently
provide general-purpose hardware support. The Linux compatibility design and
its prerequisites are discussed in
[docs/08-linux-compat.md](docs/08-linux-compat.md).

---

## Repository layout

```
helix/
├── kernel/             freestanding x86-64 kernel
│   ├── src/             kernel implementation
│   ├── include/         kernel headers
│   └── linker.ld        kernel link layout
├── drivers/             native driver framework and experiments
├── userspace/           native userspace programs and libraries
├── runtime/             runtime and compatibility-layer work
│   └── optional_drivers/ early Linux-driver adapter outlines
├── mac-darwin-compat/   experimental Mac/Darwin compatibility project
├── donejs-compat/       experimental JavaScript runtime project
├── tools/               build and boot helpers
├── tests/               automated tests
├── docs/                architecture notes and development records
├── third-party/         optional third-party components
├── README.md
├── ROADMAP.md
└── CONTRIBUTING.md
```

---

## Development principles

Every milestone should:

1. Compile.
2. Boot and be tested in QEMU.
3. Be documented, including known limitations.
4. Leave the repository in a working state.
5. Explain what changed and how it was verified.

A feature should be labelled honestly as implemented, partial, experimental,
planned, QEMU-tested or hardware-tested. A successful build is not proof of
hardware support, and a parser or unit test is not proof of application
compatibility.

## Branch and feature workflow

The current development workflow uses short-lived feature-test branches, then
integration through `MelDev` and `Dev`, with changes reaching `main` at
project milestones. Branch roles and merge timing may evolve; check the current
branch and contribution notes before submitting a change.

## Maintainers

- **Gold:** feature tests and milestone coordination, including integration
  from `Dev` to `main`.
- **Mel:** maintenance of `MelDev` and regular integration of semi-stable work
  into `Dev`.

## AI use

This project has been developed with substantial assistance from AI tools.
The maintainers welcome contributions from human developers too. AI-assisted
code should still be reviewed, tested, documented and made understandable;
the use of AI is not a substitute for engineering validation.

For contribution enquiries, contact the project maintainer through
[Bluesky](https://bsky.app/profile/gold-craves-coffee.neocities.org).

## License

The project's overall license is **to be decided by the project owner**.
Third-party components retain their own licenses. For example, the vendored
`limine.h` is 0BSD and the embedded 8×8 font is public domain.
