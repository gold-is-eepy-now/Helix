# 02 — The Helix shell and "programs" (Milestone 2)

Milestone 1 proved we could boot and print. Milestone 2 turns the kernel into
an interactive system you can drive by typing: a serial/PS/2 input layer, a
line editor, a small shell, and a command table of "programs".

> **Honest scope.** These programs are **kernel-resident built-ins**, like the
> applets in early Unix or BusyBox. Each one is a C function in
> `kernel/src/commands.c`. Running a separately-compiled user-space binary
> needs memory management, an ELF loader and system calls (roadmap M3–M9).
> This milestone gives you a usable command line now and a clean migration
> path to real programs later — the command-dispatch code does not change,
> only where the bodies come from.

---

## Boot to shell

The boot chain is unchanged (`docs/01-boot.md`), but `kmain` now does more
before the prompt appears:

```
power → UEFI → Limine → kmain()
                    │
                    ├─ console_init(fb)       serial + framebuffer ready
                    ├─ keyboard_init()        PS/2 driver ready
                    ├─ memory_init(...)       Limine memmap ready
                    ├─ sysinfo_set_firmware   x86 BIOS / UEFI / etc.
                    ├─ time_init()            TSC calibrated against the PIT
                    │
                    ├─ boot banner (HELIX OS / ...)
                    ├─ status lines (console, memory, clock)
                    │
                    └─ ui_run()
                         ├─ framebuffer present ─► sign-in screen ─► desktop
                         │                         Ctrl+Alt+T ─► TUI shell (helix>)
                         └─ no framebuffer ──────► shell_run() ─► helix>
```

On a machine with a framebuffer, boot goes straight to the sign-in screen, and PID 1
(`/bin/init`) is not started. Ctrl+Alt+T (Ctrl+T on the serial console) switches to the
TUI shell, a text shell on the screen. Ctrl+Alt+T again returns to the screen you came
from. Esc on the desktop signs out. The ring-3 shell is still available: `exec /bin/sh`
from the TUI shell or the desktop Terminal. Without a framebuffer the serial shell runs
as before, and `/bin/init` starts `/bin/sh`.

---

## The userland shell (ring 3)

`usershell` loads a separate program into a process of its own and runs it in
ring 3. The program is built from `userspace/shell/shell.c` and `userspace/libhelix.c`,
linked as a static ELF at `0x400000`, and embedded in the kernel as a blob
(`kernel/Makefile` generates the `.incbin`). The kernel's ELF64 loader maps its
`PT_LOAD` segments into a new address space, respecting the write and execute
flags, and zeroes bss.

The shell talks to the kernel through these native syscalls:

- `SYS_READ_INPUT` (22) with fd 0 returns one console character, or `-1` if none
  is waiting. Ring 3 runs with interrupts off, so the program polls it.
- `SYS_OPEN` (27), `SYS_CLOSE` (28) and `SYS_LSEEK` (29) open, close and
  reposition files. Paths are absolute (`/note.txt`) and resolve on the ext4 root.
  Flags are the Linux values (`O_WRONLY`, `O_CREAT`, `O_TRUNC`, …). The running
  process has a descriptor table of 16 entries, reset at each launch (one process runs
  at a time); 0, 1 and 2 are the console.
- `SYS_READ` (20) and `SYS_WRITE` (21) move bytes between a descriptor and a user
  buffer. `write` to fd 1 or 2 reaches the console. Both copy in 512-byte pieces
  after checking the user range is mapped and user-accessible.
- `SYS_BRK` (24) moves the program break. The heap starts at `0x10000000` and may
  grow to 2 MiB. Pages are mapped zeroed as the break moves up.
- `SYS_DEBUG_WRITE` (26) writes a user buffer to the console. Temporary; `SYS_WRITE`
  to fd 1 now does the same job.

Built-ins: `echo`, `cat`, `write`, `heap`, `history`, `help`, `exit`. Any other
word runs `/bin/<word>` as a child process, with the rest of the line as argv.
Up and Down recall the last 64 lines. Typing `exit` returns to the kernel shell
with status 0.

### Console escape sequences (0.5.107)

Ring 3 writes raw bytes through `SYS_DEBUG_WRITE`. A serial terminal interprets escape sequences
itself; the framebuffer console used to draw `ESC` as a glyph and print the rest as text. It now
understands a small ANSI subset (`kernel/src/fb.c`, `ansi_consume`):

| Sequence | Effect |
| --- | --- |
| `ESC [ n C` / `ESC [ n D` | cursor forward / back `n` cells (default 1), clamped to the line |
| `ESC [ K`, `ESC [ 0 K` / `ESC [ 2 K` | erase to the end of the line / erase the whole line |
| `ESC [ ... m` | `0` reset; `30-37`, `90-97` foreground; `40-47`, `100-107` background; `39`, `49` default; `1` and `22` ignored |

Every other sequence (cursor position, `?25l`, `6n`, ...) is consumed silently, so it never prints as
junk, and it does nothing. The state machine follows the published DEC ANSI parser diagram; the C is
Helix's own, written because no small permissively licensed parser was found to adapt (I did not
survey for one beyond the line-editor search). Checked under QEMU/TCG by `/bin/anstest` and pixel
counts of the exact colours in a screenshot (`tests/shell-test.py`); cursor movement and erase were
checked by eye on a screenshot, not by the suite. Not tried on real hardware.

### Line editing and command prediction (0.5.116)

The userland shell's line editor is **linenoise** (antirez and Pieter Noordhuis, BSD-2-Clause;
revision `97d2850`), trimmed and adapted for Helix: `userspace/shell/linenoise.c`. The adaptation
is derived by cutting and replacing named regions of the upstream file; every changed place is
marked `HELIX:` and the header lists what was removed (multi-line and mask modes, termios,
history files, the not-a-tty path) and what was added. The licence text is kept in
`userspace/shell/LINENOISE-LICENSE` and `third-party/NOTICE`.

Keys: Left, Right, Home, End, Delete, Backspace, Up/Down (history), Ctrl-A/B/E/F/K/U/W/T/D/P/N.
Helix delivers arrows as single key codes (0x101 to 0x107), so the ESC-sequence parsing is replaced
by a switch on those codes. The width is fixed at 80 columns.

**Prediction** is in the style of zsh-autosuggestions (see `third-party/NOTICE`; idea only, no code
copied). The text is drawn in grey after the cursor by linenoise's hint mechanism; the hint comes
from `userspace/shell/suggest.c` (pure functions, 21 host checks in `tests/suggest-unit.c`):

1. **History first:** the rest of the newest history line that starts with what you typed and is
   longer than it. Type `echo hel` after running `echo hello` and the shell offers `lo`.
2. **Then command names, for the first word only:** the shortest name from the built-ins and the
   files in `/bin` that starts with what you typed (`tr` offers `ue`).

**Right, End or Ctrl-E at the end of the line accepts it.** Tab on a first word cycles through the
matching command names (shortest first); Tab anywhere else accepts the hint. Accepting the hint,
the history accessors and the Helix key handling are Helix glue, not upstream code, and are marked
as such. `suggest.c` is hand-written Helix code (the hint source); everything that edits the line
is linenoise. QEMU/TCG only: checked by `tests/shell-test.py` (accept with Right and Tab, no
accept, name completion, Left-then-insert, Ctrl-A-then-insert). The grey colour itself was seen in
the serial byte stream (`ESC[0;90;49m`), not asserted in a screenshot by the suite.

At boot the kernel installs `/bin/init`, `/bin/sh` and `/bin/args` on the root,
starts `/bin/init` (PID 1), and `init` starts `/bin/sh`. The first prompt is
therefore the userland shell (`ring3> `); `exit` returns to the kernel shell.

> **Known limitations.** Files in `/bin` are copies of programs embedded in the
> kernel image; the root is a ramdisk, so they are rewritten every boot. The
> kernel shell still runs in the kernel. Userland file paths must
> be absolute and there are no directories, permissions, `dup` or pipes. Shrinking
> the break does not unmap pages until the process exits. `helix_malloc` does not
> coalesce freed blocks. The kernel-heap `SYS_ALLOC` remains for the test programs.

## The input layer — two devices, one stream

`kernel/src/input.c` polls the two sources of characters and returns the first
one that has something:

```
serial (COM1)  ─┐
                ├─►  input_getchar()  ─►  16550 UART driver + PS/2 driver
 PS/2 Keyboard ─┘
```

- **Serial** is checked first so automated tests can drive the shell over a
  socket. This is how `make test` actually types commands into the kernel.
- **PS/2 keyboard** uses scancode set 1 with a 128-entry US translation table
  and shift handling. Mode 0 "one-shot" + polling — no interrupts needed.

When you run `make run`, the serial terminal is your keyboard. To use the
graphical framebuffer console with the real screen and a PS/2 keyboard, run:

```sh
HEADLESS=0 make run
```

---

## The line editor

`kernel/src/shell.c` reads a line character by character:

- printable ASCII echoes and is appended;
- **Backspace** (0x7F or 0x08) rubs out the last character on every backend —
  serial sends `\b \b`, the framebuffer rewrites the cell in the background
  colour;
- **Enter** (`\r` or `\n`) submits the line;
- **Ctrl-C** cancels the current line and prints `^C`;
- **Ctrl-L** redraws the screen (useful after garbled terminal output).
- **Up / Down** recall earlier lines from the command history (see below).

### Command history

The shell remembers the last 16 non-empty lines it ran (`HISTORY_MAX` in
`shell.c`), oldest first. Consecutive duplicates are stored once.

- **Up** replaces the line being edited with the previous entry; **Down** moves
  forward again and finally restores an empty line.
- `history` lists the stored lines, numbered from 1.
- The history lives in kernel memory only. It is lost at reboot and is not
  saved to disk.

Arrow keys arrive as `KBD_KEY_UP` / `KBD_KEY_DOWN` from the PS/2 driver and as
`SHELL_KEY_UP` / `SHELL_KEY_DOWN` (0x101 / 0x102, outside the byte range) from
`keyboard_read()`, so they never collide with a typed character.

> **Known limitation.** Recalling a line redraws it with backspaces and new
> text. On a serial terminal with no screen model, a longer line can leave the
> tail of the old text visible until the next redraw. The command that runs is
> correct; only the display can be untidy.

> **Not yet.** The history is a feature of the kernel-resident shell. A
> ring-3 userland shell with its own history is planned; it depends on the
> kernel `read_input` syscall (SYS_READ_INPUT), which is not implemented yet.

The serial terminal handles its own cursor; the framebuffer shows an
underscore at the next character cell, erased and redrawn on every keystroke
so it never smears.

---

## The console: one stream, two backends, colour

`kernel/src/console.c` is the only place the rest of the kernel writes. It
fans text out to:

| Backend | Colour representation |
|---|---|
| Serial (any ANSI terminal) | ANSI SGR escape sequences |
| Framebuffer | Packed RGB computed from the same palette enum |

That means a line printed in `CONSOLE_RED` shows as red both on your terminal
and on the graphical screen — without any caller having to know which backend
they got.

### Readability, and a real bug we fixed

The first version of this had a nasty bug, and it is worth understanding
because it is a classic. Foreground and background were packed by the *same*
function, and `CONSOLE_DEFAULT` mapped to near-white `#E0E0E0`. So the moment
any command set a foreground colour, `apply_colors()` also set the framebuffer
**background** to near-white. Every glyph cell after that was white-backed,
and the bright cyan/green/magenta text was painted on top of it — which is
unreadable. (A pixel audit of a screenshot found ~102,000 solid-white
background pixels; after the fix, 0.)

The fix has three parts:

1. **Pack foreground and background separately.** `fb_pack(colour, is_bg)`:
   the default *background* is black, the default *foreground* is soft white.
   They must never be the same value.
2. **A muted, high-contrast palette.** The framebuffer uses soft, One-Dark-ish
   tones (e.g. green `#98C379`, cyan `#56B6C2`) rather than fully saturated
   neon, so long sessions stay comfortable.
3. **Serial colours that work on light and dark terminals.** We emit
   *standard-intensity* ANSI codes; the "bright" palette entries become
   **bold + standard colour** (`\x1b[1;32m`), which terminals render as bright
   on a dark background and as a saturated dark colour on a light one. Raw
   bright codes (`90`–`97`) were the part that vanished on white.

If even that is hard to read on your terminal, use the escape hatch:

```
helix> color off
```

That suppresses ANSI colour entirely and lets your terminal's own default
foreground/background through. `color on` restores it. The framebuffer keeps
its palette either way, since we control that background.

The test harness now guards this: `tests/shell-test.py` audits the screenshot
and fails if it finds solid light-coloured background blocks behind text.

---

## Redirection and pipes

The kernel shell supports the Unix-style operators `>`, `>>`, `<` and the pipe.

```
helix> echo hello world
hello world
helix> echo hello world > /tmp/greet
helix> echo hi >> /tmp/greet
helix> ls /tmp
[FILE] greet (15 bytes)
```

### How output redirection works

`> file` and `>> file` run the command, then write what it printed to the file.
Two pieces make that work:

1. **Capture.** Before a command runs with a file target, the shell installs a
   console sink (`console_set_sink` in `kernel/src/console.c`). While a sink is
   set, `console_write` and `console_putc` hand their bytes to the sink instead
   of fanning out to the serial and framebuffer backends. The sink collects the
   bytes into the shell's capture buffer; when the command is done the sink is
   removed.
2. **File.** The captured bytes go to ext4 with `ext4_write`, via the shell's
   `write_to_file` helper. A target that does not exist yet is created in its
   parent directory; a target that does exist is truncated first (`>`), or the
   write is appended to the current end (`>>`).

The path itself is resolved like every other shell path: absolute paths start
at the ext4 root, relative paths at the shell's working directory (`cd`), split
into parent directory plus entry name.

### Files and reading back

`cat`, `ls`, `mkdir`, `touch`, `rm`, `cp`, `mv`, `df` and `find` all work on the
ext4 root filesystem through the shell's shared path resolver, so `cat` can
read back what `>` wrote.

### Known limitations

- `<<` (heredoc) is parsed but not implemented; `< file` reads the file into
  the command's stdin buffer.
- Argument quoting is not implemented: `echo "hi"` prints and writes `"hi"`,
  quotes included.
- There is no stderr channel yet, so a command's diagnostics ride along with its
  captured output.
- Pipes (`cmd | cmd2`) capture a segment's output into the next command's stdin;
  not every builtin reads that buffer yet.

---

## Scripts (`.sh`)

`sh <file>` runs a file of helixsh commands, one per line. This is the whole
scripting story today (`kernel/src/shell_script.c`):

- **Comments and blank lines.** A line whose first non-space character is `#`
  is ignored. A trailing `# ...` on a command line is *not* stripped (there is
  no quoting yet, so `#` inside a line is ordinary text).
- **Variables.** `export NAME=VALUE` stores a value, `unset NAME` removes it,
  `export` with no arguments lists what is set. `$NAME` and `${NAME}` expand
  in every command line, interactive or scripted; an unset name expands to
  nothing. The table holds 32 variables.
- **Conditionals.** `if <command>` runs `then`-block when the command's exit
  status is 0, `else`-block when it is not, and `fi` ends it. The optional
  trailing `then` keyword may be written or left out.
- **Conditions.** `test` (and its `[ ... ]` spelling) is what `if` usually
  tests:
  `test -f FILE`, `-d DIR`, `-e PATH`, `-z STR`, `-n STR`, `STR`,
  `A = B`, `A != B`, and integer `A -eq B` / `-ne` / `-lt` / `-gt` / `-le` / `-ge`.
- **Status.** Every command sets the shell's last status: `true` is 0, `false`
  is 1, a name that is not in the table is 127, `test` reports its own answer,
  and `exec` passes the program's exit code through.

```text
helix> export GREETING=hello
helix> echo $GREETING world
hello world
helix> sh /demo/report.sh
```

`/demo/report.sh`:

```text
# a comment line
export WHO=helix
echo report for $WHO
if test -f /etc/hostname then
  echo hostname is present
else
  echo no hostname
fi
```

**Ceiling (deliberate):** no loops, no functions, no quoting, no `elif`, no
`$?`, no `$1`/`$@` for the script's own arguments, and `sh` takes no arguments
to pass on. Each one needs another pass over the line; add them when a script
in this tree needs one. Scripts also share the shell's other limits: a line is
at most 255 characters, a script file at most 256 KiB, and `if` nesting is 16
levels deep.

---

## The commands — the first Helix "programs"

Adding a program is two steps: write the function, add a row in `helix_commands`.

### The signature

```c
static void cmd_myprog(int argc, char **argv) { ... }
```

`argv[0]` is the command name. Any extra tokens are the arguments.

### Registering it

In `kernel/src/commands.c`:

```c
const command_t helix_commands[] = {
    /* ... existing entries ... */
    {"myprog", "one-line description",          cmd_myprog},
};
```

`helix_command_count` is computed automatically. Reboot, and `help myprog`
shows it; typing `myprog arg1 arg2` runs it.

### What is there today

| Command | What it does |
|---|---|
| `help` | list commands with their one-line description |
| `sysinfo` / `neofetch` / `about` | Neofetch-style system info panel |
| `cpu` | CPU vendor (CPUID leaf 0) and brand (leaves 0x80000002–4) |
| `mem` | total/usable RAM and a row-by-row physical memory map |
| `pmm` / `heap` | physical-frame and kernel-heap statistics |
| `memtest` / `vmtest` | self-tests for heap and virtual-memory operations |
| `stacktest` | checks dedicated stack, guard-page fault recovery and NX enforcement |
| `objects` | live object count and kernel handle-table usage |
| `input` | list registered input devices (bus, ids, capabilities, counters); `input selftest` checks the input subsystem (docs/34) |
| `shm [label]` | pages held by shared-memory regions and the allocator's frame count (docs/33) |
| `objtest` | self-test for object references, handle rights and closing |
| `captest` | self-test for capability derivation, rights checks and revocation, including denial cases |
| `zombietest` | process-table reclaim: 24 unwaited `/bin/faultprog` runs all start (a full 16-slot table no longer sticks), the table stays bounded, nothing leaks, a waited process still returns its status and a second wait fails |
| `authtest` | per-process authority mask: `/bin/authtest` drops write, create, network, input, info and spawn authority step by step; checks narrowing works, widening is refused, a child inherits the narrowed mask, and the kernel counted exactly eight refusals |
| `faulttest` | ring-3 fault isolation: `/bin/faultprog` crashes in seven ways (write to 0, read of a kernel address, `ud2`, `hlt`, port I/O, divide by zero, running off the stack) next to a healthy neighbour; checks each ends only its own process with status `0x1000 + vector`, at the address it caused, and that pages, heap and objects are not leaked |
| `objstress` | object/handle stress test: three preempted kernel threads share one object and one handle table; checks exact reference counts, no shared or lost handle slot, and that the object list leaks nothing |
| `threadtest` | thread lifecycle self-test: 60 short threads (both exit paths) reuse stacks instead of piling them up, a burst of 28 returns surplus stack frames to the frame allocator, and finished threads leave the run queue |
| `heaptest` | stress test for the kernel heap under real timer preemption: three kernel threads allocate, fill, verify and free random blocks for a few seconds; checks that preemptions happened, no block was shared, and the heap's links and accounting are intact (`heap_check`) |
| `ipctest` | self-test for channel timeouts and wake-ups: an empty receive times out, a timed-out send leaves nothing pending, a sleeping sender wakes a parked receiver |
| `ticks` / `uptime` | PIT timer progress and time since boot |
| `uptime` | seconds and milliseconds since boot |
| `date` | current calendar date and time in UTC (`Mon Nov  2 21:34:26 UTC 2026`) |
| `time` | current wall-clock time in UTC (`21:34:26`) |
| `version` | name, version, codename |
| `usb` | USB controllers, hubs, and HID devices with their reports |
| `fat <dev> info\|ls [path]\|cat <path>\|sum <path>` | read a FAT32 volume on a block device such as `sata1` (read-only; `cat` stops after 4096 bytes and shows non-printable bytes as `.`; see docs/21-fat32.md) |
| `disk` | list SATA disks on the AHCI controller (`sataN`) and USB mass-storage disks (`usbN`), with size, and print the signature of sector 0 (read-only; see docs/20-ahci.md and docs/22-usb-storage.md) |
| `t2info` | Apple T2 security SoC: mailbox function, BAR addresses, firmware handshake state, device object and control capability (see docs/09-apple-t2.md) |
| `echo` | prints its arguments |
| `sh <file>` | run a helixsh script file: one command per line, `#` comments, `$NAME` expansion, `if`/`else`/`fi` (see "Scripts" above) |
| `export NAME=VALUE` | set a shell variable; with no arguments, list the ones that are set |
| `unset NAME` | remove a shell variable |
| `test ...` | condition for `if`: `-f`/`-d`/`-e`/`-z`/`-n`, `A = B`, `A -eq B` (also spelled `[ ... ]`) |
| `history` | lists the lines typed so far, numbered (Up/Down recall them) |
| `usermode` | runs a built-in test program in ring 3; it writes a line through the syscall gate and exits with status 7 |
| `users` | lists accounts: the console `root` (uid 0) and the accounts in `/etc/users` |
| `mkusr <name> <password>` | creates an account; passwords are stored as PBKDF2-HMAC-SHA256 hashes with a random salt |
| `su <name> <password>` | switches the console to an account after checking its password; `su root` needs no password |
| `passwd <new>` | changes the password of the current account (not root) |
| `whoami` | prints the current identity |
| `usershell` | runs the userland shell in ring 3 (an ELF loaded into its own process); type `exit` to return. Inside it: `cat <path>`, `write <path> <text>` and `heap` (a 64 KiB brk heap check) |
| `init` | runs `/bin/init` (PID 1) in ring 3; it starts `/bin/sh` |
| `exec` | `exec <path> [args...]`: runs a program from the root and waits for it |
| `architect` | a joke, after the Backrooms film |
| `calc` | `calc <a> <op> <b>` for `+ - * / %` (integers only). A joke: about one time in four, `calc 9 + 10` prints `= 21` and `you stupid` |
| `clear` | clear the screen |
| `color` | turn ANSI colour on/off: `color on`, `color off` |
| `log` | show the kernel event log, oldest first: scheduler, syscalls, process spawn/exit, shell lines, input, USB mouse, exceptions. `log clear` forgets earlier events; `log serial on`/`off` echoes every event to the serial console as it happens. The log is also dumped automatically when a CPU exception is taken |
| `net` | network card: MAC, link state, and frame counters (`net test` sends an ARP request to the QEMU gateway 10.0.2.2 and waits for the reply). Needs `-netdev user,id=n0 -device e1000,netdev=n0`; without a card it says so |
| `ping <a.b.c.d \| name>` | four ICMP echo requests, one second each; prints each reply's round-trip time in microseconds, then a count. `ping 10.0.2.2` gets replies under QEMU. A dead address times out. A host name is resolved first |
| `nslookup <name>` | resolve a name to an IPv4 address with the DNS server (10.0.2.3 under QEMU). Prints "not found" for a name that does not exist |
| `tcpget <a.b.c.d> <port> <path>` | open a TCP connection, send `GET <path>` (HTTP/1.0), and print the byte count and the status line. Example: `tcpget 10.0.2.2 8765 /` against a host web server |
| `tcpsend <a.b.c.d> <port> <count>` | connect, send `count` bytes (1 to 65536) of a fixed test pattern, close. Prints the byte sum and this transfer's fast retransmits, timeouts and duplicate ACKs |
| `tcpsink <port>` | accept one connection, read until the peer closes, print the byte count and sum and this transfer's loss-recovery counters |
| `netdrop <n>` | test hook: do not send every Nth outgoing TCP data segment (0 turns it off). QEMU never loses packets, so this creates the loss that recovery repairs |
| `tcplisten <port>` | listen on a TCP port, accept one connection (up to 30 s), read one line, answer `helix: <line>`, and close. Connect from the host to test it; the suite uses QEMU's hostfwd to reach guest port 7070 |
| `gpu` | list the display outputs of the virtio-gpu device (QEMU: `-device virtio-gpu-pci`); prints "no virtio-gpu device ready" when there is none |
| `fetch <http://host[:port]/path>` | HTTP/1.1 GET: prints the status, body length and content type, and the redirect target if there is one. Only `http://`; `https://` is refused for now. Example: `fetch http://10.0.2.2:8766/index.html` |
| `dhcp` | get an address, mask, router and DNS server from a DHCP server, replacing the static configuration. Runs when asked, not at boot |

| `halt` | halt the machine (you may close the QEMU window) |
| `reboot` | reset the machine |

The ring-3 `/bin/ping <a.b.c.d>` does the same through `SYS_NET_PING` (syscall 36): the kernel sends and times each echo, and the program prints the results. `/bin/nslookup <name>` asks the kernel to resolve a name (`SYS_NET_RESOLVE`, syscall 37). `/bin/libctest` checks the C library subset (`strdup`, `strstr`, `fseek`/`ftell`) and the timer-based `sleep`. The kernel-shell command `rdrv` runs `/bin/vblkdrv`, a virtio-blk driver in ring 3, on the second virtio disk, completing requests by interrupt when the device has a routable PIC line (docs/30-ring3-driver.md, docs/38-irq-delivery.md). `/bin/svctest` registers a channel by name and a child finds it with no inherited handle (docs/43-service-registry.md; run `svctest` from the userland shell). `/bin/xfertest` starts `/bin/xferchild` and passes it capabilities over a channel while both run (docs/41-handle-transfer.md; run `xfertest` from the userland shell, or `exec /bin/xfertest` from the kernel shell). The kernel-shell command `rsvc` runs the same ring-3 driver as a block service: the kernel shell reads and writes sectors of the second virtio disk through a channel (docs/40-block-service.md); `rsvc recover` crashes the driver on purpose, recovers and restarts it (docs/42-crash-recovery.md); `rsvc supervise` shows a supervisor that restarts it by itself and gives up after a restart budget (docs/45-supervisor.md). The kernel-shell command `rust` says whether the Rust part of the kernel is built in and runs its self-test (docs/44-rust.md). The kernel-shell command `iotest` gives `/bin/iotest` I/O-port capabilities on the CMOS ports (docs/39-port-io.md). The kernel-shell command `devtest` gives `/bin/devtest` device-region capabilities (see docs/29-device-capabilities.md). `/bin/blksvctest` starts `/bin/blksvc`, a block-device service in ring 3, and reads and writes sectors through a channel. `/bin/conctest` spawns two `/bin/conchild` processes (`SYS_SPAWN` 42, `SYS_WAIT` 43), hands each a channel and checks values cross between processes. `/bin/chantest` is a ring-3 self-test of the channel calls (`SYS_CHANNEL_CREATE` 38, `SYS_CHANNEL_SEND` 9, `SYS_CHANNEL_RECV` 10); run it from the userland shell, since only that shell starts `/bin` programs.

### The `sysinfo` panel

`kernel/src/sysinfo.c` gathers everything we actually know about the machine
and prints it beside a small ASCII logo:

```
   ##      ##   founder@helix
   ##      ##   -------------
   ##      ##   OS:       Helix OS 0.5.71-dev.20261117.MELDEV
   ###########  Kernel:   x86_64, long mode
   ###########  Uptime:   <...>
   ##      ##   Shell:    helixsh
   ##      ##   CPU:      <CPUID brand string>
                 Memory:   <usable> MiB usable / <total> MiB total
                 Display:  <fb width>x<height>x<bpp>
                 Boot:     Limine (<BIOS|UEFI 32|UEFI 64|...>)
```

The logo cycles between cyan and bright magenta per line for a faint helix
vibe; the user/host header is bright green; the separator is grey; the rest is
the default colour so labels and values stay readable.

---

## How we know what the machine is

### Time (TSC + PIT)

`kernel/src/time.c` uses the CPU timestamp counter (`rdtsc`) and calibrates it
once against the 8253/8254 PIT (whose frequency is the textbook
**1.193182 MHz**). The result is an uptime accurate to a microsecond or so,
without ever needing an interrupt:

```
PIT channel 2, mode 0 (one-shot), count = 50 ms worth of ticks
measure TSC delta while waiting for OUT to go high
TSC ticks per ms = delta / 50
```

If calibration ever fails (no PIT response), uptime returns `unavailable`.

### Wall clock (Limine boot timestamp + CMOS RTC)

The TSC only counts from boot, so it cannot say what day it is. The calendar
comes from two sources:

1. **Limine `date_at_boot` request** — the bootloader hands the kernel a Unix
   timestamp (seconds since 1970-01-01 UTC). The kernel stores it as the boot
   epoch and adds elapsed uptime to get "now".
2. **CMOS RTC** (`kernel/src/time.c`, ports `0x70`/`0x71`) — the fallback when
   the bootloader has no timestamp. The MC146818 registers are read in BCD or
   binary mode, 12- or 24-hour, with the century register used when the
   chipset provides it. Nonsense readings are rejected instead of being
   printed.

Both paths end in `time_epoch()` (seconds since the Unix epoch) and
`time_now_utc()` (calendar fields). `date` and `time` print those fields, and
the ext4 inode timestamps use the same source instead of "seconds since boot".

### Memory map (Limine)

`kernel/src/memory.c` walks the `limine_memmap_request` response and reports
total, usable and each range by human-readable type (`usable`, `reserved`,
`ACPI`, `framebuffer`, …).

### CPU identification (CPUID)

`kernel/src/cpu.c` calls CPUID leaves 0 (vendor) and 0x80000002–4 (brand). On
QEMU we see `QEMU Virtual CPU version 2.5+`; on real silicon we see the real
brand string.

---

## New C / x86 concepts you now own

| Concept | Where | Plain meaning |
|---|---|---|
| `inb`/`outb` | `io.h` | x86 port I/O — how the CPU talks to legacy devices. |
| CPUID | `cpu.c` | Asking the CPU about itself; each "leaf" is a category of answers. |
| RDTSC | `time.c` | The CPU's high-resolution cycle counter. |
| The PIT (8253/8254) | `time.c` | A simple fixed-frequency counter the OS uses to get a wall-clock reference. |
| CMOS RTC (MC146818) | `time.c` | The PC's battery-backed clock; read through ports `0x70`/`0x71`. |
| ANSI SGR escapes | `console.c` | The byte sequences terminals interpret as colour. |
| `pause` | `shell.c` | An x86 hint instruction that lowers power in a polling spin loop. |
| Forward type idempotence | `memory.h` | Forward declarations plus a pointer-only API to avoid dragging `<limine.h>` into every caller. |

---

## How to drive it

```sh
make             # rebuild
make test        # the interactive harness — types real commands, checks real output
make run         # boot with serial on your terminal; type 'help'
```

The interactive harness reports:

```
[shell-test] RESULT: PASS (15 checks)
```

Every line of the customer transcript above in this document was captured by
that harness.

---

## What's deliberately still missing

To stay inside "Never pretend it works", these are still absent:

- **Dynamic memory.** Up to ~800 bytes of stack/bss is enough for this
  milestone; a real allocator lands in M3.
- **Interrupts.** We poll everything, which means `cpu pause` instead of sleep.
- **A scheduler and user space.** A real program process with its own stack and
  address space is M7–M9.
- **Filesystem.** Commands are kernel-resident. Once there is one (M11), the
  same command table can be backed by `helix/programs/`.
- **History and completion.** We deliberately skipped up-arrow history to keep
  the line editor honest; it is a small follow-up.

## Text editors

- **Browser window** (desktop, last icon): type an address and press Enter (`http://` is added if missing). The page is fetched over HTTP and shown as plain text: tags are dropped, scripts and styles are skipped, lines wrap at word breaks. Up and Down scroll; Esc closes the window. The fetch blocks the desktop until the response arrives or times out (5 seconds per step). Redirects (301, 302, 303, 307, 308) are followed up to three times. Only `http://` works; `https://` shows an error.
- **Text Editor window** (desktop): opens `note.txt` in the root directory. Type
  with the keyboard; arrows, Home, End, Delete and Backspace move and erase.
  Click the Save button to write the file; Esc closes the window (the text is kept
  until the desktop exits). Typing redraws only the editor window.
- **`/bin/edit FILE`** (ring 3): a line editor. Each line you type is a command:
  `p` prints the file with numbers, `a TEXT` appends a line, `i N TEXT` inserts
  before line N, `r N TEXT` replaces it, `d N` deletes it, `w` saves, `q` quits
  (refused with unsaved changes; `q!` quits anyway), `h` lists these.
