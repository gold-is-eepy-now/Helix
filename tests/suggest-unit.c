/* suggest-unit.c — host test for userspace/shell/suggest.c (the shell's command prediction). */
#include <stdio.h>
#include <string.h>

#include "../userspace/shell/suggest.h"

static int g_fail, g_total;
#define CHECK(c, what) do { g_total++; if (!(c)) { g_fail++; printf("FAIL: %s\n", what); } else printf("PASS: %s\n", what); } while (0)

static const char *g_hist[] = { "ls /bin", "echo hello", "cat /etc/motd", "echo help me", "ls /" };
static const char *get(size_t i, void *ctx) { (void)ctx; return i < 5 ? g_hist[i] : NULL; }

int main(void) {
    char out[64];
    size_t r;

    r = suggest_from_history("ec", 2, 5, get, NULL, out, sizeof out);
    CHECK(r == strlen("ho help me") && strcmp(out, "ho help me") == 0, "newest history match wins (echo help me, not echo hello)");
    r = suggest_from_history("echo hel", 8, 5, get, NULL, out, sizeof out);
    CHECK(strcmp(out, "p me") == 0 && r == 4, "longer prefix still picks the newest line that matches");
    r = suggest_from_history("echo hell", 9, 5, get, NULL, out, sizeof out);
    CHECK(strcmp(out, "o") == 0, "a prefix only an older line has falls back to it");
    r = suggest_from_history("ls /", 4, 5, get, NULL, out, sizeof out);
    CHECK(r == 3 && strcmp(out, "bin") == 0, "an exact match is skipped; the next longer one is used");
    r = suggest_from_history("zzz", 3, 5, get, NULL, out, sizeof out);
    CHECK(r == 0 && out[0] == '\0', "no match gives nothing");
    r = suggest_from_history("", 0, 5, get, NULL, out, sizeof out);
    CHECK(r == 0, "an empty line is never predicted");
    r = suggest_from_history("echo hello", 10, 5, get, NULL, out, sizeof out);
    CHECK(r == 0, "a line equal to the history entry has nothing to add");
    r = suggest_from_history("e", 1, 5, get, NULL, out, 4);
    CHECK(r == 3 && strcmp(out, "cho") == 0, "output is truncated to the buffer and stays NUL-terminated");
    r = suggest_from_history("e", 1, 5, get, NULL, out, 0);
    CHECK(r == 0, "a zero-size output buffer is safe");

    const char *names = "cat\nchantest\ncp\necho\nenv\nedit\nls\n";
    size_t nn = strlen(names);
    r = suggest_command("c", 1, names, nn, out, sizeof out);
    CHECK(strcmp(out, "p") == 0, "command: shortest match (cp, not cat or chantest)");
    r = suggest_command("ch", 2, names, nn, out, sizeof out);
    CHECK(strcmp(out, "antest") == 0, "command: unique prefix completes");
    r = suggest_command("e", 1, names, nn, out, sizeof out);
    CHECK(strcmp(out, "nv") == 0 || strcmp(out, "dit") == 0, "command: ties among the shortest are resolved to a real name");
    CHECK(r > 0, "command: a result for 'e'");
    r = suggest_command("cat /", 5, names, nn, out, sizeof out);
    CHECK(r == 0, "command: nothing after the first word");
    r = suggest_command("cat", 3, names, nn, out, sizeof out);
    CHECK(r == 0, "command: an exact name has nothing to add");
    r = suggest_command("q", 1, names, nn, out, sizeof out);
    CHECK(r == 0, "command: no match");

    r = suggest_any("ec", 2, 5, get, NULL, names, nn, out, sizeof out);
    CHECK(strcmp(out, "ho help me") == 0, "any: history beats a command name");
    r = suggest_any("ls", 2, 0, get, NULL, names, nn, out, sizeof out);
    CHECK(r == 0, "any: no history and an exact name gives nothing");
    r = suggest_any("l", 1, 0, get, NULL, names, nn, out, sizeof out);
    CHECK(strcmp(out, "s") == 0, "any: with no history it falls back to command names");

    const char *listing = "d\t0\tetc\nf\t812\tcat\nf\t9\techo\nd\t0\tsub\n";
    char names2[64];
    size_t w = suggest_names_from_listing(listing, strlen(listing), names2, sizeof names2);
    CHECK(w == strlen("cat\necho\n") && memcmp(names2, "cat\necho\n", w) == 0, "listing: directories are skipped, names kept");
    w = suggest_names_from_listing(listing, strlen(listing), names2, 5);
    CHECK(w == 4 && memcmp(names2, "cat\n", 4) == 0, "listing: stops before overflowing the buffer");

    printf("suggest-unit: %d/%d passed\n", g_total - g_fail, g_total);
    return g_fail != 0;
}
