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

static bool channel_send_until(channel_t *ch, uint64_t value, uint64_t deadline) {
    uint64_t irq = thread_critical_enter();

    if (ch->receiver_waiting != NULL) {
        thread_t *receiver = ch->receiver_waiting;
        ch->receiver_waiting = NULL;
        if (thread_is_waiting(receiver)) {
            /* Hand the value over and keep running: the receiver resumes when scheduled. */
            *ch->receiver_out = value;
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
    bool done = thread_block_until(deadline);
    if (!done && ch->sender_waiting == thread_current()) {
        ch->sender_waiting = NULL;     /* timed out: withdraw the offer */
    }
    thread_critical_exit(irq);
    return done;
}

static bool channel_recv_until(channel_t *ch, uint64_t *out, uint64_t deadline) {
    uint64_t irq = thread_critical_enter();

    if (ch->sender_waiting != NULL) {
        thread_t *sender = ch->sender_waiting;
        ch->sender_waiting = NULL;
        if (thread_is_waiting(sender)) {
            *out = ch->sender_value;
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
    bool done = thread_block_until(deadline);
    if (!done && ch->receiver_waiting == thread_current()) {
        ch->receiver_waiting = NULL;   /* timed out: withdraw the request */
    }
    thread_critical_exit(irq);
    return done;
}

void channel_send(channel_t *channel, uint64_t value) {
    (void)channel_send_until(channel, value, THREAD_NO_DEADLINE);
}

bool channel_recv(channel_t *channel, uint64_t *out) {
    return channel_recv_until(channel, out, THREAD_NO_DEADLINE);
}

bool channel_send_timeout(channel_t *channel, uint64_t value, uint32_t timeout_ms) {
    return channel_send_until(channel, value, thread_deadline_after_ms(timeout_ms));
}

bool channel_recv_timeout(channel_t *channel, uint64_t *out, uint32_t timeout_ms) {
    return channel_recv_until(channel, out, thread_deadline_after_ms(timeout_ms));
}
