/* input_queue.c — bounded event queue (see input_queue.h). */
#include "input_queue.h"

#include <stddef.h>

void input_queue_init(input_queue_t *q) {
    if (q == NULL) return;
    q->head = q->tail = 0;
    q->dropped = 0;
}

uint32_t input_queue_count(const input_queue_t *q) {
    if (q == NULL) return 0;
    return (q->head + INPUT_QUEUE_CAP - q->tail) % INPUT_QUEUE_CAP;
}

static int32_t saturating_add(int32_t a, int32_t b) {
    int64_t sum = (int64_t)a + (int64_t)b;
    if (sum > INT32_MAX) return INT32_MAX;
    if (sum < INT32_MIN) return INT32_MIN;
    return (int32_t)sum;
}

bool input_queue_push(input_queue_t *q, const input_event_t *event) {
    if (q == NULL || event == NULL) return false;

    /* Merge into the newest queued event when both are the same kind of movement. Only the
     * immediately preceding event qualifies, so the order against key and button events is kept. */
    if (event->type == INPUT_EV_REL && input_queue_count(q) != 0) {
        input_event_t *last = &q->events[(q->head + INPUT_QUEUE_CAP - 1u) % INPUT_QUEUE_CAP];
        if (last->type == INPUT_EV_REL && last->code == event->code) {
            last->value = saturating_add(last->value, event->value);
            last->timestamp_ms = event->timestamp_ms;
            return true;
        }
    }

    /* One slot stays empty to tell full from empty. */
    uint32_t next = (q->head + 1u) % INPUT_QUEUE_CAP;
    if (next == q->tail) {
        q->dropped++;
        return false;
    }
    q->events[q->head] = *event;
    q->head = next;
    return true;
}

bool input_queue_pop(input_queue_t *q, input_event_t *event) {
    if (q == NULL || event == NULL || q->head == q->tail) return false;
    *event = q->events[q->tail];
    q->tail = (q->tail + 1u) % INPUT_QUEUE_CAP;
    return true;
}

void input_queue_clear(input_queue_t *q) {
    if (q == NULL) return;
    q->head = q->tail = 0;
}
