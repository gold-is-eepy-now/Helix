/* stdlib.h — memory allocation, process exit and number parsing. */
#ifndef HELIX_LIBC_STDLIB_H
#define HELIX_LIBC_STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

void *malloc(size_t n);
void *calloc(size_t count, size_t size);
void *realloc(void *p, size_t n);
void free(void *p);

__attribute__((noreturn)) void exit(int status);
__attribute__((noreturn)) void abort(void);

long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
int atoi(const char *s);

/* Sorts n elements of `size` bytes at `base` with cmp. Heapsort: in place, no allocation,
 * O(n log n) worst case, NOT stable (equal elements may swap). */
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
/* Binary search in a sorted array. Returns a pointer to a matching element, or NULL. */
void *bsearch(const void *key, const void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *));

/* The environment (see libc/env.c). */
char *getenv(const char *name);
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);

#endif
