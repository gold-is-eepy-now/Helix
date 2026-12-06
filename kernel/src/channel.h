/* channel.h — rendezvous channels for kernel threads, with optional timeouts.
 *
 * A channel carries one message at a time from a sender to a receiver. Whichever
 * side arrives first parks; the second side completes the rendezvous. The two
 * sides hand over the value without a context switch: the sender writes straight
 * into the receiver's output slot, wakes it, and keeps running.
 *
 * Limits: at most one parked sender and one parked receiver per channel. A
 * second party on a side that is already parked gets `false` at once.
 *
 * Timeouts are in milliseconds, rounded up to 10 ms ticks. A timeout of 0 means
 * "complete now or fail now". The untimed forms wait until the other side arrives.
 */
#ifndef HELIX_CHANNEL_H
#define HELIX_CHANNEL_H

#include <stdbool.h>
#include <stdint.h>

#include "thread.h"

/* Timeout argument meaning "wait without a timeout" (ring-3 ABI). */
#define CHANNEL_WAIT_FOREVER UINT32_MAX

typedef struct channel {
    struct thread *sender_waiting;   /* parked sender, or NULL */
    uint64_t sender_value;           /* the value it is offering */

    struct thread *receiver_waiting; /* parked receiver, or NULL */
    uint64_t *receiver_out;          /* where the receiver wants the value (on its stack) */
} channel_t;

channel_t *channel_default(void);
void channel_init(void);

/* Untimed: wait for the other side. */
void channel_send(channel_t *channel, uint64_t value);
bool channel_recv(channel_t *channel, uint64_t *out);

/* Timed: return true if the rendezvous completed, false if the timeout passed or
 * the other side is already parked. Nothing is left pending after a false return. */
bool channel_send_timeout(channel_t *channel, uint64_t value, uint32_t timeout_ms);
bool channel_recv_timeout(channel_t *channel, uint64_t *out, uint32_t timeout_ms);

#endif /* HELIX_CHANNEL_H */
