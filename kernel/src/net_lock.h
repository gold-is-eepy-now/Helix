/* net_lock.h — one lock for the whole network stack (0.5.119).
 *
 * The stack's state is shared and not safe against interleaving: the e1000 transmit and receive
 * rings (g_tx_tail, g_rx_next, the frame buffers), the ARP cache, the TCP connection and listener
 * tables, the UDP slots and the static segment buffers. Every public entry point takes this lock.
 *
 * It is not a preempt-off section like ext4's: network calls wait for replies by polling for
 * hundreds of milliseconds, and switching every other thread off for that long is wrong. Instead
 * the holder stays preemptible, and a thread that finds the lock taken yields until the owner
 * releases it. The owner is recorded, so the same thread may take it again (net_poll calls the
 * input handlers, which send, which poll...). One CPU, so no atomics are needed beyond a short
 * interrupt-off section around the owner check.
 *
 * Do not call from an interrupt handler: a contended net_lock() yields. */
#ifndef HELIX_NET_LOCK_H
#define HELIX_NET_LOCK_H

#include <stdint.h>

void net_lock(void);   /* exported for netstress, which holds it on purpose */
void net_unlock(void);

/* Times a thread had to wait for the lock: the test uses it to show the threads overlapped. */
uint32_t net_lock_contended(void);

#endif
