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

#include "object.h"
#include "thread.h"

/* Timeout argument meaning "wait without a timeout" (ring-3 ABI). */
#define CHANNEL_WAIT_FOREVER UINT32_MAX

typedef struct channel {
    struct thread *sender_waiting;   /* parked sender, or NULL */
    uint64_t sender_value;           /* the value it is offering */

    struct thread *receiver_waiting; /* parked receiver, or NULL */
    uint64_t *receiver_out;          /* where the receiver wants the value (on its stack) */

    /* Handle transfer (docs/41-handle-transfer.md). The sender's pointer is borrowed: the sender
     * holds its own reference for as long as it is parked in the call. The receiver is given a
     * NEW reference. */
    object_t *sender_obj;            /* object offered with the value, or NULL */
    uint32_t sender_rights;          /* rights the receiver's handle will have */
    object_t **receiver_obj_out;     /* where the receiver wants the object, or NULL for a plain recv */
    uint32_t *receiver_rights_out;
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

/* As the timed calls, but the message also carries an object. The sender keeps its own reference
 * (it must hold one for the duration of the call); on a completed hand-over the receiver gets a new
 * reference in *obj_out and the rights in *rights_out. A receiver that used the plain call (or
 * whose message carried no object) ends up with no object: the offer is simply dropped. For the
 * receive call, *obj_out is set to NULL first. A timeout of CHANNEL_WAIT_FOREVER waits for ever. */
bool channel_send_object_timeout(channel_t *channel, uint64_t value, object_t *object, uint32_t rights,
                                 uint32_t timeout_ms);
bool channel_recv_object_timeout(channel_t *channel, uint64_t *out, object_t **obj_out,
                                 uint32_t *rights_out, uint32_t timeout_ms);

#endif /* HELIX_CHANNEL_H */
