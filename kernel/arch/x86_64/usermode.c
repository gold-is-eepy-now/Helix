/* usermode.c — ring-3 processes: each gets its own address space, a stack, and an
 * exit path back to the kernel. Two ways in:
 *   usermode_run_test()      a hand-assembled test program (`usermode` command);
 *   usermode_run_elf(img)    a static ELF64 executable, its PT_LOAD segments
 *                            mapped into the process (`usershell` command).
 * The ELF loader accepts only ET_EXEC x86_64 images that fit the user half. */
#include "usermode.h"
#include "klog.h"

#include <stddef.h>
#include <stdint.h>

#include "authority.h"
#include "console.h"
#include "panic.h"
#include "fpu.h"
#include "gdt.h"
#include "heap.h"
#include "kstring.h"
#include "pmm.h"
#include "ufile.h"
#include "uhandle.h"
#include "object.h"
#include "service.h"
#include "thread.h"
#include "userprogs.h"
#include "vmm.h"

/* Defined in usermode.S. */
extern uint64_t usermode_run(uint64_t entry, uint64_t user_rsp, uint64_t *save,
                             uint64_t user_cs, uint64_t user_ss, uint64_t user_rflags);
extern void usermode_return(uint64_t *save, uint64_t status) __attribute__((noreturn));

/* RFLAGS a ring-3 process starts with. Bit 1 is always set. With IF (bit 9) set, the timer
 * interrupt reaches ring 3 and thread_tick can take the CPU from a process that never blocks.
 * Only processes that own a kernel thread with a proc_t (launch, async) may run with IF set:
 * the built-in test program has no process record for proc_switch to save. */
#define USER_RFLAGS_MASKED  0x002ULL
#define USER_RFLAGS_PREEMPT 0x202ULL

#define USER_CODE_VA  0x400000ULL
#define USER_STACK_VA 0x800000ULL   /* one page; the stack grows down from its top */

/* Machine code for the test program. Layout:
 *   mov eax, 26                  ; SYSCALL_DEBUG_WRITE
 *   lea rdi, [rip + msg]
 *   mov esi, 18
 *   int 0x80
 *   mov eax, 23                  ; SYSCALL_EXIT
 *   mov edi, 7
 *   int 0x80
 *   jmp $                        ; not reached
 *   msg: "hello from ring 3\n"
 */
static const uint8_t k_user_program[] = {
    0xB8, 0x1A, 0x00, 0x00, 0x00,       /* mov eax, 26          */
    0x48, 0x8D, 0x3D, 0x15, 0x00, 0x00, 0x00, /* lea rdi, [rip+21] */
    0xBE, 0x12, 0x00, 0x00, 0x00,       /* mov esi, 18          */
    0xCD, 0x80,                         /* int 0x80             */
    0xB8, 0x17, 0x00, 0x00, 0x00,       /* mov eax, 23          */
    0xBF, 0x07, 0x00, 0x00, 0x00,       /* mov edi, 7           */
    0xCD, 0x80,                         /* int 0x80             */
    0xEB, 0xFE,                         /* jmp $                */
    'h', 'e', 'l', 'l', 'o', ' ', 'f', 'r', 'o', 'm', ' ',
    'r', 'i', 'n', 'g', ' ', '3', '\n',
};

static uint64_t g_test_save[8];
/* Where the running process saves the kernel state to return to; launch() points
 * it at a save area on the kernel stack for each process it starts. */
static uint64_t *g_save = g_test_save;
static bool g_active;
static vmm_as_t g_kernel_as;

/* The running process's page list and program break. brk grows the heap by
 * adding pages to g_proc_pages, so process exit frees them with the rest. */
#define USER_HEAP_BASE  0x10000000ULL
#define USER_HEAP_LIMIT (USER_HEAP_BASE + 2ULL * 1024 * 1024)
static uint64_t g_brk;

bool usermode_is_active(void) {
    return g_active;
}

void usermode_exit(uint64_t status) {
    g_active = false;
    usermode_return(g_save, status);
}

static uint64_t g_last_fault_vector, g_last_fault_cr2;

void usermode_last_fault(uint64_t *vector, uint64_t *cr2) {
    *vector = g_last_fault_vector;
    *cr2 = g_last_fault_cr2;
}

void usermode_fault(uint64_t vector, uint64_t rip, uint64_t error_code, uint64_t cr2) {
    g_last_fault_vector = vector;
    g_last_fault_cr2 = cr2;
    /* One line on the console and in the event log, then the ordinary exit path: it unwinds to
     * launch(), which frees the address space and pages. The kernel and other processes go on. */
    klog_event(KLOG_PROC, "process killed by exception %llu rip=%p err=%p cr2=%p",
               (unsigned long long)vector, (uintptr_t)rip, (uintptr_t)error_code, (uintptr_t)cr2);
    kprintf("[proc] killed by CPU exception %llu at rip=%p (error %p, cr2 %p)\n",
            (unsigned long long)vector, (uintptr_t)rip, (uintptr_t)error_code, (uintptr_t)cr2);
    usermode_exit(USERMODE_FAULT_STATUS_BASE + vector);
    for (;;) { }   /* usermode_exit does not return */
}

/* -- ELF64 loader ------------------------------------------------------ */

#define ELF_CLASS64     2
#define ELF_DATA_LSB    1
#define ELF_TYPE_EXEC   2
#define ELF_MACHINE_X86_64 62
#define ELF_PT_LOAD     1
#define ELF_PF_X        0x1
#define ELF_PF_W        0x2
#define ELF_PHDR_SIZE   56
#define ELF_MAX_PHDRS   16
#define ELF_MAX_PAGES   640   /* code, stack and up to a 2 MiB heap */

#define USER_STACK_PAGES 4
#define USER_STACK_BASE  0x800000ULL   /* stack occupies [base, base + 16 KiB) */
#define USER_STACK_TOP   (USER_STACK_BASE + USER_STACK_PAGES * 4096ULL)
#define USER_VA_LIMIT_ELF 0x0000800000000000ULL

/* Header fields we read. Offsets match the ELF64 specification; we copy them out
 * with memcpy so an unaligned blob cannot fault. */
typedef struct {
    uint8_t  ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} elf64_ehdr_t;

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} elf64_phdr_t;

/* One mapped user page, so a page shared by two segments is mapped only once. */
typedef struct {
    uint64_t va;
    uintptr_t frame;
    uint64_t flags;
} user_page_t;

#define USER_HELD_MAX 8   /* shared regions one process may have mapped */

typedef struct {
    user_page_t pages[ELF_MAX_PAGES];
    size_t count;
    object_t *held[USER_HELD_MAX];   /* regions this process has mapped; each holds a reference */
    size_t held_count;
} user_pages_t;

/* The running process's page list (set while it runs; see usermode_brk). */
static user_pages_t *g_proc_pages;

/* Keep `object` alive for as long as the running process exists, because the process now has
 * it mapped and a mapping is not a handle: closing the last handle must not free memory that
 * another process can still reach. Mapping the same object again costs nothing. */
bool usermode_hold_object(object_t *object) {
    user_pages_t *up = g_proc_pages;
    if (up == NULL || object == NULL) return false;
    for (size_t i = 0; i < up->held_count; i++)
        if (up->held[i] == object) return true;
    if (up->held_count >= USER_HELD_MAX || !object_retain(object)) return false;
    up->held[up->held_count++] = object;
    return true;
}

/* Free every data and stack frame a process was given, then the list itself. */
static void free_user_pages(user_pages_t *up) {
    if (up == NULL) return;
    /* Drop the references that kept mapped shared memory alive. The process has stopped running
     * (or is being unwound), so nothing reads those frames through its mappings any more. */
    for (size_t i = 0; i < up->held_count; i++) object_release(up->held[i]);
    for (size_t i = 0; i < up->count; i++) {
        pmm_free_frame(up->pages[i].frame);
    }
    kfree(up);
}

static bool elf_validate(const uint8_t *img, size_t len, elf64_ehdr_t *eh) {
    if (len < sizeof(elf64_ehdr_t)) return false;
    memcpy(eh, img, sizeof(*eh));
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' || eh->ident[2] != 'L' || eh->ident[3] != 'F') return false;
    if (eh->ident[4] != ELF_CLASS64 || eh->ident[5] != ELF_DATA_LSB) return false;
    if (eh->type != ELF_TYPE_EXEC || eh->machine != ELF_MACHINE_X86_64) return false;
    if (eh->phentsize != ELF_PHDR_SIZE || eh->phnum == 0 || eh->phnum > ELF_MAX_PHDRS) return false;
    if (eh->phoff > len || (size_t)eh->phnum * ELF_PHDR_SIZE > len - eh->phoff) return false;
    return eh->entry < USER_VA_LIMIT_ELF;
}

/* Find or create the mapping for the page at `va` in the current address space. */
static bool user_page_get(user_pages_t *up, uint64_t va, uint64_t flags, uint8_t **dst) {
    for (size_t i = 0; i < up->count; i++) {
        if (up->pages[i].va == va) {
            if (flags & VMM_WRITE) up->pages[i].flags |= VMM_WRITE;
            if (!(flags & VMM_NX)) up->pages[i].flags &= ~VMM_NX;
            if (!vmm_protect(va, up->pages[i].flags)) return false;
            *dst = vmm_phys_to_virt(up->pages[i].frame);
            return true;
        }
    }
    if (up->count >= ELF_MAX_PAGES) return false;
    uintptr_t frame = pmm_alloc_frame();
    if (frame == 0) return false;
    uint8_t *virt = vmm_phys_to_virt(frame);
    memset(virt, 0, 4096);
    if (!vmm_map(va, (uint64_t)frame, flags)) return false;
    up->pages[up->count].va = va;
    up->pages[up->count].frame = frame;
    up->pages[up->count].flags = flags;
    up->count++;
    *dst = virt;
    return true;
}

/* Map one PT_LOAD segment: each page gets its file bytes, the rest stays zero (bss). */
static bool load_segment(const uint8_t *img, const elf64_phdr_t *ph, user_pages_t *up) {
    if (ph->filesz > ph->memsz) return false;
    if (ph->vaddr >= USER_VA_LIMIT_ELF || ph->memsz > USER_VA_LIMIT_ELF - ph->vaddr) return false;
    if (ph->memsz == 0) return true;

    uint64_t flags = VMM_PRESENT | VMM_USER;
    if (ph->flags & ELF_PF_W) flags |= VMM_WRITE;
    if (!(ph->flags & ELF_PF_X)) flags |= VMM_NX;

    uint64_t seg_end = ph->vaddr + ph->memsz;
    for (uint64_t page = ph->vaddr & ~0xFFFULL; page < seg_end; page += 4096) {
        uint8_t *dst = NULL;
        if (!user_page_get(up, page, flags, &dst)) return false;

        /* Copy the part of this page that the file provides. */
        uint64_t lo = page > ph->vaddr ? page : ph->vaddr;
        uint64_t hi_page = page + 4096;
        uint64_t file_end = ph->vaddr + ph->filesz;
        uint64_t hi = hi_page < file_end ? hi_page : file_end;
        if (lo < hi) {
            memcpy(dst + (lo - page), img + ph->offset + (lo - ph->vaddr), (size_t)(hi - lo));
        }
    }
    return true;
}

/* Load every PT_LOAD of a validated image into the current address space.
 * Returns the entry point through *entry_out. */
static bool elf_load_segments(const uint8_t *img, size_t len, const elf64_ehdr_t *eh,
                              user_pages_t *up, uint64_t *entry_out) {
    for (uint16_t i = 0; i < eh->phnum; i++) {
        elf64_phdr_t ph;
        memcpy(&ph, img + eh->phoff + (size_t)i * ELF_PHDR_SIZE, sizeof(ph));
        if (ph.type != ELF_PT_LOAD) continue;
        if (ph.offset > len || ph.filesz > len - ph.offset) return false;
        if (!load_segment(img, &ph, up)) return false;
    }
    /* The entry point must lie on a page we mapped as executable. */
    for (size_t i = 0; i < up->count; i++) {
        uint64_t page = eh->entry & ~0xFFFULL;
        if (up->pages[i].va == page && !(up->pages[i].flags & VMM_NX)) {
            *entry_out = eh->entry;
            return true;
        }
    }
    return false;
}

/* Move the program break for the running process (the brk system call).
 * brk(0) reads it. A new break is accepted only inside the heap window; pages
 * between the old and new break are mapped zeroed. Shrinking only moves the
 * break: the pages stay mapped until the process exits. A refused request
 * returns the old break, as brk(2) does. Returns 0 when no process is running. */
uint64_t usermode_brk(uint64_t want) {
    if (!g_active || g_proc_pages == NULL) return 0;
    if (want == 0) return g_brk;
    if (want < USER_HEAP_BASE || want > USER_HEAP_LIMIT) return g_brk;

    uint64_t va = (g_brk + 4095ULL) & ~4095ULL;
    uint64_t end = (want + 4095ULL) & ~4095ULL;
    for (; va < end; va += 4096) {
        uint8_t *dst = NULL;
        if (!user_page_get(g_proc_pages, va, VMM_PRESENT | VMM_WRITE | VMM_USER | VMM_NX, &dst)) {
            return g_brk;
        }
    }
    g_brk = want;
    return g_brk;
}

/* -- Launching a process ---------------------------------------------------
 *
 * launch() builds a process from an ELF image and runs it to exit. A process can
 * start a child from inside a system call (SYS_EXECVE, see syscall.c). launch()
 * saves the caller's state on the kernel stack and restores it when the child
 * exits, so the caller resumes its system call with the child's status. The
 * nesting depth is capped so kernel stack use stays bounded. */
#define SPAWN_MAX_DEPTH 8u

static unsigned g_spawn_depth;

/* Write argc, argv[0..argc-1], a NULL terminator and the strings into the top of
 * the child's stack. Runs while the child's address space is active, so the
 * addresses written are the ones the child sees. Returns the initial stack
 * pointer, which points at argc (the System V entry layout). */
/* The per-process environment: "NAME=value" strings, copied into a block so
 * the caller's copy can be saved and restored around a child's run. */
typedef struct {
    char store[USERMODE_ENV_BYTES];
    size_t used;
    int count;
} env_block_t;

static env_block_t g_env;

static bool env_copy_in(env_block_t *dst, const char *const *envp, int envc) {
    dst->used = 0;
    dst->count = 0;
    if (envc < 0 || envc > (int)USERMODE_MAX_ENV) return false;
    for (int i = 0; i < envc; i++) {
        size_t n = strlen(envp[i]) + 1u;
        if (n > USERMODE_ENV_BYTES - dst->used) return false;
        memcpy(dst->store + dst->used, envp[i], n);
        dst->used += n;
        dst->count++;
    }
    return true;
}

void usermode_env_reset(void) {
    static const char *const defaults[] = { "PATH=/bin", "HOME=/" };
    env_copy_in(&g_env, defaults, 2);
}

/* Lay out the initial stack the way the SysV ABI expects, at the top of the
 * user stack:  argc, argv[0..argc-1], NULL, envp[0..envc-1], NULL.
 * The strings sit above the pointer table. */
static bool build_argv(int argc, const char *const *argv, const env_block_t *env, uint64_t *sp_out) {
    uint64_t ptrs[USERMODE_MAX_ARGS];
    uint64_t eptrs[USERMODE_MAX_ENV];
    uint64_t cursor = USER_STACK_TOP;
    size_t total = 0;
    for (int i = argc - 1; i >= 0; i--) {
        size_t n = strlen(argv[i]) + 1;
        total += n;
        if (total > USERMODE_ARG_BYTES) return false;
        cursor -= n;
        memcpy((void *)(uintptr_t)cursor, argv[i], n);
        ptrs[i] = cursor;
    }
    /* Environment strings: the block holds them back to back. Find each
     * string's start, then copy from the top down so memory order matches. */
    size_t starts[USERMODE_MAX_ENV];
    size_t pos = 0;
    for (int i = 0; i < env->count; i++) {
        starts[i] = pos;
        pos += strlen(env->store + pos) + 1u;
    }
    for (int i = env->count - 1; i >= 0; i--) {
        size_t n = strlen(env->store + starts[i]) + 1u;
        total += n;
        if (total > USERMODE_ARG_BYTES + USERMODE_ENV_BYTES) return false;
        cursor -= n;
        memcpy((void *)(uintptr_t)cursor, env->store + starts[i], n);
        eptrs[i] = cursor;
    }
    cursor &= ~7ULL;
    uint64_t words = (uint64_t)argc + (uint64_t)env->count + 3u;
    uint64_t sp = (cursor - words * 8u) & ~15ULL;
    uint64_t *w = (uint64_t *)(uintptr_t)sp;
    w[0] = (uint64_t)argc;
    for (int i = 0; i < argc; i++) w[1 + i] = ptrs[i];
    w[1 + argc] = 0;
    for (int i = 0; i < env->count; i++) w[2 + argc + i] = eptrs[i];
    w[2 + argc + env->count] = 0;
    *sp_out = sp;
    return true;
}

/* -- Processes -----------------------------------------------------------
 *
 * A process is a proc_t: an address space, its pages, a program break, an environment, a file
 * table, a handle table, and the kernel state to unwind to when it exits. The globals above
 * (g_proc_pages, g_brk, g_env, the descriptor and handle tables, ...) always hold the state of
 * the process that is running right now. When the scheduler switches threads, proc_switch
 * copies those globals out to the outgoing process and in from the incoming one, loads its
 * address space and points the TSS at its kernel stack. So a process can block in a system
 * call (a channel wait, a sleep, a wait for a child) and other processes run meanwhile.
 *
 * Processes are preempted: ring 3 runs with interrupts enabled, and when a process has used its
 * quantum the timer interrupt (thread_tick) switches to another thread from inside the interrupt
 * handler; the process resumes through the handler's iretq. Kernel code on a process's behalf (system
 * calls) still runs with interrupts masked, so it is not preempted.
 *
 * Two ways to run one:
 *   launch()               on the caller's own kernel thread, waiting for it to exit (execve);
 *   usermode_spawn_async() on a new kernel thread, returning a pid to wait on (spawn). */
typedef struct proc {
    uint32_t pid;
    struct proc *next;          /* list of async processes */
    bool done;                  /* an async process has exited */
    int64_t status;
    thread_t *waiter;           /* thread blocked in usermode_wait on this process */
    bool claimed;               /* a usermode_wait owns this record; the zombie reaper leaves it alone */

    /* The state proc_switch moves in and out of the globals. */
    vmm_as_t as;
    vmm_as_t *as_obj;           /* the address space to destroy at exit */
    user_pages_t *pages;
    uint64_t brk;
    uint64_t *save;
    uint64_t rsp0;
    bool active;
    env_block_t env;
    ufile_state_t fds;
    handle_table_t handles;
    uint64_t authority;         /* AUTH_* bits; inherited from the creator, only ever narrowed */

    uint64_t entry;             /* where it begins, for a process that has not run yet */
    uint64_t sp;
    uint64_t save_area[8];      /* kernel state to unwind to (an async process; launch uses it too) */
} proc_t;

/* Test-only, like HEAP_RACE_PROBE: built with -DPROC_RACE_PROBE the loader spins for a few timer
 * ticks while it is inside the new process's address space, so a missing preemption guard shows
 * up every time instead of one run in several. Normal builds compile it away. */
#ifdef PROC_RACE_PROBE
static void proc_race_probe(void) {
    for (volatile uint32_t i = 0; i < 6000000u; i++) { }
}
#else
#define proc_race_probe() ((void)0)
#endif

static bool g_kernel_as_valid;
static bool g_hook_installed;

static void proc_save(proc_t *p) {
    p->as = *vmm_current_as();
    p->pages = g_proc_pages;
    p->brk = g_brk;
    p->save = g_save;
    p->active = g_active;
    p->rsp0 = gdt_get_rsp0();
    p->env = g_env;
    ufile_save(&p->fds);
    uhandle_save(&p->handles);      /* moves the table out; the global one is now empty */
}

static void proc_load(proc_t *p) {
    vmm_switch_as(&p->as);
    g_proc_pages = p->pages;
    g_brk = p->brk;
    g_save = p->save;
    g_active = p->active;
    g_env = p->env;
    ufile_restore(&p->fds);
    uhandle_restore(&p->handles);   /* the global table is empty here */
    if (p->rsp0 != 0) gdt_set_rsp0(p->rsp0);
}

/* thread.c calls this just before the CPU switches threads, with interrupts off. */
static void proc_switch(thread_t *prev, thread_t *next) {
    proc_t *from = thread_user_data(prev);
    proc_t *to = thread_user_data(next);
    if (from == to) return;
    if (from != NULL) proc_save(from);
    if (to != NULL) {
        proc_load(to);
    } else {
        /* A kernel thread runs on the kernel's address space, with no process active. */
        g_active = false;
        if (g_kernel_as_valid) vmm_switch_as(&g_kernel_as);
    }
}

/* Helix glue: the mask lives in proc_t, and thread_user_data() is the running process for both
 * launch() (execve) and async processes. Kernel threads hold everything. */
uint64_t usermode_authority(void) {
    proc_t *p = thread_user_data(thread_current());
    return p != NULL ? p->authority : AUTH_ALL;
}

uint32_t usermode_current_pid(void) {
    proc_t *p = thread_user_data(thread_current());
    return p != NULL ? p->pid : 0;
}

void usermode_set_authority(uint64_t mask) {
    proc_t *p = thread_user_data(thread_current());
    if (p != NULL) p->authority = mask;
}

static void proc_runtime_init(void) {
    if (!g_kernel_as_valid && thread_user_data(thread_current()) == NULL) {
        g_kernel_as = *vmm_current_as();
        g_kernel_as_valid = true;
    }
    if (!g_hook_installed) {
        thread_set_switch_hook(proc_switch);
        g_hook_installed = true;
    }
}

/* Build a process from an ELF image: its address space, segments, stack, argv and
 * environment. Leaves the caller's address space and globals untouched. On failure returns
 * NULL with *err set (-2 if the image is not a loadable ET_EXEC x86_64 file, else -1). */
static proc_t *proc_build(const uint8_t *img, size_t len, int argc, const char *const *argv,
                          int envc, const char *const *envp, int64_t *err) {
    elf64_ehdr_t eh;
    if (!elf_validate(img, len, &eh)) {
        *err = -2;
        return NULL;
    }
    *err = -1;
    if (argc < 0 || argc > (int)USERMODE_MAX_ARGS) return NULL;
    proc_t *p = kzalloc(sizeof(*p));
    if (p == NULL) return NULL;
    if (envc >= 0) {
        if (!env_copy_in(&p->env, envp, envc)) {
            kfree(p);
            return NULL;
        }
    } else {
        p->env = g_env;             /* the child inherits the caller's environment */
    }
    p->authority = usermode_authority();   /* the child holds no more than its creator */
    p->as_obj = vmm_create_as();
    if (p->as_obj == NULL) {
        kfree(p);
        return NULL;
    }

    /* Between the switch into the new address space and the switch back, a thread change would
     * leave this thread running on the wrong address space (proc_switch gives a kernel thread
     * the kernel's), so the rest of the ELF load would land in the kernel's page tables. */
    thread_preempt_disable();
    vmm_as_t builder_as = *vmm_current_as();
    vmm_switch_as(p->as_obj);
    proc_race_probe();
    user_pages_t *up = kzalloc(sizeof(*up));
    uint64_t entry = 0;
    bool ok = up != NULL && elf_load_segments(img, len, &eh, up, &entry);
    for (size_t i = 0; ok && i < USER_STACK_PAGES; i++) {
        uint8_t *dst = NULL;
        ok = user_page_get(up, USER_STACK_BASE + i * 4096ULL,
                           VMM_PRESENT | VMM_WRITE | VMM_USER | VMM_NX, &dst);
    }
    uint64_t sp = 0;
    ok = ok && build_argv(argc, argv, &p->env, &sp);
    vmm_switch_as(&builder_as);
    thread_preempt_enable();
    if (!ok) {
        free_user_pages(up);
        vmm_destroy_as(p->as_obj);
        kfree(p);
        return NULL;
    }

    p->as = *p->as_obj;
    p->pages = up;
    p->brk = USER_HEAP_BASE;        /* a fresh heap; no files open (fds are all zero) */
    p->entry = entry;
    p->sp = sp;
    p->save = p->save_area;
    p->active = true;
    handle_table_init(&p->handles);
    return p;
}

/* Throw away a process that was built but never ran. */
static void proc_discard(proc_t *p) {
    handle_table_close_all(&p->handles);
    free_user_pages(p->pages);
    vmm_destroy_as(p->as_obj);
    kfree(p);
}

static int64_t launch(const uint8_t *img, size_t len, int argc, const char *const *argv,
                      int envc, const char *const *envp) {
    if (g_spawn_depth >= SPAWN_MAX_DEPTH) {
        elf64_ehdr_t eh;
        return elf_validate(img, len, &eh) ? -1 : -2;
    }
    proc_runtime_init();
    int64_t err = -1;
    /* The setup below saves the caller's state into locals and loads the child's into the
     * globals; a thread switch half way would mix the two. It ends where the child (whose
     * process is marked active, so the timer will not switch away from it) starts running. */
    thread_preempt_disable();
    proc_t *p = proc_build(img, len, argc, argv, envc, envp, &err);
    if (p == NULL) {
        thread_preempt_enable();
        return err;
    }
    env_block_t *caller_env = kmalloc(sizeof(*caller_env));
    if (caller_env == NULL) {
        proc_discard(p);
        thread_preempt_enable();
        return -1;
    }

    /* The caller's state, restored when the child exits. */
    thread_t *self = thread_current();
    proc_t *caller_proc = thread_user_data(self);
    vmm_as_t caller_as = *vmm_current_as();
    bool caller_active = g_active;
    user_pages_t *caller_pages = g_proc_pages;
    uint64_t caller_brk = g_brk;
    uint64_t *caller_save = g_save;
    uint64_t caller_rsp0 = gdt_get_rsp0();
    *caller_env = g_env;
    ufile_state_t caller_fds;
    ufile_save(&caller_fds);
    /* The caller's handles (about 1 KB) are kept on this stack; nesting depth is capped by
     * SPAWN_MAX_DEPTH. Saving moves them out and leaves the global table empty for the child. */
    handle_table_t caller_handles;
    uhandle_save(&caller_handles);

    /* Synchronous exec runs on the caller's kernel thread. Save its current
     * x87/SSE registers separately because a child may block and use that
     * thread's scheduler FPU slot. The child starts with clean architectural
     * defaults; the caller image is restored after the child exits. */
    arch_fpu_state_t caller_fpu;
    arch_fpu_save(&caller_fpu);

    proc_load(p);                    /* the child's address space, env, empty tables */
    thread_set_user_data(self, p);   /* from here a thread switch saves and restores the child */
    arch_fpu_reset();
    g_spawn_depth++;
    thread_preempt_enable();         /* the child is active now; the timer may preempt it in ring 3 */
    int64_t status = (int64_t)usermode_run(p->entry, p->sp, p->save,
                                           gdt_user_code_selector(),
                                           gdt_user_data_selector(),
                                           USER_RFLAGS_PREEMPT);

    /* The child exited (usermode_exit unwound to here). Free its address space and pages,
     * then put the caller back exactly as it was. */
    g_spawn_depth--;
    thread_set_user_data(self, caller_proc);
    vmm_switch_as(&caller_as);
    free_user_pages(p->pages);
    vmm_destroy_as(p->as_obj);
    kfree(p);
    uhandle_reset();                 /* the child's remaining handles are released */
    uhandle_restore(&caller_handles);
    ufile_restore(&caller_fds);
    g_env = *caller_env;
    kfree(caller_env);
    g_proc_pages = caller_pages;
    g_brk = caller_brk;
    g_save = caller_save;
    g_active = caller_active;
    gdt_set_rsp0(caller_rsp0);
    arch_fpu_restore(&caller_fpu);
    return status;
}

/* -- Async processes: spawn returns at once, wait collects the status ----------------------- */

#define ASYNC_STACK_BYTES (32u * 1024u)   /* kernel stack for a process's system calls */
#define ASYNC_MAX         16u             /* started and not yet waited for */

static proc_t *g_async_procs;
static bool async_reap_zombie(void);
static uint32_t g_next_pid = 1;
static unsigned g_async_count;

/* The end of an async process: free what it owned, record the status, wake a waiter, and
 * stop this thread for good. (thread_reap recycles the thread and its stack later.) */
static void proc_finish(proc_t *p, int64_t status) {
    (void)thread_critical_enter();   /* never undone: this thread does not run again */
    if (g_kernel_as_valid) vmm_switch_as(&g_kernel_as);
    free_user_pages(p->pages);
    p->pages = NULL;
    g_proc_pages = NULL;
    vmm_destroy_as(p->as_obj);
    p->as_obj = NULL;
    service_release_owner(p->pid);   /* names it registered die with it (docs/43) */
    uhandle_reset();                 /* closes the handles it still holds */
    g_active = false;
    p->status = status;
    p->done = true;
    if (p->waiter != NULL) thread_wake(p->waiter);
    thread_finish_current();
    for (;;) thread_yield();         /* not reached: a DONE thread is never scheduled */
}

/* The body of an async process's kernel thread. proc_switch has already loaded the process,
 * so this just drops to ring 3 and, when the process exits, cleans up. */
static void proc_thread_main(void) {
    proc_t *p = thread_user_data(thread_current());
    int64_t status = (int64_t)usermode_run(p->entry, p->sp, p->save,
                                           gdt_user_code_selector(),
                                           gdt_user_data_selector(),
                                           USER_RFLAGS_PREEMPT);
    proc_finish(p, status);
}

static int64_t spawn_async_common(const char *path, int argc, const char *const *argv,
                                  int envc, const char *const *envp,
                                  handle_table_t *from, const handle_t *srcs,
                                  const uint32_t *rights, size_t nhandles) {
    if (g_async_count >= ASYNC_MAX && !async_reap_zombie()) return -1;
    proc_runtime_init();
    uint8_t *img = NULL;
    uint64_t len = 0;
    if (!ufile_load_file(path, &img, &len)) {
        klog_note(KLOG_PROC, "[proc] cannot load %s\n", path);
        return -1;
    }
    int64_t err = -1;
    proc_t *p = proc_build(img, (size_t)len, argc, argv, envc, envp, &err);
    kfree(img);
    if (p == NULL) return err;

    /* The child's table is new, so its handles land in slots 0, 1, ... at generation 1, which is
     * where the program expects them: USERMODE_INHERITED_HANDLE + i. */
    for (size_t i = 0; i < nhandles; i++) {
        handle_t h = handle_transfer(from, srcs[i], &p->handles, rights[i]);
        if (h != USERMODE_INHERITED_HANDLE + (handle_t)i) {
            proc_discard(p);
            return -1;
        }
    }
    /* The process pointer goes in at creation: the child can be scheduled the moment it exists. */
    thread_t *t = thread_create_for(proc_thread_main, ASYNC_STACK_BYTES, p);
    if (t == NULL) {
        proc_discard(p);
        return -1;
    }
    (void)t;
    p->pid = g_next_pid++;
    unsigned long irq = thread_critical_enter();   /* the list is shared; the timer can switch threads */
    p->next = g_async_procs;
    g_async_procs = p;
    g_async_count++;
    thread_critical_exit(irq);
    klog_note(KLOG_PROC, "[proc] spawn async %s pid=%u\n", path, (unsigned)p->pid);
    return (int64_t)p->pid;
}

int64_t usermode_spawn_async(const char *path, int argc, const char *const *argv,
                             int envc, const char *const *envp,
                             uint32_t inherit, uint32_t rights) {
    if (inherit == 0) return spawn_async_common(path, argc, argv, envc, envp, uhandle_table(), NULL, NULL, 0);
    return spawn_async_common(path, argc, argv, envc, envp, uhandle_table(), &inherit, &rights, 1);
}

/* For kernel code only: the inherited handle comes from `from` (for example the kernel's own
 * handle table) instead of the calling process's. This is how a ring-3 driver is given the first
 * capability it holds; ring 3 itself can only pass on what it already has. */
int64_t usermode_spawn_async_from(const char *path, int argc, const char *const *argv,
                                  handle_table_t *from, const handle_t *srcs,
                                  const uint32_t *rights, size_t nhandles) {
    return spawn_async_common(path, argc, argv, -1, NULL, from, srcs, rights, nhandles);
}

/* Helix glue (no upstream source): there is no parent tracking, so a process nobody waits for
 * stays in the list, finished, and counts against ASYNC_MAX forever. When the limit is hit,
 * spawn reclaims the oldest finished process that no wait has claimed. Its exit status is lost
 * (a later wait on that pid returns -1); that is the price of having no parent links. */
static proc_t **async_find(uint32_t pid);
static uint32_t g_zombies_reaped;

static bool async_reap_zombie(void) {
    proc_t *z = NULL;
    unsigned long irq = thread_critical_enter();
    proc_t **oldest = NULL;
    for (proc_t **pp = &g_async_procs; *pp != NULL; pp = &(*pp)->next) {
        if ((*pp)->done && !(*pp)->claimed) oldest = pp;   /* newest first, so the last is oldest */
    }
    if (oldest != NULL) {
        z = *oldest;
        *oldest = z->next;
        g_async_count--;
        g_zombies_reaped++;
    }
    thread_critical_exit(irq);
    if (z == NULL) return false;
    kfree(z);
    return true;
}

uint32_t usermode_zombies_reaped(void) { return g_zombies_reaped; }
unsigned usermode_async_count(void) { return g_async_count; }

bool usermode_is_done(uint32_t pid) {
    unsigned long irq = thread_critical_enter();
    proc_t *p = *async_find(pid);
    bool done = p != NULL && p->done;
    thread_critical_exit(irq);
    return done;
}

static proc_t **async_find(uint32_t pid) {
    proc_t **pp = &g_async_procs;
    while (*pp != NULL && (*pp)->pid != pid) pp = &(*pp)->next;
    return pp;
}

int64_t usermode_wait(uint32_t pid) {
    unsigned long claim_irq = thread_critical_enter();
    proc_t *p = *async_find(pid);
    if (p == NULL || p->claimed) {
        thread_critical_exit(claim_irq);
        return -1;
    }
    p->claimed = true;               /* from here the reaper cannot free p under us */
    thread_critical_exit(claim_irq);
    while (!p->done) {
        p->waiter = thread_current();
        (void)thread_block_until(THREAD_NO_DEADLINE);
    }
    int64_t status = p->status;
    unsigned long irq = thread_critical_enter();
    proc_t **pp = async_find(pid);   /* the list may have changed while we slept */
    if (*pp == p) *pp = p->next;
    g_async_count--;
    thread_critical_exit(irq);
    kfree(p);
    return status;
}

/* Run a static ELF64 image that is already in kernel memory, with no arguments. */
int64_t usermode_run_elf(const uint8_t *img, size_t len) {
    return launch(img, len, 0, NULL, -1, NULL);
}

int64_t usermode_spawn_env(const char *path, int argc, const char *const *argv,
                           int envc, const char *const *envp) {
    uint8_t *img = NULL;
    uint64_t len = 0;
    if (!ufile_load_file(path, &img, &len)) {
        klog_note(KLOG_PROC, "[proc] cannot load %s\n", path);
        return -1;
    }
    /* envc < 0 means "keep the current environment" (see usermode_spawn). */
    klog_note(KLOG_PROC, "[proc] spawn %s argc=%d env=%s depth=%d\n", path, argc,
              envc < 0 ? "inherit" : "given", (int)g_spawn_depth);
    int64_t status = launch(img, (size_t)len, argc, argv, envc, envp);
    klog_note(KLOG_PROC, "[proc] exit %s status=%lld\n", path, (long long)status);
    kfree(img);
    return status;
}

int64_t usermode_spawn(const char *path, int argc, const char *const *argv) {
    return usermode_spawn_env(path, argc, argv, -1, NULL);
}

/* The userland shell embedded in the kernel (the `usershell` command). */
int64_t usermode_run_user_shell(void) {
    const userprog_t *p = userprog_find("sh");
    if (p == NULL) return -2;
    return usermode_run_elf(p->start, (size_t)(p->end - p->start));
}

int64_t usermode_run_test(void) {
    g_kernel_as = *vmm_current_as();

    uintptr_t code = pmm_alloc_frame();
    uintptr_t stack = pmm_alloc_frame();
    if (code == 0 || stack == 0) return -1;

    memcpy(vmm_phys_to_virt(code), k_user_program, sizeof(k_user_program));
    memset(vmm_phys_to_virt(stack), 0, 4096);

    vmm_as_t *as = vmm_create_as();
    if (as == NULL) return -1;

    thread_preempt_disable();   /* see proc_build: no thread change while inside the new address space */
    vmm_switch_as(as);
    bool mapped = vmm_map(USER_CODE_VA, (uint64_t)code, VMM_PRESENT | VMM_USER)
               && vmm_map(USER_STACK_VA, (uint64_t)stack,
                          VMM_PRESENT | VMM_WRITE | VMM_USER | VMM_NX);
    if (!mapped) {
        vmm_switch_as(&g_kernel_as);
        thread_preempt_enable();
        return -1;
    }

    g_active = true;
    thread_preempt_enable();
    int64_t status = (int64_t)usermode_run(USER_CODE_VA, USER_STACK_VA + 4096u, g_save,
                                           gdt_user_code_selector(),
                                           gdt_user_data_selector(),
                                           USER_RFLAGS_MASKED);
    /* Reached through usermode_exit: back on the kernel's address space. */
    vmm_switch_as(&g_kernel_as);
    return status;
}
