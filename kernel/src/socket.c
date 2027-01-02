/* socket.c — see socket.h. Hand-written Helix glue over net_tcp.c; no outside code.
 *
 * Every wait here is "try once, then thread_yield" until the deadline: system calls are not
 * preempted, so a loop that only polled the card would stop every other process. */
#include "socket.h"

#include <stdbool.h>
#include <stddef.h>

#include "heap.h"
#include "kstring.h"
#include "net_lock.h"
#include "net_tcp.h"
#include "object.h"
#include "thread.h"
#include "time.h"
#include "uhandle.h"
#include "usermem.h"

#define SOCK_TIMEOUT_CAP_MS 60000u

typedef enum { SOCK_NEW, SOCK_CONNECTING, SOCK_OPEN, SOCK_FAILED } sock_state_t;

typedef struct {
    sock_state_t state;
    int conn;                 /* net_tcp slot, or -1 */
} sock_t;

static const uint64_t ERR = UINT64_MAX;          /* -1 */
static const uint64_t AGAIN = UINT64_MAX - 1;    /* -2 */

static void sock_destroy(object_t *object, void *payload) {
    (void)object;
    sock_t *s = payload;
    if (s->conn >= 0) net_tcp_close(s->conn);
    s->conn = -1;
}

static bool expired(uint64_t start, uint64_t timeout_ms) {
    return time_uptime_ms() - start >= timeout_ms;
}

static uint64_t clamp_timeout(uint64_t ms) {
    return ms > SOCK_TIMEOUT_CAP_MS ? SOCK_TIMEOUT_CAP_MS : ms;
}

static void fail(sock_t *s) {
    if (s->conn >= 0) net_tcp_close(s->conn);
    s->conn = -1;
    s->state = SOCK_FAILED;
}

/* Advance a pending connect by one step. */
static void progress(sock_t *s) {
    net_lock();                      /* two holders of one socket must not both act on it */
    if (s->state == SOCK_CONNECTING) {
        int r = net_tcp_connect_poll(s->conn);
        if (r == 1) s->state = SOCK_OPEN;
        else if (r < 0) fail(s);
    }
    net_unlock();
}

static uint64_t op_create(void) {
    object_t *obj = object_create(OBJECT_TYPE_SOCKET, sizeof(sock_t), sock_destroy);
    if (obj == NULL) return ERR;
    sock_t *s = object_payload(obj);
    s->state = SOCK_NEW;
    s->conn = -1;
    handle_t h = handle_create(uhandle_table(), obj,
                               OBJECT_RIGHT_READ | OBJECT_RIGHT_WRITE | OBJECT_RIGHT_DUPLICATE | OBJECT_RIGHT_INSPECT);
    object_release(obj);             /* the handle table holds its own reference */
    return h == 0 ? ERR : h;
}

static uint64_t op_connect(sock_t *s, uint64_t ip_be, uint64_t port, uint64_t timeout_ms) {
    if (port == 0 || port > 65535u || ip_be > UINT32_MAX) return ERR;
    net_lock();
    if (s->state == SOCK_NEW) {
        uint8_t ip[4] = { (uint8_t)(ip_be >> 24), (uint8_t)(ip_be >> 16), (uint8_t)(ip_be >> 8), (uint8_t)ip_be };
        s->conn = net_tcp_connect_start(ip, (uint16_t)port);
        s->state = s->conn < 0 ? SOCK_FAILED : SOCK_CONNECTING;
    }
    net_unlock();
    uint64_t start = time_uptime_ms();
    for (;;) {
        progress(s);
        if (s->state == SOCK_OPEN) return 0;
        if (s->state != SOCK_CONNECTING) return ERR;
        if (expired(start, timeout_ms)) return AGAIN;   /* call again to keep waiting */
        thread_yield();
    }
}

static uint64_t op_send(sock_t *s, uint64_t buf, uint64_t len, uint64_t timeout_ms) {
    if (s->state != SOCK_OPEN || len == 0 || len > SOCK_SEND_MAX) return ERR;
    if (!usermem_valid(buf, len, false)) return ERR;
    uint8_t *copy = kmalloc(len);
    if (copy == NULL) return ERR;
    memcpy(copy, (const void *)(uintptr_t)buf, len);
    net_lock();
    int r = s->state == SOCK_OPEN ? net_tcp_send(s->conn, copy, (uint32_t)len, (uint32_t)timeout_ms) : -1;
    /* A send that gave up part way leaves the stream in an unknown place: the socket is done. */
    if (r < 0 && s->state == SOCK_OPEN) fail(s);
    net_unlock();
    kfree(copy);
    return r < 0 ? ERR : (uint64_t)r;
}

static uint64_t op_recv(sock_t *s, uint64_t buf, uint64_t cap, uint64_t timeout_ms) {
    if (cap == 0) return ERR;
    if (cap > SOCK_RECV_MAX) cap = SOCK_RECV_MAX;
    if (!usermem_valid(buf, cap, true)) return ERR;
    uint8_t *tmp = kmalloc(cap);
    if (tmp == NULL) return ERR;
    uint64_t start = time_uptime_ms(), result = ERR;
    for (;;) {
        progress(s);
        int r = NET_TCP_AGAIN;
        net_lock();
        if (s->state == SOCK_OPEN) r = net_tcp_recv_nb(s->conn, tmp, (uint32_t)cap);
        else if (s->state != SOCK_CONNECTING) r = -1;
        net_unlock();
        if (r >= 0) {
            memcpy((void *)(uintptr_t)buf, tmp, (size_t)r);
            result = (uint64_t)r;
            break;
        }
        if (r != NET_TCP_AGAIN) break;
        if (expired(start, timeout_ms)) { result = AGAIN; break; }
        thread_yield();
    }
    kfree(tmp);
    return result;
}

static uint64_t op_poll(uint64_t entries, uint64_t count, uint64_t timeout_ms) {
    if (count == 0 || count > SOCK_POLL_MAX) return ERR;
    if (!usermem_valid(entries, count * sizeof(sock_poll_t), true)) return ERR;
    sock_poll_t *user = (sock_poll_t *)(uintptr_t)entries;
    sock_poll_t e[SOCK_POLL_MAX];
    object_t *obj[SOCK_POLL_MAX];
    memcpy(e, user, count * sizeof(sock_poll_t));
    for (uint64_t i = 0; i < count; i++) {
        /* Readiness is information about the stream, so it needs READ. */
        obj[i] = handle_get(uhandle_table(), e[i].handle, OBJECT_RIGHT_READ, OBJECT_TYPE_SOCKET);
    }
    uint64_t start = time_uptime_ms(), ready = 0;
    for (;;) {
        ready = 0;
        for (uint64_t i = 0; i < count; i++) {
            uint16_t r = 0;
            if (obj[i] == NULL) {
                r = SOCK_POLL_ERR;
            } else {
                sock_t *s = object_payload(obj[i]);
                progress(s);
                net_lock();
                if (s->state == SOCK_FAILED) {
                    r = SOCK_POLL_ERR;
                } else if (s->state == SOCK_OPEN) {
                    uint32_t st = net_tcp_status(s->conn);
                    if (st & NET_TCP_ST_READABLE) r |= SOCK_POLL_IN & e[i].events;
                    if (st & NET_TCP_ST_WRITABLE) r |= SOCK_POLL_OUT & e[i].events;
                    if (st & NET_TCP_ST_ERROR) r |= SOCK_POLL_ERR;
                    if (st & NET_TCP_ST_CLOSED) r |= SOCK_POLL_HUP;
                }
                net_unlock();
            }
            e[i].revents = r;
            if (r != 0) ready++;
        }
        if (ready != 0 || expired(start, timeout_ms)) break;
        thread_yield();
    }
    for (uint64_t i = 0; i < count; i++) {
        user[i].revents = e[i].revents;
        if (obj[i] != NULL) object_release(obj[i]);
    }
    return ready;
}

uint64_t socket_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    if (op == SOCK_OP_CREATE) return op_create();
    if (op == SOCK_OP_POLL) return op_poll(a, b, clamp_timeout(c));

    uint32_t right;
    if (op == SOCK_OP_CONNECT || op == SOCK_OP_SEND) right = OBJECT_RIGHT_WRITE;
    else if (op == SOCK_OP_RECV) right = OBJECT_RIGHT_READ;
    else return ERR;
    if (a > UINT32_MAX) return ERR;
    object_t *obj = handle_get(uhandle_table(), (handle_t)a, right, OBJECT_TYPE_SOCKET);
    if (obj == NULL) return ERR;
    sock_t *s = object_payload(obj);
    uint64_t result;
    if (op == SOCK_OP_CONNECT) result = op_connect(s, b, c, clamp_timeout(d));
    else if (op == SOCK_OP_SEND) result = op_send(s, b, c, clamp_timeout(d));
    else result = op_recv(s, b, c, clamp_timeout(d));
    object_release(obj);
    return result;
}
