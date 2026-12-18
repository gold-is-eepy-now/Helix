# Helix OS

**A from-scratch x86_64 operating system whose native architecture is built on
object handles, capabilities, message passing, and isolated driver services —
not on Unix. CONTRIBUTORS WANTED!!!**

Helix is not Linux, not BSD, and not Unix internally. It is a long-term,
open-source research OS. Linux and BSD compatibility are planned as *runtimes
that run on top of the Helix kernel*, translating Unix behaviour into Helix's
native object model. They are not the foundation.

> Status: **Everything up to M10 is complete.** The kernel owns its page tables
> (`map`/`unmap`/`protect`), handles CPU exceptions with readable reports, takes a
> 100 Hz timer interrupt, manages objects and rights-bearing handles, enforces
> revocable capabilities with a least-privilege check in `capability_allows()`,
> runs kernel threads with a round-robin scheduler and timer preemption
> (`thread_context_t` + `thread_switch_to`), and passes rendezvous messages
> between kernel threads through channels (`channel_send`/`channel_recv`).
> M1–M10 all complete: boot chain, shell, memory management, virtual memory,
> exceptions/IDT, PIC/PIT, guard pages/NX, object manager, capabilities,
> scheduler/threads/IPC, user space/ELF/syscalls, driver framework.
> M1–M3 built the boot chain, interactive shell, and physical memory foundations.
> USB HID support is partially implemented and currently verified in QEMU through the UHCI host controller, including root ports, hubs, and keyboard/mouse input. Real-hardware support is not yet verified. xHCI support and AppleSPI-based internal keyboard support remain under development, We'll be King of the mountains soon! "Mountain in the shadow of lights! Rain in the valley below..." -Peter Garrett 1990 

---

## What is implemented today

| Area | State |
|------|-------|
| UEFI boot (OVMF + Limine) | ✅ working, machine-tested |
| x86_64 kernel, long mode | ✅ working |
| Serial console (16550 UART) | ✅ working (input + output, ANSI colour) |
| Framebuffer text console (8×8 font) | ✅ working (cursor, backspace, colour) |
| PS/2 keyboard input | ✅ working (polling, US layout, shift); publishes into the input subsystem (docs/34), QEMU-tested |
| Input subsystem (`docs/34-input-subsystem.md`) | 🚧 input devices are objects with capabilities, bounded queues and handle rights; PS/2 and USB HID publish into them; shell and desktop read from them. Unit-tested and QEMU-tested; **not tested on the MacBook Air 7,2 or iMac 11,2** |
| Interactive shell (`helixsh`) | ✅ working, machine-tested |
| Shell output redirection (`>`, `>>`, `<`) and ext4 file commands (`cat`, `ls`, `mkdir`, `touch`, ...) | ✅ working, machine-tested |
| Shell scripting (`sh <file>`, `export`/`unset`/`$VAR`, `if`/`then`/`else`/`fi`, `test`) | ✅ working, machine-tested |
| Kernel-resident commands (help, sysinfo, cpu, mem, uptime, ...) | ✅ working |
| Time source (TSC calibrated against the PIT) | ✅ working |
| Calibrated time, memory map, firmware detection | ✅ working |
| Kernel heap (`kmalloc`/`kfree`) + panic/`kprintf` | ✅ working (M3) |
| Physical frame allocator (bitmap) | ✅ working, machine-tested (M3) |
| Virtual memory: our own page tables (`map`/`unmap`/`protect`) | ✅ working, machine-tested (M4) |
| IDT + readable CPU exception handlers | ✅ working, machine-tested (M4) |
| PIC remap + PIT timer interrupt | ✅ working, machine-tested (M4) |
| Guard pages, non-executable kernel stack | ✅ working, machine-tested (M3) |
| Object manager and rights-bearing kernel handles | ✅ working, machine-tested (M5) |
| Capability objects, rights reduction and revocation | ✅ working, machine-tested (M6) |
| Scheduler, threads, IPC | ✅ threads/scheduler working, machine-tested (M7); ✅ IPC rendezvous channels working, machine-tested (M8) |
| User space / ELF / syscalls | ✅ ring-3 entry, syscall gate, console input, static ELF64 loader, file I/O on the root, brk heap, nested `execve`, argv/environment, native libc subset, and per-thread x87/SSE2 state switching with FXSAVE/FXRSTOR (M9); QEMU-tested, no `math.h` yet, no fork |
| Userland shell (`usershell`) | 🚧 ring-3 program with its own line editor, history, built-ins and `/bin` programs, machine-tested; runtime is minimal (not a libc) |
| Graphics (`docs/12-graphics.md`) | 🚧 virtio-gpu device found and its display list read (QEMU only); the desktop still draws to the GOP framebuffer |
| Sign-in, desktop and TUI shell | 🚧 boot goes to a graphical sign-in screen (accounts in `/etc/users`, PBKDF2 hashes); Ctrl+Alt+T opens the TUI shell and returns; Esc on the desktop signs out; QEMU-tested only |
| Graphical desktop (`desktop`) | 🚧 Windows-7-style desktop: glass window frames, taskbar with Start orb, My Computer (Explorer-style folder browsing, a file preview, New folder, New file, Copy, Edit, Delete), Network (ping and name lookup), Settings (five themes, Aero Blue default), About, Terminal (a scrollbar over its scrollback), Text Editor, Browser (plain http:// pages as text, numbered hyperlinks you follow with Alt+L or a click, BMP/PPM pictures, and a scrollbar), clock, taskbar with hover, running dots and Show Desktop, two-column Start menu with search, right-click desktop menu, minimise and maximise, window shadows, PS/2 or USB mouse pointer; no translucency or blur yet; QEMU-tested only |
| Line editor (`/bin/edit FILE`) | 🚧 ring-3 program: type commands (`a`, `i`, `r`, `d`, `p`, `w`, `q`); QEMU-tested only |
| Kernel event log (`log`) | ✅ 512-event ring of kernel activity, dumped automatically on a CPU exception; machine-tested |
| Shell command history (Up/Down, `history`) | ✅ working in the kernel shell; a userland shell still to come |
| Driver framework | ✅ complete (M10) |
| Storage and filesystems | 🚧 ext4 root and file commands working; AHCI SATA read-only access (`disk`) QEMU-tested only, no writes; FAT32 read-only driver (`fat` command, whole-device volumes, no writes, no partition tables; docs/21-fat32.md), QEMU- and host-tested only (M11, see docs/20-ahci.md) |
| Networking, display, and input objects | 🚧 objects exist (M12); e1000 driver, Ethernet/ARP, IPv4, ICMP echo, UDP, DNS, DHCP, TCP client and listener (`tcplisten`), HTTP/1.1 client (QEMU only; ICMP to internet addresses blocked on the test host); no HTTPS or compositor yet |
| Linux / BSD / POSIX compatibility | 🚧 in progress (runtime subsystem) |
| Mac / Darwin compatibility | ✅ working, machine-tested (Mach-O loader, Darwin syscalls, Mac-like FS, xattrs, plist/bundle, CLI/GUI via X11) |
| USB HID support | 🚧 UHCI host, root ports, hubs and HID keyboard/mouse in QEMU; no EHCI driver, xHCI is discovery only; not verified on real hardware, and the iMac may have no UHCI at all (docs/35-input-usb-audit.md) |
| Apple T2 security SoC | 🚧 BCE mailbox driver (PCI 106b:1801), firmware protocol handshake, `t2info` command and a control capability on the T2 device object; SEP key services and real-hardware verification pending (see docs/09-apple-t2.md) |

See [ROADMAP.md](ROADMAP.md) for the full plan, [docs/02-shell.md](docs/02-shell.md)
for the shell, [docs/03-cpython-requirements.md](docs/03-cpython-requirements.md)
for what it will take to run CPython and Linux/BSD software,
[docs/04-paging-interrupts.md](docs/04-paging-interrupts.md) for virtual memory
and interrupts, [docs/05-object-manager.md](docs/05-object-manager.md) for the
M5 object and handle APIs, and [docs/06-capabilities.md](docs/06-capabilities.md)
for M6 capability semantics. [docs/09-apple-t2.md](docs/09-apple-t2.md) covers
the Apple T2 security SoC mailbox driver.

---

## Repository layout

```
helix/
├── kernel/        the kernel itself (C, freestanding)
│   ├── src/       kernel sources
│   ├── include/   kernel headers (incl. the vendored limine.h)
│   ├── linker.ld  link layout: where code/data land in memory
│   └── Makefile
├── drivers/       native driver services (M10)
├── mac-darwin-compat/ Mac/Darwin compatibility subsystem (Mach-O, Darwin syscalls, Mac-like FS, X11 AppKit GUI)
├── donejs-compat/    DoneJS JavaScript runtime port (C11, AST interpreter, Node modules, async loop)
├── runtime/       user-space runtimes, incl. future Linux/BSD layers (planned)
│   ├── optional_drivers/   optional Linux driver adapters (Ethernet, WiFi, Graphics, Sound)
│   │   ├── transport/      transport adapter headers
│   │   ├── ethernet.c     RealTek + Intel Ethernet adapter
│   │   ├── wifi.c         Intel + RealTek + FOSS Broadcom WiFi adapter
│   │   ├── graphics.c     Mesa + NVK/Zinc (NVIDIA) graphics adapter
│   │   ├── sound.c        Intel HDA + Realtek Codec sound adapter
│   │   ├── kvm/           KVM driver skeleton (guest-side virtualization)
│   │   │   ├── kvm_driver.c   KVM driver implementation
│   │   │   ├── kvm_driver.h   KVM driver header
│   │   │   └── Makefile       KVM build rules
│   │   └── Makefile
│   └── userspace/apps/     userspace test apps (DHCP, WiFi, WGet, WAV, volume)
├── userspace/     native user-space programs and libraries (M9)
│   └── apps/      test apps for optional drivers (dhcp, wifi, wget, wav, volume)
├── tools/         build/boot helpers (image builder, QEMU runner)
├── tests/         automated boot tests
├── docs/          architecture, boot chain, and teaching notes
├── third-party/   optional third-party dependencies
│   └── linux/     Linux kernel git submodule (optional driver sources)
├── README.md
├── ROADMAP.md
├── CONTRIBUTING.md
├── CLAUDE.md
```

---

## Screenshots (Dev branch)

Taken from QEMU on the `Dev` branch (0.5.98-dev.20261217). Every screen is listed in [docs/23-desktop-dev.md](docs/23-desktop-dev.md).

| First boot: create the first account | Sign-in | Desktop |
| --- | --- | --- |
| ![First boot](docs/images/dev-desktop/02-first-boot-create-account.png) | ![Sign-in](docs/images/dev-desktop/18-sign-in.png) | ![Desktop](docs/images/dev-desktop/05-desktop.png) |

| Start menu | Terminal (`help`) | Settings |
| --- | --- | --- |
| ![Start menu](docs/images/dev-desktop/06-start-menu.png) | ![Terminal](docs/images/dev-desktop/09-terminal-help.png) | ![Settings](docs/images/dev-desktop/20-settings-aero-blue.png) |

### Themes

Settings cycles five themes with `t`. Each row is one theme, shown in Settings:

| Helix Aero Blue (default) | Helix Aero Dark | Helix Classic |
| --- | --- | --- |
| ![Aero Blue](docs/images/dev-desktop/20-settings-aero-blue.png) | ![Aero Dark](docs/images/dev-desktop/21-theme-aero-dark.png) | ![Classic](docs/images/dev-desktop/22-theme-classic.png) |

| Helix Light | Helix Dark |
| --- | --- |
| ![Light](docs/images/dev-desktop/23-theme-light.png) | ![Dark](docs/images/dev-desktop/24-theme-dark.png) |

### Wallpapers

Settings cycles 13 wallpapers with `w`; the first follows the theme. Four are shown here, and all
13 are in [docs/23-desktop-dev.md](docs/23-desktop-dev.md#wallpapers).

| Theme default | Sunset Bright | Dusk Bright | Candy Dark |
| --- | --- | --- | --- |
| ![Theme default](docs/images/dev-wallpapers/w00-theme-default.png) | ![Sunset Bright](docs/images/dev-wallpapers/w01.png) | ![Dusk Bright](docs/images/dev-wallpapers/w05.png) | ![Candy Dark](docs/images/dev-wallpapers/w12.png) |

## Building and running

### Just want to run it?

You do not need a compiler to run Helix. A prebuilt bootable image is
available as a downloadable attachment: unzip it, install QEMU, and run
`./run.sh`. The only requirement is QEMU (`brew install qemu` on macOS,
`sudo apt install qemu-system-x86 ovmf` on Linux).

The image is **UEFI-only** (pure GPT, no legacy BIOS code). It runs in QEMU on
any host, ~~and in VirtualBox on x86_64 hosts with EFI enabled (`--firmware efi`).
VirtualBox on Apple Silicon cannot run x86 guests; use QEMU/UTM there instead.~~ ISO's are currently broken,
we currently suggest using QEMU for testing, soz.

### Requirements

- A C toolchain that can emit x86_64 **ELF** (see the platform notes below)
- `make`, `curl`
- `qemu-system-x86_64` + UEFI firmware (`OVMF`/EDK2)
- `gdisk` (`sgdisk`) and `mtools` (`mformat`, `mmd`, `mcopy`) to build the disk
  image

On Debian/Ubuntu:

```sh
sudo apt-get install build-essential qemu-system-x86 ovmf \
                     gdisk mtools curl
```

or run the repo's script, which installs those plus what the tools and tests
shell out to (`python3`, `dosfstools`, `e2fsprogs`, `xorriso`, `qemu-utils`,
`git`) and verifies every command afterwards:

```sh
./install-dependencies-apt.sh
```

On macOS:

```sh
brew install x86_64-elf-gcc qemu gdisk mtools
```

Apple's toolchain **cannot link ELF** — its `ld` is Mach-O only — so the
kernel cannot be built with the `clang`/`ld` that ship with Xcode. Install the
cross-compiler and point the build at it:

```sh
make CC=x86_64-elf-gcc test
```

(`make TOOLCHAIN=llvm` is also supported if you prefer `brew install llvm`.)
Firmware paths differ on macOS; `tools/ovmf.sh` finds them automatically.

### Optional Linux driver support

**Status: planned, not working.** The goal is to build Linux kernel drivers for
Ethernet, WiFi, Graphics and Sound into Helix. Today the `linux-drivers:*` targets
build only adapter outlines in `runtime/optional_drivers/`; they do not run real
hardware. The Linux source they are meant to use lives in the `third-party/linux`
submodule, which is not present in this checkout. The compatibility-layer plan is in
[docs/08-linux-compat.md](docs/08-linux-compat.md).

```sh
# Initialize the Linux kernel submodule
make linux-submodule

# Build optional Ethernet drivers (RealTek r815x/r8120, Intel e1000/igb)
make linux-drivers:ethernet

# Build optional WiFi drivers (Intel iwlwifi, RealTek rtlwifi, FOSS Broadcom)
make linux-drivers:wifi

# Build optional Graphics drivers (Mesa + NVK/Zinc for NVIDIA)
make linux-drivers:graphics

# Build optional Sound drivers (Intel HDA, Realtek Codec)
make linux-drivers:sound

# Build KVM/virtio drivers (for running Helix under QEMU/KVM)
make linux-drivers:kvm

# Build all optional drivers at once
make linux-drivers

# Build userspace test apps (DHCP client, WiFi config, WGet, WAV player, volume control)
make userspace-apps
```

### KVM/virtio subsystem (stub)

```sh
make linux-drivers-kvm  # Build KVM driver skeleton
make linux-drivers-virtio  # Build Virtio driver stub
```

These targets build skeletons only. No virtio device driver exists yet, so Helix
does not use virtio hardware. Helix boots and runs without them.

For more information, see `runtime/optional_drivers/kvm/`.
```

### Commands

```sh
make            # build the bootable disk image (build/helix.img)
make iso        # build a bootable UEFI CD image (build/helix.iso)
make bios-iso   # build a legacy BIOS CD image (build/helix-bios.iso), for machines without UEFI
make bios-test  # boot the BIOS image in QEMU with SeaBIOS and check the banner
make disks      # build VDI/VMDK/VHD hypervisor disk images
make kernel     # build just the kernel ELF
make run        # boot the image in QEMU (serial output on your terminal)
make test       # boot headlessly and drive the shell (CI-style)
make clean      # remove build output
make linux-submodule   # init the optional Linux kernel submodule
make linux-drivers   # build optional Linux drivers from the submodule
make linux-drivers:ethernet   # build Ethernet drivers only
make linux-drivers:wifi   # build WiFi drivers only
make linux-drivers:graphics   # build graphics drivers only
make linux-drivers:sound   # build sound drivers only
make linux-drivers:kvm   # build KVM driver only
make linux-drivers:virtio   # build virtio stub only
make userspace-apps  # build userspace apps for testing
make img-with-linux-drivers   # full build with optional drivers
make test-with-linux-drivers   # boot test with optional drivers

### GUI / X11

```sh
make userspace-apps            # build terminal, browser, cc, X11 server, start-gui, boxwm
terminal                       # run terminal emulator
browser [URL]                  # run web browser
cc <file.c> -o <out>           # compile C code
start-gui                      # launch graphical environment
```
```

Everything is built into `build/` by default. You can redirect it:

```sh
make BUILD_DIR=/tmp/helix-build test
```

### What a successful boot prints

```
HELIX OS
Native Object Kernel
Boot successful.

Helix OS 0.5.75-dev.20261123 "Platter"

[helix] console: serial + framebuffer
[helix] memory:  462 MiB usable
[helix] pmm:     510 MiB total, 461 MiB free (118064 frames)
[helix] heap:    260 KiB reserved
[helix] vmm:     page tables active
[helix] timer:   PIT 100 Hz, interrupts on
[helix] clock:   TSC calibrated

Type 'help' for a list of commands, 'sysinfo' for system info.

helix> 
```

`make test` boots the image, drives the shell over a serial socket, checks
155 shell behaviours (banner, prompt, `help`, `echo`, output redirection into an
ext4 file, `calc`, `cpu`, `mem`, `pmm`, `heap`, `memtest`, `vmtest`, `ticks`,
`uptime`, `date`, `time`, `sysinfo`, error handling, `color`, shell scripting
(`sh`, `export`, `$VAR`, `if`/`then`/`else`/`fi`, `test`), error handling, and a
caught CPU exception), and audits the framebuffer screenshot for readability.
It also saves that screenshot to `build/test/shell-screen.png`.

---

## Development philosophy

Every milestone must:

1. **Compile.**
2. **Boot in QEMU.**
3. **Be documented.**
4. **Leave the repository working.**
5. **Explain what changed.**

When something fails we show the error, explain it, fix it, and explain the fix.
We never pretend something works. If a subsystem is not implemented, the docs
say so.

---

## Design principles

- **Everything is an object.** Processes, threads, memory regions, display
  surfaces, network interfaces, storage volumes, channels and devices are all
  objects.
- **Handles, not file descriptors.** Applications receive opaque handles to
  objects, not Unix fds.
- **Capabilities, not root.** Authority is explicit. The capability mechanism
  (derivation, rights, revocation) is implemented. The named kinds planned for
  it, such as `Display.Draw`, `Network.Connect`, `Storage.Read`, `Storage.Write`
  and `Driver.Control`, are not yet defined in the code; device objects already
  hand out generic control capabilities (the T2 device object in
  [docs/09-apple-t2.md](docs/09-apple-t2.md) is the first). Least privilege is
  the default.
- **Message passing.** Objects communicate by sending messages through
  channels.
- **Isolated drivers.** Drivers are user-space services wherever practical.
- **Native first.** A clean native object API comes before any compatibility
  layer.

Read [docs/00-vision.md](docs/00-vision.md) for the full rationale and
[docs/01-boot.md](docs/01-boot.md) for a guided tour of how the current kernel
boots.

---

## Feature development flow

```
"*featureName*-test" -> merge with "MelDev" (I will experiment with this to kneed out the smaller issues) -> "Dev" (semi-stable, STATIC version of "MelDev") -> "main" (once we hit a good milestone)
```

---

## Roles of the current maintainers

Gold's jobs: 

* Create feature tests based on latest "MelDev" (you can keep on with the desktop tests, but I got it mostly down in "MelDev", then merged with "Dev".)
* Maintain milestones (I.e. PRs/merges from Dev to main)

Mel's jobs:

* Maintain MelDev, regularly put semi-stable builds into "Dev". 

---
## AI Disclaimer
This project is made with large help from Artifical Intelligence, We (me 'gold' and Mel) would love for real humans to help but in the meantime we'll keep developing and when the time comes we'll make sure this code is absolutely readable and clear. If you want to help out just shoot me a post on Bluesky! at https://bsky.app/profile/gold-craves-coffee.neocities.org 


## License

TBD by the project owner. Third-party components retain their own licenses:
`limine.h` is 0BSD, and the embedded 8×8 font (`kernel/src/font8x8.h`) is
public domain.
