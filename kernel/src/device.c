/* device.c — device-region objects (see device.h). */
#include "device.h"

#include <string.h>

#include "pmm.h"

typedef struct {
    uint64_t phys;
    uint64_t bytes;
    bool uncached;
    bool owned;          /* the kernel allocated these frames (shared memory) and must free them */
} region_t;

static uint64_t g_shm_pages;

/* Runs when the last reference is dropped: no handle and no process mapping holds the region. */
static void shm_destroy(object_t *object, void *payload) {
    (void)object;
    region_t *r = payload;
    if (!r->owned) return;
    pmm_free_frames((uintptr_t)r->phys, (size_t)(r->bytes / 4096u));
    g_shm_pages -= r->bytes / 4096u;
}

object_t *device_shm_create(uint32_t pages) {
    if (pages == 0 || pages > DEVICE_SHM_MAX_PAGES) return NULL;
    if (g_shm_pages + pages > DEVICE_SHM_TOTAL_MAX_PAGES) return NULL;
    uintptr_t phys = pmm_alloc_frames(pages);
    if (phys == 0) return NULL;
    /* A new process must never read another's old data: zero before anyone can map it. */
    memset((void *)(phys + pmm_hhdm_offset()), 0, (size_t)pages * 4096u);
    object_t *object = object_create(OBJECT_TYPE_DEVICE_REGION, sizeof(region_t), shm_destroy);
    if (object == NULL) {
        pmm_free_frames(phys, pages);
        return NULL;
    }
    region_t *r = object_payload(object);
    r->phys = phys;
    r->bytes = (uint64_t)pages * 4096u;
    r->uncached = false;
    r->owned = true;
    g_shm_pages += pages;
    return object;
}

uint64_t device_shm_pages_in_use(void) { return g_shm_pages; }

object_t *device_region_create(uint64_t phys, uint64_t bytes, bool uncached) {
    if (bytes == 0 || (phys & 0xFFFu) != 0 || (bytes & 0xFFFu) != 0) return NULL;
    if (phys + bytes < phys) return NULL;                       /* wraps around the address space */
    object_t *object = object_create(OBJECT_TYPE_DEVICE_REGION, sizeof(region_t), NULL);
    if (object == NULL) return NULL;
    region_t *r = object_payload(object);
    r->phys = phys;
    r->bytes = bytes;
    r->uncached = uncached;
    r->owned = false;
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
