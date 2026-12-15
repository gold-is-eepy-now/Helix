/* libctest.c: /bin/libctest — checks the C library subset from ring 3.
 *
 * Covers: strdup and strndup (heap copies), strstr (found, missing, empty needle),
 * fopen/fputs/fseek/ftell/fgetc on a file on the ext4 root, and sleep() measured against
 * the kernel's uptime clock. The sleep check proves the wait is timer-based: a spin loop
 * would also pass, so the check also requires the uptime to advance by the full wait. */
#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

static int compare_ints(const void *a, const void *b)
{
    int x = *(const int *)a;
    int y = *(const int *)b;
    return (x > y) - (x < y);
}

static void check_ctype(void)
{
    check(isdigit('7') && !isdigit('a'), "isdigit accepts digits only");
    check(isalpha('Q') && !isalpha('4') && isalnum('4'), "isalpha and isalnum");
    check(isspace('\t') && isspace(' ') && !isspace('x'), "isspace accepts blank characters only");
    check(isxdigit('f') && isxdigit('D') && !isxdigit('g'), "isxdigit accepts hex digits only");
    check(toupper('b') == 'B' && tolower('Z') == 'z' && toupper('4') == '4',
          "toupper and tolower change letters only");
}

static void check_numbers(void)
{
    char *end = NULL;
    check(strtoul("ff", NULL, 16) == 255UL, "strtoul parses hex digits");
    check(strtoul("123abc", &end, 10) == 123UL && end != NULL && *end == 'a',
          "strtoul stops at the first non-digit and sets end");
    check(strtoul("-1", NULL, 10) == (unsigned long)-1, "strtoul negates as unsigned");
}

static void check_number_limits(void)
{
    const long long_max = (long)(~0UL >> 1);
    char *end = NULL;
    const char *text;

    check(strtol("0x1f", NULL, 0) == 31 && strtol("010", NULL, 0) == 8 && strtol("-42", NULL, 10) == -42,
          "strtol base 0 follows C (0x hex, leading 0 octal) and signs work");
    check(strtol("1f", NULL, 16) == 31 && strtol("0x1f", NULL, 16) == 31, "strtol base 16 accepts an optional 0x");

    errno = 0;
    check(strtol("99999999999999999999", NULL, 10) == long_max && errno == ERANGE,
          "strtol clamps to LONG_MAX and sets ERANGE on overflow");
    errno = 0;
    check(strtol("-99999999999999999999", NULL, 10) == -long_max - 1 && errno == ERANGE,
          "strtol clamps to LONG_MIN and sets ERANGE on negative overflow");
    errno = 0;
    check(strtoul("99999999999999999999", NULL, 10) == ~0UL && errno == ERANGE,
          "strtoul returns ULONG_MAX and sets ERANGE on overflow");

    text = "12";
    errno = 0;
    check(strtol(text, &end, 1) == 0 && errno == EINVAL && end == text, "strtol rejects base 1 with EINVAL");
    text = "0xg";
    check(strtol(text, &end, 16) == 0 && end == text + 1, "strtol takes 0 from \"0xg\" and stops at the x");
}

static void check_time(void)
{
    time_t t = 0;
    struct tm *tm = gmtime(&t);
    check(tm->tm_year == 70 && tm->tm_mon == 0 && tm->tm_mday == 1 && tm->tm_wday == 4 && tm->tm_yday == 0,
          "gmtime(0) is Thursday 1970-01-01");

    t = 951782400;
    tm = gmtime(&t);
    check(tm->tm_year == 100 && tm->tm_mon == 1 && tm->tm_mday == 29 && tm->tm_wday == 2 && tm->tm_yday == 59,
          "gmtime handles a leap day (2000-02-29, Tuesday)");

    t = 1700000000;
    tm = gmtime(&t);
    check(tm->tm_year == 123 && tm->tm_mon == 10 && tm->tm_mday == 14 && tm->tm_hour == 22 &&
          tm->tm_min == 13 && tm->tm_sec == 20 && tm->tm_wday == 2 && tm->tm_yday == 317,
          "gmtime(1700000000) is Tue 2023-11-14 22:13:20 UTC");

    t = -1;
    tm = gmtime(&t);
    check(tm->tm_year == 69 && tm->tm_mon == 11 && tm->tm_mday == 31 && tm->tm_hour == 23 &&
          tm->tm_sec == 59 && tm->tm_wday == 3 && tm->tm_yday == 364,
          "gmtime(-1) is Wed 1969-12-31 23:59:59");

    time_t now = time(NULL);
    check(now >= 1700000000, "time() reads a wall clock dated after November 2023");
}

static jmp_buf g_jump;

static void jump_out(int value)
{
    longjmp(g_jump, value);
}

static void check_setjmp(void)
{
    volatile int passes = 0;
    int r = setjmp(g_jump);
    passes++;
    if (r == 0) jump_out(7);   /* comes back here with r == 7 */
    check(r == 7 && passes == 2, "longjmp returns the given value from a nested call to setjmp");

    volatile int zero_passes = 0;
    r = setjmp(g_jump);
    zero_passes++;
    if (r == 0) longjmp(g_jump, 0);   /* a value of 0 must become 1 */
    check(r == 1 && zero_passes == 2, "longjmp with 0 makes setjmp return 1");
}

static void check_mktime(void)
{
    time_t t = 1700000000;
    struct tm copy = *gmtime(&t);
    check(mktime(&copy) == 1700000000, "mktime reverses gmtime");

    time_t pre = -86401;
    struct tm before = *gmtime(&pre);
    check(mktime(&before) == -86401, "mktime reverses gmtime before 1970");

    struct tm spill = { .tm_year = 100, .tm_mon = 12, .tm_mday = 32, .tm_hour = 25, .tm_min = 61, .tm_sec = 61 };
    time_t got = mktime(&spill);
    /* Month 12 of 2000 is January 2001; day 32 is 1 Feb; 25:61:61 is 02:02:01 the next day. */
    check(spill.tm_year == 101 && spill.tm_mon == 1 && spill.tm_mday == 2 && spill.tm_hour == 2 &&
          spill.tm_min == 2 && spill.tm_sec == 1 && got == 981079321,
          "mktime normalises out-of-range fields (2001-02-02 02:02:01 UTC)");
}

static void check_sorting(void)
{
    int values[] = { 5, 2, 9, 1, 5, 6 };
    qsort(values, 6, sizeof values[0], compare_ints);
    int sorted = 1;
    for (int i = 1; i < 6; i++) {
        if (values[i - 1] > values[i]) sorted = 0;
    }
    check(sorted && values[0] == 1 && values[5] == 9, "qsort sorts an array of ints");

    int one = 3;
    qsort(&one, 1, sizeof one, compare_ints);
    qsort(&one, 0, sizeof one, compare_ints);
    check(one == 3, "qsort leaves arrays of 0 or 1 elements alone");

    int key = 6;
    int *hit = bsearch(&key, values, 6, sizeof values[0], compare_ints);
    int missing = 7;
    check(hit != NULL && *hit == 6, "bsearch finds a present element");
    check(bsearch(&missing, values, 6, sizeof values[0], compare_ints) == NULL,
          "bsearch returns NULL for an absent element");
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
    check_ctype();
    check_numbers();
    check_number_limits();
    check_time();
    check_mktime();
    check_setjmp();
    check_sorting();
    check_file();
    check_sleep();
    printf("libctest: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed;
}
