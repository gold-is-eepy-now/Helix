/* iotest.c: /bin/iotest — a ring-3 process that holds an I/O-port capability.
 *
 * The kernel shell's `iotest` command starts this twice, with one inherited handle each time:
 *   rw <year> <month>   READ|WRITE on ports 0x70-0x71 (the CMOS index and data ports). The process
 *                       selects RTC register 9 (year) and 8 (month) and reads them back; the
 *                       kernel passes the values it read itself so they can be compared.
 *   ro                  READ only on the same range: reads work, writes must be refused.
 * Port values are not asserted beyond what the kernel passed in. Every line carries the mode. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libhelix.h"

static int g_failed;
static const char *g_mode = "?";

static void check(int ok, const char *label)
{
    printf("  iotest[%s] %s: %s\n", g_mode, label, ok ? "ok" : "FAILED");
    if (!ok) g_failed = 1;
}

int main(int argc, char **argv)
{
    g_mode = argc > 1 ? argv[1] : "?";
    handle_t ports = HELIX_INHERITED_HANDLE;

    if (strcmp(g_mode, "rw") == 0) {
        int64_t want_year = argc > 2 ? (int64_t)strtoul(argv[2], NULL, 0) : -2;
        int64_t want_month = argc > 3 ? (int64_t)strtoul(argv[3], NULL, 0) : -2;
        check(helix_ioport_out(ports, 0, 1, 9) == 0, "select the RTC year register through port 0x70");
        check(helix_ioport_in(ports, 1, 1) == want_year, "port 0x71 reads the year the kernel read itself");
        check(helix_ioport_out(ports, 0, 1, 8) == 0, "select the RTC month register");
        check(helix_ioport_in(ports, 1, 1) == want_month, "port 0x71 reads the month the kernel read itself");
        check(helix_ioport_in(ports, 2, 1) == -1, "a read one port past the range is refused");
        check(helix_ioport_out(ports, 2, 1, 0) == -1, "a write one port past the range is refused");
        check(helix_ioport_in(ports, 0xFFFFFFFFu, 1) == -1, "an offset that would wrap is refused");
        check(helix_ioport_in(ports, 1, 2) == -1, "a 2-byte access at the last port is refused");
        check(helix_ioport_in(ports, 0, 3) == -1, "a size that is not 1, 2 or 4 is refused");
        handle_t ch = helix_channel_create();
        check(helix_ioport_in(ch, 1, 1) == -1, "a handle to a channel is not an I/O-port range");
        check(helix_ioport_in(12345, 1, 1) == -1, "an unknown handle is refused");
    } else if (strcmp(g_mode, "ro") == 0) {
        check(helix_ioport_in(ports, 1, 1) >= 0, "a READ handle may read");
        check(helix_ioport_out(ports, 0, 1, 9) == -1, "a write needs WRITE, which this handle lacks");
    }
    printf("  iotest[%s] %s\n", g_mode, g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
