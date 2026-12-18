/* device.h — device-region objects: a capability for a range of physical memory that a device
 * (or a driver's DMA buffer) lives in.
 *
 * A region is an OBJECT_TYPE_DEVICE_REGION object (its own type, so a handle to some other device object can never be read as a region). Only kernel code can create one, and the only way for a
 * ring-3 process to get one is to be handed a handle (see usermode_spawn_async_from). The handle's
 * rights decide what the holder may do: READ maps the pages read-only, READ|WRITE maps them
 * writable. There is no way to name a physical address from ring 3, so there is no ambient
 * authority over device memory. SYS_DEVICE_MAP (docs/29-device-capabilities.md) is the user of this. */
#ifndef HELIX_DEVICE_H
#define HELIX_DEVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "object.h"

/* Create a region of `bytes` starting at `phys` (both multiples of 4096). `uncached` is for
 * device registers, false for ordinary RAM. Returns an owned reference, or NULL. */
object_t *device_region_create(uint64_t phys, uint64_t bytes, bool uncached);

/* Where a device-region object points; false if `object` is not one. */
bool device_region_info(object_t *object, uint64_t *phys, uint64_t *bytes, bool *uncached);

/* Shared memory: a region whose frames the kernel allocates (zeroed, physically contiguous) and
 * frees when the last reference to the object goes away. `pages` is 1..DEVICE_SHM_MAX_PAGES. Returns
 * an owned reference, or NULL (bad size, over the global cap, or out of memory). */
#define DEVICE_SHM_MAX_PAGES        256u
#define DEVICE_SHM_TOTAL_MAX_PAGES  4096u   /* 16 MiB across all live shared regions */
object_t *device_shm_create(uint32_t pages);

/* Pages currently held by live shared regions (the kernel shell's `shm` command prints this). */
uint64_t device_shm_pages_in_use(void);

#endif /* HELIX_DEVICE_H */
