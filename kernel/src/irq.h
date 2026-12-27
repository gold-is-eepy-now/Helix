/* irq.h — interrupt objects: a capability for one hardware IRQ line, so a ring-3 driver can wait
 * for its device's interrupt without any ring-0 handler code of its own.
 *
 * Helix glue code (hand-written, small), following the shape of seL4's IRQHandler and Zircon's
 * interrupt objects, which are public designs; no code was copied. When the line fires the kernel
 * ISR counts it, MASKS the line at the PIC (a level-triggered PCI line would otherwise fire again
 * at once, because the device is still asserting it) and wakes the waiter. The driver services the
 * device, then calls SYS_IRQ_ACK, which unmasks the line. Only kernel code can create one; a
 * process gets a handle to it at spawn. See docs/38-irq-delivery.md. */
#ifndef HELIX_IRQ_H
#define HELIX_IRQ_H

#include <stdbool.h>
#include <stdint.h>

#include "object.h"

/* Create the object for PIC line 1..15 (0 is the timer and is refused). One object per line;
 * NULL if the line is taken or out of range. The line starts masked until the first ack. */
object_t *irq_object_create(uint8_t line);

/* Called by the interrupt handler for every non-timer line. True if an object owned the line
 * (the line is now masked and the waiter woken); false if nobody did. Must not block. */
bool irq_object_fire(uint8_t line);

/* Wait up to `timeout_ms` for the line to fire. Returns the number of interrupts that happened
 * since the last wait (>= 1), or 0 on timeout. */
uint32_t irq_object_wait(object_t *object, uint32_t timeout_ms);

/* Unmask the line again (the driver has dealt with the device). */
void irq_object_ack(object_t *object);

bool irq_object_is(object_t *object);

/* Interrupts counted on a line since its object was created (for tests and `irqs`). */
uint32_t irq_object_total(object_t *object);

#endif /* HELIX_IRQ_H */
