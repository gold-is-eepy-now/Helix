/* virtio_blk.c — virtio block device driver (virtio 1.0 over PCI).
 *
 * Runs on the shared transport in virtio.c. Each request is one chain of two descriptors:
 * what the device reads (the 16-byte header, plus the data for a write) and what it writes
 * (the data for a read, plus one status byte). The transport copies through a single 4 KiB
 * bounce buffer, which caps a request: a read carries at most 5 sectors and a write 1. Larger
 * transfers are split into several requests here.
 *
 * Limits, on purpose: one device, one queue, one request in flight, polled (no interrupts),
 * no optional features (so no flush, no read-only flag, no multi-queue), 512-byte sectors, and
 * not safe for concurrent callers. */
#include "virtio_blk.h"

#include <stddef.h>

#include "driver.h"
#include "heap.h"
#include "kstring.h"
#include "panic.h"
#include "virtio.h"

#define VIRTIO_BLK_DEVICE_ID_MODERN       0x1042u   /* virtio-blk, non-transitional */
#define VIRTIO_BLK_DEVICE_ID_TRANSITIONAL 0x1001u   /* QEMU's default, which also speaks virtio 1.0 */

#define VIRTIO_BLK_T_IN  0u    /* read */
#define VIRTIO_BLK_T_OUT 1u    /* write */
#define VIRTIO_BLK_S_OK  0u

#define SECTOR 512u
#define MAX_READ_SECTORS  ((VIRTIO_BUF_MAX_RESP - 1u) / SECTOR)    /* data + 1 status byte */
#define MAX_WRITE_SECTORS ((VIRTIO_BUF_MAX_REQ - 16u) / SECTOR)    /* header + data */

typedef struct {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} __attribute__((packed)) blk_req_header_t;

static virtio_dev_t g_dev;
static virtq_t g_queue;
static block_device_t *g_blk;
static uint8_t g_resp[VIRTIO_BUF_MAX_RESP];                 /* read data + status byte */
static uint8_t g_req[sizeof(blk_req_header_t) + SECTOR];    /* write header + one sector */

static uint64_t blk_read(block_device_t *dev, uint64_t lba, void *buffer, uint64_t blocks) {
    if (blocks == 0 || lba >= dev->block_count || blocks > dev->block_count - lba) return 0;
    uint8_t *out = buffer;
    uint64_t done = 0;
    while (done < blocks) {
        uint64_t left = blocks - done;
        uint32_t n = left > MAX_READ_SECTORS ? MAX_READ_SECTORS : (uint32_t)left;
        blk_req_header_t hdr = { VIRTIO_BLK_T_IN, 0, lba + done };
        if (!virtio_submit(&g_queue, &hdr, sizeof hdr, g_resp, n * SECTOR + 1u)) return done;
        if (g_resp[n * SECTOR] != VIRTIO_BLK_S_OK) return done;
        memcpy(out + done * SECTOR, g_resp, n * SECTOR);
        done += n;
    }
    return done;
}

static uint64_t blk_write(block_device_t *dev, uint64_t lba, const void *buffer, uint64_t blocks) {
    if (blocks == 0 || lba >= dev->block_count || blocks > dev->block_count - lba) return 0;
    const uint8_t *in = buffer;
    uint64_t done = 0;
    while (done < blocks) {
        blk_req_header_t hdr = { VIRTIO_BLK_T_OUT, 0, lba + done };
        uint8_t status = 0xFF;
        memcpy(g_req, &hdr, sizeof hdr);
        memcpy(g_req + sizeof hdr, in + done * SECTOR, SECTOR);
        if (!virtio_submit(&g_queue, g_req, sizeof hdr + SECTOR, &status, 1)) return done;
        if (status != VIRTIO_BLK_S_OK) return done;
        done++;
    }
    return done;
}

static driver_t g_driver = {
    .name = "virtio-blk",
    .init = NULL,
    .probe = NULL,
    .remove = NULL,
};

bool virtio_blk_init(void) {
    if (g_blk != NULL) return true;
    if (!virtio_open(&g_dev, VIRTIO_BLK_DEVICE_ID_MODERN) &&
        !virtio_open(&g_dev, VIRTIO_BLK_DEVICE_ID_TRANSITIONAL)) {
        return false;
    }
    if (g_dev.device == NULL) {
        kprintf("[virtio-blk] device has no configuration space\n");
        return false;
    }
    if (!virtio_setup_queue(&g_dev, 0, 16, &g_queue)) {
        kprintf("[virtio-blk] could not set up the request queue\n");
        return false;
    }
    virtio_driver_ok(&g_dev);

    /* The first field of the device configuration is the capacity in 512-byte sectors. */
    uint64_t capacity = (uint64_t)*(volatile uint32_t *)(g_dev.device) |
                        ((uint64_t)*(volatile uint32_t *)(g_dev.device + 4) << 32);
    if (capacity == 0) {
        kprintf("[virtio-blk] device reports no sectors\n");
        return false;
    }
    g_blk = block_device_register("vblk1", SECTOR, capacity);
    if (g_blk == NULL) return false;
    g_blk->read = blk_read;
    g_blk->write = blk_write;
    driver_register(&g_driver);
    return true;
}

bool virtio_blk_common_phys(uint64_t *phys) {
    if (g_blk == NULL || g_dev.common_phys == 0) return false;
    *phys = g_dev.common_phys;
    return true;
}

block_device_t *virtio_blk_device(void) {
    return g_blk;
}

static bool report(const char *label, bool ok) {
    kprintf("vblk: %s: %s\n", label, ok ? "ok" : "FAILED");
    return ok;
}

bool virtio_blk_selftest(void) {
    if (g_blk == NULL) {
        kprintf("vblk: no virtio-blk device\n");
        return false;
    }
    enum { SECTORS = 8 };
    if (g_blk->block_count < 16) {
        kprintf("vblk: device too small for the self-test\n");
        return false;
    }
    uint64_t base = g_blk->block_count - SECTORS;
    uint8_t *backup = kmalloc(SECTORS * SECTOR);
    uint8_t *pattern = kmalloc(SECTORS * SECTOR);
    uint8_t *check = kmalloc(SECTORS * SECTOR);
    if (backup == NULL || pattern == NULL || check == NULL) {
        kprintf("vblk: out of memory\n");
        kfree(backup);
        kfree(pattern);
        kfree(check);
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < SECTORS * SECTOR; i++) pattern[i] = (uint8_t)(i * 31u + 7u + i / SECTOR);

    /* 8 sectors need two read requests (5 + 3), so this crosses a chunk boundary. */
    ok &= report("read 8 sectors across a chunk boundary",
                 block_device_read(g_blk, base, backup, SECTORS) == SECTORS);
    /* 5 sectors in one call, then 3 one at a time: both write paths. */
    bool wrote = block_device_write(g_blk, base, pattern, 5) == 5;
    for (uint32_t s = 5; s < SECTORS; s++) {
        wrote &= block_device_write(g_blk, base + s, pattern + s * SECTOR, 1) == 1;
    }
    ok &= report("write 8 sectors (a 5-sector call and 3 single sectors)", wrote);
    memset(check, 0, SECTORS * SECTOR);
    ok &= report("read back what was written",
                 block_device_read(g_blk, base, check, SECTORS) == SECTORS &&
                     memcmp(check, pattern, SECTORS * SECTOR) == 0);
    ok &= report("restore the original sectors",
                 block_device_write(g_blk, base, backup, SECTORS) == SECTORS);
    memset(check, 0, SECTORS * SECTOR);
    ok &= report("the restored sectors match the backup",
                 block_device_read(g_blk, base, check, SECTORS) == SECTORS &&
                     memcmp(check, backup, SECTORS * SECTOR) == 0);
    ok &= report("a read at the end of the device is refused",
                 block_device_read(g_blk, g_blk->block_count, check, 1) == 0);
    ok &= report("a read that runs past the end is refused",
                 block_device_read(g_blk, g_blk->block_count - 1, check, 2) == 0);

    kfree(backup);
    kfree(pattern);
    kfree(check);
    return ok;
}
