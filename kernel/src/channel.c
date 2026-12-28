/* channel.c — rendezvous channels for kernel threads, with timeouts.
 *
 * Every operation runs inside a thread critical section (interrupts off), so a timer
 * tick cannot wake a parked thread halfway through a hand-over. A waiter that timed
 * out is READY but still pointed to by the channel. Before a value is handed over,
 * each side checks that the other is still WAITING, and treats a timed-out party as
 * absent.
 */
#include "channel.h"

#include <stddef.h>
#include <stdint.h>

#include "thread.h"

/* The default rendezvous channel backs onto plain kernel storage: it belongs
 * to the scheduler demo rather than the object manager, so it never shows up
 * in the object registry's live-object count. Object-backed channels are
 * created through the object manager by whoever needs handle semantics. */
static channel_t g_default_channel;

static channel_t *g_channel;

channel_t *channel_default(void) { return g_channel; }

void channel_init(void) {
    g_channel = &g_default_channel;
}

static bool channel_send_until(channel_t *ch, uint64_t value, object_t *obj, uint32_t rights,
                               uint64_t deadline) {
    uint64_t irq = thread_critical_enter();

    if (ch->receiver_waiting != NULL) {
        thread_t *receiver = ch->receiver_waiting;
        ch->receiver_waiting = NULL;
        if (thread_is_waiting(receiver)) {
            /* Hand the value over and keep running: the receiver resumes when scheduled. */
            *ch->receiver_out = value;
            if (ch->receiver_obj_out != NULL) {
                /* The receiver gets its own reference; if the object is going away, none. */
                *ch->receiver_obj_out = (obj != NULL && object_retain(obj)) ? obj : NULL;
                *ch->receiver_rights_out = rights;
            }
            ch->receiver_obj_out = NULL;
            thread_wake(receiver);
            thread_critical_exit(irq);
            return true;
        }
        /* That receiver's timeout already fired: it is gone, so park as usual. */
    }

    if (ch->sender_waiting != NULL) {
        if (thread_is_waiting(ch->sender_waiting)) {
            thread_critical_exit(irq); /* another sender is parked: busy */
            return false;
        }
        ch->sender_waiting = NULL;     /* stale: its timeout already fired */
    }

    ch->sender_waiting = thread_current();
    ch->sender_value = value;
    ch->sender_obj = obj;
    ch->sender_rights = rights;
    bool done = thread_block_until(deadline);
    if (!done && ch->sender_waiting == thread_current()) {
        ch->sender_waiting = NULL;     /* timed out: withdraw the offer */
        ch->sender_obj = NULL;
    }
    thread_critical_exit(irq);
    return done;
}

static bool channel_recv_until(channel_t *ch, uint64_t *out, object_t **obj_out, uint32_t *rights_out,
                               uint64_t deadline) {
    if (obj_out != NULL) *obj_out = NULL;
    uint64_t irq = thread_critical_enter();

    if (ch->sender_waiting != NULL) {
        thread_t *sender = ch->sender_waiting;
        ch->sender_waiting = NULL;
        if (thread_is_waiting(sender)) {
            *out = ch->sender_value;
            if (obj_out != NULL) {
                object_t *o = ch->sender_obj;
                *obj_out = (o != NULL && object_retain(o)) ? o : NULL;
                *rights_out = ch->sender_rights;
            }
            ch->sender_obj = NULL;
            thread_wake(sender);
            thread_critical_exit(irq);
            return true;
        }
        /* That sender timed out: ignore its stale offer and park. */
    }

    if (ch->receiver_waiting != NULL) {
        if (thread_is_waiting(ch->receiver_waiting)) {
            thread_critical_exit(irq); /* another receiver is parked: busy */
            return false;
        }
        ch->receiver_waiting = NULL;   /* stale: its timeout already fired */
    }

    ch->receiver_waiting = thread_current();
    ch->receiver_out = out;
    ch->receiver_obj_out = obj_out;
    ch->receiver_rights_out = rights_out;
    bool done = thread_block_until(deadline);
    if (!done && ch->receiver_waiting == thread_current()) {
        ch->receiver_waiting = NULL;   /* timed out: withdraw the request */
        ch->receiver_obj_out = NULL;
    }
    thread_critical_exit(irq);
    return done;
}

void channel_send(channel_t *channel, uint64_t value) {
    (void)channel_send_until(channel, value, NULL, 0, THREAD_NO_DEADLINE);
}

bool channel_recv(channel_t *channel, uint64_t *out) {
    return channel_recv_until(channel, out, NULL, NULL, THREAD_NO_DEADLINE);
}

bool channel_send_timeout(channel_t *channel, uint64_t value, uint32_t timeout_ms) {
    return channel_send_until(channel, value, NULL, 0, thread_deadline_after_ms(timeout_ms));
}

bool channel_recv_timeout(channel_t *channel, uint64_t *out, uint32_t timeout_ms) {
    return channel_recv_until(channel, out, NULL, NULL, thread_deadline_after_ms(timeout_ms));
}

static uint64_t deadline_for(uint32_t timeout_ms) {
    return timeout_ms == CHANNEL_WAIT_FOREVER ? THREAD_NO_DEADLINE : thread_deadline_after_ms(timeout_ms);
}

bool channel_send_object_timeout(channel_t *channel, uint64_t value, object_t *object, uint32_t rights,
                                 uint32_t timeout_ms) {
    return channel_send_until(channel, value, object, rights, deadline_for(timeout_ms));
}

bool channel_recv_object_timeout(channel_t *channel, uint64_t *out, object_t **obj_out,
                                 uint32_t *rights_out, uint32_t timeout_ms) {
    return channel_recv_until(channel, out, obj_out, rights_out, deadline_for(timeout_ms));
}
