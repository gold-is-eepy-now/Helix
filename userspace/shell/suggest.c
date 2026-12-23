/* suggest.c — see suggest.h. Helix glue; the idea is from zsh-autosuggestions (MIT). */
#include "suggest.h"

static size_t slen(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') n++;
    return n;
}

static int has_prefix(const char *s, size_t slen_, const char *p, size_t plen) {
    if (slen_ < plen) return 0;
    for (size_t i = 0; i < plen; i++) {
        if (s[i] != p[i]) return 0;
    }
    return 1;
}

static size_t copy_out(const char *s, size_t n, char *out, size_t cap) {
    if (cap == 0) return 0;
    if (n + 1 > cap) n = cap - 1;
    for (size_t i = 0; i < n; i++) out[i] = s[i];
    out[n] = '\0';
    return n;
}

size_t suggest_from_history(const char *line, size_t len, size_t count,
                            suggest_hist_fn get, void *ctx, char *out, size_t cap) {
    if (cap > 0) out[0] = '\0';
    if (len == 0 || get == NULL) return 0;
    for (size_t i = count; i > 0; i--) {
        const char *h = get(i - 1, ctx);
        if (h == NULL) continue;
        size_t hl = slen(h);
        if (hl > len && has_prefix(h, hl, line, len)) return copy_out(h + len, hl - len, out, cap);
    }
    return 0;
}

size_t suggest_command(const char *line, size_t len, const char *names, size_t n,
                       char *out, size_t cap) {
    if (cap > 0) out[0] = '\0';
    if (len == 0 || names == NULL) return 0;
    for (size_t i = 0; i < len; i++) {
        if (line[i] == ' ') return 0;            /* only the first word is a command name */
    }
    const char *best = NULL;
    size_t best_len = 0;
    size_t i = 0;
    while (i < n) {
        size_t j = i;
        while (j < n && names[j] != '\n') j++;
        size_t nl = j - i;
        if (nl > len && has_prefix(names + i, nl, line, len) && (best == NULL || nl < best_len)) {
            best = names + i;
            best_len = nl;
        }
        i = j + 1;
    }
    if (best == NULL) return 0;
    return copy_out(best + len, best_len - len, out, cap);
}

size_t suggest_any(const char *line, size_t len, size_t count, suggest_hist_fn get, void *ctx,
                   const char *names, size_t n, char *out, size_t cap) {
    size_t r = suggest_from_history(line, len, count, get, ctx, out, cap);
    if (r != 0) return r;
    return suggest_command(line, len, names, n, out, cap);
}

size_t suggest_names_from_listing(const char *listing, size_t n, char *out, size_t cap) {
    size_t w = 0;
    size_t i = 0;
    while (i < n) {
        size_t eol = i;
        while (eol < n && listing[eol] != '\n') eol++;
        char kind = listing[i];
        size_t t1 = i;
        while (t1 < eol && listing[t1] != '\t') t1++;
        size_t t2 = t1 + 1;
        while (t2 < eol && listing[t2] != '\t') t2++;
        if (kind != 'd' && t2 < eol) {
            size_t nl = eol - (t2 + 1);
            if (nl > 0 && w + nl + 1 <= cap) {
                for (size_t k = 0; k < nl; k++) out[w + k] = listing[t2 + 1 + k];
                w += nl;
                out[w++] = '\n';
            }
        }
        i = eol + 1;
    }
    return w;
}
