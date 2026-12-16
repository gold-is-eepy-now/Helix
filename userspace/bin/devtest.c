/* devtest.c: /bin/devtest — a ring-3 process that holds a device-region capability.
 *
 * The kernel shell's `devtest` command starts this with one inherited handle (a device region)
 * and a mode in argv[1]:
 *   mmio <off>  the handle is READ-only and points at the virtio-blk common configuration page;
 *               <off> is where the registers start inside the page. The device status register is
 *               at +0x14 and reads 0x0F (ACK|DRIVER|DRIVER_OK|FEATURES_OK) once the kernel driver is up.
 *   ram         the handle is READ|WRITE on an ordinary RAM page; the process writes a pattern and
 *               the kernel reads it back after this process exits.
 *   ramro       the handle is READ-only on a RAM page; a writable mapping must be refused.
 *   dma         READ|WRITE|INSPECT on 4 physically contiguous RAM pages (a DMA buffer): the process
 *               learns the physical address with SYS_DEVICE_INFO, which must match the kernel's.
 * Every line carries the mode so the harness can tell the runs apart. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libhelix.h"

static int g_failed;
static const char *g_mode = "?";

static void check(int ok, const char *label)
{
    printf("  devtest[%s] %s: %s\n", g_mode, label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

int main(int argc, char **argv)
{
    g_mode = argc > 1 ? argv[1] : "?";
    handle_t region = HELIX_INHERITED_HANDLE;
    char *page = (char *)HELIX_DEVICE_WINDOW_BASE;

    if (strcmp(g_mode, "mmio") == 0) {
        uint32_t off = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 0;
        check(helix_device_map(region, page, 1, 1) == -1, "a writable mapping needs WRITE, which this handle lacks");
        check(helix_device_map(region, page, 2, 0) == -1, "mapping more pages than the region has is refused");
        check(helix_device_map(region, page + 1, 1, 0) == -1, "an unaligned address is refused");
        check(helix_device_map(region, (void *)0x400000, 1, 0) == -1, "an address outside the device window is refused");
        /* A page at the top of the canonical address space wraps its end to zero. The kernel must
         * reject the start address before doing any page-table work in the shared upper half. */
        check(helix_device_map(region, (void *)(uintptr_t)0xFFFFFFFFFFFFF000ULL, 1, 0) == -1,
              "a high address whose range would wrap is refused");
        check(helix_device_map(region, page, 1, 0) == 0, "map the device registers read-only");
        check(helix_device_map(region, page, 1, 0) == -1, "mapping over an existing mapping is refused");
        volatile uint8_t *status = (volatile uint8_t *)(page + off + 0x14);
        check(*status == 0x0F, "the device status register reads 0x0F (the kernel driver is running)");
        handle_t ch = helix_channel_create();
        check(helix_device_map(ch, page + 4096, 1, 0) == -1, "a handle to a channel is not a device region");
        check(helix_device_map(12345, page + 4096, 1, 0) == -1, "an unknown handle is refused");
    } else if (strcmp(g_mode, "ram") == 0) {
        check(helix_device_map(region, page, 1, 1) == 0, "map a RAM region writable");
        volatile uint64_t *w = (volatile uint64_t *)page;
        w[0] = 0xC0FFEE0011223344ULL;
        w[511] = 0x1234567890ABCDEFULL;
        check(w[0] == 0xC0FFEE0011223344ULL && w[511] == 0x1234567890ABCDEFULL, "the process reads back its own writes");
        uint64_t info[2];
        check(helix_device_info(region, info) == -1, "without INSPECT the process cannot learn the physical address");
    } else if (strcmp(g_mode, "dma") == 0) {
        /* argv[2] = the region's physical address as the kernel knows it, argv[3] = bytes. */
        uint64_t want_phys = argc > 2 ? strtoul(argv[2], NULL, 0) : 1;
        uint64_t want_bytes = argc > 3 ? strtoul(argv[3], NULL, 0) : 1;
        uint64_t info[2] = {0, 0};
        check(helix_device_info(region, info) == 0, "a handle with INSPECT reports the region");
        check(info[0] == want_phys && info[1] == want_bytes, "the physical address and length match the kernel's");
        check(helix_device_info(region, (uint64_t *)0x1000) == -1, "a bad output pointer is refused");
        check(helix_device_info(helix_channel_create(), info) == -1, "a channel handle has no device info");
        check(helix_device_map(region, page, (size_t)(want_bytes / 4096), 1) == 0, "map the whole contiguous DMA buffer writable");
        volatile uint64_t *w = (volatile uint64_t *)page;
        size_t last = (size_t)(want_bytes / 8) - 1;
        w[0] = 0xD0D0D0D000000001ULL;
        w[last] = 0xD0D0D0D000000002ULL;
        check(w[0] == 0xD0D0D0D000000001ULL && w[last] == 0xD0D0D0D000000002ULL, "the process writes the first and the last page");
    } else if (strcmp(g_mode, "ramro") == 0) {
        check(helix_device_map(region, page, 1, 1) == -1, "a writable mapping of a read-only handle is refused");
        check(helix_device_map(region, page, 1, 0) == 0, "a read-only mapping is allowed");
        check(*(volatile uint64_t *)page == 0xABCDEF0102030405ULL, "the process sees the kernel's data");
    }

    /* The raw kernel test calls must not work from ring 3. */
    char *p = (char *)helix_alloc(64);
    check(p == NULL, "SYS_ALLOC is refused from ring 3");
    check(helix_map((void *)0x50000000ULL, (void *)0x1000, 3) == -1, "SYS_MAP is refused from ring 3");
    check(helix_unmap((void *)0x400000) == -1, "SYS_UNMAP is refused from ring 3");
    check(helix_thread_create((void (*)(void))0x400000) == NULL, "SYS_THREAD_CREATE is refused from ring 3");

    printf("devtest[%s]: %s\n", g_mode, g_failed ? "FAIL" : "PASS");
    return g_failed;
}
