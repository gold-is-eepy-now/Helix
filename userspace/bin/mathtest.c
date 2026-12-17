/* mathtest.c — ring-3 check of the vendored openlibm against host reference values.
 *
 * The expected values in mathtest_data.h come from the host's libm (see tools/gen-mathtest.py).
 * Correctly-rounded or exactly-specified functions (sqrt, floor, fmod, ...) must match bit for bit;
 * transcendental functions may differ by a few ulp, because two libms need not round the same.
 * The libc has no floating-point printf, so values are printed as raw 64-bit patterns.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mathtest_data.h"

static uint64_t bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

/* Distance in ulps between two finite doubles of the same sign; huge for anything else. */
static uint64_t ulps(double a, double b)
{
    uint64_t x = bits(a), y = bits(b);
    if ((x >> 63) != (y >> 63)) return (a == b) ? 0 : ~0ULL;   /* +0 vs -0 compare equal */
    return x > y ? x - y : y - x;
}

static int same(double got, double want, int exact, uint64_t tol)
{
    if (want != want) return got != got;
    if (got != got) return 0;
    if (exact) return bits(got) == bits(want);
    if (got == want) return 1;                                 /* includes matching infinities */
    return ulps(got, want) <= tol;
}

static double call(const char *fn, double x, double y)
{
#define U(n) if (!strcmp(fn, #n)) return n(x)
#define B(n) if (!strcmp(fn, #n)) return n(x, y)
    U(sqrt); U(floor); U(ceil); U(trunc); U(fabs); U(rint); U(round);
    U(sin); U(cos); U(tan); U(asin); U(acos); U(atan); U(sinh); U(cosh); U(tanh);
    U(asinh); U(acosh); U(atanh); U(exp); U(expm1); U(log); U(log2); U(log10); U(log1p);
    U(cbrt); U(erf); U(erfc); U(exp2);
    B(pow); B(atan2); B(fmod); B(hypot); B(copysign); B(nextafter); B(remainder); B(fmax); B(fmin);
    return 0.0;
}

static int failures;

static void fail(const char *fn, double x, double y, double got, double want)
{
    printf("mathtest FAIL %s x=%016lx y=%016lx got=%016lx want=%016lx\n", fn,
           (unsigned long)bits(x), (unsigned long)bits(y), (unsigned long)bits(got),
           (unsigned long)bits(want));
    failures++;
}

static void check_misc(void)
{
    int e = 0, before = failures; double ip = 0;
    volatile double v = 8.0;                      /* volatile: stop the compiler folding these */
    double m = frexp(v, &e);
    if (m != 0.5 || e != 4) { printf("mathtest FAIL frexp(8)\n"); failures++; }
    if (ldexp(0.75, 4) != 12.0) { printf("mathtest FAIL ldexp\n"); failures++; }
    if (scalbn(1.5, -1) != 0.75) { printf("mathtest FAIL scalbn\n"); failures++; }
    double f = modf(-3.25, &ip);
    if (f != -0.25 || ip != -3.0) { printf("mathtest FAIL modf\n"); failures++; }
    if (ilogb(1024.0) != 10 || logb(0.1875) != -3.0) { printf("mathtest FAIL ilogb/logb\n"); failures++; }

    volatile double zero = 0.0, one = 1.0, neg = -1.0, big = 1000.0;
    if (pow(zero, zero) != 1.0) { printf("mathtest FAIL pow(0,0)\n"); failures++; }
    if (!(log(zero) < 0 && isinf(log(zero)))) { printf("mathtest FAIL log(0)\n"); failures++; }
    if (!isnan(sqrt(neg))) { printf("mathtest FAIL sqrt(-1)\n"); failures++; }
    if (!isinf(exp(big)) || exp(big) < 0) { printf("mathtest FAIL exp(1000)\n"); failures++; }
    if (!isnan(fmod(one, zero))) { printf("mathtest FAIL fmod(1,0)\n"); failures++; }
    if (!isnan(zero / zero)) { printf("mathtest FAIL 0/0\n"); failures++; }
    if (!isinf(one / zero)) { printf("mathtest FAIL 1/0\n"); failures++; }
    if (atan2(zero, -zero) != 3.141592653589793) { printf("mathtest FAIL atan2(0,-0)\n"); failures++; }
    if (!signbit(copysign(1.0, -0.0))) { printf("mathtest FAIL signbit\n"); failures++; }
    printf("mathtest misc: %s\n", failures != before ? "FAILED" : "ok");
}

int main(void)
{
    unsigned n = sizeof(k_cases) / sizeof(k_cases[0]);
    unsigned bad_before = 0;
    const char *last = "";
    for (unsigned i = 0; i < n; i++) {
        double got = call(k_cases[i].fn, k_cases[i].x, k_cases[i].y);
        if (!same(got, k_cases[i].want, k_cases[i].exact, 4))
            fail(k_cases[i].fn, k_cases[i].x, k_cases[i].y, got, k_cases[i].want);
        if (strcmp(last, k_cases[i].fn)) {
            if (last[0]) printf("mathtest %s: %s\n", last, failures == (int)bad_before ? "ok" : "FAILED");
            last = k_cases[i].fn; bad_before = (unsigned)failures;
        }
    }
    if (last[0]) printf("mathtest %s: %s\n", last, failures == (int)bad_before ? "ok" : "FAILED");
    check_misc();
    printf("mathtest: %s (%u cases)\n", failures ? "FAIL" : "PASS", n);
    return failures ? 1 : 0;
}
