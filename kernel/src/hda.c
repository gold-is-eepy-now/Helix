/* hda.c — Intel High Definition Audio controller and PCM output.
 *
 * This first native backend supports one synchronous stereo stream and a
 * direct output pin to DAC route. It uses polled CORB/RIRB responses and
 * stream completion. It owns all DMA storage until the controller is stopped.
 * Register definitions follow Intel's High Definition Audio specification.
 * No codec-specific mixer or unsolicited event handling is provided yet.
 */
#include "audio.h"
#include "kstring.h"
#include "pci.h"
#include "pmm.h"
#include "thread.h"
#include "time.h"
#include "vmm.h"
#include "console.h"
#include "panic.h"

#define HDA_VA 0xFFFFA00005000000ULL
#define HDA_MMIO_PAGES 4u
#define PCI_COMMAND 0x04u
#define PCI_MEMORY 2u
#define PCI_MASTER 4u
#define PTE_PCD (1ULL << 4)
/* Controller registers, followed by the command and response ring registers.
 * The offsets are byte offsets from the HDA MMIO BAR. */
#define GCAP 0x00u
#define GCTL 0x08u
#define STATESTS 0x0eu
#define INTCTL 0x20u
#define CORBL 0x40u
#define CORBU 0x44u
#define CORBWP 0x48u
#define CORBRP 0x4au
#define CORBCTL 0x4cu
#define CORBSIZE 0x4eu
#define RIRBL 0x50u
#define RIRBU 0x54u
#define RIRBWP 0x58u
#define RINTCNT 0x5au
#define RIRBCTL 0x5cu
#define RIRBSTS 0x5du
#define RIRBSIZE 0x5eu
/* Each stream descriptor occupies 32 bytes. Input descriptors precede
 * output descriptors, and the GCAP input count locates the first output. */
#define SD_BASE 0x80u
#define SD_STRIDE 0x20u
#define SD_CTL 0x00u
#define SD_STS 0x03u
#define SD_LPIB 0x04u
#define SD_CBL 0x08u
#define SD_LVI 0x0cu
#define SD_FMT 0x12u
#define SD_BDPL 0x18u
#define SD_BDPU 0x1cu
#define PCM_FMT 0x0011u /* 48 kHz, 16 bits, two channels */
#define MAX_FRAMES 24000u
#define DRAIN_FRAMES 4096u
#define WAIT_MS 200u

/* One 16-byte hardware buffer descriptor. Its address and length describe
 * physically contiguous PCM, and bit zero requests completion status. */
typedef struct {
    uint64_t address;
    uint32_t length;
    uint32_t flags;
} hda_bdl_t;

/* Per-playback controller state. Ring pointers address the direct mapping of
 * the owned control page. Software tracks its last producer/consumer indices. */
typedef struct {
    volatile uint8_t *mmio;
    uintptr_t control_phys;
    volatile uint32_t *corb;
    volatile uint32_t *rirb;
    unsigned corb_count, rirb_count, wp, rp, codec;
} hda_t;

/* Only one caller may program this controller at a time. */
static unsigned char busy;

/* HDA registers have defined access widths. Avoid read-modify-write on
 * adjacent status bytes, which contain write-one-to-clear bits. */
static uint8_t r8(hda_t *h, unsigned r) { return *(volatile uint8_t *)(h->mmio + r); }
static uint16_t r16(hda_t *h, unsigned r) { return *(volatile uint16_t *)(h->mmio + r); }
static uint32_t r32(hda_t *h, unsigned r) { return *(volatile uint32_t *)(h->mmio + r); }
static void w8(hda_t *h, unsigned r, uint8_t v) { *(volatile uint8_t *)(h->mmio + r) = v; }
static void w16(hda_t *h, unsigned r, uint16_t v) { *(volatile uint16_t *)(h->mmio + r) = v; }
static void w32(hda_t *h, unsigned r, uint32_t v) { *(volatile uint32_t *)(h->mmio + r) = v; }

/* Wait for a register transition without indefinitely spinning on absent hardware.
 * The iteration bound also protects systems whose clock is not advancing. */
static bool wait_bits(hda_t *h, unsigned r, uint32_t mask, uint32_t value, bool wide)
{
    uint64_t end = time_uptime_ms() + WAIT_MS;
    for (unsigned i = 0; i < 10000000u; i++) {
        uint32_t v = wide ? r32(h, r) : r16(h, r);
        if ((v & mask) == value) return true;
        if (time_uptime_ms() >= end) break;
        __asm__ volatile("pause");
    }
    return false;
}

/* Send one verb at a time. RIRB entries contain a response followed by the
 * codec address in the high dword. Unsolicited entries are skipped. */
static bool verb(hda_t *h, unsigned node, uint32_t command, uint32_t *response)
{
    h->wp = (h->wp + 1u) % h->corb_count;
    h->corb[h->wp] = (h->codec << 28) | (node << 20) | command;
    __asm__ volatile("" ::: "memory");
    w16(h, CORBWP, (uint16_t)h->wp);
    uint64_t end = time_uptime_ms() + WAIT_MS;
    for (unsigned i = 0; i < 10000000u; i++) {
        unsigned wp = r16(h, RIRBWP) & 0xffu;
        while (h->rp != wp) {
            h->rp = (h->rp + 1u) % h->rirb_count;
            __asm__ volatile("" ::: "memory");
            uint32_t lo = h->rirb[2u * h->rp];
            uint32_t hi = h->rirb[2u * h->rp + 1u];
            /* Acknowledge the response threshold even with controller
             * interrupts masked. Some controllers stop CORB processing
             * until this status is cleared. */
            w8(h, RIRBSTS, 1);
            if ((hi & 0x10u) == 0 && (hi & 0x0fu) == h->codec) {
                if (response) *response = lo;
                return true;
            }
        }
        if (time_uptime_ms() >= end) break;
        __asm__ volatile("pause");
    }
    return false;
}

/* Query a codec parameter on one node. The response is written to the
 * caller's storage. A timeout returns false and leaves the value unspecified. */
static bool param(hda_t *h, unsigned node, unsigned id, uint32_t *value)
{
    return verb(h, node, 0xf0000u | id, value);
}

/* Select the largest supported ring size. Size codes 0, 1 and 2 represent
 * 2, 16 and 256 entries respectively. Each buffer is 128-byte aligned. */
static unsigned ring_size(uint8_t caps, uint8_t *code)
{
    if (caps & 0x40u) { *code = 2; return 256; }
    if (caps & 0x20u) { *code = 1; return 16; }
    if (caps & 0x10u) { *code = 0; return 2; }
    return 0;
}

/* Initialize the controller's command and response rings in the control
 * page. The caller owns that page and must disable DMA before freeing it. */
static bool rings_start(hda_t *h)
{
    uint8_t cs, rs;
    h->corb_count = ring_size(r8(h, CORBSIZE), &cs);
    h->rirb_count = ring_size(r8(h, RIRBSIZE), &rs);
    if (!h->corb_count || !h->rirb_count) return false;
    w8(h, CORBCTL, 0);
    w8(h, RIRBCTL, 0);
    if ((r8(h, CORBCTL) & 2u) || (r8(h, RIRBCTL) & 2u)) return false;
    h->corb = (volatile uint32_t *)(uintptr_t)(h->control_phys + pmm_hhdm_offset());
    h->rirb = h->corb + 256;
    memset((void *)(uintptr_t)h->corb, 0, 4096);
    w8(h, CORBSIZE, cs);
    w8(h, RIRBSIZE, rs);
    w32(h, CORBL, (uint32_t)h->control_phys);
    w32(h, CORBU, (uint32_t)((uint64_t)h->control_phys >> 32));
    w32(h, RIRBL, (uint32_t)(h->control_phys + 1024));
    w32(h, RIRBU, (uint32_t)(((uint64_t)h->control_phys + 1024) >> 32));
    w16(h, CORBWP, 0);
    w16(h, CORBRP, 0x8000);
    if (!wait_bits(h, CORBRP, 0x8000, 0x8000, false)) return false;
    w16(h, CORBRP, 0);
    if (!wait_bits(h, CORBRP, 0x8000, 0, false)) return false;
    w16(h, RIRBWP, 0x8000);
    w16(h, RINTCNT, 1);
    w8(h, RIRBSTS, 5);
    h->wp = 0;
    h->rp = r16(h, RIRBWP) & 0xffu;
    w8(h, RIRBCTL, 3); /* enable response status, with INTCTL masked */
    w8(h, CORBCTL, 2);
    return true;
}

/* Find a supported direct pin-to-DAC route using the codec's own node
 * descriptions. Reject other topologies until routing support is extended. */
static bool route_output(hda_t *h)
{
    uint32_t groups;
    if (!param(h, 0, 4, &groups)) return false;
    unsigned first = (groups >> 16) & 0xffu, count = groups & 0xffu;
    for (unsigned g = first; g < first + count && g < 256; g++) {
        uint32_t type, nodes;
        if (!param(h, g, 5, &type) || (type & 0xffu) != 1) continue;
        if (!verb(h, g, 0x70500, NULL) || !param(h, g, 4, &nodes)) return false;
        unsigned nfirst = (nodes >> 16) & 0xffu, ncount = nodes & 0xffu;
        for (unsigned n = nfirst; n < nfirst + ncount && n < 256; n++) {
            uint32_t caps, pin, len, conn, dac, formats, pcm;
            if (!param(h, n, 9, &caps)) continue;
            if (((caps >> 20) & 15u) != 4) continue;
            if (!param(h, n, 12, &pin) || !(pin & 0x10u)) continue;
            if (!param(h, n, 14, &len) || (len & 0x80u) || (len & 0x7fu) != 1) continue;
            if (!verb(h, n, 0xf0200, &conn)) continue;
            unsigned d = conn & 0x7fu;
            if (d < nfirst || d >= nfirst + ncount) continue;
            if (!param(h, d, 9, &dac) || ((dac >> 20) & 15u) != 0) continue;
            /* Widget format overrides take precedence over function group formats. */
            unsigned fmt_node = (dac & (1u << 4)) ? d : g;
            if (!param(h, fmt_node, 10, &pcm)) continue;
            if (!(pcm & (1u << 6)) ||
                !(pcm & (1u << 17)) || !param(h, fmt_node, 11, &formats) || !(formats & 1u)) continue;
            if (!(dac & 1u)) continue;
            if ((dac & (1u << 10)) && !verb(h, d, 0x70500, NULL)) return false;
            if ((caps & (1u << 10)) && !verb(h, n, 0x70500, NULL)) return false;
            if (dac & 4u) {
                uint32_t amp;
                unsigned amp_node = (dac & (1u << 3)) ? d : g;
                if (!param(h, amp_node, 18, &amp) ||
                    !verb(h, d, 0x30000u | 0xb000u | (amp & 0x7fu), NULL)) return false;
            }
            if (!verb(h, n, 0x70740, NULL) ||
                !verb(h, d, 0x20000u | PCM_FMT, NULL) ||
                !verb(h, d, 0x70610, NULL)) return false;
            kprintf("[hda] codec %u group %u pin %u DAC %u\n", h->codec, g, n, d);
            return true;
        }
    }
    return false;
}

/* Play a bounded buffer. All physical allocations are contiguous and remain
 * pinned until the stream and command engines have stopped. */
bool audio_play_pcm(const int16_t *samples, size_t frames)
{
    if (!samples || !frames || frames > MAX_FRAMES ||
        __atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) return false;
    hda_t h = {0};
    pci_function_t f;
    bool ok = false, mapped = false, pci_enabled = false;
    unsigned pages = 0, sd = 0;
    uintptr_t data_phys = 0;
    uint32_t old_cmd = 0;
    const char *stage = "PCI discovery";
    if (!pci_find_class(4, 3, 0, 0, &f)) goto out;
    stage = "PCI BAR";
    uint32_t bar = pci_config_read32(f.bus, f.device, f.function, 0x10);
    /* The first implementation accepts a page-aligned 32-bit MMIO BAR. */
    if ((bar & 7u) || !(bar & ~15u) || ((bar & ~15u) & 4095u)) goto out;
    stage = "register mapping";
    for (unsigned i = 0; i < HDA_MMIO_PAGES; i++) {
        if (!vmm_map(HDA_VA + i * 4096u, (bar & ~15u) + (uint64_t)i * 4096u,
                     VMM_PRESENT | VMM_WRITE | VMM_NX | PTE_PCD)) {
            for (unsigned j = 0; j < i; j++) vmm_unmap(HDA_VA + j * 4096u);
            goto out;
        }
    }
    mapped = true;
    h.mmio = (volatile uint8_t *)(uintptr_t)HDA_VA;
    /* The upper half of this PCI dword is status with write-one-to-clear
     * bits. Preserve only the command register when changing it. */
    old_cmd = pci_config_read32(f.bus, f.device, f.function, PCI_COMMAND) & 0xffffu;
    pci_config_write32(f.bus, f.device, f.function, PCI_COMMAND, old_cmd | PCI_MEMORY | PCI_MASTER);
    pci_enabled = true;
    stage = "controller reset";
    w32(&h, GCTL, r32(&h, GCTL) & ~1u);
    if (!wait_bits(&h, GCTL, 1, 0, true)) goto out;
    w32(&h, GCTL, r32(&h, GCTL) | 1u);
    if (!wait_bits(&h, GCTL, 1, 1, true)) goto out;
    /* Codec presence is reported after the link has had time to settle. */
    if (!wait_bits(&h, STATESTS, 0x7fffu, 1u, false)) {
        if (!(r16(&h, STATESTS) & 0x7fffu)) goto out;
    }
    stage = "codec detection";
    uint16_t codecs = r16(&h, STATESTS) & 0x7fffu;
    uint16_t cap = r16(&h, GCAP);
    unsigned inputs = (cap >> 8) & 15u, outputs = (cap >> 12) & 15u;
    if (!outputs) goto out;
    stage = "DMA allocation";
    h.control_phys = pmm_alloc_frame();
    if (!h.control_phys) goto out;
    /* Leave a silent tail so the codec can drain its FIFO before the
     * controller reports the final DMA descriptor complete. */
    size_t bytes = (frames + DRAIN_FRAMES) * 4u;
    pages = (unsigned)((bytes + 4095u) / 4096u);
    data_phys = pmm_alloc_frames(pages);
    if (!data_phys) goto out;
    if (!(cap & 1u) && (((uint64_t)h.control_phys >> 32) ||
        (((uint64_t)data_phys + pages * 4096u - 1u) >> 32))) goto out;
    stage = "command rings";
    if (!rings_start(&h)) goto out;
    w32(&h, INTCTL, 0);
    bool routed = false;
    for (h.codec = 0; h.codec < 15; h.codec++) {
        if ((codecs & (1u << h.codec)) && route_output(&h)) { routed = true; break; }
    }
    stage = "codec route";
    if (!routed) goto out;
    stage = "stream reset";
    sd = SD_BASE + inputs * SD_STRIDE;
    w8(&h, sd + SD_CTL, 1);
    if (!wait_bits(&h, sd + SD_CTL, 1, 1, false)) goto out;
    w8(&h, sd + SD_CTL, 0);
    if (!wait_bits(&h, sd + SD_CTL, 1, 0, false)) goto out;
    void *data = (void *)(uintptr_t)(data_phys + pmm_hhdm_offset());
    memset(data, 0, pages * 4096u);
    memcpy(data, samples, frames * 4u);
    hda_bdl_t *bdl = (hda_bdl_t *)(uintptr_t)(h.control_phys + pmm_hhdm_offset() + 2048);
    bdl->address = data_phys;
    bdl->length = (uint32_t)bytes;
    bdl->flags = 1; /* Interrupt on completion also sets BCIS when polled. */
    w32(&h, sd + SD_CBL, (uint32_t)bytes);
    w16(&h, sd + SD_LVI, 0);
    w16(&h, sd + SD_FMT, PCM_FMT);
    uint64_t bdl_phys = h.control_phys + 2048u;
    w32(&h, sd + SD_BDPL, (uint32_t)bdl_phys);
    w32(&h, sd + SD_BDPU, (uint32_t)(bdl_phys >> 32));
    w8(&h, sd + SD_STS, 0x1c);
    w8(&h, sd + 2, 0x10); /* stream tag 1 */
    __asm__ volatile("" ::: "memory");
    w8(&h, sd + SD_CTL, 2);
    stage = "stream completion";
    {
        uint64_t end = time_uptime_ms() + ((frames + DRAIN_FRAMES) * 1000u / 48000u) + WAIT_MS;
        while (time_uptime_ms() < end) {
            uint8_t status = r8(&h, sd + SD_STS);
            if (status & 0x18u) break;
            if (status & 4u) { ok = true; break; }
            thread_sleep_ms(10);
        }
    }
out:
    if (!ok) kprintf("[hda] playback failed at %s\n", stage);
    if (mapped && pci_enabled) {
        if (sd) w8(&h, sd + SD_CTL, 0);
        w8(&h, CORBCTL, 0);
        w8(&h, RIRBCTL, 0);
        w32(&h, GCTL, r32(&h, GCTL) & ~1u);
        /* Disable bus mastering before freeing DMA, including on timeout. */
        pci_config_write32(f.bus, f.device, f.function, PCI_COMMAND, old_cmd & ~PCI_MASTER);
        (void)pci_config_read32(f.bus, f.device, f.function, PCI_COMMAND);
    }
    if (data_phys) pmm_free_frames(data_phys, pages);
    if (h.control_phys) pmm_free_frame(h.control_phys);
    if (mapped) for (unsigned i = 0; i < HDA_MMIO_PAGES; i++) vmm_unmap(HDA_VA + i * 4096u);
    __atomic_clear(&busy, __ATOMIC_RELEASE);
    return ok;
}
