/* device.c — device-region objects (see device.h). */
#include "device.h"

typedef struct {
    uint64_t phys;
    uint64_t bytes;
    bool uncached;
} region_t;

object_t *device_region_create(uint64_t phys, uint64_t bytes, bool uncached) {
    if (bytes == 0 || (phys & 0xFFFu) != 0 || (bytes & 0xFFFu) != 0) return NULL;
    if (phys + bytes < phys) return NULL;                       /* wraps around the address space */
    object_t *object = object_create(OBJECT_TYPE_DEVICE_REGION, sizeof(region_t), NULL);
    if (object == NULL) return NULL;
    region_t *r = object_payload(object);
    r->phys = phys;
    r->bytes = bytes;
    r->uncached = uncached;
    return object;
}

bool device_region_info(object_t *object, uint64_t *phys, uint64_t *bytes, bool *uncached) {
    if (object == NULL || object_type(object) != OBJECT_TYPE_DEVICE_REGION) return false;
    const region_t *r = object_payload(object);
    *phys = r->phys;
    *bytes = r->bytes;
    *uncached = r->uncached;
    return true;
}
