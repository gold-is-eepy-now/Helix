/* virtio.h — the virtio 1.0 PCI transport: find a device, set it up, run requests on
 * a split virtqueue. See docs/12-graphics.md. */
#ifndef HELIX_VIRTIO_H
#define HELIX_VIRTIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pci.h"

#define VIRTIO_VENDOR_ID 0x1AF4u

typedef struct {
    pci_function_t fn;
    volatile uint8_t *common;        /* common configuration: status, features, queues */
    volatile uint8_t *notify;        /* base of the notification area */
    uint32_t notify_mult;            /* bytes per queue in the notification area */
    volatile uint8_t *device;        /* device-specific configuration (may be NULL) */
    volatile uint8_t *bar_virt[6];   /* each BAR we mapped, by BAR index */
    uint64_t bar_phys[6];            /* the physical base of each mapped BAR */
    uint64_t common_phys;            /* physical address of the common configuration */
} virtio_dev_t;

typedef struct {
    uint16_t index;                  /* queue number on the device */
    uint16_t size;                   /* entries (a power of two, at most 128 here) */
    uint16_t next_avail;             /* our avail index */
    uint16_t last_used;              /* how far we have read the used ring */
    volatile uint16_t *doorbell;     /* write the queue index here to kick the device */
    uint8_t *ring;                   /* descriptors, avail ring and used ring (virtual) */
    uint8_t *buf;                    /* request at 0, response at VIRTIO_RESP_OFF (virtual) */
    uint64_t buf_phys;               /* the same buffer, as the device sees it */
} virtq_t;

#define VIRTIO_RESP_OFF 1024u
#define VIRTIO_BUF_MAX_REQ  1024u
#define VIRTIO_BUF_MAX_RESP 3072u

/* Find the device with this PCI device ID, map its registers, and negotiate features
 * (only VIRTIO_F_VERSION_1 is accepted). Queues are set up after this. */
bool virtio_open(virtio_dev_t *dev, uint16_t device_id);

/* Allocate and program queue `index`, using at most max_size entries. */
bool virtio_setup_queue(virtio_dev_t *dev, uint16_t index, uint16_t max_size, virtq_t *q);

/* Tell the device the driver is ready. Call after every queue is set up. */
void virtio_driver_ok(virtio_dev_t *dev);

/* Send one request and wait (up to about two seconds) for the device's answer. The
 * request is copied into the queue's buffer, and the response is copied out. */
bool virtio_submit(virtq_t *q, const void *req, uint32_t req_len, void *resp, uint32_t resp_len);

/* Where a virtio device's registers live, for handing to a driver that runs outside the kernel.
 * All three structures must be in one memory BAR (true of QEMU's devices). */
typedef struct {
    uint64_t bar_phys;               /* physical base of that BAR */
    uint32_t common_off, notify_off, device_off;   /* offsets of the three structures in it */
    uint32_t notify_mult;
    uint32_t span;                   /* bytes from the BAR base to the end of the last structure */
    uint32_t isr_off;                /* the ISR status byte (reading it clears the interrupt), 0 if none */
    uint8_t irq_line;                /* PCI Interrupt Line register: the PIC line, 0 or 0xFF if unrouted */
} virtio_layout_t;

/* Find the index-th virtio device with this PCI device ID, turn on its memory decoding and bus
 * mastering, and report its register layout. Nothing is mapped into the kernel and the device is
 * not reset or configured: the caller hands the layout to a ring-3 driver that does all of that. */
bool virtio_probe_layout(uint16_t device_id, size_t index, virtio_layout_t *out);

/* Stop the index-th device with this ID from touching memory: clear its PCI bus-master bit. Used
 * after a ring-3 driver died, before the kernel takes back the DMA frames it had been given. The
 * device's own registers are not touched; the next driver resets it itself, and
 * virtio_probe_layout() turns bus mastering on again. */
bool virtio_quiesce(uint16_t device_id, size_t index);

#endif /* HELIX_VIRTIO_H */
