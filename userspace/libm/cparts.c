/* cparts.c — creal/cimag, which openlibm's k_exp.c references from __ldexp_cexp.
 * Nothing in Helix calls the complex functions; these only satisfy the linker. */
#include <complex.h>
double creal(double complex z) { return __real__ z; }
double cimag(double complex z) { return __imag__ z; }
