/* ioport.h — I/O-port range capabilities, so a ring-3 driver can reach a legacy device's
 * registers without being given the whole port space.
 *
 * Helix glue code (hand-written, small). A holder never executes IN/OUT itself: ring 3 has no I/O
 * privilege (the TSS has no permission bitmap), so it asks the kernel with SYS_IOPORT_IN/OUT, and
 * the kernel checks the handle's rights and the offset against the range first. That costs a
 * system call per access, which is fine for control registers. Only kernel code can create a
 * range; a process gets a handle at spawn. See docs/39-port-io.md. */
#ifndef HELIX_IOPORT_H
#define HELIX_IOPORT_H

#include <stdbool.h>
#include <stdint.h>

#include "object.h"

/* A range of `count` ports starting at `base`. NULL if it is empty, wraps past 0xFFFF, or touches
 * a port the kernel keeps for itself (the 8259 PICs and ELCR, the PIT, PCI configuration). */
object_t *ioport_object_create(uint16_t base, uint16_t count);

bool ioport_object_is(object_t *object);

/* Access `size` (1, 2 or 4) bytes at port base+offset. False if the access leaves the range or
 * the size is wrong; the caller has already checked the handle's rights. */
bool ioport_object_in(object_t *object, uint32_t offset, uint32_t size, uint32_t *value);
bool ioport_object_out(object_t *object, uint32_t offset, uint32_t size, uint32_t value);

#endif /* HELIX_IOPORT_H */
