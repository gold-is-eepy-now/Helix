# 32 — libm (vendored openlibm) for ring 3

First step of the CPython port's "math" requirement ([03](03-cpython-requirements.md)).

## What exists

- `third-party/openlibm/` holds the double-precision sources of
  [openlibm](https://github.com/JuliaMath/openlibm) at the commit in `UPSTREAM_COMMIT`
  (BSD/ISC/MIT/public-domain; see its `LICENSE.md`). Its LGPL test suite is not vendored. Float,
  long-double and complex sources, `e_sqrt.c` and a few others are left out.
- `userspace/libm/sqrt.c` supplies `sqrt` with the `sqrtsd` instruction (openlibm's own is
  software); `userspace/libm/cparts.c` supplies `creal`/`cimag`, which `k_exp.c` mentions in a
  function nothing calls.
- `userspace/include/math.h` includes openlibm's header. The libm is built once into
  `libm.a` and linked only into programs named in `USER_MATH_BINS` (currently `mathtest`), so
  other programs do not grow.

## Test

`/bin/mathtest` (`userspace/bin/mathtest.c`) compares 663 cases with values generated from the host's
libm by `tools/gen-mathtest.py` into the checked-in `mathtest_data.h`. `sqrt`, `floor`, `ceil`,
`trunc`, `fabs`, `rint`, `round`, `fmod`, `copysign`, `nextafter`, `remainder`, `fmax`, `fmin` must
match bit for bit; the other functions may differ by up to 4 ulp. It also checks `frexp`, `ldexp`,
`scalbn`, `modf`, `ilogb`, `logb` and special values (`pow(0,0)`, `log(0)`, `sqrt(-1)`, overflow,
`atan2(0,-0)`, signed zero). The shell suite runs it and checks each group's label and the final line.

Writing the generator caught one error of mine: Python's `math.ceil` returns an integer, losing the sign
of `ceil(-0.75)` (`-0.0` in C). The host run of the test found it before QEMU did.

## Not done

- Not linked into CPython or anything else; no CPython build has been attempted yet.
- No float (`sinf`) or `long double` functions, no complex functions, no `tgamma`/`lgamma` check.
- The reference is glibc on the host, so a 4-ulp tolerance measures agreement, not correctness.
- Tested under QEMU/TCG only (no /dev/kvm); not on real hardware. `fenv` rounding-mode control is
  compiled but not tested.
