#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Device test of ivncd (standard library only, under a minute). Without
--send-input the server runs view only and nothing is tapped or typed.
usage: device_test.py <folder with ivncd> [--send-input ACTION...]"""
import os
import plistlib
import secrets
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

from vncclient import AuthError, Client

ACTIONS = """actions (sent in order, with a screenshot after each):
  home | lock           right click / middle click
  swipe left|right|up|down
  wheel up|down         one notch of the mouse wheel
  tap X Y               X and Y are fractions of the screen (0..1)
  type TEXT             into the focused field; 'enter' and 'backspace' also exist"""

results = []


def result(name, ok, detail=""):
    results.append(ok)
    print(f"{'ok  ' if ok else 'FAIL'} {name}{': ' + detail if detail else ''}", flush=True)


def save_png(client, path):
    w, h, rgb = client.width, client.height, client.rgb()
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    lit = sum(1 for i in range(0, len(rgb), 3) if rgb[i] or rgb[i + 1] or rgb[i + 2])
    return 100 * lit / (w * h)


def usage_of(pid):
    """(resident KB, CPU seconds) from ps, or None."""
    try:
        out = subprocess.run(["ps", "-o", "rss=,time=", "-p", str(pid)], capture_output=True,
                             text=True, timeout=5).stdout.split()
        seconds = 0.0
        for part in out[1].split(":"):
            seconds = seconds * 60 + float(part)
        return int(out[0]), seconds
    except (OSError, subprocess.SubprocessError, IndexError, ValueError):
        return None


def cannot_connect(host, port):
    try:
        socket.create_connection((host, port), timeout=2).close()
    except OSError:
        return True
    return False


def measure(pid, client, seconds, incremental):
    before, start, count, area = usage_of(pid), time.monotonic(), 0, 0
    client.sock.settimeout(0.5)
    pending = False
    while time.monotonic() - start < seconds:
        if not pending:
            client.request(incremental)
            pending = True
        try:
            first = client.sock.recv(1, socket.MSG_PEEK)
        except socket.timeout:
            continue
        if not first:
            raise ConnectionError("closed by the server")
        client.sock.settimeout(10)
        area += sum(w * h for _, _, w, h in client.read_update())
        client.sock.settimeout(0.5)
        count, pending = count + 1, False
    wall, after = time.monotonic() - start, usage_of(pid)
    client.sock.settimeout(10)
    text = f"{count / wall:.1f} updates/s, {area / max(count, 1) / (client.width * client.height):.0%} of the screen each"
    if before and after:
        text += f", server CPU {100 * (after[1] - before[1]) / wall:.0f}%, resident {after[0] / 1024:.1f} MB"
    else:
        text += ", ps not usable: CPU and memory not measured"
    if pending:       # leave the stream clean: force one last update
        client.request(False)
        client.read_update()
    return count, text


def read_only_checks(folder, port, pid, password):
    result("not reachable on ::1", cannot_connect("::1", port))
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("10.255.255.255", 9))    # sends nothing
            other = s.getsockname()[0]
        except OSError:
            other = "127."
    if other.startswith("127."):
        print("     no network address: connection from outside not tried")
    else:
        result("not reachable on the network address", cannot_connect(other, port))
    if shutil.which("lsof"):
        out = subprocess.run(["lsof", "-nP", "-a", "-p", str(pid), "-i"], capture_output=True,
                             text=True, timeout=10).stdout.splitlines()[1:]
        result("one socket, on 127.0.0.1", len(out) == 1 and f"127.0.0.1:{port} (LISTEN)" in out[0],
               f"{len(out)} network sockets")

    try:
        Client(port, "x" + password[1:]).close()
        result("wrong password refused", False)
    except AuthError:
        result("wrong password refused", True)
    try:
        Client(port, password).close()
        result("delay after a wrong password", False)
    except (OSError, AuthError):
        result("delay after a wrong password", True)
    time.sleep(1.5)

    client = Client(port, password)
    try:
        start = time.monotonic()
        client.request(False)
        client.read_update()
        ms = 1000 * (time.monotonic() - start)
        lit = save_png(client, os.path.join(folder, "ivnc-shot.png"))
        result("first image", lit > 0,
               f"{client.width}x{client.height} in {ms:.0f} ms, {lit:.0f}% not black"
               + ("" if lit else " (is the screen on?)"))
        try:
            Client(port, password).close()
            result("second client refused", False)
        except (OSError, AuthError):
            result("second client refused", True)
        count, text = measure(pid, client, 5, incremental=False)
        result("full frames for 5 s", count > 0, text)
        count, text = measure(pid, client, 5, incremental=True)
        result("changes only for 5 s", True, text)
    finally:
        client.close()


def config_checks(server, passwd_file, tmp):
    """The --config file as the device reads it (CoreFoundation), XML and
    binary. View only, loopback only."""
    path = os.path.join(tmp, "config.plist")
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]

    def write(values, fmt):
        with open(path, "wb") as f:
            plistlib.dump(values, f, fmt=fmt)

    # --no-status: the state file of an installed server is not to be touched
    command = [server, "--config", path, "--passwd-file", passwd_file, "--view-only",
               "--no-status"]
    formats = [("XML", plistlib.FMT_XML)]
    if sys.platform != "linux":      # the PC stand-in only reads XML
        formats.append(("binary", plistlib.FMT_BINARY))
    for name, fmt in formats:
        write({"Enabled": False, "Port": port}, fmt)
        r = subprocess.run(command, capture_output=True, text=True, timeout=5)
        result(f"{name} config, disabled: exits", r.returncode == 0 and "disabled" in r.stderr)
        write({"Enabled": True, "Port": port, "Scale": 0.5, "FPS": 5}, fmt)
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        try:
            line = proc.stderr.readline()
            result(f"{name} config, enabled: listens",
                   f"127.0.0.1:{port}" in line and "160x240" in line, line.strip())
            time.sleep(0.2)
            write({"Enabled": False}, fmt)
            proc.send_signal(signal.SIGHUP)
            result(f"{name} config, SIGHUP after disabling: exits", proc.wait(5) == 0)
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.communicate()


def send_input(folder, port, password, actions):
    client = Client(port, password)

    def look(name):
        time.sleep(1.0)
        client.request(False)
        client.read_update()
        save_png(client, os.path.join(folder, name))

    def click(buttons, x, y):
        client.pointer(buttons, x, y)
        time.sleep(0.08)
        client.pointer(0, x, y)

    def swipe(x1, y1, x2, y2):
        client.pointer(1, x1, y1)
        for i in range(1, 16):
            client.pointer(1, x1 + (x2 - x1) * i // 15, y1 + (y2 - y1) * i // 15)
            time.sleep(0.02)
        client.pointer(0, x2, y2)

    w, h = client.width, client.height
    swipes = {"left": (w * 8 // 10, h // 2, w * 2 // 10, h // 2),
              "right": (w * 2 // 10, h // 2, w * 8 // 10, h // 2),
              "up": (w // 2, h * 7 // 10, w // 2, h * 3 // 10),
              "down": (w // 2, h * 3 // 10, w // 2, h * 7 // 10)}
    try:
        look("input-0.png")
        n = 0
        while actions:
            name = actions.pop(0)
            if name == "home":
                click(4, w // 2, h // 2)
            elif name == "lock":
                click(2, w // 2, h // 2)
            elif name == "swipe":
                swipe(*swipes[actions.pop(0)])
            elif name == "wheel":
                click(8 if actions.pop(0) == "up" else 16, w // 2, h // 2)
            elif name == "tap":
                x, y = float(actions.pop(0)), float(actions.pop(0))
                click(1, min(int(x * w), w - 1), min(int(y * h), h - 1))
            elif name in ("type", "enter", "backspace"):
                keys = [ord(c) for c in actions.pop(0)] if name == "type" else \
                    [0xff0d if name == "enter" else 0xff08]
                for keysym in keys:
                    client.key(keysym, 1)
                    client.key(keysym, 0)
                    time.sleep(0.05)
            else:
                raise SystemExit(f"unknown action '{name}'\n{ACTIONS}")
            n += 1
            look(f"input-{n}.png")
            result(f"sent {name}", True, f"compare input-{n - 1}.png and input-{n}.png")
    finally:
        client.close()


def main():
    args = sys.argv[1:]
    if not args or (len(args) > 1 and (args[1] != "--send-input" or len(args) < 3)):
        raise SystemExit(__doc__ + "\n" + ACTIONS)
    folder, actions = os.path.abspath(args[0]), args[2:]
    server = os.path.join(folder, "ivncd")

    def interrupted(sig, frame):
        raise SystemExit(f"interrupted by signal {sig}")

    for sig in (signal.SIGTERM, signal.SIGHUP, signal.SIGALRM):
        signal.signal(sig, interrupted)
    signal.alarm(55)

    tmp = tempfile.mkdtemp(prefix="ivnc-test-")
    proc = log = None
    try:
        password = secrets.token_hex(4)
        passwd_file = os.path.join(tmp, "passwd")
        r = subprocess.run([server, "passwd", "--passwd-file", passwd_file],
                           input=password + "\n", capture_output=True, text=True, timeout=10)
        result("password set", r.returncode == 0 and os.stat(passwd_file).st_mode & 0o777 == 0o600,
               r.stderr.strip())
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        log = open(os.path.join(tmp, "log"), "w+")
        command = [server, "-p", str(port), "--passwd-file", passwd_file]
        if not actions:
            command.append("--view-only")
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        for _ in range(100):
            log.seek(0)
            if "ivncd 0." in log.read() or proc.poll() is not None:
                break
            time.sleep(0.05)
        result("server started", proc.poll() is None)
        if proc.poll() is None:
            if actions:
                send_input(folder, port, password, list(actions))
            else:
                read_only_checks(folder, port, proc.pid, password)
                config_checks(server, passwd_file, tmp)
    except Exception as e:
        result("test run", False, f"{type(e).__name__}: {e}")
    finally:
        signal.alarm(0)
        if proc:
            proc.terminate()
            try:
                code = proc.wait(10)
            except subprocess.TimeoutExpired:
                proc.kill()
                code = "killed"
            result("clean stop", code == 0, f"exit {code}")
        if log:
            log.seek(0)
            print("---- server log ----\n" + log.read().rstrip())
            log.close()
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"passed {sum(results)}, failed {len(results) - sum(results)}")
    print(f"screenshots are in {folder}: they show the screen, delete them afterwards")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
