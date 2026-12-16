/* virtio_blk.h — the virtio block device (virtio 1.0, PCI), registered as a block device.
 * See docs/23-virtio-blk.md. */
#ifndef HELIX_VIRTIO_BLK_H
#define HELIX_VIRTIO_BLK_H

#include <stdbool.h>
#include <stdint.h>

#include "block_device.h"

/* Find a virtio-blk device and register it as the block device "vblk1". Returns true when
 * one was found and started. Needs vmm_init and the heap. Only the first device is used. */
bool virtio_blk_init(void);

/* The registered device, or NULL if there is none. */
block_device_t *virtio_blk_device(void);

/* Writes patterns to the last 8 sectors, reads them back, and restores the original data.
 * Prints one line per check. Returns true if every check passed. Non-destructive unless the
 * machine fails part-way. */
bool virtio_blk_selftest(void);

/* Physical address of the device's common configuration registers (for the device-capability
 * test). False if there is no virtio-blk device. */
bool virtio_blk_common_phys(uint64_t *phys);

#endif /* HELIX_VIRTIO_BLK_H */
