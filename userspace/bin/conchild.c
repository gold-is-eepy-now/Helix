/* conchild.c: /bin/conchild — the child half of /bin/conctest.
 *
 * Started by helix_spawn with one inherited channel handle. It sleeps first, so the parent (which
 * is already waiting to receive) must block and let this process run, then sends a value,
 * receives one back, and exits 0 only if the value is the one the parent sent. */
#include <stdio.h>
#include <stdlib.h>

#include "libhelix.h"

#define TO_PARENT   0x1234u
#define FROM_PARENT 0x5678u

int main(int argc, char **argv)
{
    /* argv[1], when present, tags the output with which child this is. */
    const char *tag = argc > 1 ? argv[1] : "?";
    handle_t ch = HELIX_INHERITED_HANDLE;
    uint64_t value = 0;

    helix_sleep_ms(50);
    if (helix_channel_send(ch, TO_PARENT, 2000) != 0) {
        printf("conchild %s: send failed\n", tag);
        return 2;
    }
    if (helix_channel_recv(ch, &value, 2000) != 0) {
        printf("conchild %s: recv failed\n", tag);
        return 3;
    }
    printf("conchild %s: got 0x%x from the parent\n", tag, (unsigned)value);
    return value == FROM_PARENT ? 0 : 1;
}
