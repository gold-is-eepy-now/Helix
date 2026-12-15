/* setjmp.h — non-local jumps. Saves the callee-saved registers, the stack pointer and the
 * return address (x86-64 System V). It does not save floating-point state or a signal mask:
 * ring-3 code has neither. As in C, a local variable changed after setjmp and not volatile
 * has an unspecified value after longjmp. */
#ifndef HELIX_LIBC_SETJMP_H
#define HELIX_LIBC_SETJMP_H

/* rbx, rbp, r12, r13, r14, r15, rsp, rip */
typedef unsigned long jmp_buf[8];

/* Returns 0 when called directly, or the value passed to longjmp (never 0) when it returns
 * a second time. */
int setjmp(jmp_buf env) __attribute__((returns_twice));
__attribute__((noreturn)) void longjmp(jmp_buf env, int val);

#endif
