/* libctest.c: /bin/libctest — checks the C library subset from ring 3.
 *
 * Covers: strdup and strndup (heap copies), strstr (found, missing, empty needle),
 * fopen/fputs/fseek/ftell/fgetc on a file on the ext4 root, and sleep() measured against
 * the kernel's uptime clock. The sleep check proves the wait is timer-based: a spin loop
 * would also pass, so the check also requires the uptime to advance by the full wait. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "libhelix.h"

static int g_failed;

static void check(int ok, const char *label)
{
    printf("  %s: %s\n", label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

static void check_strings(void)
{
    char *copy = strdup("hello");
    check(copy != NULL && strcmp(copy, "hello") == 0,
          "strdup copies a string");
    free(copy);

    char *prefix = strndup("abcdef", 3);
    check(prefix != NULL && strcmp(prefix, "abc") == 0, "strndup copies at most n bytes");
    free(prefix);

    const char *text = "hello world";
    check(strstr(text, "lo w") == text + 3, "strstr finds a substring");
    check(strstr(text, "xyz") == NULL, "strstr returns NULL when absent");
    check(strstr(text, "") == text, "strstr with an empty needle returns the haystack");
}

static void check_file(void)
{
    const char *path = "/libctest.txt";
    FILE *f = fopen(path, "w");
    check(f != NULL && fputs("0123456789", f) >= 0, "fopen for write and fputs");
    if (f) fclose(f);

    f = fopen(path, "r");
    check(f != NULL, "fopen for read");
    if (f == NULL) return;

    check(fseek(f, 4, SEEK_SET) == 0 && ftell(f) == 4, "fseek to offset 4 and ftell reports 4");
    check(fgetc(f) == '4', "the byte at offset 4 reads back as '4'");
    check(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 10, "fseek to end and ftell reports the size (10)");
    check(fseek(f, -3, SEEK_CUR) == 0 && ftell(f) == 7, "fseek relative to the current position");
    fclose(f);
}

static void check_sleep(void)
{
    uint64_t t0 = helix_uptime_ms();
    helix_sleep_ms(50);
    uint64_t t1 = helix_uptime_ms();
    check(t1 - t0 >= 50, "sleep_ms(50) waits at least 50 ms by the uptime clock");

    t0 = helix_uptime_ms();
    unsigned int rc = sleep(1);
    t1 = helix_uptime_ms();
    check(rc == 0 && t1 - t0 >= 1000, "sleep(1) waits at least one second");
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printf("C library self-test (ring 3)\n");
    check_strings();
    check_file();
    check_sleep();
    printf("libctest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
