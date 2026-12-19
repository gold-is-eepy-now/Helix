/* thread.c — kernel threads, a round-robin scheduler, and blocking waits with deadlines.
 *
 * The running thread owns a `thread_context_t`: every general-purpose
 * register plus rsp, rip and rflags. `thread_yield` saves the callee-saved
 * registers and the resume point of its caller into the current context,
 * then switches; the timer preemption path (`thread_tick`) rebuilds the
 * interrupted thread's whole context from the interrupt frame and switches
 * with the load-only entry point, since the ISR already owns the save side.
 *
 * Only READY threads are ever switched to. A thread that is WAITING (parked in
 * IPC) or DONE stays in the run list but is skipped, so a yield cannot resume a
 * thread into the middle of a rendezvous it has not finished.
 *
 * Timed waits: a waiting thread may carry a deadline in ticks. Each timer tick
 * (`thread_tick`) wakes the waiters whose deadline has passed and marks them
 * timed out. When nothing else is READY, a waiting thread idles with `sti; hlt`
 * so the timer can wake it.
 */
#include "thread.h"
#include "klog.h"
#include "usermode.h"
#include "gdt.h"

#include <stddef.h>
#include <stdint.h>

#include "channel.h"
#include "heap.h"
#include "idt.h"
#include "kernel_stack.h"
#include "pmm.h"
#include "panic.h"
#include "vmm.h"

#define THREAD_STACK_BYTES (2u * 4096u)
#define THREAD_QUANTUM_TICKS 2u


/* RFLAGS value for a freshly created thread: interrupts enabled (bit 1 is
 * the architecturally fixed "always 1"). */
#define THREAD_INITIAL_RFLAGS 0x202ULL
#define RFLAGS_IF (1ULL << 9)

/* Switches must not be preempted. The timer ISR runs thread_tick, which reads
 * g_current as "the thread being interrupted". thread_yield and friends move
 * g_current *before* the register state is saved, so a timer tick in that gap
 * would save the outgoing thread's state into the incoming thread's context
 * (and leave the outgoing one with a stale rip). The result is a thread that
 * later resumes at address 0. Clearing IF for the duration of a switch closes
 * the window; the caller restores its own IF afterwards. */
static uint64_t irq_save_disable(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void irq_restore(uint64_t flags) {
    if (flags & RFLAGS_IF) {
        __asm__ volatile("sti" : : : "memory");
    }
}

struct thread {
    uint64_t id;
    thread_state_t state;
    thread_context_t ctx;
    struct thread *next;
    uint64_t ticks;
    uint64_t wake_at;   /* deadline in ticks for a timed wait; THREAD_NO_DEADLINE otherwise */
    bool timed_out;     /* set by thread_tick when wake_at passed */
    arch_fpu_state_t fpu_state; /* x87/SSE image; FXSAVE requires 16-byte alignment */
    void *user_data;    /* a ring-3 process thread keeps its process here */
};

/* Implemented in thread_switch.S. */
void thread_switch_to(thread_context_t *out_ctx, thread_context_t *in_ctx);
void thread_switch_load(thread_context_t *in_ctx);
void thread_save_current(thread_context_t *out_ctx);

static thread_t *g_run_queue;
static thread_t *g_current;
static uint64_t g_next_thread_id;
static uintptr_t g_bump_vaddr;
static uint64_t g_now;      /* ticks since boot; advanced by thread_tick */
static uint64_t g_preempts; /* timer-driven switches since boot (for tests) */
/* The kernel's code selector, read from CS in thread_init. Limine loads its own GDT and the
 * kernel keeps its selectors (gdt.c only appends), so the 64-bit code selector is Limine's 0x28,
 * not a number we can hard-code. thread_tick compares the interrupted CS against this to tell a
 * kernel thread from ring-3 code. (It used to compare against 0x08, which never matched, so
 * kernel threads were never preempted.) */
static uint16_t g_kernel_cs;
static thread_switch_hook_t g_switch_hook;

/* The next READY thread after `cur` in round-robin order, or NULL if none is READY.
 * Scanning forward from `cur` gives every READY thread a turn in list order. */
static thread_t *rr_next_ready(thread_t *cur) {
    for (thread_t *t = cur->next; t != NULL; t = t->next) {
        if (t->state == THREAD_READY) return t;
    }
    for (thread_t *t = g_run_queue; t != NULL && t != cur; t = t->next) {
        if (t->state == THREAD_READY) return t;
    }
    return NULL;
}

/* Park the calling thread until someone makes it READY (a wake or a timeout).
 * Runs with interrupts off on entry. Interrupts are on only while idling. */
static void wait_for_wakeup(thread_t *cur) {
    for (;;) {
        if (cur->state == THREAD_READY) {
            /* Woken before we even left the CPU (a timeout that fired during the
             * idle loop, or a wake from another thread). Keep running. */
            cur->state = THREAD_RUNNING;
            return;
        }
        /* A process's address space, kernel stack and per-process tables are swapped by the
         * switch hook, so a blocked process lets any other READY thread run. */
        thread_t *next = rr_next_ready(cur);
        if (next != NULL) {
            klog_event(KLOG_SCHED, "block %llu -> %llu", (unsigned long long)cur->id,
                       (unsigned long long)next->id);
            next->state = THREAD_RUNNING;
            g_current = next;
            if (g_switch_hook != NULL) g_switch_hook(cur, next);
            /* Save the blocked thread's live user or kernel FPU state only after
             * the process hook has finished changing address spaces and tables. */
            arch_fpu_switch(&cur->fpu_state, &next->fpu_state);
            /* Park here; the thread that switches back to us marks us RUNNING. */
            thread_switch_to(&cur->ctx, &next->ctx);
            return;
        }
        /* Nothing is runnable: sleep until the next interrupt. A timer tick may wake
         * a timed waiter, and the loop then switches to it. */
        __asm__ volatile("sti; hlt; cli" : : : "memory");
    }
}

void thread_init(void) {
    __asm__ volatile("movw %%cs, %0" : "=r"(g_kernel_cs));
    g_next_thread_id = 1;
    g_bump_vaddr = (uintptr_t)KERNEL_STACK_TOP;
    g_now = 0;

    thread_t *boot = kzalloc(sizeof(thread_t));
    if (boot == NULL) return;
    boot->id = 0;
    boot->state = THREAD_RUNNING;
    boot->ticks = 0;
    boot->next = NULL;
    boot->wake_at = THREAD_NO_DEADLINE;
    boot->timed_out = false;
    arch_fpu_state_init(&boot->fpu_state);
    g_run_queue = boot;
    g_current = boot;
    /* Only rip/rsp/rflags matter until the boot thread first yields, and
     * thread_switch_to overwrites all three then. */
    boot->ctx.rflags = THREAD_INITIAL_RFLAGS;

    /* M8: the demo pair shares one rendezvous channel. The receiver is
     * queued first and parks; the sender is queued ahead of it, so the first
     * context switch lands on the sender, which delivers to the parked
     * receiver. */
    channel_init();
    thread_create(thread_receiver_main);
    thread_create(thread_sender_main);
}

thread_t *thread_create(void (*entry)(void)) {
    return thread_create_sized(entry, THREAD_STACK_BYTES);
}

thread_t *thread_create_sized(void (*entry)(void), uint32_t stack_bytes) {
    uint32_t stack = (stack_bytes + PAGE_SIZE - 1u) / PAGE_SIZE * PAGE_SIZE;
    if (stack < THREAD_STACK_BYTES) stack = THREAD_STACK_BYTES;
    thread_t *t = kzalloc(sizeof(thread_t));
    if (t == NULL) return NULL;
    t->id = g_next_thread_id++;
    t->state = THREAD_READY;
    t->ticks = 0;
    t->wake_at = THREAD_NO_DEADLINE;
    t->timed_out = false;
    arch_fpu_state_init(&t->fpu_state);
    t->next = g_run_queue;
    g_run_queue = t;

    uintptr_t vaddr = (uintptr_t)g_bump_vaddr;
    for (uintptr_t a = vaddr; a < (uintptr_t)(vaddr + stack); a += PAGE_SIZE) {
        uint64_t f = pmm_alloc_frame();
        if (f == 0) {
            g_run_queue = t->next; /* unlink; thread never ran */
            return NULL;
        }
        if (!vmm_map((uint64_t)a, f, VMM_PRESENT | VMM_WRITE)) {
            pmm_free_frame(f);
            g_run_queue = t->next; /* unlink; thread never ran */
            return NULL;
        }
    }
    g_bump_vaddr += stack;
    /* A new thread has no saved state; its resume point is simply `entry`
     * running on the fresh stack (16-byte aligned, per the SysV ABI). */
    t->ctx.rip = (uint64_t)(uintptr_t)entry;
    /* The first resume `ret`s into entry with rsp = this value. The SysV ABI wants
     * rsp == 8 (mod 16) at a function's first instruction, so leave 8 bytes, not 16. */
    t->ctx.rsp = vaddr + stack - 8u;
    t->ctx.rflags = THREAD_INITIAL_RFLAGS;
    t->ctx.cs = g_kernel_cs;  /* informational: resume is ret-based, CS is never reloaded */
    t->ctx.ss = 0x10;  /* kernel data selector */
    klog_event(KLOG_SCHED, "thread %llu created", (unsigned long long)t->id);
    return t;
}

void thread_yield(void) {
    thread_t *cur = g_current;
    if (cur == NULL) return;
    uint64_t irq = irq_save_disable();
    thread_t *next = rr_next_ready(cur);
    if (next == NULL) {
        irq_restore(irq);
        return;
    }
    cur->state = THREAD_READY;
    next->state = THREAD_RUNNING;
    g_current = next; /* the switch never returns here; record who now runs */
    if (g_switch_hook != NULL) g_switch_hook(cur, next);
    arch_fpu_switch(&cur->fpu_state, &next->fpu_state);
    /* Saves cur's callee-saved registers and this call's resume rip/rsp/
     * rflags into cur->ctx, then loads next's context and jumps into it.
     * When this thread is scheduled again, control returns here and the
     * restore below runs with this thread's own saved IF bit. */
    thread_switch_to(&cur->ctx, &next->ctx);
    irq_restore(irq);
}

void thread_tick(void) {
    g_now++;

    /* Wake every timed waiter whose deadline has passed. This runs in interrupt
     * context, so it only changes states. The woken thread runs on a later switch. */
    for (thread_t *t = g_run_queue; t != NULL; t = t->next) {
        if (t->state == THREAD_WAITING && t->wake_at <= g_now) {
            t->timed_out = true;
            t->wake_at = THREAD_NO_DEADLINE;
            t->state = THREAD_READY;
        }
    }

    thread_t *cur = thread_current();
    if (cur == NULL || cur->state != THREAD_RUNNING) return;
    cur->ticks++;
    if (cur->ticks < THREAD_QUANTUM_TICKS) return;
    /* Two cases must not switch threads: the interrupt came from ring 3 (the
     * user code has no kernel context to save), or a process is active (its
     * address space and kernel stack are global state; switching away and
     * back in the middle of a process corrupts them). Keep the quantum, retry
     * on the next tick. */
    if (g_interrupt_frame[18] != g_kernel_cs || usermode_is_active()) return;

    thread_t *next = rr_next_ready(cur);
    if (next == NULL) return;

    /* The timer ISR interrupted `cur`; rebuild its context from the frame so
     * the switch resumes it exactly where it was interrupted. */
    const uint64_t *frame = g_interrupt_frame;
    thread_context_t *ctx = &cur->ctx;
    ctx->r15 = frame[0];
    ctx->r14 = frame[1];
    ctx->r13 = frame[2];
    ctx->r12 = frame[3];
    ctx->r11 = frame[4];
    ctx->r10 = frame[5];
    ctx->r9 = frame[6];
    ctx->r8 = frame[7];
    ctx->rbp = frame[8];
    ctx->rdi = frame[9];
    ctx->rsi = frame[10];
    ctx->rdx = frame[11];
    ctx->rcx = frame[12];
    ctx->rbx = frame[13];
    ctx->rax = frame[14];
    /* frame layout: r15@0 … rax@14, vector@15, err@16, rip@17, cs@18,
     * rflags@19, interrupted rsp@20. cs/ss stay constant in kernel mode, so
     * rip/rflags/rsp are all a resume needs. */
    ctx->rip = frame[17];
    ctx->rflags = frame[19];
    ctx->rsp = frame[20];
    ctx->cs = frame[18];  /* saved CS from interrupt frame */
    ctx->ss = frame[18];  /* SS stays same as CS in kernel mode for now */

    g_preempts++;
    /* Not logged: a preemption is a 100 Hz event and would flush the 512-slot event ring in
     * five seconds. thread_preempt_count() keeps the number instead. */
    cur->state = THREAD_READY;
    next->state = THREAD_RUNNING;
    g_current = next;
    if (g_switch_hook != NULL) g_switch_hook(cur, next);
    /* The interrupt frame saved the integer context above. Preserve the
     * interrupted thread's FPU image too before restoring the new thread. */
    arch_fpu_switch(&cur->fpu_state, &next->fpu_state);
    /* Load-only: the ISR saved cur's integer context above, so just resume next. */
    thread_switch_load(&next->ctx);
}

bool thread_block_until(uint64_t deadline) {
    thread_t *cur = thread_current();
    if (cur == NULL) return false;
    uint64_t irq = irq_save_disable();
    if (deadline <= g_now) {
        /* Already due: the caller gets its timeout without parking. */
        irq_restore(irq);
        return false;
    }
    cur->state = THREAD_WAITING;
    cur->wake_at = deadline;
    cur->timed_out = false;
    wait_for_wakeup(cur);
    cur->wake_at = THREAD_NO_DEADLINE;
    bool woken = !cur->timed_out;
    cur->timed_out = false;
    irq_restore(irq);
    return woken;
}

void thread_wake(thread_t *thread) {
    if (thread != NULL && thread->state == THREAD_WAITING) {
        thread->state = THREAD_READY;
    }
}

bool thread_is_waiting(const thread_t *thread) {
    return thread != NULL && thread->state == THREAD_WAITING;
}

uint64_t thread_deadline_after_ms(uint32_t ms) {
    uint64_t ticks = ((uint64_t)ms + THREAD_TICK_MS - 1) / THREAD_TICK_MS;
    return g_now + ticks;
}

uint64_t thread_now(void) {
    return g_now;
}

void thread_sleep_ms(uint32_t ms) {
    (void)thread_block_until(thread_deadline_after_ms(ms));
}

uint64_t thread_critical_enter(void) {
    return irq_save_disable();
}

void thread_critical_exit(uint64_t saved) {
    irq_restore(saved);
}

void thread_set_state(thread_t *thread, thread_state_t state) {
    if (thread != NULL) thread->state = state;
}

void thread_finish_current(void) {
    thread_t *cur = thread_current();
    if (cur == NULL) return;
    uint64_t irq = irq_save_disable();
    cur->state = THREAD_DONE;
    klog_event(KLOG_SCHED, "thread %llu finished", (unsigned long long)cur->id);
    /* A DONE thread is never made READY, so this never returns to the caller. */
    wait_for_wakeup(cur);
    irq_restore(irq);
}

void thread_exit_current(void) {
    thread_t *cur = thread_current();
    if (cur == NULL) return;
    thread_t **pp = &g_run_queue;
    while (*pp != NULL && *pp != cur) {
        pp = &(*pp)->next;
    }
    if (*pp != NULL) {
        *pp = cur->next;
        cur->next = NULL;
    }
    klog_event(KLOG_SCHED, "thread %llu exited", (unsigned long long)cur->id);
    kfree(cur);
    g_current = g_run_queue;
}

void thread_sender_main(void) {
    channel_send(channel_default(), 0x2a);
    for (;;) {
        thread_yield();
    }
}

void thread_receiver_main(void) {
    uint64_t value = 0;
    bool ok = channel_recv(channel_default(), &value);
    kprintf("[thread] receiver got value=%llu ok=%d\n",
            (unsigned long long)value, ok ? 1 : 0);
    for (;;) {
        thread_yield();
    }
}

uint64_t thread_preempt_count(void) {
    return g_preempts;
}

thread_t *thread_current(void) {
    return g_current;
}

void *thread_user_data(const thread_t *thread) {
    return thread != NULL ? thread->user_data : NULL;
}

void thread_set_user_data(thread_t *thread, void *data) {
    if (thread != NULL) thread->user_data = data;
}

void thread_set_switch_hook(thread_switch_hook_t hook) {
    g_switch_hook = hook;
}

void thread_demo_main(void) {
    for (;;) {
        thread_yield();
    }
}
