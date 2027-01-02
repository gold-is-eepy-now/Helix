/* syscall.c — system call interface for user space.
 *
 * M9 milestone: native system-call entry and exit.
 *
 * The kernel exposes a native ABI through the `syscall` instruction.
 * User processes call into the kernel via the syscall gate in the IDT,
 * then the kernel examines the syscall number and arguments (rax, rdi,
 * rsi, rdx, r10, r8, r9) as per the x86_64 ABI and dispatches to the
 * appropriate implementation.
 *
 * All system call handlers share the same signature (7 uint64_t args),
 * matching the x86_64 ABI where the kernel passes all arguments
 * regardless of arity.
 *
 * The system call table is placed in .syscall_table section for the
 * entry stub to locate.
 */

#include <stddef.h>
#include <stdint.h>

#include "authority.h"
#include "console.h"
#include "heap.h"
#include "input.h"
#include "object.h"
#include "panic.h"
#include "syscall.h"
#include "service.h"
#include "socket.h"
#include "klog.h"
#include "thread.h"
#include "time.h"
#include "channel.h"
#include "device.h"
#include "ioport.h"
#include "irq.h"
#include "uhandle.h"
#include "usermode.h"
#include "vmm.h"
#include "ext4.h"
#include "kstring.h"
#include "ufile.h"
#include "usermem.h"

/* Per-process system call table. Currently one system table for kernel
 * initialization; M9 will add per-process tables when user threads exist.
 * Placed in .syscall_table section so the entry stub can locate it. */
__attribute__((section(".syscall_table")))
syscall_handler_t syscall_table[64u] = {0};

/* Forward declarations — all use the full 7-argument ABI signature. */
static uint64_t handle_test(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_alloc(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_free(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_map(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_unmap(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_thread_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_thread_exit(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_thread_yield(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_channel_send(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_channel_recv(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_channel_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_sleep_ms(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_uptime_ms(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_time(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_spawn(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_wait(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_device_map(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_shm_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_device_info(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_handle_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_handle_close(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_handle_duplicate(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_handle_get(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_object_lookup(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_object_release(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_object_count(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_object_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_object_retain(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_read(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_write(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_read_input(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_exit(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_brk(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_execve(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_debug_write(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_open(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_pledge(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_irq_wait(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_irq_ack(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_ioport_in(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_ioport_out(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_channel_send_handle(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_channel_recv_handle(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_service_register(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_service_lookup(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_service_unregister(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_socket(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_fd_close(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
static uint64_t handle_lseek(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);

void syscall_init(void) {
    uhandle_init();
    for (size_t i = 0; i < 64u; i++) {
        syscall_table[i] = NULL;
    }

    syscall_table[SYSCALL_TEST]          = handle_test;
    syscall_table[SYSCALL_ALLOC]         = handle_alloc;
    syscall_table[SYSCALL_FREE]          = handle_free;
    syscall_table[SYSCALL_MAP]           = handle_map;
    syscall_table[SYSCALL_UNMAP]         = handle_unmap;
    syscall_table[SYSCALL_THREAD_CREATE] = handle_thread_create;
    syscall_table[SYSCALL_THREAD_EXIT]   = handle_thread_exit;
    syscall_table[SYSCALL_THREAD_YIELD]  = handle_thread_yield;
    syscall_table[SYSCALL_CHANNEL_SEND]  = handle_channel_send;
    syscall_table[SYSCALL_CHANNEL_RECV]  = handle_channel_recv;
    syscall_table[SYSCALL_CHANNEL_CREATE] = handle_channel_create;
    syscall_table[SYSCALL_SLEEP_MS]     = handle_sleep_ms;
    syscall_table[SYSCALL_UPTIME_MS]    = handle_uptime_ms;
    syscall_table[SYSCALL_TIME]         = handle_time;
    syscall_table[SYSCALL_SPAWN]        = handle_spawn;
    syscall_table[SYSCALL_WAIT]         = handle_wait;
    syscall_table[SYSCALL_DEVICE_MAP]   = handle_device_map;
    syscall_table[SYSCALL_DEVICE_INFO]  = handle_device_info;
    syscall_table[SYSCALL_SHM_CREATE]   = handle_shm_create;
    syscall_table[SYSCALL_PLEDGE]       = handle_pledge;
    syscall_table[SYSCALL_IRQ_WAIT]     = handle_irq_wait;
    syscall_table[SYSCALL_IRQ_ACK]      = handle_irq_ack;
    syscall_table[SYSCALL_IOPORT_IN]    = handle_ioport_in;
    syscall_table[SYSCALL_IOPORT_OUT]   = handle_ioport_out;
    syscall_table[SYSCALL_CHANNEL_SEND_HANDLE] = handle_channel_send_handle;
    syscall_table[SYSCALL_CHANNEL_RECV_HANDLE] = handle_channel_recv_handle;
    syscall_table[SYSCALL_SERVICE_REGISTER] = handle_service_register;
    syscall_table[SYSCALL_SERVICE_LOOKUP] = handle_service_lookup;
    syscall_table[SYSCALL_SERVICE_UNREGISTER] = handle_service_unregister;
    syscall_table[SYSCALL_SOCKET] = handle_socket;
    syscall_table[SYSCALL_HANDLE_CREATE] = handle_handle_create;
    syscall_table[SYSCALL_HANDLE_CLOSE]  = handle_handle_close;
    syscall_table[SYSCALL_HANDLE_DUPLICATE] = handle_handle_duplicate;
    syscall_table[SYSCALL_HANDLE_GET]    = handle_handle_get;
    syscall_table[SYSCALL_OBJECT_LOOKUP] = handle_object_lookup;
    syscall_table[SYSCALL_OBJECT_RELEASE] = handle_object_release;
    syscall_table[SYSCALL_OBJECT_COUNT]  = handle_object_count;
    syscall_table[SYSCALL_OBJECT_CREATE] = handle_object_create;
    syscall_table[SYSCALL_OBJECT_RETAIN] = handle_object_retain;
    syscall_table[SYSCALL_READ]          = handle_read;
    syscall_table[SYSCALL_WRITE]         = handle_write;
    syscall_table[SYSCALL_READ_INPUT]    = handle_read_input;
    syscall_table[SYSCALL_EXIT]          = handle_exit;
    syscall_table[SYSCALL_BRK]           = handle_brk;
    syscall_table[SYSCALL_EXECVE]        = handle_execve;
    syscall_table[SYSCALL_DEBUG_WRITE]   = handle_debug_write;
    syscall_table[SYSCALL_OPEN]          = handle_open;
    syscall_table[SYSCALL_CLOSE]         = handle_fd_close;
    syscall_table[SYSCALL_LSEEK]         = handle_lseek;
    syscall_table[SYSCALL_STAT]          = sys_stat;
    syscall_table[SYSCALL_LISTDIR]       = sys_listdir;
    syscall_table[SYSCALL_MKDIR]         = sys_mkdir;
    syscall_table[SYSCALL_UNLINK]        = sys_unlink;
    syscall_table[SYSCALL_RMDIR]         = sys_rmdir;
    syscall_table[SYSCALL_TRUNCATE]      = sys_truncate;
    syscall_table[SYSCALL_NET_PING]      = sys_net_ping;
    syscall_table[SYSCALL_NET_RESOLVE]   = sys_net_resolve;
}

/* -- Handler implementations ------------------------------------------ */

static uint64_t handle_test(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    kprintf("[syscall] test arg1=%llu\n", a1);
    return 0;
}

/* SYS_ALLOC, SYS_FREE, SYS_MAP, SYS_UNMAP, SYS_THREAD_CREATE and SYS_THREAD_EXIT are the kernel's
 * own smoke-test calls: they take raw kernel pointers, raw physical addresses or a code address to
 * run in ring 0. A ring-3 process must not reach them, so they fail there. Ring 3 gets memory
 * from brk and device memory from SYS_DEVICE_MAP. */
static bool kernel_only_call(void) {
    return usermode_is_active();
}

static uint64_t handle_alloc(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (kernel_only_call()) return UINT64_MAX;
    void *ptr = kmalloc(a1);
    if (ptr == NULL) return UINT64_MAX;
    kprintf("[syscall] alloc %llu bytes at %p\n", a1, ptr);
    return (uint64_t)(uintptr_t)ptr;
}

static uint64_t handle_free(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (kernel_only_call()) return UINT64_MAX;
    kfree((void *)(uintptr_t)a1);
    kprintf("[syscall] free %p\n", (void *)(uintptr_t)a1);
    return 0;
}

static uint64_t handle_map(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a3;
    if (kernel_only_call()) return UINT64_MAX;
    if (!vmm_map(a1, a2, VMM_PRESENT | VMM_WRITE)) {
        return UINT64_MAX;
    }
    kprintf("[syscall] map %p -> %p\n", a1, a2);
    return 0;
}

static uint64_t handle_unmap(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (kernel_only_call()) return UINT64_MAX;
    if (!vmm_unmap(a1)) {
        return UINT64_MAX;
    }
    kprintf("[syscall] unmap %p\n", a1);
    return 0;
}

static uint64_t handle_thread_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (kernel_only_call()) return UINT64_MAX;
    thread_t *t = thread_create((void (*)(void))(uintptr_t)a1);
    if (t == NULL) return UINT64_MAX;
    kprintf("[syscall] thread created\n");
    return (uint64_t)(uintptr_t)t;
}

static uint64_t handle_thread_exit(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (kernel_only_call()) return UINT64_MAX;
    kprintf("[syscall] thread exiting\n");
    thread_exit_current();
    return 0;
}

static uint64_t handle_thread_yield(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    thread_yield();
    return 0;
}

/* Sleep for at least `ms` milliseconds without spinning: the thread parks on the timer
 * (thread_block_until) and the CPU halts until a tick. The cap keeps one call from
 * tying up the machine by mistake. */
static uint64_t handle_sleep_ms(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    uint64_t ms = a1 > 60000u ? 60000u : a1;
    thread_sleep_ms((uint32_t)ms);
    return 0;
}

static uint64_t handle_uptime_ms(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return thread_now() * THREAD_TICK_MS;
}

/* Wall-clock seconds since the Unix epoch (boot epoch from the CMOS RTC plus uptime), or 0
 * when the kernel has no wall clock. */
static uint64_t handle_time(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return time_epoch();
}

/* Ring-3 channels. A channel is an object, and a process reaches it only through a handle in
 * its own table, so the rights on the handle decide what may be done. The message is one
 * 64-bit word. A timeout of CHANNEL_WAIT_FOREVER waits without a limit. While a process
 * waits, only that process runs (thread.c, wait_for_wakeup), so a timeout is the only way
 * out unless the partner is another process. */
static bool channel_timeout_arg(uint64_t a3, bool *forever, uint32_t *ms) {
    if (a3 > CHANNEL_WAIT_FOREVER) return false;
    *forever = (a3 == CHANNEL_WAIT_FOREVER);
    *ms = (uint32_t)a3;
    return true;
}

static uint64_t handle_channel_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    object_t *obj = object_create(OBJECT_TYPE_CHANNEL, sizeof(channel_t), NULL);
    if (obj == NULL) return UINT64_MAX;
    handle_t h = handle_create(uhandle_table(), obj,
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE |
                               OBJECT_RIGHT_INSPECT);
    /* The handle table holds its own reference now; drop the one object_create returned. */
    object_release(obj);
    if (h == 0) return UINT64_MAX;
    return h;
}

static uint64_t handle_channel_send(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    bool forever = false;
    uint32_t ms = 0;
    if (!channel_timeout_arg(a3, &forever, &ms)) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_WRITE, OBJECT_TYPE_CHANNEL);
    if (obj == NULL) return UINT64_MAX;
    channel_t *ch = (channel_t *)object_payload(obj);
    bool ok;
    if (forever) {
        channel_send(ch, a2);
        ok = true;
    } else {
        ok = channel_send_timeout(ch, a2, ms);
    }
    object_release(obj);
    return ok ? 0 : UINT64_MAX;
}

static uint64_t handle_channel_recv(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    bool forever = false;
    uint32_t ms = 0;
    if (!channel_timeout_arg(a3, &forever, &ms)) return UINT64_MAX;
    /* Check the destination before blocking: a bad pointer must not wait for a message. */
    if (!usermem_valid(a2, sizeof(uint64_t), true)) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_READ, OBJECT_TYPE_CHANNEL);
    if (obj == NULL) return UINT64_MAX;
    channel_t *ch = (channel_t *)object_payload(obj);
    /* Receive into a kernel variable; the user copy happens only once a message arrived. */
    uint64_t value = 0;
    bool ok;
    if (forever) {
        ok = channel_recv(ch, &value);
    } else {
        ok = channel_recv_timeout(ch, &value, ms);
    }
    object_release(obj);
    if (!ok) return UINT64_MAX;
    if (!usermem_copy_out(a2, &value, sizeof(value))) return UINT64_MAX;
    return 0;
}

/* SYS_CHANNEL_SEND_HANDLE(chan, word, timeout_ms, handle, rights): like SYS_CHANNEL_SEND, and the
 * message also carries a capability. Needs WRITE on the channel and DUPLICATE on `handle`;
 * `rights` must be a non-empty subset of the rights the handle holds, so a capability can be passed
 * on but never widened. The caller keeps its own handle. If the receiver uses the plain receive
 * call, the capability is dropped. */
static uint64_t handle_channel_send_handle(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a6; (void)a7;
    bool forever = false;
    uint32_t ms = 0;
    if (!channel_timeout_arg(a3, &forever, &ms)) return UINT64_MAX;
    if (a4 > UINT32_MAX || a5 == 0 || (a5 & ~(uint64_t)OBJECT_RIGHT_ALL) != 0) return UINT64_MAX;
    handle_info_t info;
    if (!handle_inspect(uhandle_table(), (handle_t)a4, &info)) return UINT64_MAX;
    if ((info.rights & OBJECT_RIGHT_DUPLICATE) == 0 || ((uint32_t)a5 & ~info.rights) != 0) return UINT64_MAX;
    object_t *payload = handle_get(uhandle_table(), (handle_t)a4, OBJECT_RIGHT_DUPLICATE, OBJECT_TYPE_NONE);
    if (payload == NULL) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_WRITE, OBJECT_TYPE_CHANNEL);
    if (obj == NULL) { object_release(payload); return UINT64_MAX; }
    bool ok = channel_send_object_timeout((channel_t *)object_payload(obj), a2, payload, (uint32_t)a5,
                                          forever ? CHANNEL_WAIT_FOREVER : ms);
    object_release(obj);
    object_release(payload);     /* the receiver, if any, took its own reference */
    return ok ? 0 : UINT64_MAX;
}

/* SYS_CHANNEL_RECV_HANDLE(chan, &word, timeout_ms, &handle): receive a word and, if the sender
 * attached one, a new handle with the rights the sender chose (0 if there was none). Needs READ.
 * If this process's handle table is full the message is lost and the call fails. */
static uint64_t handle_channel_recv_handle(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a5; (void)a6; (void)a7;
    bool forever = false;
    uint32_t ms = 0;
    if (!channel_timeout_arg(a3, &forever, &ms)) return UINT64_MAX;
    if (!usermem_valid(a2, sizeof(uint64_t), true) || !usermem_valid(a4, sizeof(uint32_t), true)) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_READ, OBJECT_TYPE_CHANNEL);
    if (obj == NULL) return UINT64_MAX;
    uint64_t value = 0;
    object_t *got = NULL;
    uint32_t rights = 0;
    bool ok = channel_recv_object_timeout((channel_t *)object_payload(obj), &value, &got, &rights,
                                          forever ? CHANNEL_WAIT_FOREVER : ms);
    object_release(obj);
    if (!ok) return UINT64_MAX;
    uint32_t h = 0;
    if (got != NULL) {
        h = handle_create(uhandle_table(), got, rights);
        object_release(got);     /* the table holds its own reference now */
        if (h == 0) return UINT64_MAX;
    }
    if (!usermem_copy_out(a2, &value, sizeof(value)) || !usermem_copy_out(a4, &h, sizeof(h))) return UINT64_MAX;
    return 0;
}

/* SYS_SERVICE_REGISTER(name, handle, rights): publish the capability in `handle` under `name`
 * (docs/43). Same rule as sending a handle: DUPLICATE on it, and `rights` a non-empty subset of
 * what it holds, so a client of the name can never get more than the registrant had. The caller
 * keeps its own handle. Fails if the name is bad or already taken. */
static uint64_t handle_service_register(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    char name[SERVICE_NAME_MAX];
    if (!usermem_copy_str(name, sizeof name, a1)) return UINT64_MAX;
    if (a2 > UINT32_MAX || a3 == 0 || (a3 & ~(uint64_t)OBJECT_RIGHT_ALL) != 0) return UINT64_MAX;
    handle_info_t info;
    if (!handle_inspect(uhandle_table(), (handle_t)a2, &info)) return UINT64_MAX;
    if ((info.rights & OBJECT_RIGHT_DUPLICATE) == 0 || ((uint32_t)a3 & ~info.rights) != 0) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a2, OBJECT_RIGHT_DUPLICATE, OBJECT_TYPE_NONE);
    if (obj == NULL) return UINT64_MAX;
    bool ok = service_register(name, obj, (uint32_t)a3);
    object_release(obj);         /* the registry took its own reference */
    return ok ? 0 : UINT64_MAX;
}

/* SYS_SERVICE_LOOKUP(name, rights): a new handle to the capability registered under `name`, with
 * `rights`, which must be a non-empty subset of the ceiling the registrant set. */
static uint64_t handle_service_lookup(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    char name[SERVICE_NAME_MAX];
    if (!usermem_copy_str(name, sizeof name, a1)) return UINT64_MAX;
    if (a2 == 0 || (a2 & ~(uint64_t)OBJECT_RIGHT_ALL) != 0) return UINT64_MAX;
    uint32_t ceiling = 0;
    object_t *obj = service_lookup(name, &ceiling);
    if (obj == NULL) return UINT64_MAX;
    uint32_t h = 0;
    if (((uint32_t)a2 & ~ceiling) == 0) h = handle_create(uhandle_table(), obj, (uint32_t)a2);
    object_release(obj);         /* the table holds its own reference if it was created */
    return h == 0 ? UINT64_MAX : h;
}

static uint64_t handle_service_unregister(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    char name[SERVICE_NAME_MAX];
    if (!usermem_copy_str(name, sizeof name, a1)) return UINT64_MAX;
    return service_unregister(name) ? 0 : UINT64_MAX;
}

/* SYS_SOCKET(op, ...): every socket operation, so the table spends one slot (socket.h). */
static uint64_t handle_socket(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a6; (void)a7;
    if (!usermode_is_active()) return UINT64_MAX;
    return socket_syscall(a1, a2, a3, a4, a5);
}

/* Disabled. This used to turn a global object id from user space into a handle with any
 * rights the caller chose, so any process could reach any kernel object. A process gets
 * handles only from channel_create and handle_duplicate, which can only reduce rights. */
static uint64_t handle_handle_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return UINT64_MAX;
}

static uint64_t handle_handle_close(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (!handle_close(uhandle_table(), (handle_t)a1)) {
        return UINT64_MAX;
    }
    return 0;
}

static uint64_t handle_handle_duplicate(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    handle_t h = handle_duplicate(uhandle_table(),
                                  (handle_t)a1, (uint32_t)a2);
    if (h == 0) return UINT64_MAX;
    return h;
}

static uint64_t handle_handle_get(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    object_t *obj = handle_get(uhandle_table(),
                               (handle_t)a1, (uint32_t)a2,
                               OBJECT_TYPE_NONE);
    if (obj == NULL) return UINT64_MAX;
    object_release(obj);
    return a1;
}

/* Disabled. A global id is not a capability: a lookup by id reached any object without a
 * handle, and revealed which ids exist. */
static uint64_t handle_object_lookup(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return UINT64_MAX;
}

/* Retain and release used to take a raw kernel object pointer from user space, so a
 * process could free or pin any kernel object. They are disabled until object references
 * are handles. */
static uint64_t handle_object_release(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return UINT64_MAX;
}

static uint64_t handle_object_count(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return object_count();
}

/* Disabled. The payload size came from user space unchecked, so a process could make the
 * kernel allocate arbitrary amounts; creating objects needs a handle-based interface. */
static uint64_t handle_object_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return UINT64_MAX;
}

static uint64_t handle_object_retain(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    (void)a1;
    return UINT64_MAX;
    return 0;
}

/* Largest piece moved between user memory and a kernel buffer at a time. */
#define IO_CHUNK 512u

/* read(fd, buf, count): fd 0 is the console and is read with SYS_READ_INPUT, so
 * it returns -1 here. Other descriptors read from their file. Returns the number
 * of bytes read (0 at end of file), or -1. */
static uint64_t handle_read(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    if (a1 < 3) return UINT64_MAX;
    if (!usermem_valid(a2, a3, true)) return UINT64_MAX;
    uint8_t kbuf[IO_CHUNK];
    uint64_t total = 0;
    while (total < a3) {
        uint64_t want = a3 - total < IO_CHUNK ? a3 - total : IO_CHUNK;
        int64_t got = ufile_read((int64_t)a1, kbuf, want);
        if (got < 0) return total > 0 ? total : UINT64_MAX;
        if (got == 0) break;
        usermem_copy_out(a2 + total, kbuf, (uint64_t)got);
        total += (uint64_t)got;
        if ((uint64_t)got < want) break;
    }
    return total;
}

/* write(fd, buf, count): fd 1 and 2 go to the console; other descriptors write
 * to their file. Returns the number of bytes written, or -1. */
static uint64_t handle_write(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermem_valid(a2, a3, false)) return UINT64_MAX;
    uint8_t kbuf[IO_CHUNK];
    uint64_t total = 0;
    while (total < a3) {
        uint64_t want = a3 - total < IO_CHUNK ? a3 - total : IO_CHUNK;
        usermem_copy_in(kbuf, a2 + total, want);
        if (a1 == 1 || a1 == 2) {
            for (uint64_t i = 0; i < want; i++) console_putc((char)kbuf[i]);
            total += want;
            continue;
        }
        int64_t put = ufile_write((int64_t)a1, kbuf, want);
        if (put < 0) return total > 0 ? total : UINT64_MAX;
        total += (uint64_t)put;
        if ((uint64_t)put < want) break;
    }
    return total;
}

/* SYS_PLEDGE(mask): keep only the AUTH_* bits in mask. Fails, changing nothing, if mask holds a bit
 * the process does not have (the reduction rule from OpenBSD's pledge; see authority.h). */
static uint64_t handle_pledge(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    uint64_t out;
    if (!authority_narrow(usermode_authority(), a1, &out)) return UINT64_MAX;
    usermode_set_authority(out);
    return 0;
}

/* open(path, flags): path is a NUL-terminated absolute path in user memory.
 * Returns a descriptor, or -1. */
static uint64_t handle_open(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    /* Helix glue: which authority the flags need (pledge's rpath / wpath split). */
    uint64_t need = AUTH_RPATH;
    if (a2 & (UFILE_O_WRONLY | UFILE_O_RDWR | UFILE_O_CREAT | UFILE_O_TRUNC)) need = AUTH_WPATH;
    if (a2 & UFILE_O_RDWR) need |= AUTH_RPATH;
    if (!authority_allows(usermode_authority(), need)) {
        authority_note_denial();
        return UINT64_MAX;
    }
    char path[256];
    if (!usermem_copy_str(path, sizeof(path), a1)) return UINT64_MAX;
    int64_t fd = ufile_open(path, a2);
    return fd < 0 ? UINT64_MAX : (uint64_t)fd;
}

static uint64_t handle_fd_close(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return ufile_close((int64_t)a1) < 0 ? UINT64_MAX : 0;
}

/* lseek(fd, offset, whence): offset is signed. Returns the new position. */
static uint64_t handle_lseek(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    int64_t pos = ufile_seek((int64_t)a1, (int64_t)a2, (int)a3);
    return pos < 0 ? UINT64_MAX : (uint64_t)pos;
}

/* read_input(fd): return the next console character, or (uint64_t)-1 if none.
 * It never blocks: a ring-3 program polls it. Interrupts are off in ring 3, so
 * the kernel reads serial and the keyboard directly here. Arrow keys come back
 * as SHELL_KEY_UP / SHELL_KEY_DOWN. Only fd 0 (the console) is supported. */
static uint64_t handle_read_input(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (a1 != 0) {
        return (uint64_t)-1;
    }
    return (uint64_t)(int64_t)input_getchar();
}

/* Lowest address above the user half: user pointers must stay below it. */
#define USER_VA_LIMIT 0x0000800000000000ULL

static uint64_t handle_debug_write(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    /* a1 = user buffer, a2 = length. Writes straight to the console; user
     * processes will get a console handle once handles reach them. */
    if (a2 > 256u || a1 >= USER_VA_LIMIT || a2 > USER_VA_LIMIT - a1) return UINT64_MAX;
    const char *p = (const char *)(uintptr_t)a1;
    for (uint64_t i = 0; i < a2; i++) console_putc(p[i]);
    return a2;
}

static uint64_t handle_exit(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (usermode_is_active()) {
        usermode_exit(a1);   /* unwinds to usermode_run_test; does not return */
    }
    kprintf("[syscall] exit: status=%llu\n", a1);
    thread_exit_current();
    return 0;
}

/* brk(addr): move the process's program break. See usermode_brk. */
static uint64_t handle_brk(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return usermode_brk(a1);
}

/* execve(path, argv): run the program at the absolute path `path` as a child
 * process and wait for it. This kernel has no fork, so execve does not replace
 * the caller. It starts a child with the given argv and returns the child's exit
 * status, or -1 if the child could not run. argv is a NULL-terminated array of
 * user pointers; a NULL argv gives the child just its path as argv[0]. */
/* SYS_EXECVE(path, argv, envp): run a program from the root and wait for it.
 * argv and envp are NULL-terminated arrays of user pointers. A NULL envp means
 * the child inherits the caller's environment. */
/* Shared by execve (run the child on this thread and wait) and spawn (start it as a concurrent
 * process). For spawn, a4 is a handle to pass to the child and a5 its rights. */
static uint64_t exec_common(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, bool async) {
    char path[256];
    if (!usermem_copy_str(path, sizeof(path), a1)) return UINT64_MAX;

    /* One kernel buffer holds the copied argv strings, then the environment. */
    char *store = kmalloc(USERMODE_ARG_BYTES + USERMODE_ENV_BYTES);
    if (store == NULL) return UINT64_MAX;
    char *env_store = store + USERMODE_ARG_BYTES;
    const char *argv_k[USERMODE_MAX_ARGS];
    const char *envp_k[USERMODE_MAX_ENV];
    int argc = 0;
    int envc = -1;
    size_t used = 0;
    size_t env_used = 0;

    if (a2 != 0) {
        for (;;) {
            uint64_t p = 0;
            if (argc == (int)USERMODE_MAX_ARGS) goto fail;
            if (!usermem_copy_in(&p, a2 + (uint64_t)argc * 8u, 8)) goto fail;
            if (p == 0) break;
            if (!usermem_copy_str(store + used, USERMODE_ARG_BYTES - used, p)) goto fail;
            argv_k[argc++] = store + used;
            used += strlen(store + used) + 1u;
        }
    }
    if (argc == 0) {
        size_t n = strlen(path) + 1u;
        if (n > USERMODE_ARG_BYTES) goto fail;
        memcpy(store, path, n);
        argv_k[argc++] = store;
    }

    if (a3 != 0) {
        envc = 0;
        for (;;) {
            uint64_t p = 0;
            if (envc == (int)USERMODE_MAX_ENV) goto fail;
            if (!usermem_copy_in(&p, a3 + (uint64_t)envc * 8u, 8)) goto fail;
            if (p == 0) break;
            if (!usermem_copy_str(env_store + env_used, USERMODE_ENV_BYTES - env_used, p)) goto fail;
            envp_k[envc++] = env_store + env_used;
            env_used += strlen(env_store + env_used) + 1u;
        }
    }

    int64_t status = async
        ? usermode_spawn_async(path, argc, argv_k, envc, envp_k, (uint32_t)a4, (uint32_t)a5)
        : usermode_spawn_env(path, argc, argv_k, envc, envp_k);
    kfree(store);
    return (uint64_t)status;

fail:
    kfree(store);
    return UINT64_MAX;
}

static uint64_t handle_execve(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    return exec_common(a1, a2, a3, 0, 0, false);
}

/* SYS_SPAWN(path, argv, envp, inherit, rights): like execve, but the child runs concurrently and
 * the call returns its pid. `inherit` is a handle in the caller's table (0 for none) that the
 * child receives with `rights`; the caller needs the DUPLICATE right on it, and `rights` must be a
 * subset of its own. The child finds it as handle 0x10001. */
static uint64_t handle_spawn(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a6; (void)a7;
    if (a4 > UINT32_MAX || a5 > UINT32_MAX) return UINT64_MAX;
    return exec_common(a1, a2, a3, a4, a5, true);
}

/* SYS_WAIT(pid): block until the spawned process exits, and return its exit status. */
static uint64_t handle_wait(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (a1 > UINT32_MAX) return UINT64_MAX;
    return (uint64_t)usermode_wait((uint32_t)a1);
}

/* SYS_DEVICE_MAP(handle, va, pages, writable): map the first `pages` pages of a device region into
 * the calling process at `va`. The handle must be an OBJECT_TYPE_DEVICE_REGION handle with READ;
 * `writable` additionally needs WRITE. `va` must be page aligned and the complete range must lie in
 * the device window and be unmapped, and the region must be at least `pages` long. The range check
 * uses subtraction after validating the start address: adding a user-controlled size to a high
 * `va` could wrap back below the window limit and let vmm_map modify the upper-half kernel tables
 * shared by every process. The pages are user, non-executable, and uncached for device registers.
 * They belong to the device, not the process, so process exit unmaps them without freeing the
 * frames (vmm_destroy_as frees only page-table frames). */
#define DEVICE_VA_BASE   0x20000000ULL
#define DEVICE_VA_LIMIT  0x30000000ULL
#define DEVICE_MAP_MAX_PAGES 256u
#define DEVICE_PTE_PCD   (1ULL << 4)

static uint64_t handle_device_map(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active()) return UINT64_MAX;            /* a ring-3 call only */
    if (a1 > UINT32_MAX || a4 > 1) return UINT64_MAX;
    if ((a2 & 0xFFFu) != 0 || a3 == 0 || a3 > DEVICE_MAP_MAX_PAGES) return UINT64_MAX;
    if (a2 < DEVICE_VA_BASE || a2 >= DEVICE_VA_LIMIT) return UINT64_MAX;
    /* `a3` is capped above, so this product is bounded. Comparing it with the remaining window
     * avoids the integer wrap that an endpoint expression (`a2 + map_bytes`) would permit. */
    uint64_t map_bytes = a3 * 4096u;
    if (map_bytes > DEVICE_VA_LIMIT - a2) return UINT64_MAX;

    uint32_t need = OBJECT_RIGHT_READ | (a4 ? OBJECT_RIGHT_WRITE : 0u);
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, need, OBJECT_TYPE_DEVICE_REGION);
    if (obj == NULL) return UINT64_MAX;
    /* handle_get returned a retained reference; copy what we need out of the region, then drop it
     * so no path below can leak it. The mapping does not need the object afterwards: the handle
     * keeps it alive for as long as the process may use it. */
    uint64_t phys, bytes;
    bool uncached;
    bool found = device_region_info(obj, &phys, &bytes, &uncached);
    /* A mapping outlives the handle table entry's usefulness: have the process keep the region
     * alive until it exits, so shared memory is never freed under a live mapping. */
    bool held = found && usermode_hold_object(obj);
    object_release(obj);
    if (!found || !held || map_bytes > bytes) return UINT64_MAX;

    for (uint64_t i = 0; i < a3; i++) {
        uint64_t cur_phys, cur_flags;
        if (vmm_get_mapping(a2 + i * 4096u, &cur_phys, &cur_flags)) return UINT64_MAX;   /* in use */
    }
    uint64_t flags = VMM_PRESENT | VMM_USER | VMM_NX | (a4 ? VMM_WRITE : 0u) |
                     (uncached ? DEVICE_PTE_PCD : 0u);
    for (uint64_t i = 0; i < a3; i++) {
        if (!vmm_map(a2 + i * 4096u, phys + i * 4096u, flags)) {
            for (uint64_t j = 0; j < i; j++) (void)vmm_unmap(a2 + j * 4096u);
            return UINT64_MAX;
        }
    }
    return 0;
}

/* SYS_SHM_CREATE(pages): allocate zeroed shared memory and return a handle to it. The caller can
 * map it (SYS_DEVICE_MAP), duplicate it with fewer rights and pass it to a child at spawn. It
 * holds INSPECT so a driver that owns a DMA buffer can learn its physical address; the spawn
 * rights argument can take that away from a child. */
static uint64_t handle_shm_create(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 == 0 || a1 > DEVICE_SHM_MAX_PAGES) return UINT64_MAX;
    object_t *obj = device_shm_create((uint32_t)a1);
    if (obj == NULL) return UINT64_MAX;
    handle_t h = handle_create(uhandle_table(), obj,
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE | OBJECT_RIGHT_INSPECT);
    object_release(obj);               /* the handle table holds its own reference now */
    return h == 0 ? UINT64_MAX : h;
}

/* SYS_DEVICE_INFO(handle, out): write {physical address, length in bytes} of a device region to
 * the two uint64 at `out`. A driver needs the physical address to give a device (a DMA address),
 * but a physical address is also what an attacker wants, so it takes the INSPECT right: a handle
 * that was granted only READ/WRITE can map the memory and never learns where it is. */
static uint64_t handle_device_info(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 > UINT32_MAX) return UINT64_MAX;
    if (!usermem_valid(a2, 2 * sizeof(uint64_t), true)) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_INSPECT, OBJECT_TYPE_DEVICE_REGION);
    if (obj == NULL) return UINT64_MAX;
    uint64_t phys, bytes;
    bool uncached;
    bool found = device_region_info(obj, &phys, &bytes, &uncached);
    object_release(obj);
    if (!found) return UINT64_MAX;
    uint64_t *out = (uint64_t *)(uintptr_t)a2;
    out[0] = phys;
    out[1] = bytes;
    return 0;
}

/* SYS_IRQ_WAIT(handle, timeout_ms): park until the IRQ line fires or the timeout passes. Returns
 * how many interrupts were counted since the last wait (>= 1), 0 on timeout, -1 for a bad handle
 * or a missing READ right. Capped at 60 s like SYS_SLEEP_MS. */
static uint64_t handle_irq_wait(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 > UINT32_MAX) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_READ, OBJECT_TYPE_IRQ);
    if (obj == NULL) return UINT64_MAX;
    uint32_t ms = a2 > 60000u ? 60000u : (uint32_t)a2;
    uint32_t n = irq_object_wait(obj, ms);
    object_release(obj);
    return n;
}

/* SYS_IOPORT_IN(handle, offset, size): read 1, 2 or 4 bytes from port base+offset of an I/O-port
 * range. Needs READ. The offset and size are checked against the range in the kernel, so the
 * holder can reach nothing outside it. Returns the value, or UINT64_MAX on any error. */
static uint64_t handle_ioport_in(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 > UINT32_MAX || a2 > UINT32_MAX || a3 > UINT32_MAX) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_READ, OBJECT_TYPE_IOPORT);
    if (obj == NULL) return UINT64_MAX;
    uint32_t v = 0;
    bool ok = ioport_object_in(obj, (uint32_t)a2, (uint32_t)a3, &v);
    object_release(obj);
    return ok ? (uint64_t)v : UINT64_MAX;
}

/* SYS_IOPORT_OUT(handle, offset, size, value): write 1, 2 or 4 bytes. Needs WRITE. */
static uint64_t handle_ioport_out(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 > UINT32_MAX || a2 > UINT32_MAX || a3 > UINT32_MAX) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_WRITE, OBJECT_TYPE_IOPORT);
    if (obj == NULL) return UINT64_MAX;
    bool ok = ioport_object_out(obj, (uint32_t)a2, (uint32_t)a3, (uint32_t)a4);
    object_release(obj);
    return ok ? 0 : UINT64_MAX;
}

/* SYS_IRQ_ACK(handle): the driver has serviced the device; let the line fire again. Needs WRITE. */
static uint64_t handle_irq_ack(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    if (!usermode_is_active() || a1 > UINT32_MAX) return UINT64_MAX;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a1, OBJECT_RIGHT_WRITE, OBJECT_TYPE_IRQ);
    if (obj == NULL) return UINT64_MAX;
    irq_object_ack(obj);
    object_release(obj);
    return 0;
}

/* Helix glue: the authority each call needs, checked once for all of them in syscall_dispatch.
 * 0 means no ambient authority is involved. SYSCALL_OPEN is checked in handle_open because the
 * flags decide. Calls not listed here are guarded by handle rights or refused (docs/37). */
static uint64_t authority_needed(uint64_t nr) {
    switch (nr) {
    case SYSCALL_STAT: case SYSCALL_LISTDIR:                    return AUTH_RPATH;
    case SYSCALL_TRUNCATE:                                      return AUTH_WPATH;
    case SYSCALL_MKDIR: case SYSCALL_UNLINK: case SYSCALL_RMDIR: return AUTH_CPATH;
    case SYSCALL_NET_PING: case SYSCALL_NET_RESOLVE: case SYSCALL_SOCKET: return AUTH_INET;
    case SYSCALL_READ_INPUT:                                    return AUTH_INPUT;
    case SYSCALL_SPAWN: case SYSCALL_EXECVE: case SYSCALL_WAIT: return AUTH_PROC;
    case SYSCALL_OBJECT_COUNT:                                  return AUTH_INFO;
    case SYSCALL_SERVICE_REGISTER: case SYSCALL_SERVICE_UNREGISTER: return AUTH_SVCREG;
    case SYSCALL_SERVICE_LOOKUP:                                return AUTH_SVCUSE;
    default:                                                    return 0;
    }
}

void syscall_dispatch(registers_t *regs) {
    uint64_t syscall_num = regs->rax;
    
    if (syscall_num >= 64u) {
        regs->rax = UINT64_MAX; /* invalid syscall number */
        return;
    }
    
    syscall_handler_t handler = syscall_table[syscall_num];
    /* A keystroke poll (read_input with no buffer) returns -1 on most calls; logging
     * each one would fill the ring with noise and push out the events before a crash. */
    bool poll = (syscall_num == SYSCALL_READ_INPUT && regs->rdi == 0);
    if (!poll) {
        klog_event(KLOG_SYSCALL, "nr=%llu a1=%p a2=%p a3=%p", (unsigned long long)syscall_num,
                   (uintptr_t)regs->rdi, (uintptr_t)regs->rsi, (uintptr_t)regs->rdx);
    }
    if (handler == NULL) {
        regs->rax = UINT64_MAX; /* unimplmented syscall */
        klog_event(KLOG_SYSCALL, "nr=%llu not implemented", (unsigned long long)syscall_num);
        return;
    }
    
    uint64_t need = authority_needed(syscall_num);
    if (need != 0 && !authority_allows(usermode_authority(), need)) {
        authority_note_denial();
        regs->rax = UINT64_MAX;
        klog_event(KLOG_SYSCALL, "nr=%llu denied (authority)", (unsigned long long)syscall_num);
        return;
    }

    /* Call the handler with the 7-argument ABI signature. The user passed
     * arguments in rdi, rsi, rdx, r10, r8, r9; we forward them in that order.
     * The seventh argument is unused by all handlers. */
    regs->rax = handler(regs->rdi, regs->rsi, regs->rdx,
                        regs->r10, regs->r8, regs->r9, 0);
    if (!poll || regs->rax != UINT64_MAX) {
        klog_event(KLOG_SYSCALL, "nr=%llu returned %p", (unsigned long long)syscall_num,
                   (uintptr_t)regs->rax);
    }
}
