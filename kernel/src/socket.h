/* socket.h — TCP sockets for ring 3: an OBJECT_TYPE_SOCKET reached through handles, and the one
 * multiplexed system call that works on it (docs/47-sockets.md). */
#ifndef HELIX_SOCKET_H
#define HELIX_SOCKET_H

#include <stdint.h>

#define SOCK_OP_CREATE  1u   /* () -> handle */
#define SOCK_OP_CONNECT 2u   /* (handle, ipv4_be, port, timeout_ms) -> 0, -1, -2 still connecting */
#define SOCK_OP_SEND    3u   /* (handle, buf, len, timeout_ms) -> len or -1 */
#define SOCK_OP_RECV    4u   /* (handle, buf, cap, timeout_ms) -> n, 0 closed, -1, -2 nothing yet */
#define SOCK_OP_POLL    5u   /* (entries, count, timeout_ms) -> number of entries with revents */

#define SOCK_POLL_IN    1u
#define SOCK_POLL_OUT   2u
#define SOCK_POLL_ERR   4u   /* revents only: failed, reset or bad handle */
#define SOCK_POLL_HUP   8u   /* revents only: the peer closed */
#define SOCK_POLL_MAX   16u

#define SOCK_SEND_MAX   16384u
#define SOCK_RECV_MAX   4096u

typedef struct {
    uint32_t handle;
    uint16_t events;
    uint16_t revents;
} sock_poll_t;

/* The SYS_SOCKET handler body. Returns the value for the caller's rax. */
uint64_t socket_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d);

#endif
