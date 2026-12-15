/* time.h — wall-clock seconds and UTC calendar conversion.
 * No time zones: gmtime is UTC, and there is no localtime or mktime yet. */
#ifndef HELIX_LIBC_TIME_H
#define HELIX_LIBC_TIME_H

typedef long time_t;

struct tm {
    int tm_sec;    /* 0-59 */
    int tm_min;    /* 0-59 */
    int tm_hour;   /* 0-23 */
    int tm_mday;   /* 1-31 */
    int tm_mon;    /* 0-11 */
    int tm_year;   /* years since 1900 */
    int tm_wday;   /* 0-6, Sunday = 0 */
    int tm_yday;   /* 0-365 */
    int tm_isdst;  /* always 0 */
};

/* Seconds since 1970-01-01 UTC from the CMOS clock, or -1 if the kernel has no wall clock.
 * Stores the result in *t when t is not NULL. */
time_t time(time_t *t);

/* Breaks t down as UTC into a static buffer that the next call overwrites. */
struct tm *gmtime(const time_t *t);

/* Converts a broken-down time to seconds since the epoch, treating it as UTC (there are no
 * time zones). Out-of-range fields are normalised (month 12 is January of the next year,
 * day 32 spills into the next month) and *tm is rewritten with the normalised values. */
time_t mktime(struct tm *tm);

#endif
