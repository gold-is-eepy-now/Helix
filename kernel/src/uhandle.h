/* uhandle.h — the handle table of the user process that is running.
 *
 * Handles that ring-3 code holds (channels, and later other objects) live in this table, not
 * in the kernel's own table. Like the file descriptor table (ufile), there is one table at a
 * time: a nested execve saves the caller's table, gives the child an empty one, and puts the
 * caller's back when the child exits. */
#ifndef HELIX_UHANDLE_H
#define HELIX_UHANDLE_H

#include "object.h"

void uhandle_init(void);

/* The table of the running user process. */
handle_table_t *uhandle_table(void);

/* Close every handle in the current table (releasing their object references) and empty it. */
void uhandle_reset(void);

/* Move the current table into *out and leave the current table empty. The caller now owns
 * the references in *out. */
void uhandle_save(handle_table_t *out);

/* Put back a table that uhandle_save filled. The current table must be empty. */
void uhandle_restore(const handle_table_t *in);

#endif /* HELIX_UHANDLE_H */
