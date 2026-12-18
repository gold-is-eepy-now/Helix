/* input-queue-unit.c — host tests for the input event queue (kernel/src/input_queue.c).
 * The queue is pure logic; input_device.c (objects, registry, rights) is checked under QEMU by
 * the kernel shell's `input selftest`. Built and run by `make test`. */
#include <stdio.h>
#include <stdint.h>

#include "input_queue.h"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static input_event_t ev(uint16_t type, uint16_t code, int32_t value) {
    input_event_t e = { .timestamp_ms = 1, .type = type, .code = code, .value = value };
    return e;
}

int main(void) {
    input_queue_t q;
    input_event_t e;
    input_queue_init(&q);
    CHECK(input_queue_count(&q) == 0 && !input_queue_pop(&q, &e), "a new queue is empty");

    /* FIFO order. */
    for (int i = 0; i < 5; i++) { input_event_t k = ev(INPUT_EV_KEY, (uint16_t)('a' + i), 1); CHECK(input_queue_push(&q, &k), "push %d", i); }
    CHECK(input_queue_count(&q) == 5, "five queued (%u)", input_queue_count(&q));
    for (int i = 0; i < 5; i++) CHECK(input_queue_pop(&q, &e) && e.code == 'a' + i, "pop order %d", i);

    /* Capacity: one slot is spare, so CAP-1 events fit; the rest are dropped and counted. */
    int accepted = 0;
    for (int i = 0; i < 200; i++) { input_event_t k = ev(INPUT_EV_KEY, (uint16_t)i, 1); if (input_queue_push(&q, &k)) accepted++; }
    CHECK(accepted == (int)INPUT_QUEUE_CAP - 1, "capacity %d (got %d)", (int)INPUT_QUEUE_CAP - 1, accepted);
    CHECK(q.dropped == (uint32_t)(200 - accepted), "dropped counter (%u)", q.dropped);
    CHECK(input_queue_pop(&q, &e) && e.code == 0, "a full queue keeps the OLDEST event");

    /* Wrap-around: drain and refill past the end of the array several times. */
    input_queue_clear(&q);
    int wrap_ok = 1;
    for (int round = 0; round < 10; round++) {
        for (int i = 0; i < 40; i++) { input_event_t k = ev(INPUT_EV_KEY, (uint16_t)(round * 100 + i), 1); if (!input_queue_push(&q, &k)) wrap_ok = 0; }
        for (int i = 0; i < 40; i++) { if (!input_queue_pop(&q, &e) || e.code != round * 100 + i) wrap_ok = 0; }
    }
    CHECK(wrap_ok && input_queue_count(&q) == 0, "wrap-around keeps order");

    /* Movement merges so a flood cannot crowd out keys. */
    input_queue_clear(&q);
    for (int i = 0; i < 1000; i++) { input_event_t m = ev(INPUT_EV_REL, INPUT_REL_X, 1); input_queue_push(&q, &m); }
    CHECK(input_queue_count(&q) == 1 && q.dropped == (uint32_t)(200 - accepted), "1000 movements merge into one event (count %u)", input_queue_count(&q));
    CHECK(input_queue_pop(&q, &e) && e.value == 1000, "merged value is the sum (%d)", e.value);
    { input_event_t x = ev(INPUT_EV_REL, INPUT_REL_X, 2), y = ev(INPUT_EV_REL, INPUT_REL_Y, 3), b = ev(INPUT_EV_BUTTON, 0, 1), x2 = ev(INPUT_EV_REL, INPUT_REL_X, 4);
      input_queue_push(&q, &x); input_queue_push(&q, &y); input_queue_push(&q, &b); input_queue_push(&q, &x2);
      CHECK(input_queue_count(&q) == 4, "different axes, and movement after a button, are not merged (%u)", input_queue_count(&q)); }
    input_queue_clear(&q);
    { input_event_t big = ev(INPUT_EV_REL, INPUT_REL_X, INT32_MAX), more = ev(INPUT_EV_REL, INPUT_REL_X, 5), neg = ev(INPUT_EV_REL, INPUT_REL_Y, INT32_MIN), negmore = ev(INPUT_EV_REL, INPUT_REL_Y, -5);
      input_queue_push(&q, &big); input_queue_push(&q, &more); input_queue_pop(&q, &e);
      CHECK(e.value == INT32_MAX, "merging saturates instead of wrapping (%d)", e.value);
      input_queue_push(&q, &neg); input_queue_push(&q, &negmore); input_queue_pop(&q, &e);
      CHECK(e.value == INT32_MIN, "and saturates negative (%d)", e.value); }

    /* Error paths. */
    CHECK(!input_queue_push(NULL, &e) && !input_queue_push(&q, NULL) && !input_queue_pop(NULL, &e) && !input_queue_pop(&q, NULL), "NULL arguments are refused");
    CHECK(input_queue_count(NULL) == 0, "count of NULL is 0");

    printf("%s: %d failure(s)\n", fails ? "FAILED" : "all input queue checks passed", fails);
    return fails != 0;
}
