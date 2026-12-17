/* sqrt.c — sqrt on the hardware square-root instruction.
 *
 * openlibm's own e_sqrt.c computes the root bit by bit in integer arithmetic. It is correct but
 * slow, and x86-64 SSE2 has sqrtsd, which IEEE 754 requires to be correctly rounded. openlibm's
 * internals call __ieee754_sqrt, which math_private.h defines as sqrt, so this one function
 * serves both. e_sqrt.c is therefore not part of the vendored set. */
#include <openlibm_math.h>

double sqrt(double x)
{
    double r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}
