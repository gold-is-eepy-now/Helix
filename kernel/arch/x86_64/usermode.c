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

#include "console.h"
#include "gdt.h"
#include "heap.h"
#include "kstring.h"
#include "pmm.h"
#include "ufile.h"
#include "uhandle.h"
#include "userprogs.h"
#include "vmm.h"

/* Defined in usermode.S. */
extern uint64_t usermode_run(uint64_t entry, uint64_t user_rsp, uint64_t *save,
                             uint64_t user_cs, uint64_t user_ss);
extern void usermode_return(uint64_t *save, uint64_t status) __attribute__((noreturn));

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

typedef struct {
    user_page_t pages[ELF_MAX_PAGES];
    size_t count;
} user_pages_t;

/* The running process's page list (set while it runs; see usermode_brk). */
static user_pages_t *g_proc_pages;

/* Free every data and stack frame a process was given, then the list itself. */
static void free_user_pages(user_pages_t *up) {
    if (up == NULL) return;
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

static int64_t launch(const uint8_t *img, size_t len, int argc, const char *const *argv,
                      int envc, const char *const *envp) {
    elf64_ehdr_t eh;
    if (!elf_validate(img, len, &eh)) return -2;
    if (argc < 0 || argc > (int)USERMODE_MAX_ARGS) return -1;
    if (g_spawn_depth >= SPAWN_MAX_DEPTH) return -1;
    env_block_t *caller_env = kmalloc(sizeof(*caller_env));
    if (caller_env == NULL) return -1;
    *caller_env = g_env;
    if (envc >= 0) {
        env_block_t *child_env = kmalloc(sizeof(*child_env));
        bool fit = child_env != NULL && env_copy_in(child_env, envp, envc);
        if (fit) g_env = *child_env;   /* the child starts with this environment */
        kfree(child_env);
        if (!fit) {
            kfree(caller_env);
            return -1;
        }
    }

    /* The caller's state, restored when the child exits. */
    vmm_as_t caller_as = *vmm_current_as();
    bool caller_active = g_active;
    user_pages_t *caller_pages = g_proc_pages;
    uint64_t caller_brk = g_brk;
    uint64_t *caller_save = g_save;
    uint64_t caller_rsp0 = gdt_get_rsp0();
    ufile_state_t caller_fds;
    ufile_save(&caller_fds);
    /* The caller's handles (about 1 KB) are kept on this stack; nesting depth is capped by
     * SPAWN_MAX_DEPTH. Every return before the child starts leaves the table untouched. */
    handle_table_t caller_handles;

    uint64_t child_save[8];
    vmm_as_t *as = vmm_create_as();
    if (as == NULL) {
        g_env = *caller_env;
        kfree(caller_env);
        return -1;
    }

    /* Build the child in its own address space: its segments, stack and argv. */
    vmm_switch_as(as);
    user_pages_t *up = kzalloc(sizeof(*up));
    uint64_t entry = 0;
    bool ok = up != NULL && elf_load_segments(img, len, &eh, up, &entry);
    for (size_t i = 0; ok && i < USER_STACK_PAGES; i++) {
        uint8_t *dst = NULL;
        ok = user_page_get(up, USER_STACK_BASE + i * 4096ULL,
                           VMM_PRESENT | VMM_WRITE | VMM_USER | VMM_NX, &dst);
    }
    uint64_t sp = 0;
    ok = ok && build_argv(argc, argv, &g_env, &sp);
    if (!ok) {
        vmm_switch_as(&caller_as);
        free_user_pages(up);
        vmm_destroy_as(as);
        g_env = *caller_env;
        kfree(caller_env);
        return -1;
    }

    /* The child starts with no open files and its own heap. */
    ufile_reset();
    uhandle_save(&caller_handles);
    g_proc_pages = up;
    g_brk = USER_HEAP_BASE;
    g_save = child_save;
    g_spawn_depth++;
    g_active = true;
    int64_t status = (int64_t)usermode_run(entry, sp, child_save,
                                           gdt_user_code_selector(),
                                           gdt_user_data_selector());

    /* The child exited (usermode_exit unwound to here). Free its address space
     * and pages, then put the caller back exactly as it was. */
    g_spawn_depth--;
    vmm_switch_as(&caller_as);
    free_user_pages(up);
    vmm_destroy_as(as);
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

    vmm_switch_as(as);
    bool mapped = vmm_map(USER_CODE_VA, (uint64_t)code, VMM_PRESENT | VMM_USER)
               && vmm_map(USER_STACK_VA, (uint64_t)stack,
                          VMM_PRESENT | VMM_WRITE | VMM_USER | VMM_NX);
    if (!mapped) {
        vmm_switch_as(&g_kernel_as);
        return -1;
    }

    g_active = true;
    int64_t status = (int64_t)usermode_run(USER_CODE_VA, USER_STACK_VA + 4096u, g_save,
                                           gdt_user_code_selector(),
                                           gdt_user_data_selector());
    /* Reached through usermode_exit: back on the kernel's address space. */
    vmm_switch_as(&g_kernel_as);
    return status;
}
