# 35 — Audit: input, USB, xHCI, AppleSPI, ACPI (Dev, December 2026)

Read from the source on Dev, not from earlier descriptions. "Verified" means I read the code or ran it
under QEMU/TCG. Nothing here was run on the MacBook Air 7,2 or the iMac 11,2.

## 1. What exists

- **PCI** (`pci.c`): config access and `pci_find_class`.
- **UHCI** (`usb_host.c`, 1143 lines): controller start, frame list, control/interrupt/bulk transfers, root ports,
  hubs (nested), enumeration, HID boot keyboard and mouse, mass storage. Polled; no interrupts. QEMU only.
- **EHCI**: a handoff only (`ehci_release` resets the controller so ports go to companions). There is no EHCI driver.
- **xHCI** (`xhci.c`, 132 lines): finds the controller, maps registers, reads them. Writes nothing.
- **HID** (`usb_hid.c`): boot keyboard and mouse decoders; host-unit-tested.
- **PS/2** (`keyboard.c`, `ps2_mouse.c`): working under QEMU.
- **SPI** (`spi.c`, `intel_lpss_gspi.c`): generic layer and the Intel LPSS controller, polled 8-bit transfers.
- **Top-case** (`apple_topcase_spi.c`, 58 lines): a read-only probe that clocks one 256-byte frame and checks a CRC-16.
- **ACPI** (`acpi.c`, 132 lines): RSDP, XSDT/RSDT, FADT/DSDT discovery and checksums. No AML.

## 2. Incomplete

- UHCI has no hot-plug, no hub status-change handling and no interrupt delivery.
- xHCI has no rings, contexts, commands, events or transfers: it cannot enumerate anything.
- SPI: clock fixed at the slowest divisor, chip-select not acted on, no interrupt or GPIO use. No transfer has ever run on hardware.
- Top-case: no write path, no protocol, no keyboard or trackpad decoding.
- ACPI: no namespace, no AML, no GPIO or interrupt routing.

## 3. Incorrect or misleading

1. **`input_device_create()` returned NULL after allocating and registering a device** (leaking the pointer
   in a static table), and `object_create` refused `OBJECT_TYPE_INPUT_DEVICE` anyway. Nothing used it.
   Fixed (docs/34).
2. **The USB decoder kept one global state for all keyboards**, so two keyboards (or a keyboard plus its
   hub's second interface) corrupted each other's key-up detection. Fixed: state is per interface.
3. **`usb_host_init` reset every EHCI controller even when no UHCI companion exists.** On a chipset without
   companions that disables the only path to the ports. Changed: EHCI is left alone unless a UHCI controller is
   present, and a log line says so. See the iMac finding below.
4. **The PS/2 path read `0xFF` forever** on machines with no i8042 (the Macs). Fixed with a presence check.
5. `tests/usb-test.py` only counted HID reports, so it passed with key events dropped before the shell.
   Strengthened.
6. `docs/17-spi.md` said `apple_topcase_spi.c` "is **not** written" while the file exists as a read-only probe
   (docs/18). Corrected.
7. The object registry tests assumed zero live objects at boot; input devices are objects now. The harness
   compares against the input device count instead.

## 4. Missing interfaces

EHCI driver, xHCI driver, USB hot-plug and disconnect, report-protocol HID, GPIO controller, interrupt delivery to
drivers, AML interpreter, SPI interrupt/DMA, a syscall for user programs to read input.

## 5. Dependencies, in order

- **iMac 11,2:** an EHCI driver (async/periodic schedules, qTD/QH) **with split transactions to the internal
  rate-matching hub**, because low- and full-speed devices reach EHCI only through that hub.
- **MacBook Air 7,2 external USB:** a working xHCI driver (rings, contexts, slot/address, control and interrupt transfers).
- **MacBook Air 7,2 internal keyboard:** the top-case protocol, which needs the GSPI controller, the keyboard's
  data-ready interrupt (a GPIO described in ACPI) and probably an ACPI method to power the device. That means GPIO,
  interrupt routing and at least a minimal AML interpreter first.

## 6. Must not regress

Boot on both Macs, the QEMU suites (`make test`, BIOS, i686), PS/2 keyboard and mouse, the UHCI
path including mass storage, `usb-test.py` scenarios (hub, root port, no keyboard).

## The iMac 11,2 finding

The existing docs say the iMac's Ibex Peak PCH has "two EHCI controllers and six UHCI companions" (docs/07). The
Intel 5 Series / 3400 datasheet's table of contents lists two EHCI controllers (D29:F0 and D26:F0) and an
"Integrated USB 2.0 Rate Matching Hub" section, and the section titles I could read show no UHCI controller
([datasheet](https://manualmachine.com/intel/5/28639681-datasheet); I read only the table of contents, not the USB body text).
Your 3B34 and 3B3C leads are those two EHCI controllers. If that is right, the original driver reset both EHCI
controllers and gave their ports to companions that do not exist, which would explain "USB input unavailable". **This is not
confirmed on the machine.** The next boot there prints `[usb] ehci at ...` and the `pci` listing, which settles it.
If it is right, the real fix is an EHCI driver, which QEMU can only partly test: QEMU's EHCI handles full-speed devices
through companion controllers, not through a transaction translator.

## Hardware compatibility

| | QEMU (TCG) | MacBook Air 7,2 | iMac 11,2 |
|---|---|---|---|
| PS/2 keyboard and mouse | tested | no i8042 expected; **not tested** | no i8042 expected; **not tested** |
| UHCI + HID | tested | no UHCI expected; not tested | depends on the finding above; **not tested** |
| EHCI | handoff only | n/a | **no driver** |
| xHCI | discovery only (read-only) | **no driver**; not tested | n/a |
| Input subsystem | tested | not tested | not tested |
| SPI controller / top-case | absent-path only | **not tested** | n/a |
| ACPI tables | tested | **not tested** | not tested |
