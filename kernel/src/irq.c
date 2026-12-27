/* irq.c — interrupt objects (see irq.h). Helix glue code, hand-written. */
#include "irq.h"

#include "pic.h"
#include "thread.h"

typedef struct {
    uint8_t line;
    uint32_t pending;        /* interrupts since the last wait */
    uint32_t total;
    thread_t *waiter;        /* the parked waiter, or NULL */
} irq_obj_t;

static irq_obj_t *g_irq[16];

static void irq_destroy(object_t *object, void *payload) {
    (void)object;
    irq_obj_t *q = payload;
    uint64_t f = thread_critical_enter();
    g_irq[q->line] = NULL;
    pic_set_mask(q->line);     /* nobody listens any more: leave the line quiet */
    thread_critical_exit(f);
}

object_t *irq_object_create(uint8_t line) {
    if (line == 0 || line > 15) return NULL;
    uint64_t f = thread_critical_enter();
    if (g_irq[line] != NULL) { thread_critical_exit(f); return NULL; }
    object_t *o = object_create(OBJECT_TYPE_IRQ, sizeof(irq_obj_t), irq_destroy);
    if (o == NULL) { thread_critical_exit(f); return NULL; }
    irq_obj_t *q = object_payload(o);
    q->line = line;
    q->pending = 0;
    q->total = 0;
    q->waiter = NULL;
    g_irq[line] = q;
    pic_set_mask(line);
    pic_set_level_trigger(line);     /* PCI lines are level-triggered (see pic.c) */
    thread_critical_exit(f);
    return o;
}

bool irq_object_fire(uint8_t line) {
    irq_obj_t *q = line < 16 ? g_irq[line] : NULL;
    if (q == NULL) return false;
    q->pending++;
    q->total++;
    pic_set_mask(line);                       /* until the driver acks */
    if (q->waiter != NULL) {
        thread_wake(q->waiter);
        q->waiter = NULL;
    }
    return true;
}

bool irq_object_is(object_t *object) {
    return object != NULL && object_type(object) == OBJECT_TYPE_IRQ;
}

uint32_t irq_object_wait(object_t *object, uint32_t timeout_ms) {
    if (!irq_object_is(object)) return 0;
    irq_obj_t *q = object_payload(object);
    uint64_t deadline = thread_deadline_after_ms(timeout_ms);
    uint64_t f = thread_critical_enter();
    uint32_t n = 0;
    if (q->pending == 0) {
        if (q->waiter != NULL && thread_is_waiting(q->waiter)) {
            thread_critical_exit(f);          /* one waiter at a time */
            return 0;
        }
        q->waiter = thread_current();
        (void)thread_block_until(deadline);
        if (q->waiter == thread_current()) q->waiter = NULL;   /* timed out: withdraw */
    }
    n = q->pending;
    q->pending = 0;
    thread_critical_exit(f);
    return n;
}

void irq_object_ack(object_t *object) {
    if (!irq_object_is(object)) return;
    irq_obj_t *q = object_payload(object);
    uint64_t f = thread_critical_enter();
    pic_clear_mask(q->line);
    thread_critical_exit(f);
}

uint32_t irq_object_total(object_t *object) {
    if (!irq_object_is(object)) return 0;
    return ((irq_obj_t *)object_payload(object))->total;
}
