/* xferchild.c: /bin/xferchild — the child half of /bin/xfertest (handle transfer, docs/41).
 *
 * Started with one inherited channel handle (HELIX_INHERITED_HANDLE, "A"). It receives messages
 * that may carry a capability and acts on what the word says:
 *   1  the handle is a channel with READ|WRITE: send 0x5EED on it (the parent reads it)
 *   2  the handle is a channel with READ only: a send on it must be refused; tell the parent
 *   3  (received with the plain receive call) the capability must have been dropped
 *   4  the handle is a shared-memory region: map it, check what the parent wrote, write a reply
 *   99 quit
 * Every reply goes back on A as one word. Exit status 0 only if every step went as expected. */
#include <stdio.h>

#include "libhelix.h"

int main(void)
{
    handle_t a = HELIX_INHERITED_HANDLE;
    int failed = 0;
    for (;;) {
        uint64_t word = 0;
        uint32_t h = 0;
        if (helix_channel_recv_handle(a, &word, 4000, &h) != 0) { printf("xferchild: recv failed\n"); return 2; }
        if (word == 99) return failed;
        if (word == 1) {
            if (h == 0 || helix_channel_send(h, 0x5EED, 2000) != 0) { printf("xferchild: step 1 failed\n"); failed = 1; }
        } else if (word == 2) {
            uint64_t reply = (h != 0 && helix_channel_send(h, 0x1, 10) == -1) ? 0xAA : 0xEE;
            if (reply != 0xAA) failed = 1;
            if (helix_channel_send(a, reply, 2000) != 0) return 3;
            /* The next message is received with the plain call: its capability must be dropped. */
            uint64_t plain = 0;
            if (helix_channel_recv(a, &plain, 4000) != 0) return 4;
            if (helix_channel_send(a, plain == 3 ? 0xBB : 0xEE, 2000) != 0) return 5;
            if (plain != 3) failed = 1;
        } else if (word == 4) {
            volatile uint64_t *m = (volatile uint64_t *)HELIX_DEVICE_WINDOW_BASE;
            uint64_t reply = 0xEE;
            if (h != 0 && helix_device_map(h, (void *)m, 1, 1) == 0 && m[0] == 0xFEEDFACE12345678ULL) {
                m[1] = 0xC0DE;
                reply = 0xCC;
            }
            if (reply != 0xCC) failed = 1;
            if (helix_channel_send(a, reply, 2000) != 0) return 6;
        }
    }
}
