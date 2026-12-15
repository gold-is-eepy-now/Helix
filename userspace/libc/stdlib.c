/* stdlib.c — allocation (on the program break, via libhelix), exit and number
 * parsing (see include/stdlib.h). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "libhelix.h"

void *malloc(size_t n) {
    void *p = helix_malloc(n);
    if (p == NULL) errno = ENOMEM;
    return p;
}

void *calloc(size_t count, size_t size) {
    if (size != 0 && count > (size_t)-1 / size) {
        errno = ENOMEM;
        return NULL;
    }
    size_t total = count * size;
    void *p = malloc(total);
    if (p != NULL) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n) {
    if (p == NULL) return malloc(n);
    size_t old = helix_msize(p);
    void *q = malloc(n);
    if (q == NULL) return NULL;
    memcpy(q, p, old < n ? old : n);
    helix_free_mem(p);
    return q;
}

void free(void *p) {
    helix_free_mem(p);
}

void exit(int status) {
    helix_exit(status);
}

void abort(void) {
    helix_exit(134);
}

#define HELIX_ULONG_MAX (~0UL)
#define HELIX_LONG_MAX  ((long)(HELIX_ULONG_MAX >> 1))

/* Shared parser for strtol and strtoul. Skips white space, takes an optional sign, then
 * digits in `base` (2..36). Base 0 picks 16 for a 0x prefix, 8 for a leading 0, else 10;
 * base 16 also accepts 0x. Stops at the first character that is not a digit. Sets *neg to
 * the sign and *overflow if the magnitude does not fit an unsigned long. A bad base sets
 * errno to EINVAL and converts nothing. */
static unsigned long parse_magnitude(const char *s, char **end, int base, int *neg, int *overflow) {
    const char *p = s;
    *neg = 0;
    *overflow = 0;
    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
        if (end != NULL) *end = (char *)s;
        return 0;
    }
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    if (*p == '-') { *neg = 1; p++; } else if (*p == '+') { p++; }

    int hex_prefix = p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    if (hex_prefix && (base == 0 || base == 16)) {
        /* Only treat 0x as a prefix when a hex digit follows; otherwise "0" is the number. */
        char c = p[2];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            p += 2;
            base = 16;
        }
    }
    if (base == 0) base = (p[0] == '0') ? 8 : 10;

    unsigned long v = 0;
    int any = 0;
    for (;; p++) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'z') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z') d = *p - 'A' + 10;
        else break;
        if (d >= base) break;
        if (v > (HELIX_ULONG_MAX - (unsigned long)d) / (unsigned long)base) *overflow = 1;
        v = v * (unsigned long)base + (unsigned long)d;
        any = 1;
    }
    if (end != NULL) *end = (char *)(any ? p : s);
    return v;
}

/* On overflow the result is clamped to LONG_MAX or LONG_MIN and errno is set to ERANGE. */
long strtol(const char *s, char **end, int base) {
    int neg, overflow;
    unsigned long v = parse_magnitude(s, end, base, &neg, &overflow);
    unsigned long limit = (unsigned long)HELIX_LONG_MAX + (neg ? 1UL : 0UL);
    if (overflow || v > limit) {
        errno = ERANGE;
        return neg ? -HELIX_LONG_MAX - 1 : HELIX_LONG_MAX;
    }
    return neg ? (long)(0UL - v) : (long)v;
}

int atoi(const char *s) {
    return (int)strtol(s, NULL, 10);
}

/* Same parsing as strtol. A leading '-' negates the result as unsigned, as C specifies.
 * On overflow the result is ULONG_MAX and errno is ERANGE. */
unsigned long strtoul(const char *s, char **end, int base) {
    int neg, overflow;
    unsigned long v = parse_magnitude(s, end, base, &neg, &overflow);
    if (overflow) {
        errno = ERANGE;
        return HELIX_ULONG_MAX;
    }
    return neg ? 0UL - v : v;
}

/* Swaps two elements of `size` bytes, one byte at a time (no temporary buffer needed). */
static void swap_elems(char *a, char *b, size_t size) {
    for (size_t i = 0; i < size; i++) {
        char t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

/* Restores the max-heap property for the subtree at `root`, within the first `n` elements. */
static void sift_down(char *base, size_t root, size_t n, size_t size,
                      int (*cmp)(const void *, const void *)) {
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= n) return;
        if (child + 1 < n && cmp(base + child * size, base + (child + 1) * size) < 0) child++;
        if (cmp(base + root * size, base + child * size) >= 0) return;
        swap_elems(base + root * size, base + child * size, size);
        root = child;
    }
}

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    char *b = base;
    if (n < 2 || size == 0 || cmp == NULL) return;
    /* Build a max-heap, then repeatedly move the largest element to the end. */
    for (size_t i = n / 2; i-- > 0; ) sift_down(b, i, n, size, cmp);
    for (size_t end = n - 1; end > 0; end--) {
        swap_elems(b, b + end * size, size);
        sift_down(b, 0, end, size, cmp);
    }
}

void *bsearch(const void *key, const void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *)) {
    const char *b = base;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char *elem = b + mid * size;
        int c = cmp(key, elem);
        if (c == 0) return (void *)elem;
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

