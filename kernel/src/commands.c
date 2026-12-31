/* commands.c — the built-in shell commands.
 *
 * These are the first programs that run on Helix. They are kernel-resident,
 * which is honest for this milestone: real separately-compiled user-space
 * programs need the memory manager, ELF loader and syscall ABI of later
 * milestones. The command table is deliberately trivial to extend.
 */

#include "desktop.h"
#include "klog.h"
#include "commands.h"
#include "accounts.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <limine.h>

#include "capability.h"
#include "rust_glue.h"
#include "channel.h"
#include "service.h"
#include "thread.h"
#include "console.h"
#include "cpu.h"
#include "heap.h"
#include "io.h"
#include "idt.h"
#include "kernel_stack.h"
#include "kstring.h"
#include "memory.h"
#include "object.h"
#include "panic.h"
#include "pit.h"
#include "pmm.h"
#include "sysinfo.h"
#include "time.h"
#include "version.h"
#include "vmm.h"
#include "filesystem.h"
#include "display_surface.h"
#include "input.h"
#include "input_device.h"
#include "net.h"
#include "net_lock.h"
#include "net_dhcp.h"
#include "net_dns.h"
#include "net_http.h"
#include "virtio_gpu.h"
#include "virtio.h"
#include "virtio_blk.h"
#include "device.h"
#include "ioport.h"
#include "irq.h"
#include "uhandle.h"
#include "acpi.h"
#include "pci.h"
#include "intel_lpss_gspi.h"
#include "apple_topcase_spi.h"
#include "xhci.h"
#include "ahci.h"
#include "audio.h"
#include "block_device.h"
#include "fat32.h"
#include "usb_storage.h"
#include "spi.h"
#include "net_tcp.h"
#include "net_icmp.h"
#include "net_interface.h"
#include "e1000.h"
#include "ext4.h"
#include "shell.h"
#include "usb_host.h"
#include "authority.h"
#include "usermode.h"
#include "t2.h"

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

/* Forward declarations for recursive tree helpers (defined further down). */
static bool cp_copy_dir(ext4_fs_t *fs, uint64_t src_ino, uint64_t dst_parent,
                        const char *dst_name);
static bool rm_remove_dir(ext4_fs_t *fs, uint64_t dir_ino, uint64_t parent_ino,
                          const char *name);

static bool str_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void print_u64(uint64_t value) {
    console_write_dec(value);
}

static void print_mib(uint64_t bytes) {
    print_u64(bytes / (1024u * 1024u));
    console_write(" MiB");
}

static bool parse_u64(const char *s, uint64_t *out) {
    if (s == NULL || *s == '\0') {
        return false;
    }
    uint64_t value = 0;
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9') {
            return false;
        }
        value = value * 10u + (uint64_t)(*s - '0');
    }
    *out = value;
    return true;
}

/* ------------------------------------------------------------------ */
/* Commands                                                            */
/* ------------------------------------------------------------------ */

static void cmd_help(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Helix shell commands:\n");
    for (size_t i = 0; i < helix_command_count; i++) {
        console_set_fg(CONSOLE_BRIGHT_CYAN);
        console_write("  ");
        console_write(helix_commands[i].name);
        console_reset_color();
        /* Pad the name column for a tidy table. */
        size_t len = 0;
        for (const char *p = helix_commands[i].name; *p; p++) {
            len++;
        }
        for (size_t pad = len; pad < 10; pad++) {
            console_putc(' ');
        }
        console_write(helix_commands[i].help);
        console_putc('\n');
    }
}

static void cmd_echo(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (i > 1) {
            console_putc(' ');
        }
        console_write(argv[i]);
    }
    console_putc('\n');
}

static void cmd_clear(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_clear();
}

/* A joke, after the Backrooms film: the answer to "architect". */
static void cmd_architect(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("I am a fucking architect\n");
}

static void cmd_color(int argc, char **argv) {
    if (argc == 1) {
        console_write("Colour output is ");
        console_write(console_color_enabled() ? "on" : "off");
        console_write(".\n");
        console_write("usage: color on | color off\n");
        return;
    }
    if (str_eq(argv[1], "on")) {
        console_set_color_enabled(true);
        console_write("Colour output enabled.\n");
    } else if (str_eq(argv[1], "off")) {
        console_set_color_enabled(false);
        console_write("Colour output disabled; using terminal defaults.\n");
    } else {
        console_write("usage: color on | color off\n");
    }
}

static void cmd_sysinfo(int argc, char **argv) {
    (void)argc;
    (void)argv;
    sysinfo_print();
}

static void cmd_neofetch(int argc, char **argv) {
    (void)argc;
    (void)argv;
    sysinfo_print();
}

static void cmd_about(int argc, char **argv) {
    (void)argc;
    (void)argv;
    sysinfo_print();
}

static void cmd_cpu(int argc, char **argv) {
    (void)argc;
    (void)argv;
    char vendor[13];
    char brand[49];
    cpu_vendor(vendor);
    cpu_brand(brand);
    console_write("Vendor: ");
    console_write(vendor);
    console_putc('\n');
    console_write("Brand:  ");
    console_write(brand);
    console_putc('\n');
    console_write("Mode:   x86_64, 64-bit long mode\n");
}

static void cmd_mem(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!memory_available()) {
        console_set_fg(CONSOLE_YELLOW);
        console_write("No memory map from the bootloader.\n");
        console_reset_color();
        return;
    }
    console_write("Total:  ");
    print_mib(memory_total_bytes());
    console_putc('\n');
    console_write("Usable: ");
    print_mib(memory_usable_bytes());
    console_putc('\n');
    console_write("Ranges: ");
    print_u64(memory_entry_count());
    console_putc('\n');
    console_write("\nPhysical memory map:\n");
    /* memory_entry_count() is bounded in practice (tens of entries). */
    for (uint64_t i = 0; i < memory_entry_count() && i < 24; i++) {
        const struct limine_memmap_entry *e = memory_map_entry(i);
        console_write("  ");
        console_write_hex(e->base);
        console_write(" - ");
        console_write_hex(e->base + e->length);
        console_write("  ");
        print_mib(e->length);
        console_write("  ");
        console_set_fg(CONSOLE_GRAY);
        console_write(memory_type_name(e->type));
        console_reset_color();
        console_putc('\n');
    }
}

static void cmd_pmm(int argc, char **argv) {
    (void)argc;
    (void)argv;
    kprintf("Physical frame allocator\n");
    kprintf("  total     : %llu MiB (%llu frames)\n",
            (unsigned long long)(pmm_total_bytes() / (1024u * 1024u)),
            (unsigned long long)pmm_total_frames());
    kprintf("  usable    : %llu MiB (%llu frames)\n",
            (unsigned long long)(pmm_usable_frames() * PAGE_SIZE / (1024u * 1024u)),
            (unsigned long long)pmm_usable_frames());
    kprintf("  allocated : %llu frames\n",
            (unsigned long long)pmm_allocated_frames());
    kprintf("  free      : %llu MiB (%llu frames)\n",
            (unsigned long long)(pmm_free_bytes() / (1024u * 1024u)),
            (unsigned long long)pmm_free_frame_count());
    kprintf("  bitmap    : %llu bytes\n",
            (unsigned long long)pmm_bitmap_bytes());
}

static void cmd_heap(int argc, char **argv) {
    (void)argc;
    (void)argv;
    kprintf("Kernel heap\n");
    kprintf("  used   : %llu bytes\n", (unsigned long long)heap_used_bytes());
    kprintf("  total  : %llu bytes\n", (unsigned long long)heap_total_bytes());
    kprintf("  blocks : %llu\n", (unsigned long long)heap_block_count());
}

static void cmd_memtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    static const size_t sizes[16] = {
        16, 64, 256, 1024, 4096, 16384, 65536, 16,
        64, 256, 1024, 4096, 16384, 65536, 128, 512,
    };
    void *blocks[16] = {0};
    bool ok = true;

    uint64_t before = heap_used_bytes();
    kprintf("Heap self-test\n");

    for (int i = 0; i < 16; i++) {
        blocks[i] = kmalloc(sizes[i]);
        if (blocks[i] == NULL) {
            kprintf("  alloc %5llu bytes: FAILED\n", (unsigned long long)sizes[i]);
            ok = false;
            continue;
        }
        memset(blocks[i], i + 1, sizes[i]);
        kprintf("  alloc %5llu bytes: ok at %p\n",
                (unsigned long long)sizes[i], (uintptr_t)blocks[i]);
    }

    for (int i = 0; i < 16; i++) {
        if (blocks[i] != NULL) {
            kfree(blocks[i]);
        }
    }

    uint64_t after = heap_used_bytes();
    kprintf("  heap used before: %llu bytes\n", (unsigned long long)before);
    kprintf("  heap used after:  %llu bytes\n", (unsigned long long)after);
    kprintf("  result: %s\n", (ok && before == after) ? "PASS" : "FAIL");
}

static void cmd_vmtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    const uint64_t scratch = 0xFFFF900000000000ULL;
    bool ok = true;

    kprintf("Virtual memory self-test\n");

    uint64_t phys, flags;
    if (vmm_get_mapping(scratch, &phys, &flags)) {
        kprintf("  scratch address already mapped; aborting\n");
        return;
    }

    uintptr_t frame = pmm_alloc_frame();
    if (frame == 0) {
        kprintf("  alloc frame: FAILED\n");
        return;
    }
    kprintf("  frame %p -> virtual %p\n", frame, scratch);

    if (!vmm_map(scratch, frame, VMM_PRESENT | VMM_WRITE)) {
        kprintf("  map: FAILED\n");
        pmm_free_frame(frame);
        return;
    }
    kprintf("  map: ok\n");

    volatile uint64_t *p = (volatile uint64_t *)scratch;
    p[0] = 0xDEADBEEFCAFEBABEULL;
    p[1] = 0x0123456789ABCDEFULL;
    if (p[0] != 0xDEADBEEFCAFEBABEULL || p[1] != 0x0123456789ABCDEFULL) {
        kprintf("  write/read: FAILED\n");
        ok = false;
    } else {
        kprintf("  write/read: ok\n");
    }

    if (vmm_get_mapping(scratch, &phys, &flags) && phys == frame && (flags & VMM_WRITE)) {
        kprintf("  query: ok (phys %p, flags %llx)\n", phys, (unsigned long long)flags);
    } else {
        kprintf("  query: FAILED\n");
        ok = false;
    }

    if (vmm_protect(scratch, VMM_PRESENT) &&
        vmm_get_mapping(scratch, &phys, &flags) && !(flags & VMM_WRITE)) {
        kprintf("  protect (read-only): ok\n");
    } else {
        kprintf("  protect: FAILED\n");
        ok = false;
    }

    if (vmm_unmap(scratch) && !vmm_get_mapping(scratch, &phys, &flags)) {
        kprintf("  unmap: ok\n");
    } else {
        kprintf("  unmap: FAILED\n");
        ok = false;
    }

    pmm_free_frame(frame);
    kprintf("  result: %s\n", ok ? "PASS" : "FAIL");
}

static void cmd_stacktest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Kernel stack protection self-test\n");
    bool active = kernel_stack_active();
    console_write(active ? "  execution is on the dedicated stack: ok\n"
                          : "  execution is on the dedicated stack: FAILED\n");

    uint64_t guard_error = UINT64_MAX;
    bool guard_caught = kernel_stack_probe_guard(&guard_error);
    bool guard_ok = guard_caught && (guard_error & 0x1fu) == 0;
    kprintf("  guard page fault: %s (error %p)\n",
            guard_ok ? "reported and recovered" : "FAILED",
            (uintptr_t)guard_error);

    uint64_t nx_error = UINT64_MAX;
    bool nx_caught = kernel_stack_probe_nx(&nx_error);
    bool nx_ok = nx_caught && (nx_error & 0x11u) == 0x11u &&
                  (nx_error & 0x0eu) == 0;
    kprintf("  NX execute fault: %s (error %p)\n",
            nx_ok ? "reported and recovered" : "FAILED",
            (uintptr_t)nx_error);

    bool ok = active && guard_ok && nx_ok;
    console_write(ok ? "  M3 stack self-test: PASS\n"
                     : "  M3 stack self-test: FAIL\n");
}

/* Fixed object test implementations that need to be in the file */
static uint64_t g_objtest_destroyed;

static void objtest_destroy(object_t *object, void *payload) {
    (void)object;
    (void)payload;
    g_objtest_destroyed++;
}

static bool objtest_check(bool passed, const char *label) {
    console_write("  ");
    console_write(label);
    console_write(passed ? ": ok\n" : ": FAILED\n");
    return passed;
}

static void cmd_objects(int argc, char **argv) {
    (void)argc;
    (void)argv;
    kprintf("Object manager\n");
    kprintf("  live objects : %llu\n", (unsigned long long)object_count());
    kprintf("  kernel handles: %llu / %u\n",
            (unsigned long long)handle_count(object_kernel_handles()),
            HANDLE_TABLE_CAPACITY);
    console_write("  synchronization: single-CPU, kernel-context callers only\n");
}

static void cmd_objtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Object and handle self-test\n");

    const uint64_t before = object_count();
    g_objtest_destroyed = 0;
    handle_table_t table;
    handle_table_init(&table);
    object_t *event = object_create(OBJECT_TYPE_EVENT, sizeof(uint64_t), objtest_destroy);
    object_t *channel = object_create(OBJECT_TYPE_CHANNEL, sizeof(uint64_t), objtest_destroy);
    bool ok = objtest_check(event != NULL && channel != NULL &&
                            object_count() == before + 2,
                            "create event and channel objects");
    if (event == NULL || channel == NULL) {
        if (event != NULL) object_release(event);
        if (channel != NULL) object_release(channel);
        objtest_check(false, "remaining lifetime checks (allocation failed)");
        return;
    }

    uint64_t event_id = object_id(event);
    uint64_t channel_id = object_id(channel);
    handle_t event_handle = handle_create(&table, event,
        OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE |
        OBJECT_RIGHT_INSPECT);
    handle_t channel_handle = handle_create(&table, channel,
        OBJECT_RIGHT_READ | OBJECT_RIGHT_INSPECT);
    object_release(event);
    object_release(channel);
    ok &= objtest_check(event_handle != 0 && channel_handle != 0 &&
                        handle_count(&table) == 2,
                        "create handles with per-handle rights");

    object_t *looked_up = object_lookup(channel_id);
    bool lookup_ok = looked_up != NULL && object_type(looked_up) == OBJECT_TYPE_CHANNEL;
    if (looked_up != NULL) object_release(looked_up);
    ok &= objtest_check(lookup_ok, "global lookup retains the requested type");

    object_t *got = handle_get(&table, event_handle, OBJECT_RIGHT_READ,
                               OBJECT_TYPE_EVENT);
    bool get_ok = got != NULL && object_type(got) == OBJECT_TYPE_EVENT;
    if (got != NULL) object_release(got);
    ok &= objtest_check(get_ok, "handle lookup checks type and rights");
    ok &= objtest_check(handle_get(&table, channel_handle, OBJECT_RIGHT_WRITE,
                                   OBJECT_TYPE_NONE) == NULL &&
                        handle_get(&table, channel_handle, OBJECT_RIGHT_READ,
                                   OBJECT_TYPE_EVENT) == NULL &&
                        handle_get(&table, event_handle, 0,
                                   OBJECT_TYPE_NONE) == NULL &&
                        handle_get(&table, 0x7fffffffu, OBJECT_RIGHT_READ,
                                   OBJECT_TYPE_NONE) == NULL,
                        "reject missing/zero rights, wrong type, and invalid handle");

    handle_info_t info;
    ok &= objtest_check(handle_inspect(&table, event_handle, &info) &&
                        info.object_id == event_id &&
                        info.type == OBJECT_TYPE_EVENT &&
                        (info.rights & OBJECT_RIGHT_DUPLICATE),
                        "inspect handle metadata");

    handle_t reduced = handle_duplicate(&table, event_handle,
        OBJECT_RIGHT_READ | OBJECT_RIGHT_INSPECT);
    ok &= objtest_check(reduced != 0 &&
                        handle_duplicate(&table, event_handle,
                                         OBJECT_RIGHT_CONTROL) == 0 &&
                        handle_duplicate(&table, channel_handle,
                                         OBJECT_RIGHT_READ) == 0,
                        "duplicate only with reduced rights");

    bool closed_source = handle_close(&table, event_handle);
    bool stale_rejected = !handle_close(&table, event_handle) &&
        handle_get(&table, event_handle, OBJECT_RIGHT_READ, OBJECT_TYPE_NONE) == NULL;
    object_t *temporary = object_lookup(event_id);
    bool alive_through_duplicate = temporary != NULL;
    if (temporary != NULL) object_release(temporary);
    ok &= objtest_check(closed_source && stale_rejected && alive_through_duplicate,
                        "close invalidates a handle but preserves shared object");

    bool closed_duplicate = handle_close(&table, reduced);
    bool destroyed_once = g_objtest_destroyed == 1 && object_lookup(event_id) == NULL;
    ok &= objtest_check(closed_duplicate && destroyed_once,
                        "destroy object after its final handle closes");
    bool closed_channel = handle_close(&table, channel_handle);
    bool invalid_close_rejected = !handle_close(&table, channel_handle);
    ok &= objtest_check(closed_channel && invalid_close_rejected &&
                        object_lookup(channel_id) == NULL &&
                        g_objtest_destroyed == 2 && object_count() == before,
                        "close channel once and release final reference");
    handle_table_close_all(&table);
    console_write(ok ? "  M5 object self-test: PASS\n"
                     : "  M5 object self-test: FAIL\n");
}

/* ipctest: channel timeouts and wake-ups (M8). Runs on the shell's own thread. */
static channel_t g_ipc_channel;
static bool g_ipc_send_ok;

static bool ipctest_check(bool passed, const char *label) {
    console_write("  ");
    console_write(label);
    console_write(passed ? ": ok\n" : ": FAILED\n");
    return passed;
}

/* Sleeps 20 ms, then offers 7 on the shared channel and waits up to 1 s for it to be taken. */
static void ipctest_sender(void) {
    thread_sleep_ms(20);
    g_ipc_send_ok = channel_send_timeout(&g_ipc_channel, 7, 1000);
    thread_finish_current();
}

static void cmd_ipctest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Channel timeout and wake-up self-test\n");
    bool ok = true;

    channel_t quiet = {0};
    uint64_t value = 0;

    uint64_t start = thread_now();
    bool recv_timed = channel_recv_timeout(&quiet, &value, 50);
    uint64_t waited = thread_now() - start;
    ok &= ipctest_check(!recv_timed, "recv on an empty channel times out");
    ok &= ipctest_check(waited >= 5 && waited <= 6, "recv timeout waits about 50 ms");

    bool send_timed = channel_send_timeout(&quiet, 1, 30);
    ok &= ipctest_check(!send_timed, "send with no receiver times out");
    ok &= ipctest_check(!channel_recv_timeout(&quiet, &value, 0),
                        "a timed-out sender leaves no offer behind");

    thread_t *sender = thread_create(ipctest_sender);
    ok &= ipctest_check(sender != NULL, "sender thread is created");
    g_ipc_send_ok = false;
    bool got = channel_recv_timeout(&g_ipc_channel, &value, 1000);
    ok &= ipctest_check(got && value == 7, "parked receiver is woken with the sent value");
    ok &= ipctest_check(g_ipc_send_ok, "the sleeping sender completes its rendezvous");

    console_write(ok ? "ipctest: PASS\n" : "ipctest: FAIL\n");
}


/* heaptest: several kernel threads hammer kmalloc/kfree while the 100 Hz timer preempts them.
 * Each block is filled with its owner's pattern and re-checked before it is freed, so two
 * threads handed the same memory are caught, and heap_check() looks for broken links. */
#define HEAPTEST_THREADS 3
#define HEAPTEST_SLOTS 48
/* A normal build needs a few seconds of work to see a few hundred preemptions; the probe build
 * (-DHEAP_RACE_PROBE) makes every allocation slow on purpose, so it runs far fewer rounds. */
#ifdef HEAP_RACE_PROBE
#define HEAPTEST_ROUNDS 20000
#else
#define HEAPTEST_ROUNDS 300000
#endif
static volatile uint32_t g_heaptest_done;
static volatile uint32_t g_heaptest_bad;
static volatile uint32_t g_heaptest_next_id;
static volatile bool g_heaptest_go;

static void heaptest_worker(void) {
    uint32_t id = ++g_heaptest_next_id;
    /* Park until the starter has taken its baseline (the thread structs are heap blocks too). */
    while (!g_heaptest_go) thread_yield();
    uint8_t pattern = (uint8_t)(0x10u * id + 0x0Fu);
    void *slot[HEAPTEST_SLOTS];
    size_t len[HEAPTEST_SLOTS];
    for (int i = 0; i < HEAPTEST_SLOTS; i++) slot[i] = NULL;
    uint32_t seed = 0x9E3779B9u * id;
    for (int round = 0; round < HEAPTEST_ROUNDS; round++) {
        seed = seed * 1664525u + 1013904223u;
        int i = (int)((seed >> 8) % HEAPTEST_SLOTS);
        if (slot[i] != NULL) {
            const uint8_t *p = slot[i];
            for (size_t k = 0; k < len[i]; k++) {
                if (p[k] != pattern) { g_heaptest_bad++; break; }
            }
            kfree(slot[i]);
            slot[i] = NULL;
        } else {
            len[i] = 16u + ((seed >> 16) % 400u);
            slot[i] = kmalloc(len[i]);
            if (slot[i] != NULL) memset(slot[i], pattern, len[i]);
        }
    }
    for (int i = 0; i < HEAPTEST_SLOTS; i++) {
        if (slot[i] != NULL) kfree(slot[i]);
    }
    g_heaptest_done++;
    thread_finish_current();
}

static void cmd_heaptest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Heap concurrency self-test\n");
    bool ok = true;

    /* Fragment the heap first so first-fit walks a long list: that widens the window in which
     * a timer tick can land in the middle of an allocation. */
    enum { FRAG = 600 };
    void **frag = kmalloc(FRAG * sizeof(void *));
    for (int i = 0; frag != NULL && i < FRAG; i++) frag[i] = kmalloc(32);
    for (int i = 0; frag != NULL && i < FRAG; i += 2) { kfree(frag[i]); frag[i] = NULL; }

    g_heaptest_done = 0;
    g_heaptest_bad = 0;
    g_heaptest_next_id = 0;
    g_heaptest_go = false;
    for (int t = 0; t < HEAPTEST_THREADS; t++) {
        ok &= ipctest_check(thread_create(heaptest_worker) != NULL, "worker thread is created");
    }
    uint64_t used_before = heap_used_bytes();
    uint64_t preempts_before = thread_preempt_count();
    g_heaptest_go = true;
    uint64_t deadline = thread_deadline_after_ms(30000);
    while (g_heaptest_done < HEAPTEST_THREADS && thread_now() < deadline) {
        thread_yield();
    }
    uint64_t preempts = thread_preempt_count() - preempts_before;
    kprintf("  preemptions during the run: %llu\n", (unsigned long long)preempts);
    ok &= ipctest_check(preempts >= 20, "the workers were really preempted (at least 20 switches)");
    ok &= ipctest_check(g_heaptest_done == HEAPTEST_THREADS, "all workers finish");
    ok &= ipctest_check(g_heaptest_bad == 0, "no block was handed to two threads");
    ok &= ipctest_check(heap_check() == 0, "heap structure is consistent after the run");
    ok &= ipctest_check(heap_used_bytes() == used_before, "every worker block was freed");

    for (int i = 0; frag != NULL && i < FRAG; i++) if (frag[i] != NULL) kfree(frag[i]);
    kfree(frag);
    ok &= ipctest_check(heap_check() == 0, "heap structure is consistent after cleanup");
    console_write(ok ? "heaptest: PASS\n" : "heaptest: FAIL\n");
}

/* ext4stress: several kernel threads create, write, read back and delete their own files on the
 * root filesystem while the 100 Hz timer preempts them. ext4 keeps shared state (a static sector
 * buffer, cached superblock/group/inode structures, bitmaps), so an operation interrupted in the
 * middle and followed by another thread's would corrupt data or the free counts. Each worker writes
 * at an odd offset with its own pattern, so partial-sector read-modify-write is exercised, and
 * checks every byte it reads back. See kernel/src/ext4.c, "Locking". With -DEXT4_RACE_PROBE
 * the window is widened so a missing lock fails every run. */
#define E4S_THREADS 3
#ifdef EXT4_RACE_PROBE
#define E4S_ROUNDS 12
#else
#define E4S_ROUNDS 1500
#endif
#define E4S_LEN 1500u
static volatile uint32_t g_e4s_done, g_e4s_bad, g_e4s_next_id;
static volatile bool g_e4s_go;

static void e4s_worker(void) {
    uint32_t id = ++g_e4s_next_id;
    while (!g_e4s_go) thread_yield();
    ext4_fs_t *fs = ext4_get_current();
    uint8_t pat = (uint8_t)(0x30u + id * 0x11u);
    static const char *const names[] = { "e4s_a", "e4s_b", "e4s_c", "e4s_d" };
    const char *name = names[(id - 1u) % 4u];
    uint8_t wbuf[E4S_LEN], rbuf[E4S_LEN];
    for (uint32_t round = 0; round < E4S_ROUNDS && fs != NULL; round++) {
        uint64_t ino = 0;
        if (!ext4_create(fs, ext4_root(fs), name, 0100644, &ino)) { g_e4s_bad++; continue; }
        for (uint32_t i = 0; i < E4S_LEN; i++) wbuf[i] = (uint8_t)(pat + i + round);
        uint64_t off = 37u + (round % 5u) * 211u;      /* never sector aligned */
        if (ext4_write(fs, ino, off, wbuf, E4S_LEN) != E4S_LEN) g_e4s_bad++;
        for (volatile uint32_t spin = 0; spin < 400000u; spin++) { }   /* room for a tick between calls */
        for (uint32_t i = 0; i < E4S_LEN; i++) rbuf[i] = 0;
        if (ext4_read(fs, ino, off, rbuf, E4S_LEN) != E4S_LEN) g_e4s_bad++;
        for (uint32_t i = 0; i < E4S_LEN; i++) {
            if (rbuf[i] != wbuf[i]) { g_e4s_bad++; break; }
        }
        if (!ext4_unlink(fs, ext4_root(fs), name, false)) g_e4s_bad++;
    }
    g_e4s_done++;
    thread_finish_current();
}

static void cmd_ext4stress(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("ext4 concurrency self-test\n");
    bool ok = true;
    ext4_fs_t *fs = ext4_get_current();
    if (fs == NULL) {
        console_write("ext4stress: no ext4 root mounted\n");
        return;
    }
    uint64_t tb, ti, fi_before, fb_before;
    ext4_space(fs, &tb, &fb_before, &ti, &fi_before);
    g_e4s_done = 0;
    g_e4s_bad = 0;
    g_e4s_next_id = 0;
    g_e4s_go = false;
    for (int t = 0; t < E4S_THREADS; t++) {
        ok &= ipctest_check(thread_create(e4s_worker) != NULL, "worker thread is created");
    }
    uint64_t preempts_before = thread_preempt_count();
    g_e4s_go = true;
    uint64_t deadline = thread_deadline_after_ms(60000);
    while (g_e4s_done < E4S_THREADS && thread_now() < deadline) thread_yield();
    uint64_t preempts = thread_preempt_count() - preempts_before;
    kprintf("  preemptions during the run: %llu\n", (unsigned long long)preempts);
    uint64_t fb_after, fi_after;
    ext4_space(fs, &tb, &fb_after, &ti, &fi_after);
    kprintf("  free blocks %llu -> %llu, free inodes %llu -> %llu\n",
            (unsigned long long)fb_before, (unsigned long long)fb_after,
            (unsigned long long)fi_before, (unsigned long long)fi_after);
    ok &= ipctest_check(preempts >= 5, "the workers were really preempted (at least 5 switches)");
    ok &= ipctest_check(g_e4s_done == E4S_THREADS, "all workers finish");
    ok &= ipctest_check(g_e4s_bad == 0, "every create, write, read-back and unlink succeeded intact");
    ok &= ipctest_check(fb_after == fb_before && fi_after == fi_before,
                        "free blocks and free inodes are back to where they started");
    ext4_stat_t st;
    ok &= ipctest_check(!ext4_lookup(fs, ext4_root(fs), "e4s_a", &st) &&
                        !ext4_lookup(fs, ext4_root(fs), "e4s_b", &st) &&
                        !ext4_lookup(fs, ext4_root(fs), "e4s_c", &st),
                        "no test file is left behind");
    console_write(ok ? "ext4stress: PASS\n" : "ext4stress: FAIL\n");
}

/* netstress: six threads use the network at the same time. Two send ICMP echoes to the gateway
 * (each with its own sequence number), one polls the receive ring, one holds the lock for 60 ms
 * so the others must queue behind it, one tries TCP connects to a closed port and one does DNS
 * lookups of a missing name (UDP). Without net_lock() they
 * share g_tx_tail and the transmit buffers, and g_rx_next, so frames are lost or sent twice and
 * pings time out. Needs the QEMU user network (gateway 10.0.2.2) like `ping`. With
 * -DNET_RACE_PROBE the transmit path is held open for a while so the race shows every run. */
#ifdef NET_RACE_PROBE
#define NS_ROUNDS 6
#else
#define NS_ROUNDS 60
#endif
static volatile uint32_t g_ns_done, g_ns_bad, g_ns_ok, g_ns_id;
static volatile bool g_ns_go;

static void ns_pinger(void) {
    uint32_t id = ++g_ns_id;
    while (!g_ns_go) thread_yield();
    static const uint8_t gw[4] = { 10, 0, 2, 2 };
    for (uint32_t i = 0; i < NS_ROUNDS; i++) {
        uint32_t rtt = 0;
        if (net_ping(gw, (uint16_t)(id * 1000u + i), 1500, &rtt)) g_ns_ok++;
        else g_ns_bad++;
    }
    g_ns_done++;
    thread_finish_current();
}

/* Takes the network lock and keeps it for 60 ms (six timer ticks, with the timer preempting this
 * thread) so the pingers certainly arrive while it is held and have to wait for it. */
static void ns_holder(void) {
    while (!g_ns_go) thread_yield();
    net_lock();
    uint64_t until = thread_deadline_after_ms(60);
    while (thread_now() < until) { }
    net_unlock();
    g_ns_done++;
    thread_finish_current();
}

/* TCP and UDP from two more threads: connect to a closed port (the host answers with a reset, so each
 * attempt must fail cleanly, quickly) and look up a name that does not exist (a UDP exchange with
 * QEMU's resolver, which must come back "not found"). Only the failure paths: there is no server for
 * the success path in this test. A table corrupted by two threads would show as a wrong result here
 * or a hang. */
static volatile uint32_t g_ns_tcp_wrong, g_ns_udp_wrong;

static void ns_tcp_thread(void) {
    while (!g_ns_go) thread_yield();
    static const uint8_t gw[4] = { 10, 0, 2, 2 };
    for (uint32_t i = 0; i < 6; i++) {
        int c = net_tcp_connect(gw, 9, 3000);
        if (c >= 0) { net_tcp_close(c); g_ns_tcp_wrong++; }
    }
    g_ns_done++;
    thread_finish_current();
}

static void ns_udp_thread(void) {
    while (!g_ns_go) thread_yield();
    for (uint32_t i = 0; i < 4; i++) {
        uint8_t ip[4];
        if (net_dns_resolve("nonexistent.invalid", ip, 3000) != NET_DNS_NOTFOUND) g_ns_udp_wrong++;
    }
    g_ns_done++;
    thread_finish_current();
}

static void ns_poller(void) {
    while (!g_ns_go) thread_yield();
    while (g_ns_done < 5) {
        net_poll();
        thread_yield();
    }
    g_ns_done++;
    thread_finish_current();
}

static void cmd_netstress(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("network concurrency self-test\n");
    if (!net_ready()) {
        console_write("netstress: no network interface\n");
        return;
    }
    bool ok = true;
    g_ns_done = g_ns_bad = g_ns_ok = g_ns_id = 0;
    g_ns_go = false;
    ok &= ipctest_check(thread_create(ns_holder) != NULL, "lock holder created");
    g_ns_tcp_wrong = g_ns_udp_wrong = 0;
    ok &= ipctest_check(thread_create(ns_tcp_thread) != NULL, "TCP thread created");
    ok &= ipctest_check(thread_create(ns_udp_thread) != NULL, "UDP thread created");
    ok &= ipctest_check(thread_create(ns_pinger) != NULL, "pinger 1 created");
    ok &= ipctest_check(thread_create(ns_pinger) != NULL, "pinger 2 created");
    ok &= ipctest_check(thread_create(ns_poller) != NULL, "poller created");
    uint32_t contended_before = net_lock_contended();
    g_ns_go = true;
    uint64_t deadline = thread_deadline_after_ms(120000);
    while (g_ns_done < 6 && thread_now() < deadline) thread_yield();
    uint32_t contended = net_lock_contended() - contended_before;
    kprintf("  pings ok %u, failed %u, lock waits %u\n", (unsigned)g_ns_ok, (unsigned)g_ns_bad,
            (unsigned)contended);
    ok &= ipctest_check(g_ns_done == 6, "all six threads finish");
    ok &= ipctest_check(g_ns_tcp_wrong == 0, "connects to a closed port all fail (no table mix-up)");
    ok &= ipctest_check(g_ns_udp_wrong == 0, "lookups of a missing name all come back not found");
    ok &= ipctest_check(g_ns_ok == 2u * NS_ROUNDS && g_ns_bad == 0, "every ping got its reply");
    ok &= ipctest_check(contended > 0, "the pingers had to wait for the lock holder (the lock was contended)");
    console_write(ok ? "netstress: PASS\n" : "netstress: FAIL\n");
}

/* guardtest: every thread stack has an unmapped guard page below it. Checks that the page under a
 * fresh stack is not mapped, that touching it faults (the recoverable probe the boot stack test
 * uses), and that the mapped stack itself is. The overflow itself (a thread running off its stack
 * into a double fault) is checked by hand, not here: it ends in a panic. */
static void guardtest_entry(void) {
    thread_finish_current();
}

static void cmd_guardtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Thread stack guard self-test\n");
    bool ok = true;
    thread_t *a = thread_create(guardtest_entry);
    thread_t *b = thread_create(guardtest_entry);
    ok &= ipctest_check(a != NULL && b != NULL, "two threads are created");
    if (a != NULL && b != NULL) {
        uintptr_t base = thread_stack_base(a);
        uint64_t phys = 0, flags = 0;
        ok &= ipctest_check(vmm_get_mapping(base, &phys, &flags), "the stack's first page is mapped");
        ok &= ipctest_check(!vmm_get_mapping(base - 4096u, &phys, &flags),
                            "the page below the stack is not mapped (the guard)");
        uintptr_t other = thread_stack_base(b);
        uintptr_t lo = base < other ? base : other;
        uintptr_t hi = base < other ? other : base;
        ok &= ipctest_check(hi - lo >= 2u * 4096u + 4096u,
                            "two stacks are at least a stack plus a guard page apart");
        bool armed = idt_expect_page_fault(base - 8u, (uint64_t)(uintptr_t)kernel_stack_guard_recovery);
        bool caught = armed && kernel_stack_guard_attempt(base - 8u) != 0 && idt_expected_page_fault_caught();
        idt_clear_page_fault_expectation();
        ok &= ipctest_check(caught, "reading just below the stack raises a page fault");
    }
    thread_reap();
    console_write(ok ? "guardtest: PASS\n" : "guardtest: FAIL\n");
}

/* threadtest: finished threads are reaped, their stacks reused or freed, and both exit paths
 * (thread_finish_current and thread_exit_current) leave the rest of the system running. */
static volatile uint32_t g_threadtest_ran;

static void threadtest_finisher(void) {
    g_threadtest_ran++;
    thread_finish_current();
}

static void threadtest_exiter(void) {
    g_threadtest_ran++;
    thread_exit_current();
}

static bool threadtest_wait_ran(uint32_t want) {
    uint64_t deadline = thread_deadline_after_ms(10000);
    while (g_threadtest_ran < want && thread_now() < deadline) thread_yield();
    return g_threadtest_ran >= want;
}

static void cmd_threadtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Thread lifecycle self-test\n");
    bool ok = true;

    thread_reap();
    uint32_t threads0 = thread_count();

    /* 1. Churn: 60 short threads, one at a time. Stacks must be reused, not piled up. */
    uintptr_t high0 = thread_stack_highwater();
    uint64_t frames0 = pmm_allocated_frames();
    uint64_t heap0 = heap_used_bytes();
    g_threadtest_ran = 0;
    bool created = true, ran = true;
    for (uint32_t i = 0; i < 60; i++) {
        thread_t *t = thread_create((i & 1) ? threadtest_exiter : threadtest_finisher);
        created &= t != NULL;
        ran &= threadtest_wait_ran(i + 1);
    }
    ok &= ipctest_check(created && ran, "60 threads run to completion (finish and exit paths)");
    thread_reap();
    ok &= ipctest_check(thread_count() <= threads0, "finished threads leave the run queue");
    ok &= ipctest_check(thread_stack_highwater() - high0 <= 2u * 3u * 4096u,
                        "stacks are reused (region grew by at most two stacks, guard pages included)");
    ok &= ipctest_check(pmm_allocated_frames() - frames0 <= 4 && heap_used_bytes() - heap0 < 4096,
                        "60 threads cost at most a few frames, not 120");

    /* 2. Burst: more simultaneous threads than the pool holds. The surplus stacks must go back to
     * the frame allocator. */
    thread_reap();
    uint64_t freed0 = thread_stacks_freed();
    uint32_t pool0 = thread_pool_count();
    frames0 = pmm_allocated_frames();
    g_threadtest_ran = 0;
    enum { BURST = 28 };
    created = true;
    for (int i = 0; i < BURST; i++) created &= thread_create(threadtest_finisher) != NULL;
    ok &= ipctest_check(created && threadtest_wait_ran(BURST), "28 simultaneous threads all run");
    uint64_t frames_peak = pmm_allocated_frames();
    thread_reap();
    uint64_t frames1 = pmm_allocated_frames();
    ok &= ipctest_check(thread_stacks_freed() > freed0, "surplus stacks are freed to the frame allocator");
    ok &= ipctest_check(frames1 < frames_peak, "frame count drops after the burst is reaped");
    ok &= ipctest_check(frames1 - frames0 <= (uint64_t)(thread_pool_count() - pool0) * 2u + 2u,
                        "only pooled stacks stay allocated");
    ok &= ipctest_check(thread_count() <= threads0, "burst threads leave the run queue");
    console_write(ok ? "threadtest: PASS\n" : "threadtest: FAIL\n");
}

/* objstress: three kernel threads hammer one shared object and one shared handle table while the
 * timer preempts them. Reference counts, handle-slot ownership and the object list must come out
 * exactly right. Built with -DOBJECT_RACE_PROBE the reference-count update is widened (object.c)
 * so the test can be seen to fail without the interrupt-off sections. */
#define OBJSTRESS_THREADS 3
#ifdef OBJECT_RACE_PROBE
#define OBJSTRESS_ROUNDS 1500
#else
#define OBJSTRESS_ROUNDS 500000
#endif
static handle_table_t g_objstress_table;
static object_t *g_objstress_shared;
static volatile uint32_t g_objstress_done;
static volatile uint32_t g_objstress_bad;
static volatile bool g_objstress_go;

static void objstress_worker(void) {
    while (!g_objstress_go) thread_yield();
    for (int round = 0; round < OBJSTRESS_ROUNDS; round++) {
        /* Reference count of one object shared by every thread. */
        if (object_retain(g_objstress_shared)) object_release(g_objstress_shared);

        /* A slot in a table shared by every thread: it must stay ours until we close it. */
        handle_t h = handle_create(&g_objstress_table, g_objstress_shared,
                                   OBJECT_RIGHT_READ | OBJECT_RIGHT_DUPLICATE);
        if (h != 0) {
            object_t *got = handle_get(&g_objstress_table, h, OBJECT_RIGHT_READ, OBJECT_TYPE_EVENT);
            if (got != g_objstress_shared) g_objstress_bad++;
            if (got != NULL) object_release(got);
            if (!handle_close(&g_objstress_table, h)) g_objstress_bad++;
        }

        /* The object list: create and destroy. */
        object_t *o = object_create(OBJECT_TYPE_EVENT, 0, NULL);
        if (o != NULL) object_release(o);
    }
    g_objstress_done++;
    thread_finish_current();
}

static void cmd_objstress(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Object and handle concurrency self-test\n");
    bool ok = true;
    handle_table_init(&g_objstress_table);
    g_objstress_shared = object_create(OBJECT_TYPE_EVENT, 0, NULL);
    ok &= ipctest_check(g_objstress_shared != NULL, "shared object is created");
    if (g_objstress_shared == NULL) { console_write("objstress: FAIL\n"); return; }
    uint64_t objects_before = object_count();
    g_objstress_done = 0;
    g_objstress_bad = 0;
    g_objstress_go = false;
    for (int t = 0; t < OBJSTRESS_THREADS; t++) {
        ok &= ipctest_check(thread_create(objstress_worker) != NULL, "worker thread is created");
    }
    uint64_t preempts_before = thread_preempt_count();
    g_objstress_go = true;
    uint64_t deadline = thread_deadline_after_ms(120000);
    while (g_objstress_done < OBJSTRESS_THREADS && thread_now() < deadline) thread_yield();
    uint64_t preempts = thread_preempt_count() - preempts_before;
    kprintf("  preemptions during the run: %llu\n", (unsigned long long)preempts);
    ok &= ipctest_check(preempts >= 20, "the workers were really preempted (at least 20 switches)");
    ok &= ipctest_check(g_objstress_done == OBJSTRESS_THREADS, "all workers finish");
    ok &= ipctest_check(g_objstress_bad == 0, "no handle slot was shared or lost");
    ok &= ipctest_check(object_reference_count(g_objstress_shared) == 1,
                        "the shared object's reference count is exact");
    ok &= ipctest_check(handle_count(&g_objstress_table) == 0, "the shared table is empty again");
    ok &= ipctest_check(object_count() == objects_before, "the object list lost and leaked nothing");
    object_release(g_objstress_shared);
    g_objstress_shared = NULL;
    ok &= ipctest_check(object_count() == objects_before - 1, "the shared object is destroyed");
    console_write(ok ? "objstress: PASS\n" : "objstress: FAIL\n");
}

/* faulttest: ring-3 processes that crash must cost only themselves. Each mode of /bin/faultprog
 * raises a different CPU exception; the kernel has to end just that process with
 * USERMODE_FAULT_STATUS_BASE + vector, keep a healthy neighbour running, free the process's
 * pages, and stay usable. (Before 0.5.104 any exception from ring 3 panicked the kernel.) */
static int64_t faulttest_run(const char *mode) {
    const char *argv[3] = { "/bin/faultprog", mode, NULL };
    int64_t pid = usermode_spawn_async("/bin/faultprog", 2, argv, -1, NULL, 0, 0);
    return pid > 0 ? usermode_wait((uint32_t)pid) : -1;
}

/* authtest: the per-process authority mask (kernel/src/authority.h, docs/37). /bin/authtest drops
 * write, create, network, input, info and spawn authority step by step and checks what it can see
 * from ring 3; this command counts the kernel's denials, because from ring 3 a refused call and an
 * empty result look the same. Eight refusals are expected (listed in authtest.c). */
static void cmd_authtest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Authority mask self-test\n");
    bool ok = true;
    uint64_t before = authority_denials();
    const char *av[2] = { "/bin/authtest", NULL };
    int64_t pid = usermode_spawn_async("/bin/authtest", 1, av, -1, NULL, 0, 0);
    int64_t status = pid > 0 ? usermode_wait((uint32_t)pid) : -1;
    uint64_t denied = authority_denials() - before;
    ok &= ipctest_check(status == 0, "the program's own checks pass (narrowing, no widening, inheritance)");
    ok &= ipctest_check(denied == 8, "the kernel refused exactly the eight calls that needed dropped authority");
    ok &= ipctest_check(usermode_authority() == AUTH_ALL, "a kernel thread still holds every bit");
    console_write(ok ? "authtest: PASS\n" : "authtest: FAIL\n");
}

/* preempttest: ring-3 processes are preempted by the timer. /bin/preempttest starts a spinner that
 * never blocks and checks that its own 50 ms sleep is not starved by it. This command also checks
 * that the kernel counted timer-driven switches while it ran. */
static void cmd_preempttest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Ring-3 preemption test\n");
    bool ok = true;
    uint64_t before = thread_preempt_count();
    const char *av[2] = { "/bin/preempttest", NULL };
    int64_t pid = usermode_spawn_async("/bin/preempttest", 1, av, -1, NULL, 0, 0);
    int64_t status = pid > 0 ? usermode_wait((uint32_t)pid) : -1;
    uint64_t switches = thread_preempt_count() - before;
    ok &= ipctest_check(status == 0, "a sleeper is woken on time while another process spins (status 0)");
    ok &= ipctest_check(switches >= 5, "the timer switched threads at least 5 times during the run");
    console_write(ok ? "preempttest: PASS\n" : "preempttest: FAIL\n");
}

/* zombietest: processes nobody waits for used to fill the 16-slot table for good, so the 17th
 * spawn failed until reboot. Now spawn reclaims finished, unclaimed processes. 24 unwaited
 * /bin/faultprog runs go through; the table stays bounded; nothing leaks; a process that IS
 * waited for still returns its status. */
static void cmd_zombietest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Zombie reclaim self-test\n");
    bool ok = true;
    const char *av[3] = { "/bin/faultprog", "ok", NULL };
    /* One warm-up round, as in faulttest: pooled thread stacks and caches fill once. */
    for (int i = 0; i < 20; i++) {
        int64_t pid = usermode_spawn_async("/bin/faultprog", 2, av, -1, NULL, 0, 0);
        for (int t = 0; pid > 0 && !usermode_is_done((uint32_t)pid) && t < 2000000; t++) thread_yield();
    }
    uint64_t frames0 = pmm_allocated_frames();
    uint64_t heap0 = heap_used_bytes();
    uint64_t objects0 = object_count();
    uint32_t reaped0 = usermode_zombies_reaped();
    bool all_started = true;
    for (int i = 0; i < 24; i++) {
        int64_t pid = usermode_spawn_async("/bin/faultprog", 2, av, -1, NULL, 0, 0);
        if (pid <= 0) { all_started = false; break; }
        for (int t = 0; !usermode_is_done((uint32_t)pid) && t < 2000000; t++) thread_yield();
    }
    ok &= ipctest_check(all_started, "24 unwaited processes all start (the table is not stuck full)");
    ok &= ipctest_check(usermode_async_count() <= 16, "the process table stays within its limit");
    ok &= ipctest_check(usermode_zombies_reaped() > reaped0, "finished unwaited processes were reclaimed");
    int64_t pid = usermode_spawn_async("/bin/faultprog", 2, av, -1, NULL, 0, 0);
    ok &= ipctest_check(pid > 0 && usermode_wait((uint32_t)pid) == 0, "a process that is waited for still returns its status");
    ok &= ipctest_check(usermode_wait((uint32_t)pid) == -1, "a second wait on the same pid fails");
    /* Drain what is left so the leak check compares like with like. */
    for (int i = 0; i < 20; i++) {
        int64_t p = usermode_spawn_async("/bin/faultprog", 2, av, -1, NULL, 0, 0);
        for (int t = 0; p > 0 && !usermode_is_done((uint32_t)p) && t < 2000000; t++) thread_yield();
    }
    ok &= ipctest_check(pmm_allocated_frames() <= frames0, "no frame growth after reclaiming");
    ok &= ipctest_check(heap_used_bytes() <= heap0 + 16u * 4096u && object_count() == objects0, "no heap or object growth beyond the bounded table");
    ok &= ipctest_check(heap_check() == 0, "the kernel heap is intact");
    console_write(ok ? "zombietest: PASS\n" : "zombietest: FAIL\n");
}

static void cmd_faulttest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Ring-3 fault isolation self-test\n");
    static const struct { const char *mode; int64_t status; const char *what; const char *loc; } cases[] = {
        { "null",       USERMODE_FAULT_STATUS_BASE + 14, "write to address 0 ends the process (page fault)", "null: died where the program caused it" },
        { "kernelread", USERMODE_FAULT_STATUS_BASE + 14, "read of a kernel address ends the process (page fault)", "kernelread: died where the program caused it" },
        { "ud2",        USERMODE_FAULT_STATUS_BASE + 6,  "an invalid instruction ends the process (#UD)", "ud2: died where the program caused it" },
        { "hlt",        USERMODE_FAULT_STATUS_BASE + 13, "a privileged instruction ends the process (#GP)", "hlt: died where the program caused it" },
        { "io",         USERMODE_FAULT_STATUS_BASE + 13, "port I/O from ring 3 ends the process (#GP)", "io: died where the program caused it" },
        { "div0",       USERMODE_FAULT_STATUS_BASE + 0,  "division by zero ends the process (#DE)", "div0: died where the program caused it" },
        { "stack",      USERMODE_FAULT_STATUS_BASE + 14, "running off the stack ends the process (page fault)", "stack: died where the program caused it" },
    };
    const int ncases = (int)(sizeof(cases) / sizeof(cases[0]));
    bool ok = true;

    /* Warm-up round, shaped like the measured one (a healthy process alongside, so two threads
     * exist at once): fills the thread pool so the measured round compares like with like. */
    {
        const char *wargv[3] = { "/bin/faultprog", "survive", NULL };
        int64_t w = usermode_spawn_async("/bin/faultprog", 2, wargv, -1, NULL, 0, 0);
        for (int i = 0; i < ncases; i++) (void)faulttest_run(cases[i].mode);
        if (w > 0) (void)usermode_wait((uint32_t)w);
    }
    thread_reap();

    uint64_t frames0 = pmm_allocated_frames();
    uint64_t heap0 = heap_used_bytes();
    uint64_t objects0 = object_count();

    /* A healthy process runs for ~400 ms while the faulting ones come and go. */
    const char *sargv[3] = { "/bin/faultprog", "survive", NULL };
    int64_t survivor = usermode_spawn_async("/bin/faultprog", 2, sargv, -1, NULL, 0, 0);
    ok &= ipctest_check(survivor > 0, "a healthy neighbour process starts");

    for (int i = 0; i < ncases; i++) {
        int64_t status = faulttest_run(cases[i].mode);
        if (status != cases[i].status) {
            kprintf("  %s: exit status %lld, expected %lld\n", cases[i].mode,
                    (long long)status, (long long)cases[i].status);
        }
        ok &= ipctest_check(status == cases[i].status, cases[i].what);

        /* It must have died where the program put it, not somewhere else: a process whose
         * address space was damaged while it was being built dies at the wrong address. */
        uint64_t vec, cr2;
        usermode_last_fault(&vec, &cr2);
        bool where = vec + USERMODE_FAULT_STATUS_BASE == (uint64_t)cases[i].status;
        if (strcmp(cases[i].mode, "null") == 0) where &= cr2 == 0;
        if (strcmp(cases[i].mode, "kernelread") == 0) where &= cr2 == 0xFFFFFFFF80000000ULL;
        if (strcmp(cases[i].mode, "stack") == 0) where &= cr2 < 0x800000ULL && cr2 >= 0x700000ULL;
        if (!where) kprintf("  %s: vector %llu cr2 %p\n", cases[i].mode, (unsigned long long)vec, (uintptr_t)cr2);
        ok &= ipctest_check(where, cases[i].loc);
    }

    int64_t sstatus = survivor > 0 ? usermode_wait((uint32_t)survivor) : -1;
    ok &= ipctest_check(sstatus == 0, "the healthy neighbour finished normally despite the crashes");
    ok &= ipctest_check(faulttest_run("ok") == 0, "a new process runs normally after the crashes");
    thread_reap();
    kprintf("  frames allocated: %llu before, %llu after\n", (unsigned long long)frames0,
            (unsigned long long)pmm_allocated_frames());
    ok &= ipctest_check(pmm_allocated_frames() <= frames0 + 2,
                        "crashed processes freed their pages (no frame growth)");
    ok &= ipctest_check(heap_used_bytes() <= heap0 + 4096 && object_count() == objects0,
                        "crashed processes leaked no heap or objects");
    ok &= ipctest_check(heap_check() == 0, "the kernel heap is intact");
    ok &= ipctest_check(!usermode_is_active(), "no process is left marked as running");
    console_write(ok ? "faulttest: PASS\n" : "faulttest: FAIL\n");
}

static void cmd_captest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Capability self-test\n");

    uint64_t before = object_count();
    g_objtest_destroyed = 0;
    handle_table_t table;
    handle_table_init(&table);
    object_t *target = object_create(OBJECT_TYPE_EVENT, 0, objtest_destroy);
    if (target == NULL) {
        console_write("  create target object: FAILED\n");
        console_write("  M6 capability self-test: FAIL\n");
        return;
    }
    handle_t source = handle_create(&table, target,
        OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE |
        OBJECT_RIGHT_INSPECT);
    object_release(target);
    bool ok = objtest_check(source != 0, "create source object handle");

    handle_t cap = capability_create(&table, source,
                                     OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE);
    handle_t child = capability_derive(&table, cap, OBJECT_RIGHT_READ);
    bool overgrant_rejected = capability_derive(&table, child,
                                                OBJECT_RIGHT_WRITE) == 0 &&
        capability_create(&table, source, OBJECT_RIGHT_CONTROL) == 0;
    ok &= objtest_check(cap != 0 && child != 0,
                        "create capability and derive reduced rights");
    ok &= objtest_check(overgrant_rejected,
                        "reject capability rights enlargement");
    ok &= objtest_check(capability_create(&table, source, 0) == 0,
                        "reject capability creation with zero rights");

    bool allows_write = capability_allows(&table, cap, OBJECT_RIGHT_WRITE,
                                          OBJECT_TYPE_EVENT);
    bool allows_insufficient = !capability_allows(&table, child,
                                                   OBJECT_RIGHT_WRITE, OBJECT_TYPE_NONE);
    ok &= objtest_check(allows_write && allows_insufficient,
                        "capability_allows checks granted rights and target type");

    object_t *resolved = capability_resolve(&table, cap, OBJECT_RIGHT_WRITE,
                                           OBJECT_TYPE_EVENT);
    bool resolve_ok = resolved != NULL;
    if (resolved != NULL) object_release(resolved);
    object_t *forbidden = capability_resolve(&table, child, OBJECT_RIGHT_WRITE,
                                             OBJECT_TYPE_NONE);
    object_t *wrong_type = capability_resolve(&table, cap, OBJECT_RIGHT_READ,
                                              OBJECT_TYPE_CHANNEL);
    ok &= objtest_check(resolve_ok && forbidden == NULL && wrong_type == NULL,
                        "enforce granted rights and target type");
    if (forbidden != NULL) object_release(forbidden);
    if (wrong_type != NULL) object_release(wrong_type);
    ok &= objtest_check(!capability_revoke(&table, child),
                        "derived capability cannot revoke its parent");

    bool revoked = capability_revoke(&table, cap);
    ok &= objtest_check(revoked && capability_is_revoked(&table, child) &&
                        capability_resolve(&table, cap, OBJECT_RIGHT_READ,
                                           OBJECT_TYPE_NONE) == NULL &&
                        capability_resolve(&table, child, OBJECT_RIGHT_READ,
                                           OBJECT_TYPE_NONE) == NULL,
                        "revoke parent and invalidate every descendant");
    ok &= objtest_check(!capability_revoke(&table, cap),
                        "reject revoking an already-revoked capability");
    ok &= objtest_check(!capability_allows(&table, cap, OBJECT_RIGHT_READ,
                                           OBJECT_TYPE_NONE),
                        "capability_allows rejects revoked capabilities");
    ok &= objtest_check(capability_derive(&table, cap, OBJECT_RIGHT_READ) == 0,
                        "reject derivation from a revoked parent");

    object_t *missing = capability_resolve(&table, 0x7fffffffu, OBJECT_RIGHT_READ,
                                          OBJECT_TYPE_NONE);
    ok &= objtest_check(missing == NULL,
                        "resolve rejects missing capability handles");
    ok &= objtest_check(!capability_allows(&table, 0x7fffffffu, OBJECT_RIGHT_READ,
                                           OBJECT_TYPE_NONE),
                        "capability_allows rejects missing capability handles");

    handle_table_close_all(&table);
    ok &= objtest_check(object_count() == before && g_objtest_destroyed == 1,
                        "release capabilities and target at final close");
    console_write(ok ? "  M6 capability self-test: PASS\n"
                     : "  M6 capability self-test: FAIL\n");
}

static void cmd_ticks(int argc, char **argv) {
    (void)argc;
    (void)argv;
    kprintf("PIT timer: %u Hz, %llu ticks, %llu ms\n",
            pit_hz(),
            (unsigned long long)pit_ticks(),
            (unsigned long long)pit_uptime_ms());
}

static void cmd_swint(int argc, char **argv) {
    (void)argc;
    (void)argv;
    uint64_t before = pit_ticks();
    __asm__ volatile("int $32"); /* software-trigger vector 32 (IRQ0) */
    kprintf("software int $32: ticks %llu -> %llu\n",
            (unsigned long long)before, (unsigned long long)pit_ticks());
}

static void cmd_pitcount(int argc, char **argv) {
    (void)argc;
    (void)argv;
    outb(0x43, 0x00); /* latch channel 0 */
    uint8_t l1 = inb(0x40), h1 = inb(0x40);
    for (volatile int i = 0; i < 3000000; i++) {
    }
    outb(0x43, 0x00);
    uint8_t l2 = inb(0x40), h2 = inb(0x40);
    kprintf("PIT channel 0 counter: %u -> %u\n",
            (unsigned)(l1 | (h1 << 8)), (unsigned)(l2 | (h2 << 8)));
}

static void cmd_fault(int argc, char **argv) {
    (void)argc;
    (void)argv;
    kprintf("Triggering a deliberate page fault (null dereference)...\n");
    volatile uint64_t *null = (volatile uint64_t *)0;
    *null = 1;
    kprintf("unreachable\n");
}

static void cmd_uptime(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!time_available()) {
        console_write("Clock unavailable (TSC calibration failed).\n");
        return;
    }
    uint64_t ms = time_uptime_ms();
    console_write("Up ");
    print_u64(ms / 1000);
    console_write(".");
    print_u64((ms % 1000) / 100);
    console_write(" seconds (");
    print_u64(ms);
    console_write(" ms)\n");
}

/* One calc in CALC_MEME_ODDS, chosen at random, sums 9 + 10 as 21 and says so.
 * The random source is the CPU timestamp counter's low bits: it changes every
 * cycle, so the moment the command runs is effectively random. */
#define CALC_MEME_ODDS 4u

static void cmd_calc(int argc, char **argv) {
    if (argc != 4) {
        console_write("usage: calc <number> <+|-|*|/|%> <number>\n");
        return;
    }
    uint64_t a, b;
    if (!parse_u64(argv[1], &a) || !parse_u64(argv[3], &b)) {
        console_set_fg(CONSOLE_RED);
        console_write("calc: operands must be non-negative integers\n");
        console_reset_color();
        return;
    }
    char op = argv[2][0];
    uint64_t result;
    bool meme = false;
    switch (op) {
        case '+':
            result = a + b;
            if (a == 9 && b == 10 && (time_tsc() >> 4) % CALC_MEME_ODDS == 0) {
                result = 21;
                meme = true;
            }
            break;
        case '-':
            if (b > a) {
                console_write("calc: negative results are not supported\n");
                return;
            }
            result = a - b;
            break;
        case '*': result = a * b; break;
        case '/':
            if (b == 0) {
                console_write("calc: division by zero\n");
                return;
            }
            result = a / b;
            break;
        case '%':
            if (b == 0) {
                console_write("calc: division by zero\n");
                return;
            }
            result = a % b;
            break;
        default:
            console_write("calc: unknown operator\n");
            return;
    }
    print_u64(a);
    console_putc(' ');
    console_putc(op);
    console_putc(' ');
    print_u64(b);
    console_write(" = ");
    console_set_fg(CONSOLE_BRIGHT_GREEN);
    print_u64(result);
    console_reset_color();
    console_putc('\n');
    if (meme) {
        console_set_fg(CONSOLE_RED);
        console_write("you stupid\n");
        console_reset_color();
    }
}

static void cmd_usermode(int argc, char **argv) {
    (void)argc;
    (void)argv;
    int64_t status = usermode_run_test();
    if (status < 0) {
        console_write("usermode: could not set up a user process\n");
        return;
    }
    console_write("usermode: ring 3 exited with status ");
    console_write_dec((uint64_t)status);
    console_putc('\n');
}

/* Start the userland shell (a ring-3 ELF) in its own process. Type `exit` in it
 * to return to the kernel shell. */
static void cmd_usershell(int argc, char **argv) {
    (void)argc;
    (void)argv;
    int64_t status = usermode_run_user_shell();
    if (status == -2) {
        console_write("usershell: the embedded image is not a loadable ELF\n");
        return;
    }
    if (status < 0) {
        console_write("usershell: could not set up a user process\n");
        return;
    }
    console_write("usershell: ring 3 exited with status ");
    console_write_dec((uint64_t)status);
    console_putc('\n');
}

/* Start the system init process in ring 3. */
static void cmd_init(int argc, char **argv) {
    (void)argc;
    (void)argv;
    const char *init_argv[] = { "/bin/init", NULL };
    int64_t status = usermode_spawn("/bin/init", 1, init_argv);
    if (status < 0) {
        console_write("init: could not run /bin/init (is /bin installed?)\n");
        return;
    }
    console_write("init: ring 3 exited with status ");
    console_write_dec((uint64_t)status);
    console_putc('\n');
}

/* exec <path> [args...]: run a program from the root and wait for it. */
/* desktop: the Windows 98-style graphical desktop. Returns to the text shell when
 * the user chooses Shut Down (or presses Esc). */
/* log            print the recent kernel events, oldest first
 * log clear      forget the events recorded so far
 * log serial on|off   echo every event to the serial console as it happens */
/* nslookup NAME: resolve a host name with the DNS server (10.0.2.3 under QEMU). */
static void cmd_nslookup(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: nslookup <name>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("nslookup: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint8_t ip[4];
    int r = net_dns_resolve(argv[1], ip, 3000);
    if (r == NET_DNS_OK) {
        kprintf("%s is %u.%u.%u.%u\n", argv[1], ip[0], ip[1], ip[2], ip[3]);
    } else if (r == NET_DNS_NOTFOUND) {
        kprintf("nslookup: %s: not found\n", argv[1]);
    } else if (r == NET_DNS_SERVFAIL) {
        kprintf("nslookup: %s: the DNS server failed (rcode %d)\n", argv[1], net_dns_last_rcode());
    } else {
        const uint8_t *s = net_dns_server();
        kprintf("nslookup: no answer from %u.%u.%u.%u\n", s[0], s[1], s[2], s[3]);
    }
}

/* dhcp: ask for a lease. On success the interface uses the lease's address and routes. */
static void cmd_dhcp(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!net_ready()) {
        kprintf("dhcp: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    dhcp_lease_t l;
    if (!net_dhcp_configure(6000, &l)) {
        kprintf("dhcp: no lease (no DHCP server answered)\n");
        return;
    }
    kprintf("dhcp: lease %u.%u.%u.%u mask %u.%u.%u.%u router %u.%u.%u.%u dns %u.%u.%u.%u server %u.%u.%u.%u, %u s\n",
            l.ip[0], l.ip[1], l.ip[2], l.ip[3], l.mask[0], l.mask[1], l.mask[2], l.mask[3],
            l.router[0], l.router[1], l.router[2], l.router[3], l.dns[0], l.dns[1], l.dns[2], l.dns[3],
            l.server[0], l.server[1], l.server[2], l.server[3], l.lease_seconds);
}

/* gpu: list the display outputs the virtio-gpu device reports. */
static void cmd_gpu(int argc, char **argv) {
    (void)argc;
    (void)argv;
    uint32_t n = virtio_gpu_scanout_count();
    if (n == 0) {
        kprintf("gpu: no virtio-gpu device ready (QEMU: -device virtio-gpu-pci)\n");
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w = 0, h = 0;
        bool on = false;
        if (!virtio_gpu_scanout(i, &w, &h, &on)) continue;
        if (on) kprintf("gpu: scanout %u: %ux%u\n", i, w, h);
        else kprintf("gpu: scanout %u: off\n", i);
    }
}

/* pci: every PCI function the firmware left us, with its IDs, class and BAR0. Used to find
 * a device's real vendor and device IDs (for example the Air's GSPI controller) before a driver
 * matches on them. Empty slots (vendor 0xFFFF) are skipped; functions 1-7 are only probed on
 * multi-function devices. */
static void cmd_pci(int argc, char **argv) {
    (void)argc;
    (void)argv;
    unsigned shown = 0;
    for (unsigned bus = 0; bus < 256; bus++) {
        for (unsigned dev = 0; dev < 32; dev++) {
            uint32_t first = pci_config_read32((uint8_t)bus, (uint8_t)dev, 0, 0);
            if ((first & 0xFFFFu) == 0xFFFFu) continue;
            uint32_t hdr = pci_config_read32((uint8_t)bus, (uint8_t)dev, 0, 0x0C);
            unsigned nfn = (hdr & 0x00800000u) ? 8u : 1u;
            for (unsigned fn = 0; fn < nfn; fn++) {
                uint32_t id = pci_config_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0);
                if ((id & 0xFFFFu) == 0xFFFFu) continue;
                uint32_t cls = pci_config_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x08);
                uint32_t bar0 = pci_config_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x10);
                kprintf("pci %02x:%02x.%u  %04x:%04x  class %02x/%02x  prog_if %02x  bar0 0x%08x\n",
                        bus, dev, fn, id & 0xFFFFu, id >> 16, (cls >> 24) & 0xFFu,
                        (cls >> 16) & 0xFFu, (cls >> 8) & 0xFFu, bar0);
                shown++;
            }
        }
    }
    if (shown == 0) kprintf("pci: no devices found (is the PCI config port available?)\n");
}

/* topcase: a read-only probe of the Apple top-case keyboard on the GSPI bus. It clocks one
 * 256-byte frame out and reports the bytes and whether the CRC matches. Writes nothing. */
static void cmd_topcase(int argc, char **argv) {
    (void)argc;
    (void)argv;
    topcase_probe_t p;
    int st = topcase_probe(&p);
    if (st != 0) {
        kprintf("topcase: probe did not run: %s\n", spi_status_name((spi_status_t)st));
        return;
    }
    kprintf("topcase: read 256 bytes: %u zero, %u 0xFF\n", (unsigned)p.zeros, (unsigned)p.ones);
    kprintf("topcase: head");
    for (unsigned i = 0; i < 16u; i++) kprintf(" %02x", (unsigned)p.head[i]);
    kprintf("\n");
    kprintf("topcase: crc stored 0x%04x, computed 0x%04x, %s\n", (unsigned)p.crc_stored,
            (unsigned)p.crc_computed, p.crc_stored == p.crc_computed ? "MATCH" : "no match");
}

/* xhci: the xHCI controller found by discovery (read-only). */
/* tcplisten PORT: wait for one TCP connection, read a line, answer "helix: <line>" and
 * close. Tests the passive open: run it, then connect to the port from the host. */
static void cmd_tcplisten(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: tcplisten <port>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("tcplisten: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint32_t port = 0;
    for (const char *p = argv[1]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') { port = 0; break; }
        port = port * 10 + (uint32_t)(*p - '0');
        if (port > 65535u) break;
    }
    if (port == 0 || port > 65535u) {
        kprintf("tcplisten: bad port %s\n", argv[1]);
        return;
    }
    int listener = net_tcp_listen((uint16_t)port);
    if (listener < 0) {
        kprintf("tcplisten: could not listen on port %u\n", port);
        return;
    }
    kprintf("tcplisten: listening on port %u\n", port);
    int conn = net_tcp_accept(listener, 30000);
    if (conn < 0) {
        kprintf("tcplisten: no connection on port %u within 30 seconds\n", port);
        net_tcp_unlisten(listener);
        return;
    }
    kprintf("tcplisten: accepted a connection on port %u\n", port);

    uint8_t line[256];
    int n = net_tcp_recv(conn, line, sizeof line, 5000);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
    if (n <= 0) {
        kprintf("tcplisten: the peer sent no data\n");
        net_tcp_close(conn);
        net_tcp_unlisten(listener);
        return;
    }
    static const char prefix[] = "helix: ";
    uint8_t reply[sizeof prefix - 1 + sizeof line + 1];
    uint32_t rn = 0;
    for (uint32_t i = 0; i < sizeof prefix - 1; i++) reply[rn++] = (uint8_t)prefix[i];
    for (int i = 0; i < n; i++) reply[rn++] = line[i];
    reply[rn++] = '\n';
    if (net_tcp_send(conn, reply, rn, 3000) < 0) {
        kprintf("tcplisten: could not send the reply\n");
    } else {
        kprintf("tcplisten: replied with %u bytes\n", rn);
    }
    net_tcp_close(conn);
    net_tcp_unlisten(listener);
}

/* tcpsink PORT: accept one connection and read until the peer closes. Prints the byte
 * count and byte sum, so a host can check that every byte arrived, and how many loss
 * recoveries ran during this transfer. */
static void cmd_tcpsink(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: tcpsink <port>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("tcpsink: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint32_t port = 0;
    for (const char *p = argv[1]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') { port = 0; break; }
        port = port * 10 + (uint32_t)(*p - '0');
        if (port > 65535u) break;
    }
    if (port == 0 || port > 65535u) {
        kprintf("tcpsink: bad port %s\n", argv[1]);
        return;
    }
    uint32_t fast_before = 0, timeouts_before = 0;
    uint32_t dup_before = 0;
    net_tcp_stats(&fast_before, &timeouts_before, &dup_before);
    int listener = net_tcp_listen((uint16_t)port);
    if (listener < 0) {
        kprintf("tcpsink: could not listen on port %u\n", port);
        return;
    }
    kprintf("tcpsink: listening on port %u\n", port);
    int conn = net_tcp_accept(listener, 30000);
    if (conn < 0) {
        kprintf("tcpsink: no connection on port %u within 30 seconds\n", port);
        net_tcp_unlisten(listener);
        return;
    }
    uint8_t buf[512];
    uint32_t total = 0;
    uint32_t sum = 0;
    for (;;) {
        int n = net_tcp_recv(conn, buf, sizeof buf, 10000);
        if (n <= 0) break;            /* 0: the peer closed after its last byte; -1: stalled */
        for (int i = 0; i < n; i++) sum += buf[i];
        total += (uint32_t)n;
    }
    net_tcp_close(conn);
    net_tcp_unlisten(listener);
    uint32_t fast_after = 0, timeouts_after = 0;
    uint32_t dup_after = 0;
    net_tcp_stats(&fast_after, &timeouts_after, &dup_after);
    kprintf("tcpsink: received %u bytes, sum %u\n", total, sum);
    kprintf("tcpsink: fast_retransmits=%u timeouts=%u dup_acks=%u\n",
            fast_after - fast_before, timeouts_after - timeouts_before, dup_after - dup_before);
}

/* netdrop N: test hook. Do not send every Nth outgoing TCP data segment (0 turns it off).
 * QEMU does not lose packets, so this creates the loss that recovery repairs. */
static void cmd_netdrop(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: netdrop <n>   (0 turns the test drop off)\n");
        return;
    }
    /* netdrop applies to outgoing data only: the tcpsend test sends, so this is its loss. */
    uint32_t n = 0;
    for (const char *p = argv[1]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9' || n > 100000u) { kprintf("netdrop: bad count %s\n", argv[1]); return; }
        n = n * 10 + (uint32_t)(*p - '0');
    }
    net_tcp_set_drop_every(n);
    if (n == 0) kprintf("netdrop: off\n");
    else kprintf("netdrop: not sending every %uth outgoing data segment\n", n);
}

/* tcpsend IP PORT COUNT: connect, send COUNT bytes of a fixed pattern, close. Prints the
 * byte count, the byte sum and this transfer's loss-recovery counters. With netdrop on,
 * this is Helix as the sender under loss, which is what fast retransmit repairs. */
static uint8_t g_send_pattern[65536];

static void cmd_tcpsend(int argc, char **argv) {
    if (argc < 4) {
        kprintf("usage: tcpsend <a.b.c.d> <port> <count>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("tcpsend: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint8_t ip[4];
    if (!net_parse_ip(argv[1], ip)) {
        kprintf("tcpsend: %s is not an IPv4 address\n", argv[1]);
        return;
    }
    uint32_t port = 0;
    for (const char *p = argv[2]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') { port = 0; break; }
        port = port * 10 + (uint32_t)(*p - '0');
        if (port > 65535u) break;
    }
    if (port == 0 || port > 65535u) {
        kprintf("tcpsend: bad port %s\n", argv[2]);
        return;
    }
    uint32_t count = 0;
    for (const char *p = argv[3]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9' || count > 65536u) { count = 0; break; }
        count = count * 10 + (uint32_t)(*p - '0');
    }
    if (count == 0 || count > 65536u) {
        kprintf("tcpsend: count must be 1 to 65536\n");
        return;
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < count; i++) {
        g_send_pattern[i] = (uint8_t)((i * 7u + 3u) & 0xFFu);
        sum += g_send_pattern[i];
    }

    uint32_t fast_before = 0, timeouts_before = 0;
    uint32_t dup_before = 0;
    net_tcp_stats(&fast_before, &timeouts_before, &dup_before);
    int conn = net_tcp_connect(ip, (uint16_t)port, 5000);
    if (conn < 0) {
        kprintf("tcpsend: connect to %s:%u failed\n", argv[1], port);
        return;
    }
    int sent = net_tcp_send(conn, g_send_pattern, count, 30000);
    net_tcp_close(conn);
    uint32_t fast_after = 0, timeouts_after = 0;
    uint32_t dup_after = 0;
    net_tcp_stats(&fast_after, &timeouts_after, &dup_after);
    if (sent < 0) kprintf("tcpsend: send failed\n");
    else kprintf("tcpsend: sent %u bytes, sum %u\n", count, sum);
    kprintf("tcpsend: fast_retransmits=%u timeouts=%u dup_acks=%u\n",
            fast_after - fast_before, timeouts_after - timeouts_before, dup_after - dup_before);
}

static bool fat_ls_cb(void *ctx, const fat32_entry_t *e) {
    (void)ctx;
    kprintf("%c %u %s\n", e->is_dir ? 'd' : 'f', e->size, e->name);
    return false;
}

/* fat <device> info | ls [path] | cat <path> | sum <path>
 * Read-only access to a FAT32 volume that starts at sector 0 of a block device (for
 * example `fat sata1 ls /`). Each call mounts and unmounts the volume. See docs/21-fat32.md. */
static void cmd_fat(int argc, char **argv) {
    if (argc < 3) {
        kprintf("usage: fat <device> info | ls [path] | cat <path> | sum <path>\n");
        return;
    }
    block_device_t *dev = block_device_find(argv[1]);
    if (dev == NULL) {
        kprintf("fat: no block device named %s (the disk command lists them)\n", argv[1]);
        return;
    }
    fat32_fs_t *fs = fat32_mount(dev, 0);
    if (fs == NULL) {
        kprintf("fat: %s is not a FAT32 volume (%s)\n", argv[1], fat32_mount_error());
        return;
    }
    const char *sub = argv[2];
    if (strcmp(sub, "info") == 0) {
        uint32_t bps = 0, spc = 0, clusters = 0, free_clusters = 0;
        fat32_info(fs, &bps, &spc, &clusters, &free_clusters);
        kprintf("fat32: label %s, %u bytes per sector, %u sectors per cluster, %u clusters, %u free\n",
                fat32_label(fs), bps, spc, clusters, free_clusters);
    } else if (strcmp(sub, "ls") == 0) {
        const char *path = argc > 3 ? argv[3] : "/";
        if (!fat32_list(fs, path, fat_ls_cb, NULL)) {
            kprintf("fat: %s is not a directory, or was not found\n", path);
        }
    } else if (strcmp(sub, "cat") == 0 && argc > 3) {
        fat32_entry_t e;
        if (!fat32_stat(fs, argv[3], &e) || e.is_dir) {
            kprintf("fat: %s is not a file, or was not found\n", argv[3]);
        } else {
            uint8_t chunk[128];
            uint32_t shown = 0;
            while (shown < 4096) {
                int64_t n = fat32_read(fs, argv[3], shown, chunk, sizeof chunk);
                if (n <= 0) break;
                for (int64_t i = 0; i < n; i++) {
                    uint8_t ch = chunk[i];
                    kprintf("%c", (ch == '\n' || (ch >= 32 && ch < 127)) ? (char)ch : '.');
                }
                shown += (uint32_t)n;
            }
            if (e.size > shown) kprintf("\nfat: (output stops after %u of %u bytes)\n", shown, e.size);
        }
    } else if (strcmp(sub, "sum") == 0 && argc > 3) {
        fat32_entry_t e;
        if (!fat32_stat(fs, argv[3], &e) || e.is_dir) {
            kprintf("fat: %s is not a file, or was not found\n", argv[3]);
        } else {
            uint8_t chunk[512];
            uint64_t total = 0;
            uint32_t sum = 0;
            bool ok = true;
            for (;;) {
                int64_t n = fat32_read(fs, argv[3], total, chunk, sizeof chunk);
                if (n < 0) { ok = false; break; }
                if (n == 0) break;
                for (int64_t i = 0; i < n; i++) sum += chunk[i];
                total += (uint64_t)n;
            }
            if (ok) kprintf("fat: %s %u bytes, sum %u\n", argv[3], (uint32_t)total, sum);
            else kprintf("fat: read error in %s after %u bytes\n", argv[3], (uint32_t)total);
        }
    } else {
        kprintf("usage: fat <device> info | ls [path] | cat <path> | sum <path>\n");
    }
    fat32_unmount(fs);
}

static void disk_report(block_device_t *dev, const char *what, const char *what2, uint64_t blocks,
                        uint64_t block_size) {
    kprintf("%s: %s%s, %llu blocks of %u bytes (%llu MiB)\n", dev->name, what, what2, (unsigned long long)blocks,
            (unsigned)block_size, (unsigned long long)(blocks * block_size / (1024u * 1024u)));
    uint8_t sector[4096];
    if (block_size <= sizeof sector && block_device_read(dev, 0, sector, 1) == 1 && block_size >= 512) {
        /* The boot signature is the byte 0x55 at offset 510 then 0xAA at 511,
         * so print in file order to show it as 55aa. */
        kprintf("%s: sector 0 signature %02x%02x\n", dev->name, sector[510], sector[511]);
    } else {
        kprintf("%s: could not read sector 0\n", dev->name);
    }
}

static void cmd_disk(int argc, char **argv) {
    (void)argc;
    (void)argv;
    int n = ahci_disk_count();
    int u = usb_storage_disk_count();
    if (n == 0 && u == 0) {
        kprintf("disk: no SATA or USB disk found\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        const ahci_disk_t *d = ahci_disk(i);
        disk_report(d->dev, d->model, "", d->sectors, 512);
    }
    for (int i = 0; i < u; i++) {
        const usb_disk_t *d = usb_storage_disk(i);
        kprintf("%s: USB %s %s\n", d->dev->name, d->vendor, d->product);
        disk_report(d->dev, "", "", d->block_count, d->block_size);
    }
}


/* input / input selftest — the input subsystem (docs/34-input-subsystem.md).
 *   input            list the registered input devices and their counters
 *   input selftest   exercise registration, events, rights, overflow, removal and object lifetime
 *                    with virtual devices; does not touch real hardware devices' queues */
static int g_input_fail;

static void input_check(bool ok, const char *label) {
    kprintf("input selftest: %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_input_fail = 1;
}

static const char *input_type_name(input_device_type_t t) {
    switch (t) {
    case INPUT_DEVICE_KEYBOARD: return "keyboard";
    case INPUT_DEVICE_MOUSE:    return "mouse";
    case INPUT_DEVICE_TOUCHPAD: return "touchpad";
    case INPUT_DEVICE_GAMEPAD:  return "gamepad";
    }
    return "?";
}

static const char *input_bus_name(input_bus_t b) {
    switch (b) {
    case INPUT_BUS_VIRTUAL: return "virtual";
    case INPUT_BUS_PS2:     return "ps2";
    case INPUT_BUS_USB:     return "usb";
    case INPUT_BUS_SPI:     return "spi";
    }
    return "?";
}

static void input_list(void) {
    unsigned n = input_device_count();
    kprintf("input: %u device(s)\n", n);
    for (unsigned i = 0; i < n; i++) {
        object_t *dev = input_device_at(i);
        input_device_status_t st;
        if (dev == NULL || !input_device_status(dev, &st)) { if (dev) object_release(dev); continue; }
        kprintf("  [%u] %s: %s on %s, id %04x:%04x, caps%s%s%s, pending %u, dropped %u, rejected %u, published %llu\n",
                i, st.info.name, input_type_name(st.info.type), input_bus_name(st.info.bus),
                (unsigned)st.info.vendor, (unsigned)st.info.product,
                (st.info.caps & INPUT_CAP_KEYS) ? " keys" : "",
                (st.info.caps & INPUT_CAP_REL) ? " rel" : "",
                (st.info.caps & INPUT_CAP_BUTTONS) ? " buttons" : "",
                st.pending, st.dropped, st.rejected, (unsigned long long)st.published);
        object_release(dev);
    }
}

static void input_selftest(void) {
    g_input_fail = 0;
    uint64_t objects_before = object_count();
    unsigned devices_before = input_device_count();
    handle_table_t *kt = object_kernel_handles();

    input_device_info_t bad = { .type = INPUT_DEVICE_KEYBOARD, .bus = INPUT_BUS_VIRTUAL, .caps = 0, .name = "bad" };
    input_check(input_device_create(&bad) == NULL, "a device with no capabilities is refused");
    bad.caps = INPUT_CAP_KEYS; bad.name[0] = '\0';
    input_check(input_device_create(&bad) == NULL, "a device with no name is refused");
    input_check(input_device_create(NULL) == NULL, "a NULL description is refused");

    input_device_info_t ki = { .type = INPUT_DEVICE_KEYBOARD, .bus = INPUT_BUS_VIRTUAL, .caps = INPUT_CAP_KEYS, .name = "selftest keyboard" };
    input_device_info_t mi = { .type = INPUT_DEVICE_MOUSE, .bus = INPUT_BUS_VIRTUAL, .caps = INPUT_CAP_REL | INPUT_CAP_BUTTONS, .name = "selftest mouse" };
    object_t *kb = input_device_create(&ki);
    object_t *ms = input_device_create(&mi);
    input_check(kb != NULL && ms != NULL, "create a keyboard and a mouse (a real object is returned)");
    if (kb == NULL || ms == NULL) { kprintf("input selftest: FAIL\n"); return; }
    input_check(input_device_count() == devices_before + 2u, "both devices are registered");

    handle_t rd = handle_create(kt, kb, OBJECT_RIGHT_READ);
    handle_t wr = handle_create(kt, kb, OBJECT_RIGHT_WRITE);
    input_check(rd != 0 && wr != 0, "handles to the keyboard with READ and with WRITE");

    input_event_t ev;
    input_check(!input_device_read(kb, &ev), "an empty device has no event to read");
    input_check(input_device_push(kb, INPUT_EV_KEY, 'a', 1) && input_device_push(kb, INPUT_EV_KEY, 'a', 0), "push a press and a release");
    input_check(input_device_read_handle(kt, rd, &ev) && ev.type == INPUT_EV_KEY && ev.code == 'a' && ev.value == 1, "the press is read first, through a READ handle");
    input_check(input_device_read_handle(kt, rd, &ev) && ev.code == 'a' && ev.value == 0, "the release follows, in order");
    input_check(!input_device_read_handle(kt, rd, &ev), "the queue is empty once consumed");
    input_check(!input_device_read_handle(kt, wr, &ev), "a handle without READ cannot read");
    input_check(!input_device_push_handle(kt, rd, INPUT_EV_KEY, 'b', 1), "a handle without WRITE cannot push");
    input_check(input_device_push_handle(kt, wr, INPUT_EV_KEY, 'b', 1) && input_device_read(kb, &ev) && ev.code == 'b', "a WRITE handle can push");
    input_check(!input_device_push(kb, INPUT_EV_REL, INPUT_REL_X, 5), "a keyboard refuses movement events");
    input_check(!input_device_push(kb, INPUT_EV_BUTTON, 0, 1), "a keyboard refuses button events");
    input_device_status_t st;
    input_check(input_device_status(kb, &st) && st.rejected == 2u, "refused pushes are counted (2)");

    input_check(input_device_push(ms, INPUT_EV_REL, INPUT_REL_X, 3) && input_device_push(ms, INPUT_EV_REL, INPUT_REL_X, 4), "push two movements");
    input_check(input_device_read(ms, &ev) && ev.type == INPUT_EV_REL && ev.value == 7 && !input_device_read(ms, &ev), "consecutive movements merge into one event of 7");
    input_check(input_device_push(ms, INPUT_EV_BUTTON, 0, 1) && input_device_status(ms, &st) && st.buttons == 1u, "a button press sets the button state");
    input_check(input_device_push(ms, INPUT_EV_BUTTON, 0, 0) && input_device_status(ms, &st) && st.buttons == 0u, "the release clears it");
    input_check(!input_device_push(ms, INPUT_EV_KEY, 'x', 1), "a mouse refuses key events");
    input_device_status(ms, &st);
    unsigned drained = 0;
    while (input_device_read(ms, &ev)) drained++;
    input_check(drained == 2u, "the two button events were queued for reading");

    /* Overflow: the queue keeps the oldest events and counts what it dropped. */
    unsigned accepted = 0;
    for (unsigned i = 0; i < 100u; i++) if (input_device_push(kb, INPUT_EV_KEY, 'k', i & 1u)) accepted++;
    input_check(input_device_status(kb, &st) && st.pending == accepted && st.dropped == 100u - accepted && accepted == INPUT_QUEUE_CAP - 1u,
                "a flood fills the queue (63) and the rest are counted as dropped");
    while (input_device_read(kb, &ev)) { }

    /* The common consumer: input_next_key sees events from any keyboard device. */
    keyboard_event_t key;
    input_device_push(kb, INPUT_EV_KEY, 'q', 1);
    bool got = false;
    for (int i = 0; i < 8 && !got; i++) got = input_next_key(&key) && key.key == 'q' && key.pressed;
    input_check(got, "input_next_key delivers a virtual keyboard's event to a consumer");
    input_pointer_t ptr;
    input_device_push(ms, INPUT_EV_REL, INPUT_REL_X, -2);
    input_device_push(ms, INPUT_EV_REL, INPUT_REL_Y, 9);
    input_device_push(ms, INPUT_EV_BUTTON, 1, 1);
    input_check(input_next_pointer(&ptr) && ptr.dx == -2 && ptr.dy == 9 && (ptr.buttons & 2u), "input_next_pointer reports movement and the right button");
    input_device_push(ms, INPUT_EV_BUTTON, 1, 0);
    input_next_pointer(&ptr);

    /* Removal and lifetime. */
    input_device_push(kb, INPUT_EV_KEY, 'z', 1);
    input_check(input_device_remove(kb), "remove the keyboard");
    input_check(!input_device_remove(kb), "removing it twice is refused");
    input_check(input_device_count() == devices_before + 1u, "it left the registry");
    input_check(!input_device_push(kb, INPUT_EV_KEY, 'y', 1), "a removed device refuses events");
    input_check(!input_device_read_handle(kt, rd, &ev), "and gives nothing to read, even through an old handle");
    input_check(handle_close(kt, rd) && handle_close(kt, wr), "close both handles");
    input_device_remove(ms);
    object_release(kb);
    object_release(ms);
    input_check(object_count() == objects_before, "every object created here is freed (no leak)");

    kprintf("input selftest: %s\n", g_input_fail ? "FAIL" : "PASS");
}

static void cmd_input(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "selftest") == 0) input_selftest();
    else input_list();
}

/* shm: report pages held by live shared-memory regions (SYS_SHM_CREATE, docs/33). The harness
 * runs it before and after /bin/shmtest to check the memory is freed. */
static void cmd_shm(int argc, char **argv) {
    /* The frame count is the allocator's own, so it also shows a region whose frames were never freed. */
    kprintf("shm[%s]: %llu pages in use, %llu frames allocated\n", argc > 1 ? argv[1] : "",
            (unsigned long long)device_shm_pages_in_use(), (unsigned long long)pmm_allocated_frames());
}

/* Start /bin/devtest with a device-region capability and wait for it. The kernel's own handle
 * table is where the capability starts; the child gets `rights` on it (a subset). Returns the
 * child's exit status, or -1 if it could not be started. */
/* Decimal text for a 64-bit value (the kernel has no snprintf). `buf` needs 21 bytes. */
static void devtest_dec(char *buf, uint64_t v) {
    char tmp[21];
    unsigned n = 0;
    do { tmp[n++] = (char)('0' + v % 10u); v /= 10u; } while (v != 0);
    for (unsigned i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
    buf[n] = 0;
}

/* The kernel-side table the grants start from (see devtest_run). */
static handle_table_t *grant_table(void) {
    static handle_table_t table;
    static bool ready;
    if (!ready) { handle_table_init(&table); ready = true; }
    return &table;
}

static int64_t devtest_run(object_t *region, uint32_t rights, const char *mode, const char *arg,
                           const char *arg2) {
    /* A table of its own: the shared kernel table can be full, and the grant should not depend on
     * what else the kernel is holding. */
    handle_table_t *kt = grant_table();
    handle_t h = handle_create(kt, region, OBJECT_RIGHT_ALL);
    if (h == 0) { kprintf("devtest: could not create the kernel-side handle\n"); return -1; }
    const char *argv[5] = { "/bin/devtest", mode, arg, arg2, NULL };
    int argc = arg2 != NULL ? 4 : (arg != NULL ? 3 : 2);
    int64_t pid = usermode_spawn_async_from("/bin/devtest", argc, argv, kt, &h, &rights, 1);
    int64_t status = -1;
    kprintf("devtest: spawned %s pid=%lld\n", mode, (long long)pid);
    if (pid > 0) status = usermode_wait((uint32_t)pid);
    handle_close(kt, h);
    return status;
}

/* devtest
 * Device capabilities (docs/29-device-capabilities.md): hands a ring-3 process a capability for
 * (a) the virtio-blk registers, read-only, (b) a RAM page, read-write, and (c) a RAM page,
 * read-only. The process maps them with SYS_DEVICE_MAP and checks what its rights allow. */
static void cmd_devtest(int argc, char **argv) {
    (void)argc; (void)argv;
    bool ok = true;

    uint64_t common;
    if (virtio_blk_common_phys(&common)) {
        object_t *r = device_region_create(common & ~0xFFFull, 4096, true);
        char off[16];
        /* The kernel has no snprintf; write the in-page offset (< 4096) in decimal by hand. */
        unsigned o = (unsigned)(common & 0xFFFull), n = 0;
        char tmp[8];
        do { tmp[n++] = (char)('0' + o % 10u); o /= 10u; } while (o != 0 && n < sizeof tmp);
        for (unsigned i = 0; i < n; i++) off[i] = tmp[n - 1 - i];
        off[n] = 0;
        int64_t st = r != NULL ? devtest_run(r, OBJECT_RIGHT_READ, "mmio", off, NULL) : -1;
        if (r != NULL) object_release(r);
        kprintf("devtest: mmio run %s (exit %lld)\n", st == 0 ? "PASS" : "FAIL", (long long)st);
        ok = ok && st == 0;
    } else {
        kprintf("devtest: no virtio-blk device, mmio run skipped\n");
    }

    uintptr_t frame = pmm_alloc_frame();
    if (frame == 0) { kprintf("devtest: no memory\n"); return; }
    uint64_t *ram = vmm_phys_to_virt(frame);
    memset(ram, 0, 4096);
    object_t *rw = device_region_create(frame, 4096, false);
    int64_t st = rw != NULL ? devtest_run(rw, OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE, "ram", NULL, NULL) : -1;
    if (rw != NULL) object_release(rw);
    bool seen = ram[0] == 0xC0FFEE0011223344ULL && ram[511] == 0x1234567890ABCDEFULL;
    kprintf("devtest: ram run %s (exit %lld), kernel sees the process's writes: %s\n",
            st == 0 ? "PASS" : "FAIL", (long long)st, seen ? "yes" : "NO");
    ok = ok && st == 0 && seen;

    memset(ram, 0, 4096);
    ram[0] = 0xABCDEF0102030405ULL;
    object_t *ro = device_region_create(frame, 4096, false);
    st = ro != NULL ? devtest_run(ro, OBJECT_RIGHT_READ, "ramro", NULL, NULL) : -1;
    if (ro != NULL) object_release(ro);
    bool untouched = ram[0] == 0xABCDEF0102030405ULL;
    kprintf("devtest: ramro run %s (exit %lld), data untouched: %s\n",
            st == 0 ? "PASS" : "FAIL", (long long)st, untouched ? "yes" : "NO");
    ok = ok && st == 0 && untouched;

    pmm_free_frame(frame);

    /* A DMA-style buffer: four physically contiguous pages, with INSPECT so the process may learn
     * the physical address (the address a device would be given). */
    uintptr_t dma = pmm_alloc_frames(4);
    if (dma != 0) {
        uint64_t *buf = vmm_phys_to_virt(dma);
        memset(buf, 0, 4 * 4096);
        object_t *d = device_region_create(dma, 4 * 4096, false);
        char phys_s[21], bytes_s[21];
        devtest_dec(phys_s, dma);
        devtest_dec(bytes_s, 4 * 4096);
        st = d != NULL ? devtest_run(d, OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_INSPECT,
                                     "dma", phys_s, bytes_s) : -1;
        if (d != NULL) object_release(d);
        bool both = buf[0] == 0xD0D0D0D000000001ULL && buf[2047] == 0xD0D0D0D000000002ULL;
        kprintf("devtest: dma run %s (exit %lld), kernel sees both ends of the buffer: %s\n",
                st == 0 ? "PASS" : "FAIL", (long long)st, both ? "yes" : "NO");
        ok = ok && st == 0 && both;
        pmm_free_frames(dma, 4);
    } else {
        kprintf("devtest: no contiguous memory for the dma run\n");
        ok = false;
    }
    kprintf("devtest: %s\n", ok ? "PASS" : "FAIL");
}

/* iotest
 * I/O-port capabilities (docs/39-port-io.md): grants /bin/iotest the CMOS index and data ports
 * (0x70-0x71), once read-write and once read-only, and refuses a range over the PIC. The kernel
 * reads the RTC year and month itself first, so the ring-3 reads can be compared with them. */
static int64_t iotest_run(object_t *ports, uint32_t rights, const char *mode, const char *a1, const char *a2) {
    handle_table_t *kt = grant_table();
    handle_t h = handle_create(kt, ports, OBJECT_RIGHT_ALL);
    if (h == 0) { kprintf("iotest: could not create the kernel-side handle\n"); return -1; }
    const char *argv[5] = { "/bin/iotest", mode, a1, a2, NULL };
    int argc = a2 != NULL ? 4 : (a1 != NULL ? 3 : 2);
    int64_t pid = usermode_spawn_async_from("/bin/iotest", argc, argv, kt, &h, &rights, 1);
    int64_t status = -1;
    if (pid > 0) status = usermode_wait((uint32_t)pid);
    handle_close(kt, h);
    return status;
}

static void cmd_iotest(int argc, char **argv) {
    (void)argc; (void)argv;
    bool ok = true;
    outb(0x70, 9);
    uint8_t year = inb(0x71);
    outb(0x70, 8);
    uint8_t month = inb(0x71);
    char ys[21], ms[21];
    devtest_dec(ys, year);
    devtest_dec(ms, month);

    object_t *r = ioport_object_create(0x70, 2);
    int64_t st = r != NULL ? iotest_run(r, OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE, "rw", ys, ms) : -1;
    kprintf("iotest: rw run %s (exit %lld)\n", st == 0 ? "PASS" : "FAIL", (long long)st);
    ok = ok && st == 0;
    st = r != NULL ? iotest_run(r, OBJECT_RIGHT_READ, "ro", NULL, NULL) : -1;
    kprintf("iotest: ro run %s (exit %lld)\n", st == 0 ? "PASS" : "FAIL", (long long)st);
    ok = ok && st == 0;
    if (r != NULL) object_release(r);

    /* The kernel keeps some ports for itself, whoever asks. */
    bool refused = ioport_object_create(0x20, 2) == NULL && ioport_object_create(0x1F, 4) == NULL &&
                   ioport_object_create(0x40, 4) == NULL && ioport_object_create(0xCF8, 8) == NULL &&
                   ioport_object_create(0xFFFF, 2) == NULL && ioport_object_create(0x70, 0) == NULL;
    kprintf("iotest: ranges over the PIC, PIT, PCI configuration, past 0xFFFF or empty are refused: %s\n",
            refused ? "ok" : "FAILED");
    ok = ok && refused;
    kprintf("iotest: %s\n", ok ? "PASS" : "FAIL");
}

/* rdrv
 * Run the virtio-blk driver in ring 3 (docs/30-ring3-driver.md) against the SECOND virtio-blk disk,
 * the one the kernel driver does not open. The kernel only finds the device, turns on its PCI
 * decoding and bus mastering, and grants two capabilities: the register BAR and a 4-page DMA
 * buffer. Everything else (reset, feature handshake, queue setup, requests) is done by /bin/vblkdrv. */
/* In service mode (`rsvc`) the driver also gets a channel handle and answers block requests from
 * the kernel shell instead of running its self-test. */
static int64_t rdrv_once(int mode);
static void rdrv_run(bool serve);

static void cmd_rdrv(int argc, char **argv) {
    (void)argc; (void)argv;
    rdrv_run(false);
}

/* The kernel side of the block-service protocol (see vblkdrv.c): one 64-bit word per message. */
static bool rsvc_request(channel_t *ch, uint64_t op, uint64_t lba, uint64_t *status) {
    return channel_send_timeout(ch, (op << 60) | lba, 5000) && channel_recv_timeout(ch, status, 5000);
}

static bool g_rsvc_quit_ok;

/* The registry name the driver publishes its channel under (vblkdrv.c SERVICE_NAME). */
#define RSVC_NAME "blk0"

/* Find the service the way any client does: by name. The driver registers after its handshake, so
 * poll for up to 10 s. Returns the channel with a reference held in *held (release it), or NULL. */
static channel_t *rsvc_lookup(object_t **held, uint32_t *rights) {
    for (int i = 0; i < 1000; i++) {
        object_t *o = service_lookup(RSVC_NAME, rights);
        if (o != NULL) {
            if (object_type(o) != OBJECT_TYPE_CHANNEL) { object_release(o); return NULL; }
            *held = o;
            return (channel_t *)object_payload(o);
        }
        thread_sleep_ms(10);
    }
    return NULL;
}

static bool rsvc_client(channel_t *ch) {
    bool ok = true;
    uint64_t st = 99, w;
    uint8_t want[512], got[512];
    memset(want, 0, sizeof want);
    memcpy(want, "HELIX-RING3-DRIVER-MARKER-0005", 30);
    for (int i = 32; i < 512; i++) want[i] = (uint8_t)((i * 5 + 3) % 251);

    bool a = rsvc_request(ch, 1, 5, &st) && st == 0;
    for (int i = 0; a && i < 64; i++) { a = channel_recv_timeout(ch, &w, 5000); memcpy(got + i * 8, &w, 8); }
    bool same = a && memcmp(got, want, 512) == 0;
    kprintf("rsvc: read sector 5 through the service returns the host's marker: %s\n", same ? "ok" : "FAILED");
    ok = ok && same;

    uint8_t pat[512];
    for (int i = 0; i < 512; i++) pat[i] = (uint8_t)((i * 13 + 1) % 247);
    a = rsvc_request(ch, 2, 20, &st) && st == 0;
    for (int i = 0; a && i < 64; i++) { memcpy(&w, pat + i * 8, 8); a = channel_send_timeout(ch, w, 5000); }
    a = a && channel_recv_timeout(ch, &st, 5000) && st == 0;
    kprintf("rsvc: write sector 20 through the service is acknowledged: %s\n", a ? "ok" : "FAILED");
    ok = ok && a;

    a = rsvc_request(ch, 1, 20, &st) && st == 0;
    for (int i = 0; a && i < 64; i++) { a = channel_recv_timeout(ch, &w, 5000); memcpy(got + i * 8, &w, 8); }
    same = a && memcmp(got, pat, 512) == 0;
    kprintf("rsvc: sector 20 reads back what was written: %s\n", same ? "ok" : "FAILED");
    ok = ok && same;

    a = rsvc_request(ch, 1, 5000000, &st) && st == 1;
    kprintf("rsvc: a read past the end of the disk is refused by the service: %s\n", a ? "ok" : "FAILED");
    ok = ok && a;
    a = rsvc_request(ch, 7, 5, &st) && st == 1;
    kprintf("rsvc: an unknown operation is refused: %s\n", a ? "ok" : "FAILED");
    ok = ok && a;

    a = rsvc_request(ch, 1, 5, &st) && st == 0;
    for (int i = 0; a && i < 64; i++) { a = channel_recv_timeout(ch, &w, 5000); memcpy(got + i * 8, &w, 8); }
    same = a && memcmp(got, want, 512) == 0;
    kprintf("rsvc: the service still works after the refusals: %s\n", same ? "ok" : "FAILED");
    ok = ok && same;

    a = rsvc_request(ch, 3, 0, &st) && st == 0;
    /* Not printed here: the driver prints its own closing lines right after it acks the quit, and
     * the two writers could interleave mid-line. rdrv_once prints this after the driver exits. */
    g_rsvc_quit_ok = a;
    return ok && a;
}

/* The client for the crash run: one good read, then the crash request. The driver dies instead of
 * answering, so the reply must time out (that is how a client notices a dead service). */
static bool rsvc_crash_client(channel_t *ch) {
    uint64_t st = 99, w;
    bool a = rsvc_request(ch, 1, 5, &st) && st == 0;
    for (int i = 0; a && i < 64; i++) a = channel_recv_timeout(ch, &w, 5000);
    kprintf("rsvc: before the crash the service answers a read: %s\n", a ? "ok" : "FAILED");
    bool sent = channel_send_timeout(ch, (4ull << 60), 5000);
    bool timed_out = sent && !channel_recv_timeout(ch, &st, 1500);
    kprintf("rsvc: the reply to the crash request never comes, the client times out: %s\n",
            timed_out ? "ok" : "FAILED");
    return a && timed_out;
}

/* rsvc recover: crash the driver on purpose, recover (stop the device's DMA, take the frames
 * back), then start a fresh driver and use it. Frames and objects are counted around each run. */
static void cmd_rsvc_recover(void) {
    /* One ordinary service run first: the first run grows the kernel's thread-stack pool and heap
     * (8 frames were seen), which is a one-off cost and not a leak. Counting starts after it. */
    (void)rdrv_once(1);
    uint64_t f0 = pmm_free_frame_count();
    uint64_t o0 = object_count();
    bool all = true;
    for (int round = 1; round <= 2; round++) {
        int64_t st1 = rdrv_once(2);
        uint64_t f1 = pmm_free_frame_count(), o1 = object_count();
        bool ok1 = st1 != 0 && st1 != -1 && f1 == f0 && o1 == o0;
        kprintf("rsvc: round %d: crashed run exited with status %lld, frames and objects back to the start: %s\n",
                round, (long long)st1, ok1 ? "ok" : "FAILED");
        if (f1 != f0) kprintf("rsvc: frames before %llu after %llu\n", (unsigned long long)f0, (unsigned long long)f1);
        int64_t st2 = rdrv_once(1);
        uint64_t f2 = pmm_free_frame_count(), o2 = object_count();
        bool ok2 = st2 == 0 && f2 == f0 && o2 == o0;
        kprintf("rsvc: round %d: the restarted driver serves the full client run, frames and objects unchanged: %s\n",
                round, ok2 ? "ok" : "FAILED");
        if (f2 != f0) kprintf("rsvc: frames before %llu after %llu\n", (unsigned long long)f0, (unsigned long long)f2);
        all = all && ok1 && ok2;
    }
    kprintf("rsvc: recovery %s\n", all ? "PASS" : "FAIL");
}

/* rust: say whether the Rust part is built in and run its self-test (docs/44-rust.md). */
static void cmd_rust(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!rust_enabled()) { kprintf("rust: not built (RUST=0)\n"); return; }
    uint32_t checks = 0;
    int failed = rust_selftest(&checks);
    kprintf("rust: %s (%u checks, %d failed)\n", failed == 0 ? "PASS" : "FAIL", (unsigned)checks, failed);
}

/* ---- rsvc supervise: a supervisor that restarts the block driver by itself --------------------
 * The shell commands above start the driver by hand each time. Here one `sup_t` owns the driver's
 * capabilities and process; a client call that gets no reply makes the supervisor decide what
 * happened and, if the driver died, recover the device, start a new one and retry (docs/45).
 * How it decides: a dead spawn-started driver's name is dropped by the kernel, a hung driver's name
 * stays registered. Dead -> restart (within a budget). Hung -> report it: there is no kill call
 * yet, so a hung driver cannot be stopped. Hand-written glue; it repeats the start-up steps of
 * rdrv_once on purpose (that function and its tests were left alone). */
typedef struct {
    uintptr_t dma;
    object_t *bar, *buf, *irq, *chobj;
    handle_t hs[3], chh;
    int64_t pid;          /* > 0: a driver process exists (running, or dead and not yet reaped) */
    bool down;            /* known dead, not yet reaped */
    bool fresh;           /* just started: it has not registered its name yet, so wait for it */
    uint32_t restarts;
} sup_t;

static bool sup_start(sup_t *s) {
    uint32_t keep = s->restarts;
    memset(s, 0, sizeof *s);
    s->restarts = keep;
    virtio_layout_t lay;
    if (!virtio_probe_layout(0x1042u, 1, &lay)) { kprintf("rsup: no second virtio-blk device\n"); return false; }
    uint32_t pages = (lay.span + 4095u) / 4096u;
    s->dma = pmm_alloc_frames(4);
    if (s->dma == 0) return false;
    memset(vmm_phys_to_virt(s->dma), 0, 4 * 4096);
    handle_table_t *kt = grant_table();
    s->bar = device_region_create(lay.bar_phys, (uint64_t)pages * 4096u, true);
    s->buf = device_region_create(s->dma, 4 * 4096, false);
    if (s->bar != NULL) s->hs[0] = handle_create(kt, s->bar, OBJECT_RIGHT_ALL);
    if (s->buf != NULL) s->hs[1] = handle_create(kt, s->buf, OBJECT_RIGHT_ALL);
    if (lay.isr_off != 0 && lay.irq_line >= 1 && lay.irq_line <= 15) s->irq = irq_object_create(lay.irq_line);
    if (s->irq != NULL) s->hs[2] = handle_create(kt, s->irq, OBJECT_RIGHT_ALL);
    s->chobj = object_create(OBJECT_TYPE_CHANNEL, sizeof(channel_t), NULL);
    if (s->chobj != NULL) s->chh = handle_create(kt, s->chobj, OBJECT_RIGHT_ALL);
    if (s->hs[0] == 0 || s->hs[1] == 0 || s->hs[2] == 0 || s->chh == 0) return false;
    char a1[21], a2[21], a3[21], a4[21], a5[21], a6[21];
    devtest_dec(a1, lay.common_off); devtest_dec(a2, lay.notify_off); devtest_dec(a3, lay.notify_mult);
    devtest_dec(a4, lay.device_off); devtest_dec(a5, pages); devtest_dec(a6, lay.isr_off);
    const char *av[9] = { "/bin/vblkdrv", a1, a2, a3, a4, a5, a6, "3", NULL };
    handle_t grant[4] = { s->hs[0], s->hs[1], s->hs[2], s->chh };
    uint32_t rights[4] = { OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE,
                           OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_INSPECT,
                           OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE,
                           OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE | OBJECT_RIGHT_INSPECT };
    s->pid = usermode_spawn_async_from("/bin/vblkdrv", 8, av, kt, grant, rights, 4);
    s->fresh = s->pid > 0;
    return s->pid > 0;
}

/* Wait for the driver process, recover the device if it did not exit cleanly, give everything back.
 * Returns the driver's exit status. */
static int64_t sup_reap(sup_t *s) {
    int64_t st = -1;
    if (s->pid > 0) st = usermode_wait((uint32_t)s->pid);
    bool recovered = false;
    if (st != 0 && st != -1) recovered = virtio_quiesce(0x1042u, 1);   /* stop its DMA before the frames move */
    handle_table_t *kt = grant_table();
    for (int i = 0; i < 3; i++) if (s->hs[i] != 0) handle_close(kt, s->hs[i]);
    if (s->chh != 0) handle_close(kt, s->chh);
    if (s->chobj != NULL) object_release(s->chobj);
    if (s->bar != NULL) object_release(s->bar);
    if (s->buf != NULL) object_release(s->buf);
    if (s->irq != NULL) object_release(s->irq);
    if (s->dma != 0 && (st == 0 || recovered)) pmm_free_frames(s->dma, 4);
    uint32_t keep = s->restarts;
    memset(s, 0, sizeof *s);
    s->restarts = keep;
    return st;
}

static channel_t *sup_lookup_once(object_t **held) {
    uint32_t r;
    object_t *o = service_lookup(RSVC_NAME, &r);
    if (o == NULL) return NULL;
    if (object_type(o) != OBJECT_TYPE_CHANNEL) { object_release(o); return NULL; }
    *held = o;
    return (channel_t *)object_payload(o);
}

#define SUP_REPLY_MS 1500
/* One request through the supervisor. `budget` is how many restarts this call may spend.
 * Returns 0 (answered, *status set; a read that was accepted fills out[512] when out != NULL),
 * -1 the driver is down and the budget is spent, -2 no reply but the name is still registered (hung),
 * -3 a freshly started driver never registered. */
static int sup_call(sup_t *s, uint64_t op, uint64_t lba, int budget, uint8_t *out, uint64_t *status) {
    for (;;) {
        if (s->down) {
            if (budget-- <= 0) return -1;
            (void)sup_reap(s);
            if (!sup_start(s)) return -1;
            s->restarts++;
        }
        object_t *held = NULL;
        channel_t *ch = NULL;
        if (s->fresh) {
            uint32_t r;
            ch = rsvc_lookup(&held, &r);
            if (ch == NULL) return -3;
            s->fresh = false;
        } else {
            ch = sup_lookup_once(&held);
        }
        if (ch == NULL) { s->down = true; continue; }
        uint64_t st = 0, w = 0;
        bool ok = channel_send_timeout(ch, (op << 60) | lba, 5000) && channel_recv_timeout(ch, &st, SUP_REPLY_MS);
        if (ok && out != NULL && st == 0) {
            for (int i = 0; ok && i < 64; i++) { ok = channel_recv_timeout(ch, &w, SUP_REPLY_MS); memcpy(out + i * 8, &w, 8); }
        }
        object_release(held);
        if (ok) { *status = st; return 0; }
        uint32_t r;
        object_t *still = service_lookup(RSVC_NAME, &r);
        if (still != NULL) { object_release(still); return -2; }
        s->down = true;
    }
}

static void cmd_rsvc_supervise(void) {
    uint8_t want[512], got[512];
    memset(want, 0, sizeof want);
    memcpy(want, "HELIX-RING3-DRIVER-MARKER-0005", 30);
    for (int i = 32; i < 512; i++) want[i] = (uint8_t)((i * 5 + 3) % 251);
    sup_t s;
    memset(&s, 0, sizeof s);
    bool all = true;

    /* Warm-up (pool growth is a one-off, see cmd_rsvc_recover), then count. */
    uint64_t st = 0;
    if (sup_start(&s)) (void)sup_call(&s, 3, 0, 0, NULL, &st);   /* read, then quit */
    (void)sup_reap(&s);
    uint64_t f0 = pmm_free_frame_count(), o0 = object_count();
    uint32_t n0 = service_count();

    /* Scenario A: a crash in the middle, the supervisor restarts the driver, the client only retries. */
    if (!sup_start(&s)) { kprintf("rsup: could not start the driver\n"); return; }
    int r = sup_call(&s, 1, 5, 0, got, &st);
    bool a = r == 0 && st == 0 && memcmp(got, want, 512) == 0;
    kprintf("rsup: the first driver answers a read: %s\n", a ? "ok" : "FAILED");
    all = all && a;

    r = sup_call(&s, 4, 0, 0, NULL, &st);                    /* crash hook, no restarts allowed */
    uint32_t rtmp;
    object_t *o = service_lookup(RSVC_NAME, &rtmp);
    a = r == -1 && o == NULL && s.down;
    if (o != NULL) object_release(o);
    kprintf("rsup: the driver dies on the crash request and its name is dropped: %s\n", a ? "ok" : "FAILED");
    all = all && a;

    memset(got, 0, sizeof got);
    r = sup_call(&s, 1, 5, 2, got, &st);                     /* one restart is needed, two are allowed */
    a = r == 0 && st == 0 && memcmp(got, want, 512) == 0 && s.restarts == 1;
    kprintf("rsup: the next request restarts the driver by itself and is answered (restarts %u): %s\n",
            (unsigned)s.restarts, a ? "ok" : "FAILED");
    all = all && a;

    r = sup_call(&s, 1, 5000000, 2, NULL, &st);
    a = r == 0 && st == 1 && s.restarts == 1;
    kprintf("rsup: a refused request is an answer, not a failure, and costs no restart: %s\n", a ? "ok" : "FAILED");
    all = all && a;

    r = sup_call(&s, 3, 0, 0, NULL, &st);
    int64_t ex = sup_reap(&s);
    a = r == 0 && st == 0 && ex == 0;
    kprintf("rsup: the restarted driver quits cleanly (exit %lld): %s\n", (long long)ex, a ? "ok" : "FAILED");
    all = all && a;

    /* Scenario B: a driver that crashes on every request. The budget runs out and the supervisor gives up. */
    s.restarts = 0;
    if (!sup_start(&s)) { kprintf("rsup: could not start the driver\n"); return; }
    r = sup_call(&s, 4, 0, 2, NULL, &st);
    a = r == -1 && s.restarts == 2;
    kprintf("rsup: a request that kills the driver every time stops after 2 restarts: %s\n", a ? "ok" : "FAILED");
    all = all && a;
    ex = sup_reap(&s);
    a = ex != 0 && ex != -1;
    kprintf("rsup: the last dead driver is reaped and its device stopped (exit %lld): %s\n", (long long)ex, a ? "ok" : "FAILED");
    all = all && a;

    uint64_t f1 = pmm_free_frame_count(), o1 = object_count();
    a = f1 == f0 && o1 == o0 && service_count() == n0;
    kprintf("rsup: frames, objects and names are back to the start after both scenarios: %s\n", a ? "ok" : "FAILED");
    if (f1 != f0) kprintf("rsup: frames before %llu after %llu\n", (unsigned long long)f0, (unsigned long long)f1);
    all = all && a;
    kprintf("rsup: supervisor %s\n", all ? "PASS" : "FAIL");
}

static void cmd_rsvc(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "recover") == 0) { cmd_rsvc_recover(); return; }
    if (argc > 1 && strcmp(argv[1], "supervise") == 0) { cmd_rsvc_supervise(); return; }
    rdrv_run(true);
}

static void rdrv_run(bool serve) {
    (void)rdrv_once(serve ? 1 : 0);
}

/* mode 0: the driver's own self-test; 1: serve the kernel shell client; 2: serve, then crash.
 * Returns the driver's exit status (-1 if it never ran). */
static int64_t rdrv_once(int mode) {
    bool serve = mode != 0;
    const char *tag = serve ? "rsvc" : "rdrv";
    virtio_layout_t lay;
    if (!virtio_probe_layout(0x1042u, 1, &lay)) {
        kprintf("%s: no second virtio-blk device (QEMU: add another -device virtio-blk-pci,disable-legacy=on)\n", tag);
        return -1;
    }
    uint32_t pages = (lay.span + 4095u) / 4096u;
    uintptr_t dma = pmm_alloc_frames(4);
    if (dma == 0) { kprintf("%s: no contiguous memory\n", tag); return -1; }
    memset(vmm_phys_to_virt(dma), 0, 4 * 4096);
    object_t *bar = device_region_create(lay.bar_phys, (uint64_t)pages * 4096u, true);
    object_t *buf = device_region_create(dma, 4 * 4096, false);
    handle_table_t *kt = grant_table();
    handle_t hs[3] = { 0, 0, 0 };
    if (bar != NULL) hs[0] = handle_create(kt, bar, OBJECT_RIGHT_ALL);
    if (buf != NULL) hs[1] = handle_create(kt, buf, OBJECT_RIGHT_ALL);
    /* Third capability, if the device's PCI Interrupt Line names a PIC line: the right to wait for
     * that interrupt (docs/38-irq-delivery.md). Without it the driver polls, as before. */
    object_t *irq = NULL;
    if (lay.isr_off != 0 && lay.irq_line >= 1 && lay.irq_line <= 15) irq = irq_object_create(lay.irq_line);
    if (irq != NULL) hs[2] = handle_create(kt, irq, OBJECT_RIGHT_ALL);
    kprintf("%s: PCI interrupt line %u, interrupt capability %s\n", tag, (unsigned)lay.irq_line,
            hs[2] != 0 ? "granted" : "not granted (polling)");
    int64_t st = -1;
    object_t *chobj = NULL;
    handle_t chh = 0;
    if (serve) {
        chobj = object_create(OBJECT_TYPE_CHANNEL, sizeof(channel_t), NULL);
        if (chobj != NULL) chh = handle_create(kt, chobj, OBJECT_RIGHT_ALL);
        if (hs[2] == 0 || chh == 0) {
            kprintf("rsvc: needs an interrupt capability and a channel\n");
        }
    }
    if (hs[0] != 0 && hs[1] != 0 && (!serve || (hs[2] != 0 && chh != 0))) {
        char a1[21], a2[21], a3[21], a4[21], a5[21], a6[21];
        devtest_dec(a1, lay.common_off);
        devtest_dec(a2, lay.notify_off);
        devtest_dec(a3, lay.notify_mult);
        devtest_dec(a4, lay.device_off);
        devtest_dec(a5, pages);
        devtest_dec(a6, lay.isr_off);
        const char *av[9] = { "/bin/vblkdrv", a1, a2, a3, a4, a5, hs[2] != 0 ? a6 : NULL, serve ? "3" : NULL, NULL };
        handle_t grant[4] = { hs[0], hs[1], hs[2], chh };
        uint32_t rights[4] = { OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE,
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_INSPECT,
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE,
                               /* Registering a handle under a name needs DUPLICATE, and the register call
                                * reads the handle's rights with handle_inspect, which needs INSPECT too. */
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE |
                                   OBJECT_RIGHT_INSPECT };
        int argn = serve ? 8 : (hs[2] != 0 ? 7 : 6);
        int nh = serve ? 4 : (hs[2] != 0 ? 3 : 2);
        uint32_t names0 = service_count();
        bool clean_start = true;
        if (serve) {
            uint32_t r0;
            object_t *stale = service_lookup(RSVC_NAME, &r0);
            clean_start = stale == NULL;
            if (stale != NULL) object_release(stale);
            if (mode == 1) kprintf("rsvc: no service is registered under %s before the driver starts: %s\n",
                                   RSVC_NAME, clean_start ? "ok" : "FAILED");
        }
        int64_t pid = usermode_spawn_async_from("/bin/vblkdrv", argn, av, kt, grant, rights, nh);
        bool client_ok = clean_start;
        if (pid > 0 && serve) {
            /* The client is not handed the channel: it looks the service up by name, as a second
             * process would (docs/43-service-registry.md). */
            object_t *held = NULL;
            uint32_t rr = 0;
            channel_t *ch = rsvc_lookup(&held, &rr);
            bool same = ch != NULL && held == chobj && rr == (OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE);
            if (mode == 1) kprintf("rsvc: the name %s resolves to the service channel, read and write only: %s\n",
                                   RSVC_NAME, same ? "ok" : "FAILED");
            client_ok = same && (mode == 2 ? rsvc_crash_client(ch) : rsvc_client(ch)) && clean_start;
            if (held != NULL) object_release(held);
            kprintf("rsvc: the client side %s\n", client_ok ? "PASS" : "FAIL");
        }
        if (pid > 0) st = usermode_wait((uint32_t)pid);
        if (pid > 0 && serve) {
            /* Clean quit: the driver unregistered. Crash: the kernel dropped the dead process's name. */
            uint32_t r1;
            object_t *left = service_lookup(RSVC_NAME, &r1);
            bool gone = left == NULL && service_count() == names0;
            if (left != NULL) object_release(left);
            kprintf("rsvc: the service name is gone after the driver %s: %s\n",
                    mode == 2 ? "crashed" : "exited", gone ? "ok" : "FAILED");
            if (!gone) client_ok = false;
        }
        if (pid > 0 && serve && mode == 1) kprintf("rsvc: the quit request is acknowledged: %s\n", g_rsvc_quit_ok ? "ok" : "FAILED");
        if (!client_ok) st = st == 0 ? 1 : st;
    }
    bool recovered = false;
    if (mode == 2 && st != 0 && st != -1) {
        /* Recovery: the process is gone, but its device may be mid-DMA. Stop the device's bus
         * mastering first; only then are the frames safe to hand back. */
        recovered = virtio_quiesce(0x1042u, 1);
        kprintf("rsvc: the dead driver's device is stopped from doing DMA: %s\n", recovered ? "ok" : "FAILED");
    }
    for (int i = 0; i < 3; i++) if (hs[i] != 0) handle_close(kt, hs[i]);
    if (chh != 0) handle_close(kt, chh);
    if (chobj != NULL) object_release(chobj);
    if (bar != NULL) object_release(bar);
    if (buf != NULL) object_release(buf);
    if (irq != NULL) object_release(irq);
    /* A driver that exited cleanly reset the device first, so the device no longer touches the
     * buffer and the frames can go back. After a failure the device may still be using them, so
     * they are deliberately leaked rather than handed to someone else. */
    if (st == 0 || recovered) pmm_free_frames(dma, 4);
    if (mode == 2) {
        kprintf("%s: crashed driver recovered: %s (exit %lld)\n", tag, recovered ? "ok" : "FAILED", (long long)st);
        return st;
    }
    kprintf("%s: ring-3 driver %s (exit %lld)\n", tag, st == 0 ? "PASS" : "FAIL", (long long)st);
    return st;
}

/* vblk | vblk selftest
 * The virtio block device: `vblk` shows its size, `vblk selftest` writes patterns to the last
 * 8 sectors, reads them back and restores them. See docs/23-virtio-blk.md. */
static void cmd_vblk(int argc, char **argv) {
    block_device_t *dev = virtio_blk_device();
    if (dev == NULL) {
        kprintf("vblk: no virtio-blk device (in QEMU: -device virtio-blk-pci,drive=...)\n");
        return;
    }
    if (argc > 1 && strcmp(argv[1], "selftest") == 0) {
        kprintf("vblk: selftest %s\n", virtio_blk_selftest() ? "PASS" : "FAIL");
        return;
    }
    kprintf("vblk: %s: %llu sectors of %llu bytes (%llu MiB)\n", dev->name,
            (unsigned long long)dev->block_count, (unsigned long long)dev->block_size,
            (unsigned long long)(dev->block_count * dev->block_size >> 20));
}

static void cmd_xhci(int argc, char **argv) {
    (void)argc;
    (void)argv;
    xhci_info_t x;
    xhci_get_info(&x);
    if (!x.found) {
        kprintf("xhci: no xHCI controller found on this machine\n");
        return;
    }
    kprintf("xhci: at %02x:%02x.%u, BAR0 0x%llx, version 0x%04x\n", x.bus, x.device, x.function,
            (unsigned long long)x.bar_phys, (unsigned)x.hci_version);
    kprintf("xhci: slots %u, interrupters %u, ports %u, ports connected %u, powered %u\n",
            (unsigned)x.max_slots, (unsigned)x.max_intrs, (unsigned)x.max_ports,
            (unsigned)x.ports_connected, (unsigned)x.ports_powered);
}

/* spi: report the Intel LPSS GSPI controller's state. Read only: no transfers. */
static void cmd_spi(int argc, char **argv) {
    (void)argc;
    (void)argv;
    intel_lpss_gspi_info_t s;
    intel_lpss_gspi_info(&s);
    if (!s.found) {
        kprintf("spi: Intel LPSS GSPI 8086:9CE6 not found on this machine\n");
        return;
    }
    kprintf("spi: Intel LPSS GSPI 8086:9CE6 at %02x:%02x.%u, BAR0 0x%llx\n",
            s.bus, s.device, s.function, (unsigned long long)s.bar_phys);
    kprintf("spi: ready %s, SCR %u, SSCR0 readback 0x%08x, SSSR 0x%08x\n",
            s.ready ? "yes" : "no", (unsigned)s.scr, s.sscr0_readback, s.sssr);
}

/* acpi: list the firmware's ACPI tables, with the length and checksum status of each. */
static void cmd_acpi(int argc, char **argv) {
    (void)argc;
    (void)argv;
    unsigned n = acpi_table_count();
    if (n == 0) {
        kprintf("acpi: no firmware tables (the bootloader gave no RSDP, or it failed its checksum)\n");
        return;
    }
    kprintf("acpi: ACPI revision %u, %u table(s)\n", (unsigned)acpi_revision() + 1u, n);
    for (unsigned i = 0; i < n; i++) {
        acpi_table_t t;
        if (!acpi_table_at(i, &t)) continue;
        kprintf("acpi: %s  length %u  at 0x%llx  checksum %s%s\n", t.sig, (unsigned)t.length,
                (unsigned long long)t.phys, t.checksum_ok ? "ok" : "BAD",
                t.from_fadt ? "  (via FADT)" : "");
    }
}

/* fetch http://host[:port]/path: an HTTP GET that prints the status, the body length and
 * the content type. The Browser window uses the same client. */
static void cmd_fetch(int argc, char **argv) {
    static uint8_t buf[64u * 1024u];
    if (argc < 2) {
        kprintf("usage: fetch <http://host[:port]/path>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("fetch: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    net_http_result_t r;
    if (!net_http_get(argv[1], buf, sizeof buf, &r)) {
        kprintf("fetch: %s\n", r.error);
        return;
    }
    kprintf("fetch: HTTP %d, %u byte(s), type %s\n", r.status, r.body_len,
            r.content_type[0] != '\0' ? r.content_type : "(none)");
    if (r.location[0] != '\0') kprintf("fetch: redirect to %s\n", r.location);
}

/* tcpget a.b.c.d PORT PATH: connect over TCP, send a GET, print the first line of the
 * reply. A check of the TCP layer; the browser comes later. */
static void cmd_tcpget(int argc, char **argv) {
    if (argc < 4) {
        kprintf("usage: tcpget <a.b.c.d> <port> <path>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("tcpget: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint8_t ip[4];
    if (!net_parse_ip(argv[1], ip)) {
        kprintf("tcpget: %s is not an IPv4 address\n", argv[1]);
        return;
    }
    uint32_t port = 0;
    for (const char *p = argv[2]; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') { port = 0; break; }
        port = port * 10 + (uint32_t)(*p - '0');
        if (port > 65535u) break;
    }
    if (port == 0 || port > 65535u) {
        kprintf("tcpget: bad port %s\n", argv[2]);
        return;
    }
    int conn = net_tcp_connect(ip, (uint16_t)port, 3000);
    if (conn < 0) {
        kprintf("tcpget: connect to %s:%u failed\n", argv[1], port);
        return;
    }
    uint8_t req[320];
    uint32_t n = 0;
    static const char head[] = "GET ";
    static const char tail[] = " HTTP/1.0\r\nHost: helix\r\nConnection: close\r\n\r\n";
    for (const char *s = head; *s != '\0'; s++) req[n++] = (uint8_t)*s;
    for (const char *s = argv[3]; *s != '\0' && n < 200; s++) req[n++] = (uint8_t)*s;
    for (const char *s = tail; *s != '\0'; s++) req[n++] = (uint8_t)*s;
    if (net_tcp_send(conn, req, n, 3000) < 0) {
        kprintf("tcpget: send failed\n");
        net_tcp_close(conn);
        return;
    }
    static char resp[512];
    uint32_t got = 0, total = 0;
    for (;;) {
        uint8_t chunk[256];
        int r = net_tcp_recv(conn, chunk, sizeof chunk, 3000);
        if (r <= 0) {
            if (r < 0) kprintf("tcpget: receive timed out\n");
            break;
        }
        total += (uint32_t)r;
        for (int i = 0; i < r && got < sizeof resp - 1; i++) resp[got++] = (char)chunk[i];
    }
    resp[got] = '\0';
    net_tcp_close(conn);
    uint32_t cut = 0;
    while (cut < got && resp[cut] != '\r' && resp[cut] != '\n') cut++;
    resp[cut] = '\0';
    kprintf("tcpget: %u byte(s); first line: %s\n", total, resp);
}

/* ping a.b.c.d: four echo requests, one second each. The round-trip time is in
 * microseconds, measured with the TSC (calibrated at boot). */
static void cmd_ping(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: ping <a.b.c.d>\n");
        return;
    }
    if (!net_ready()) {
        kprintf("ping: no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    uint8_t ip[4];
    if (!net_parse_ip(argv[1], ip)) {
        /* Not a dotted quad: treat it as a host name and ask the DNS server. */
        if (net_dns_resolve(argv[1], ip, 3000) != NET_DNS_OK) {
            kprintf("ping: cannot resolve %s\n", argv[1]);
            return;
        }
        kprintf("ping: %s is %u.%u.%u.%u\n", argv[1], ip[0], ip[1], ip[2], ip[3]);
    }
    kprintf("PING %u.%u.%u.%u: 32 data bytes\n", ip[0], ip[1], ip[2], ip[3]);
    int received = 0;
    for (uint16_t seq = 1; seq <= 4; seq++) {
        uint32_t rtt_us = 0;
        if (net_ping(ip, seq, 1000, &rtt_us)) {
            received++;
            kprintf("reply from %u.%u.%u.%u: seq=%u time=%u us\n", ip[0], ip[1], ip[2], ip[3], seq, rtt_us);
        } else {
            kprintf("request timed out: seq=%u\n", seq);
        }
    }
    kprintf("4 sent, %d received\n", received);
}

static void cmd_net(int argc, char **argv) {
    if (!e1000_present()) {
        kprintf("no network card (QEMU: -netdev user,id=n0 -device e1000,netdev=n0)\n");
        return;
    }
    if (argc >= 2 && str_eq(argv[1], "test")) {
        kprintf(e1000_selftest() ? "net test: ARP reply from gateway 10.0.2.2\n"
                                 : "net test: FAILED, no ARP reply from 10.0.2.2\n");
        return;
    }
    uint8_t mac[6];
    e1000_mac(mac);
    kprintf("e1000  MAC %02x:%02x:%02x:%02x:%02x:%02x  link %s\n", mac[0], mac[1], mac[2], mac[3],
            mac[4], mac[5], e1000_link_up() ? "up" : "down");
    kprintf("frames  rx %u  tx %u\n", e1000_rx_count(), e1000_tx_count());
}

static void cmd_log(int argc, char **argv) {
    if (argc >= 2 && str_eq(argv[1], "clear")) {
        klog_clear();
        kprintf("log cleared\n");
        return;
    }
    if (argc >= 3 && str_eq(argv[1], "serial")) {
        if (str_eq(argv[2], "on")) {
            klog_set_serial(KLOG_ALL);
        } else if (str_eq(argv[2], "off")) {
            klog_set_serial(KLOG_PROC | KLOG_SHELL | KLOG_DESKTOP | KLOG_EXC);
        } else {
            kprintf("usage: log serial on|off\n");
            return;
        }
        kprintf("log serial %s\n", str_eq(argv[2], "on") ? "on" : "off");
        return;
    }
    if (argc >= 2) {
        kprintf("usage: log [clear | serial on|off]\n");
        return;
    }
    klog_dump();
}

static void cmd_desktop(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!desktop_run()) {
        kprintf("desktop: could not start (needs a framebuffer of at least 640x480)\n");
    }
}

static void cmd_exec(int argc, char **argv) {
    if (argc < 2) {
        console_write("usage: exec <path> [args...]\n");
        return;
    }
    int64_t status = usermode_spawn(argv[1], argc - 1, (const char *const *)(argv + 1));
    if (status < 0) {
        console_write("exec: could not run ");
        console_write(argv[1]);
        console_putc('\n');
        shell_set_status(127);
        return;
    }
    shell_set_status((int)status);
    console_write("exec: ");
    console_write(argv[1]);
    console_write(" exited with status ");
    console_write_dec((uint64_t)status);
    console_putc('\n');
}

static void cmd_history(int argc, char **argv) {
    (void)argc;
    (void)argv;
    shell_history_print();
}

static void cmd_usb(int argc, char **argv) {
    (void)argc;
    (void)argv;
    usb_host_print_status();
}

static void cmd_t2info(int argc, char **argv) {
    (void)argc;
    (void)argv;
    t2_print_status();
}

static void cmd_version(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write(HELIX_NAME);
    console_write(" ");
    console_write(HELIX_VERSION);
    console_write(" \"");
    console_write(HELIX_CODENAME);
    console_write("\"  built ");
    console_write(HELIX_BUILD_DATE);
    console_write("\n");
    console_write("Native Object Kernel, x86_64\n");
}

static void cmd_halt(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("System halted. You may close QEMU.\n");
    cpu_disable_interrupts();
    for (;;) {
        cpu_halt();
    }
}

static void cmd_reboot(int argc, char **argv) {
    (void)argc;
    (void)argv;
    console_write("Rebooting...\n");
    /* Ask the PS/2 controller to pulse the CPU reset line. If that is not
       wired up, a triple fault does the job on real hardware. */
    outb(0x64, 0xFE);
    cpu_disable_interrupts();
    for (;;) {
        cpu_halt();
    }
}

static void cmd_fsinfo(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("Helix native filesystem (helixfs)\n");
    console_write("Mounted at: /\n");
    console_write("Read-only boot filesystem\n");
    console_write("Files:\n");
    const char *root = fs_boot_root();
    if (root) {
        file_entry_t *dir = fs_open("/");
        if (dir) {
            file_entry_t *entries[32];
            uint64_t count = fs_list_dir(dir, entries, 32);
            for (uint64_t i = 0; i < count; i++) {
                file_entry_t *entry = entries[i];
                console_write("  ");
                if (fs_file_is_dir(entry)) {
                    console_set_fg(CONSOLE_BRIGHT_CYAN);
                    console_write("[DIR]  ");
                } else {
                    console_write("[FILE] ");
                }
                console_write(entry->name);
                if (!fs_file_is_dir(entry)) {
                    console_write(" (");
                    console_write_dec(fs_file_size(entry));
                    console_write(" bytes)");
                }
                console_putc('\n');
                console_reset_color();
            }
        }
    }
}

static uint64_t resolve_path(ext4_fs_t *fs, const char *path, ext4_stat_t *out);

static bool ls_ext4_cb(void *ctx, const ext4_stat_t *st,
                       const char *name, uint32_t name_len) {
    (void)ctx;
    if (name_len > 255) name_len = 255;
    char buf[256];
    memcpy(buf, name, name_len);
    buf[name_len] = '\0';
    if (EXT4_S_ISDIR(st->mode)) {
        console_set_fg(CONSOLE_BRIGHT_CYAN);
        console_write("[DIR]  ");
    } else {
        console_write("[FILE] ");
    }
    console_write(buf);
    if (!EXT4_S_ISDIR(st->mode)) {
        console_write(" (");
        console_write_dec(st->size);
        console_write(" bytes)");
    }
    console_putc('\n');
    console_reset_color();
    return false;
}

static void cmd_ls(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "/";

    /* ext4 root takes priority (normal boot path) */
    ext4_fs_t *e4 = ext4_get_current();
    if (e4) {
        ext4_stat_t st;
        uint64_t ino = resolve_path(e4, path, &st);
        if (ino && EXT4_S_ISDIR(st.mode)) {
            ext4_readdir(e4, ino, ls_ext4_cb, NULL);
        } else {
            console_write("ls: not a directory: ");
            console_write(path);
            console_putc('\n');
        }
        return;
    }

    /* Fallback: helixfs boot filesystem */
    file_entry_t *dir = fs_open(path);
    if (dir == NULL || !fs_file_is_dir(dir)) {
        console_write("ls: not a directory: ");
        console_write(path);
        console_putc('\n');
        return;
    }
    file_entry_t *entries[64];
    uint64_t count = fs_list_dir(dir, entries, 64);
    for (uint64_t i = 0; i < count; i++) {
        file_entry_t *entry = entries[i];
        if (fs_file_is_dir(entry)) {
            console_set_fg(CONSOLE_BRIGHT_CYAN);
            console_write("[DIR]  ");
        } else {
            console_write("[FILE] ");
        }
        console_write(entry->name);
        console_putc('\n');
        console_reset_color();
    }
}

static void cmd_cat(int argc, char **argv) {
    if (argc < 2) {
        console_write("cat: missing file operand\n");
        return;
    }

    /* ext4 is the root filesystem, so read from it when it is mounted. */
    ext4_fs_t *fs = ext4_get_current();
    if (fs) {
        ext4_stat_t st;
        uint64_t ino = resolve_path(fs, argv[1], &st);
        if (!ino) {
            console_write("cat: ");
            console_write(argv[1]);
            console_write(": No such file\n");
            return;
        }
        if (EXT4_S_ISDIR(st.mode)) {
            console_write("cat: ");
            console_write(argv[1]);
            console_write(": Is a directory\n");
            return;
        }
        if (st.size == 0) {
            console_putc('\n');
            return;
        }
        char *buf = kmalloc(st.size + 1);
        if (!buf) {
            console_write("cat: out of memory\n");
            return;
        }
        uint64_t n = ext4_read(fs, ino, 0, buf, st.size);
        buf[n] = '\0';
        console_write(buf);
        if (n == 0 || buf[n - 1] != '\n') {
            console_putc('\n');
        }
        kfree(buf);
        return;
    }

    /* Fallback: helixfs boot filesystem */
    file_entry_t *file = fs_open(argv[1]);
    if (file == NULL) {
        console_write("cat: ");
        console_write(argv[1]);
        console_write(": No such file\n");
        return;
    }
    if (fs_file_is_dir(file)) {
        console_write("cat: ");
        console_write(argv[1]);
        console_write(": Is a directory\n");
        return;
    }
    uint64_t size = fs_file_size(file);
    void *data = file_get_data(file);
    if (data && size > 0) {
        console_write((const char *)data);
    }
    if (size == 0 || ((const char *)data)[size - 1] != '\n') {
        console_putc('\n');
    }
}

/* Kernel commands need ext4 filesystem functions */
static uint64_t g_cwd_ino = EXT4_ROOT_INO;

/* Resolve path to inode, handling relative/absolute */
static uint64_t resolve_path(ext4_fs_t *fs, const char *path, ext4_stat_t *out) {
    if (!path || *path == '\0') return 0;
    uint64_t ino;
    if (*path == '/') {
        ino = EXT4_ROOT_INO;
        path++;
    } else {
        ino = g_cwd_ino;
    }
    ext4_stat_t st;
    if (!ext4_stat(fs, ino, &st) || !EXT4_S_ISDIR(st.mode)) return 0;
    if (*path == '\0') {
        if (out) *out = st;
        return ino;
    }
    while (*path) {
        const char *slash = strchr(path, '/');
        size_t len = slash ? (size_t)(slash - path) : strlen(path);
        if (len == 0) {
            path = slash ? slash + 1 : path + len;
            continue;
        }
        char name[EXT4_NAME_MAX + 1];
        if (len > EXT4_NAME_MAX) return 0;
        memcpy(name, path, len);
        name[len] = '\0';
        if (!ext4_lookup(fs, ino, name, &st)) return 0;
        if (!EXT4_S_ISDIR(st.mode)) {
            if (slash) return 0; /* not a dir but more path remains */
            if (out) *out = st;
            return st.ino;
        }
        ino = st.ino;
        path = slash ? slash + 1 : path + len;
    }
    if (out) *out = st;
    return ino;
}

uint64_t shell_resolve_path(ext4_fs_t *fs, const char *path, ext4_stat_t *out) {
    return resolve_path(fs, path, out);
}

uint64_t shell_cwd(void) {
    return g_cwd_ino;
}

static void cmd_cd(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("cd: no ext4 filesystem mounted\n");
        return;
    }
    const char *path = argc > 1 ? argv[1] : "/";
    ext4_stat_t st;
    uint64_t ino = resolve_path(ext4_get_current(), path, &st);
    if (!ino || !EXT4_S_ISDIR(st.mode)) {
        console_write("cd: not a directory: ");
        console_write(path);
        console_putc('\n');
        return;
    }
    g_cwd_ino = ino;
}

static void cmd_pwd(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!ext4_get_current()) {
        console_write("/ (no ext4 fs)\n");
        return;
    }
    /* For simplicity, we just show the current working directory inode.
       Full path reconstruction would require walking up parent directories. */
    console_write("/ (inode ");
    console_write_dec(g_cwd_ino);
    console_write(")\n");
}

static void cmd_mkdir(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("mkdir: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 2) {
        console_write("mkdir: missing operand\n");
        return;
    }
    const char *path = argv[1];
    const char *slash = strrchr(path, '/');
    char dir_path[256] = "/";
    char name[EXT4_NAME_MAX + 1];
    uint64_t parent_ino;
    if (slash) {
        size_t dir_len = slash - path;
        if (dir_len > 0) {
            memcpy(dir_path, path, dir_len);
            dir_path[dir_len] = '\0';
        }
        size_t name_len = strlen(slash + 1);
        if (name_len > EXT4_NAME_MAX) {
            console_write("mkdir: name too long\n");
            return;
        }
        memcpy(name, slash + 1, name_len);
        name[name_len] = '\0';
    } else {
        size_t name_len = strlen(path);
        if (name_len > EXT4_NAME_MAX) {
            console_write("mkdir: name too long\n");
            return;
        }
        memcpy(name, path, name_len);
        name[name_len] = '\0';
    }
    ext4_stat_t st;
    parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
    if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
        console_write("mkdir: parent directory not found\n");
        return;
    }
    uint64_t new_ino;
    if (!ext4_mkdir(ext4_get_current(), parent_ino, name, EXT4_S_IFDIR | 0755, &new_ino)) {
        console_write("mkdir: failed to create directory\n");
        return;
    }
    console_write("mkdir: created ");
    console_write(path);
    console_putc('\n');
}

static void cmd_rmdir(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("rmdir: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 2) {
        console_write("rmdir: missing operand\n");
        return;
    }
    const char *path = argv[1];
    const char *slash = strrchr(path, '/');
    char dir_path[256] = "/";
    char name[EXT4_NAME_MAX + 1];
    uint64_t parent_ino;
    if (slash) {
        size_t dir_len = slash - path;
        if (dir_len > 0) {
            memcpy(dir_path, path, dir_len);
            dir_path[dir_len] = '\0';
        }
        size_t name_len = strlen(slash + 1);
        if (name_len > EXT4_NAME_MAX) {
            console_write("rmdir: name too long\n");
            return;
        }
        memcpy(name, slash + 1, name_len);
        name[name_len] = '\0';
    } else {
        size_t name_len = strlen(path);
        if (name_len > EXT4_NAME_MAX) {
            console_write("rmdir: name too long\n");
            return;
        }
        memcpy(name, path, name_len);
        name[name_len] = '\0';
    }
    ext4_stat_t st;
    parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
    if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
        console_write("rmdir: parent directory not found\n");
        return;
    }
    if (!ext4_unlink(ext4_get_current(), parent_ino, name, true)) {
        console_write("rmdir: failed to remove directory\n");
        return;
    }
    console_write("rmdir: removed ");
    console_write(path);
    console_putc('\n');
}

static void cmd_touch(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("touch: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 2) {
        console_write("touch: missing operand\n");
        return;
    }
    const char *path = argv[1];
    const char *slash = strrchr(path, '/');
    char dir_path[256] = "/";
    char name[EXT4_NAME_MAX + 1];
    uint64_t parent_ino;
    if (slash) {
        size_t dir_len = slash - path;
        if (dir_len > 0) {
            memcpy(dir_path, path, dir_len);
            dir_path[dir_len] = '\0';
        }
        size_t name_len = strlen(slash + 1);
        if (name_len > EXT4_NAME_MAX) {
            console_write("touch: name too long\n");
            return;
        }
        memcpy(name, slash + 1, name_len);
        name[name_len] = '\0';
    } else {
        size_t name_len = strlen(path);
        if (name_len > EXT4_NAME_MAX) {
            console_write("touch: name too long\n");
            return;
        }
        memcpy(name, path, name_len);
        name[name_len] = '\0';
    }
    ext4_stat_t st;
    parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
    if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
        console_write("touch: parent directory not found\n");
        return;
    }
    uint64_t ino;
    if (ext4_lookup(ext4_get_current(), parent_ino, name, &st)) {
        /* File exists, just update timestamp (not fully implemented) */
        console_write("touch: ");
        console_write(path);
        console_write(" (updated)\n");
        return;
    }
    if (!ext4_create(ext4_get_current(), parent_ino, name, EXT4_S_IFREG | 0644, &ino)) {
        console_write("touch: failed to create file\n");
        return;
    }
    console_write("touch: created ");
    console_write(path);
    console_putc('\n');
}

static void cmd_rm(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("rm: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 2) {
        console_write("rm: missing operand\n");
        return;
    }
    bool recursive = false;
    int arg_start = 1;
    if (argc > 2 && str_eq(argv[1], "-r")) {
        recursive = true;
        arg_start = 2;
    }
    for (int i = arg_start; i < argc; i++) {
        const char *path = argv[i];
        const char *slash = strrchr(path, '/');
        char dir_path[256] = "/";
        char name[EXT4_NAME_MAX + 1];
        uint64_t parent_ino;
        if (slash) {
            size_t dir_len = slash - path;
            if (dir_len > 0) {
                memcpy(dir_path, path, dir_len);
                dir_path[dir_len] = '\0';
            }
            size_t name_len = strlen(slash + 1);
            if (name_len > EXT4_NAME_MAX) {
                console_write("rm: name too long\n");
                continue;
            }
            memcpy(name, slash + 1, name_len);
            name[name_len] = '\0';
        } else {
            size_t name_len = strlen(path);
            if (name_len > EXT4_NAME_MAX) {
                console_write("rm: name too long\n");
                continue;
            }
            memcpy(name, path, name_len);
            name[name_len] = '\0';
        }
        ext4_stat_t st;
        parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
        if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
            console_write("rm: parent directory not found\n");
            continue;
        }
        if (!ext4_lookup(ext4_get_current(), parent_ino, name, &st)) {
            console_write("rm: cannot remove '");
            console_write(path);
            console_write("': No such file\n");
            continue;
        }
        if (EXT4_S_ISDIR(st.mode) && !recursive) {
            console_write("rm: cannot remove '");
            console_write(path);
            console_write("': Is a directory (use -r)\n");
            continue;
        }
        if (EXT4_S_ISDIR(st.mode)) {
            if (!rm_remove_dir(ext4_get_current(), st.ino, parent_ino, name)) {
                console_write("rm: failed to remove '");
                console_write(path);
                console_write("'\n");
                continue;
            }
            continue;
        }
        if (!ext4_unlink(ext4_get_current(), parent_ino, name, false)) {
            console_write("rm: failed to remove '");
            console_write(path);
            console_write("'\n");
            continue;
        }
    }
}

/* One directory entry captured before we start mutating the tree.
 * ext4_readdir() walks the directory through the driver's single scratch
 * buffer, so the entries must be snapshotted before any create/write/unlink
 * call clobbers that buffer mid-walk. */
typedef struct {
    char name[EXT4_NAME_MAX + 1];
    uint16_t mode;
    uint64_t ino;
    uint64_t size;
} dir_entry_t;

typedef struct {
    dir_entry_t *entries;
    size_t count;
    size_t cap;
} dir_list_t;

static void dir_list_free(dir_list_t *l) {
    if (l->entries) kfree(l->entries);
    l->entries = NULL;
    l->count = 0;
    l->cap = 0;
}

/* Count entries; callback returns false to keep scanning (see ext4_dirent_cb contract: true stops). */
static bool dir_list_count_cb(void *ctx, const ext4_stat_t *st,
                              const char *name, uint32_t name_len) {
    (void)ctx; (void)st; (void)name; (void)name_len;
    return false;
}

/* Snapshot one entry; return false to keep scanning. */
static bool dir_list_fill_cb(void *ctx, const ext4_stat_t *st,
                             const char *name, uint32_t name_len) {
    dir_list_t *l = ctx;
    if (name_len > EXT4_NAME_MAX) return false;
    if (l->entries == NULL || l->count >= l->cap) return true; /* stop when full */
    dir_entry_t *e = &l->entries[l->count++];
    memcpy(e->name, name, name_len);
    e->name[name_len] = '\0';
    e->mode = st->mode;
    e->ino = st->ino;
    e->size = st->size;
    return false;
}

/* Two-pass snapshot into heap so we never put a large dir on the 32KB kernel stack. */
static bool dir_snapshot(ext4_fs_t *fs, uint64_t dir_ino, dir_list_t *out) {
    out->entries = NULL;
    out->count = 0;
    out->cap = 0;

    uint64_t n = ext4_readdir(fs, dir_ino, dir_list_count_cb, NULL);
    if (n == 0) return true;
    out->entries = kmalloc((size_t)n * sizeof(dir_entry_t));
    if (!out->entries) return false;
    out->cap = (size_t)n;
    ext4_readdir(fs, dir_ino, dir_list_fill_cb, out);
    return true;
}

/* Copy a regular file's contents into a freshly created file. */
static bool copy_file_contents(ext4_fs_t *fs, uint64_t src_ino, uint64_t dst_ino,
                               uint64_t size) {
    char *buf = kmalloc(size + 1);
    if (!buf) return false;
    if (ext4_read(fs, src_ino, 0, buf, size) != size) {
        kfree(buf);
        return false;
    }
    bool ok = (ext4_write(fs, dst_ino, 0, buf, size) == size);
    kfree(buf);
    return ok;
}

/* Recursively copy a directory tree. */
static bool cp_copy_dir(ext4_fs_t *fs, uint64_t src_ino, uint64_t dst_parent,
                        const char *dst_name) {
    ext4_stat_t st;
    if (!ext4_stat(fs, src_ino, &st)) return false;

    uint64_t new_dir_ino;
    if (!ext4_mkdir(fs, dst_parent, dst_name, st.mode, &new_dir_ino)) {
        return false;
    }

    dir_list_t list;
    if (!dir_snapshot(fs, src_ino, &list)) {
        return false;
    }

    bool ok = true;
    for (size_t i = 0; i < list.count; i++) {
        dir_entry_t *e = &list.entries[i];
        if (EXT4_S_ISDIR(e->mode)) {
            if (!cp_copy_dir(fs, e->ino, new_dir_ino, e->name)) { ok = false; break; }
        } else if (EXT4_S_ISREG(e->mode)) {
            uint64_t file_ino;
            if (!ext4_create(fs, new_dir_ino, e->name, e->mode, &file_ino) ||
                !copy_file_contents(fs, e->ino, file_ino, e->size)) {
                ok = false;
                break;
            }
        }
    }
    dir_list_free(&list);
    return ok;
}
static void cmd_cp(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("cp: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 3) {
        console_write("cp: missing operand\n");
        return;
    }

    bool recursive = false;
    int arg_start = 1;
    if (argc > 3 && str_eq(argv[1], "-r")) {
        recursive = true;
        arg_start = 2;
    }

    const char *src = argv[arg_start];
    const char *dst = argv[arg_start + 1];
    ext4_stat_t st;
    uint64_t src_ino = resolve_path(ext4_get_current(), src, &st);
    if (!src_ino) {
        console_write("cp: cannot stat '");
        console_write(src);
        console_write("'\n");
        return;
    }
    uint64_t src_size = st.size; /* capture before st is clobbered by dst dir resolve */

    if (EXT4_S_ISDIR(st.mode)) {
        if (!recursive) {
            console_write("cp: omitting directory '");
            console_write(src);
            console_write("' (use -r to copy recursively)\n");
            return;
        }
        /* Recursive directory copy */
        const char *slash = strrchr(dst, '/');
        char dir_path[256] = "/";
        char name[EXT4_NAME_MAX + 1];
        uint64_t parent_ino;
        if (slash) {
            size_t dir_len = slash - dst;
            if (dir_len > 0) {
                memcpy(dir_path, dst, dir_len);
                dir_path[dir_len] = '\0';
            }
            size_t name_len = strlen(slash + 1);
            if (name_len > EXT4_NAME_MAX) {
                console_write("cp: name too long\n");
                return;
            }
            memcpy(name, slash + 1, name_len);
            name[name_len] = '\0';
        } else {
            size_t name_len = strlen(dst);
            if (name_len > EXT4_NAME_MAX) {
                console_write("cp: name too long\n");
                return;
            }
            memcpy(name, dst, name_len);
            name[name_len] = '\0';
        }
        parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
        if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
            console_write("cp: parent directory not found\n");
            return;
        }
        if (!cp_copy_dir(ext4_get_current(), src_ino, parent_ino, name)) {
            console_write("cp: failed to copy directory\n");
            return;
        }
        console_write("cp: copied directory ");
        console_write(src);
        console_write(" -> ");
        console_write(dst);
        console_putc('\n');
        return;
    }
    /* Read source */
    char *buf = kmalloc(src_size + 1);
    if (!buf) {
        console_write("cp: out of memory\n");
        return;
    }
    uint64_t read = ext4_read(ext4_get_current(), src_ino, 0, buf, src_size);
    if (read != src_size) {
        kfree(buf);
        return;
    }
    /* Create destination */
    const char *slash = strrchr(dst, '/');
    char dir_path[256] = "/";
    char name[EXT4_NAME_MAX + 1];
    uint64_t parent_ino;
    if (slash) {
        size_t dir_len = slash - dst;
        if (dir_len > 0) {
            memcpy(dir_path, dst, dir_len);
            dir_path[dir_len] = '\0';
        }
        size_t name_len = strlen(slash + 1);
        if (name_len > EXT4_NAME_MAX) {
            console_write("cp: name too long\n");
            kfree(buf);
            return;
        }
        memcpy(name, slash + 1, name_len);
        name[name_len] = '\0';
    } else {
        size_t name_len = strlen(dst);
        if (name_len > EXT4_NAME_MAX) {
            console_write("cp: name too long\n");
            kfree(buf);
            return;
        }
        memcpy(name, dst, name_len);
        name[name_len] = '\0';
    }
    parent_ino = resolve_path(ext4_get_current(), dir_path, &st);
    if (!parent_ino || !EXT4_S_ISDIR(st.mode)) {
        console_write("cp: parent directory not found\n");
        kfree(buf);
        return;
    }
    uint64_t dst_ino;
    if (!ext4_create(ext4_get_current(), parent_ino, name, EXT4_S_IFREG | 0644, &dst_ino)) {
        console_write("cp: failed to create destination\n");
        kfree(buf);
        return;
    }
    if (ext4_write(ext4_get_current(), dst_ino, 0, buf, src_size) != src_size) {
        console_write("cp: write error\n");
        kfree(buf);
        return;
    }
    console_write("cp: copied ");
    console_write(src);
    console_write(" -> ");
    console_write(dst);
    console_putc('\n');
    kfree(buf);
}

/* Recursively remove a directory tree (for mv cleanup). */
static bool rm_remove_dir(ext4_fs_t *fs, uint64_t dir_ino, uint64_t parent_ino,
                          const char *name) {
    ext4_stat_t st;
    if (!ext4_stat(fs, dir_ino, &st)) return false;

    dir_list_t list;
    if (!dir_snapshot(fs, dir_ino, &list)) {
        return false;
    }

    bool ok = true;
    for (size_t i = 0; i < list.count; i++) {
        dir_entry_t *e = &list.entries[i];
        if (EXT4_S_ISDIR(e->mode)) {
            if (!rm_remove_dir(fs, e->ino, dir_ino, e->name)) { ok = false; break; }
        } else if (EXT4_S_ISREG(e->mode)) {
            if (!ext4_unlink(fs, dir_ino, e->name, false)) { ok = false; break; }
        }
    }
    dir_list_free(&list);
    if (!ok) return false;
    return ext4_unlink(fs, parent_ino, name, true);
}

static void cmd_mv(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("mv: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 3) {
        console_write("mv: missing operand\n");
        return;
    }
    const char *src = argv[1];
    const char *dst = argv[2];
    ext4_stat_t st;
    uint64_t src_ino = resolve_path(ext4_get_current(), src, &st);
    if (!src_ino) {
        console_write("mv: cannot stat '");
        console_write(src);
        console_write("'\n");
        return;
    }
    uint64_t src_size = st.size; /* preserve before st is clobbered */

    const char *slash = strrchr(dst, '/');
    char dir_path[256] = "/";
    char name[EXT4_NAME_MAX + 1];
    uint64_t dst_parent;
    if (slash) {
        size_t dir_len = slash - dst;
        if (dir_len > 0) {
            memcpy(dir_path, dst, dir_len);
            dir_path[dir_len] = '\0';
        }
        size_t name_len = strlen(slash + 1);
        if (name_len > EXT4_NAME_MAX) {
            console_write("mv: name too long\n");
            return;
        }
        memcpy(name, slash + 1, name_len);
        name[name_len] = '\0';
    } else {
        size_t name_len = strlen(dst);
        if (name_len > EXT4_NAME_MAX) {
            console_write("mv: name too long\n");
            return;
        }
        memcpy(name, dst, name_len);
        name[name_len] = '\0';
    }
    ext4_stat_t dst_st;
    dst_parent = resolve_path(ext4_get_current(), dir_path, &dst_st);
    if (!dst_parent || !EXT4_S_ISDIR(dst_st.mode)) {
        console_write("mv: parent directory not found\n");
        return;
    }
    /* Check if destination exists and is directory */
    ext4_stat_t lookup_st;
    if (ext4_lookup(ext4_get_current(), dst_parent, name, &lookup_st) && EXT4_S_ISDIR(lookup_st.mode)) {
        /* Move into directory: use source basename */
        const char *src_slash = strrchr(src, '/');
        const char *src_name = src_slash ? src_slash + 1 : src;
        size_t name_len = strlen(src_name);
        if (name_len > EXT4_NAME_MAX) {
            console_write("mv: name too long\n");
            return;
        }
        memcpy(name, src_name, name_len);
        name[name_len] = '\0';
    }

    if (EXT4_S_ISDIR(st.mode)) {
        /* Recursive directory move: copy + remove */
        if (!cp_copy_dir(ext4_get_current(), src_ino, dst_parent, name)) {
            console_write("mv: failed to copy directory\n");
            return;
        }
        /* Remove source directory recursively */
        const char *src_slash = strrchr(src, '/');
        char src_dir[256] = "/";
        char src_name[EXT4_NAME_MAX + 1];
        uint64_t src_parent;
        if (src_slash) {
            size_t dir_len = src_slash - src;
            if (dir_len > 0) {
                memcpy(src_dir, src, dir_len);
                src_dir[dir_len] = '\0';
            }
            size_t name_len = strlen(src_slash + 1);
            memcpy(src_name, src_slash + 1, name_len);
            src_name[name_len] = '\0';
        } else {
            size_t name_len = strlen(src);
            memcpy(src_name, src, name_len);
            src_name[name_len] = '\0';
        }
        src_parent = resolve_path(ext4_get_current(), src_dir, &st);
        if (src_parent && EXT4_S_ISDIR(st.mode)) {
            rm_remove_dir(ext4_get_current(), src_ino, src_parent, src_name);
        }
        console_write("mv: moved ");
        console_write(src);
        console_write(" -> ");
        console_write(dst);
        console_putc('\n');
        return;
    }
    /* Read source */
    char *buf = kmalloc(src_size + 1);
    if (!buf) {
        console_write("mv: out of memory\n");
        return;
    }
    uint64_t read = ext4_read(ext4_get_current(), src_ino, 0, buf, src_size);
    if (read != src_size) {
        console_write("mv: read error\n");
        kfree(buf);
        return;
    }
    uint64_t dst_ino;
    if (!ext4_create(ext4_get_current(), dst_parent, name, EXT4_S_IFREG | 0644, &dst_ino)) {
        console_write("mv: failed to create destination\n");
        kfree(buf);
        return;
    }
    if (ext4_write(ext4_get_current(), dst_ino, 0, buf, src_size) != src_size) {
        console_write("mv: write error\n");
        kfree(buf);
        return;
    }
    /* Unlink source */
    const char *src_slash = strrchr(src, '/');
    char src_dir[256] = "/";
    char src_name[EXT4_NAME_MAX + 1];
    uint64_t src_parent;
    if (src_slash) {
        size_t dir_len = src_slash - src;
        if (dir_len > 0) {
            memcpy(src_dir, src, dir_len);
            src_dir[dir_len] = '\0';
        }
        size_t name_len = strlen(src_slash + 1);
        memcpy(src_name, src_slash + 1, name_len);
        src_name[name_len] = '\0';
    } else {
        size_t name_len = strlen(src);
        memcpy(src_name, src, name_len);
        src_name[name_len] = '\0';
    }
    src_parent = resolve_path(ext4_get_current(), src_dir, &st);
    if (src_parent && EXT4_S_ISDIR(st.mode)) {
        ext4_unlink(ext4_get_current(), src_parent, src_name, false);
    }
    console_write("mv: moved ");
    console_write(src);
    console_write(" -> ");
    console_write(dst);
    console_putc('\n');
    kfree(buf);
}

static void cmd_df(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!ext4_get_current()) {
        console_write("df: no ext4 filesystem mounted\n");
        return;
    }
    uint64_t total_b, free_b, total_i, free_i;
    ext4_space(ext4_get_current(), &total_b, &free_b, &total_i, &free_i);
    console_write("Filesystem     Blocks      Free   Inodes   Free\n");
    console_write("ext4-root  ");
    print_u64(total_b / 1024);
    console_write("  ");
    print_u64(free_b / 1024);
    console_write("  ");
    print_u64(total_i);
    console_write("  ");
    print_u64(free_i);
    console_putc('\n');
}

static void cmd_exit(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("Use 'halt' to stop the machine.\n");
}

static void cmd_uname(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("Helix OS\n");
}

static void cmd_whoami(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write(accounts_session());
    console_write("\n");
}

static void cmd_chmod(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("chmod: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 3) {
        console_write("chmod: missing operand\n");
        console_write("usage: chmod <mode> <file>\n");
        return;
    }
    uint64_t mode;
    if (!parse_u64(argv[1], &mode)) {
        console_write("chmod: invalid mode\n");
        return;
    }
    const char *path = argv[2];
    ext4_stat_t st;
    uint64_t ino = resolve_path(ext4_get_current(), path, &st);
    if (!ino) {
        console_write("chmod: cannot access '");
        console_write(path);
        console_write("': No such file or directory\n");
        return;
    }
    /* ext4_truncate with new mode is a simplified implementation.
     * Real implementation would use chmod syscall / inode update. */
    console_write("chmod: mode change not fully supported in ext4 driver\n");
}

static void cmd_chown(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("chown: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 3) {
        console_write("chown: missing operand\n");
        console_write("usage: chown <owner>[:<group>] <file>\n");
        return;
    }
    const char *path = argv[2];
    ext4_stat_t st;
    uint64_t ino = resolve_path(ext4_get_current(), path, &st);
    if (!ino) {
        console_write("chown: cannot access '");
        console_write(path);
        console_write("': No such file or directory\n");
        return;
    }
    /* Simplified - user/group management not fully implemented */
    console_write("chown: user management not implemented\n");
}

static void cmd_mkusr(int argc, char **argv) {
    if (argc < 3) {
        console_write("mkusr: missing username or password\n");
        console_write("usage: mkusr <username> <password>\n");
        return;
    }
    if (!ext4_get_current()) {
        console_write("mkusr: no ext4 filesystem mounted\n");
        return;
    }
    if (!accounts_name_valid(argv[1])) {
        console_write("mkusr: names use letters, digits, '-' and '_', and start with a letter\n");
        return;
    }
    uint32_t uid = 0;
    if (!accounts_create(argv[1], argv[2], &uid)) {
        console_write("mkusr: could not create '");
        console_write(argv[1]);
        console_write("' (name taken, table full, or password too long)\n");
        return;
    }
    console_write("mkusr: created '");
    console_write(argv[1]);
    console_write("' (uid ");
    console_write_dec(uid);
    console_write(")\n");
}

static void cmd_users(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("root (uid 0, console)\n");
    for (uint32_t i = 0; i < accounts_count(); i++) {
        console_write(accounts_name(i));
        console_write("\n");
    }
}

static void cmd_su(int argc, char **argv) {
    if (argc < 2) {
        console_write("su: missing username\n");
        console_write("usage: su <username> [password]   (root needs no password)\n");
        return;
    }
    if (strcmp(argv[1], "root") == 0) {
        accounts_set_session("root", 0);
        return;
    }
    if (argc < 3) {
        console_write("su: password required\n");
        return;
    }
    uint32_t uid = 0;
    if (!accounts_verify(argv[1], argv[2], &uid)) {
        console_write("su: authentication failed\n");
        return;
    }
    accounts_set_session(argv[1], uid);
}

static void cmd_passwd(int argc, char **argv) {
    if (argc < 2) {
        console_write("passwd: missing new password\n");
        console_write("usage: passwd <new-password>\n");
        return;
    }
    const char *who = accounts_session();
    if (strcmp(who, "root") == 0) {
        console_write("passwd: root is the console and has no password entry\n");
        return;
    }
    if (!accounts_set_password(who, argv[1])) {
        console_write("passwd: could not save the new password\n");
        return;
    }
    console_write("passwd: password changed for '");
    console_write(who);
    console_write("'\n");
}

static void cmd_dosu(int argc, char **argv) {
    if (argc < 3) {
        console_write("dosu: missing username or command\n");
        console_write("usage: dosu <username> <command> [args...]\n");
        return;
    }
    console_write("dosu: would execute '");
    for (int i = 2; i < argc; i++) {
        if (i > 2) console_putc(' ');
        console_write(argv[i]);
    }
    console_write("' as user '");
    console_write(argv[1]);
    console_write("' (not yet implemented)\n");
}

static bool list_dir_cb(void *ctx, const ext4_stat_t *st,
                        const char *name, uint32_t name_len);

static void cmd_find(int argc, char **argv) {
    if (!ext4_get_current()) {
        console_write("find: no ext4 filesystem mounted\n");
        return;
    }
    if (argc < 2) {
        console_write("find: missing path\n");
        console_write("usage: find <path>\n");
        return;
    }
    const char *path = argv[1];
    ext4_stat_t st;
    uint64_t ino = resolve_path(ext4_get_current(), path, &st);
    if (!ino) {
        console_write("find: '");
        console_write(path);
        console_write("': No such file or directory\n");
        return;
    }
    if (!EXT4_S_ISDIR(st.mode)) {
        console_write("find: '");
        console_write(path);
        console_write("': Not a directory\n");
        return;
    }
    /* Simple directory listing */
    ext4_readdir(ext4_get_current(), ino, list_dir_cb, NULL);
}

static bool list_dir_cb(void *ctx, const ext4_stat_t *st,
                        const char *name, uint32_t name_len) {
    (void)ctx;
    if (name_len > 255) name_len = 255;
    char buf[256];
    memcpy(buf, name, name_len);
    buf[name_len] = '\0';
    console_write(buf);
    if (EXT4_S_ISDIR(st->mode)) console_write("/");
    console_putc('\n');
    return false;  /* continue */
}

static void cmd_free(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("              total        used        free      shared  buff/cache   available\n");
    kprintf("Mem:  %10llu %10llu %10llu %10llu %10llu %10llu\n",
            (unsigned long long)(memory_usable_bytes() / 1024),
            (unsigned long long)((memory_usable_bytes() - pmm_free_bytes()) / 1024),
            (unsigned long long)(pmm_free_bytes() / 1024),
            0ULL, 0ULL,
            (unsigned long long)(pmm_free_bytes() / 1024));
    kprintf("Swap: %10llu %10llu %10llu\n", 0ULL, 0ULL, 0ULL);
}

static void print_padded2(uint64_t value) {
    if (value < 10) console_putc('0');
    console_write_dec(value);
}

static void cmd_date(int argc, char **argv) {
    (void)argc; (void)argv;
    int year, month, day, hour, minute, second, weekday;
    time_now_utc(&year, &month, &day, &hour, &minute, &second, &weekday);
    static const char *const wd[7] = {
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
    };
    static const char *const mn[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    if (year == 0) {
        console_write("date: no wall clock available\n");
        return;
    }
    console_write(wd[(weekday >= 0 && weekday < 7) ? weekday : 0]);
    console_putc(' ');
    console_write(mn[(month >= 1 && month <= 12) ? month - 1 : 0]);
    console_putc(' ');
    if (day < 10) console_putc(' ');
    console_write_dec(day);
    console_putc(' ');
    print_padded2(hour);
    console_putc(':');
    print_padded2(minute);
    console_putc(':');
    print_padded2(second);
    console_putc(' ');
    console_write("UTC ");
    console_write_dec(year);
    console_putc('\n');
}

static void cmd_time(int argc, char **argv) {
    (void)argc; (void)argv;
    int year, month, day, hour, minute, second, weekday;
    time_now_utc(&year, &month, &day, &hour, &minute, &second, &weekday);
    if (year == 0) {
        console_write("time: no wall clock available\n");
        return;
    }
    print_padded2(hour);
    console_putc(':');
    print_padded2(minute);
    console_putc(':');
    print_padded2(second);
    console_putc('\n');
}

static void cmd_ps(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("PID  TTY          TIME CMD\n");
    kprintf("  0  kernel      00:00:00 [kernel]\n");
    kprintf("  1  kernel      00:00:00 [thread_receiver]\n");
    kprintf("  2  kernel      00:00:00 [thread_sender]\n");
    /* TODO: walk thread list and show user processes */
}

static void cmd_kill(int argc, char **argv) {
    (void)argc; (void)argv;
    console_write("kill: process management not implemented (no user processes yet)\n");
}

static void cmd_mount(int argc, char **argv) {
    if (argc < 3) {
        console_write("mount: missing operand\n");
        console_write("usage: mount <device> <mountpoint> [-t fstype]\n");
        return;
    }
    console_write("mount: ");
    console_write(argv[1]);
    console_write(" on ");
    console_write(argv[2]);
    console_write(" (not yet implemented)\n");
}

static void cmd_umount(int argc, char **argv) {
    if (argc < 2) {
        console_write("umount: missing mountpoint\n");
        console_write("usage: umount <mountpoint>\n");
        return;
    }
    console_write("umount: ");
    console_write(argv[1]);
    console_write(" (not yet implemented)\n");
}

static void cmd_true(int argc, char **argv) {
    (void)argc; (void)argv;
    shell_set_status(0);  /* `if true then` needs to hear it: fn returns void */
    console_write("true: returning success (exit code 0)\n");
    return;
}

static void cmd_false(int argc, char **argv) {
    (void)argc; (void)argv;
    shell_set_status(1);
    console_write("false: returning failure (exit code 1)\n");
    return;
}

/* Generate a quarter second of stereo PCM without using kernel FPU registers.
 * The 48-sample period gives a 1 kHz tone at the backend's 48 kHz rate. */
static void cmd_audiotest(int argc, char **argv) {
    static int16_t samples[12000 * 2];
    static const int16_t quarter[] = {
        0, 1045, 2071, 3061, 4000, 4870, 5657,
        6349, 6928, 7381, 7727, 7932, 8000
    };
    (void)argc;
    (void)argv;
    for (unsigned i = 0; i < 12000; i++) {
        unsigned phase = i % 48u;
        unsigned quadrant = phase / 12u;
        unsigned index = phase % 12u;
        if (quadrant & 1u) index = 12u - index;
        int16_t sample = quarter[index];
        if (quadrant >= 2u) sample = -sample;
        samples[2u * i] = sample;
        samples[2u * i + 1u] = sample;
    }
    console_write(audio_play_pcm(samples, 12000) ?
                  "audiotest: playback complete\n" :
                  "audiotest: playback failed or HDA route unavailable\n");
}

/* The table */
const command_t helix_commands[] = {
    {"audiotest", "play a short HDA stereo test tone", cmd_audiotest},
    {"help",    "list available commands",              cmd_help},
    {"sysinfo", "system information (Neofetch-style)",  cmd_sysinfo},
    {"neofetch","alias for sysinfo",                    cmd_neofetch},
    {"about",   "alias for sysinfo",                    cmd_about},
    {"cpu",     "show CPU vendor and brand",            cmd_cpu},
    {"mem",     "show the physical memory map",         cmd_mem},
    {"pmm",     "physical frame allocator statistics",   cmd_pmm},
    {"heap",    "kernel heap statistics",                cmd_heap},
    {"memtest", "exercise kmalloc/kfree",                cmd_memtest},
    {"vmtest",  "exercise map/unmap/protect",            cmd_vmtest},
    {"stacktest","verify guarded NX kernel stack",       cmd_stacktest},
    {"objects", "show object manager statistics",        cmd_objects},
    {"objtest", "exercise objects and handles",          cmd_objtest},
    {"captest", "exercise capability rights and revocation", cmd_captest},
    {"ipctest", "channel timeouts and wake-ups self-test", cmd_ipctest},
    {"threadtest", "thread lifecycle: finished threads are reaped and their stacks recycled", cmd_threadtest},
    {"authtest", "per-process authority mask: calls refused after pledge, no widening, children inherit", cmd_authtest},
    {"preempttest", "ring-3 processes are preempted: a spinning process cannot starve a sleeper", cmd_preempttest},
    {"guardtest", "thread stacks have an unmapped guard page below them", cmd_guardtest},
    {"netstress", "network stress test: concurrent ping, TCP, UDP and polling from preempted threads", cmd_netstress},
    {"ext4stress", "ext4 stress test: concurrent create/write/read/unlink with preempting threads", cmd_ext4stress},
    {"zombietest", "unwaited finished processes are reclaimed so spawn never sticks at the limit", cmd_zombietest},
    {"faulttest", "ring-3 processes that crash are contained (page fault, #UD, #GP, #DE, stack)", cmd_faulttest},
    {"objstress", "object/handle stress test with preempting threads", cmd_objstress},
    {"heaptest", "kernel heap stress test with preempting threads", cmd_heaptest},
    {"ticks",   "show the PIT timer tick count",         cmd_ticks},
    {"swint",   "software-trigger the timer vector",      cmd_swint},
    {"pitcount","read the raw PIT counter (diagnostic)",  cmd_pitcount},
    {"fault",   "deliberately trigger a CPU exception",  cmd_fault},
    {"uptime",  "time since boot",                      cmd_uptime},
    {"echo",    "print the arguments back",             cmd_echo},
    {"history", "list the commands typed so far",       cmd_history},
    {"calc",    "integer calculator: calc 2 + 3",       cmd_calc},
    {"architect", "a joke (the Backrooms)",             cmd_architect},
    {"clear",   "clear the screen",                     cmd_clear},
    {"color",   "turn ANSI colour on/off: color on|off", cmd_color},
    {"version", "show the OS version",                  cmd_version},
    {"usb",     "USB controllers, hubs and HID devices", cmd_usb},
    {"t2info",  "Apple T2 security SoC mailbox status", cmd_t2info},
    {"usermode", "run a test program in ring 3", cmd_usermode},
    {"usershell", "run the userland shell in ring 3 (type exit to return)", cmd_usershell},
    {"init",    "run /bin/init (PID 1) in ring 3; it starts /bin/sh", cmd_init},
    {"exec",    "run a program from the root: exec <path> [args...]", cmd_exec},
    {"desktop", "start the graphical desktop (Start, My Computer, Esc to leave)", cmd_desktop},
    {"log",     "show the kernel event log (log clear | log serial on|off)", cmd_log},
    {"net",     "network card: MAC, link, frame counters (net test: ARP self-test)", cmd_net},
    {"ping",    "ping an address or host name: ping <a.b.c.d | name> (four echo requests)", cmd_ping},
    {"nslookup", "resolve a host name with the DNS server: nslookup <name>", cmd_nslookup},
    {"tcpget", "fetch a path over TCP: tcpget <a.b.c.d> <port> <path>", cmd_tcpget},
    {"fetch", "HTTP GET of an http:// address: fetch <http://host[:port]/path>", cmd_fetch},
    {"gpu", "list the display outputs of the virtio-gpu device", cmd_gpu},
    {"acpi", "list the firmware's ACPI tables", cmd_acpi},
    {"spi", "Intel LPSS GSPI controller state (MacBook Air SPI)", cmd_spi},
    {"xhci", "xHCI (USB 3) controller discovery, read-only", cmd_xhci},
    {"disk", "list SATA disks on the AHCI controller and read sector 0", cmd_disk},
    {"vblk", "the virtio block device: size, or `vblk selftest`", cmd_vblk},
    {"rdrv", "run the virtio-blk driver in ring 3 on the second virtio disk", cmd_rdrv},
    {"input", "list input devices; `input selftest` checks the input subsystem", cmd_input},
    {"shm", "show pages held by shared-memory regions: shm [label]", cmd_shm},
    {"rust", "run the Rust part of the kernel's self-test (docs/44-rust.md)", cmd_rust},
    {"rsvc", "run the ring-3 virtio-blk driver as a block service the kernel shell uses over a channel", cmd_rsvc},
    {"iotest", "give a ring-3 process I/O-port capabilities and check its rights", cmd_iotest},
    {"devtest", "give a ring-3 process device-region capabilities and check its rights", cmd_devtest},
    {"fat", "read a FAT32 volume on a block device: info, ls, cat, sum", cmd_fat},
    {"tcplisten", "accept one TCP connection on a port, answer one line, close", cmd_tcplisten},
    {"tcpsink", "accept one TCP connection and count the bytes it sends", cmd_tcpsink},
    {"tcpsend", "connect to a host, send COUNT bytes of a fixed pattern, close", cmd_tcpsend},
    {"netdrop", "test hook: skip sending every Nth outgoing TCP data segment (0 = off)", cmd_netdrop},
    {"topcase", "read-only probe of the Apple top-case keyboard over SPI", cmd_topcase},
    {"pci", "list every PCI function: vendor:device, class, BAR0", cmd_pci},
    {"dhcp",    "get a network address from a DHCP server (replaces the static address)", cmd_dhcp},
    {"halt",    "halt the machine",                     cmd_halt},
    {"reboot",  "restart the machine",                  cmd_reboot},
    {"fsinfo",  "show filesystem information",          cmd_fsinfo},
    {"ls",      "list directory contents",              cmd_ls},
    {"cat",     "display file contents",                cmd_cat},
    {"cd",      "change working directory",             cmd_cd},
    {"pwd",     "print working directory",              cmd_pwd},
    {"mkdir",   "create a directory",                   cmd_mkdir},
    {"rmdir",   "remove a directory",                   cmd_rmdir},
    {"touch",   "create or update a file",              cmd_touch},
    {"rm",      "remove files",                         cmd_rm},
    {"cp",      "copy a file (-r for directories)",     cmd_cp},
    {"mv",      "move or rename a file/directory",      cmd_mv},
    {"df",      "show disk free space",                 cmd_df},
    {"uname",   "show OS name",                         cmd_uname},
    {"whoami",  "show current user",                    cmd_whoami},
    {"chmod",   "change file mode bits",                cmd_chmod},
    {"chown",   "change file owner",                    cmd_chown},
    {"mkusr",   "create a user account",                cmd_mkusr},
    {"su",      "switch user identity",                 cmd_su},
    {"users",   "list user accounts",                   cmd_users},
    {"passwd",  "change the current user's password",   cmd_passwd},
    {"dosu",    "switch user and execute command",       cmd_dosu},
    {"find",    "search for files in a directory tree", cmd_find},
    {"exit",    "halt the machine",                     cmd_exit},
    {"free",    "show free memory summary",              cmd_free},
    {"date",    "show current date and time",            cmd_date},
    {"time",    "show current system time",              cmd_time},
    {"ps",      "show running processes",               cmd_ps},
    {"kill",    "terminate a process",                   cmd_kill},
    {"mount",   "mount a filesystem",                   cmd_mount},
    {"umount",  "unmount a filesystem",                 cmd_umount},
    {"true",    "do nothing, successfully",              cmd_true},
    {"false",   "do nothing, unsuccessfully",           cmd_false},

    {"sh",      "run a helixsh script file: sh <file.sh> (if/else/fi, # comments, $VAR)", cmd_sh},
    {"export",  "set a shell variable: export NAME=VALUE (no arguments: list them)", cmd_export},
    {"unset",   "remove a shell variable: unset NAME",   cmd_unset},
    {"test",    "test a condition: test -f FILE | test A = B | test A -eq B (also [ ... ])", cmd_test},
};

const size_t helix_command_count = sizeof(helix_commands) / sizeof(helix_commands[0]);
