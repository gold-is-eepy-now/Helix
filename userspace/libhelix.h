#ifndef HELIX_LIBHELIX_H
#define HELIX_LIBHELIX_H

/* libhelix.h — native Helix user-space API.
 *
 * Provides a clean C API wrapping the kernel's native system-call interface
 * (int $0x80, 7-argument x86-64 ABI). This replaces inline assembly in
 * user programs with portable function calls.
 *
 * See kernel/src/syscall.h for the native syscall numbering convention.
 * See runtime/linux_syscall.c for Linux-to-native translation.
 *
 * Types re-exported from the kernel object model.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint32_t handle_t;

/* -----------------------------------------------------------
 * Low-level syscall wrapper (inline assembly).
 * ----------------------------------------------------------- */
static inline uint64_t helix_syscall(uint64_t native_num,
                                     uint64_t a1, uint64_t a2,
                                     uint64_t a3, uint64_t a4,
                                     uint64_t a5, uint64_t a6,
                                     uint64_t a7)
{
    uint64_t result;
    /* Arguments: rdi=a1, rsi=a2, rdx=a3, r10=a4, r8=a5, r9=a6.
     * Seventh argument (a7) goes on stack slot; kernel ignores it. */
    __asm__ volatile (
        "movq %1, %%rax\n"
        "movq %2, %%rdi\n"
        "movq %3, %%rsi\n"
        "movq %4, %%rdx\n"
        "movq %5, %%r10\n"
        "movq %6, %%r8\n"
        "movq %7, %%r9\n"
        "int $0x80\n"
        "movq %%rax, %0\n"
        : "=r"(result)
        : "r"(native_num), "r"(a1), "r"(a2), "r"(a3),
          "r"(a4), "r"(a5), "r"(a6), "r"(a7)
        : "rax", "rdi", "rsi", "rdx", "r10", "r8", "r9"
    );
    return result;
}

/* -----------------------------------------------------------
 * Native syscall numbers (match kernel/src/syscall.h) --
 * ----------------------------------------------------------- */
#define SYS_TEST               1
#define SYS_ALLOC              2
#define SYS_FREE               3
#define SYS_MAP                4
#define SYS_UNMAP              5
#define SYS_THREAD_CREATE      6
#define SYS_THREAD_EXIT        7
#define SYS_THREAD_YIELD       8
#define SYS_CHANNEL_SEND       9
#define SYS_CHANNEL_RECV       10
#define SYS_HANDLE_CREATE      11
#define SYS_HANDLE_CLOSE       12
#define SYS_HANDLE_DUPLICATE   13
#define SYS_HANDLE_GET         14
#define SYS_OBJECT_LOOKUP      15
#define SYS_OBJECT_RELEASE     16
#define SYS_OBJECT_COUNT       17
#define SYS_OBJECT_CREATE      18
#define SYS_OBJECT_RETAIN      19
#define SYS_READ               20
#define SYS_WRITE              21
#define SYS_DEBUG_WRITE        26   /* temporary console write; see helix_write_fd */
#define SYS_READ_INPUT         22
#define SYS_EXIT               23
#define SYS_BRK                24
#define SYS_EXECVE             25
#define SYS_OPEN               27   /* open(path, flags) */
#define SYS_CLOSE              28   /* close(fd) */
#define SYS_LSEEK              29   /* lseek(fd, offset, whence) */
#define SYS_STAT               30   /* stat(path, struct helix_stat *) */
#define SYS_LISTDIR            31   /* listdir(path, buf, cap) -> bytes, text lines */
#define SYS_MKDIR              32   /* mkdir(path) */
#define SYS_UNLINK             33   /* unlink(path): files only */
#define SYS_RMDIR              34   /* rmdir(path): empty directories only */
#define SYS_TRUNCATE           35   /* truncate(path, size) */
#define SYS_NET_PING           36   /* net_ping(ipv4_be, seq, timeout_ms) -> rtt in us, or -1 */
#define SYS_NET_RESOLVE        37   /* net_resolve(name) -> ipv4_be, -1 not found, -2 no answer */
#define SYS_CHANNEL_CREATE     38   /* channel_create() -> handle, or -1 */
#define SYS_SLEEP_MS           39   /* sleep_ms(ms): timer-based, at least ms */
#define SYS_UPTIME_MS          40   /* uptime_ms() -> ms since boot */
#define SYS_TIME               41   /* time() -> Unix seconds, 0 if no wall clock */
#define SYS_SPAWN              42   /* spawn(path, argv, envp, inherit, rights) -> pid */
#define SYS_WAIT               43   /* wait(pid) -> exit status */
#define SYS_DEVICE_MAP         44   /* device_map(handle, va, pages, writable) -> 0 or -1 */
#define SYS_DEVICE_INFO        45   /* device_info(handle, out[2]) -> 0 or -1; needs INSPECT */
#define SYS_PLEDGE             47   /* pledge(mask) -> 0 or -1: keep only the AUTH_* bits in mask; never widens */
#define SYS_IRQ_WAIT           48   /* irq_wait(handle, timeout_ms) -> count >= 1, 0 on timeout, -1 error; needs READ */
#define SYS_IRQ_ACK            49   /* irq_ack(handle) -> 0 or -1: unmask the line; needs WRITE */
#define SYS_IOPORT_IN          50   /* ioport_in(handle, offset, size) -> value or UINT64_MAX; needs READ */
#define SYS_IOPORT_OUT         51   /* ioport_out(handle, offset, size, value) -> 0 or -1; needs WRITE */
#define SYS_CHANNEL_SEND_HANDLE 52  /* channel_send_handle(chan, word, timeout_ms, handle, rights) -> 0 or -1 */
#define SYS_CHANNEL_RECV_HANDLE 53  /* channel_recv_handle(chan, &word, timeout_ms, &handle) -> 0 or -1 */
#define SYS_SERVICE_REGISTER   54   /* service_register(name, handle, rights) -> 0 or -1; needs DUPLICATE */
#define SYS_SERVICE_LOOKUP     55   /* service_lookup(name, rights) -> handle or -1 */
#define SYS_SERVICE_UNREGISTER 56   /* service_unregister(name) -> 0 or -1 */
#define SYS_SHM_CREATE         46   /* shm_create(pages) -> handle, or -1 */

/* Result of SYS_STAT. Same layout as kernel/src/syscall_fs.c's user_stat_t. */
struct helix_stat {
    uint64_t ino;
    uint64_t size;
    uint16_t mode;
    uint16_t links;
    uint32_t mtime;
};

/* Return values / error codes. */
#define HELIX_SUCCESS          0
#define HELIX_ERR_NONE         0
#define HELIX_ERR_NOMEM        1
#define HELIX_ERR_INVAL        2
#define HELIX_ERR_NOT_FOUND    3
#define HELIX_ERR_PERM         4
#define HELIX_ERR_EXIST        5
#define HELIX_ERR_IO           6
#define HELIX_ERR_NOENT        7
#define HELIX_ERR_FULL         8
#define HELIX_ERR_AGAIN        9
#define HELIX_ERR_INTR         10

/* -----------------------------------------------------------
 * Standard API function declarations.
 * ----------------------------------------------------------- */

/* Files. Paths are absolute ("/bin/sh"). Flags use the Linux values. */
#define HELIX_O_RDONLY 0x0
#define HELIX_O_WRONLY 0x1
#define HELIX_O_RDWR   0x2
#define HELIX_O_CREAT  0x40
#define HELIX_O_TRUNC  0x200
#define HELIX_SEEK_SET 0
#define HELIX_SEEK_CUR 1
#define HELIX_SEEK_END 2
int helix_open(const char *path, int flags);

/* File-system calls (SYS_STAT .. SYS_TRUNCATE above). Each returns 0 on success
 * and -1 on failure, except helix_listdir, which returns the bytes written to buf
 * ("kind\tsize\tname\n" per entry, kind is 'd' or '-'), or -1. */
int helix_stat(const char *path, struct helix_stat *out);
int64_t helix_listdir(const char *path, char *buf, size_t cap);
int helix_mkdir(const char *path);
int helix_unlink(const char *path);
int helix_rmdir(const char *path);
int helix_truncate(const char *path, uint64_t size);

/* One ICMP echo through the kernel stack. ip is the IPv4 address with the first octet
 * in the top byte. Returns the round-trip time in microseconds, or -1 on timeout. */
int64_t helix_net_ping(uint32_t ip, uint16_t seq, uint32_t timeout_ms);

/* Resolve a host name through the kernel. Returns the IPv4 address (first octet in the
 * top byte), -1 if the name does not exist, or -2 if the server did not answer. */
int64_t helix_net_resolve(const char *name);
int64_t helix_read(int fd, void *buf, size_t count);
int64_t helix_write(int fd, const void *buf, size_t count);
int helix_close(int fd);
int64_t helix_lseek(int fd, int64_t offset, int whence);

/* Memory management. helix_malloc/helix_free_mem use the program break (brk),
 * so they allocate from this process's own heap. helix_alloc is the older
 * kernel-heap call and is kept for the kernel test programs. */
void *helix_alloc(size_t bytes);
void helix_free(void *ptr);
void *helix_malloc(size_t bytes);
void helix_free_mem(void *ptr);
int helix_map(void *virt, void *phys, uint64_t flags);
int helix_unmap(void *virt);
uint64_t helix_brk(uint64_t brk);

/* Object / handle API. */
handle_t helix_handle_create(void *object, uint32_t rights);
void *helix_handle_get(handle_t handle, uint32_t required_rights);
handle_t helix_handle_duplicate(handle_t source, uint32_t reduced_rights);
bool helix_handle_close(handle_t handle);
void *helix_object_lookup(uint64_t object_id);
bool helix_object_retain(void *object);
void helix_object_release(void *object);
uint64_t helix_object_count(void);

/* Authority mask (kernel/src/authority.h, adapted from OpenBSD pledge). A process may give up
 * bits and never get them back; children start with the caller's mask. Values mirror
 * authority.h. See docs/37-syscall-audit.md. */
#define HELIX_AUTH_RPATH 0x01ULL
#define HELIX_AUTH_WPATH 0x02ULL
#define HELIX_AUTH_CPATH 0x04ULL
#define HELIX_AUTH_INET  0x08ULL
#define HELIX_AUTH_INPUT 0x10ULL
#define HELIX_AUTH_PROC  0x20ULL
#define HELIX_AUTH_INFO  0x40ULL
#define HELIX_AUTH_SVCREG 0x80ULL
#define HELIX_AUTH_SVCUSE 0x100ULL
#define HELIX_AUTH_ALL   0x1ffULL
/* Wait for an interrupt-line handle to fire (count >= 1), 0 on timeout, -1 on error; then ack to
 * let the line fire again once the device has been serviced (docs/38-irq-delivery.md). */
static inline int64_t helix_irq_wait(uint32_t handle, uint32_t timeout_ms)
{
    return (int64_t)helix_syscall(SYS_IRQ_WAIT, handle, timeout_ms, 0, 0, 0, 0, 0);
}
static inline int helix_irq_ack(uint32_t handle)
{
    return helix_syscall(SYS_IRQ_ACK, handle, 0, 0, 0, 0, 0, 0) == UINT64_MAX ? -1 : 0;
}
/* Port I/O through an I/O-port capability (docs/39-port-io.md). `size` is 1, 2 or 4 bytes and
 * `offset` counts from the start of the range. in returns -1 on error, else the value (so a 32-bit
 * read comes back as a non-negative int64_t). */
static inline int64_t helix_ioport_in(uint32_t handle, uint32_t offset, uint32_t size)
{
    uint64_t r = helix_syscall(SYS_IOPORT_IN, handle, offset, size, 0, 0, 0, 0);
    return r == UINT64_MAX ? -1 : (int64_t)r;
}
static inline int helix_ioport_out(uint32_t handle, uint32_t offset, uint32_t size, uint32_t value)
{
    return helix_syscall(SYS_IOPORT_OUT, handle, offset, size, value, 0, 0, 0) == UINT64_MAX ? -1 : 0;
}
/* Send a word and a capability. The handle must hold DUPLICATE and `rights` must be a non-empty
 * subset of what it holds; the receiver's new handle has exactly `rights`. The sender keeps its own
 * handle. A receiver that uses plain helix_channel_recv gets the word and the capability is dropped.
 * (docs/41-handle-transfer.md) */
static inline int helix_channel_send_handle(uint32_t chan, uint64_t word, uint32_t timeout_ms,
                                            uint32_t handle, uint32_t rights)
{
    return helix_syscall(SYS_CHANNEL_SEND_HANDLE, chan, word, timeout_ms, handle, rights, 0, 0) == UINT64_MAX ? -1 : 0;
}
/* Receive a word and, if the message carried one, a new handle (0 if it carried none). If the
 * handle table is full the message is lost and the call fails. */
static inline int helix_channel_recv_handle(uint32_t chan, uint64_t *word, uint32_t timeout_ms, uint32_t *handle)
{
    uint64_t r = helix_syscall(SYS_CHANNEL_RECV_HANDLE, chan, (uint64_t)(uintptr_t)word, timeout_ms,
                               (uint64_t)(uintptr_t)handle, 0, 0, 0);
    /* The kernel writes through the two pointers behind the compiler's back (the pointers went in
     * as plain integers), so tell it that memory changed. */
    __asm__ volatile("" ::: "memory");
    return r == UINT64_MAX ? -1 : 0;
}
/* The service registry (docs/43-service-registry.md): names for capabilities. */
static inline int helix_service_register(const char *name, uint32_t handle, uint32_t rights)
{
    return helix_syscall(SYS_SERVICE_REGISTER, (uint64_t)(uintptr_t)name, handle, rights, 0, 0, 0, 0) == UINT64_MAX ? -1 : 0;
}
/* A new handle to the named service with `rights` (at most what the registrant allowed), or 0. */
static inline uint32_t helix_service_lookup(const char *name, uint32_t rights)
{
    uint64_t r = helix_syscall(SYS_SERVICE_LOOKUP, (uint64_t)(uintptr_t)name, rights, 0, 0, 0, 0, 0);
    return r == UINT64_MAX ? 0 : (uint32_t)r;
}
static inline int helix_service_unregister(const char *name)
{
    return helix_syscall(SYS_SERVICE_UNREGISTER, (uint64_t)(uintptr_t)name, 0, 0, 0, 0, 0, 0) == UINT64_MAX ? -1 : 0;
}
/* TCP sockets (kernel/src/socket.h, docs/47). One system call, an operation number first.
 * Addresses are IPv4 with the first octet in the top byte. -1 is failure, -2 "not yet". */
#define SYS_SOCKET 57
#define HELIX_POLL_IN  1u
#define HELIX_POLL_OUT 2u
#define HELIX_POLL_ERR 4u
#define HELIX_POLL_HUP 8u
typedef struct { uint32_t handle; uint16_t events; uint16_t revents; } helix_sock_poll_t;

/* A new socket handle, or 0. */
static inline handle_t helix_sock_create(void)
{
    uint64_t r = helix_syscall(SYS_SOCKET, 1, 0, 0, 0, 0, 0, 0);
    return r == UINT64_MAX ? 0 : (handle_t)r;
}
static inline int64_t helix_sock_connect(handle_t s, uint32_t ip, uint16_t port, uint32_t timeout_ms)
{
    return (int64_t)helix_syscall(SYS_SOCKET, 2, s, ip, port, timeout_ms, 0, 0);
}
static inline int64_t helix_sock_send(handle_t s, const void *buf, size_t len, uint32_t timeout_ms)
{
    __asm__ volatile("" ::: "memory");    /* the kernel reads *buf */
    return (int64_t)helix_syscall(SYS_SOCKET, 3, s, (uint64_t)(uintptr_t)buf, len, timeout_ms, 0, 0);
}
static inline int64_t helix_sock_recv(handle_t s, void *buf, size_t cap, uint32_t timeout_ms)
{
    int64_t r = (int64_t)helix_syscall(SYS_SOCKET, 4, s, (uint64_t)(uintptr_t)buf, cap, timeout_ms, 0, 0);
    __asm__ volatile("" ::: "memory");    /* the kernel wrote *buf */
    return r;
}
static inline int64_t helix_sock_poll(helix_sock_poll_t *e, uint32_t count, uint32_t timeout_ms)
{
    __asm__ volatile("" ::: "memory");
    int64_t r = (int64_t)helix_syscall(SYS_SOCKET, 5, (uint64_t)(uintptr_t)e, count, timeout_ms, 0, 0, 0);
    __asm__ volatile("" ::: "memory");
    return r;
}
static inline int helix_pledge(uint64_t keep)
{
    return helix_syscall(SYS_PLEDGE, keep, 0, 0, 0, 0, 0, 0) == UINT64_MAX ? -1 : 0;
}

/* Process control. */
__attribute__((noreturn)) void helix_exit(int status);

/* Run the program at the absolute path `path` as a child and wait for it. argv is
 * NULL-terminated; argv[0] is conventionally the path. Returns the child's exit
 * status, or -1 if it could not run. This kernel has no fork: the caller is not
 * replaced, it resumes with the child's status. */
int64_t helix_spawn(const char *path, char *const argv[]);

/* As helix_spawn, with an explicit environment (envp is NULL-terminated). Passing
 * NULL for envp gives the child this process's environment, as helix_spawn does. */
int64_t helix_spawn_env(const char *path, char *const argv[], char *const envp[]);
void helix_yield(void);
/* Sleep at least `ms` milliseconds (timer-based, 10 ms resolution). */
void helix_sleep_ms(uint32_t ms);
/* Milliseconds since boot, in 10 ms steps. */
uint64_t helix_uptime_ms(void);
/* Seconds since 1970-01-01 UTC, or 0 if the kernel has no wall clock. */
uint64_t helix_time(void);

/* Handle rights (the kernel's OBJECT_RIGHT_*). */
#define HELIX_RIGHT_READ      (1u << 0)
#define HELIX_RIGHT_WRITE     (1u << 1)
#define HELIX_RIGHT_DUPLICATE (1u << 2)
#define HELIX_RIGHT_INSPECT   (1u << 3)
#define HELIX_RIGHT_CONTROL   (1u << 4)

/* The handle a process started by helix_spawn finds its inherited handle at. */
#define HELIX_INHERITED_HANDLE 0x10001u

/* Start `path` as a process that runs concurrently and return its pid, or -1. argv and envp
 * are NULL-terminated (envp NULL keeps the caller's environment). `inherit` is a handle to pass
 * to the child (0 for none), which needs HELIX_RIGHT_DUPLICATE; the child gets `rights`, a subset
 * of the rights this process holds, as HELIX_INHERITED_HANDLE. Processes take turns only when
 * one blocks, yields or exits. */
int64_t helix_spawn_async(const char *path, const char *const *argv, const char *const *envp,
                    handle_t inherit, uint32_t rights);

/* Block until the spawned process `pid` exits; returns its exit status, or -1 for an unknown
 * pid or one already waited for. */
int64_t helix_wait(int64_t pid);

/* Map the first `pages` pages of the device region behind `region` at `va` (page aligned, inside
 * HELIX_DEVICE_WINDOW_BASE..LIMIT). Needs the READ right, and WRITE if `writable`. 0 or -1. */
#define HELIX_DEVICE_WINDOW_BASE  0x20000000ULL
#define HELIX_DEVICE_WINDOW_LIMIT 0x30000000ULL
int helix_device_map(handle_t region, void *va, size_t pages, int writable);

/* out[0] = physical address, out[1] = length in bytes. Needs the INSPECT right. 0 or -1. */
int helix_device_info(handle_t region, uint64_t out[2]);

/* Allocate `pages` (1..256) of zeroed shared memory; returns a handle with READ, WRITE, DUPLICATE
 * and INSPECT, or (handle_t)-1. Map it with helix_device_map; pass it to a child with
 * helix_spawn_async (give the child only the rights it needs). The memory is freed when the last
 * handle to it is closed and every process that mapped it has exited. */
handle_t helix_shm_create(size_t pages);
void *helix_thread_create(void (*entry)(void));

/* Channel IPC. */
/* Channels: each message is one 64-bit word. A timeout in milliseconds, or
 * HELIX_CHANNEL_WAIT_FOREVER to wait without a limit. Send and receive return 0 on success
 * and -1 on error or timeout. */
#define HELIX_CHANNEL_WAIT_FOREVER 0xFFFFFFFFu
handle_t helix_channel_create(void);
int helix_channel_send(handle_t channel, uint64_t value, uint32_t timeout_ms);
int helix_channel_recv(handle_t channel, uint64_t *value, uint32_t timeout_ms);

/* Size of a block returned by helix_malloc (its usable bytes). */
size_t helix_msize(void *p);

/* Wait for the next console key (blocking) and return it. */
int helix_console_getchar(void);

/* String / utility. */
int helix_write_fd(int fd, const char *fmt, ...);
char *helix_read_line(int fd);
char *helix_strdup(const char *s);
size_t helix_strlen(const char *s);
int helix_strcmp(const char *s1, const char *s2);
char *helix_strcat(char *restrict s1, const char *restrict s2);

/* -----------------------------------------------------------
 * Internal / low-level helpers (may change without notice).
 * ----------------------------------------------------------- */
int helix_linux_to_native(int linux_num);
int helix_errno(void);

/* --- End of libhelix.h --- */

#endif /* HELIX_LIBHELIX_H */