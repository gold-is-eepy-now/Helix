/* thread.h — kernel threads, a round-robin scheduler, and blocking waits with deadlines. */
#ifndef HELIX_THREAD_H
#define HELIX_THREAD_H

#include <stdbool.h>
#include <stdint.h>

#include "fpu.h"

/* Scheduler state for one kernel thread. The assembly context restores the
 * general-purpose registers, RFLAGS and instruction/stack pointers. The
 * separate FXSAVE image preserves x87/SSE registers across thread changes,
 * including when ring-3 code blocks in a syscall. RSP/RIP/RFLAGS are separate
 * fields because a plain `ret` cannot restore an arbitrary saved stack pointer. */
typedef struct {
    uint64_t rax, rcx, rdx, rsi, rdi;
    uint64_t r8, r9, r10, r11, rbx, rbp;
    uint64_t r12, r13, r14, r15;
    uint64_t rsp;     /* offset 120 */
    uint64_t rip;     /* offset 128 */
    uint64_t rflags;  /* offset 136 */
    uint64_t cs;      /* offset 144 - code segment selector */
    uint64_t ss;      /* offset 152 - data segment selector */
} thread_context_t;

typedef enum {
    THREAD_READY = 0,
    THREAD_RUNNING,
    THREAD_WAITING,
    THREAD_DONE,
} thread_state_t;

struct thread;

typedef struct thread thread_t;

/* Timeouts are in PIT ticks. The PIT runs at 100 Hz, so one tick is 10 ms. */
#define THREAD_TICK_MS 10u

/* A deadline value meaning "wait without a timeout". */
#define THREAD_NO_DEADLINE UINT64_MAX

/* Create a new kernel thread running `entry`. Returns NULL on allocation
 * failure; the caller checks the object manager afterwards. */
thread_t *thread_create(void (*entry)(void));

/* Same, with a kernel stack of `stack_bytes` (rounded up to whole pages). A finished thread's
 * stack is recycled (see thread_reap). Every new thread also receives a clean x87/SSE state image
 * for later scheduler switches. */
thread_t *thread_create_sized(void (*entry)(void), uint32_t stack_bytes);

/* Same, and sets the thread's user-data pointer before the scheduler can see the thread. Use this
 * instead of thread_create + thread_set_user_data: with timer preemption on, the new thread can
 * run in the gap between the two calls. */
thread_t *thread_create_for(void (*entry)(void), uint32_t stack_bytes, void *user_data);

/* Recycle every finished (DONE) thread that is not running: unlink it, keep its stack in a small
 * pool for reuse or return the stack frames to the frame allocator. Called by thread_create; call
 * it directly to reclaim eagerly. Never call it from an interrupt handler. */
void thread_reap(void);

/* Counters for tests: threads in the run queue (including DONE ones not yet reaped), pooled
 * threads, stacks whose frames were freed, and the top of the bump stack region. */
uint32_t thread_count(void);
uint32_t thread_pool_count(void);
uint64_t thread_stacks_freed(void);
uintptr_t thread_stack_highwater(void);
uintptr_t thread_stack_base(const thread_t *t);   /* lowest mapped address; the page below is a guard */

/* One opaque pointer per thread. A ring-3 process thread keeps its process here. */
void *thread_user_data(const thread_t *thread);
void thread_set_user_data(thread_t *thread, void *data);

/* Called with interrupts off just before the CPU switches from `prev` to `next`, on every
 * switch path (yield, block, preemption). The process code uses it to swap address spaces
 * and per-process state. At most one hook. */
typedef void (*thread_switch_hook_t)(thread_t *prev, thread_t *next);
void thread_set_switch_hook(thread_switch_hook_t hook);

/* Implemented in thread_switch.S. Save the full context of the calling
 * thread into `out_ctx` and return normally; the caller resumes right after
 * the call. */
void thread_save_current(thread_context_t *out_ctx);

/* Implemented in thread_switch.S. Save the caller (out_ctx) and load the
 * incoming context (in_ctx): the run-queue hop for `thread_yield`. */
void thread_switch_to(thread_context_t *out_ctx, thread_context_t *in_ctx);

/* Implemented in thread_switch.S. Load `in_ctx` and jump into it. The
 * caller must already have stored its own state (thread_yield via
 * thread_switch_to, timer preemption via the interrupt frame rebuild in
 * thread_tick). */
void thread_switch_load(thread_context_t *in_ctx);

/* Mark the current thread (the boot thread on entry) as RUNNING. */
void thread_init(void);

/* Yield the CPU to the next READY thread in round-robin order. Returns at once
 * if no other thread is READY. */
void thread_yield(void);

/* Timer tick (IRQ0): advances the tick count, wakes timed waiters whose
 * deadline has passed, and preempts the running thread once its quantum
 * expires. The interrupted thread's full context comes from the interrupt frame. */
void thread_tick(void);

/* Block the current thread until either thread_wake() is called on it (returns
 * true) or the tick count reaches `deadline` (returns false). A deadline that has
 * already passed returns false at once. THREAD_NO_DEADLINE waits for a wake only.
 * If no other thread is READY, the CPU idles (interrupts on) until a tick or
 * another interrupt wakes one. */
bool thread_block_until(uint64_t deadline);

/* Mark a WAITING thread READY so the scheduler runs it. Has no effect on
 * threads that are not waiting. */
void thread_wake(thread_t *thread);

/* True while the thread is parked and has been neither woken nor timed out. */
bool thread_is_waiting(const thread_t *thread);

/* The deadline `ms` milliseconds from now, rounded up to whole ticks. */
uint64_t thread_deadline_after_ms(uint32_t ms);

/* Ticks since boot (100 Hz). */
uint64_t thread_now(void);

/* Sleep the current thread for at least `ms` milliseconds. */
void thread_sleep_ms(uint32_t ms);

/* Interrupts off for the duration of a critical section. Returns the saved flags
 * for thread_critical_exit. The IPC code uses this so a timer tick cannot wake a
 * thread halfway through a rendezvous. */
uint64_t thread_critical_enter(void);
void thread_critical_exit(uint64_t saved);

/* Mark an arbitrary thread's state (READY / RUNNING / WAITING / DONE). */
void thread_set_state(thread_t *thread, thread_state_t state);

/* Mark the current thread DONE. It is never scheduled again; thread_reap recycles it. */
void thread_finish_current(void);

/* Same as thread_finish_current; never returns. */
void thread_exit_current(void);

/* Stop the timer from switching away from the current thread until the matching enable. Nests.
 * The code between must not block or yield, and should be short. Does not mask interrupts. */
void thread_preempt_disable(void);
void thread_preempt_enable(void);

/* Timer-driven thread switches since boot. Tests use it to confirm preemption really happened. */
uint64_t thread_preempt_count(void);

/* The thread that is running right now (NULL before thread_init). */
thread_t *thread_current(void);

/* Sender demo: parks or delivers on the default rendezvous channel. */
void thread_sender_main(void);

/* Receiver demo: blocks until the sender delivers a value. */
void thread_receiver_main(void);

#endif /* HELIX_THREAD_H */
