/* uhandle.c — the current user process's handle table (see uhandle.h). */
#include "uhandle.h"

#include <string.h>

static handle_table_t g_user_handles;

void uhandle_init(void) {
    handle_table_init(&g_user_handles);
}

handle_table_t *uhandle_table(void) {
    return &g_user_handles;
}

void uhandle_reset(void) {
    handle_table_close_all(&g_user_handles);
    handle_table_init(&g_user_handles);
}

void uhandle_save(handle_table_t *out) {
    memcpy(out, &g_user_handles, sizeof(*out));
    handle_table_init(&g_user_handles);
}

void uhandle_restore(const handle_table_t *in) {
    memcpy(&g_user_handles, in, sizeof(g_user_handles));
}
