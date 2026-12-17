/* math.h — the C math library for Helix user programs.
 *
 * The functions are openlibm's (third-party/openlibm, derived from FreeBSD msun and FDLIBM, with
 * sqrt on the hardware instruction in userspace/libm/sqrt.c). Only the double-precision set is
 * built: no float (sinf...), long double or complex functions. A program must link libm.a, which
 * the Makefile does for the names in USER_MATH_BINS. */
#ifndef HELIX_MATH_H
#define HELIX_MATH_H
#include <openlibm_math.h>
#endif
