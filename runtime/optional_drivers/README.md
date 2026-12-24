# Optional driver adapters

This directory contains **placeholder transport adapters**, not imported or
working upstream Linux drivers. The files define small Helix-facing structures
and stub operations for Ethernet, Wi-Fi, graphics and sound.

Examples from the current source:

- Ethernet allocation creates local structures, but registration is a no-op
  and transmit does not send a packet.
- Wi-Fi scan returns no real scan results; association updates local state
  rather than configuring a radio.
- Graphics creates a simulated context and its register/flush operations are
  stubs.
- Sound operations update placeholder state; WAV playback does not drive audio
  hardware.

The adapters do not compile or execute upstream Linux driver sources. The
`third-party/linux` submodule is an optional source dependency, but the
presence of a submodule or a build target does not mean a Linux driver has been
ported.

The KVM helper under `kvm/` is a Linux-host wrapper around `/dev/kvm`, not a
Helix kernel driver. The virtio target is explicitly a placeholder.

## Build status

The top-level Makefile exposes optional build targets, but these targets only
build the adapter objects and libraries present in this directory. They do
not produce usable hardware drivers. The KVM helper is skipped for Helix
userspace; the virtio library is not implemented.

## Future work

A real driver port needs a defined Linux compatibility API, interrupt and
timer services, PCI/BAR mapping, DMA APIs, firmware loading, device lifecycle
and integration with Helix's native device model. See
[../../docs/08-linux-compat.md](../../docs/08-linux-compat.md) for the
compatibility prototype's actual status.
