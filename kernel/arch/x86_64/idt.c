/* idt.c — the Interrupt Descriptor Table.
 *
 * The IDT maps each of the 256 interrupt vectors to a handler. We point them
 * all at a default stub first, then install the 32 CPU exception stubs and
 * the 16 hardware IRQ stubs. Exceptions print a readable report and halt;
 * IRQs are dispatched by number and acknowledged.
 */
#include "idt.h"
#include "klog.h"

#include <stddef.h>
#include <stdint.h>

#include "console.h"
#include "io.h"
#include "panic.h"
#include "usermode.h"
#include "irq.h"
#include "pic.h"
#include "pit.h"
#include "thread.h"

typedef struct {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed)) idt_entry_t;

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) idt_ptr_t;

static idt_entry_t g_idt[256];
static idt_ptr_t g_idt_ptr;
static bool g_page_fault_armed;
static bool g_page_fault_caught;
static uint64_t g_expected_fault_address;
static uint64_t g_fault_recovery_rip;
static uint64_t g_expected_fault_error;
uint64_t *g_interrupt_frame;

/* Provided by isr.S. */
extern void (*const interrupt_stubs[])(void);
extern const uint64_t interrupt_stub_count;
extern void isr_default(void);

/* Provided by syscall_entry.S. */
extern void syscall_interrupt_handler(void);

/* The kernel code selector is whatever the bootloader set up in the GDT.
 * Limine uses 0x28 (not the 0x08 you see in many tutorials), so we read the
 * current CS instead of hardcoding it. */
#define KERNEL_CODE_SELECTOR read_cs()
#define GATE_PRESENT_RING0_INT 0x8Eu /* present, DPL 0, 64-bit interrupt gate */

static void set_gate(uint8_t vector, void (*handler)(void)) {
    uint64_t addr = (uint64_t)handler;
    g_idt[vector].offset_low = (uint16_t)(addr & 0xFFFF);
    g_idt[vector].selector = KERNEL_CODE_SELECTOR;
    g_idt[vector].ist = 0;
    g_idt[vector].type_attr = GATE_PRESENT_RING0_INT;
    g_idt[vector].offset_mid = (uint16_t)((addr >> 16) & 0xFFFF);
    g_idt[vector].offset_high = (uint32_t)((addr >> 32) & 0xFFFFFFFF);
    g_idt[vector].zero = 0;
}

static const char *exception_name(uint64_t vector) {
    switch (vector) {
        case 0:  return "Divide-by-zero";
        case 1:  return "Debug";
        case 2:  return "Non-maskable interrupt";
        case 3:  return "Breakpoint";
        case 4:  return "Overflow";
        case 5:  return "Bound range exceeded";
        case 6:  return "Invalid opcode";
        case 7:  return "Device not available";
        case 8:  return "Double fault";
        case 9:  return "Coprocessor segment overrun";
        case 10: return "Invalid TSS";
        case 11: return "Segment not present";
        case 12: return "Stack-segment fault";
        case 13: return "General protection fault";
        case 14: return "Page fault";
        case 16: return "x87 floating-point";
        case 17: return "Alignment check";
        case 18: return "Machine check";
        case 19: return "SIMD floating-point";
        case 20: return "Virtualization";
        case 21: return "Control protection";
        default: return "Reserved/unknown";
    }
}

void idt_init(void) {
    for (int i = 0; i < 256; i++) {
        set_gate((uint8_t)i, isr_default);
    }
    for (uint64_t i = 0; i < interrupt_stub_count && i < 256; i++) {
        set_gate((uint8_t)i, interrupt_stubs[i]);
    }
    /* Install syscall gate at vector 0x80 (software interrupt).
     * User code invokes the kernel via `int $0x80`. Vector 0x80 avoids
     * conflicts with CPU exceptions (0-31) and PIC IRQs (32-47).
     * This gate is DPL 3 so ring-3 code can use it. The handler runs at
     * ring 0. In 64-bit mode, int pushes the frame onto the current stack
     * (user stack if in ring 3). The kernel handler must read the frame
     * from the stack and process the syscall.
     */
    g_idt[8].ist = 1;   /* double fault runs on IST1 (gdt.c): the faulting stack may be unusable */
    set_gate(0x80, syscall_interrupt_handler);
    g_idt[0x80].type_attr = 0xEFu;  /* present, DPL 3, 64-bit interrupt gate */
    g_idt_ptr.limit = (uint16_t)(sizeof(g_idt) - 1);
    g_idt_ptr.base = (uint64_t)&g_idt;
    __asm__ volatile("lidt %0" : : "m"(g_idt_ptr) : "memory");
}

bool idt_expect_page_fault(uint64_t address, uint64_t recovery_rip) {
    if (g_page_fault_armed || recovery_rip == 0) return false;
    g_expected_fault_address = address;
    g_fault_recovery_rip = recovery_rip;
    g_expected_fault_error = 0;
    g_page_fault_caught = false;
    g_page_fault_armed = true;
    return true;
}

void idt_clear_page_fault_expectation(void) {
    g_page_fault_armed = false;
    g_expected_fault_address = 0;
    g_fault_recovery_rip = 0;
}

bool idt_expected_page_fault_caught(void) { return g_page_fault_caught; }
uint64_t idt_expected_page_fault_error(void) { return g_expected_fault_error; }

void isr_handler(registers_t *regs) {
    /* The scheduler needs the interrupted thread's context; hand it the frame. */
    g_interrupt_frame = (uint64_t *)regs;
    if (regs->vector < 32) {
        if (regs->vector == 14 && g_page_fault_armed &&
            read_cr2() == g_expected_fault_address) {
            g_page_fault_armed = false;
            g_page_fault_caught = true;
            g_expected_fault_error = regs->error_code;
            regs->rip = g_fault_recovery_rip;
            return;
        }
        /* Ring-3 code did it (RPL 3 in the pushed CS) while a process is running: that is the
         * process's fault, not the kernel's. End the process and carry on. A ring-0 exception, or
         * one with no process running, is a kernel bug and still panics below. */
        if ((regs->cs & 3u) == 3u && usermode_is_active()) {
            usermode_fault(regs->vector, regs->rip, regs->error_code,
                           regs->vector == 14 ? read_cr2() : 0);
        }
        klog_event(KLOG_EXC, "exception %llu rip=%p cs=%p err=%p cr2=%p",
                   (unsigned long long)regs->vector, (uintptr_t)regs->rip,
                   (uintptr_t)regs->cs, (uintptr_t)regs->error_code,
                   (uintptr_t)(regs->vector == 14 ? read_cr2() : 0));
        klog_dump();   /* the recent history, so a crash shows what led to it */
        console_set_fg(CONSOLE_BRIGHT_RED);
        kprintf("\n*** CPU EXCEPTION %llu: %s ***\n",
                (unsigned long long)regs->vector, exception_name(regs->vector));
        console_reset_color();
        kprintf("  error code : %p\n", (uintptr_t)regs->error_code);
        kprintf("  RIP        : %p   CS: %p   RFLAGS: %p\n",
                (uintptr_t)regs->rip, (uintptr_t)regs->cs, (uintptr_t)regs->rflags);
        if (regs->vector == 14) {
            kprintf("  fault addr : %p (from CR2)\n", (uintptr_t)read_cr2());
        }
        panic("unhandled CPU exception");
    }

    if (regs->vector < 48) {
        uint8_t irq = (uint8_t)(regs->vector - 32);
        if (irq == 0) {
            /* Acknowledge the PIC *before* the scheduler runs: if the
             * quantum expired, thread_tick switches away and never returns
             * to this frame, so a later EOI would never happen and the PIC
             * would stop delivering timer interrupts. */
            pic_send_eoi(irq);
            pit_tick();
            thread_tick();
            return;
        }
        /* A ring-3 driver may own this line (irq.h): it counts the interrupt and masks the line
         * until the driver acks. Mask before EOI so a level-triggered line cannot re-enter. */
        (void)irq_object_fire(irq);
        pic_send_eoi(irq);
        return;
    }

    kprintf("interrupt: unexpected vector %llu\n", (unsigned long long)regs->vector);
}
