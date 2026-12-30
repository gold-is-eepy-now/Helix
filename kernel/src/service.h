/* service.h — the service registry: names for capabilities (docs/43-service-registry.md).
 * Helix glue code, hand-written. */
#ifndef HELIX_SERVICE_H
#define HELIX_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "object.h"

#define SERVICE_NAME_MAX 24      /* bytes including the terminating NUL */
#define SERVICE_MAX      8

/* Publish `obj` under `name`. The registry keeps its own reference and records `rights` as the most
 * any client can get. False if the name is invalid or taken, the table is full, or rights is empty. */
bool service_register(const char *name, object_t *obj, uint32_t rights);

/* The object registered under `name`, with a new reference for the caller (release it), and the
 * rights ceiling in *rights. NULL if there is no such name. */
object_t *service_lookup(const char *name, uint32_t *rights);

/* Remove `name` and drop the registry's reference. False if it was not registered. */
bool service_unregister(const char *name);

uint32_t service_count(void);

/* Drop every name owned by process `pid` (called when it exits). Owner 0 means "no owner" and is
 * never released. */
void service_release_owner(uint32_t pid);

#endif
