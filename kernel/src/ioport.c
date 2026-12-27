/* ioport.c — I/O-port range capabilities (see ioport.h). Helix glue code, hand-written. */
#include "ioport.h"

#include "io.h"

typedef struct {
    uint16_t base;
    uint16_t count;
} ioport_obj_t;

/* Ports the kernel owns outright. A capability may not overlap them, whoever asks. */
static bool reserved(uint32_t first, uint32_t last) {
    static const struct { uint16_t lo, hi; } deny[] = {
        { 0x0020, 0x0021 }, { 0x00A0, 0x00A1 },   /* 8259 PICs */
        { 0x0040, 0x0043 },                       /* PIT */
        { 0x04D0, 0x04D1 },                       /* 8259 edge/level control */
        { 0x0CF8, 0x0CFF },                       /* PCI configuration */
    };
    for (unsigned i = 0; i < sizeof deny / sizeof deny[0]; i++)
        if (first <= deny[i].hi && last >= deny[i].lo) return true;
    return false;
}

object_t *ioport_object_create(uint16_t base, uint16_t count) {
    if (count == 0 || (uint32_t)base + count > 0x10000u) return NULL;
    if (reserved(base, (uint32_t)base + count - 1u)) return NULL;
    object_t *o = object_create(OBJECT_TYPE_IOPORT, sizeof(ioport_obj_t), NULL);
    if (o == NULL) return NULL;
    ioport_obj_t *p = object_payload(o);
    p->base = base;
    p->count = count;
    return o;
}

bool ioport_object_is(object_t *object) {
    return object != NULL && object_type(object) == OBJECT_TYPE_IOPORT;
}

static bool in_range(const ioport_obj_t *p, uint32_t offset, uint32_t size) {
    if (size != 1 && size != 2 && size != 4) return false;
    return offset <= p->count && size <= (uint32_t)p->count - offset;
}

bool ioport_object_in(object_t *object, uint32_t offset, uint32_t size, uint32_t *value) {
    if (!ioport_object_is(object)) return false;
    const ioport_obj_t *p = object_payload(object);
    if (!in_range(p, offset, size)) return false;
    uint16_t port = (uint16_t)(p->base + offset);
    *value = size == 1 ? inb(port) : size == 2 ? inw(port) : inl(port);
    return true;
}

bool ioport_object_out(object_t *object, uint32_t offset, uint32_t size, uint32_t value) {
    if (!ioport_object_is(object)) return false;
    const ioport_obj_t *p = object_payload(object);
    if (!in_range(p, offset, size)) return false;
    uint16_t port = (uint16_t)(p->base + offset);
    if (size == 1) outb(port, (uint8_t)value);
    else if (size == 2) outw(port, (uint16_t)value);
    else outl(port, value);
    return true;
}
