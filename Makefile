# Helix OS — top-level build
#
#   make            build the bootable disk image (default target)
#   make kernel     build only the kernel ELF
#   make deps       download the Limine bootloader binaries
#   make linux-submodule   initialize the optional Linux kernel submodule
#   make linux-drivers     build optional Linux drivers from the submodule
#   make run        boot the image in QEMU (serial on your terminal)
#   make test       boot headlessly and verify the boot banner
#   make clean      remove build output
#
# Every path is overridable, which is how the sandbox builds out-of-tree:
#   make BUILD_DIR=/home/user/helix-build test
#
# Optional Linux kernel submodule for driver sources. This is an OPTIONAL
# dependency — Helix builds and boots cleanly without it. To enable it:
#   make linux-submodule
#   make linux-drivers

BUILD_DIR ?= $(CURDIR)/build

# Host compiler for the unit tests that run on the build machine (not the kernel).
HOST_CC ?= cc

export BUILD_DIR

# Path to BUILD_DIR as seen from the kernel/ subdirectory (make -C kernel).
# Kept relative when BUILD_DIR lives under this tree: GNU Make splits target
# names on whitespace, so an absolute path containing spaces (repo checked out
# under ".../Skibide Ohio Rizleer/...") breaks every pattern rule in
# kernel/Makefile. findstring/subst are used instead of filter/patsubst
# because those split their arguments on spaces.
ifeq ($(findstring $(CURDIR)/,$(BUILD_DIR)),$(CURDIR)/)
KERNEL_BUILD_DIR := ../$(subst $(CURDIR)/,,$(BUILD_DIR))
else
KERNEL_BUILD_DIR := $(if $(filter /%,$(BUILD_DIR)),$(BUILD_DIR),../$(BUILD_DIR))
endif

LIMINE_VERSION := v12.9.6
LIMINE_URL     := https://github.com/Limine-Bootloader/Limine/releases/download/$(LIMINE_VERSION)/limine-binary.tar.gz
DEPS_DIR       := $(BUILD_DIR)/deps
LIMINE_DIR     := $(DEPS_DIR)/limine-binary
IMAGE          := $(BUILD_DIR)/helix.img

# Optional Linux kernel submodule paths
LINUX_SUBMODULE_DIR ?= third-party/linux
LINUX_SUBMODULE_INITIALIZED ?= $(shell test -d "$(LINUX_SUBMODULE_DIR)" && echo yes || echo no)

.PHONY: all kernel deps bios-iso bios-test i686-kernel i686-iso i686-bios-test linux-submodule linux-drivers linux-drivers-ethernet linux-drivers-wifi linux-drivers-graphics linux-drivers-sound linux-drivers-kvm linux-drivers-virtio image iso disks run run-with-linux-drivers test audio-test test-with-linux-drivers clean install userspace-apps img-with-linux-drivers mac-darwin-compat mac-test

all: image

img-with-linux-drivers: linux-submodule linux-drivers all
	@make image

install: kernel deps
	@BUILD_DIR="$(BUILD_DIR)" sh tools/install.sh

kernel:
	@$(MAKE) -C kernel BUILD_DIR="$(KERNEL_BUILD_DIR)"

# Not a file target: BUILD_DIR may contain spaces, and Make cannot use such a
# path as a target name. Existence is checked in the shell instead.
deps:
	@if [ ! -f "$(LIMINE_DIR)/BOOTX64.EFI" ]; then \
		mkdir -p "$(DEPS_DIR)"; \
		echo "[deps] downloading Limine $(LIMINE_VERSION)"; \
		curl -fL --silent --show-error --retry 5 --retry-delay 10 --retry-all-errors \
		  -o "$(DEPS_DIR)/limine-binary.tar.gz" "$(LIMINE_URL)" \
		  || { rm -f "$(DEPS_DIR)/limine-binary.tar.gz"; \
		       echo "[deps] Limine download failed (the server may be busy). Re-run make to retry."; exit 1; }; \
		tar xzf "$(DEPS_DIR)/limine-binary.tar.gz" -C "$(DEPS_DIR)"; \
	fi
	@echo "[deps] Limine ready in $(LIMINE_DIR)"

# Initialize the optional Linux kernel submodule (git submodule update --init).
# This is a no-op if the submodule is already present. It is required before
# building optional drivers.
linux-submodule:
	@if [ "$(LINUX_SUBMODULE_INITIALIZED)" != "yes" ]; then \
		echo "[submodule] Initializing Linux kernel submodule at $(LINUX_SUBMODULE_DIR)..."; \
		git rev-parse --git-dir >/dev/null 2>&1 \
		  || { echo "[submodule] ERROR: this is not a git checkout (no .git). Submodules need a git clone; a zip or archive cannot be initialised."; exit 1; }; \
		git submodule update --init --recursive $(LINUX_SUBMODULE_DIR) \
		  || { echo "[submodule] ERROR: could not initialise $(LINUX_SUBMODULE_DIR)"; exit 1; }; \
		echo "[submodule] Linux kernel submodule ready."; \
	else \
		echo "[submodule] Linux kernel submodule already initialized."; \
	fi

# Build optional Linux drivers from the submodule. Requires `make linux-submodule`
# first. The drivers are compiled into a static library in runtime/optional_drivers/.
linux-drivers: linux-submodule
	@if [ "$(LINUX_SUBMODULE_INITIALIZED)" != "yes" ]; then \
		echo "[linux-drivers] ERROR: Linux kernel submodule not initialized."; \
		echo "[linux-drivers] Run 'make linux-submodule' first."; \
		exit 1; \
	fi
	@echo "[linux-drivers] Building optional drivers from $(LINUX_SUBMODULE_DIR)..."
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" optional-drivers

# Per-driver-category targets (all require the submodule first)
linux-drivers-ethernet: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" optional-drivers

linux-drivers-wifi: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" optional-drivers

linux-drivers-graphics: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" optional-drivers

linux-drivers-sound: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" optional-drivers

# KVM (Kernel-based Virtual Machine) and Virtio driver support
linux-drivers-kvm: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" kvm

# Colon-named aliases: `make linux-drivers:ethernet` is the spelling in the docs.
# GNU make needs the colon escaped in a target name.
linux-drivers\:ethernet: linux-drivers-ethernet
linux-drivers\:wifi: linux-drivers-wifi
linux-drivers\:graphics: linux-drivers-graphics
linux-drivers\:sound: linux-drivers-sound
linux-drivers\:kvm: linux-drivers-kvm
linux-drivers\:virtio: linux-drivers-virtio

linux-drivers-virtio: linux-submodule
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" virtio

# Build userspace apps (dhcp, wifi, wget, wav, volume)
userspace-apps:
	@$(MAKE) -C runtime LIB_SRCDIR="$(LINUX_SUBMODULE_DIR)" userspace-apps

ICON_PACK := $(BUILD_DIR)/icons/oxygen-32.pak

icons:
	@mkdir -p $(BUILD_DIR)/icons && python3 tools/gen-oxygen-icons.py $(ICON_PACK)

image: kernel deps icons
	@BUILD_DIR="$(BUILD_DIR)" \
	 KERNEL="$(BUILD_DIR)/kernel" \
	 LIMINE_DIR="$(LIMINE_DIR)" \
	 IMAGE="$(IMAGE)" \
	 LIMINE_CONF="$(CURDIR)/limine.conf" \
	 DOOM_WAD="$(DOOM_WAD)" \
	 ICON_PACK="$(ICON_PACK)" \
	 sh tools/mkimage.sh

# Bootable UEFI CD/DVD image (attach as an optical drive).
iso: image
	@BUILD_DIR="$(BUILD_DIR)" \
	 KERNEL="$(BUILD_DIR)/kernel" \
	 LIMINE_DIR="$(LIMINE_DIR)" \
	 ISO="$(BUILD_DIR)/helix.iso" \
	 LIMINE_CONF="$(CURDIR)/limine.conf" \
	 sh tools/mkiso.sh

# Legacy BIOS bootable ISO (El Torito, Limine's BIOS stage). Same kernel and limine.conf
# as `iso`; only the boot media differs. For machines and VMs without UEFI.
bios-iso: image
	@BUILD_DIR="$(BUILD_DIR)" \
	 KERNEL="$(BUILD_DIR)/kernel" \
	 LIMINE_DIR="$(LIMINE_DIR)" \
	 ISO="$(BUILD_DIR)/helix-bios.iso" \
	 LIMINE_CONF="$(CURDIR)/limine.conf" \
	 sh tools/mkiso-bios.sh

# Boots the legacy BIOS ISO in QEMU with SeaBIOS (no OVMF) and checks the serial banner.
bios-test: bios-iso
	@out=$$(timeout 90 qemu-system-x86_64 -M q35 -m 512 -cdrom "$(BUILD_DIR)/helix-bios.iso" \
	  -display none -serial stdio -no-reboot 2>&1); \
	echo "$$out" | tail -40; \
	echo "$$out" | grep -q "HELIX OS" && echo "$$out" | grep -q "Boot successful." \
	  && echo "bios-test: PASS (SeaBIOS, legacy BIOS ISO)" || { echo "bios-test: FAIL"; exit 1; }

# i686 (32-bit) kernel, stage I0: a separate build in kernel-i686/. It uses its own compiler
# variable, because CC is the x86_64 cross compiler and cannot build -m32 code. Boots with
# GRUB (Multiboot 1); Limine cannot load ELF32 kernels. See docs/27-i686-port.md.
I686_CC ?= gcc
i686-kernel:
	@$(MAKE) -C kernel-i686 CC="$(I686_CC)" BUILD="$(CURDIR)/build/i686"

i686-iso: i686-kernel
	@BUILD_DIR="$(BUILD_DIR)" sh tools/mkiso-i686.sh

# Boots the i686 BIOS ISO in qemu-system-i386 (SeaBIOS) and checks the serial banner.
i686-bios-test: i686-iso
	@out=$$(timeout 60 qemu-system-i386 -m 128 -cdrom "$(BUILD_DIR)/i686/helix-i686-bios.iso" \
	  -display none -serial stdio -no-reboot 2>&1); \
	echo "$$out" | tail -20; \
	echo "$$out" | grep -q "HELIX OS i686" && echo "$$out" | grep -q "HELIX i686 mm: PASS" \
	  && echo "$$out" | grep -q "HELIX i686 paging: PASS" \
	  && echo "$$out" | grep -q "HELIX i686 heap: PASS" \
	  && echo "$$out" | grep -q "HELIX i686 idt: PASS" \
	  && echo "$$out" | grep -q "HELIX i686 timer: PASS" \
	  && echo "$$out" | grep -q "Boot successful." \
	  && echo "i686-bios-test: PASS (SeaBIOS via GRUB; frame allocator, PAE paging, heap, IDT and PIT timer self-tests)" || { echo "i686-bios-test: FAIL"; exit 1; }

# Hypervisor disk formats (VDI/VMDK/VHD) converted from the raw image.
disks: image
	@sh tools/mkdisk.sh "$(IMAGE)" "$(BUILD_DIR)"

run: image
	@sh tools/run-qemu.sh "$(IMAGE)"

run-with-linux-drivers: img-with-linux-drivers
	@sh tools/run-qemu.sh "$(IMAGE)"

audio-test: image
	@python3 tests/audio-test.py "$(IMAGE)"
	@python3 tests/audio-test.py --no-device "$(IMAGE)"

test: image
	@BUILD_DIR="$(BUILD_DIR)" python3 tests/shell-test.py "$(IMAGE)"
	@BUILD_DIR="$(BUILD_DIR)" python3 tests/usb-test.py "$(IMAGE)"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/usb-hid-unit" tests/usb-hid-unit.c kernel/src/usb_hid.c && "$(BUILD_DIR)/test/usb-hid-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/input-queue-unit" tests/input-queue-unit.c kernel/src/input_queue.c && "$(BUILD_DIR)/test/input-queue-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/t2-unit" tests/t2-unit.c kernel/src/t2_protocol.c && "$(BUILD_DIR)/test/t2-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/sha256-unit" tests/sha256-unit.c kernel/src/sha256.c && "$(BUILD_DIR)/test/sha256-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/crypto-unit" tests/crypto-unit.c kernel/src/sha256.c kernel/src/x25519.c kernel/src/chacha20poly1305.c && "$(BUILD_DIR)/test/crypto-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/hkdf-unit" tests/hkdf-unit.c kernel/src/hkdf.c kernel/src/sha256.c && "$(BUILD_DIR)/test/hkdf-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/browser-unit" tests/browser-unit.c kernel/src/html_text.c kernel/src/image.c && "$(BUILD_DIR)/test/browser-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/scrollbar-unit" tests/scrollbar-unit.c kernel/src/scrollbar.c && "$(BUILD_DIR)/test/scrollbar-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/compositor-unit" tests/compositor-unit.c kernel/src/compositor.c && "$(BUILD_DIR)/test/compositor-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -o "$(BUILD_DIR)/test/suggest-unit" tests/suggest-unit.c userspace/shell/suggest.c && "$(BUILD_DIR)/test/suggest-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/tls13-h-unit" tests/tls13-h-unit.c kernel/src/tls13.c kernel/src/hkdf.c kernel/src/sha256.c && "$(BUILD_DIR)/test/tls13-h-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/tls13-record-unit" tests/tls13-record-unit.c kernel/src/tls13_record.c kernel/src/tls13_hello.c kernel/src/chacha20poly1305.c && "$(BUILD_DIR)/test/tls13-record-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/tls13-server-unit" tests/tls13-server-unit.c kernel/src/tls13_server.c && "$(BUILD_DIR)/test/tls13-server-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/tls13-client-unit" tests/tls13-client-unit.c kernel/src/tls13_client.c kernel/src/tls13.c kernel/src/tls13_record.c kernel/src/tls13_hello.c kernel/src/tls13_server.c kernel/src/hkdf.c kernel/src/sha256.c kernel/src/chacha20poly1305.c kernel/src/x25519.c && "$(BUILD_DIR)/test/tls13-client-unit"
	@mkdir -p "$(BUILD_DIR)/test" && $(HOST_CC) -std=gnu11 -Wall -Wextra -Ikernel/src -o "$(BUILD_DIR)/test/x509-unit" tests/x509-unit.c kernel/src/x509.c kernel/src/trust_roots.c && "$(BUILD_DIR)/test/x509-unit"
	@BUILD_DIR="$(BUILD_DIR)" sh tests/fat32-test.sh
	@$(MAKE) -C runtime test CC="$(HOST_CC)"
	@$(MAKE) -C mac-darwin-compat test CC="$(HOST_CC)"
	@$(MAKE) -C donejs-compat test CC="$(HOST_CC)"

mac-darwin-compat:
	@$(MAKE) -C mac-darwin-compat all

mac-test:
	@$(MAKE) -C mac-darwin-compat test

test-with-linux-drivers: linux-submodule linux-drivers
	@BUILD_DIR="$(BUILD_DIR)" python3 tests/shell-test.py "$(IMAGE)"
	@$(MAKE) -C runtime test CC="$(HOST_CC)"
	@$(MAKE) -C mac-darwin-compat test CC="$(HOST_CC)"
	@$(MAKE) -C donejs-compat test CC="$(HOST_CC)"

clean:
	@$(MAKE) -C kernel BUILD_DIR="$(KERNEL_BUILD_DIR)" clean
	@$(MAKE) -C runtime clean
	@$(MAKE) -C mac-darwin-compat clean
	@$(MAKE) -C donejs-compat clean
	@rm -rf "$(BUILD_DIR)"
