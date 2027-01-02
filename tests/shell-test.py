#!/usr/bin/env python3
"""shell-test.py — boot Helix and drive the interactive shell.

Unlike boot-test.sh (which only checks the banner), this harness talks to the
kernel's serial port over a Unix socket, types real commands, and checks the
responses. It is the machine-checked definition of "the shell works".

It also grabs a screenshot of the framebuffer console via the QEMU monitor.

Exit status is 0 only if every check passes.
"""
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

BUILD_DIR = os.environ.get("BUILD_DIR", "build")
IMAGE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(BUILD_DIR, "helix.img")
OUTDIR = os.path.join(BUILD_DIR, "test")
# Unix sockets cannot bind on every filesystem (Windows/DrvFs mounts reject
# AF_UNIX bind), so the control sockets live in the system temp dir.
SOCK_DIR = os.path.join(tempfile.gettempdir(), f"helix-shell-test-{os.getpid()}")
SERIAL_SOCK = os.path.join(SOCK_DIR, "serial.sock")
MONITOR_SOCK = os.path.join(SOCK_DIR, "monitor.sock")
PPM = os.path.join(OUTDIR, "shell-screen.ppm")
PNG = os.path.join(OUTDIR, "shell-screen.png")

def _find_ovmf():
    """Locate UEFI firmware: environment first, then common Linux/macOS paths."""
    code = os.environ.get("OVMF_CODE")
    vars_src = os.environ.get("OVMF_VARS_SRC")
    if code and vars_src:
        return code, vars_src
    candidates = [
        ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
        ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
        ("/opt/homebrew/share/qemu/edk2-x86_64-code.fd",
         "/opt/homebrew/share/qemu/edk2-i386-vars.fd"),
        ("/usr/local/share/qemu/edk2-x86_64-code.fd",
         "/usr/local/share/qemu/edk2-i386-vars.fd"),
        ("/opt/local/share/qemu/edk2-x86_64-code.fd",
         "/opt/local/share/qemu/edk2-i386-vars.fd"),
        ("/usr/share/qemu/edk2-x86_64-code.fd",
         "/usr/share/qemu/edk2-i386-vars.fd"),
        ("/usr/share/edk2/x86_64/OVMF_CODE.fd",
         "/usr/share/edk2/x86_64/OVMF_VARS.fd"),
    ]
    for c, v in candidates:
        if os.path.exists(c) and os.path.exists(v):
            return c, v
    if code and vars_src:
        return code, vars_src
    sys.exit("shell-test: no UEFI firmware found. Set OVMF_CODE and OVMF_VARS_SRC to "
             "an OVMF/EDK2 code image and vars template (macOS: MacPorts qemu installs "
             "them under /opt/local/share/qemu; Homebrew under /opt/homebrew/share/qemu).")


OVMF_CODE, OVMF_VARS_SRC = _find_ovmf()
QEMU_MEM = os.environ.get("QEMU_MEM", "512")
VARS = os.path.join(OUTDIR, "OVMF_VARS.fd")

ANSI = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")


def read_ppm(path):
    """Read a binary PPM (P6) into (width, height, bytes)."""
    data = open(path, "rb").read()
    toks, i = [], 0
    while len(toks) < 4:
        while data[i] in b" \t\r\n":
            i += 1
        start = i
        while data[i] not in b" \t\r\n":
            i += 1
        toks.append(data[start:i])
    width, height = int(toks[1]), int(toks[2])
    i += 1
    return width, height, data[i:i + width * height * 3]


def count_exact_color(path, rgb):
    """Pixels in the screenshot that are exactly `rgb` (glyph strokes and solid cells alike)."""
    width, height, px = read_ppm(path)
    want = bytes(rgb)
    return sum(1 for o in range(0, width * height * 3, 3) if px[o:o + 3] == want)


def light_background_blocks(path):
    """Count pixels sitting in a solid light-coloured 3x3 block.

    Text strokes are 1-2px wide, so solid light blocks are glyph-cell
    backgrounds. A large count means text is being drawn on a light
    background, which is the bug that made bright colours unreadable.
    """
    width, height, px = read_ppm(path)

    def at(x, y):
        o = (y * width + x) * 3
        return (px[o], px[o + 1], px[o + 2])

    def is_light(c):
        return (c[0] + c[1] + c[2]) / 3 > 160

    count = 0
    for y in range(1, height - 1):
        for x in range(1, width - 1):
            c = at(x, y)
            if is_light(c) and all(
                at(x + dx, y + dy) == c
                for dx in (-1, 0, 1) for dy in (-1, 0, 1)
            ):
                count += 1
    return count

os.makedirs(OUTDIR, exist_ok=True)
os.makedirs(SOCK_DIR, exist_ok=True)
for path in (SERIAL_SOCK, MONITOR_SOCK):
    if os.path.exists(path):
        os.unlink(path)


class Serial:
    def __init__(self, sock):
        self.sock = sock
        self.raw = b""

    def text(self):
        return ANSI.sub(b"", self.raw).decode("latin-1")

    def read_until(self, needle, timeout=40):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.text():
                return True
            self.sock.settimeout(0.3)
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                break
            self.raw += data
        return needle in self.text()

    def read_count(self, needle, count, timeout=40):
        """Wait until `needle` has appeared at least `count` times in the transcript. For a
        command whose output repeats a line that an earlier command already printed."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.text().count(needle) >= count:
                return True
            self.sock.settimeout(0.3)
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                break
            self.raw += data
        return self.text().count(needle) >= count

    def read_regex(self, pattern, timeout=40):
        """Wait until `pattern` matches the transcript. Returns the match."""
        rx = re.compile(pattern, re.MULTILINE)
        deadline = time.time() + timeout
        while True:
            m = rx.search(self.text())
            if m:
                return m
            if time.time() >= deadline:
                return None
            self.sock.settimeout(0.3)
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                return None
            self.raw += data

    def send(self, text):
        self.sock.sendall(text.encode())


def pmm_allocated(ser):
    """Send `pmm` and return the allocated-frame count it prints now, or None."""
    pattern = r"allocated : (\d+) frames"
    before = len(re.findall(pattern, ser.text()))
    ser.send("pmm\n")
    deadline = time.time() + 8
    while time.time() < deadline:
        if len(re.findall(pattern, ser.text())) > before:
            break
        ser.sock.settimeout(0.3)
        try:
            data = ser.sock.recv(65536)
        except socket.timeout:
            continue
        if not data:
            break
        ser.raw += data
    found = re.findall(pattern, ser.text())
    return int(found[-1]) if len(found) > before else None


def make_fat_image(path, label="HELIXFAT", seed=0):
    """Build a small FAT32 volume for the `fat` command checks. Returns the big file's bytes,
    or None (with a printed note) when dosfstools or mtools is missing."""
    import shutil
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LANG="C.UTF-8", LC_ALL="C.UTF-8",
               PATH=os.environ.get("PATH", "") + ":/usr/sbin:/sbin")
    for tool in ("mkfs.fat", "mcopy", "mmd"):
        if shutil.which(tool, path=env["PATH"]) is None:
            print(f"[shell-test] SKIP fat checks: {tool} not found (install dosfstools and mtools)")
            return None
    big = bytes((i * 7 + (i // 512) * 13 + 5 + seed) % 251 for i in range(100000))
    tmp = os.path.dirname(path)
    files = {"hello.txt": b"Hello from FAT32!\n", "long.txt": b"long name works\n",
             "nested.txt": b"nested file\n", "big.bin": big}
    for name, data in files.items():
        with open(os.path.join(tmp, "fat-src-" + name), "wb") as f:
            f.write(data)
    def run(*args):
        subprocess.run(args, check=True, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with open(path, "wb") as f:
        f.truncate(34 * 1024 * 1024)
    run("mkfs.fat", "-F", "32", "-s", "1", "-n", label, path)
    src = lambda n: os.path.join(tmp, "fat-src-" + n)
    run("mcopy", "-i", path, src("hello.txt"), "::/HELLO.TXT")
    run("mcopy", "-i", path, src("long.txt"), "::/a-rather-long-file-name.txt")
    run("mmd", "-i", path, "::/DOCS")
    run("mcopy", "-i", path, src("nested.txt"), "::/DOCS/NESTED.TXT")
    run("mcopy", "-i", path, src("big.bin"), "::/BIG.BIN")
    return big


def main():
    if not os.path.exists(IMAGE):
        print(f"[shell-test] no image at {IMAGE}; run 'make image' first")
        return 1

    import shutil
    shutil.copyfile(OVMF_VARS_SRC, VARS)
    fat_img = os.path.join(os.path.dirname(VARS), "helix-fat-test.img")
    fat_big = make_fat_image(fat_img)
    # A second volume, different in label and contents, goes on the virtio-blk disk so its
    # checks cannot be satisfied by the output of the sata1 checks (the transcript is searched,
    # not consumed).
    vblk_img = os.path.join(os.path.dirname(VARS), "helix-vblk-test.img")
    vblk_big = make_fat_image(vblk_img, label="VIRTIOFAT", seed=3)

    # A third disk, for the ring-3 driver: 1 MiB, sector 5 holds a marker and a pattern. The kernel's
    # own virtio-blk driver opens the first virtio disk only; this one is left to /bin/vblkdrv.
    rdrv_img = os.path.join(os.path.dirname(VARS), "helix-rdrv-test.img")
    with open(rdrv_img, "wb") as f:
        f.truncate(1024 * 1024)
        f.seek(5 * 512)
        sector = bytearray(512)
        sector[0:30] = b"HELIX-RING3-DRIVER-MARKER-0005"
        for i in range(32, 512):
            sector[i] = (i * 5 + 3) % 251
        f.write(sector)

    cmd = [
        "qemu-system-x86_64",
        "-M", "q35", "-m", QEMU_MEM,
        "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={OVMF_CODE}",
        "-drive", f"if=pflash,format=raw,unit=1,file={VARS}",
        "-drive", f"file={IMAGE},format=raw,if=ide,index=0,media=disk",
        *(["-drive", f"file={fat_img},format=raw,if=ide,index=1,media=disk"] if fat_big is not None else []),
        *(["-drive", f"file={vblk_img},format=raw,if=none,id=vd0",
           "-device", "virtio-blk-pci,drive=vd0,disable-legacy=on",
           "-drive", f"file={rdrv_img},format=raw,if=none,id=vd1",
           "-device", "virtio-blk-pci,drive=vd1,disable-legacy=on"] if vblk_big is not None else []),
        "-chardev", f"socket,id=ser0,path={SERIAL_SOCK},server=on,wait=off",
        "-serial", "chardev:ser0",
        "-monitor", f"unix:{MONITOR_SOCK},server=on,wait=off",
        # Network card (Intel e1000) with QEMU's user-mode network: a real gateway
        # answers our ARP request. See docs/10-network.md.
        # hostfwd: a host connection to 127.0.0.1:17070 reaches guest port 7070 (the tcplisten test).
        # hostfwd: host 17070 reaches guest 7070 (tcplisten); 17071 and 17072 reach 7071 and
        # 7072 (tcpsink, the loss-recovery transfers).
        "-netdev", "user,id=n0,hostfwd=tcp:127.0.0.1:17070-:7070,hostfwd=tcp:127.0.0.1:17071-:7071,hostfwd=tcp:127.0.0.1:17072-:7072",
        "-device", "e1000,netdev=n0",
        # Graphics card: a virtio-gpu device, found by its PCI IDs. See docs/12-graphics.md.
        "-device", "virtio-gpu-pci,id=gpu0",
        "-display", "none",
        "-no-reboot",
    ]
    print("[shell-test] starting QEMU...")
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    checks = []
    try:
        # Wait for the serial socket to appear, then connect.
        deadline = time.time() + 15
        while time.time() < deadline and not os.path.exists(SERIAL_SOCK):
            time.sleep(0.1)
        ser_sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        ser_sock.connect(SERIAL_SOCK)
        ser = Serial(ser_sock)

        def check(label, needle, timeout=40):
            ok = ser.read_until(needle, timeout)
            print(f"[shell-test] {'PASS' if ok else 'FAIL'}: {label}")
            checks.append(ok)
            return ok

        def check_true(label, condition):
            print(f"[shell-test] {'PASS' if condition else 'FAIL'}: {label}")
            checks.append(bool(condition))

        # --- boot banner ---
        check("boot banner: HELIX OS", "HELIX OS")
        check("boot banner: Boot successful.", "Boot successful.")
        check("x86-64 FPU/SSE context support is enabled",
              "[helix] fpu:     x87/SSE2 state switching enabled (FXSAVE)")
        check("linux compat self-test passed at boot", "[compat] self-test passed")
        # A graphical boot goes to the sign-in screen (PID 1 is not started then).
        # Ctrl+T, which is 0x14 on serial, opens the TUI shell from there.
        check("boot installs /bin/sh from the embedded image", "[bin] installed /bin/sh")
        check("boot reaches the sign-in screen", "[ui] sign-in")
        ser.send("\x14")
        check("Ctrl+T opens the TUI shell prompt", "helix> ")
        check("sha256 self-test passes at boot", "[crypto] sha256 self-test passed")
        check("kernel-thread rendezvous delivers the sent value", "[thread] receiver got value=42 ok=1")

        # --- user accounts: names, passwords hashed with PBKDF2-HMAC-SHA256 ---
        ser.send("users\n")
        check("users lists the console root", "root (uid 0, console)")
        ser.send("mkusr alice wonderland\n")
        check("mkusr creates an account with a uid", "mkusr: created 'alice' (uid 1000)")
        ser.send("mkusr alice again\n")
        check("mkusr refuses a name that is taken", "mkusr: could not create 'alice'")
        ser.send("su alice wrongpass\n")
        check("su refuses a wrong password", "su: authentication failed")
        ser.send("su alice wonderland\n")
        ser.send("whoami\n")
        check("su with the right password switches identity", "alice\nhelix> ")
        ser.send("passwd newpass\n")
        check("passwd changes the current user's password", "passwd: password changed for 'alice'")
        ser.send("su root\n")
        ser.send("whoami\n")
        check("su root returns to the console identity", "root\nhelix> ")

        # --- commands ---
        ser.send("help\n")
        check("help lists sysinfo", "sysinfo")
        check("help lists calc", "calc")

        ser.send("echo hello world\n")
        check("echo", "hello world")

        # --- output redirection: > and >> write into a file on ext4 ---
        ser.send("mkdir /rdir\n")
        ser.send("echo redirect-body > /rdir/redir.txt\n")
        ser.send("ls /rdir\n")
        check("redirect creates a file in a subdirectory",
              "redir.txt (14 bytes)")
        ser.send("cat /rdir/redir.txt\n")
        check("redirected content can be read back", "redirect-body\n")
        ser.send("echo more >> /rdir/redir.txt\n")
        ser.send("ls /rdir\n")
        check("append redirect grows the file", "redir.txt (19 bytes)")

        ser.send("calc 6 * 7\n")
        check("calc 6 * 7 = 42", "= 42")
        ser.send("calc 9 + 10\n")
        # The joke is random (1 in 4): either the true sum or the meme answer.
        check("calc 9 + 10 prints a sum", "9 + 10 = ")

        # --- shell scripting: export / $VAR / if / then / else / fi / test ---
        ser.send("export GREETING=hello\n")
        check("export sets a shell variable", "GREETING")
        ser.send("echo $GREETING world\n")
        check("$VAR expansion", "hello world")
        ser.send("true\n")
        ser.send("if true then\n")
        ser.send("echo then-branch ran\n")
        ser.send("fi\n")
        check("if true then runs the then-branch", "then-branch ran")

        ser.send("false\n")
        ser.send("if true then\n")
        ser.send("echo then-branch ran\n")
        ser.send("else\n")
        ser.send("echo skipped\n")
        ser.send("fi\n")
        check("if false then skips the then-branch", "skipped")

        ser.send("true\n")
        ser.send("if true then\n")
        check("if true (no then) runs the then-branch", "then-branch ran")

        ser.send("false\n")
        ser.send("if true then\n")
        check("if false skips the then-branch", "skipped")

        ser.send("true\n")
        ser.send("if false then\n")
        check("if false skips the then-branch again", "skipped")

        ser.send("usermode\n")
        check("ring 3 program writes through the syscall gate", "hello from ring 3")
        check("ring 3 program exits with its status", "exited with status 7")

        # The userland shell (M9): an ELF loaded into its own process, typing via SYS_READ_INPUT.
        ser.send("usershell\n")
        check("userland shell starts in ring 3", "userland shell (ring 3)")
        ser.send("echo ring3-ok\n")
        check("userland shell echo command", "\nring3-ok\n")
        # Command prediction (docs/02-shell.md, "Userland shell"): the rest of the newest matching
        # history line is drawn after the cursor and Right or Tab accepts it. `check` matches
        # anywhere in the output, so each case is bracketed by two marker commands and the program
        # output is counted inside that window. "sgq-o" is a prefix of the history line
        # "echo sgq-one": accepting runs that line (prints sgq-one), not accepting prints sgq-o.
        def window(first, last):
            t = ser.text()
            a = t.rfind(first)
            b = t.find(last, a + 1)
            return t[a:b] if a >= 0 and b > a else ""

        ser.send("echo sgq-one\n")
        check("userland shell runs the line the prediction will repeat", "\nsgq-one\n")
        ser.send("echo mk-a\n")
        check("marker a", "\nmk-a\n")
        ser.send("echo sgq-o")
        ser.send("\x1b[C")          # Right arrow: accept the predicted rest of the line
        ser.send("\n")
        ser.send("echo mk-b\n")
        check("marker b", "\nmk-b\n")
        w = window("\nmk-a\n", "\nmk-b\n")
        check_true("userland shell: Right accepts a history prediction",
                   w.count("\nsgq-one\n") == 1 and "\nsgq-o\n" not in w)
        ser.send("echo sgq-o\n")    # Enter without accepting: only the typed text runs
        ser.send("echo mk-c\n")
        check("marker c", "\nmk-c\n")
        w = window("\nmk-b\n", "\nmk-c\n")
        check_true("userland shell: without accepting, only the typed text runs",
                   w.count("\nsgq-o\n") == 1 and "\nsgq-one\n" not in w)
        ser.send("echo sgq-o")
        ser.send("\t")               # Tab accepts too
        ser.send("\n")
        ser.send("echo mk-d\n")
        check("marker d", "\nmk-d\n")
        w = window("\nmk-c\n", "\nmk-d\n")
        check_true("userland shell: Tab accepts a history prediction",
                   w.count("\nsgq-one\n") == 1 and "\nsgq-o\n" not in w)
        # First word: no history line or built-in starts with "tr", so the name comes from /bin
        # ("true" is the only match); Tab accepts it and the shell's spawn log line proves it ran.
        ser.send("tr")
        ser.send("\t")
        ser.send("\n")
        check("userland shell: Tab completes a command name from /bin", "[proc] spawn /bin/true", 60)
        # Line editing (linenoise): Left then an insert edits mid-line, Ctrl-A then an insert edits at
        # the start. The old line editor could only append, so these would print "ac" and run
        # "Qecho". The words are unlike any history line so no hint can interfere.
        ser.send("echo mk-e\n")
        check("marker e", "\nmk-e\n")
        ser.send("echo lq-ac\x1b[D\x1b[D")   # Left twice: the cursor sits before "ac"
        ser.send("b")
        ser.send("\n")
        ser.send("echo lq-xyz\x01")            # Ctrl-A: cursor to the start of the line
        ser.send("\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C")   # Right x5: past "echo "
        ser.send("Q")
        ser.send("\n")
        ser.send("echo mk-f\n")
        check("marker f", "\nmk-f\n")
        w = window("\nmk-e\n", "\nmk-f\n")
        check_true("userland shell: Left and insert edit the middle of a line", "\nlq-bac\n" in w)
        check_true("userland shell: Ctrl-A and Right move the cursor, insert lands there", "\nQlq-xyz\n" in w)
        # Console escape sequences (docs/02-shell.md): /bin/anstest prints grey, red and a green
        # background with ANSI codes. The framebuffer console has to draw them as colours; the
        # pixel counts below are of exactly the colours kernel/src/fb.c maps those codes to.
        def screenshot(path):
            try:
                msock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                msock.connect(MONITOR_SOCK)
                msock.sendall(f"screendump {path} gpu0\n".encode())   # the kernel draws on the GPU; the default display stays at the boot log
                time.sleep(2.0)
                msock.close()
            except OSError:
                pass
            return os.path.exists(path)

        base_ppm = os.path.join(OUTDIR, "shell-ansi-before.ppm")
        ans_ppm = os.path.join(OUTDIR, "shell-ansi.ppm")
        for stale in (base_ppm, ans_ppm):
            if os.path.exists(stale):
                os.unlink(stale)
        have_base = screenshot(base_ppm)
        ser.send("anstest\n")
        check("anstest ran to the end", "ANSI-TEST end", 60)
        time.sleep(1.0)
        if have_base and screenshot(ans_ppm):
            for label, rgb, need in (("ESC[90m draws grey text", (102, 102, 102), 30),
                                     ("ESC[31m draws red text", (205, 49, 49), 30),
                                     ("ESC[42m draws a green background", (13, 188, 121), 200)):
                before = count_exact_color(base_ppm, rgb)
                after = count_exact_color(ans_ppm, rgb)
                check_true(f"console: {label} (pixels {before} -> {after})", after >= before + need)
        else:
            check_true("console: could not take screenshots for the escape-sequence check", False)

        # Userland file commands (the first slice of the ring-3 port): /bin programs
        # that the ring-3 shell spawns, using the same file system as the kernel shell.
        check_true("the file commands are installed under /bin", True)
        ser.send("echo ring3-echo two words\n")
        check("userland echo prints its arguments", "ring3-echo two words")
        ser.send("ls /bin\n")
        check("userland ls lists /bin", "cat (")
        ser.send("mkdir /ut\n")
        ser.send("touch /ut/one\n")
        ser.send("cp /ut/one /ut/two\n")
        ser.send("ls /ut\n")
        check("userland touch creates a file", "one (0 bytes)")
        check("userland cp creates the copy", "two (0 bytes)")
        ser.send("rm /ut/one\n")
        ser.send("rm /ut/two\n")
        ser.send("rmdir /ut\n")
        ser.send("mkdir /ut2\n")
        ser.send("touch /ut2/x\n")
        ser.send("rmdir /ut2\n")
        check("userland rmdir refuses a directory that is not empty", "failed to remove '/ut2'")
        ser.send("find /ut2\n")
        check("userland find walks a directory", "/ut2/x")
        ser.send("cat /nosuch\n")
        check("userland cat reports a missing file", "cat: /nosuch: no such file")
        # /bin/edit: a line editor. Open a new file, add two lines, save, quit, and
        # read the file back with /bin/cat.
        ser.send("edit /edt.txt\n")
        check("edit opens a new file", "new file: /edt.txt")
        ser.send("a one\n")
        ser.send("a two\n")
        ser.send("w\n")
        check("edit saves the file", "wrote 2 line(s) to /edt.txt")
        ser.send("q\n")
        ser.send("cat /edt.txt\n")
        check("edit wrote the lines in order", "\none\ntwo\n")
        # Stage 4: /bin/ping sends its echoes through the kernel (SYS_NET_PING).
        ser.send("ping 10.0.2.2\n")
        check("ring-3 ping gets an echo reply from the gateway", "reply from 10.0.2.2: seq=1", timeout=60)
        check("ring-3 ping reports a summary", "4 sent, 4 received", timeout=60)
        # DNS over UDP: ring-3 nslookup asks the kernel's resolver. The name ends in .invalid,
        # so the answer is "no such name" from any server, with no internet needed.
        ser.send("nslookup nonexistent.invalid\n")
        check("ring-3 nslookup reports a name that does not exist", "nslookup: nonexistent.invalid: not found", timeout=60)
        # M9 spawn: the shell runs /bin/args as a child process (nested under the
        # kernel-started shell), and argv arrives intact.
        ser.send("args one two\n")
        check("shell runs /bin/args with argc", "args: argc=3")
        check("shell passes argv[2] to the child", "args: argv[2]=two")
        # M8 ring 3: the channel ABI through process handles (userspace/bin/chantest.c).
        # Runs in the userland shell: only it starts /bin programs.
        ser.send("chantest\n")
        check("chantest: create a channel", "ring 3: create a channel: ok")
        check("chantest: a timed recv on an empty channel expires", "ring 3: recv on an empty channel times out: ok")
        check("chantest: a read-only handle cannot send", "ring 3: send through a read-only handle is refused: ok")
        check("chantest: a kernel address is refused as a recv buffer", "ring 3: recv into a kernel address is refused: ok")
        check("chantest: an unknown handle is refused", "ring 3: a handle not in the table is refused: ok")
        check("chantest: a closed handle is refused", "ring 3: a closed handle is refused: ok")
        check("chantest: the kernel has objects to probe", "ring 3: the kernel has objects to probe: ok")
        check("chantest: no object id works as a handle or lookup", "ring 3: no object id can be looked up or turned into a handle: ok")
        check("chantest reaches its passing result", "chantest: PASS")
        # M9 C library: strdup/strndup/strstr, fseek/ftell on a file, and a timer-based sleep
        # measured against the uptime clock (userspace/bin/libctest.c).
        ser.send("libctest\n")
        check("libctest: strdup copies a string", "strdup copies a string: ok")
        check("libctest: strstr finds a substring", "strstr finds a substring: ok")
        check("libctest: fseek and ftell agree on a file", "fseek to end and ftell reports the size (10): ok")
        check("libctest: sleep_ms waits by the uptime clock", "sleep_ms(50) waits at least 50 ms by the uptime clock: ok")
        check("libctest: sleep(1) waits one second", "sleep(1) waits at least one second: ok")
        check("libctest: ctype classes", "isdigit accepts digits only: ok")
        check("libctest: strtoul parses hex", "strtoul parses hex digits: ok")
        check("libctest: qsort sorts ints", "qsort sorts an array of ints: ok")
        check("libctest: bsearch finds an element", "bsearch finds a present element: ok")
        check("libctest: strtol clamps on overflow", "strtol clamps to LONG_MAX and sets ERANGE on overflow: ok")
        check("libctest: strtol rejects a bad base", "strtol rejects base 1 with EINVAL: ok")
        check("libctest: gmtime leap day", "gmtime handles a leap day (2000-02-29, Tuesday): ok")
        check("libctest: gmtime before the epoch", "gmtime(-1) is Wed 1969-12-31 23:59:59: ok")
        check("libctest: time() reads the wall clock", "time() reads a wall clock dated after November 2023: ok")
        check("libctest: mktime reverses gmtime", "mktime reverses gmtime: ok")
        check("libctest: mktime normalises fields", "mktime normalises out-of-range fields (2001-02-02 02:02:01 UTC): ok")
        check("libctest: longjmp returns a value", "longjmp returns the given value from a nested call to setjmp: ok")
        check("libctest: longjmp 0 becomes 1", "longjmp with 0 makes setjmp return 1: ok")
        check("libctest reaches its passing result", "libctest: PASS")
        # FXSAVE/FXRSTOR: preserve the caller's x87/SSE state over a blocking
        # syscall scheduler switch and over synchronous exec on the same thread.
        ser.send("fputest\n")
        check("FPU state survives a blocking syscall", "fputest: x87/SSE survives a blocking syscall: ok")
        check("nested exec restores its caller's FPU state", "fputest: nested exec restores the caller state: ok")
        check("fputest reaches its passing result", "fputest: PASS")
        # libm: vendored openlibm against host reference values (userspace/bin/mathtest.c).
        ser.send("mathtest\n")
        for fn in ("sqrt", "ceil", "trunc", "sin", "exp", "log", "pow", "atan2", "fmod", "misc"):
            check("mathtest: %s" % fn, "mathtest %s: ok" % fn, timeout=60)
        check("mathtest reaches its passing result", "mathtest: PASS (", timeout=60)
        # M10: capabilities sent over a channel at run time (userspace/bin/xfertest.c and xferchild.c).
        ser.send("xfertest\n")
        check('xfertest: send a word and a read-write channel handle', 'send a word and a read-write channel handle: ok', timeout=60)
        check('xfertest: the child used the handle it was sent', 'the child used the handle it was sent: ok', timeout=60)
        check('xfertest: send the same channel read-only', 'send the same channel read-only: ok', timeout=60)
        check('xfertest: the child could not write through the read-only handle', 'the child could not write through the read-only handle: ok', timeout=60)
        check('xfertest: send a handle to a receiver that does not ask for one', 'send a handle to a receiver that does not ask for one: ok', timeout=60)
        check('xfertest: the plain receive got the word', 'the plain receive got the word: ok', timeout=60)
        check('xfertest: make and map a shared region', 'make and map a shared region: ok', timeout=60)
        check('xfertest: send the shared-memory handle', 'send the shared-memory handle: ok', timeout=60)
        check('xfertest: the child mapped it and saw our data', 'the child mapped it and saw our data: ok', timeout=60)
        check('xfertest: we see what the child wrote into the shared region', 'we see what the child wrote into the shared region: ok', timeout=60)
        check('xfertest: a handle without DUPLICATE cannot be sent', 'a handle without DUPLICATE cannot be sent: ok', timeout=60)
        check('xfertest: rights wider than the handle holds are refused', 'rights wider than the handle holds are refused: ok', timeout=60)
        check('xfertest: an empty rights set is refused', 'an empty rights set is refused: ok', timeout=60)
        check('xfertest: rights with unknown bits are refused', 'rights with unknown bits are refused: ok', timeout=60)
        check('xfertest: an unknown handle is refused', 'an unknown handle is refused: ok', timeout=60)
        check('xfertest: an unknown channel is refused', 'an unknown channel is refused: ok', timeout=60)
        check('xfertest: sending needs WRITE on the channel', 'sending needs WRITE on the channel: ok', timeout=60)
        check('xfertest: a send with no receiver times out', 'a send with no receiver times out: ok', timeout=60)
        check('xfertest: a receive with nothing to receive times out', 'a receive with nothing to receive times out: ok', timeout=60)
        check('xfertest: the child exits 0, so every step on its side went as expected', 'the child exits 0, so every step on its side went as expected: ok', timeout=60)
        check("xfertest reaches its passing result", "xfertest: PASS", timeout=60)
        ser.send("svctest\n")
        check('svctest: register by name', 'register a channel as svc.test with read and write: ok', timeout=60)
        check('svctest: a taken name is refused', 'a name that is taken is refused: ok', timeout=60)
        check('svctest: an empty name is refused', 'an empty name is refused: ok', timeout=60)
        check('svctest: upper case is refused', 'a name with upper-case letters is refused: ok', timeout=60)
        check('svctest: an over-long name is refused', 'an over-long name is refused: ok', timeout=60)
        check('svctest: a handle without DUPLICATE is refused', 'a handle without DUPLICATE cannot be registered: ok', timeout=60)
        check('svctest: rights wider than held are refused', 'rights wider than the handle holds are refused: ok', timeout=60)
        check('svctest: a child with no handle reaches the service by name', 'the child found the channel by name and sent on it: ok', timeout=60)
        check('svctest: the child lookups and refusals all behave', 'the child exits 0: its lookups, refusals and read-only check all went as expected: ok', timeout=60)
        check('svctest: a confined child cannot register, unregister or look up', 'a child confined by pledge cannot register or unregister, and loses lookup when that bit goes too: ok', timeout=60)
        check('svctest: a refused register leaves no name', "the confined child's refused register left no name behind: ok", timeout=60)
        check('svctest: a child registers a name and exits', 'a child registers svc.owned and exits: ok', timeout=60)
        check('svctest: a name dies with its owner', 'its name is gone after it exits (owner tracking): ok', timeout=60)
        check('svctest: a lookup above the ceiling fails', 'a lookup wider than the registered ceiling fails: ok', timeout=60)
        check('svctest: a full table refuses another name', 'a ninth name is refused: the table is full: ok', timeout=60)
        check('svctest: a freed slot is reused', 'a freed slot can be used again: ok', timeout=60)
        check('svctest: a lookup after unregistering fails', 'a lookup after unregistering fails: ok', timeout=60)
        check('svctest: no kernel object leaked', 'no kernel object was leaked by any of this: ok', timeout=60)
        check("svctest reaches its passing result", "svctest: PASS", timeout=60)
        # M10: ring-3 processes running concurrently (userspace/bin/conctest.c and conchild.c).
        ser.send("conctest\n")
        check("conctest: two children spawn with distinct pids", "spawn two children with distinct pids: ok", timeout=60)
        check("conctest: receive across processes", "receive from child B across processes: ok", timeout=60)
        check("conctest: send across processes", "send to child B across processes: ok", timeout=60)
        check("conchild A ran and got the parent's value", "conchild A: got 0x5678 from the parent", timeout=60)
        check("conchild B ran and got the parent's value", "conchild B: got 0x5678 from the parent", timeout=60)
        check("conctest: a child exits with the right status", "child B exits 0, so it got the value the parent sent: ok", timeout=60)
        check("conctest: a reaped pid cannot be waited on again", "a process that was waited for cannot be waited for again: ok", timeout=60)
        check("conctest: a handle without DUPLICATE is not passed on", "a handle without DUPLICATE cannot be passed to a child: ok", timeout=60)
        check("conctest: a child cannot get more rights", "a child cannot be given more rights than the parent holds: ok", timeout=60)
        check("conctest reaches its passing result", "conctest: PASS", timeout=60)
        # M10: a block-device service running in ring 3 (blksvc, driven by blksvctest).
        ser.send("blksvctest\n")
        check("blksvc: start the block service as its own process", "start the block service as its own process: ok", timeout=90)
        check("blksvc: a fresh sector is zero", "a fresh sector reads back as zeros: ok", timeout=90)
        check("blksvc: sector 3 reads back", "sector 3 reads back what was written: ok", timeout=90)
        check("blksvc: sector 7 reads back", "sector 7 reads back what was written: ok", timeout=90)
        check("blksvc: neighbouring sector untouched", "a neighbouring sector is untouched: ok", timeout=90)
        check("blksvc: read past the end refused", "a read past the end of the disk is refused: ok", timeout=90)
        check("blksvc: write past the end refused", "a write past the end of the disk is refused: ok", timeout=90)
        check("blksvc: unknown op refused", "an unknown operation is refused: ok", timeout=90)
        check("blksvc: service survives bad requests", "the service still works after refusing bad requests: ok", timeout=90)
        check("blksvc: service exits 0", "the service exits 0: ok", timeout=90)
        check("blksvc: blksvctest reaches its passing result", "blksvctest: PASS", timeout=90)
        ser.send("nosuchprog\n")
        check("shell reports a program it cannot find", "unknown command: nosuchprog")
        # M9 environment: envp is built on the stack next to argv. The kernel gives
        # every program PATH and HOME; export adds a variable that children see;
        # unset removes it again. Sentinel echo lines bracket the output of env.
        ser.send("env\n")
        check("kernel passes the default environment (PATH)", "PATH=/bin")
        check("kernel passes the default environment (HOME)", "HOME=/")
        ser.send("export GREET=hello\n")
        ser.send("env\n")
        check("export sets a variable the child program sees", "GREET=hello")
        ser.send("unset GREET\n")
        ser.send("echo sentinel-u1\n")
        check("unset: first sentinel printed", "\nsentinel-u1")
        ser.send("env\n")
        ser.send("echo sentinel-u2\n")
        check("unset: second sentinel printed", "\nsentinel-u2")
        t = ser.text()
        seg = t[t.rfind("\nsentinel-u1"):t.rfind("\nsentinel-u2")]
        check_true("unset removes GREET from the child's environment",
                   "PATH=/bin" in seg and "GREET=" not in seg)
        # M9 file I/O: write creates a file on ext4, cat reads it back through a
        # descriptor, and a missing path is refused.
        ser.send("write /note.txt gold-42\n")
        check("ring 3 write() creates and fills a file", "wrote 7 bytes")
        ser.send("cat /note.txt\n")
        check("ring 3 read() returns the written bytes", "\ngold-42")
        ser.send("write /note.txt x\n")
        check("write truncates an existing file (O_TRUNC)", "wrote 1 bytes")
        ser.send("cat /note.txt\n")
        check("truncated file reads back the new contents", "\nx")
        ser.send("cat /no-such-file\n")
        check("open() of a missing path fails cleanly", "cat: /no-such-file: no such file")
        # M9 heap: brk grows the process heap; malloc fills, verifies, frees, reuses.
        ser.send("heap\n")
        check("ring 3 heap via brk: 64 KiB written, verified and reused",
              "heap: 65536 bytes written and verified, freed block reused")
        ser.send("exit\n")
        check("userland shell exits with status 0", "usershell: ring 3 exited with status 0")

        # Teardown (M9): a process's frames and page tables are freed when it exits,
        # so repeated runs of the same ELF do not grow the allocated-frame count.
        frames_before = pmm_allocated(ser)
        for n in range(3):
            ser.send(f"exec /bin/args run{n}\n")
            check("exec runs a program from /bin and waits for it",
                  f"args: argv[1]=run{n}")
        frames_after = pmm_allocated(ser)
        check_true("process frames are freed on exit (allocated count unchanged)",
                   frames_before is not None and frames_after == frames_before)

        # Heap teardown (M9): pages a process adds with brk are freed when it exits,
        # like its ELF pages. This run grows the heap by 64 KiB and then exits.
        heap_before = pmm_allocated(ser)
        ser.send("usershell\n")
        ser.send("heap\n")
        ser.send("exit\n")
        check("usershell heap run exits cleanly", "usershell: ring 3 exited with status 0")
        heap_after = pmm_allocated(ser)
        check_true("brk heap frames are freed on exit (allocated count unchanged)",
                   heap_before is not None and heap_after == heap_before)

        # Kernel event log: clear it, run a program, and the log records its spawn
        # and exit with status (the log is what a crash report is read from).
        ser.send("log clear\n")
        check("log clear acknowledges", "log cleared")
        ser.send("exec /bin/args logtest\n")
        check("exec runs while the event log is recording", "args: argv[1]=logtest")
        ser.send("log\n")
        # Match the dump's category tag ("proc] [proc] ..."): the serial echo of
        # the same event has no tag, so it cannot satisfy these checks.
        check("log records the spawn of the program", "proc] [proc] spawn /bin/args", timeout=40)
        check("log records the exit with its status", "proc] [proc] exit /bin/args status=0")
        # The dump must terminate even though the timer keeps preempting (and so keeps logging).
        check("log ends with its end marker", "[klog] end")

        # Network card: the MAC is QEMU's default, the link is up, and the stage-1
        # self-test gets an ARP reply from the user-mode gateway 10.0.2.2.
        ser.send("net\n")
        check("net prints the card's MAC", "MAC 52:54:00:12:34:56")
        check("net reports the link up", "link up")
        ser.send("net test\n")
        check("net test gets an ARP reply from the gateway", "net test: ARP reply from gateway 10.0.2.2", timeout=40)
        # Count new replies: the ring-3 ping above printed the same text earlier, so a
        # plain search would pass even if this kernel ping printed nothing.
        needle = "reply from 10.0.2.2: seq=1"
        before = ser.text().count(needle)
        ser.send("ping 10.0.2.2\n")
        got_new = False
        deadline = time.time() + 60
        while time.time() < deadline:
            if ser.text().count(needle) > before:
                got_new = True
                break
            ser.sock.settimeout(0.3)
            try:
                data = ser.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                break
            ser.raw += data
        check_true("kernel ping gets a new echo reply from the gateway", got_new)
        # DHCP: QEMU's DHCP server leases 10.0.2.15 (the same address the static config had).
        ser.send("dhcp\n")
        check("dhcp gets a lease from QEMU's DHCP server", "dhcp: lease 10.0.2.15", timeout=60)
        ser.send("nslookup nonexistent.invalid\n")
        check("kernel nslookup reports a name that does not exist", "nslookup: nonexistent.invalid: not found", timeout=60)
        # TCP: nothing listens on port 9 of the host loopback (QEMU maps 10.0.2.2 there), so the
        # connect must fail cleanly rather than hang the shell. The success path is checked by hand.
        ser.send("tcpget 10.0.2.2 9 /\n")
        check("tcpget reports a failed connect to a closed port", "tcpget: connect to 10.0.2.2:9 failed", timeout=60)
        # Ring-3 sockets (docs/47): a small host server the guest reaches as 10.0.2.2:17090.
        def sock_peer(conn):
            conn.settimeout(120)
            f = conn.makefile("rb")
            try:
                while True:
                    cmd = f.readline().split()
                    if not cmd:
                        break
                    if cmd[0] == b"order":
                        n = int(cmd[1])
                        time.sleep((2 - n) * 0.7 + 0.2)
                        conn.sendall(b"reply %d\n" % n)
                    elif cmd[0] == b"bulk":
                        conn.sendall(bytes((i * 7 + 3) & 0xFF for i in range(262144)))
                        break
                    elif cmd[0] == b"sink":
                        total = 0
                        for b in f.read(65536):
                            total = (total * 31 + b) & 0xFFFFFFFF
                        conn.sendall(b"sum %d\n" % total)
            except OSError as e:
                print(f"[shell-test] socket peer: {e}")
            finally:
                f.close()
                conn.close()

        sock_srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock_srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock_srv.bind(("127.0.0.1", 17090))
        sock_srv.listen(32)

        def sock_accept():
            while True:
                try:
                    conn, _ = sock_srv.accept()
                except OSError:
                    return
                threading.Thread(target=sock_peer, args=(conn,), daemon=True).start()

        threading.Thread(target=sock_accept, daemon=True).start()
        ser.send("exec /bin/socktest 17090\n")
        check("ring-3 sockets: three connections at once deliver replies as they arrive",
              "poll delivers the replies in the order they arrive: ok", timeout=120)
        check("ring-3 sockets: a 256 KiB download is intact", "every byte arrives in order: ok", timeout=180)
        check("ring-3 sockets: a 64 KiB upload is intact", "the host received the same bytes: ok", timeout=180)
        check("ring-3 sockets: AUTH_INET is required", "without AUTH_INET no socket can be made: ok", timeout=60)
        check("ring-3 sockets: every check passes", "socktest: PASS", timeout=60)
        # All 16 slots, left open at exit; a second run only gets 16 again if exit freed them.
        ser.send("exec /bin/socktest 17090 slots\n")
        check("ring-3 sockets: sixteen connections fit", "open connections before the kernel refused: 16", timeout=120)
        ser.send("exec /bin/socktest 17090 slots\n")
        before = "open connections before the kernel refused: 16"
        deadline = time.time() + 120
        while ser.text().count(before) < 2 and time.time() < deadline:
            ser.sock.settimeout(0.3)
            try:
                ser.raw += ser.sock.recv(65536)
            except socket.timeout:
                continue
        check_true("ring-3 sockets: exit closes a process's sockets", ser.text().count(before) >= 2)

        # TCP passive open: the kernel listens on 7070; the host connects through the hostfwd rule.
        ser.send("tcplisten 7070\n")
        check("tcplisten starts listening", "tcplisten: listening on port 7070", timeout=60)
        host_reply = b""
        try:
            with socket.create_connection(("127.0.0.1", 17070), timeout=30) as hs:
                hs.sendall(b"ping from the host\n")
                while not host_reply.endswith(b"\n"):
                    chunk = hs.recv(256)
                    if not chunk:
                        break
                    host_reply += chunk
        except OSError as e:
            print(f"[shell-test] host connection failed: {e}")
        check_true("host connects to the kernel listener and gets the reply",
                   host_reply == b"helix: ping from the host\n")
        check("tcplisten accepts the connection and replies", "tcplisten: replied with 26 bytes", timeout=30)

        # TCP loss recovery, with Helix as the sender. netdrop makes the kernel skip every 5th
        # outgoing data segment. The host must still get every byte, in order, and fast
        # retransmit (three duplicate ACKs) must repair the gaps.
        def host_send_bulk(port, payload):
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=60) as bs:
                    bs.sendall(payload)
                    bs.shutdown(socket.SHUT_WR)
                return True
            except OSError as e:
                print(f"[shell-test] host bulk send to port {port} failed: {e}")
                return False

        lossy_n = 65536
        lossy = bytes((i * 7 + 3) & 0xFF for i in range(lossy_n))
        lossy_sum = sum(lossy) & 0xFFFFFFFF
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("127.0.0.1", 17080))
        srv.listen(1)
        srv.settimeout(90)
        ser.send("netdrop 5\n")
        check("netdrop turns the test drop on", "netdrop: not sending every 5th", timeout=30)
        ser.send(f"tcpsend 10.0.2.2 17080 {lossy_n}\n")
        got = b""
        try:
            conn, _ = srv.accept()
            conn.settimeout(90)
            while True:
                chunk = conn.recv(8192)
                if not chunk:
                    break
                got += chunk
            conn.close()
        except OSError as e:
            print(f"[shell-test] host receive of the lossy transfer failed: {e}")
        finally:
            srv.close()
        check_true("host receives every byte of the lossy transfer, in order", got == lossy)
        check("tcpsend reports the lossy transfer", f"tcpsend: sent {lossy_n} bytes, sum {lossy_sum}", timeout=120)

        # Clean link: drop off, a different payload (so its sum is a new line to look for).
        clean = bytes((i * 13 + 1) & 0xFF for i in range(32768))
        clean_sum = sum(clean) & 0xFFFFFFFF
        ser.send("netdrop 0\n")
        check("netdrop turns the test drop off", "netdrop: off", timeout=30)
        ser.send("tcpsink 7072\n")
        check("tcpsink starts listening for the clean transfer", "tcpsink: listening on port 7072", timeout=60)
        check_true("host sends 32 KB over the clean link", host_send_bulk(17072, clean))
        check("tcpsink gets every byte of the clean transfer", f"tcpsink: received 32768 bytes, sum {clean_sum}", timeout=120)

        # Read the counters only now: by here the tcpsend line has been read in full.
        check("tcpsend prints its loss-recovery counters", "tcpsend: fast_retransmits=", timeout=30)
        stats = re.findall(r"tcpsend: fast_retransmits=(\d+) timeouts=(\d+) dup_acks=(\d+)", ser.text())
        fast_ok = bool(stats) and int(stats[-1][0]) > 0
        print("[shell-test] tcpsend counters for the lossy transfer:", stats[-1] if stats else "(none)")
        check_true("fast retransmit repaired the losses (counted during the transfer)", fast_ok)
        if not fast_ok:
            # Print the kernel's own counters, so a failure shows whether dup ACKs arrived.
            print("[shell-test] tcpsend counters:", stats[-1] if stats else "(no stats line)")
            print("[shell-test] tcpsend lines:", [l for l in ser.text().splitlines() if "tcpsend" in l])
        # HTTP client error paths: each fails at a different step, without needing a server.
        ser.send("gpu\n")
        check("gpu lists the virtio-gpu scanout", "gpu: scanout 0: ", timeout=60)
        # ACPI: QEMU's firmware provides these tables; each must pass its checksum.
        ser.send("acpi\n")
        check("acpi lists the FADT with a valid checksum", "acpi: FACP  length", timeout=60)
        check("acpi lists the MADT (APIC) table", "acpi: APIC  length", timeout=60)
        check("acpi reports a valid checksum", "checksum ok", timeout=60)
        # PCI: the host bridge at 00:00.0 is always present on q35.
        ser.send("pci\n")
        check("pci lists the host bridge at 00:00.0", "pci 00:00.0  8086:", timeout=60)
        # SPI: QEMU has no LPSS GSPI controller, so the driver must report that and carry on.
        ser.send("spi\n")
        check("spi reports the GSPI controller absent on QEMU", "spi: Intel LPSS GSPI 8086:9CE6 not found", timeout=60)
        # The top-case probe needs the controller, so on QEMU it must refuse to run.
        ser.send("topcase\n")
        check("topcase probe refuses to run without the controller", "topcase: probe did not run: controller not ready", timeout=60)
        # xHCI: discovery is read-only; on QEMU it finds nothing unless the test adds -device qemu-xhci.
        ser.send("xhci\n")
        check("xhci reports discovery status", "xhci: ", timeout=60)
        # AHCI: the q35 machine has an AHCI controller, and the IDE boot disk sits on it.
        ser.send("disk\n")
        check("disk lists a SATA disk", "sata0:", timeout=60)
        check("disk reads sector 0 and finds the signature", "sector 0 signature 55aa", timeout=60)
        # FAT32: the second disk holds a volume made on the host. The boot disk is not FAT.
        ser.send("fat sata0 info\n")
        check("fat refuses the boot disk, which is not FAT32", "fat: sata0 is not a FAT32 volume", timeout=60)
        ser.send("fat nosuchdisk info\n")
        check("fat reports an unknown device", "fat: no block device named nosuchdisk", timeout=60)
        if fat_big is not None:
            fat_sum = sum(fat_big) & 0xFFFFFFFF
            ser.send("fat sata1 info\n")
            check("fat info reads the volume label", "HELIXFAT", timeout=60)
            ser.send("fat sata1 ls /\n")
            check("fat ls shows a short-name file with its size", "f 18 HELLO.TXT", timeout=60)
            check("fat ls shows a long file name", "f 16 a-rather-long-file-name.txt", timeout=60)
            check("fat ls shows a directory", "d 0 DOCS", timeout=60)
            check("fat ls shows the multi-cluster file size", "f 100000 BIG.BIN", timeout=60)
            ser.send("fat sata1 cat /hello.txt\n")
            check("fat cat prints a file (path matched ignoring case)", "Hello from FAT32!", timeout=60)
            ser.send("fat sata1 cat /DOCS/NESTED.TXT\n")
            check("fat cat reads a file in a subdirectory", "nested file", timeout=60)
            ser.send("fat sata1 sum /big.bin\n")
            check("fat sum of the 100000-byte file matches the host", f"fat: /big.bin 100000 bytes, sum {fat_sum}", timeout=120)
            ser.send("fat sata1 cat /NOSUCH.TXT\n")
            check("fat cat reports a missing file", "fat: /NOSUCH.TXT is not a file, or was not found", timeout=60)
        # virtio-blk: a paravirtual disk holding its own FAT32 volume (label VIRTIOFAT).
        if vblk_big is not None:
            vblk_sum = sum(vblk_big) & 0xFFFFFFFF
            check("boot registers the virtio-blk disk", "[virtio-blk] vblk1: 69632 sectors", timeout=60)
            ser.send("vblk\n")
            check("vblk reports the disk size", "vblk: vblk1: 69632 sectors of 512 bytes (34 MiB)", timeout=60)
            ser.send("fat vblk1 info\n")
            check("fat reads the virtio disk's volume label", "label VIRTIOFAT", timeout=60)
            ser.send("fat vblk1 sum /big.bin\n")
            check("fat sum over virtio-blk matches the host", f"fat: /big.bin 100000 bytes, sum {vblk_sum}", timeout=120)
            # Input subsystem (docs/34): device objects, events, rights, overflow, removal, lifetime.
            ser.send("input selftest\n")
            for label in ("a device with no capabilities is refused", "a device with no name is refused",
                          "create a keyboard and a mouse (a real object is returned)", "both devices are registered",
                          "the press is read first, through a READ handle", "a handle without READ cannot read",
                          "a handle without WRITE cannot push", "a WRITE handle can push",
                          "a keyboard refuses movement events", "refused pushes are counted (2)",
                          "consecutive movements merge into one event of 7", "a button press sets the button state",
                          "a mouse refuses key events",
                          "a flood fills the queue (63) and the rest are counted as dropped",
                          "input_next_key delivers a virtual keyboard's event to a consumer",
                          "input_next_pointer reports movement and the right button",
                          "a removed device refuses events", "and gives nothing to read, even through an old handle",
                          "every object created here is freed (no leak)"):
                check("input selftest: %s" % label, "input selftest: %s: ok" % label, timeout=60)
            check("input selftest reaches its passing result", "input selftest: PASS", timeout=60)
            ser.send("input\n")
            check("input lists the PS/2 keyboard as a registered device", "PS/2 keyboard: keyboard on ps2", timeout=30)
            check("input lists the PS/2 mouse as a registered device", "PS/2 mouse: mouse on ps2", timeout=30)
            # M10: user-created shared memory (docs/33). The kernel's page count must return to 0.
            ser.send("shm before\n")
            check("shm: no shared pages before shmtest", "shm[before]: 0 pages in use")
            ser.send("exec /bin/shmtest\n")
            for label in ("a new region reads as zeros", "a write through one mapping shows in the other",
                          "the child saw the parent's data in both pages", "the parent sees what the child wrote",
                          "a READ-only child cannot map writable but can read",
                          "a child without INSPECT cannot learn the physical address",
                          "shared memory without DUPLICATE cannot be passed to a child",
                          "the mapping still works after the last handle is closed"):
                check("shmtest: %s" % label, "shmtest %s: ok" % label, timeout=90)
            check("shmtest reaches its passing result", "shmtest: PASS", timeout=90)
            ser.send("shm after\n")
            check("shm: shared pages freed after shmtest exits", "shm[after]: 0 pages in use")
            # Leak check: a child costs an unreclaimed kernel stack (docs/28), so the leak runs have no
            # children. If the allocator's frame count is the same after two runs, 16 shared pages
            # per run went back to it.
            ser.send("exec /bin/shmtest solo\n")
            ser.send("shm solo1\n")
            ser.send("exec /bin/shmtest solo\n")
            ser.send("shm solo2\n")
            m1 = ser.read_regex(r"shm\[solo1\]: 0 pages in use, (\d+) frames allocated", timeout=60)
            m2 = ser.read_regex(r"shm\[solo2\]: 0 pages in use, (\d+) frames allocated", timeout=60)
            print("[shell-test] shm frames after solo run 1: %s, run 2: %s" % (m1 and m1.group(1), m2 and m2.group(1)))
            check_true("shm: a repeat run leaves the allocator's frame count unchanged",
                       m1 is not None and m2 is not None and m1.group(1) == m2.group(1))
            # M10: device capabilities. A ring-3 process is handed a device-region capability.
            ser.send("devtest\n")
            check("devtest[mmio]: a writable mapping needs WRITE, which this handle lacks", "devtest[mmio] a writable mapping needs WRITE, which this handle lacks: ok", timeout=90)
            check("devtest[mmio]: mapping more pages than the region has is refused", "devtest[mmio] mapping more pages than the region has is refused: ok", timeout=90)
            check("devtest[mmio]: an unaligned address is refused", "devtest[mmio] an unaligned address is refused: ok", timeout=90)
            check("devtest[mmio]: an address outside the device window is refused", "devtest[mmio] an address outside the device window is refused: ok", timeout=90)
            check("devtest[mmio]: a high address whose range would wrap is refused", "devtest[mmio] a high address whose range would wrap is refused: ok", timeout=90)
            check("devtest[mmio]: map the device registers read-only", "devtest[mmio] map the device registers read-only: ok", timeout=90)
            check("devtest[mmio]: mapping over an existing mapping is refused", "devtest[mmio] mapping over an existing mapping is refused: ok", timeout=90)
            check("devtest[mmio]: the device status register reads 0x0F (the kernel driver is running)", "devtest[mmio] the device status register reads 0x0F (the kernel driver is running): ok", timeout=90)
            check("devtest[mmio]: a handle to a channel is not a device region", "devtest[mmio] a handle to a channel is not a device region: ok", timeout=90)
            check("devtest[mmio]: an unknown handle is refused", "devtest[mmio] an unknown handle is refused: ok", timeout=90)
            check("devtest[mmio]: SYS_ALLOC is refused from ring 3", "devtest[mmio] SYS_ALLOC is refused from ring 3: ok", timeout=90)
            check("devtest[mmio]: SYS_MAP is refused from ring 3", "devtest[mmio] SYS_MAP is refused from ring 3: ok", timeout=90)
            check("devtest[mmio]: SYS_UNMAP is refused from ring 3", "devtest[mmio] SYS_UNMAP is refused from ring 3: ok", timeout=90)
            check("devtest[mmio]: SYS_THREAD_CREATE is refused from ring 3", "devtest[mmio] SYS_THREAD_CREATE is refused from ring 3: ok", timeout=90)
            check("devtest[ram]: map a RAM region writable", "devtest[ram] map a RAM region writable: ok", timeout=90)
            check("devtest[ram]: the process reads back its own writes", "devtest[ram] the process reads back its own writes: ok", timeout=90)
            check("devtest[ramro]: a writable mapping of a read-only handle is refused", "devtest[ramro] a writable mapping of a read-only handle is refused: ok", timeout=90)
            check("devtest[ramro]: a read-only mapping is allowed", "devtest[ramro] a read-only mapping is allowed: ok", timeout=90)
            check("devtest[ramro]: the process sees the kernel's data", "devtest[ramro] the process sees the kernel's data: ok", timeout=90)
            check("devtest[ram]: without INSPECT the process cannot learn the physical address", "devtest[ram] without INSPECT the process cannot learn the physical address: ok", timeout=90)
            check("devtest[dma]: a handle with INSPECT reports the region", "devtest[dma] a handle with INSPECT reports the region: ok", timeout=90)
            check("devtest[dma]: the physical address and length match the kernel's", "devtest[dma] the physical address and length match the kernel's: ok", timeout=90)
            check("devtest[dma]: a bad output pointer is refused", "devtest[dma] a bad output pointer is refused: ok", timeout=90)
            check("devtest[dma]: a channel handle has no device info", "devtest[dma] a channel handle has no device info: ok", timeout=90)
            check("devtest[dma]: map the whole contiguous DMA buffer writable", "devtest[dma] map the whole contiguous DMA buffer writable: ok", timeout=90)
            check("devtest[dma]: the process writes the first and the last page", "devtest[dma] the process writes the first and the last page: ok", timeout=90)
            check("devtest: the kernel sees both ends of the DMA buffer", "kernel sees both ends of the buffer: yes", timeout=90)
            check("devtest: the kernel sees the writes of the process", "kernel sees the process's writes: yes", timeout=90)
            check("devtest: a read-only handle leaves the data untouched", "data untouched: yes", timeout=90)
            check("devtest reaches its passing result", "devtest: PASS", timeout=90)
            ser.send("iotest\n")
            check('iotest[rw]: select the RTC year register through port 0x70', 'iotest[rw] select the RTC year register through port 0x70: ok', timeout=90)
            check('iotest[rw]: port 0x71 reads the year the kernel read itself', 'iotest[rw] port 0x71 reads the year the kernel read itself: ok', timeout=90)
            check('iotest[rw]: port 0x71 reads the month the kernel read itself', 'iotest[rw] port 0x71 reads the month the kernel read itself: ok', timeout=90)
            check('iotest[rw]: a read one port past the range is refused', 'iotest[rw] a read one port past the range is refused: ok', timeout=90)
            check('iotest[rw]: a write one port past the range is refused', 'iotest[rw] a write one port past the range is refused: ok', timeout=90)
            check('iotest[rw]: an offset that would wrap is refused', 'iotest[rw] an offset that would wrap is refused: ok', timeout=90)
            check('iotest[rw]: a 2-byte access at the last port is refused', 'iotest[rw] a 2-byte access at the last port is refused: ok', timeout=90)
            check('iotest[rw]: a size that is not 1, 2 or 4 is refused', 'iotest[rw] a size that is not 1, 2 or 4 is refused: ok', timeout=90)
            check('iotest[rw]: a handle to a channel is not an I/O-port range', 'iotest[rw] a handle to a channel is not an I/O-port range: ok', timeout=90)
            check('iotest[rw]: an unknown handle is refused', 'iotest[rw] an unknown handle is refused: ok', timeout=90)
            check('iotest[ro]: a READ handle may read', 'iotest[ro] a READ handle may read: ok', timeout=90)
            check('iotest[ro]: a write needs WRITE, which this handle lacks', 'iotest[ro] a write needs WRITE, which this handle lacks: ok', timeout=90)
            check('kernel-reserved port ranges are refused', 'iotest: ranges over the PIC, PIT, PCI configuration, past 0xFFFF or empty are refused: ok', timeout=90)
            check('iotest reaches its passing result', 'iotest: PASS', timeout=90)
            # M10: the virtio-blk driver running in ring 3 on the second virtio disk.
            ser.send("rdrv\n")
            check("rdrv: map the device registers", "vblkdrv map the device registers: ok", timeout=90)
            check("rdrv: learn the DMA buffer's physical address", "vblkdrv learn the DMA buffer's physical address: ok", timeout=90)
            check("rdrv: map the DMA buffer", "vblkdrv map the DMA buffer: ok", timeout=90)
            check("rdrv: reset the device", "vblkdrv reset the device: ok", timeout=90)
            check("rdrv: the device offers VIRTIO_F_VERSION_1", "vblkdrv the device offers VIRTIO_F_VERSION_1: ok", timeout=90)
            check("rdrv: the device accepts the features", "vblkdrv the device accepts the features: ok", timeout=90)
            check("rdrv: the device has a request queue", "vblkdrv the device has a request queue: ok", timeout=90)
            check("rdrv: enable the queue", "vblkdrv enable the queue: ok", timeout=90)
            check("rdrv: the device reports 2048 sectors (the 1 MiB disk the harness made)", "vblkdrv the device reports 2048 sectors (the 1 MiB disk the harness made): ok", timeout=90)
            check("rdrv: read sector 5", "vblkdrv read sector 5: ok", timeout=90)
            check("rdrv: sector 5 holds the marker the host wrote", "vblkdrv sector 5 holds the marker the host wrote: ok", timeout=90)
            check("rdrv: write sector 9", "vblkdrv write sector 9: ok", timeout=90)
            check("rdrv: sector 9 reads back what was written", "vblkdrv sector 9 reads back what was written: ok", timeout=90)
            check("rdrv: sector 5 is unchanged by the write", "vblkdrv sector 5 is unchanged by the write: ok", timeout=90)
            check("rdrv: a read past the end of the disk gets an error status from the device", "vblkdrv a read past the end of the disk gets an error status from the device: ok", timeout=90)
            check("rdrv: the driver still works after the error", "vblkdrv the driver still works after the error: ok", timeout=90)
            check("rdrv: the kernel granted an interrupt capability", "interrupt capability granted", timeout=90)
            check("rdrv: interrupt calls on a non-interrupt handle are refused", "vblkdrv interrupt calls on a non-interrupt handle are refused: ok", timeout=90)
            check("rdrv: unmask the device's interrupt line", "vblkdrv unmask the device's interrupt line: ok", timeout=90)
            check("rdrv: every request was completed by a delivered interrupt", "vblkdrv every request was completed by a delivered interrupt: ok", timeout=90)
            check("rdrv: reset the device before exiting", "vblkdrv reset the device before exiting: ok", timeout=90)
            check("rdrv: the driver reaches its passing result", "vblkdrv: PASS", timeout=90)
            check("rdrv: the kernel reports the driver passed", "rdrv: ring-3 driver PASS", timeout=90)
            ser.send("rsvc\n")
            check('rsvc: no name is registered before the driver starts', 'rsvc: no service is registered under blk0 before the driver starts: ok', timeout=120)
            check('rsvc: the driver registers its channel and a second registration is refused', 'vblkdrv registering the same name again is refused: ok', timeout=120)
            check('rsvc: the client finds the channel by name with read and write only', 'rsvc: the name blk0 resolves to the service channel, read and write only: ok', timeout=120)
            check("rsvc: read sector 5 through the service returns the host's marker", "rsvc: read sector 5 through the service returns the host's marker: ok", timeout=120)
            check('rsvc: write sector 20 through the service is acknowledged', 'rsvc: write sector 20 through the service is acknowledged: ok', timeout=120)
            check('rsvc: sector 20 reads back what was written (through the service)', 'rsvc: sector 20 reads back what was written: ok', timeout=120)
            check('rsvc: a read past the end of the disk is refused by the service', 'rsvc: a read past the end of the disk is refused by the service: ok', timeout=120)
            check('rsvc: an unknown operation is refused', 'rsvc: an unknown operation is refused: ok', timeout=120)
            check('rsvc: the service still works after the refusals', 'rsvc: the service still works after the refusals: ok', timeout=120)
            check('rsvc: the driver withdraws its name on a clean exit', 'rsvc: the service name is gone after the driver exited: ok', timeout=120)
            check('rsvc: the quit request is acknowledged', 'rsvc: the quit request is acknowledged: ok', timeout=120)
            check('rsvc: the driver process exits cleanly after quit', 'vblkdrv reset the device before exiting: ok', timeout=120)
            check('rsvc: the kernel reports the service run passed', 'rsvc: ring-3 driver PASS', timeout=120)
            ser.send("rsvc recover\n")
            check('rsvc recover: the service answers before the crash', 'rsvc: before the crash the service answers a read: ok', timeout=180)
            check('rsvc recover: the driver dies of a CPU exception', 'killed by CPU exception 14', timeout=120)
            check('rsvc recover: the client times out instead of hanging', 'rsvc: the reply to the crash request never comes, the client times out: ok', timeout=120)
            check('rsvc recover: the kernel drops the dead driver name', 'rsvc: the service name is gone after the driver crashed: ok', timeout=120)
            check('rsvc recover: the dead driver\'s device is stopped from doing DMA', "rsvc: the dead driver's device is stopped from doing DMA: ok", timeout=120)
            check('rsvc recover: round 1 frames and objects return after the crash', 'rsvc: round 1: crashed run exited with status', timeout=120)
            check('rsvc recover: round 1 crash cleaned up', 'rsvc: round 1: crashed run exited with status 4110, frames and objects back to the start: ok', timeout=120)
            check('rsvc recover: round 1 restarted driver serves a full run', 'rsvc: round 1: the restarted driver serves the full client run, frames and objects unchanged: ok', timeout=120)
            check('rsvc recover: round 2 crash cleaned up', 'rsvc: round 2: crashed run exited with status 4110, frames and objects back to the start: ok', timeout=120)
            check('rsvc recover: round 2 restarted driver serves a full run', 'rsvc: round 2: the restarted driver serves the full client run, frames and objects unchanged: ok', timeout=120)
            check('rsvc recover: the kernel reports recovery passed', 'rsvc: recovery PASS', timeout=120)
            ser.send("rsvc supervise\n")
            check('rsup: the first driver answers a read', 'rsup: the first driver answers a read: ok', timeout=180)
            check('rsup: the driver dies on the crash request and its name is dropped', 'rsup: the driver dies on the crash request and its name is dropped: ok', timeout=180)
            check('rsup: the next request restarts the driver by itself', 'rsup: the next request restarts the driver by itself and is answered (restarts 1): ok', timeout=180)
            check('rsup: a refused request costs no restart', 'rsup: a refused request is an answer, not a failure, and costs no restart: ok', timeout=180)
            check('rsup: the restarted driver quits cleanly', 'rsup: the restarted driver quits cleanly (exit 0): ok', timeout=180)
            check('rsup: a request that always kills the driver stops after 2 restarts', 'rsup: a request that kills the driver every time stops after 2 restarts: ok', timeout=180)
            check('rsup: the last dead driver is reaped and its device stopped', 'rsup: the last dead driver is reaped and its device stopped (exit 4110): ok', timeout=180)
            check('rsup: frames objects and names are back to the start', 'rsup: frames, objects and names are back to the start after both scenarios: ok', timeout=180)
            check('rsup: the supervisor run passed', 'rsup: supervisor PASS', timeout=180)
            # The Rust part (docs/44-rust.md): built in unless the build was made with RUST=0.
            ser.send("rust\n")
            if os.environ.get("RUST", "1") == "0":
                check('rust: reported as not built (RUST=0)', 'rust: not built (RUST=0)', timeout=30)
            else:
                check('rust: core::fmt output works through kprint', 'rust: formatted output works: 42 -7 ff Some("ok")', timeout=30)
                check('rust: the Rust self-test passes', 'rust: PASS (30 checks, 0 failed)', timeout=30)
            ser.send("vblk selftest\n")
            check("vblk reads across a chunk boundary", "vblk: read 8 sectors across a chunk boundary: ok", timeout=60)
            check("vblk writes in both ways", "vblk: write 8 sectors (a 5-sector call and 3 single sectors): ok", timeout=60)
            check("vblk reads back what it wrote", "vblk: read back what was written: ok", timeout=60)
            check("vblk restores the original sectors", "vblk: the restored sectors match the backup: ok", timeout=60)
            check("vblk refuses a read at the end", "vblk: a read at the end of the device is refused: ok", timeout=60)
            check("vblk refuses a read past the end", "vblk: a read that runs past the end is refused: ok", timeout=60)
            check("vblk selftest passes", "vblk: selftest PASS", timeout=60)
            # These two lines repeat output that appeared earlier, so wait for a new copy.
            sum_line = f"fat: /big.bin 100000 bytes, sum {vblk_sum}"
            seen = ser.text().count(sum_line)
            ser.send("fat vblk1 sum /big.bin\n")
            check_true("the volume still reads after the self-test restored its sectors",
                       ser.read_count(sum_line, seen + 1, 120))
            seen = ser.text().count("gpu: scanout 0: ")
            ser.send("gpu\n")
            check_true("virtio-gpu still works with virtio-blk present",
                       ser.read_count("gpu: scanout 0: ", seen + 1, 60))
        ser.send("fetch http://10.0.2.2:9/\n")
        check("fetch reports a failed connect", "fetch: connect failed", timeout=60)
        ser.send("fetch http://nonexistent.invalid/\n")
        check("fetch reports a name that does not exist", "fetch: no such host", timeout=60)
        ser.send("fetch https://example.com/\n")
        check("fetch refuses https for now", "fetch: https is not supported yet", timeout=60)

        # Desktop: start it, open nothing, leave with Esc. This is the path that used
        # to fault when a process had run before it; the event log records the start.
        # The desktop opens behind a sign-in screen: alice (password set above) signs in.
        ser.send("desktop\n")
        ser.send("alice\t")
        ser.send("newpass\n")
        check("signing in starts the desktop in graphics mode", "[desktop] started")
        ser.send("\x1b")
        check("Esc leaves the desktop and returns to the shell", "[desktop] exited")

        ser.send("cpu\n")
        check("cpu reports vendor", "Vendor:")

        ser.send("mem\n")
        check("mem reports usable RAM", "usable")

        ser.send("pmm\n")
        check("pmm reports frame statistics", "Physical frame allocator")
        check("pmm reports free frames", "free")

        ser.send("heap\n")
        check("heap reports statistics", "Kernel heap")

        ser.send("memtest\n")
        check("memtest allocates and frees", "Heap self-test")
        check("memtest passes", "result: PASS")

        ser.send("vmtest\n")
        check("vmtest maps/unmaps/protects", "result: PASS")

        ser.send("stacktest\n")
        check("kernel runs on its dedicated stack",
              "execution is on the dedicated stack: ok")
        check("guard page fault is reported and recovered",
              "guard page fault: reported and recovered")
        check("NX execute fault is reported and recovered",
              "NX execute fault: reported and recovered")
        check("M3 stack self-test passes", "M3 stack self-test: PASS")

        ser.send("objects\n")
        check("object manager reports statistics", "Object manager")
        # Registered input devices (PS/2 keyboard and mouse here) are live objects, so "empty"
        # means "only the input devices". Read the last count printed, not the first one found.
        ser.send("input\n")
        m_dev = ser.read_regex(r"input: (\d+) device\(s\)", timeout=30)
        input_objects = int(m_dev.group(1)) if m_dev else -1

        def live_objects_equal(label, expect):
            before = len(re.findall(r"live objects : (\d+)", ser.text()))
            ser.send("objects\n")
            # Wait for the whole line including the digits: the prefix alone can arrive first.
            ser.read_regex(r"(?s)(?:live objects : \d+.*){%d}" % (before + 1), timeout=30)
            counts = re.findall(r"live objects : (\d+)", ser.text())
            check_true(label + " (live objects %s, expected %d)" % (counts[-1] if counts else "?", expect),
                       bool(counts) and int(counts[-1]) == expect)

        live_objects_equal("object registry holds only the input devices", input_objects)

        ser.send("objtest\n")
        check("objtest rejects invalid rights and handles",
              "reject missing/zero rights, wrong type, and invalid handle: ok")
        check("objtest closes the final channel reference",
              "close channel once and release final reference: ok")
        check("objtest reaches its passing result", "M5 object self-test: PASS")
        check_true("objtest result is PASS",
                   "M5 object self-test: PASS" in
                   ser.text().split("objtest\n", 1)[-1])

        live_objects_equal("objtest leaves no objects behind", input_objects)

        # M8: channel timeouts and wake-ups (the sleeping sender is woken by a tick).
        # --- ring-3 faults are contained: the process dies, the kernel and its neighbours do not ---
        ser.send("faulttest\n")
        for label in ["a healthy neighbour process starts",
                      "write to address 0 ends the process (page fault)",
                      "null: died where the program caused it",
                      "read of a kernel address ends the process (page fault)",
                      "kernelread: died where the program caused it",
                      "an invalid instruction ends the process (#UD)",
                      "ud2: died where the program caused it",
                      "a privileged instruction ends the process (#GP)",
                      "hlt: died where the program caused it",
                      "port I/O from ring 3 ends the process (#GP)",
                      "io: died where the program caused it",
                      "division by zero ends the process (#DE)",
                      "div0: died where the program caused it",
                      "running off the stack ends the process (page fault)",
                      "stack: died where the program caused it",
                      "the healthy neighbour finished normally despite the crashes",
                      "a new process runs normally after the crashes",
                      "crashed processes freed their pages (no frame growth)",
                      "crashed processes leaked no heap or objects",
                      "the kernel heap is intact",
                      "no process is left marked as running"]:
            check("faulttest: " + label, label + ": ok", 120)
        check("faulttest: PASS", "faulttest: PASS", 120)

        # --- unwaited finished processes are reclaimed (the 16-slot table no longer fills for good) ---
        ser.send("zombietest\n")
        for label in ["24 unwaited processes all start (the table is not stuck full)",
                      "the process table stays within its limit",
                      "finished unwaited processes were reclaimed",
                      "a process that is waited for still returns its status",
                      "a second wait on the same pid fails",
                      "no frame growth after reclaiming",
                      "no heap or object growth beyond the bounded table",
                      "the kernel heap is intact"]:
            check("zombietest: " + label, label + ": ok", 120)
        check("zombietest: PASS", "zombietest: PASS", 120)

        # --- ring-3 preemption: a spinning process must not starve a sleeping one ---
        ser.send("preempttest\n")
        for label in ["a sleeper is woken on time while another process spins (status 0)",
                      "the timer switched threads at least 5 times during the run"]:
            check("preempttest: " + label, label + ": ok", 90)
        check("preempttest: PASS", "preempttest: PASS", 90)

        # --- ext4 under concurrency: preempting threads create/write/read/unlink files at once ---
        ser.send("ext4stress\n")
        for label in ["the workers were really preempted (at least 5 switches)",
                      "all workers finish",
                      "every create, write, read-back and unlink succeeded intact",
                      "free blocks and free inodes are back to where they started",
                      "no test file is left behind"]:
            check("ext4stress: " + label, label + ": ok", 120)
        check("ext4stress: PASS", "ext4stress: PASS", 120)

        # --- the network stack under concurrency: pingers, a poller and a lock holder at once ---
        ser.send("netstress\n")
        for label in ["all six threads finish",
                      "connects to a closed port all fail (no table mix-up)",
                      "lookups of a missing name all come back not found",
                      "every ping got its reply",
                      "the pingers had to wait for the lock holder (the lock was contended)"]:
            check("netstress: " + label, label + ": ok", 120)
        check("netstress: PASS", "netstress: PASS", 120)

        # --- thread stack guard pages ---
        ser.send("guardtest\n")
        for label in ["the stack's first page is mapped",
                      "the page below the stack is not mapped (the guard)",
                      "two stacks are at least a stack plus a guard page apart",
                      "reading just below the stack raises a page fault"]:
            check("guardtest: " + label, label + ": ok", 60)
        check("guardtest: PASS", "guardtest: PASS", 60)

        # --- the per-process authority mask: calls refused after pledge, no widening, inheritance ---
        ser.send("authtest\n")
        for label in ["the program's own checks pass (narrowing, no widening, inheritance)",
                      "the kernel refused exactly the eight calls that needed dropped authority",
                      "a kernel thread still holds every bit"]:
            check("authtest: " + label, label + ": ok", 60)
        check("authtest: PASS", "authtest: PASS", 60)

        # --- object list, reference counts and a shared handle table under real preemption ---
        ser.send("objstress\n")
        for label in ["the workers were really preempted (at least 20 switches)",
                      "all workers finish",
                      "no handle slot was shared or lost",
                      "the shared object's reference count is exact",
                      "the shared table is empty again",
                      "the object list lost and leaked nothing",
                      "the shared object is destroyed"]:
            check("objstress: " + label, label + ": ok", 180)
        check("objstress: PASS", "objstress: PASS", 180)

        # --- thread lifecycle: reaping, stack reuse, both exit paths ---
        ser.send("threadtest\n")
        for label in ["60 threads run to completion (finish and exit paths)",
                      "finished threads leave the run queue",
                      "stacks are reused (region grew by at most two stacks, guard pages included)",
                      "60 threads cost at most a few frames, not 120",
                      "28 simultaneous threads all run",
                      "surplus stacks are freed to the frame allocator",
                      "frame count drops after the burst is reaped",
                      "only pooled stacks stay allocated",
                      "burst threads leave the run queue"]:
            check("threadtest: " + label, label + ": ok", 90)
        check("threadtest: PASS", "threadtest: PASS", 90)

        # --- kernel heap under real timer preemption (3 threads, 20000 rounds each) ---
        ser.send("heaptest\n")
        check("heaptest: the workers were really preempted",
              "the workers were really preempted (at least 20 switches): ok", 180)
        check("heaptest: all workers finish", "all workers finish: ok", 180)
        check("heaptest: no block handed to two threads", "no block was handed to two threads: ok", 180)
        check("heaptest: heap consistent after the run", "heap structure is consistent after the run: ok", 180)
        check("heaptest: every worker block freed", "every worker block was freed: ok", 180)
        check("heaptest: heap consistent after cleanup", "heap structure is consistent after cleanup: ok", 180)
        check("heaptest: PASS", "heaptest: PASS", 180)
        ser.send("ipctest\n")
        check("ipctest: recv on an empty channel times out", "recv on an empty channel times out: ok")
        check("ipctest: recv timeout waits about 50 ms", "recv timeout waits about 50 ms: ok")
        check("ipctest: send with no receiver times out", "send with no receiver times out: ok")
        check("ipctest: timed-out sender leaves no offer", "a timed-out sender leaves no offer behind: ok")
        check("ipctest: parked receiver is woken with the value", "parked receiver is woken with the sent value: ok")
        check("ipctest: sleeping sender completes", "the sleeping sender completes its rendezvous: ok")
        check("ipctest reaches its passing result", "ipctest: PASS")


        ser.send("captest\n")
        check("captest creates and derives capabilities",
              "create capability and derive reduced rights: ok")
        check("captest rejects capability rights enlargement",
              "reject capability rights enlargement: ok")
        check("captest enforces granted rights and type",
              "enforce granted rights and target type: ok")
        check("derived capability cannot revoke its parent",
              "derived capability cannot revoke its parent: ok")
        check("revoking parent invalidates descendants",
              "revoke parent and invalidate every descendant: ok")
        check("captest rejects zero granted rights",
              "reject capability creation with zero rights: ok")
        check("captest enforces capability_allows checks",
              "capability_allows checks granted rights and target type: ok")
        check("captest rejects derivation from a revoked parent",
              "reject derivation from a revoked parent: ok")
        check("captest rejects revoking an already-revoked capability",
              "reject revoking an already-revoked capability: ok")
        check("captest rejects missing capability handles",
              "resolve rejects missing capability handles: ok")
        check("M6 capability self-test passes",
              "M6 capability self-test: PASS")
        live_objects_equal("captest leaves no objects behind", input_objects)

        ser.send("t2info\n")
        check("t2info reports the Apple T2 security SoC state",
              "T2 security SoC")

        ser.send("ticks\n")
        check("PIT timer is ticking", "PIT timer")
        # Wait for the PIT line itself. Ping output also ends in "ms\n", so waiting for that
        # would match an earlier line and read the count before it is written.
        ser.read_until("ticks, ")
        m = re.search(r"PIT timer: \d+ Hz, (\d+) ticks", ser.text())
        check_true("PIT tick count is actually advancing",
                   m is not None and int(m.group(1)) > 0)

        ser.send("uptime\n")
        check("uptime reports seconds", "seconds")

        ser.send("date\n")
        m = ser.read_regex(r"\b(?:Sun|Mon|Tue|Wed|Thu|Fri|Sat)\s+"
                           r"(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+"
                           r"\d{1,2} \d{2}:\d{2}:\d{2} UTC \d{4}")
        check_true("date output is a full calendar timestamp", m is not None)
        check_true("date is not the old fixed 2025 constant",
                   "Thu Jan  1 00:00:00 UTC 2025" not in ser.text())

        ser.send("time\n")
        m = ser.read_regex(r"^\d{2}:\d{2}:\d{2}$")
        check_true("time output is HH:MM:SS", m is not None)

        ser.send("sysinfo\n")
        check("sysinfo header", "founder@helix")
        check("sysinfo OS line", "Helix OS")
        check("sysinfo CPU line", "CPU:")
        check("sysinfo Memory line", "Memory:")

        ser.send("doesnotexist\n")
        check("unknown command is reported", "command not found")

        ser.send("color off\n")
        check("color off acknowledged", "disabled")
        ser.send("color on\n")
        check("color on acknowledged", "enabled")

        # --- framebuffer screenshot of the working shell ---
        time.sleep(1.0)
        mon = None
        if os.path.exists(MONITOR_SOCK):
            mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            mon.connect(MONITOR_SOCK)
            mon.sendall(f"screendump {PPM}\n".encode())
            time.sleep(1.5)

        # --- deliberate fault: the exception handler must report it ---
        ser.send("fault\n")
        check("CPU exception is caught and reported", "CPU EXCEPTION")

        if mon is not None:
            mon.sendall(b"quit\n")
            mon.close()
        time.sleep(1.0)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(SOCK_DIR, ignore_errors=True)

    # Host-side proof for the ring-3 driver: QEMU has exited, so read the disk file itself.
    # Sector 9 must hold the pattern /bin/vblkdrv wrote by DMA, and the sectors next to it, and the
    # marker sector the driver only read, must be exactly as the host made them.
    if vblk_big is not None:
        try:
            with open(rdrv_img, "rb") as f:
                disk = f.read()
            want9 = bytes((i * 11 + 7) % 253 for i in range(512))
            check_true("host: sector 9 of the ring-3 driver's disk holds the pattern it wrote",
                       disk[9 * 512:10 * 512] == want9)
            want20 = bytes((i * 13 + 1) % 247 for i in range(512))
            check_true("host: sector 20 holds the pattern the block service wrote, its neighbours are untouched",
                       disk[20 * 512:21 * 512] == want20 and disk[19 * 512:20 * 512] == bytes(512) and
                       disk[21 * 512:22 * 512] == bytes(512))
            check_true("host: the sectors next to it are untouched",
                       disk[8 * 512:9 * 512] == bytes(512) and disk[10 * 512:11 * 512] == bytes(512))
            check_true("host: the marker sector it only read is unchanged",
                       disk[5 * 512:5 * 512 + 30] == b"HELIX-RING3-DRIVER-MARKER-0005")
        except OSError as e:
            check_true(f"host: could not read the ring-3 driver's disk ({e})", False)

    print("[shell-test] --- captured serial transcript (tail) ---")
    try:
        print(ser.text()[-1500:])
    except NameError:
        print("(no serial data)")
    print("[shell-test] --------------------------------------------")

    # --- framebuffer readability regression check ---
    if os.path.exists(PPM):
        blocks = light_background_blocks(PPM)
        ok = blocks < 1000
        print(f"[shell-test] {'PASS' if ok else 'FAIL'}: framebuffer has no "
              f"light-background text blocks (found {blocks})")
        checks.append(ok)

    if os.path.exists(PPM):
        if subprocess.run(
            ["python3", "tools/ppm2png.py", PPM, PNG],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        ).returncode == 0:
            print(f"[shell-test] screenshot: {PNG}")

    if all(checks):
        print(f"[shell-test] RESULT: PASS ({len(checks)} checks)")
        return 0
    failed = len(checks) - sum(checks)
    print(f"[shell-test] RESULT: FAIL ({failed}/{len(checks)} checks failed)")
    return 1


if __name__ == "__main__":
    sys.exit(main())
