/* blksvc.c: /bin/blksvc — a block-device service that runs in ring 3.
 *
 * It owns a small disk (SECTORS x 512 bytes) in ITS OWN address space; no other process can read
 * or write that memory. Clients reach it only through the channel handle it inherited, so what a
 * client can do is exactly what the protocol allows. This is the service shape a user-space driver
 * will use. It is NOT a hardware driver: the "disk" is plain memory, because ring 3 cannot yet map
 * device registers, do DMA or take interrupts.
 *
 * Protocol (a channel carries one 64-bit word per message, so a sector is 64 words):
 *   client -> request word: op << 60 | lba        op 1 = read, 2 = write, 3 = quit
 *   service -> status word: 0 accepted, 1 refused (bad op or lba out of range)
 *   read : service then sends 64 words of data
 *   write: client then sends 64 words, and the service replies 0 when they are stored
 * Everything is ping-pong, so the two sides never both try to send at once. */
#include <stdio.h>

#include "libhelix.h"

#define SECTORS      16
#define WORDS        64          /* 512 bytes / 8 */
#define TIMEOUT_MS   3000

static uint64_t g_disk[SECTORS][WORDS];

int main(void)
{
    handle_t ch = HELIX_INHERITED_HANDLE;
    for (;;) {
        uint64_t req = 0;
        if (helix_channel_recv(ch, &req, TIMEOUT_MS) != 0) return 2;   /* client vanished */
        uint64_t op = req >> 60, lba = req & 0xFFFFFFFFu;

        if (op == 3) {
            helix_channel_send(ch, 0, TIMEOUT_MS);
            return 0;
        }
        if ((op != 1 && op != 2) || lba >= SECTORS) {
            if (helix_channel_send(ch, 1, TIMEOUT_MS) != 0) return 3;
            continue;
        }
        if (helix_channel_send(ch, 0, TIMEOUT_MS) != 0) return 3;
        if (op == 1) {
            for (int i = 0; i < WORDS; i++)
                if (helix_channel_send(ch, g_disk[lba][i], TIMEOUT_MS) != 0) return 3;
        } else {
            for (int i = 0; i < WORDS; i++)
                if (helix_channel_recv(ch, &g_disk[lba][i], TIMEOUT_MS) != 0) return 3;
            if (helix_channel_send(ch, 0, TIMEOUT_MS) != 0) return 3;
        }
    }
}
