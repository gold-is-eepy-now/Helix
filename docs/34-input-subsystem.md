# 34 — Input subsystem

Every keyboard and pointing device, on any bus, is an **input device object**
(`OBJECT_TYPE_INPUT_DEVICE`). Drivers publish events into it; the shell and desktop read events out
of whichever devices exist. Neither side names the other.

```
 USB (UHCI today; EHCI, xHCI planned) --\
 Apple SPI (planned) -------------------+--> input devices --> input_getchar / input_next_key
 PS/2 --------------------------------- /                      input_next_pointer (shell, desktop)
```

## Files

| File | Role |
|---|---|
| `kernel/src/input_queue.[ch]` | The event type and the bounded FIFO each device owns. No kernel dependencies, so it is unit-tested on the host. |
| `kernel/src/input_device.[ch]` | The device object, the registry (16 devices), capabilities, rights-checked handle access. |
| `kernel/src/input.[ch]` | What consumers call. Pollers, `input_next_key`, `input_next_pointer`, `input_getchar`. |
| `kernel/src/usb_hid.[ch]` | Boot-protocol decoders. State is per interface, events leave through a sink. |
| `kernel/src/keyboard.c`, `ps2_mouse.c` | PS/2 drivers; publish into input devices. |

## Events

`input_event_t { timestamp_ms, type, code, value }`

| type | code | value |
|---|---|---|
| `INPUT_EV_KEY` | Helix key code (ASCII or `KBD_KEY_*`) | 1 press, 0 release |
| `INPUT_EV_REL` | `INPUT_REL_X/Y/WHEEL` | signed movement |
| `INPUT_EV_BUTTON` | 0 left, 1 right, 2 middle | 1 down, 0 up |

Key codes are still Helix's internal ones (the layout is applied in the driver, US only). A
layout-independent scancode layer is future work.

## Lifecycle and rules

- `input_device_create(&info)` validates the description (known type and bus, at least one
  capability, a name) and returns the **driver's reference**. The registry keeps its own. It used to
  allocate a device and return `NULL`, and `object_create` refused the type, so nothing could ever have worked.
- `input_device_remove(dev)` unregisters, drops queued events and makes the device refuse
  further events and reads. The driver then calls `object_release`. The object is freed when the last
  reference or handle goes.
- `input_device_push` refuses an event kind the device did not declare in its capabilities and counts
  it as `rejected`. A full queue drops the **new** event and counts it as `dropped`. Consecutive movement
  events on one axis merge (saturating), so a mouse flood cannot push key presses out.
- Handle access: `input_device_read_handle` needs `OBJECT_RIGHT_READ`, `input_device_push_handle` needs `OBJECT_RIGHT_WRITE`.
- Queue operations run inside a thread critical section, because kernel threads can be preempted.
- Hardware that must be polled (USB host, PS/2 controller) registers with `input_register_poller`.
  `input_pump()` runs them; consumers never call a driver.
- The PS/2 path now checks for an i8042 controller: a status port that reads `0xFF` means none (the Macs have
  none), and PS/2 input is switched off instead of decoding `0xFF` forever.

## Shell commands

- `input` lists devices with bus, ids, capabilities and counters (pending, dropped, rejected, published).
- `input selftest` checks creation errors, event order, rights, undeclared kinds, merging, overflow, the
  consumer functions, removal, and that every object it created is freed.

## What was tested

| Check | Status |
|---|---|
| Event queue: order, capacity, wrap-around, drop counting, movement merging, saturation, NULL arguments (`tests/input-queue-unit.c`) | Unit-tested on the host |
| HID decoder: keys, modifiers, caps lock, rollover, auto-repeat, mouse buttons and wheel, short reports, **two keyboards independent** (`tests/usb-hid-unit.c`) | Unit-tested on the host |
| Device objects, registry, rights, removal, lifetime (`input selftest`) and PS/2 devices listed | QEMU/TCG |
| USB keyboard behind a hub and on a root port publishes events into its input device (`tests/usb-test.py`) | QEMU/TCG |
| Anything on the MacBook Air 7,2 or iMac 11,2 | **Not tested on physical hardware** |

A negative control for the USB path: with the USB sink made to drop key events, the original `usb-test.py`
still passed (it only counted reports). It now also requires the `USB keyboard` input device to show published events,
and fails with the sink broken.

## Not done

- No hot-plug: USB devices register at boot and are never removed.
- Report-protocol HID (no boot protocol) and descriptor parsing.
- Touchpad events; gamepads.
- A syscall for ring 3 to read input devices (kernel code and handles in the kernel table only).
- Per-device exclusive grab or focus; all consumers share the queues.
