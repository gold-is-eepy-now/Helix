/* syscall.h — system call interface for user space.
 *
 * M9 milestone: native system-call entry and exit.
 *
 * The kernel exposes a native ABI through the `syscall` instruction.
 * User processes call into the kernel via the syscall gate in the IDT,
 * then the kernel examines the syscall number and arguments (rax, rdi,
 * rsi, rdx, r10, r8, r9) as per the x86_64 ABI and dispatches to the
 * appropriate implementation.
 *
 * The system call table is placed in a special section (.syscall_table)
 * so that the entry stub can locate it easily. The entry stub validates that
 * the caller is in ring 3 (user mode) before dispatching.
 */
#ifndef HELIX_SYSCALL_H
#define HELIX_SYSCALL_H

#include <stdint.h>
#include "idt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* System call numbers for the native Helix ABI. */
enum {
    SYSCALL_TEST = 1,
    SYSCALL_ALLOC,
    SYSCALL_FREE,
    SYSCALL_MAP,
    SYSCALL_UNMAP,
    SYSCALL_THREAD_CREATE,
    SYSCALL_THREAD_EXIT,
    SYSCALL_THREAD_YIELD,
    SYSCALL_CHANNEL_SEND,
    SYSCALL_CHANNEL_RECV,
    SYSCALL_HANDLE_CREATE,
    SYSCALL_HANDLE_CLOSE,
    SYSCALL_HANDLE_DUPLICATE,
    SYSCALL_HANDLE_GET,
    SYSCALL_OBJECT_LOOKUP,
    SYSCALL_OBJECT_RELEASE,
    SYSCALL_OBJECT_COUNT,
    SYSCALL_OBJECT_CREATE,
    SYSCALL_OBJECT_RETAIN,
    SYSCALL_READ,
    SYSCALL_WRITE,
    SYSCALL_READ_INPUT,
    SYSCALL_EXIT,
    SYSCALL_BRK,
    SYSCALL_EXECVE,
    SYSCALL_DEBUG_WRITE,   /* temporary: write a user buffer to the console */
    SYSCALL_OPEN,          /* open(path, flags) -> fd, or -1 */
    SYSCALL_CLOSE,         /* close(fd) -> 0, or -1 */
    SYSCALL_LSEEK,         /* lseek(fd, offset, whence) -> new offset, or -1 */
    SYSCALL_STAT,          /* stat(path, struct helix_stat *) -> 0, or -1 */
    SYSCALL_LISTDIR,       /* listdir(path, buf, cap) -> bytes written, or -1 */
    SYSCALL_MKDIR,         /* mkdir(path) -> 0, or -1 */
    SYSCALL_UNLINK,        /* unlink(path) -> 0, or -1 (files only) */
    SYSCALL_RMDIR,         /* rmdir(path) -> 0, or -1 (empty directories only) */
    SYSCALL_TRUNCATE,      /* truncate(path, size) -> 0, or -1 */
    SYSCALL_NET_PING,      /* net_ping(ipv4 as big-endian u32, seq, timeout_ms) -> rtt in us, or -1 */
    SYSCALL_NET_RESOLVE,   /* net_resolve(name) -> ipv4 as big-endian u32, -1 not found, -2 no answer */
    SYSCALL_CHANNEL_CREATE,   /* channel_create() -> handle in the process table, or -1 */
    SYSCALL_SLEEP_MS,         /* sleep_ms(ms) -> 0 after at least ms (timer-based; capped at 60000) */
    SYSCALL_UPTIME_MS,        /* uptime_ms() -> milliseconds since boot, 10 ms resolution */
    SYSCALL_TIME,             /* time() -> seconds since 1970-01-01 UTC from the CMOS clock, 0 if none */
    SYSCALL_SPAWN,            /* spawn(path, argv, envp, inherit, rights) -> pid; the child runs concurrently */
    SYSCALL_WAIT,             /* wait(pid) -> the child's exit status; blocks until it exits */
    SYSCALL_DEVICE_MAP,       /* device_map(handle, va, pages, writable) -> 0 or -1; see docs/29 */
    SYSCALL_DEVICE_INFO,      /* device_info(handle, out[2]) -> 0 or -1: out = {phys, bytes}; needs INSPECT */
    SYSCALL_SHM_CREATE,       /* shm_create(pages) -> handle (READ|WRITE|DUPLICATE|INSPECT), or -1; see docs/33 */
    SYSCALL_PLEDGE,           /* pledge(mask) -> 0 or -1: keep only the AUTH_* bits in mask; never widens; see docs/37 */
    SYSCALL_IRQ_WAIT,         /* irq_wait(handle, timeout_ms) -> interrupts counted (>=1), 0 on timeout, -1 error; needs READ; docs/38 */
    SYSCALL_IRQ_ACK,          /* irq_ack(handle) -> 0 or -1: unmask the line again; needs WRITE; docs/38 */
    SYSCALL_IOPORT_IN,        /* ioport_in(handle, offset, size) -> value, or UINT64_MAX on error; needs READ; docs/39 */
    SYSCALL_IOPORT_OUT,       /* ioport_out(handle, offset, size, value) -> 0 or -1; needs WRITE; docs/39 */
    SYSCALL_CHANNEL_SEND_HANDLE, /* channel_send_handle(chan, word, timeout_ms, handle, rights) -> 0 or -1; docs/41 */
    SYSCALL_CHANNEL_RECV_HANDLE, /* channel_recv_handle(chan, &word, timeout_ms, &handle) -> 0 or -1; docs/41 */
    SYSCALL_SERVICE_REGISTER,    /* service_register(name, handle, rights) -> 0 or -1; needs DUPLICATE on handle; docs/43 */
    SYSCALL_SERVICE_LOOKUP,      /* service_lookup(name, rights) -> new handle or -1; docs/43 */
    SYSCALL_SERVICE_UNREGISTER,  /* service_unregister(name) -> 0 or -1; docs/43 */
    SYSCALL_SOCKET,              /* socket(op, ...): 57, every TCP socket operation; docs/47 */
};

/* Numbers are append-only: user programs (libhelix.h) depend on them. */

uint64_t sys_net_ping(uint64_t ip_be, uint64_t seq, uint64_t timeout_ms,
                      uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_net_resolve(uint64_t name_addr, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);

/* System call handler signature. All syscalls use a uniform 7-argument
 * interface matching the x86_64 ABI: rax = syscall number, then rdi,
 * rsi, rdx, r10, r8, r9 for the first six arguments. The seventh arg
 * is passed in the kernel stack slot or via a struct on stack. */
typedef uint64_t (*syscall_handler_t)(uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3, uint64_t arg4,
                                    uint64_t arg5, uint64_t arg6,
                                    uint64_t arg7);

/* File-management handlers (syscall_fs.c), registered by syscall_init. */
uint64_t sys_stat(uint64_t path, uint64_t out, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_listdir(uint64_t path, uint64_t buf, uint64_t cap, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_mkdir(uint64_t path, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_unlink(uint64_t path, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_rmdir(uint64_t path, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
uint64_t sys_truncate(uint64_t path, uint64_t size, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);

void syscall_init(void);
void syscall_dispatch(registers_t *regs);

#ifdef __cplusplus
}
#endif

#endif /* HELIX_SYSCALL_H */