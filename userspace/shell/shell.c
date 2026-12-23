/* shell.c — the Helix userland shell: a ring-3 program with its own line editor
 * and command history.
 *
 * It runs in its own address space and talks to the kernel only through the
 * native syscalls in libhelix:
 *   SYS_READ_INPUT (fd 0)  poll the console; -1 when no key is waiting;
 *                          arrow keys arrive as 0x101 (up) and 0x102 (down);
 *   SYS_DEBUG_WRITE        write a buffer to the console (temporary syscall
 *                          until a real write path exists);
 *   SYS_EXIT               via helix_exit, when `exit` is typed.
 *
 * Line editing is linenoise (BSD-2-Clause, see linenoise.c and third-party/NOTICE);
 * the grey hint after the cursor comes from suggest.c.
 *
 * Built-ins: write, heap, history, export, unset, help, exit. Up/Down
 * recall the last 64 lines. Any other word runs /bin/<word> with the shell's
 * environment, so `export` changes what the programs it starts see.
 *
 * The environment functions live in libc/env.c; they are declared here rather than
 * by including the libc headers, which this program does not otherwise use. */
#include "libhelix.h"
#include "suggest.h"
#include "linenoise.h"

extern char **environ;
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);

#define SYS_DEBUG_WRITE_NUM 26u
#define LINE_MAX 128
/* linenoise keeps the line being edited as the newest history entry, so ask for one more. */
#define HIST_MAX 64

static void out(const char *s, size_t n) {
    helix_syscall(SYS_DEBUG_WRITE_NUM, (uint64_t)(uintptr_t)s, (uint64_t)n, 0, 0, 0, 0, 0);
}

static void say(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') n++;
    out(s, n);
}

static void say_dec(size_t v) {
    char buf[24];
    size_t i = sizeof(buf);
    buf[--i] = '\0';
    do {
        buf[--i] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0 && i > 0);
    say(&buf[i]);
}

/* Whole-string equality. */
static int str_eq(const char *a, const char *b) {
    size_t i = 0;
    while (a[i] != '\0' && a[i] == b[i]) i++;
    return a[i] == b[i];
}

/* True if `word` is the start of `s` (the caller checks what follows it). */
static int starts_with(const char *s, const char *word) {
    size_t i = 0;
    while (word[i] != '\0') {
        if (s[i] != word[i]) return 0;
        i++;
    }
    return 1;
}

/* -- Command prediction and completion (glue between linenoise and suggest.c) ----------------
 * While you type, the rest of the newest history line that starts with what you have typed (or,
 * for the first word, the shortest matching command name) is drawn in grey after the cursor.
 * Right, End, Ctrl-E (at the end of the line) or Tab accepts it. linenoise draws the hint; this
 * code only says what it is. Tab on a first word cycles through the matching command names. */
static char g_names[2048];       /* command names, '\n' separated: built-ins, then /bin */
static size_t g_names_len;

static const char *hist_at(size_t index, void *ctx) {
    (void)ctx;
    return linenoiseHistoryAt((int)index);
}

static void names_load(void) {
    static const char builtins[] = "write\nheap\nhistory\nexport\nunset\nhelp\nexit\n";
    size_t n = 0;
    while (builtins[n] != '\0' && n < sizeof(g_names)) {
        g_names[n] = builtins[n];
        n++;
    }
    static char listing[4096];
    int64_t got = helix_listdir("/bin", listing, sizeof(listing));
    if (got > 0) {
        n += suggest_names_from_listing(listing, (size_t)got, g_names + n, sizeof(g_names) - n);
    }
    g_names_len = n;
}

/* linenoise hint callback: the newest history entry is the line being edited, so it is skipped. */
static char *hint_cb(const char *buf, int *color, int *bold) {
    static char ghost[LINE_MAX];
    size_t len = 0;
    while (buf[len] != '\0') len++;
    int count = linenoiseHistoryLen() - 1;
    size_t g = suggest_any(buf, len, count > 0 ? (size_t)count : 0, hist_at, (void *)0,
                           g_names, g_names_len, ghost, sizeof(ghost));
    if (g == 0) return (char *)0;
    *color = 90;   /* bright black: grey on the Helix console */
    *bold = 0;
    return ghost;
}

/* linenoise completion callback: first word only, shortest names first. */
static void completion_cb(const char *buf, linenoiseCompletions *lc) {
    size_t blen = 0;
    while (buf[blen] != '\0') {
        if (buf[blen] == ' ') return;   /* later words: Tab falls back to accepting the hint */
        blen++;
    }
    if (blen == 0) return;
    for (size_t want = blen; want <= 32; want++) {
        size_t i = 0;
        while (i < g_names_len) {
            size_t j = i;
            while (j < g_names_len && g_names[j] != '\n') j++;
            if (j - i == want && starts_with(g_names + i, buf)) {
                char name[34];
                for (size_t k = 0; k < want; k++) name[k] = g_names[i + k];
                name[want] = '\0';
                linenoiseAddCompletion(lc, name);
            }
            i = j + 1;
        }
    }
}

static void cmd_history(void) {
    for (int i = 0; i < linenoiseHistoryLen(); i++) {
        say_dec((size_t)i + 1u);
        say("  ");
        say(linenoiseHistoryAt(i));
        say("\n");
    }
}

/* write PATH TEXT: create or replace PATH with TEXT (no newline added). */
static void cmd_write(const char *path, const char *text) {
    int fd = helix_open(path, HELIX_O_WRONLY | HELIX_O_CREAT | HELIX_O_TRUNC);
    if (fd < 0) {
        say("write: cannot open ");
        say(path);
        say("\n");
        return;
    }
    size_t n = 0;
    while (text[n] != '\0') n++;
    int64_t put = helix_write(fd, text, n);
    helix_close(fd);
    say("wrote ");
    say_dec(put < 0 ? 0u : (size_t)put);
    say(" bytes\n");
}

/* heap: allocate 64 KiB on the program break, fill and check it, free it, then
 * allocate a small block and confirm the freed block is reused. */
#define HEAP_TEST_BYTES 65536u
static void cmd_heap(void) {
    unsigned char *p = helix_malloc(HEAP_TEST_BYTES);
    if (p == NULL) {
        say("heap: malloc failed\n");
        return;
    }
    for (size_t i = 0; i < HEAP_TEST_BYTES; i++) p[i] = (unsigned char)(i * 7u);
    int ok = 1;
    for (size_t i = 0; i < HEAP_TEST_BYTES; i++) {
        if (p[i] != (unsigned char)(i * 7u)) { ok = 0; break; }
    }
    helix_free_mem(p);
    unsigned char *q = helix_malloc(1024);
    int reused = q == p;
    say(ok ? "heap: 65536 bytes written and verified" : "heap: FAILED verification");
    say(reused ? ", freed block reused\n" : ", freed block not reused\n");
}

/* Run a program for a command the shell does not have a built-in for. The first
 * word names the program: a word with no '/' is looked up as /bin/<word>. The
 * rest of the words are its arguments. Words are split on spaces; quoting is not
 * supported. Returns 0. Prints "unknown command" if the program cannot run. */
/* True if the string contains a '/' (so it is a path, not a bare program name). */
static int str_has_slash(const char *s) {
    for (; *s != '\0'; s++) {
        if (*s == '/') return 1;
    }
    return 0;
}

#define ARGV_MAX 16
static int run_program(const char *line) {
    static char words[LINE_MAX];
    char *argv[ARGV_MAX + 1];
    int argc = 0;
    size_t i = 0;
    while (line[i] != '\0' && i < LINE_MAX - 1) {
        words[i] = line[i];
        i++;
    }
    words[i] = '\0';

    char *p = words;
    while (*p != '\0') {
        while (*p == ' ') p++;
        if (*p == '\0') break;
        if (argc == ARGV_MAX) {
            say("too many arguments\n");
            return 0;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ') p++;
        if (*p == ' ') *p++ = '\0';
    }
    argv[argc] = NULL;
    if (argc == 0) return 0;

    char path[128];
    if (str_has_slash(argv[0])) {
        size_t n = 0;
        while (argv[0][n] != '\0' && n < sizeof(path) - 1) {
            path[n] = argv[0][n];
            n++;
        }
        path[n] = '\0';
    } else {
        const char *prefix = "/bin/";
        size_t n = 0;
        while (prefix[n] != '\0') {
            path[n] = prefix[n];
            n++;
        }
        size_t k = 0;
        while (argv[0][k] != '\0' && n < sizeof(path) - 1) {
            path[n++] = argv[0][k++];
        }
        path[n] = '\0';
    }

    if (helix_spawn_env(path, argv, environ) < 0) {
        say("unknown command: ");
        say(argv[0]);
        say("\n");
    }
    return 0;
}

/* export NAME=VALUE: set a variable for the programs this shell starts. */
static void cmd_export(const char *arg) {
    char name[64];
    size_t n = 0;
    while (arg[n] != '\0' && arg[n] != '=') {
        if (n + 1 >= sizeof(name)) break;
        name[n] = arg[n];
        n++;
    }
    name[n] = '\0';
    if (arg[n] != '=' || n == 0) {
        say("export: usage: export NAME=VALUE\n");
        return;
    }
    if (setenv(name, arg + n + 1, 1) != 0) {
        say("export: could not set ");
        say(name);
        say("\n");
    }
}

/* unset NAME: remove a variable (the name is the first word). */
static void cmd_unset(const char *arg) {
    char name[64];
    size_t n = 0;
    while (arg[n] != '\0' && arg[n] != ' ' && n + 1 < sizeof(name)) {
        name[n] = arg[n];
        n++;
    }
    name[n] = '\0';
    if (n == 0) {
        say("unset: usage: unset NAME\n");
        return;
    }
    unsetenv(name);
}

/* Run one non-empty line. Returns 1 if the shell should exit. */
static int run_line(const char *line) {
    if (str_eq(line, "exit")) return 1;
    if (str_eq(line, "history")) {
        cmd_history();
        return 0;
    }
    if (str_eq(line, "help")) {
        say("commands: write <path> <text>,\n");
        say("          export NAME=VALUE, unset NAME, heap, history, help, exit;\n");
        say("          any other word runs /bin/<word> (echo, cat, ls, env, ...)\n");
        say("Up/Down recall earlier lines; Left/Right/Home/End/Ctrl-A/E/K/U/W edit. As you\n");
        say("type, the likely rest of the line appears in grey after the cursor; Right,\n");
        say("End, Ctrl-E or Tab accepts it.\n");
        return 0;
    }
    if (str_eq(line, "heap")) {
        cmd_heap();
        return 0;
    }
    if (starts_with(line, "export") && line[6] == ' ') {
        cmd_export(line + 7);
        return 0;
    }
    if (starts_with(line, "unset") && line[5] == ' ') {
        cmd_unset(line + 6);
        return 0;
    }
    if (starts_with(line, "write") && line[5] == ' ') {
        /* The path is the next word; the text is the rest of the line. */
        char path[128];
        const char *p = line + 6;
        size_t n = 0;
        while (p[n] != '\0' && p[n] != ' ' && n < sizeof(path) - 1) {
            path[n] = p[n];
            n++;
        }
        path[n] = '\0';
        const char *text = p[n] == ' ' ? p + n + 1 : p + n;
        cmd_write(path, text);
        return 0;
    }
    return run_program(line);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    char line[LINE_MAX];
    names_load();
    linenoiseHistorySetMaxLen(HIST_MAX + 1);
    linenoiseSetHintsCallback(hint_cb);
    linenoiseSetCompletionCallback(completion_cb);
    say("Helix userland shell (ring 3). Type 'help'.\n");
    for (;;) {
        int len = linenoiseRead(line, sizeof(line), "ring3> ");
        if (len > 0) {
            linenoiseHistoryAdd(line);
            if (run_line(line)) break;
        }
    }
    say("left the userland shell\n");
    return 0;
}
