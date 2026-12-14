/* ctype.h — character classes and case conversion for the ASCII range.
 * Each function takes an int holding an unsigned char value (or EOF). They are real
 * functions, not macros, so an argument with side effects is evaluated once. */
#ifndef HELIX_LIBC_CTYPE_H
#define HELIX_LIBC_CTYPE_H

int isdigit(int c);
int isxdigit(int c);
int isalpha(int c);
int isalnum(int c);
int isupper(int c);
int islower(int c);
int isspace(int c);
int isprint(int c);
int toupper(int c);
int tolower(int c);

#endif
