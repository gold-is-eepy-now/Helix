/* usermode.h — running code in ring 3 (a user process with its own address space). */
#ifndef HELIX_USERMODE_H
#define HELIX_USERMODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "object.h"

/* Start a user program that writes one line and exits with status 7. Returns the
 * exit status, or -1 if the process could not be set up. */
int64_t usermode_run_test(void);

/* Run a static ELF64 executable in a new process. Returns its exit status, -1 if
 * the process could not be set up, or -2 if the image is not a loadable ET_EXEC
 * x86_64 file. */
int64_t usermode_run_elf(const uint8_t *img, size_t len);

/* Run the userland shell embedded in the kernel (see userspace/shell). */
int64_t usermode_run_user_shell(void);

/* Limits for the environment passed to a new process (see usermode_spawn_env). */
#define USERMODE_MAX_ENV 32
#define USERMODE_ENV_BYTES 2048

/* Limits for argv passed to a new process (see usermode_spawn). */
#define USERMODE_MAX_ARGS  16
#define USERMODE_ARG_BYTES 2048

/* Load the program at the absolute path `path` from the root and run it to exit,
 * with argv[0..argc-1] (argv[0] is conventionally the path). Returns its exit
 * status, -1 if it could not be found, loaded or set up, or -2 if the file is
 * not a loadable executable. May be called from inside a system call (a child
 * process): the caller resumes with the child's status. */
int64_t usermode_spawn(const char *path, int argc, const char *const *argv);

/* Like usermode_spawn, with an environment for the child. envc < 0 means the
 * child inherits the caller's environment unchanged. */
int64_t usermode_spawn_env(const char *path, int argc, const char *const *argv,
                           int envc, const char *const *envp);

/* Start the program at `path` as a new process that runs concurrently with the caller, and
 * return its pid (or -1 if it could not be started, -2 if the file is not an executable).
 * Call it from a system call: the new process is scheduled alongside the caller. Ring-3
 * execution is timer-preempted; blocking, yielding or exiting also lets another thread run.
 * Kernel execution on behalf of a process is not generally preempted. argv and envp are as
 * for usermode_spawn_env.
 *
 * `inherit`, when not 0, is a handle in the caller's table that the child receives, with the
 * rights `rights`: the caller must hold OBJECT_RIGHT_DUPLICATE on it and `rights` must be a
 * subset of its own. The child finds it as USERMODE_INHERITED_HANDLE. Fails if it cannot be
 * passed on. At most 16 processes may be started and not yet waited for. */
/* Kernel-only variant: the child receives srcs[i] from table `from`, with rights[i], as handle
 * USERMODE_INHERITED_HANDLE + i. */
int64_t usermode_spawn_async_from(const char *path, int argc, const char *const *argv,
                                  handle_table_t *from, const handle_t *srcs,
                                  const uint32_t *rights, size_t nhandles);
int64_t usermode_spawn_async(const char *path, int argc, const char *const *argv,
                             int envc, const char *const *envp,
                             uint32_t inherit, uint32_t rights);

/* The handle value of the one handle passed to a new process: slot 0, generation 1. */
#define USERMODE_INHERITED_HANDLE 0x10001u

/* Block until the async process `pid` has exited and return its exit status, then forget the
 * process. Returns -1 for an unknown pid, one already waited for, or one another thread is
 * already waiting on. */
int64_t usermode_wait(uint32_t pid);

/* Zombie handling: when 16 async processes exist, a spawn reclaims the oldest finished one that
 * nobody has claimed with usermode_wait (its status is lost). */
uint32_t usermode_zombies_reaped(void);
unsigned usermode_async_count(void);
bool usermode_is_done(uint32_t pid);

/* A process that dies of a CPU exception exits with this status plus the vector number
 * (page fault 14 -> 0x100E). No normal exit status is this large. */
#define USERMODE_FAULT_STATUS_BASE 0x1000

/* Called by the exception handler when ring-3 code raises a CPU exception: logs it and ends the
 * running process as if it had called exit(USERMODE_FAULT_STATUS_BASE + vector). Does not
 * return. Only call it when usermode_is_active() and the faulting CS was ring 3. */
void usermode_fault(uint64_t vector, uint64_t rip, uint64_t error_code, uint64_t cr2)
    __attribute__((noreturn));

/* The vector and CR2 of the most recent process killed by usermode_fault (for tests). */
void usermode_last_fault(uint64_t *vector, uint64_t *cr2);

/* Reset the environment that boot-time programs (init, the kernel shell's
 * `exec`) start with: PATH and HOME. */
void usermode_env_reset(void);

/* Program break of the running process (see usermode.c). brk(0) queries it.
 * Returns the new break, the old one if the request is refused, or 0 when no
 * process is running. */
uint64_t usermode_brk(uint64_t want);

/* Make the running process keep `object` alive until it exits (used when it maps shared memory).
 * False if no process is running or it already holds the maximum number of regions. */
bool usermode_hold_object(object_t *object);

/* True while a user program is running (its exit syscall unwinds to the launcher). */
bool usermode_is_active(void);

/* The authority mask (authority.h) of the process running on this thread; AUTH_ALL when no
 * process is (kernel threads). A new process starts with its creator's mask. */
uint64_t usermode_authority(void);
void usermode_set_authority(uint64_t mask);

/* The pid of the async process running on this thread (spawn), or 0 for a kernel thread or a
 * process started by execve/launch, which has no pid. The service registry uses it as the owner. */
uint32_t usermode_current_pid(void);

/* Called by the exit syscall: unwind back to usermode_run_test. Does not return. */
void usermode_exit(uint64_t status);

#endif /* HELIX_USERMODE_H */
