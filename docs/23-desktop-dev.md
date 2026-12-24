# Dev branch screenshots

Screenshots of the `Dev` branch (version 0.5.98-dev.20261217), taken from one scripted QEMU boot.
Everything here was observed in that run; nothing has been run on real hardware.

The desktop implementation was originally brought over from `docs/23-desktop.md`
on `desktop-test`. At the time these screenshots were captured, the Dev
snapshot was recorded as `d813531`; the current Dev branch has advanced since
then.

## Boot and first boot

![boot log](images/dev-desktop/01-boot-log.png)

![first boot create account](images/dev-desktop/02-first-boot-create-account.png)

![first boot invalid name](images/dev-desktop/03-first-boot-invalid-name.png)

![first boot no password](images/dev-desktop/04-first-boot-no-password.png)

## Desktop and Start menu

![desktop](images/dev-desktop/05-desktop.png)

![start menu](images/dev-desktop/06-start-menu.png)

![about helix](images/dev-desktop/07-about-helix.png)

![desktop after terminal](images/dev-desktop/12-desktop-after-terminal.png)

![desktop right click menu](images/dev-desktop/28-desktop-right-click-menu.png)

## Apps

![terminal empty](images/dev-desktop/08-terminal-empty.png)

![terminal help](images/dev-desktop/09-terminal-help.png)

![terminal sysinfo](images/dev-desktop/10-terminal-sysinfo.png)

![terminal mem](images/dev-desktop/11-terminal-mem.png)

![text editor](images/dev-desktop/13-text-editor.png)

![browser](images/dev-desktop/14-browser.png)

![my computer](images/dev-desktop/15-my-computer.png)

![network](images/dev-desktop/26-network.png)

![network ping gateway](images/dev-desktop/27-network-ping-gateway.png)

## Settings

![settings aero blue](images/dev-desktop/20-settings-aero-blue.png)

![theme aero dark](images/dev-desktop/21-theme-aero-dark.png)

![theme classic](images/dev-desktop/22-theme-classic.png)

![theme light](images/dev-desktop/23-theme-light.png)

![theme dark](images/dev-desktop/24-theme-dark.png)

![theme back to aero blue](images/dev-desktop/25-theme-back-to-aero-blue.png)

## Sign-in and text shell

![tui shell](images/dev-desktop/16-tui-shell.png)

![desktop back](images/dev-desktop/17-desktop-back.png)

![sign in](images/dev-desktop/18-sign-in.png)

![desktop signed in](images/dev-desktop/19-desktop-signed-in.png)

## Themes

Settings cycles five themes with `t` (or the Theme button). Settings names the active theme:

| Theme | Screenshot |
| --- | --- |
| Helix Aero Blue (default) | ![Aero Blue](images/dev-desktop/20-settings-aero-blue.png) |
| Helix Aero Dark | ![Aero Dark](images/dev-desktop/21-theme-aero-dark.png) |
| Helix Classic | ![Classic](images/dev-desktop/22-theme-classic.png) |
| Helix Light | ![Light](images/dev-desktop/23-theme-light.png) |
| Helix Dark | ![Dark](images/dev-desktop/24-theme-dark.png) |

The screenshot after cycling back shows Helix Aero Blue again:

![Back to Helix Aero Blue](images/dev-desktop/25-theme-back-to-aero-blue.png)

## Wallpapers

Settings cycles 13 wallpapers with `w` (or the Wallpaper button). The first follows the theme; the
others are fixed gradients. The button names the current one. These captures come from the same
QEMU run, in order, from Helix Aero Blue.

| Wallpaper | Screenshot |
| --- | --- |
| Theme default | ![Theme default](images/dev-wallpapers/w00-theme-default.png) |
| Sunset Bright | ![Sunset Bright](images/dev-wallpapers/w01.png) |
| Sunset Dark | ![Sunset Dark](images/dev-wallpapers/w02.png) |
| Aurora Bright | ![Aurora Bright](images/dev-wallpapers/w03.png) |
| Aurora Dark | ![Aurora Dark](images/dev-wallpapers/w04.png) |
| Dusk Bright | ![Dusk Bright](images/dev-wallpapers/w05.png) |
| Dusk Dark | ![Dusk Dark](images/dev-wallpapers/w06.png) |
| Ocean Bright | ![Ocean Bright](images/dev-wallpapers/w07.png) |
| Ocean Dark | ![Ocean Dark](images/dev-wallpapers/w08.png) |
| Forest Bright | ![Forest Bright](images/dev-wallpapers/w09.png) |
| Forest Dark | ![Forest Dark](images/dev-wallpapers/w10.png) |
| Candy Bright | ![Candy Bright](images/dev-wallpapers/w11.png) |
| Candy Dark | ![Candy Dark](images/dev-wallpapers/w12.png) |

The wallpaper lives in memory only, so it resets at boot.
