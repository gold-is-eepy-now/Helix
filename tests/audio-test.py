#!/usr/bin/env python3
"""Boot with an emulated HDA codec and verify the audiotest tone in a WAV capture."""
import math
import io
import argparse
import os
import shutil
import socket
import subprocess
import struct
import sys
import tempfile
import time
import wave


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("image", nargs="?", default="build/helix.img")
    parser.add_argument("--no-device", action="store_true")
    args = parser.parse_args()
    image = args.image
    code = os.environ.get("OVMF_CODE", "/opt/local/share/qemu/edk2-x86_64-code.fd")
    variables = os.environ.get("OVMF_VARS_SRC", "/opt/local/share/qemu/edk2-i386-vars.fd")
    with tempfile.TemporaryDirectory(prefix="helix-audio-") as directory:
        serial = os.path.join(directory, "serial.sock")
        capture = os.path.join(directory, "capture.wav")
        vars_copy = os.path.join(directory, "vars.fd")
        shutil.copyfile(variables, vars_copy)
        command = [
            "qemu-system-x86_64", "-M", "q35", "-m", "512",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,unit=1,file={vars_copy}",
            "-drive", f"file={image},format=raw,if=ide,index=0,media=disk",
            "-chardev", f"socket,id=ser,path={serial},server=on,wait=off",
            "-serial", "chardev:ser", "-monitor", "none", "-display", "none",
            *([] if args.no_device else [
                "-audiodev", f"wav,id=audio,path={capture},out.frequency=48000",
                "-device", "ich9-intel-hda,id=hda",
                "-device", "hda-output,bus=hda.0,audiodev=audio",
            ]), "-no-reboot",
        ]
        process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        transcript = b""
        try:
            deadline = time.monotonic() + 60
            while not os.path.exists(serial) and process.poll() is None and time.monotonic() < deadline:
                time.sleep(0.1)
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                sock.connect(serial)
                sock.settimeout(0.5)

                def wait_for(marker, timeout=60):
                    nonlocal transcript
                    end = time.monotonic() + timeout
                    while marker not in transcript and time.monotonic() < end:
                        try:
                            chunk = sock.recv(65536)
                        except socket.timeout:
                            continue
                        if not chunk:
                            break
                        transcript += chunk
                        if not args.no_device and b"audiotest: playback failed" in transcript:
                            raise RuntimeError(f"playback failed: {transcript[-2000:]!r}")
                    if marker not in transcript:
                        raise RuntimeError(f"missing {marker!r}: {transcript[-2000:]!r}")

                wait_for(b"[ui] sign-in")
                sock.sendall(b"\x14")
                wait_for(b"helix> ")
                sock.sendall(b"audiotest\n")
                if args.no_device:
                    wait_for(b"audiotest: playback failed")
                else:
                    wait_for(b"audiotest: playback complete", 15)
                    transcript = b""
                    sock.sendall(b"audiotest\n")
                    wait_for(b"audiotest: playback complete", 15)
                time.sleep(1)
        finally:
            process.terminate()
            try:
                _, errors = process.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                _, errors = process.communicate()
            if errors:
                print(errors.decode(errors="replace")[-1000:], file=sys.stderr)
        if args.no_device:
            print("[audio-test] PASS: missing controller rejected")
            return
        if not os.path.exists(capture) or os.path.getsize(capture) < 44:
            raise RuntimeError(f"QEMU did not write a WAV header: {transcript[-1500:]!r}")
        with open(capture, "rb") as raw:
            data = bytearray(raw.read())
        # QEMU can leave RIFF sizes unpatched when terminated by SIGTERM.
        # Its WAV backend writes the standard 44-byte PCM header.
        if data[:4] != b"RIFF" or data[8:12] != b"WAVE" or data[36:40] != b"data":
            raise RuntimeError("unexpected QEMU WAV header")
        struct.pack_into("<I", data, 4, len(data) - 8)
        struct.pack_into("<I", data, 40, len(data) - 44)
        with wave.open(io.BytesIO(data), "rb") as wav:
            if wav.getsampwidth() != 2 or wav.getnchannels() != 2 or wav.getframerate() != 48000:
                raise RuntimeError("unexpected capture format")
            import array
            samples = array.array("h", wav.readframes(wav.getnframes()))[::2]
        # Ignore leading silence and measure the dominant 1 kHz tone by correlation.
        tone_frames = 0
        for start in range(0, len(samples) - 479, 480):
            block = samples[start:start + 480]
            energy = sum(s * s for s in block)
            real = sum(s * math.cos(2 * math.pi * i / 48) for i, s in enumerate(block))
            imag = sum(s * math.sin(2 * math.pi * i / 48) for i, s in enumerate(block))
            if energy > 1e8 and (real * real + imag * imag) > energy * 120:
                tone_frames += len(block)
        if tone_frames < 18000:
            raise RuntimeError(f"captured only {tone_frames} frames of the expected tone")
        print("[audio-test] PASS: HDA playback captured as 48 kHz stereo PCM")


if __name__ == "__main__":
    main()
