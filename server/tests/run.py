#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PC tests of ivncd built with fake capture and input (make test).
The groups are independent and run in parallel.  usage: run.py [group...]"""
import io
import os
import plistlib
import random
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from vncclient import AuthError, Client

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVER = os.path.join(ROOT, "build", "host", "ivncd")
PASSWORD = "t3st-pw!"
W, H = 320, 480


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def wait_for(what, seconds=5, message="timed out"):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = what()
        if value:
            return value
        time.sleep(0.02)
    raise AssertionError(message)


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def screen_bytes(seed):
    """A screen with flat areas and detail; alpha is opaque."""
    rnd = random.Random(seed)
    out = bytearray(bytes((seed * 40 % 256, 90, 160, 255)) * (W * H))
    for _ in range(40):
        x, y = rnd.randrange(W - 40), rnd.randrange(H - 40)
        for row in range(rnd.randrange(1, 40)):
            at = ((y + row) * W + x) * 4
            out[at:at + 160] = bytes(rnd.randrange(256) for _ in range(160))
    out[3::4] = b"\xff" * (W * H)
    return out


def bgr(data):
    """Drops the unused fourth byte."""
    out = bytearray(data)
    del out[3::4]
    return bytes(out)


class Server:
    def __init__(self, folder, args=(), env=None, password=PASSWORD, port_option=True):
        self.folder = folder
        self.port = free_port()
        self.screen_file = os.path.join(folder, "screen")
        self.log_file = os.path.join(folder, "events")
        self.err_file = os.path.join(folder, "stderr")
        self.passwd_file = os.path.join(folder, "passwd")
        if password is not None:
            set_password(self.passwd_file, password)
        self.screen(screen_bytes(1))
        environment = dict(os.environ, IVNC_FAKE_SCREEN=self.screen_file,
                           IVNC_FAKE_LOG=self.log_file,
                           ASAN_OPTIONS="exitcode=99", UBSAN_OPTIONS="print_stacktrace=1",
                           **(env or {}))
        self.err = open(self.err_file, "w+")
        self.proc = subprocess.Popen(
            [SERVER, *(["-p", str(self.port)] if port_option else []),
             *(["--passwd-file", self.passwd_file] if password is not None else []),
             *args],
            env=environment, stdin=subprocess.DEVNULL, stderr=self.err, stdout=self.err)
        wait_for(lambda: "ivncd 0." in self.stderr() or self.proc.poll() is not None)
        check(self.proc.poll() is None, "server did not start:\n" + self.stderr())

    def screen(self, data):
        with open(self.screen_file + ".new", "wb") as f:
            f.write(data)
        os.replace(self.screen_file + ".new", self.screen_file)

    def stderr(self):
        with open(self.err_file) as f:
            return f.read()

    def events(self, prefix=""):
        """[(milliseconds, text)] of what the fake device was asked to do."""
        try:
            with open(self.log_file) as f:
                lines = [line.rstrip("\n").split(" ", 1) for line in f
                         if line.endswith("\n")]     # not one half written
        except FileNotFoundError:
            return []
        return [(int(t), text) for t, text in lines if text.startswith(prefix)]

    def inputs(self):
        return [text for _, text in self.events() if text.startswith(("touch", "key"))]

    def client(self, **kw):
        return Client(self.port, kw.pop("password", PASSWORD), **kw)

    def stop(self, sig=signal.SIGTERM):
        if self.proc.poll() is None:
            self.proc.send_signal(sig)
        try:
            code = self.proc.wait(20)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            raise AssertionError("server did not stop")
        err = self.stderr()
        check(code == 0, f"server exit {code}:\n{err}")
        check("Sanitizer" not in err and "runtime error" not in err, err)
        check(PASSWORD not in err, "password in the log")


def set_password(path, password, expect=0):
    r = subprocess.run([SERVER, "passwd", "--passwd-file", path], input=password + "\n",
                       capture_output=True, text=True, timeout=20)
    check((r.returncode == 0) == (expect == 0), f"passwd exit {r.returncode}: {r.stderr}")
    check(password not in r.stderr + r.stdout, "password echoed")
    return r.stderr


def refused(server, **kw):
    try:
        server.client(**kw).close()
    except (AuthError, ConnectionError, OSError) as e:
        return str(e) or "refused"
    return None


def full_frame(client):
    client.request(incremental=False)
    return client.read_update()


def drained(server):
    """Waits for the server to have dropped the current client."""
    n = server.stderr().count("client disconnected")
    return lambda: server.stderr().count("client disconnected") > n


def bye(server, client):
    gone = drained(server)
    client.close()
    wait_for(gone)


# ---- groups ----

def group_passwd(tmp):
    path = os.path.join(tmp, "p")
    check("at least 6" in set_password(path, "abc12", expect=1), "short accepted")
    check(not os.path.exists(path), "file written for a short password")
    check("first 8" in set_password(path, "longpassword"), "no warning above 8")
    check(os.stat(path).st_mode & 0o777 == 0o600, "mode")
    check(os.path.getsize(path) == 8, "size")
    with open(path, "rb") as f:
        check(b"longpass" not in f.read(), "stored in clear")
    set_password(path, "abcdef")
    check(sorted(os.listdir(tmp)) == ["p"], "temporary files left")

    def start(*args):
        r = subprocess.run([SERVER, "-p", str(free_port()), *args], capture_output=True,
                           text=True, timeout=20, env=dict(os.environ, HOME=tmp))
        return r.returncode, r.stderr

    code, err = start()
    check(code == 1 and "ivncd passwd" in err, "started without a password: " + err)
    os.chmod(path, 0o644)
    code, err = start("--passwd-file", path)
    check(code == 1 and "chmod 600" in err, "readable file accepted: " + err)
    os.chmod(path, 0o600)
    os.symlink(path, os.path.join(tmp, "link"))
    check(start("--passwd-file", os.path.join(tmp, "link"))[0] == 1, "symlink accepted")
    with open(os.path.join(tmp, "empty"), "w"):
        pass
    check(start("--passwd-file", os.path.join(tmp, "empty"))[0] == 1, "empty file accepted")
    for bad in (["-f", "31"], ["-f", "0"], ["-p", "70000"], ["-s", "2"], ["--what"]):
        check(start("--passwd-file", path, *bad)[0] == 2, f"accepted {bad}")


def group_auth(tmp):
    server = Server(tmp, env={"IVNC_LOCK_MS": "600"})
    try:
        c = server.client()
        check(c.security_types == [2], f"security types {c.security_types}")
        check((c.width, c.height, c.name) == (W, H, "iVNC"), "server init")
        bye(server, c)

        check("password check failed" in refused(server, password="wrong-pw"), "wrong accepted")
        check(refused(server), "no delay after a failure")
        time.sleep(0.8)
        check(refused(server, password="wrong-pw"), "wrong accepted")
        time.sleep(0.8)
        check(refused(server), "the delay does not grow")
        time.sleep(0.8)
        bye(server, server.client())
        check(refused(server, password="wrong-pw"), "wrong accepted")
        time.sleep(0.8)          # a success resets the delay to one step
        bye(server, server.client())

        # asking for "no authentication" anyway
        c = server.client(password=None)
        c.recv(12)
        c.send(b"RFB 003.008\n")
        c.recv(c.recv(1)[0])
        c.send(b"\x01")
        check(c.closed(), "security type None accepted")
        # a 3.3 client is told to use VNC authentication
        time.sleep(0.2)
        c = server.client(password=None)
        c.recv(12)
        c.send(b"RFB 003.003\n")
        check(struct.unpack(">I", c.recv(4))[0] == 2, "3.3 security type")
        c.close()
        check(not server.events("cap"), "captured without a request")
    finally:
        server.stop()


def group_frames(tmp):
    server = Server(tmp, args=["-f", "15"])
    try:
        first = screen_bytes(1)
        c = server.client()
        time.sleep(0.5)
        check(not server.events("cap"), "captured without a request")
        full_frame(c)
        check(bgr(c.fb) == bgr(first), "full frame differs")

        time.sleep(0.6)          # no request pending: no capture
        n = len(server.events("cap frame"))
        time.sleep(1.0)
        check(len(server.events("cap frame")) == n, "captured without a pending request")

        second = bytearray(first)
        for y in range(100, 130):
            second[(y * W + 50) * 4:(y * W + 90) * 4] = b"\x01\x02\x03\xff" * 40
        second[-4:] = b"\x09\x08\x07\xff"
        server.screen(second)
        c.request()
        rects = c.read_update()
        check(bgr(c.fb) == bgr(second), "partial update differs")
        area = sum(w * h for _, _, w, h in rects)
        check(area < W * H / 10, f"partial update too large: {rects}")
        check(all(x % 16 == 0 and y % 16 == 0 for x, y, _, _ in rects), "tiles")

        # still screen: the rate drops to about 2 per second
        c.request()
        time.sleep(3.5)
        n = len(server.events("cap frame"))
        time.sleep(2.0)
        slow = len(server.events("cap frame")) - n
        check(2 <= slow <= 6, f"{slow} captures in 2 s on a still screen")

        # input brings it back at once
        t0 = time.monotonic()
        c.pointer(1, 10, 10)
        c.pointer(0, 10, 10)
        n = len(server.events("cap frame"))
        wait_for(lambda: len(server.events("cap frame")) >= n + 4, 1.0,
                 "the rate did not come back after input")
        check(time.monotonic() - t0 < 1.0, "slow wake")

        # screen off
        server.screen(bytes((0, 0, 0, 255)) * (W * H))
        c.read_update()
        check(not any(bgr(c.fb)), "black frame")
        c.request()
        time.sleep(1.2)
        n = len(server.events("cap frame"))
        time.sleep(2.0)
        check(len(server.events("cap frame")) - n <= 3, "a black screen is polled too often")
        server.screen(first)
        c.read_update()
        check(bgr(c.fb) == bgr(first), "after the screen came back")

        # rate cap with constant changes
        n = len(server.events("cap frame"))
        t0, frames = time.monotonic(), 0
        while time.monotonic() - t0 < 2:
            server.screen(screen_bytes(2 + frames % 3))
            c.request()
            c.read_update()
            frames += 1
        rate = (len(server.events("cap frame")) - n) / 2
        check(rate <= 16.5, f"{rate} captures per second with -f 15")
        t0, frames = time.monotonic(), 0
        while time.monotonic() - t0 < 2:
            full_frame(c)
            frames += 1
        check(frames / 2 <= 16.5, f"{frames / 2} full frames per second with -f 15")

        bye(server, c)
        check(server.events("cap")[-1][1] == "cap close", "surface not released")

        # a new client gets a fresh full frame; zlib rectangles
        server.screen(second)
        c = server.client(init=False)
        c.client_init(encodings=(6, 0))
        full_frame(c)
        check(bgr(c.fb) == bgr(second), "zlib frame differs")
        bye(server, c)
    finally:
        server.stop()


def group_half(tmp):
    server = Server(tmp, args=["-s", "0.5"])
    try:
        src = screen_bytes(5)
        server.screen(src)
        c = server.client()
        check((c.width, c.height) == (160, 240), "size")
        full_frame(c)
        for y in range(240):
            for x in range(160):
                at = (2 * y * W + 2 * x) * 4
                for i in range(3):
                    mean = (src[at + i] + src[at + 4 + i] + src[at + W * 4 + i] +
                            src[at + W * 4 + 4 + i]) // 4
                    got = c.fb[(y * 160 + x) * 4 + i]
                    check(got == mean, f"pixel {x},{y}: {got} != {mean}")
        c.pointer(1, 80, 120)
        c.pointer(0, 80, 120)
        wait_for(lambda: len(server.inputs()) == 2)
        check(server.inputs()[0] == "touch down 0.5031 0.5021", str(server.inputs()))
        bye(server, c)
    finally:
        server.stop()


def group_input(tmp):
    server = Server(tmp, args=("--keyboard", "hid"))
    try:
        c = server.client()

        def did(action, count, settle=0.3):
            n = len(server.inputs())
            action()
            wait_for(lambda: len(server.inputs()) >= n + count,
                     message=f"expected {count} events, got {server.inputs()[n:]}")
            time.sleep(settle)
            return server.inputs()[n:]

        def click(button, x=100, y=200):
            c.pointer(button, x, y)
            c.pointer(0, x, y)

        got = did(lambda: click(1), 2)
        check(got == ["touch down 0.3141 0.4177", "touch up 0.3141 0.4177"], str(got))
        t = [t for t, _ in server.events("touch")]
        check(t[-1] - t[-2] >= 38, f"touch lasted {t[-1] - t[-2]} ms")

        def drag():
            c.pointer(1, 10, 100)
            for i in range(1, 101):
                c.pointer(1, 10 + i, 100)
                time.sleep(0.004)
            c.pointer(0, 110, 100)

        start = len(server.events("touch"))
        got = did(drag, 3)
        moves = server.events("touch move")
        check(got[0].startswith("touch down") and got[-1] == "touch up 0.3453 0.2094", str(got))
        check(got[-2] == "touch move 0.3453 0.2094", "last position lost: " + got[-2])
        span = server.events("touch")[-1][0] - server.events("touch")[start][0]
        check(3 <= len(moves) <= span / 15 + 2, f"{len(moves)} moves in {span} ms")

        check(did(lambda: click(4), 2) == ["key c 40 1", "key c 40 0"], "right: Home")
        check(did(lambda: click(2), 2) == ["key c 30 1", "key c 30 0"], "middle: lock")

        for button, axis, sign in ((8, 1, 1), (16, 1, -1), (32, 0, 1), (64, 0, -1)):
            got = did(lambda: click(button, 160, 240), 3, settle=0.4)
            points = [[float(v) for v in line.split()[2:]] for line in got]
            check(got[0].startswith("touch down") and got[-1].startswith("touch up"), str(got))
            moved = (points[-1][axis] - points[0][axis]) * sign
            check(0.07 < moved < 0.14, f"wheel {button}: {got}")

        def two_notches():
            click(16, 160, 240)
            click(16, 160, 240)

        got = did(two_notches, 3, settle=0.4)
        check(sum("down" in g for g in got) == 1, "two notches, two touches: " + str(got))
        check(float(got[-1].split()[3]) < 0.36, str(got))
        got = did(lambda: click(16, 160, 2), 3, settle=0.4)
        check(got[0].endswith("0.5000"), "wheel at the edge: " + got[0])

        def type_keys(*events):
            for keysym, down in events:
                c.key(keysym, down)

        def tap_keys(*keysyms):
            type_keys(*[(k, d) for k in keysyms for d in (1, 0)])

        def usage(u, down):
            return f"key 7 {u:x} {down}"

        def stroke(u):
            return [usage(u, 1), usage(u, 0)]

        shift, alt, cmd = 0xe1, 0xe2, 0xe3
        check(did(lambda: tap_keys(ord("a")), 2) == stroke(0x04), "a")
        check(did(lambda: tap_keys(ord("A")), 4) ==
              [usage(shift, 1), *stroke(0x04), usage(shift, 0)], "A without shift")
        got = did(lambda: type_keys((0xffe1, 1), (ord("A"), 1), (ord("A"), 0), (0xffe1, 0)), 4)
        check(got == [usage(shift, 1), *stroke(0x04), usage(shift, 0)], "A with shift " + str(got))
        got = did(lambda: type_keys((0xffe1, 1), (ord(";"), 1), (0xffe1, 0)), 6)
        check(got == [usage(shift, 1), usage(shift, 0), *stroke(0x33), usage(shift, 1),
                      usage(shift, 0)], "; while shift is held " + str(got))
        got = did(lambda: type_keys((0xffeb, 1), (ord("v"), 1), (0xffeb, 0)), 4)
        check(got == [usage(cmd, 1), *stroke(0x19), usage(cmd, 0)], "Cmd+v " + str(got))
        got = did(lambda: tap_keys(0xff0d, 0xff08, 0xff09, 0xff1b, 0xff51, 0xff52, 0xff53,
                                   0xff54), 16)
        want = [e for u in (0x28, 0x2a, 0x2b, 0x29, 0x50, 0x52, 0x4f, 0x51) for e in stroke(u)]
        check(got == want, "special keys " + str(got))
        got = did(lambda: tap_keys(0xe9), 6)        # e acute
        check(got == [usage(alt, 1), *stroke(0x08), usage(alt, 0), *stroke(0x08)], str(got))
        got = did(lambda: tap_keys(0x10000e0), 6)   # a grave as Unicode keysym
        check(got == [usage(alt, 1), *stroke(0x35), usage(alt, 0), *stroke(0x04)], str(got))
        n = len(server.inputs())
        tap_keys(0xfe03, 0x20ac, 0xffbe, 0)
        time.sleep(0.3)
        check(len(server.inputs()) == n, "unknown keys must be ignored")
        check("key" not in server.stderr() and "touch" not in server.stderr(), "input in the log")
        bye(server, c)
    finally:
        server.stop()

    server = Server(tmp, args=["--view-only"])
    try:
        os.unlink(server.log_file) if os.path.exists(server.log_file) else None
        c = server.client()
        for b in (1, 0, 4, 0, 8, 0):
            c.pointer(b, 5, 5)
        c.key(ord("x"), 1)
        full_frame(c)
        check(not server.inputs(), "view only: " + str(server.inputs()))
        bye(server, c)
    finally:
        server.stop()


def press_everything(server, c):
    n = len(server.inputs())
    c.pointer(1, 100, 100)
    c.pointer(5, 120, 100)     # left and right
    c.key(0xffe1, 1)
    c.key(0xff51, 1)
    wait_for(lambda: len(server.inputs()) >= n + 4)


def all_released(server):
    state = {}
    for line in server.inputs():
        part = line.split()
        if part[0] == "touch":
            state["touch"] = part[1] != "up"
        else:
            state[part[1], part[2]] = part[3] == "1"
    return not any(state.values())


def group_keyboard(tmp):
    server = Server(tmp, args=("--keyboard", "gs"))
    try:
        c = server.client()
        keys = [0x61, 0x41, 0xe8, 0x01000000 | 0x20ac, 0xff0d, 0xff08, 0xff09]
        for k in keys:
            c.key(k, 1)
            c.key(k, 0)
        want = ["text %x" % v for v in (0x61, 0x41, 0xe8, 0x20ac, 13, 8, 9)]
        wait_for(lambda: len(server.events("text")) >= len(want), message="no text")
        check([e for _, e in server.events("text")] == want, str(server.events("text")))
        check(not server.events("key "), "text also sent as HID keys")
        # shortcuts and special keys stay HID
        for down, k in ((1, 0xffe3), (1, 0x61), (0, 0x61), (0, 0xffe3), (1, 0xff51), (0, 0xff51)):
            c.key(k, down)
        wait_for(lambda: len(server.events("key ")) >= 6, message="no HID keys")
        check([e for _, e in server.events("key ")] ==
              ["key 7 e0 1", "key 7 4 1", "key 7 4 0", "key 7 e0 0",
               "key 7 50 1", "key 7 50 0"], str(server.events("key ")))
        c.close()
    finally:
        server.stop()

    log = os.path.join(tmp, "keytest")
    env = dict(os.environ, IVNC_KEYTEST_MS="0", IVNC_FAKE_LOG=log)

    def keytest(*args):
        return subprocess.run([SERVER, "keytest", *args], env=env, capture_output=True,
                              stdin=subprocess.DEVNULL, timeout=20)

    def events():
        with open(log) as f:
            got = [line.split(" ", 1)[1].strip() for line in f]
        os.remove(log)
        return got

    r = keytest("--method", "gs", "a\u00e8\n\U0001f600")
    check(r.returncode == 0, str(r))
    check(events() == ["method gs", "text 61", "text e8", "text d", "text 1f600",
                       "inj close"], "gs keytest")
    for method in ("hid", "hid-sender0", "hid-home", "hid-attached"):
        r = keytest("--method", method, "aB")
        check(r.returncode == 0, str(r))
        check(events() == ["method " + method, "key 7 4 1", "key 7 4 0", "key 7 e1 1",
                           "key 7 5 1", "key 7 5 0", "key 7 e1 0", "inj close"], method)
    check(keytest("--method", "nope", "a").returncode == 1, "unknown method accepted")
    check(keytest("a").returncode == 2, "missing method accepted")


def photo_bytes(seed):
    """Smooth colour gradients with a little noise: worth sending as JPEG."""
    rnd = random.Random(seed)
    out = bytearray(W * H * 4)
    for y in range(H):
        for x in range(W):
            at = (y * W + x) * 4
            n = rnd.randrange(6)
            out[at:at + 4] = bytes(((x // 2 + n) % 256, (y // 3 + n) % 256,
                                    ((x + y) // 4 + n) % 256, 255))
    return out


def text_bytes():
    """White with black marks, as in a page of text."""
    rnd = random.Random(3)
    out = bytearray(b"\xff" * (W * H * 4))
    for _ in range(2500):
        x, y = rnd.randrange(W - 5), rnd.randrange(H - 8)
        for row in range(rnd.randrange(2, 8)):
            at = ((y + row) * W + x) * 4
            out[at:at + 8] = b"\0\0\0\xff" * 2
    return out


def group_encodings(tmp):
    """Tight, ZRLE and Zlib, compared with the screen."""
    server = Server(tmp)
    quality = [7, -224, -24]         # Tight, LastRect, quality level 8
    screens = [screen_bytes(1), text_bytes(), photo_bytes(2), screen_bytes(5)]

    def shown(c, screen, incremental=True):
        server.screen(screen)
        c.request(incremental)
        rects = c.read_update()
        check(rects, "empty update")
        return rects

    def error(c, screen):
        a, b = bgr(c.fb), bgr(screen)
        return sum(abs(p - q) for p, q in zip(a, b)) / len(a)

    try:
        for name, encodings in (("zlib", [6]), ("zrle", [16]), ("tight", [7, -224]),
                                ("tight without LastRect", [7]),
                                ("tight level 9", [7, -224, -247])):
            server.screen(screens[0])
            c = server.client(init=False)
            c.client_init(encodings)
            kinds = set()
            for i, screen in enumerate(screens):
                shown(c, screen, incremental=i > 0)
                kinds.update(c.kinds)
                check(bgr(c.fb) == bgr(screen), f"{name}: screen {i} differs")
            check(not c.jpegs, f"{name}: JPEG without a quality request")
            if name.startswith("tight"):
                # solid areas are only split off for viewers with LastRect
                want = {"palette", "copy"} | ({"fill"} if -224 in encodings else set())
                check(want <= kinds, f"{name}: only {kinds}")
            check(c.zlib_headers and all(h == b"\x78\x01" for h in c.zlib_headers.values()),
                  f"{name}: not level 1: {c.zlib_headers}")
            c.close()
            time.sleep(0.2)

        server.screen(screens[2])
        c = server.client(init=False)
        c.client_init(quality)
        shown(c, screens[2], incremental=False)
        check(c.jpegs, f"no JPEG: {c.kinds}")
        check(error(c, screens[2]) < 6, f"JPEG too far off: {error(c, screens[2]):.1f}")
        from PIL import Image
        table = Image.open(io.BytesIO(c.jpegs[0])).quantization[0]
        check(table[0] == 8, f"quality 8 not capped at 75: first quantiser {table[0]}")
        check(c.bytes_in < W * H, f"JPEG screen of {c.bytes_in} bytes")
        shown(c, screens[1])
        check(bgr(c.fb) == bgr(screens[1]), "text must stay exact")
        c.close()

        # unusual pixel formats with Tight must not take the server down
        for bpp, depth, top, shifts in ((8, 8, (7, 7, 3), (0, 3, 6)),
                                        (16, 16, (31, 63, 31), (11, 5, 0)),
                                        (24, 24, (255, 255, 255), (16, 8, 0)),
                                        (32, 30, (1023, 1023, 1023), (20, 10, 0)),
                                        (32, 24, (15, 15, 15), (8, 4, 0))):
            time.sleep(0.2)
            c = server.client(init=False)
            c.client_init(quality)
            c.send(struct.pack(">BxxxBBBBHHHBBBxxx", 0, bpp, depth, 0, 1, *top, *shifts))
            c.request(False)
            try:
                check(c.recv(4)[0] == 0, "no update")
            except ConnectionError:
                pass
            c.close()
        time.sleep(0.3)
        check(server.proc.poll() is None, "server died")
    finally:
        server.stop()


def group_slow(tmp):
    """A viewer that does not keep up: nothing piles up, input is still read."""
    server = Server(tmp)
    try:
        old, new = screen_bytes(1), screen_bytes(7)
        c = server.client(rcvbuf=4096)
        c.request(False)                     # 600 KB raw: it cannot all be queued
        time.sleep(0.6)
        frames = len(server.events("cap frame"))
        server.screen(new)
        c.pointer(1, 100, 200)
        c.pointer(0, 100, 200)
        c.request(True)
        wait_for(lambda: len(server.events("touch")) == 2,
                 message="input not read while sending")
        time.sleep(0.5)
        check(len(server.events("cap frame")) == frames,
              "captured before the last update was written")
        c.read_update()
        check(bgr(c.fb) == bgr(old), "first update")
        c.read_update()
        check(bgr(c.fb) == bgr(new), "second update is not the latest screen")

        # something else than input in the middle of an update waits for its end
        c.request(False)
        time.sleep(0.3)
        c.set_encodings((0,))
        c.pointer(1, 5, 5)
        c.read_update()
        wait_for(lambda: len(server.events("touch")) == 3, message="not read afterwards")

        # leaving in the middle of an update, with the button down
        c.request(False)
        time.sleep(0.3)
        gone = drained(server)
        c.close()
        wait_for(gone, message="client not dropped")
        check(all_released(server), "input left pressed")

        c = server.client(rcvbuf=4096)
        c.request(False)
        time.sleep(0.3)
        c.pointer(1, 100, 100)
        wait_for(lambda: server.events("touch down"), message="not down")
        gone = drained(server)
        wait_for(gone, seconds=12, message="a stuck viewer is kept for ever")
        check(all_released(server), "input left pressed after the timeout")
        c.close()
        time.sleep(0.2)
        bye(server, server.client())
    finally:
        server.stop()


def group_refine(tmp):
    """What went out as JPEG is sent again, exactly, once the screen is still."""
    server = Server(tmp)
    try:
        first, second = photo_bytes(2), photo_bytes(9)
        server.screen(first)
        c = server.client(init=False)
        c.client_init([7, -224, -26])                    # quality level 6
        full_frame(c)
        check(c.jpegs and bgr(c.fb) != bgr(first), "no lossy first frame")

        def settle(screen, seconds=6):
            start, updates = time.monotonic(), 0
            while bgr(c.fb) != bgr(screen):
                check(time.monotonic() - start < seconds, "never became exact")
                c.request()
                rects = c.read_update()
                updates += 1
                check(not c.jpegs, "JPEG in a refinement")
                check(max(h for _, _, _, h in rects) <= 64, f"band too tall: {rects}")
            return time.monotonic() - start, updates

        took, bands = settle(first)
        check(took >= 0.3 and bands >= 480 // 64, f"refined in {took:.2f} s, {bands} updates")

        # nothing left to do: the next request stays open until a change
        c.request()
        c.sock.settimeout(1.5)
        try:
            c.sock.recv(1, socket.MSG_PEEK)
            raise AssertionError("an update although nothing changed")
        except socket.timeout:
            pass
        c.sock.settimeout(10)

        # a change in the middle of the refinement goes out first
        server.screen(second)
        c.read_update()
        check(c.jpegs, "a change is not sent as JPEG")
        for _ in range(3):
            c.request()
            c.read_update()
            check(not c.jpegs, "not refining")
        server.screen(first)
        c.request()
        c.read_update()
        check(c.jpegs, "refinement not interrupted by a change")
        settle(first)

        # input puts the refinement off
        server.screen(second)
        c.request()
        c.read_update()
        start = time.monotonic()
        c.request()
        for _ in range(8):
            time.sleep(0.15)
            c.pointer(0, 1, 1)
        c.read_update()
        check(time.monotonic() - start >= 1.4, "refined while there was input")
        settle(second)
        c.close()
    finally:
        server.stop()


def group_flow(tmp):
    """Fence and ContinuousUpdates."""
    server = Server(tmp)
    encodings = [7, -224, -26, -312, -313]
    screens = [screen_bytes(i) for i in range(8)]

    def connect():
        time.sleep(0.2)
        c = server.client(init=False)
        c.client_init(encodings)
        return c

    def messages(c, seconds):
        """Everything that arrives within a time: the message types."""
        got, end = [], time.monotonic() + seconds
        while time.monotonic() < end:
            c.sock.settimeout(max(end - time.monotonic(), 0.01))
            try:
                c.sock.recv(1, socket.MSG_PEEK)
            except socket.timeout:
                break
            c.sock.settimeout(10)
            kind = c.read_message()
            got.append(kind)
            if kind == 0:
                _, count = struct.unpack(">BH", c.recv(3))
                read_rects(c, count)
        c.sock.settimeout(10)
        return got

    def read_rects(c, count):
        # let read_update do it: hand it back the header it expects
        real, pending = c.recv, [struct.pack(">BH", 0, count)]

        def recv(n):
            return pending.pop() if pending else real(n)

        c.recv, c.read_message = recv, lambda: 0
        try:
            c.read_update()
        finally:
            del c.recv, c.read_message

    def changes(c, count, gap=0.25):
        got = []
        for i in range(count):
            server.screen(screens[i % 8])
            got += messages(c, gap)
        return got

    try:
        server.screen(screens[7])
        c = connect()
        messages(c, 0.5)
        check(c.ends_of_continuous == 1, "continuous updates not announced")
        check(c.fences and c.fences[0] == (0x80000000, b""), f"fence: {c.fences[:2]}")

        # a fence of the viewer comes back, without the request bit
        c.fences.clear()
        c.fence(0x80000007, b"hello")
        messages(c, 0.2)
        check((3, b"hello") in c.fences, f"no answer: {c.fences[:4]}")

        # updates without requests
        c.continuous(1)
        got = changes(c, 4)
        check(got.count(0) >= 4, f"only {got.count(0)} updates without requests")

        # small fences while something happens, none on a still screen
        server.screen(screens[1])
        messages(c, 0.3)
        c.fences.clear()
        messages(c, 1.0)
        check(len(c.fences) >= 12, f"{len(c.fences)} fences in an active second")
        messages(c, 2.5)
        c.fences.clear()
        messages(c, 1.0)
        check(len(c.fences) <= 1, f"{len(c.fences)} fences with a still screen")

        # without answers no more than two updates are in flight
        c.answer_fences = False
        c.fences.clear()
        got = changes(c, 6, 0.3)
        check(1 <= got.count(0) <= 2, f"{got.count(0)} updates in flight")
        pings = sum(1 for flags, p in c.fences if p[:1] == b"p")
        check(pings <= 12, f"{pings} unanswered fences")
        c.answer_fences = True
        for flags, payload in list(c.fences):
            c.fence(flags & 3, payload)
        got = messages(c, 1.0)
        check(0 in got, "not resumed after the answers")

        # a viewer that never answers is not stuck for ever
        c.answer_fences = False
        changes(c, 3, 0.2)
        time.sleep(5.2)                      # read what was sent meanwhile
        check(0 in messages(c, 0.3), "stuck without answers")
        c.answer_fences = True
        time.sleep(5.2)                      # the old ones are given up
        messages(c, 0.5)
        check(0 in changes(c, 1, 0.4), "stuck after the viewer answers again")

        # junk answers are ignored
        for payload in (b"", b"u", b"u\xff\xff\xff\xff", b"p\0\0\0\0", b"x" * 64):
            c.fence(0, payload)

        # the refinement works without requests too
        photo = photo_bytes(4)
        server.screen(photo)
        end = time.monotonic() + 6
        while bgr(c.fb) != bgr(photo):
            check(time.monotonic() < end, "never exact")
            messages(c, 0.3)

        # off again: it says so and then waits for requests
        c.continuous(0)
        before = c.ends_of_continuous
        messages(c, 0.3)
        check(c.ends_of_continuous == before + 1, "no end of continuous updates")
        check(0 not in changes(c, 2), "updates after switching off")
        c.request()
        check(0 in messages(c, 0.5), "a request is not answered")
        c.continuous(1, 60000, 60000, 60000, 60000)     # clipped away
        check(0 not in changes(c, 2), "update for an empty region")
        c.continuous(1, 0, 0, 16, 16)
        server.screen(screens[2])
        c.sock.settimeout(5)
        rects = c.read_update()
        check(all(x + w <= 16 and y + h <= 16 for x, y, w, h in rects), f"region: {rects}")
        gone = drained(server)
        c.close()
        wait_for(gone)
        check("round trip" in server.stderr(), "no delay statistics")

        def rejected(data, what, extensions=True):
            time.sleep(0.2)
            c = server.client(init=False)
            c.client_init(encodings if extensions else [0])
            messages(c, 0.2)
            gone = drained(server)
            c.send(data)
            check(c.closed(), what + " accepted")
            wait_for(gone)

        rejected(struct.pack(">BxxxIB", 248, 0, 65) + bytes(65), "a fence of 65 bytes")
        rejected(struct.pack(">BxxxIB", 248, 0x80000000, 255), "a fence of 255 bytes")
        rejected(struct.pack(">BxxxIB", 248, 0, 0), "an unannounced fence", extensions=False)
        rejected(struct.pack(">BBHHHH", 150, 1, 0, 0, 1, 1), "unannounced continuous updates",
                 extensions=False)

        c = connect()
        c.send(struct.pack(">BxxxIB", 248, 0, 60) + b"abc")      # cut short
        gone = drained(server)
        time.sleep(0.2)
        c.close()
        wait_for(gone, seconds=12, message="half a fence")
        time.sleep(0.3)
        check(server.proc.poll() is None, "server died")
    finally:
        server.stop()


def group_release(tmp):
    server = Server(tmp)
    try:
        c = server.client()
        press_everything(server, c)
        check(not all_released(server), "nothing held")
        c.close()
        wait_for(lambda: all_released(server), 2, "not released on disconnect")

        time.sleep(0.2)
        c = server.client()
        c.pointer(1, 100, 100)
        wait_for(lambda: not all_released(server))
        c.send(b"\x05\x01")      # half a message, then silence
        wait_for(lambda: all_released(server), 9, "not released when a client stalls")
        check(c.closed(), "stalled client kept")

        time.sleep(0.2)
        c = server.client()
        t0 = time.monotonic()
        c.pointer(4, 1, 1)
        wait_for(lambda: not all_released(server))
        wait_for(lambda: all_released(server), 7, "Home held for ever")
        check(4.5 < time.monotonic() - t0 < 6.5, "Home hold limit")
        bye(server, c)
    finally:
        server.stop()


def group_signals(tmp):
    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        server = Server(tmp)
        c = server.client()
        press_everything(server, c)
        server.stop(sig)
        check(all_released(server), f"not released on {sig.name}")
        check(c.closed(), "client not closed")
        names = [text for _, text in server.events()]
        check(names[-1] == "inj close", str(names[-3:]))
        os.unlink(server.log_file)

    server = Server(tmp, env={"IVNC_IDLE_MS": "700"})
    try:
        c = server.client()
        press_everything(server, c)
        t0 = time.monotonic()
        wait_for(lambda: all_released(server), 3, "no release after inactivity")
        check(time.monotonic() - t0 > 0.5, "released too early")
        bye(server, c)
    finally:
        server.stop()


def group_clients(tmp):
    server = Server(tmp, env={"IVNC_HANDSHAKE_MS": "1000"})
    try:
        a = server.client()
        full_frame(a)
        check(refused(server), "second client accepted")
        check("second client refused" in server.stderr(), "not logged")
        server.screen(screen_bytes(3))
        a.request()
        a.read_update()
        check(bgr(a.fb) == bgr(screen_bytes(3)), "first client broken")
        bye(server, a)

        # silent and half done handshakes are dropped
        for partial in (b"", b"RFB 00", b"RFB 003.008\n", b"RFB 003.008\n\x02"):
            c = server.client(password=None)
            c.send(partial)
            t0 = time.monotonic()
            check(c.closed(9), f"kept: {partial}")
            check(time.monotonic() - t0 < 8, "too slow")
            time.sleep(0.2)
        # one byte at a time does not help
        c = server.client(password=None)
        t0 = time.monotonic()
        try:
            for byte in b"RFB 003.008\n":
                c.send(bytes([byte]))
                time.sleep(0.4)
        except OSError:
            pass
        check(c.closed(9) and time.monotonic() - t0 < 9, "slow handshake kept")
        time.sleep(0.2)
        bye(server, server.client())
    finally:
        server.stop()


def group_malformed(tmp):
    server = Server(tmp, env={"IVNC_LOCK_MS": "1", "IVNC_HANDSHAKE_MS": "1500"})
    try:
        def send_raw(data, expect_close=True):
            c = server.client()
            c.send(data)
            if expect_close:
                check(c.closed(9), f"kept after {data[:20]!r}")
                c.close()
                time.sleep(0.1)
            else:
                full_frame(c)
                bye(server, c)

        for junk in (b"GET / HTTP/1.1\r\n\r\n", b"\x00" * 12, b"RFB 999.999\n", b"\xff" * 4096):
            c = server.client(password=None)
            c.send(junk)
            check(c.closed(9), f"kept after {junk[:12]!r}")
            time.sleep(0.1)

        send_raw(b"\xc8" * 16)                                   # unknown type
        send_raw(struct.pack(">BBHII", 7, 1, 0, 0, 4096))        # file transfer
        send_raw(struct.pack(">BBH", 8, 2, 0))                   # set scale
        send_raw(struct.pack(">BBH", 15, 2, 0))                  # PalmVNC scale
        send_raw(struct.pack(">BBHI", 11, 0, 0, 100))            # text chat
        send_raw(struct.pack(">BBHHH", 10, 1, 1, 1, 0)[:6])      # server input
        send_raw(struct.pack(">BxxxI", 6, 0x7fffffff))           # huge clipboard
        send_raw(struct.pack(">BxxxI", 6, 100) + b"abc")         # truncated clipboard
        send_raw(struct.pack(">BxH", 2, 65535) + bytes(10))      # truncated encodings
        send_raw(b"\x03\x00\x00")                                # truncated request
        send_raw(struct.pack(">BxxxI", 6, 5) + b"hello", expect_close=False)
        send_raw(struct.pack(">BBHHHH", 3, 0, 9999, 9999, 65535, 65535), expect_close=False)
        send_raw(struct.pack(">BBHH", 5, 1, 65535, 65535) + struct.pack(">BBHH", 5, 0, 0, 0),
                 expect_close=False)
        # pixel formats the client may choose
        for bpp, depth, peak in ((16, 16, (31, 63, 31)), (8, 8, (7, 7, 3))):
            c = server.client(init=False)
            c.client_init(encodings=(16, 0))
            c.send(struct.pack(">BxxxBBBBHHHBBBxxx", 0, bpp, depth, 0, 1, *peak, 0, 5, 11))
            c.request(incremental=False)
            check(c.recv(1) == b"\x00", "no update")
            bye(server, c)

        # truncated at every point of a valid session, and random noise
        rnd = random.Random(7)
        stream = (b"\x00" + struct.pack(">BxHi", 2, 1, 0) +
                  struct.pack(">BBHHHH", 3, 1, 0, 0, W, H) + struct.pack(">BBHH", 5, 1, 3, 3) +
                  struct.pack(">BBxxI", 4, 1, 65))
        for cut in range(len(stream) + 1):
            c = server.client(init=False)
            c.send(stream[:cut])
            c.close()
            time.sleep(0.03)
        for _ in range(60):
            try:
                c = server.client(init=False)
                c.send(b"\x00" + rnd.randbytes(rnd.randrange(1, 200)))
                c.close()
            except (ConnectionError, AuthError, OSError):
                pass
            time.sleep(0.05)
        time.sleep(0.5)
        c = server.client()
        full_frame(c)
        bye(server, c)
        check(all_released(server), "something left pressed")
    finally:
        server.stop()


def sockets_of(pid):
    """(protocol, local address, state) of every socket the process holds."""
    inodes = set()
    for fd in os.listdir(f"/proc/{pid}/fd"):
        try:
            target = os.readlink(f"/proc/{pid}/fd/{fd}")
        except OSError:
            continue
        if target.startswith("socket:["):
            inodes.add(target[8:-1])
    found = []
    for proto in ("tcp", "tcp6", "udp", "udp6", "raw", "raw6"):
        with open(f"/proc/{pid}/net/{proto}") as f:
            for line in f.readlines()[1:]:
                part = line.split()
                if part[9] in inodes:
                    found.append((proto, part[1], part[3]))
                    inodes.remove(part[9])
    check(not inodes, f"{len(inodes)} other sockets")
    return found


def other_address():
    """An address of this machine that is not loopback (no packet is sent)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("10.255.255.255", 9))
        except OSError:
            return None
        address = s.getsockname()[0]
    return None if address.startswith("127.") else address


def cannot_connect(host, port):
    try:
        socket.create_connection((host, port), timeout=2).close()
    except OSError:
        return True
    return False


def group_network(tmp):
    server = Server(tmp)
    try:
        want = ("tcp", f"0100007F:{server.port:04X}", "0A")
        check(sockets_of(server.proc.pid) == [want], str(sockets_of(server.proc.pid)))
        c = server.client()
        full_frame(c)
        got = sockets_of(server.proc.pid)
        check(all(p == "tcp" and a.startswith("0100007F:") for p, a, _ in got) and
              len(got) == 2, str(got))
        check(cannot_connect("::1", server.port), "listening on ::1")
        if other_address():
            check(cannot_connect(other_address(), server.port), "listening on the network")
        else:
            print("  network: no non-loopback address, connection from outside not tried")
        bye(server, c)
    finally:
        server.stop()
    server = Server(tmp, args=["--lan"])
    try:
        got = sockets_of(server.proc.pid)
        check(got == [("tcp", f"00000000:{server.port:04X}", "0A")], str(got))
        check("NOT encrypted" in server.stderr(), "no warning")
    finally:
        server.stop()


def write_config(path, values=None, raw=None):
    with open(path + ".new", "wb") as f:
        f.write(raw if raw is not None else plistlib.dumps(values))
    os.replace(path + ".new", path)


def group_config(tmp):
    path = os.path.join(tmp, "config.plist")
    port = free_port()

    def exits(*args):
        r = subprocess.run([SERVER, "--config", path, "--passwd-file",
                            os.path.join(tmp, "none"), *args], capture_output=True,
                           text=True, timeout=20, stdin=subprocess.DEVNULL)
        check(r.returncode == 0 and "disabled" in r.stderr and "ivncd 0." not in r.stderr,
              f"exit {r.returncode}: {r.stderr}")

    exits()                                                  # missing file
    for raw in (b"", b"garbage", b"bplist00\x01\x02", b"<plist><dict><key>Enabled</key><true/>",
                b"x" * 100000):
        write_config(path, raw=raw)
        exits()
    for values in ({}, {"Enabled": False}, {"Enabled": "yes"}, {"Enabled": 1},
                   {"enabled": True}, {"AllowLAN": True, "Port": port}):
        write_config(path, values)
        exits()
        exits("--lan", "-p", str(port))                      # options do not enable

    def start(values, *args):
        write_config(path, values)
        server = Server(tmp, args=["--config", path, *args], port_option=False)
        server.port = next((int(a) for o, a in zip(args, args[1:]) if o == "-p"),
                           values.get("Port"))
        return server

    def listens(server, address="0100007F"):
        got = [(a, st) for _, a, st in sockets_of(server.proc.pid) if st == "0A"]
        check(got == [(f"{address}:{server.port:04X}", "0A")], str(got))

    def size(server):
        c = server.client()
        value = (c.width, c.height)
        bye(server, c)
        return value

    # wrong types and values: the safe default, never the network
    for lan in ("true", 1, 0.5, "YES", [True]):
        server = start({"Enabled": True, "Port": port, "AllowLAN": lan, "FPS": 99,
                        "Scale": 2, "ViewOnly": "no"})
        try:
            listens(server)
            check("AllowLAN is not" in server.stderr() and "FPS is not" in server.stderr() and
                  "view only" in server.stderr(), server.stderr())
            check(size(server) == (W, H), "scale")
        finally:
            server.stop()
    for bad_port in ("5901", 0, 70000, 5900.5, True):
        write_config(path, {"Enabled": True, "Port": bad_port, "ViewOnly": True})
        r = subprocess.Popen([SERVER, "--config", path, "--passwd-file", server.passwd_file],
                             stderr=subprocess.PIPE, text=True, stdin=subprocess.DEVNULL)
        line = ""
        while "5900" not in line:                # 5900 may be busy on this PC
            line = r.stderr.readline()
            check(line, f"Port {bad_port!r} did not give 5900")
        check("0.0.0.0" not in line, line)
        r.terminate()
        r.communicate(timeout=20)

    # good values, and the command line wins over them
    server = start({"Enabled": True, "Port": port, "Scale": 0.5, "FPS": 5, "AllowLAN": False,
                    "ViewOnly": False, "Password": "ignored"})
    try:
        listens(server)
        check(size(server) == (160, 240), "scale 0.5")
    finally:
        server.stop()
    other = free_port()
    server = start({"Enabled": True, "Port": port, "Scale": 1}, "-p", str(other), "-s", "0.5")
    try:
        listens(server)
        check(size(server) == (160, 240), "command line scale")
    finally:
        server.stop()

    # SIGHUP reads the file again
    base = {"Enabled": True, "Port": port}
    server = start(base)
    try:
        def hup(values=None, raw=None, message="configuration read again"):
            n = server.stderr().count(message)
            write_config(path, values, raw)
            server.proc.send_signal(signal.SIGHUP)
            wait_for(lambda: server.stderr().count(message) > n,
                     message=f"no '{message}':\n{server.stderr()}")
            time.sleep(0.2)

        c = server.client()
        full_frame(c)
        hup({**base, "FPS": 15})
        full_frame(c)                                        # still connected

        hup({**base, "AllowLAN": True})
        check(c.closed(), "client kept when the listener changed")
        listens(server, "00000000")
        hup({**base, "AllowLAN": "maybe"})
        listens(server)

        server.port = free_port()
        old = port
        hup({**base, "Port": server.port})
        listens(server)
        check(cannot_connect("127.0.0.1", old), "old port still open")

        hup({"Enabled": True, "Port": server.port, "Scale": 0.5})
        check(size(server) == (160, 240), "scale after SIGHUP")

        # a new password is taken too
        set_password(server.passwd_file, "another-1")
        hup({"Enabled": True, "Port": server.port})
        check(refused(server), "old password still valid")
        time.sleep(1.2)
        c = server.client(password="another-1")
        press_everything(server, c)
        write_config(path, {"Enabled": False})
        server.proc.send_signal(signal.SIGHUP)
        check(server.proc.wait(10) == 0, "exit status")
        check(all_released(server), "input left pressed")
        check(c.closed(), "client kept")
        server.stop()
    finally:
        server.stop()

    for last in (b"broken", None):
        server = start(base)
        try:
            if last is None:
                os.unlink(path)
            else:
                write_config(path, raw=last)
            server.proc.send_signal(signal.SIGHUP)
            check(server.proc.wait(10) == 0, "did not quit")
        finally:
            server.stop()


def group_panel(tmp):
    """What the settings panel relies on."""
    folder = os.path.join(tmp, "ivnc")
    path = os.path.join(tmp, "config.plist")
    notify = os.path.join(tmp, "notify")
    status = os.path.join(folder, "status")
    env = {"IVNC_DIR": folder, "IVNC_FAKE_NOTIFY": notify, "HOME": tmp}
    bumps = [0]

    def changed():
        bumps[0] += 1
        with open(notify, "w") as f:
            f.write(str(bumps[0]))

    def read_status():
        try:
            with open(status) as f:
                return dict(part.split("=", 1) for part in f.read().split())
        except FileNotFoundError:
            return {}

    def state(**want):
        wait_for(lambda: all(read_status().get(k) == str(v) for k, v in want.items()),
                 message=f"status {read_status()}, wanted {want}")

    def passwd(line):
        return subprocess.run([SERVER, "passwd", "--stdin"], input=line, capture_output=True,
                              text=True, timeout=20, env=dict(os.environ, **env)).returncode

    def run():
        return subprocess.run([SERVER, "--config", path], capture_output=True, text=True,
                              timeout=20, stdin=subprocess.DEVNULL,
                              env=dict(os.environ, **env))

    port = free_port()
    values = {"Enabled": True, "Port": port}
    write_config(path, values)
    os.mkdir(folder)
    r = run()
    check(r.returncode == 0 and "password" in r.stderr, f"no password: {r.returncode} {r.stderr}")
    state(state="error", message="no-password", port=port, lan=0)
    os.remove(status)
    os.rmdir(folder)

    check(passwd("abc\n") == 3, "short")
    check(passwd("abcdef\x01\n") == 4, "characters")
    check(passwd("abcdefg\u00e8\n") == 4, "non ASCII")
    check(passwd("x" * 200 + "\n") == 1, "very long")
    check(passwd(PASSWORD + "\n") == 0, "not saved")
    check(os.stat(folder).st_mode & 0o777 == 0o700, "folder mode")
    check(os.stat(os.path.join(folder, "passwd")).st_mode & 0o777 == 0o600, "file mode")

    server = Server(tmp, args=["--config", path], env=env, port_option=False, password=None)
    server.port = port
    try:
        state(state="listening", port=port, lan=0, message="ok", pid=server.proc.pid)
        check(os.stat(status).st_mode & 0o777 == 0o600, "status mode")
        photo = photo_bytes(2)
        server.screen(photo)
        c = server.client(password=PASSWORD, init=False)
        c.client_init([7, -224, -23])                    # quality level 9
        state(state="connected")

        def quantiser():
            from PIL import Image
            full_frame(c)
            return Image.open(io.BytesIO(c.jpegs[0])).quantization[0][0]

        check(quantiser() == 8, "balanced is not quality 75")

        def reread():
            n = server.stderr().count("configuration read again")
            changed()
            wait_for(lambda: server.stderr().count("configuration read again") > n,
                     message="not read again")

        write_config(path, dict(values, Quality="fast", FPS=20))
        reread()
        check(quantiser() == 16, "fast is not quality 50, or the client was dropped")
        write_config(path, dict(values, Quality="best", FPS=31))
        reread()
        check("Quality is not" in server.stderr() and "FPS is not" in server.stderr(),
              server.stderr())
        c.close()
        state(state="listening")

        # caught half written: looked at again after 300 ms
        write_config(path, raw=b"<plist><dict>")
        changed()
        time.sleep(0.15)
        write_config(path, values)
        wait_for(lambda: server.stderr().count("configuration read again") == 3,
                 message="half written file")
        check(server.proc.poll() is None, "gave up on a half written file")

        # a second instance must not take over the file of the running one
        r = run()
        check(r.returncode == 1 and "already running" in r.stderr, r.stderr)
        state(state="listening", pid=server.proc.pid)

        values["Port"] = port = free_port()
        write_config(path, values)
        changed()
        state(state="listening", port=port)

        write_config(path, dict(values, Enabled=False))
        changed()
        check(server.proc.wait(10) == 0, "not stopped")
        check(not os.path.exists(status), "status left after stopping")
    finally:
        server.stop()
    check(server.events("notify status"), "no status notification")

    with socket.socket() as busy:
        busy.bind(("127.0.0.1", 0))
        busy.listen()
        write_config(path, {"Enabled": True, "Port": busy.getsockname()[1]})
        r = run()
    check(r.returncode == 1, "started on a busy port")
    state(state="error", message="port-busy")
    write_config(path, {"Enabled": False})
    check(run().returncode == 0 and not os.path.exists(status), "stale status kept")


# ---- hardware video, with the fake encoder ----

def nal_units(data):
    """The NAL units of an Annex B stream, emulation prevention removed."""
    parts = data.split(b"\0\0\0\1")
    check(parts[0] == b"" and len(parts) > 1, "not an Annex B stream")
    return [p.replace(b"\0\0\3", b"\0\0") for p in parts[1:]]


def pcm_luma(nal, w=W, h=H):
    """The luma plane of a slice of the fake encoder (raw macroblocks only)."""
    head = int.from_bytes(nal[1:40], "big")
    left = [39 * 8]

    def bits(n):
        left[0] -= n
        return head >> left[0] & (1 << n) - 1

    def ue():
        zeros = 0
        while not bits(1):
            zeros += 1
        return (1 << zeros | bits(zeros)) - 1

    idr = nal[0] & 31 == 5
    check(ue() == 0, "first macroblock")
    check(ue() == (7 if idr else 5), "slice type")
    ue()
    bits(4)
    if idr:
        ue()
        bits(2)
    else:
        bits(3)
    ue()
    ue()
    out = bytearray(w * h)
    at = None
    for my in range(h // 16):
        for mx in range(w // 16):
            if at is None:
                if not idr:
                    check(ue() == 0, "skip")
                check(ue() == (25 if idr else 30), "not I_PCM")
                at = 1 + (39 * 8 - left[0] + 7) // 8
            else:
                # byte aligned from here: skip run and type are whole bytes
                at += 2
            for y in range(16):
                row = (my * 16 + y) * w + mx * 16
                out[row:row + 16] = nal[at + y * 16:at + y * 16 + 16]
            at += 384
    check(at + 1 == len(nal), "slice length")
    return bytes(out)


def luma(screen):
    return bytes(max(1, 16 + ((66 * screen[i + 2] + 129 * screen[i + 1] +
                               25 * screen[i] + 128) >> 8)) for i in range(0, len(screen), 4))


VIDEO = [7, -224, -26, -312, -313, 50]


class Viewer:
    """A client with continuous updates that keeps reading."""

    def __init__(self, server, encodings=VIDEO):
        time.sleep(0.2)
        self.c = server.client(init=False)
        self.c.client_init(encodings)
        self.updates = 0
        self.c.request(False)
        self.c.continuous(1)

    def run(self, seconds):
        """Reads for a time; returns the H.264 rectangles that arrived."""
        c, end = self.c, time.monotonic() + seconds
        before = len(c.video)
        while time.monotonic() < end:
            c.sock.settimeout(max(end - time.monotonic(), 0.01))
            try:
                c.sock.recv(1, socket.MSG_PEEK)
            except socket.timeout:
                break
            c.sock.settimeout(10)
            if c.read_message() != 0:
                continue
            _, count = struct.unpack(">BH", c.recv(3))
            real, pending = c.recv, [struct.pack(">BH", 0, count)]
            c.recv = lambda n: pending.pop() if pending else real(n)
            c.read_message = lambda: 0
            try:
                c.read_update()
            finally:
                del c.recv, c.read_message
            self.updates += 1
        c.sock.settimeout(10)
        return c.video[before:]

    def until_exact(self, screen, seconds=8):
        end = time.monotonic() + seconds
        while bgr(self.c.fb) != bgr(screen):
            check(time.monotonic() < end, "never exact")
            self.run(0.3)


def shows(rect, screen):
    """Does this H.264 rectangle hold this screen?"""
    return pcm_luma(nal_units(rect[1])[-1]) == luma(screen)


def types(rect):
    return [unit[0] & 31 for unit in nal_units(rect[1])]


def upright(panel, w, h):
    """A w x h panel mounted sideways as it is seen: the right column on top."""
    words = memoryview(bytes(panel)).cast("I")
    out = bytearray()
    for x in range(w - 1, -1, -1):
        out += words[x::w].tobytes()
    return out


def halved(screen, w, h):
    """The mean of each 2x2 block, rounding down."""
    out = bytearray(w // 2 * (h // 2) * 4)
    at = 0
    for y in range(0, h - 1, 2):
        for x in range(0, w - 1, 2):
            a, b = (y * w + x) * 4, ((y + 1) * w + x) * 4
            for i in range(4):
                out[at] = (screen[a + i] + screen[a + 4 + i] +
                           screen[b + i] + screen[b + 4 + i]) >> 2
                at += 1
    return out


def group_overlay(tmp):
    """What the framebuffer shows black, though the render does not: never sent."""
    hole = os.path.join(tmp, "hole")
    env = dict(video_files(tmp), IVNC_FAKE_HOLE=hole)
    server = Server(tmp, env=env)
    screens = [screen_bytes(i + 1) for i in range(8)]

    def dark(screen, rows):
        out = bytearray(screen)
        out[rows.start * W * 4:rows.stop * W * 4] = bytes(len(rows) * W * 4)
        return out

    def black_in(rect, rows):
        plane = pcm_luma(nal_units(rect[1])[-1])
        return plane[rows.start * W:rows.stop * W] == bytes([16]) * (len(rows) * W)

    def from_fb():
        return len(server.events("video fb"))

    def move(viewer, seconds, frames):
        end, i = time.monotonic() + seconds, 0
        while time.monotonic() < end:
            server.screen(frames[i % len(frames)])
            viewer.run(0.07)
            i += 1
        server.screen(frames[0])
        viewer.run(0.6)

    zone = range(96, 320)
    try:
        server.screen(screens[0])
        v = Viewer(server)
        v.run(0.5)
        move(v, 1.5, screens)
        check(from_fb() > 3, "no motion")

        # the preview starts while in motion, and stays
        sent, n = len(v.c.video), from_fb()
        for i in range(10):
            server.screen(screens[i % 8])
            if i == 5:
                put(hole, b"%d %d" % (zone.start, zone.stop))
            v.run(0.07)
        move(v, 3.0, screens)                # long enough to try again
        got = v.c.video[sent:]
        check(len(got) > 20, f"only {len(got)} frames with the preview")
        check(not any(black_in(r, zone) for r in got), "a black hole was sent")
        check(from_fb() - n <= 8, "framebuffer used with a hole in it")

        # there before the motion starts
        v.run(2.5)
        sent, n = len(v.c.video), from_fb()
        move(v, 1.5, screens)
        check(len(v.c.video) - sent > 8 and from_fb() == n, "framebuffer not left alone")
        check(not any(black_in(r, zone) for r in v.c.video[sent:]), "a black hole was sent")
        check(shows(v.c.video[-1], screens[0]), "wrong picture")

        # gone: the framebuffer is used again
        os.remove(hole)
        v.run(2.5)
        n = from_fb()
        move(v, 1.5, screens)
        check(from_fb() - n > 5, "framebuffer not used again")

        # black that is really there: one look, and the motion goes on
        black = [dark(s, zone) for s in screens]
        sent, n = len(v.c.video), from_fb()
        move(v, 3.0, black)
        check(from_fb() - n > 15, f"{from_fb() - n} framebuffer frames on a dark screen")
        check(black_in(v.c.video[-1], zone) and shows(v.c.video[-1], black[0]),
              "dark screen lost")

        # a preview that appears where the screen was dark already
        move(v, 1.0, black)
        rows = range(320, 400)
        put(hole, b"%d %d" % (rows.start, rows.stop))
        sent = len(v.c.video)
        move(v, 2.0, black)
        check(not any(black_in(r, rows) for r in v.c.video[sent:]), "hole on a dark screen")

        v.c.sock.close()
        wait_for(lambda: "too black to be trusted" in server.stderr())
    finally:
        server.stop()


def group_large(tmp):
    """A large panel mounted sideways: upright, half size unless chosen."""
    pw, ph = 1280, 960                       # upright 960x1280, half 480x640
    rnd = random.Random(7)
    panel = bytearray(bytes((40, 90, 160, 255)) * (pw * ph))
    for _ in range(300):
        x, y = rnd.randrange(pw - 60), rnd.randrange(ph - 40)
        colour = bytes((rnd.randrange(256), rnd.randrange(256), rnd.randrange(256), 255))
        for row in range(rnd.randrange(1, 40)):
            at = ((y + row) * pw + x) * 4
            panel[at:at + 160] = colour * 40
    full = upright(panel, pw, ph)
    half = upright(halved(panel, pw, ph), pw // 2, ph // 2)
    env = dict(video_files(tmp), IVNC_FAKE_PANEL=f"{pw}x{ph}")

    def start(*args, data=panel, **extra):
        server = Server(tmp, args=list(args), env=dict(env, **extra))
        server.screen(data)
        return server

    server = start("--keyboard", "hid")
    try:
        c = server.client()
        check((c.width, c.height) == (480, 640), f"default size {c.width}x{c.height}")
        full_frame(c)
        check(bgr(c.fb) == bgr(half), "picture not upright")

        # fractions of the upright picture, and a notch of 40 points of 480x640
        for x, y in ((0, 0), (479, 639), (120, 480)):
            c.pointer(1, x, y)
            c.pointer(0, x, y)
        wait_for(lambda: len(server.inputs()) == 6)
        want = [f"touch {what} {(x + 0.5) / 480:.4f} {(y + 0.5) / 640:.4f}"
                for x, y in ((0, 0), (479, 639), (120, 480)) for what in ("down", "up")]
        check(server.inputs() == want, str(server.inputs()))
        time.sleep(0.2)
        c.pointer(8, 240, 320)               # wheel up: the finger goes down
        c.pointer(0, 240, 320)
        wait_for(lambda: len(server.inputs()) > 7 and server.inputs()[-1].startswith("touch up"))
        down, last = server.inputs()[6].split(), server.inputs()[-1].split()
        check(abs(float(last[3]) - float(down[3]) - 40 / 640) < 0.001 and last[2] == down[2],
              f"wheel {down} {last}")
        bye(server, c)

        v = Viewer(server)                   # H.264 at half size too
        got = v.run(1.5)
        check(got and pcm_luma(nal_units(got[0][1])[-1], 480, 640) == luma(half),
              "no upright video")
        check([t for _, t in server.events("video open")] == ["video open 3000000 20"],
              str(server.events("video open")))
        v.c.sock.close()
    finally:
        server.stop()

    server = start("-s", "1")                # the choice made wins
    try:
        c = server.client()
        check((c.width, c.height) == (960, 1280), "full size asked for")
        full_frame(c)
        check(bgr(c.fb) == bgr(full), "full picture not upright")
        bye(server, c)
    finally:
        server.stop()

    path = os.path.join(tmp, "config.plist")
    for values, args, size in (({}, (), (480, 640)), ({"Scale": 1}, (), (960, 1280)),
                               ({"Scale": 0.5}, (), (480, 640)),
                               ({"Scale": "big"}, (), (480, 640)),
                               ({"Scale": 0.5}, ("-s", "1"), (960, 1280))):
        port = free_port()
        write_config(path, dict(values, Enabled=True, Port=port))
        server = Server(tmp, args=["--config", path, "--no-status", *args], env=env,
                        port_option=False)
        server.port = port
        try:
            c = server.client()
            check((c.width, c.height) == size, f"{values} {args}: {c.width}x{c.height}")
            c.close()
        finally:
            server.stop()

    # a small panel mounted sideways is turned at full size
    small = screen_bytes(9)                  # read as 480x320
    server = start(data=small, IVNC_FAKE_PANEL="480x320")
    try:
        c = server.client()
        check((c.width, c.height) == (320, 480), "small rotated size")
        full_frame(c)
        check(bgr(c.fb) == bgr(upright(small, 480, 320)), "small picture not upright")
        bye(server, c)
    finally:
        server.stop()

    # taller than the hardware encoder takes: software, and no attempts
    server = start("-s", "1", data=bytes(2048 * 1536 * 4), IVNC_FAKE_PANEL="2048x1536")
    try:
        opened = len(server.events("video open"))     # the log is shared
        c = server.client(init=False)
        c.client_init((6, 50))
        check((c.width, c.height) == (1536, 2048), "iPad 4 size")
        full_frame(c)
        check(not c.video and len(server.events("video open")) == opened,
              "video at 1536x2048")
        bye(server, c)
    finally:
        server.stop()


def group_sleep(tmp):
    """A sleeping device: real time goes on, the monotonic clock does not. And
    the assertion that keeps it awake while a viewer is there."""
    folder = os.path.join(tmp, "ivnc")
    os.mkdir(folder, 0o700)
    hang = os.path.join(tmp, "hang")
    status = os.path.join(folder, "status")
    path = os.path.join(tmp, "config.plist")
    env = {"IVNC_FAKE_HANG": hang, "IVNC_CAPTURE_S": "1", "IVNC_HANDSHAKE_MS": "1000",
           "IVNC_DIR": folder, "HOME": tmp}
    port = free_port()
    write_config(path, {"Enabled": True, "Port": port})
    server = Server(tmp, args=["--config", path, "--keyboard", "hid"], env=env,
                    port_option=False)
    server.port = port

    def power():
        return [t for _, t in server.events("power")]

    def frames():
        return len(server.events("cap frame"))

    try:
        check(not power(), "held without a viewer")
        c = server.client()
        full_frame(c)
        check(power() == ["power hold"], str(power()))

        # asleep in the middle of a capture, for longer than its limit
        put(hang, b"")
        n = frames()
        c.request(False)
        wait_for(lambda: frames() > n)
        server.proc.send_signal(signal.SIGUSR1)
        time.sleep(2.5)
        check(server.proc.poll() is None, "sleep taken for a stuck capture")
        os.remove(hang)
        server.proc.send_signal(signal.SIGUSR2)
        c.read_update()
        bye(server, c)
        check(power() == ["power hold", "power release"], str(power()))

        # asleep with half a message read: the viewer is still there afterwards
        c = server.client(password=None)
        c.recv(12)
        server.proc.send_signal(signal.SIGUSR1)
        c.send(b"RFB 0")
        time.sleep(3.0)
        server.proc.send_signal(signal.SIGUSR2)
        c.send(b"03.008\n")
        check(c.recv(2) == b"\x01\x02", "dropped by the handshake alarm")
        c.close()
        time.sleep(0.3)
        check(len(power()) == 2, "held before the password")

        # awake and stuck: one line, the state file, the input let go, exit 1
        c = server.client()
        full_frame(c)
        c.pointer(1, 10, 10)
        wait_for(lambda: server.inputs())
        put(hang, b"")
        c.request(False)
        check(server.proc.wait(10) == 1, "exit status")
        check("stuck: giving up" in server.stderr(), server.stderr())
        check("Sanitizer" not in server.stderr(), server.stderr())
        check(server.inputs()[-1].startswith("touch up"), str(server.inputs()))
        with open(status) as f:
            line = f.read()
        check(line.startswith(f"state=error port={port} lan=0 message=no-capture "), line)
        check(os.listdir(folder) == ["status"], str(os.listdir(folder)))
    finally:
        if server.proc.poll() is None:
            server.stop()

    # a stop with a viewer connected releases it too
    os.remove(hang)
    server = Server(tmp, env=env)
    try:
        c = server.client()
        full_frame(c)
    finally:
        server.stop()
    check(power()[-2:] == ["power hold", "power release"], str(power()))


def video_files(tmp):
    return {"IVNC_FAKE_VIDEO": os.path.join(tmp, "video"),
            "IVNC_FAKE_FB": os.path.join(tmp, "fb")}


def put(path, data):
    with open(path + ".new", "wb") as f:
        f.write(data)
    os.replace(path + ".new", path)


def group_video(tmp):
    """Open H.264: format, motion, correction, refinement, resets."""
    env = video_files(tmp)
    server = Server(tmp, env=env)
    screens = [screen_bytes(i) for i in range(8)]
    photo, other = photo_bytes(3), photo_bytes(5)

    def events(text):
        return len([t for _, t in server.events("video") if t.startswith(text)])

    try:
        server.screen(photo)
        v = Viewer(server)
        got = v.run(0.5)
        check(got and got[0][0] == 1 and types(got[0]) == [7, 8, 5], "no key frame first")
        check(all(flags == 0 for flags, _ in got[1:]), "stream reset again")
        check(shows(got[0], photo), "wrong picture")
        check(events("video open 2000000 20") == 1, "bit rate")

        # still: refined without loss by Tight, then silence
        v.until_exact(photo)
        v.run(3.2)                           # past the keep-awake window
        before = v.c.bytes_in
        check(not v.run(1.5), "video on a still screen")
        check(v.c.bytes_in - before < 200, "traffic on a still screen")

        # a change on the still screen: a P frame that goes on from there
        server.screen(other)
        got = v.run(0.4)
        check(got and got[0][0] == 0 and types(got[0]) == [1], "no P frame after refining")
        check(shows(got[0], other), "wrong picture after a change")

        # motion: the framebuffer goes to the encoder, a render puts it right
        fb_before = events("video fb")
        for i in range(14):
            server.screen(screens[i % 8])
            v.run(0.08)
        check(events("video fb") > fb_before, "framebuffer never used")
        got = v.run(0.8)
        check(shows(v.c.video[-1], screens[13 % 8]), "final picture")
        v.until_exact(screens[13 % 8])
        v.run(1.0)

        # a framebuffer that lags behind: the render after it has the last word
        put(env["IVNC_FAKE_FB"], photo)
        for i in range(8):
            server.screen(screens[i % 8])
            v.run(0.1)
        v.run(0.8)
        check(shows(v.c.video[-1], screens[7]), "stale framebuffer left on screen")
        os.remove(env["IVNC_FAKE_FB"])

        # everything again on request: a new stream with a key frame
        v.c.request(False)
        got = v.run(0.6)
        check(got and got[0][0] == 1 and types(got[0]) == [7, 8, 5], "no new key frame")

        # the encoder fails: Tight takes over, without losing the viewer
        put(env["IVNC_FAKE_VIDEO"], b"break")
        server.screen(photo)
        v.until_exact(photo)
        check("not available now" in server.stderr(), "not logged")
        n = len(v.c.video)
        server.screen(other)
        v.until_exact(other)
        check(len(v.c.video) == n, "video from a broken encoder")
        os.remove(env["IVNC_FAKE_VIDEO"])
        time.sleep(5)
        server.screen(photo)
        got = v.run(1.0)
        check(got and got[0][0] == 1 and types(got[0]) == [7, 8, 5], "no return to video")
        v.c.sock.close()
        wait_for(lambda: "h264:" in server.stderr())
        wait_for(lambda: "renders out of motion" in server.stderr())
        profile = server.stderr()
        for line in ("motion: ", "framebuffer looks ", "held: socket backlog",
                     "held: fence window", "render after a pause"):
            check(line in profile, f"profile without {line!r}")
        check(events("video close") == events("video open"), "encoder left open")

        # a viewer that does not offer H.264 never opens the encoder
        opened = events("video open")
        v = Viewer(server, VIDEO[:-1])
        v.until_exact(photo)
        check(events("video open") == opened and not v.c.video, "video not asked for")
        v.c.sock.close()

        # one that does not ask for continuous updates, request by request
        time.sleep(0.3)
        c = server.client(init=False)
        c.client_init([7, 50])
        for i in range(3):
            server.screen(screens[i])
            c.request(i > 0)
            c.read_update()
            check(shows(c.video[-1], screens[i]), f"request {i}")
        c.sock.close()
    finally:
        server.stop()


def group_hardware(tmp):
    """HardwareVideo, --h264, scale and the codec in the status file."""
    folder = os.path.join(tmp, "ivnc")
    os.mkdir(folder, 0o700)
    path = os.path.join(tmp, "config.plist")
    notify = os.path.join(tmp, "notify")
    status = os.path.join(folder, "status")
    env = dict(video_files(tmp), IVNC_DIR=folder, IVNC_FAKE_NOTIFY=notify, HOME=tmp)
    photo, other = photo_bytes(2), photo_bytes(6)
    port = free_port()
    values = {"Enabled": True, "Port": port, "Quality": "sharp"}

    def codec():
        try:
            with open(status) as f:
                return dict(p.split("=", 1) for p in f.read().split()).get("codec")
        except FileNotFoundError:
            return None

    bumps = [0]

    def change(**kw):
        values.update(kw)
        write_config(path, values)
        bumps[0] += 1
        put(notify, str(bumps[0]).encode())

    write_config(path, values)
    server = Server(tmp, args=["--config", path], env=env, port_option=False)
    server.port = port

    def opened():
        return len([t for _, t in server.events("video open")])

    try:
        check(codec() == "none", f"codec {codec()}")
        server.screen(photo)
        v = Viewer(server)
        check(v.run(0.5), "no video with the key absent")
        check(codec() == "h264" and server.events("video open 4000000 20"), "codec, bit rate")
        with open(status) as f:
            check(f.read().split()[-2:][0] == "codec=h264", "codec is not before pid")

        change(HardwareVideo=False)
        v.run(1.5)
        v.until_exact(photo)
        n = len(v.c.video)
        server.screen(other)
        v.until_exact(other)
        check(len(v.c.video) == n and codec() == "tight", "still video when off")

        change(HardwareVideo=True)
        server.screen(photo)
        got = v.run(1.5)
        check(got and got[0][0] == 1 and types(got[0]) == [7, 8, 5], "no return to hardware")
        check(codec() == "h264", "codec after switching back")

        change(HardwareVideo="yes")          # wrong type: software
        v.run(1.5)
        n, times = len(v.c.video), opened()
        server.screen(other)
        v.until_exact(other)
        check(len(v.c.video) == n and opened() == times, "video with a broken key")
        v.c.sock.close()
        wait_for(lambda: codec() == "none")

        change(HardwareVideo=True, Scale=0.5)
        time.sleep(1.0)
        v = Viewer(server)
        v.run(0.6)
        check(not v.c.video and opened() == times, "video at half scale")
        v.c.sock.close()
    finally:
        server.stop()

    # --no-status leaves alone what another server wrote
    put(status, b"state=listening port=1 lan=0 message=ok codec=none pid=1\n")
    with open(status, "rb") as f:
        before = f.read()
    change(Scale=1, Port=port)
    server = Server(tmp, args=["--config", path, "--no-status"], env=env, port_option=False)
    server.port = port
    try:
        server.screen(photo)
        v = Viewer(server)
        check(v.run(0.5), "no video")
        v.c.sock.close()
    finally:
        server.stop()
    with open(status, "rb") as f:
        check(f.read() == before, "state file touched with --no-status")

    for extra, what in (["--h264", "off"], "--h264 off"), ([], "no encoder"):
        if not extra:
            put(env["IVNC_FAKE_VIDEO"], b"no")
        server = Server(tmp, args=extra, env=video_files(tmp))
        try:
            server.screen(photo)
            v = Viewer(server)
            v.until_exact(photo) if bgr(v.c.fb) else None
            server.screen(other)
            v.until_exact(other)
            check(not v.c.video, what)
            v.c.sock.close()
        finally:
            server.stop()


GROUPS = {name[6:]: f for name, f in list(globals().items()) if name.startswith("group_")}


def run(name):
    tmp = tempfile.mkdtemp(prefix=f"ivnc-{name}-")
    start = time.monotonic()
    try:
        GROUPS[name](tmp)
        print(f"ok   {name} ({time.monotonic() - start:.1f} s)", flush=True)
        return True
    except Exception:
        print(f"FAIL {name} ({time.monotonic() - start:.1f} s)\n{traceback.format_exc()}",
              flush=True)
        return False
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    names = sys.argv[1:] or list(GROUPS)
    with ThreadPoolExecutor(len(names)) as pool:
        results = list(pool.map(run, names))
    print(f"passed {sum(results)}, failed {len(results) - sum(results)}")
    sys.exit(0 if all(results) else 1)
