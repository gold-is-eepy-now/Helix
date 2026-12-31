/* vblkdrv.c: /bin/vblkdrv — a virtio-blk driver that runs in ring 3.
 *
 * The kernel's `rdrv` command starts this with two capabilities and nothing else:
 *   handle 0x10001  the device's register BAR, READ|WRITE
 *   handle 0x10002  a 4-page physically contiguous DMA buffer, READ|WRITE|INSPECT
 * and argv = common_off notify_off notify_mult device_off bar_pages (decimal).
 * Everything the kernel driver (kernel/src/virtio.c, virtio_blk.c) does, this does through those two
 * mappings: reset, feature handshake, virtqueue setup, requests, polling for completion.
 *
 * Limits, on purpose: polled (ring 3 gets no interrupts yet), one request in flight, no IOMMU (a
 * driver that writes a wrong address into a descriptor can still make the device touch any memory;
 * this program is trusted to write the right ones), and it resets the device before it exits. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libhelix.h"

#define SERVICE_NAME "blk0"      /* the registry name of the block service; the kernel client uses the same */
#define BAR_VA   0x20000000ULL
#define DMA_VA   0x20100000ULL

#define C_DEVICE_FEATURE_SELECT 0x00u
#define C_DEVICE_FEATURE        0x04u
#define C_DRIVER_FEATURE_SELECT 0x08u
#define C_DRIVER_FEATURE        0x0Cu
#define C_DEVICE_STATUS         0x14u
#define C_QUEUE_SELECT          0x16u
#define C_QUEUE_SIZE            0x18u
#define C_QUEUE_ENABLE          0x1Cu
#define C_QUEUE_NOTIFY_OFF      0x1Eu
#define C_QUEUE_DESC            0x20u
#define C_QUEUE_DRIVER          0x28u
#define C_QUEUE_DEVICE          0x30u

#define ST_ACK 0x01u
#define ST_DRIVER 0x02u
#define ST_DRIVER_OK 0x04u
#define ST_FEATURES_OK 0x08u

#define DESC_NEXT 1u
#define DESC_WRITE 2u
#define T_IN 0u
#define T_OUT 1u

#define AVAIL_OFF 2048u
#define USED_OFF  4096u
#define REQ_OFF   8192u          /* header at +0, data at +512, status at +1024 */
#define SPIN_LIMIT 20000000u

typedef struct { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; } desc_t;
typedef struct { uint32_t type; uint32_t reserved; uint64_t sector; } req_hdr_t;

static int g_failed;
static volatile uint8_t *g_com, *g_dev, *g_notify_reg;
static uint8_t *g_dma;
static uint64_t g_dma_phys;
static uint16_t g_qsize, g_next_avail, g_last_used;
static handle_t g_irq;                 /* 0 = poll */
static volatile uint8_t *g_isr;        /* virtio ISR status byte: reading it deasserts the line */
static uint32_t g_irqs, g_irq_timeouts;

static void check(int ok, const char *label)
{
    printf("  vblkdrv %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

static uint8_t  r8(uint32_t o)  { return *(volatile uint8_t *)(g_com + o); }
static uint16_t r16(uint32_t o) { return *(volatile uint16_t *)(g_com + o); }
static uint32_t r32(uint32_t o) { return *(volatile uint32_t *)(g_com + o); }
static void w8(uint32_t o, uint8_t v)   { *(volatile uint8_t *)(g_com + o) = v; }
static void w16(uint32_t o, uint16_t v) { *(volatile uint16_t *)(g_com + o) = v; }
static void w32(uint32_t o, uint32_t v) { *(volatile uint32_t *)(g_com + o) = v; }
static void w64(uint32_t o, uint64_t v) { w32(o, (uint32_t)v); w32(o + 4, (uint32_t)(v >> 32)); }

/* One request: header, one 512-byte data buffer, one status byte, as a three-descriptor chain.
 * Returns the device's status byte (0 = OK), or 0xFF if it never answered. */
static int request(uint32_t type, uint64_t sector, uint8_t *data)
{
    uint8_t *req = g_dma + REQ_OFF;
    uint64_t req_phys = g_dma_phys + REQ_OFF;
    req_hdr_t hdr = { type, 0, sector };
    memcpy(req, &hdr, sizeof hdr);
    if (type == T_OUT) memcpy(req + 512, data, 512);
    else memset(req + 512, 0, 512);
    req[1024] = 0xFF;

    volatile desc_t *d = (volatile desc_t *)g_dma;
    d[0].addr = req_phys;        d[0].len = 16;  d[0].flags = DESC_NEXT; d[0].next = 1;
    d[1].addr = req_phys + 512;  d[1].len = 512; d[1].flags = DESC_NEXT | (type == T_IN ? DESC_WRITE : 0); d[1].next = 2;
    d[2].addr = req_phys + 1024; d[2].len = 1;   d[2].flags = DESC_WRITE;   d[2].next = 0;

    volatile uint16_t *avail = (volatile uint16_t *)(g_dma + AVAIL_OFF);
    volatile uint16_t *used_idx = (volatile uint16_t *)(g_dma + USED_OFF + 2);
    avail[2 + (g_next_avail % g_qsize)] = 0;
    __asm__ volatile("" ::: "memory");
    g_next_avail++;
    avail[1] = g_next_avail;
    __asm__ volatile("" ::: "memory");
    *(volatile uint16_t *)g_notify_reg = 0;               /* ring the doorbell for queue 0 */

    if (g_irq != 0) {
        /* Interrupt mode: sleep until the device raises its line, read the ISR byte (that makes the
         * device drop the line), then let the kernel unmask it. A timeout is a failure, not a poll. */
        /* The line may be shared with another device, so a wake-up can be someone else's: if the
         * used ring has not moved, ack and wait again (a few times) before giving up. */
        for (int tries = 0; *used_idx == g_last_used; tries++) {
            int64_t n = helix_irq_wait(g_irq, 2000);
            if (n <= 0) { g_irq_timeouts++; return 0xFF; }
            g_irqs += (uint32_t)n;
            (void)*g_isr;
            (void)helix_irq_ack(g_irq);
            if (tries >= 8) return 0xFE;                  /* woken repeatedly, nothing completed */
        }
    } else
    for (uint32_t i = 0; *used_idx == g_last_used; i++) {
        if (i > SPIN_LIMIT) return 0xFF;                  /* polled: no timer to count with */
        __asm__ volatile("pause");
    }
    g_last_used++;
    if (type == T_IN) memcpy(data, req + 512, 512);
    return req[1024];
}

/* Stop the device before this process, and its DMA buffer, go away. */
static void reset_device(void)
{
    w8(C_DEVICE_STATUS, 0);
    for (int i = 0; r8(C_DEVICE_STATUS) != 0 && i < 100000; i++) __asm__ volatile("pause");
    check(r8(C_DEVICE_STATUS) == 0, "reset the device before exiting");
}

/* Service mode: after the handshake, answer block requests from the channel handle `ch` instead of
 * running the self-test. The protocol is the one /bin/blksvc speaks (a channel carries one 64-bit
 * word, so a sector is 64 words):
 *   client -> request word: op << 60 | lba      op 1 = read, 2 = write, 3 = quit, 4 = crash on purpose (test hook)
 *   service -> status word: 0 accepted, 1 refused (bad op or lba past the end of the disk)
 *   read : service then sends 64 words;  write: client sends 64 words, service replies 0 when stored
 * The difference from blksvc is that the sectors live on the real device, reached through the
 * capabilities this process holds. A device error after acceptance is reported as status 2 where
 * blksvc would send the data. */
static int serve(handle_t ch, uint64_t capacity)
{
    uint8_t sector[512];
    uint32_t served = 0;
    /* Publish the service under its name (docs/40-block-service.md): the client finds the channel
     * through the registry instead of being handed it. The registry's rights ceiling is READ|WRITE,
     * so a client can never get DUPLICATE on it. A second registration of the same name must fail. */
    check(helix_service_register(SERVICE_NAME, ch, HELIX_RIGHT_READ | HELIX_RIGHT_WRITE) == 0,
          "register the service channel by name");
    check(helix_service_register(SERVICE_NAME, ch, HELIX_RIGHT_READ) == -1, "registering the same name again is refused");
    for (;;) {
        uint64_t req = 0;
        if (helix_channel_recv(ch, &req, 5000) != 0) { check(0, "the client went away"); break; }
        uint64_t op = req >> 60, lba = req & 0xFFFFFFFFu;
        if (op == 3) { helix_channel_send(ch, 0, 3000); break; }
        /* op 4: test hook for crash recovery (docs/42-crash-recovery.md). Dies at once, mid-service,
         * with the device configured, the queue live and the interrupt line masked-or-not as it
         * happens to be: exactly the state a real driver bug would leave. */
        if (op == 4) { *(volatile int *)0 = 1; }
        if ((op != 1 && op != 2) || lba >= capacity) {
            if (helix_channel_send(ch, 1, 3000) != 0) break;
            continue;
        }
        if (op == 1) {
            int st = request(T_IN, lba, sector);
            if (helix_channel_send(ch, st == 0 ? 0 : 2, 3000) != 0 || st != 0) { if (st != 0) continue; break; }
            uint64_t w;
            int bad = 0;
            for (int i = 0; i < 64 && !bad; i++) { memcpy(&w, sector + i * 8, 8); bad = helix_channel_send(ch, w, 3000) != 0; }
            if (bad) break;
        } else {
            if (helix_channel_send(ch, 0, 3000) != 0) break;
            uint64_t w;
            int bad = 0;
            for (int i = 0; i < 64 && !bad; i++) { bad = helix_channel_recv(ch, &w, 3000) != 0; memcpy(sector + i * 8, &w, 8); }
            if (bad) break;
            if (helix_channel_send(ch, request(T_OUT, lba, sector) == 0 ? 0 : 2, 3000) != 0) break;
        }
        served++;
    }
    printf("  vblkdrv served %u requests\n", (unsigned)served);
    /* A clean exit withdraws the name itself. A crash does not get here: the kernel drops the names
     * a dead spawn-started process owned (docs/43-service-registry.md). */
    check(helix_service_unregister(SERVICE_NAME) == 0, "withdraw the service name before exiting");
    reset_device();
    printf("vblkdrv: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}

int main(int argc, char **argv)
{
    if (argc < 6) { printf("vblkdrv: usage error\n"); return 2; }
    uint32_t common_off = (uint32_t)strtoul(argv[1], NULL, 0);
    uint32_t notify_off = (uint32_t)strtoul(argv[2], NULL, 0);
    uint32_t notify_mult = (uint32_t)strtoul(argv[3], NULL, 0);
    uint32_t device_off = (uint32_t)strtoul(argv[4], NULL, 0);
    size_t bar_pages = strtoul(argv[5], NULL, 0);
    handle_t bar = HELIX_INHERITED_HANDLE, dma = HELIX_INHERITED_HANDLE + 1;
    uint32_t isr_off = 0;
    if (argc >= 7) { g_irq = HELIX_INHERITED_HANDLE + 2; isr_off = (uint32_t)strtoul(argv[6], NULL, 0); }

    printf("ring-3 virtio-blk driver\n");
    check(helix_device_map(bar, (void *)BAR_VA, bar_pages, 1) == 0, "map the device registers");
    uint64_t info[2] = {0, 0};
    check(helix_device_info(dma, info) == 0 && info[1] == 4 * 4096u, "learn the DMA buffer's physical address");
    check(helix_device_map(dma, (void *)DMA_VA, 4, 1) == 0, "map the DMA buffer");
    if (g_failed) return 1;
    g_com = (volatile uint8_t *)(BAR_VA + common_off);
    g_dev = (volatile uint8_t *)(BAR_VA + device_off);
    g_isr = (volatile uint8_t *)(BAR_VA + isr_off);
    g_dma = (uint8_t *)DMA_VA;
    g_dma_phys = info[0];
    memset(g_dma, 0, 4 * 4096);

    /* Reset, then the handshake from virtio 1.0 section 3.1.1. */
    w8(C_DEVICE_STATUS, 0);
    for (int i = 0; r8(C_DEVICE_STATUS) != 0 && i < 100000; i++) __asm__ volatile("pause");
    check(r8(C_DEVICE_STATUS) == 0, "reset the device");
    w8(C_DEVICE_STATUS, ST_ACK);
    w8(C_DEVICE_STATUS, ST_ACK | ST_DRIVER);
    w32(C_DEVICE_FEATURE_SELECT, 1);
    check((r32(C_DEVICE_FEATURE) & 1u) != 0, "the device offers VIRTIO_F_VERSION_1");
    w32(C_DRIVER_FEATURE_SELECT, 0);
    w32(C_DRIVER_FEATURE, 0);
    w32(C_DRIVER_FEATURE_SELECT, 1);
    w32(C_DRIVER_FEATURE, 1);
    w8(C_DEVICE_STATUS, ST_ACK | ST_DRIVER | ST_FEATURES_OK);
    check((r8(C_DEVICE_STATUS) & ST_FEATURES_OK) != 0, "the device accepts the features");

    /* Queue 0: descriptors at +0, avail ring at +2048, used ring at +4096 of the DMA buffer. */
    w16(C_QUEUE_SELECT, 0);
    uint16_t size = r16(C_QUEUE_SIZE);
    if (size > 16) size = 16;
    check(size >= 4, "the device has a request queue");
    g_qsize = size;
    w16(C_QUEUE_SIZE, size);
    uint16_t qn = r16(C_QUEUE_NOTIFY_OFF);
    g_notify_reg = (volatile uint8_t *)(BAR_VA + notify_off + (uint32_t)qn * notify_mult);
    w64(C_QUEUE_DESC, g_dma_phys);
    w64(C_QUEUE_DRIVER, g_dma_phys + AVAIL_OFF);
    w64(C_QUEUE_DEVICE, g_dma_phys + USED_OFF);
    w16(C_QUEUE_ENABLE, 1);
    check(r16(C_QUEUE_ENABLE) == 1, "enable the queue");
    w8(C_DEVICE_STATUS, ST_ACK | ST_DRIVER | ST_FEATURES_OK | ST_DRIVER_OK);

    /* The kernel left the line masked when it made the interrupt object; the first ack opens it. */
    if (g_irq != 0) {
        /* A handle to something else is not an interrupt capability. */
        check(helix_irq_wait(bar, 1) == -1 && helix_irq_ack(bar) == -1, "interrupt calls on a non-interrupt handle are refused");
        check(helix_irq_ack(g_irq) == 0, "unmask the device's interrupt line");
    }

    uint64_t capacity = *(volatile uint32_t *)g_dev | ((uint64_t)*(volatile uint32_t *)(g_dev + 4) << 32);
    printf("  vblkdrv capacity is %llu sectors\n", (unsigned long long)capacity);
    check(capacity == 2048, "the device reports 2048 sectors (the 1 MiB disk the harness made)");

    if (argc >= 8) return serve(HELIX_INHERITED_HANDLE + (handle_t)strtoul(argv[7], NULL, 0), capacity);

    uint8_t buf[512], want[512];
    check(request(T_IN, 5, buf) == 0, "read sector 5");
    memset(want, 0, sizeof want);
    memcpy(want, "HELIX-RING3-DRIVER-MARKER-0005", 30);
    for (int i = 32; i < 512; i++) want[i] = (uint8_t)((i * 5 + 3) % 251);
    check(memcmp(buf, want, 512) == 0, "sector 5 holds the marker the host wrote");

    uint8_t pat[512];
    for (int i = 0; i < 512; i++) pat[i] = (uint8_t)((i * 11 + 7) % 253);
    check(request(T_OUT, 9, pat) == 0, "write sector 9");
    memset(buf, 0, sizeof buf);
    check(request(T_IN, 9, buf) == 0 && memcmp(buf, pat, 512) == 0, "sector 9 reads back what was written");
    check(request(T_IN, 5, buf) == 0 && memcmp(buf, want, 512) == 0, "sector 5 is unchanged by the write");
    int past = request(T_IN, capacity + 10, buf);
    check(past != 0 && past != 0xFF, "a read past the end of the disk gets an error status from the device");
    check(request(T_IN, 5, buf) == 0 && memcmp(buf, want, 512) == 0, "the driver still works after the error");

    if (g_irq != 0) {
        printf("  vblkdrv: %u interrupts, %u timeouts\n", (unsigned)g_irqs, (unsigned)g_irq_timeouts);
        check(g_irqs >= 6 && g_irq_timeouts == 0, "every request was completed by a delivered interrupt");
    } else {
        printf("  vblkdrv: no interrupt capability, polled\n");
    }

    reset_device();

    printf("vblkdrv: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
