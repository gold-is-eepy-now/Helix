/* anstest.c: /bin/anstest — prints ANSI escape sequences so the framebuffer console's subset can be
 * checked by eye or by screenshot (docs/02-shell.md, "Console escape sequences"). Test-only. */
#include <stdio.h>
#include "libhelix.h"

int main(void)
{
    printf("ANSI-TEST begin\n");
    printf("plain \x1b[90mgrey-hint\x1b[0m plain-again\n");
    printf("\x1b[31mred-text\x1b[0m \x1b[42mgreen-bg\x1b[0m \x1b[0;90;49mgrey2\x1b[0m\n");
    printf("abcdef\x1b[3D\x1b[K|<-should-read-abc-bar\n");
    printf("fwd:\x1b[4Cmoved-4\n");
    printf("junk:\x1b[?25l\x1b[6n\x1b[1;1HOK-no-junk\n");
    printf("ANSI-TEST end\n");
    return 0;
}
