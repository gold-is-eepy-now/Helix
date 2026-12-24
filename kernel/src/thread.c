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
#include "irqlock.h"
#include "kstring.h"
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
    uintptr_t stack_base;  /* lowest address of the kernel stack (mapped, 4 KiB pages) */
    uint32_t stack_bytes;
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
/* While non-zero the timer still counts time and wakes sleepers but does not switch threads.
 * For code that must not change threads half way through setting up state that only the
 * running thread owns (for example, a thread working inside another process's address space). */
static volatile uint32_t g_no_preempt;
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

/* Finished threads are recycled, not leaked. A thread cannot free the stack it is running on, so
 * thread_finish_current only marks it DONE; thread_reap (run by another thread) unlinks DONE
 * threads. A reaped thread keeps its mapped stack in a small pool and is reused by the next
 * thread_create of the same stack size; beyond THREAD_POOL_MAX the stack frames go back to the
 * frame allocator and the struct to the heap. The virtual range of a freed stack is not reused
 * (the bump pointer only moves up; the address space is large). */
#define THREAD_POOL_MAX 16u
static thread_t *g_pool;
static uint32_t g_pool_count;
static uint64_t g_stacks_freed;   /* stacks whose frames were returned (for tests) */

static void stack_free_frames(uintptr_t base, uint32_t bytes) {
    for (uintptr_t a = base; a < base + bytes; a += PAGE_SIZE) {
        uint64_t phys = 0, flags = 0;
        unsigned long f = irqlock_save();
        bool mapped = vmm_get_mapping((uint64_t)a, &phys, &flags);
        if (mapped) vmm_unmap((uint64_t)a);
        irqlock_restore(f);
        if (mapped) pmm_free_frame((uintptr_t)phys);
    }
}

/* Map a fresh stack at the bump pointer, with one unmapped guard page below it. Stacks used to be
 * packed back to back, so a thread that overflowed its stack wrote silently into the top of the
 * stack below (the previous thread's). Now the first page of each reservation is never mapped:
 * an overflow faults at once (a double fault, handled on its own stack: idt.c, gdt.c). The
 * virtual range is never reused, so the guard stays a hole. Returns the base of the mapped
 * stack (the guard is base - PAGE_SIZE), or 0 (everything undone). */
static uintptr_t stack_alloc(uint32_t bytes) {
    unsigned long f = irqlock_save();
    uintptr_t vaddr = g_bump_vaddr + PAGE_SIZE;   /* skip the guard */
    g_bump_vaddr += PAGE_SIZE + bytes;
    irqlock_restore(f);
    for (uintptr_t a = vaddr; a < vaddr + bytes; a += PAGE_SIZE) {
        uint64_t frame = pmm_alloc_frame();
        bool ok = frame != 0;
        if (ok) {
            unsigned long g = irqlock_save();
            ok = vmm_map((uint64_t)a, frame, VMM_PRESENT | VMM_WRITE);
            irqlock_restore(g);
            if (!ok) pmm_free_frame(frame);
        }
        if (!ok) {
            stack_free_frames(vaddr, (uint32_t)(a - vaddr));
            return 0;
        }
    }
    return vaddr;
}

thread_t *thread_create_for(void (*entry)(void), uint32_t stack_bytes, void *user_data) {
    uint32_t stack = (stack_bytes + PAGE_SIZE - 1u) / PAGE_SIZE * PAGE_SIZE;
    if (stack < THREAD_STACK_BYTES) stack = THREAD_STACK_BYTES;
    thread_reap();

    /* Reuse a pooled thread with a stack of the right size, else build one. */
    thread_t *t = NULL;
    unsigned long f = irqlock_save();
    for (thread_t **pp = &g_pool; *pp != NULL; pp = &(*pp)->next) {
        if ((*pp)->stack_bytes == stack) {
            t = *pp;
            *pp = t->next;
            g_pool_count--;
            break;
        }
    }
    irqlock_restore(f);
    uintptr_t vaddr;
    if (t != NULL) {
        vaddr = t->stack_base;
        memset(t, 0, sizeof(*t));
    } else {
        t = kzalloc(sizeof(thread_t));
        if (t == NULL) return NULL;
        vaddr = stack_alloc(stack);
        if (vaddr == 0) {
            kfree(t);
            return NULL;
        }
    }
    t->stack_base = vaddr;
    t->stack_bytes = stack;
    t->state = THREAD_READY;
    t->wake_at = THREAD_NO_DEADLINE;
    t->user_data = user_data;   /* set before the thread is visible to the scheduler */
    arch_fpu_state_init(&t->fpu_state);
    /* A new thread has no saved state; its resume point is simply `entry`
     * running on the fresh stack (16-byte aligned, per the SysV ABI). */
    t->ctx.rip = (uint64_t)(uintptr_t)entry;
    /* The first resume `ret`s into entry with rsp = this value. The SysV ABI wants
     * rsp == 8 (mod 16) at a function's first instruction, so leave 8 bytes, not 16. */
    t->ctx.rsp = vaddr + stack - 8u;
    t->ctx.rflags = THREAD_INITIAL_RFLAGS;
    t->ctx.cs = g_kernel_cs;  /* informational: resume is ret-based, CS is never reloaded */
    t->ctx.ss = 0x10;  /* kernel data selector */

    /* Publish last, with interrupts masked: the timer walks this list. */
    f = irqlock_save();
    t->id = g_next_thread_id++;
    t->next = g_run_queue;
    g_run_queue = t;
    irqlock_restore(f);
    klog_event(KLOG_SCHED, "thread %llu created", (unsigned long long)t->id);
    return t;
}

thread_t *thread_create_sized(void (*entry)(void), uint32_t stack_bytes) {
    return thread_create_for(entry, stack_bytes, NULL);
}

/* Unlink one finished thread that is not running and recycle it. Returns false if none. */
static bool reap_one(void) {
    thread_t *dead = NULL;
    bool found = false;
    unsigned long f = irqlock_save();
    for (thread_t **pp = &g_run_queue; *pp != NULL; pp = &(*pp)->next) {
        thread_t *t = *pp;
        /* DONE and not current: it has already switched away (it parks with interrupts masked), so
         * nothing runs on its stack and the scheduler no longer reads it. The boot thread (id 0)
         * is never reaped. */
        if (t->state == THREAD_DONE && t != g_current && t->id != 0) {
            *pp = t->next;
            t->next = NULL;
            dead = t;
            found = true;
            break;
        }
    }
    if (dead != NULL && g_pool_count < THREAD_POOL_MAX) {
        dead->next = g_pool;
        g_pool = dead;
        g_pool_count++;
        dead = NULL;
    }
    irqlock_restore(f);
    if (dead != NULL) {
        stack_free_frames(dead->stack_base, dead->stack_bytes);
        g_stacks_freed++;
        kfree(dead);
    }
    return found;
}

void thread_reap(void) {
    while (reap_one()) { }
}

uint32_t thread_pool_count(void) { return g_pool_count; }
uint64_t thread_stacks_freed(void) { return g_stacks_freed; }
uintptr_t thread_stack_base(const thread_t *t) { return t != NULL ? t->stack_base : 0; }
uintptr_t thread_stack_highwater(void) { return g_bump_vaddr; }

uint32_t thread_count(void) {
    uint32_t n = 0;
    unsigned long f = irqlock_save();
    for (thread_t *t = g_run_queue; t != NULL; t = t->next) n++;
    irqlock_restore(f);
    return n;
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
    /* Not every tick may switch. Ring 3 is handled first below (switch from inside the handler).
     * For ring 0, a thread with a process active is left alone: kernel code running for a process
     * holds its address space and tables in globals. Keep the quantum, retry on the next tick. */
    if (g_no_preempt != 0) return;
    if (g_interrupt_frame[18] != g_kernel_cs) {
        /* Interrupted ring 3. Unlike the kernel case below there is nothing to rebuild: the
         * CPU already pushed the user context on this thread's kernel stack, and this handler
         * is an ordinary kernel call chain on that stack. So switch the ordinary way
         * (thread_yield saves this chain and resumes another thread); when this thread is
         * scheduled again, thread_tick returns, the handler's iretq runs and the process
         * continues. Only a thread with a process record is switched: proc_switch needs it to
         * save the address space and tables. (The EOI went out before thread_tick.) */
        if (thread_user_data(cur) == NULL) return;
        if (rr_next_ready(cur) == NULL) return;
        g_preempts++;
        thread_yield();
        return;
    }
    if (usermode_is_active()) return;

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
    /* A thread cannot free the stack it is running on or unlink itself from a queue the timer is
     * walking. It is marked DONE and parked for good; thread_reap recycles it from another thread.
     * (This used to unlink and kfree the running thread and return on a freed thread's stack.) */
    thread_finish_current();
    for (;;) thread_yield();   /* not reached: a DONE thread is never scheduled */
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

void thread_preempt_disable(void) { g_no_preempt++; }
void thread_preempt_enable(void) { if (g_no_preempt != 0) g_no_preempt--; }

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
