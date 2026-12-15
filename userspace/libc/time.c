/* time.c — wall clock and UTC date conversion. Integer arithmetic only (no floating point). */
#include <stddef.h>
#include <time.h>

#include "libhelix.h"

time_t time(time_t *t) {
    uint64_t epoch = helix_time();
    time_t v = epoch == 0 ? (time_t)-1 : (time_t)epoch;   /* the kernel returns 0 for "no clock" */
    if (t != NULL) *t = v;
    return v;
}

static long floor_div(long a, long b) {
    long q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
    return q;
}

/* Civil-from-days (H. Hinnant): converts days since 1970-01-01 to year/month/day, valid for
 * the whole proleptic Gregorian calendar. */
struct tm *gmtime(const time_t *t) {
    static struct tm out;
    long secs = (long)*t;
    long days = floor_div(secs, 86400);
    long rem = secs - days * 86400;

    out.tm_hour = (int)(rem / 3600);
    out.tm_min = (int)((rem % 3600) / 60);
    out.tm_sec = (int)(rem % 60);
    long wday = (days + 4) % 7;                 /* 1970-01-01 was a Thursday */
    out.tm_wday = (int)(wday < 0 ? wday + 7 : wday);

    long z = days + 719468;
    long era = floor_div(z, 146097);
    long doe = z - era * 146097;                                         /* [0, 146096] */
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;    /* [0, 399] */
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);                  /* March-based */
    long mp = (5 * doy + 2) / 153;
    long d = doy - (153 * mp + 2) / 5 + 1;
    long m = mp < 10 ? mp + 3 : mp - 9;
    long y = yoe + era * 400 + (m <= 2);

    static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    out.tm_mday = (int)d;
    out.tm_mon = (int)m - 1;
    out.tm_year = (int)(y - 1900);
    out.tm_yday = before[m - 1] + (int)d - 1 + (leap && m > 2);
    out.tm_isdst = 0;
    return &out;
}

/* Days since 1970-01-01 for a civil date (H. Hinnant); month is 1..12. */
static long days_from_civil(long y, long m, long d) {
    y -= m <= 2;
    long era = floor_div(y, 400);
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

time_t mktime(struct tm *tm) {
    /* Fold whole years out of the month so the date maths sees month 0..11. */
    long month = tm->tm_mon;
    long year = (long)tm->tm_year + 1900 + floor_div(month, 12);
    month -= floor_div(month, 12) * 12;
    long days = days_from_civil(year, month + 1, 1) + (tm->tm_mday - 1);
    time_t t = (time_t)(days * 86400L + (long)tm->tm_hour * 3600L + (long)tm->tm_min * 60L + tm->tm_sec);
    *tm = *gmtime(&t);
    return t;
}
