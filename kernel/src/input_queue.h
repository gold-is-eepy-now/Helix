/* input_queue.h — the event type and the bounded queue every input device owns.
 *
 * Pure logic with no kernel dependencies, so tests/input-queue-unit.c can compile it on the
 * host. input_device.c wraps one of these in an object. See docs/34-input-subsystem.md.
 *
 * Events carry what happened, not which hardware reported it, so USB, PS/2 and SPI drivers
 * all publish the same thing and the shell and desktop cannot tell them apart.
 */
#ifndef HELIX_INPUT_QUEUE_H
#define HELIX_INPUT_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    INPUT_EV_KEY = 1,      /* code: Helix key code (ASCII or KBD_KEY_*), value: 1 press, 0 release */
    INPUT_EV_REL = 2,      /* code: INPUT_REL_*, value: signed movement since the last event */
    INPUT_EV_BUTTON = 3,   /* code: button number (0 left, 1 right, 2 middle), value: 1 down, 0 up */
} input_event_type_t;

enum { INPUT_REL_X = 0, INPUT_REL_Y = 1, INPUT_REL_WHEEL = 2 };

typedef struct {
    uint64_t timestamp_ms;   /* when the driver published it (kernel uptime) */
    uint16_t type;           /* input_event_type_t */
    uint16_t code;
    int32_t value;
} input_event_t;

#define INPUT_QUEUE_CAP 64u

typedef struct {
    input_event_t events[INPUT_QUEUE_CAP];
    uint32_t head;           /* next slot to write */
    uint32_t tail;           /* next slot to read */
    uint32_t dropped;        /* events refused because the queue was full */
} input_queue_t;

void input_queue_init(input_queue_t *q);
uint32_t input_queue_count(const input_queue_t *q);

/* Append an event. A full queue drops the NEW event and counts it (the oldest input is what
 * the user was waiting on). Consecutive INPUT_EV_REL events with the same code are merged into
 * one, so a flood of mouse movement cannot push key presses out of a queue. Returns false when
 * the event was dropped. */
bool input_queue_push(input_queue_t *q, const input_event_t *event);

/* Remove the oldest event. False when the queue is empty. */
bool input_queue_pop(input_queue_t *q, input_event_t *event);

/* Discard everything queued (the dropped counter is kept). */
void input_queue_clear(input_queue_t *q);

#endif /* HELIX_INPUT_QUEUE_H */
