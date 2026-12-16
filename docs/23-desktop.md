# 23. Desktop, first boot, sign-in and apps

Status: **built and QEMU-tested, with screenshots below.** Not yet tested on real hardware.

When the kernel has a framebuffer, boot holds the kernel log on screen, then shows a sign-in
screen. On a machine with no accounts it asks for the first account. After sign-in the desktop
opens with its icons, taskbar, Start menu, windows and apps. Every picture in this document is
from one scripted QEMU run (see "How these were captured").

## Boot

![Boot log, held on screen before sign-in](images/desktop/01-boot-log.png)

Boot prints the kernel log, then `[ui] sign-in` and "Sign-in screen in 15 seconds. Boot log is
held on screen." The log stays up for about 15 seconds so it can be read.

## First boot: create the first account

With no accounts on the machine, the sign-in screen becomes "Create the first account".

![First boot: create the first account](images/desktop/02-first-boot-create-account.png)

Mistakes are reported on the dialog:

![A user name with a character that is not allowed](images/desktop/03-first-boot-invalid-name.png)

![An empty password](images/desktop/04-first-boot-no-password.png)

Rules (`kernel/src/accounts.c`): the user name starts with a letter or `_`, then uses letters,
digits, `-` or `_`, at most 32 characters. The password is required and at most 128 characters.
Passwords are stored as PBKDF2-HMAC-SHA256 hashes with a random salt, in `/etc/users`.

## Desktop

![Desktop after the first account is created](images/desktop/05-desktop.png)

The desktop has five icons (My Computer, About Helix, Terminal, Text Editor, Browser) and a
taskbar with a Start button, window buttons, tray glyphs and a clock.

### Start menu

![Start menu](images/desktop/06-start-menu.png)

The Start menu has Pinned and All Programs lists, a "Search programs" box, places, and Shut
Down. Typing in the search box finds programs, as used for Settings and Network below.

### Right-click desktop menu

![Right-click desktop menu](images/desktop/28-desktop-right-click-menu.png)

The right-click menu has Refresh, Settings and About Helix.

## Apps

### About Helix

![About Helix](images/desktop/07-about-helix.png)

### Terminal

The Terminal runs kernel shell commands in its window.

![Terminal, empty prompt](images/desktop/08-terminal-empty.png)

![Terminal, help](images/desktop/09-terminal-help.png)

![Terminal, sysinfo](images/desktop/10-terminal-sysinfo.png)

![Terminal, mem](images/desktop/11-terminal-mem.png)

![Desktop after closing the Terminal](images/desktop/12-desktop-after-terminal.png)

### Text Editor

![Text Editor with typed text](images/desktop/13-text-editor.png)

The editor opens `note.txt`, shows Modified when changed, and has a Save button.

### Browser

![Browser, empty address bar](images/desktop/14-browser.png)

The Browser has an address bar and a plain-text view. In this run no page was loaded, so the
view stays empty; a page would need a web server on the network.

### My Computer

![My Computer](images/desktop/15-my-computer.png)

My Computer lists the ext4 root (`bin`, `etc`), with a preview pane, New folder, New file, Copy,
Edit and Delete.

### Settings

![Settings, Helix Aero Blue theme](images/desktop/20-settings-aero-blue.png)

Settings shows the theme, the signed-in account, accounts on the system, the screen size,
the wallpaper, the version and the clock.

The theme cycles with `t`, or with the button. Five themes exist:

| Aero Dark | Classic | Light | Dark |
| --- | --- | --- | --- |
| ![Aero Dark](images/desktop/21-theme-aero-dark.png) | ![Classic](images/desktop/22-theme-classic.png) | ![Light](images/desktop/23-theme-light.png) | ![Dark](images/desktop/24-theme-dark.png) |

![Back to Helix Aero Blue](images/desktop/25-theme-back-to-aero-blue.png)

The theme lives in memory only, so it resets at boot.

### Network

![Network, before the ping](images/desktop/26-network.png)

Type a host name or address and press Enter to ping it. The Lookup button resolves a name; in this run it printed "Lookup failed: no answer for that name", so name lookup is not shown working here.

![Network, ping of 10.0.2.2](images/desktop/27-network-ping-gateway.png)

In this run the ping of 10.0.2.2 (the QEMU gateway) printed "No reply" four times. Earlier
stages recorded replies from that gateway, so this is an observed result from this capture,
not a claim that networking works in every run.

### Text-mode shell (Ctrl+Alt+T)

![Text-mode shell](images/desktop/16-tui-shell.png)

Ctrl+Alt+T leaves the desktop for the text shell. Pressing it again returns:

![Desktop after returning from the text shell](images/desktop/17-desktop-back.png)

## Sign-out and sign-in

Esc with the Start menu closed leaves the desktop and returns to the sign-in screen.

![Sign-in screen](images/desktop/18-sign-in.png)

![Desktop after signing in again](images/desktop/19-desktop-signed-in.png)

## Keys

| Where | Keys |
| --- | --- |
| Desktop | Up/Down select an icon, Enter opens it, `s` opens the Start menu, Tab switches windows, `x` closes the focused window, Alt+Tab, Alt+F4, Esc leaves the desktop |
| Sign-in | Tab moves between fields, Enter signs in, Ctrl+Alt+T opens the text shell |
| My Computer | Up/Down select, Enter opens, Backspace goes up, `n` new folder, `f` new file, `c` copy, `e` edit, `d` delete (twice) |
| Settings | `t` cycles the theme |
| Network | Type a host, Enter pings |

## Known limits

- **Accounts do not survive a reboot.** The root filesystem is an ext4 image on a RAM disk that
  is formatted at every boot (`[ramdisk] ... no ext4 signature`, then `[accounts] no account
  table yet`). The first-boot screen returns on the next boot. Persistent storage is separate
  work (see docs/20-ahci.md and docs/21-fat32.md).
- The desktop draws to the UEFI GOP framebuffer. Virtio-gpu output is in docs/12-graphics.md.
- The ping in this run got no reply from the gateway; the Browser showed no page.
- Only QEMU has been used. Real hardware has not been tested.

## How these were captured

One QEMU boot, driven through the QEMU monitor (`sendkey` and `screendump`), with a fresh copy
of the image. The sequence:

1. Boot and capture the log and the first-boot screen.
2. Show the two error messages, then create the account.
3. Open each app with the keys above and capture it.
4. Toggle the Start menu, Settings and Network through the search box; cycle the five themes.
5. Sign out with Esc, then sign in again.

QEMU writes PPM images; `tools/ppm2png.py` converts them to PNG. The serial log from the run is
in `docs/images/desktop/serial-full-run.log`. To reproduce, build out of tree and boot it:

```sh
make BUILD_DIR=/tmp/helix-build image
make BUILD_DIR=/tmp/helix-build run
```
