/* suggest.h — command prediction for the Helix userland shell.
 *
 * Design after zsh-autosuggestions (https://github.com/zsh-users/zsh-autosuggestions,
 * MIT licence, (c) 2013 Thiago de Arruda, (c) 2016-2021 Eric Freese): as you type, show the
 * rest of the most recent history line that starts with what you typed, and let a key accept it.
 * Only the idea and the "newest history match first" strategy are taken from it, and that
 * project is shell script, so NO code was copied. The C below is Helix glue written for this
 * tree. A second source, command names, is added for the first word (like completion menus).
 *
 * Pure functions, no libc, no allocation: unit-tested on the host (tests/suggest-unit.c). */
#ifndef HELIX_SUGGEST_H
#define HELIX_SUGGEST_H

#include <stddef.h>

/* History entry `index`, 0 = oldest, or NULL past the end. */
typedef const char *(*suggest_hist_fn)(size_t index, void *ctx);

/* The rest of the newest history line (of `count`) that starts with line[0..len) and is longer
 * than it. Writes it NUL-terminated to out (cap bytes) and returns its length, or 0 for none. */
size_t suggest_from_history(const char *line, size_t len, size_t count,
                            suggest_hist_fn get, void *ctx, char *out, size_t cap);

/* The rest of the shortest command name that starts with line[0..len) and is longer than it.
 * `names` holds names separated by '\n' (n bytes). Only for a first word: returns 0 if the line
 * already has a space. Ties go to the earlier name. */
size_t suggest_command(const char *line, size_t len, const char *names, size_t n,
                       char *out, size_t cap);

/* History first, then command names. */
size_t suggest_any(const char *line, size_t len, size_t count, suggest_hist_fn get, void *ctx,
                   const char *names, size_t n, char *out, size_t cap);

/* Turn a SYS_LISTDIR buffer ("kind\tsize\tname\n" lines) into names separated by '\n',
 * skipping directories. Returns the bytes written to out (cap bytes). */
size_t suggest_names_from_listing(const char *listing, size_t n, char *out, size_t cap);

#endif
