# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal RFB client for the tests (standard library only): VNC
authentication, Raw and Zlib rectangles, pointer and key events."""
import socket
import struct
import zlib

# ---- DES, encryption only, as VNC authentication needs it ----

_PC1 = [57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18, 10, 2, 59, 51, 43, 35, 27,
        19, 11, 3, 60, 52, 44, 36, 63, 55, 47, 39, 31, 23, 15, 7, 62, 54, 46, 38, 30, 22,
        14, 6, 61, 53, 45, 37, 29, 21, 13, 5, 28, 20, 12, 4]
_PC2 = [14, 17, 11, 24, 1, 5, 3, 28, 15, 6, 21, 10, 23, 19, 12, 4, 26, 8, 16, 7, 27, 20,
        13, 2, 41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53,
        46, 42, 50, 36, 29, 32]
_SHIFTS = [1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1]
_IP = [58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30,
       22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8, 57, 49, 41, 33, 25, 17, 9, 1, 59, 51,
       43, 35, 27, 19, 11, 3, 61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7]
_E = [32, 1, 2, 3, 4, 5, 4, 5, 6, 7, 8, 9, 8, 9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
      16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30,
      31, 32, 1]
_P = [16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10, 2, 8, 24, 14, 32, 27,
      3, 9, 19, 13, 30, 6, 22, 11, 4, 25]
_S = [
    "e4d12fb83a6c59070f74e2d1a6cb953841e8d62bfc973a50fc8249175b3ea06d",
    "f18e6b34972dc05a3d47f28ec01a69b50e7ba4d158c6932fd8a13f42b67c05e9",
    "a09e63f51dc7b428d709346a285ecbf1d6498f30b12c5ae71ad069874fe3b52c",
    "7de3069a1285bc4fd8b56f03472c1ae9a690cb7df13e52843f06a1d8945bc72e",
    "2c417ab6853fd0e9eb2c47d150fa3986421bad78f9c5630eb8c71e2d6f09a453",
    "c1af92680d34e75baf427c9561de0b389ef528c3704a1db6432c95fabe17608d",
    "4b2ef08d3c975a61d0b7491ae35c2f8614bdc37eaf6805926bd814a7950fe23c",
    "d2846fb1a93e50c71fd8a374c56b0e927b419ce206adf35821e74a8dfc90356b",
]
_S = [[int(c, 16) for c in box] for box in _S]


def _permute(value, width, table):
    out = 0
    for bit in table:
        out = out << 1 | (value >> (width - bit) & 1)
    return out


def des_encrypt(key, block):
    k = _permute(int.from_bytes(key, "big"), 64, _PC1)
    c, d = k >> 28, k & 0xFFFFFFF
    subkeys = []
    for n in _SHIFTS:
        c = (c << n | c >> (28 - n)) & 0xFFFFFFF
        d = (d << n | d >> (28 - n)) & 0xFFFFFFF
        subkeys.append(_permute(c << 28 | d, 56, _PC2))
    v = _permute(int.from_bytes(block, "big"), 64, _IP)
    left, right = v >> 32, v & 0xFFFFFFFF
    for sk in subkeys:
        x = _permute(right, 32, _E) ^ sk
        out = 0
        for i in range(8):
            six = x >> (42 - 6 * i) & 63
            row = (six >> 4 & 2) | (six & 1)
            out = out << 4 | _S[i][row * 16 + (six >> 1 & 15)]
        left, right = right, left ^ _permute(out, 32, _P)
    final = [0] * 64
    for i, bit in enumerate(_IP):
        final[bit - 1] = i + 1
    return _permute(right << 32 | left, 64, final).to_bytes(8, "big")


def vnc_response(password, challenge):
    raw = password.encode("latin-1")[:8].ljust(8, b"\0")
    key = bytes(int(f"{b:08b}"[::-1], 2) for b in raw)    # VNC mirrors the bits
    return des_encrypt(key, challenge[:8]) + des_encrypt(key, challenge[8:])


assert des_encrypt(bytes.fromhex("133457799bbcdff1"),
                   bytes.fromhex("0123456789abcdef")).hex() == "85e813540f0ab405", "DES tables"


class AuthError(Exception):
    pass


class Client:
    def __init__(self, port, password=None, host="127.0.0.1", timeout=10, init=True, rcvbuf=None):
        if rcvbuf:                      # a slow viewer: little room to receive
            self.sock = socket.socket()
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
            self.sock.settimeout(timeout)
            self.sock.connect((host, port))
        else:
            self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.zstream = zlib.decompressobj()
        self.zrle = zlib.decompressobj()
        self.tight = [zlib.decompressobj() for _ in range(4)]
        self.zlib_headers = {}          # first bytes of each zlib stream
        self.jpegs = []                 # JPEG images received in the last update
        self.kinds = []                 # Tight subencodings of the last update
        self.bytes_in = 0
        self.fences = []                # (flags, payload) received
        self.video = []                 # (flags, data) of the H.264 rectangles
        self.ends_of_continuous = 0
        self.answer_fences = True
        if password is None:
            return
        self.handshake(password)
        if init:
            self.client_init()

    def recv(self, n):
        data = bytearray()
        while len(data) < n:
            part = self.sock.recv(n - len(data))
            if not part:
                raise ConnectionError("closed by the server")
            data += part
        self.bytes_in += n
        return bytes(data)

    def send(self, data):
        self.sock.sendall(data)

    def closed(self, timeout=3):
        """True if the server closes the connection within the timeout."""
        self.sock.settimeout(timeout)
        try:
            while self.sock.recv(65536):
                pass
            return True
        except ConnectionError:
            return True
        except socket.timeout:
            return False

    def handshake(self, password):
        version = self.recv(12)
        if not version.startswith(b"RFB 003."):
            raise ConnectionError("not a VNC server")
        self.send(b"RFB 003.008\n")
        count = self.recv(1)[0]
        self.security_types = list(self.recv(count))
        if 2 not in self.security_types:
            raise AuthError("no VNC authentication offered")
        self.send(b"\x02")
        self.send(vnc_response(password, self.recv(16)))
        if struct.unpack(">I", self.recv(4))[0]:
            reason = self.recv(struct.unpack(">I", self.recv(4))[0])
            raise AuthError(reason.decode("latin-1"))

    def client_init(self, encodings=(0,)):
        self.send(b"\x00")
        head = self.recv(24)
        self.width, self.height = struct.unpack(">HH", head[:4])
        self.pixel_format = struct.unpack(">BBBBHHHBBB3x", head[4:20])
        self.name = self.recv(struct.unpack(">I", head[20:])[0]).decode()
        self.fb = bytearray(self.width * self.height * 4)
        self.set_encodings(encodings)

    def set_encodings(self, encodings):
        self.send(struct.pack(">BxH", 2, len(encodings)) +
                  b"".join(struct.pack(">i", e) for e in encodings))

    def request(self, incremental=True):
        self.send(struct.pack(">BBHHHH", 3, incremental, 0, 0, self.width, self.height))

    def read_update(self):
        """Applies one FramebufferUpdate to self.fb, returns its rectangles."""
        while self.read_message() != 0:
            pass
        _, count = struct.unpack(">BH", self.recv(3))
        rects = []
        self.jpegs, self.kinds = [], []
        while count == 0xffff or len(rects) < count:
            x, y, w, h, encoding = struct.unpack(">HHHHi", self.recv(12))
            if encoding == -224:        # LastRect
                break
            if x + w > self.width or y + h > self.height:
                raise ValueError("rectangle outside the screen")
            if encoding == 0:
                self.put(x, y, w, h, self.recv(w * h * 4))
            elif encoding == 6:
                size = struct.unpack(">I", self.recv(4))[0]
                packed = self.recv(size)
                self.zlib_headers.setdefault("zlib", packed[:2])
                data = self.zstream.decompress(packed)
                if len(data) != w * h * 4:
                    raise ValueError("bad zlib rectangle")
                self.put(x, y, w, h, data)
            elif encoding == 7:
                self.tight_rect(x, y, w, h)
            elif encoding == 50:        # Open H.264: decoding is up to the caller
                length, flags = struct.unpack(">II", self.recv(8))
                if length > 1 << 22 or (x, y, w, h) != (0, 0, self.width, self.height):
                    raise ValueError("bad H.264 rectangle")
                self.video.append((flags, self.recv(length)))
            elif encoding == 16:
                self.zrle_rect(x, y, w, h)
            else:
                raise ValueError(f"unexpected encoding {encoding}")
            rects.append((x, y, w, h))
        return rects

    def read_message(self):
        """Reads the type of the next message and, unless it is an update (0),
        the message too. Fence requests are answered if answer_fences."""
        kind = self.recv(1)[0]
        if kind == 150:
            self.ends_of_continuous += 1
        elif kind == 248:
            flags, length = struct.unpack(">xxxIB", self.recv(8))
            if length > 64:
                raise ValueError("fence too long")
            payload = self.recv(length)
            self.fences.append((flags, payload))
            if flags & 0x80000000 and self.answer_fences:
                self.fence(flags & 3, payload)
        elif kind != 0:
            raise ValueError(f"unexpected message {kind}")
        return kind

    def fence(self, flags, payload):
        self.send(struct.pack(">BxxxIB", 248, flags, len(payload)) + payload)

    def continuous(self, enable, x=0, y=0, w=0xffff, h=0xffff):
        self.send(struct.pack(">BBHHHH", 150, enable, x, y, w, h))

    def put(self, x, y, w, h, data):
        """Stores w * h pixels of four bytes."""
        for row in range(h):
            at = ((y + row) * self.width + x) * 4
            self.fb[at:at + w * 4] = data[row * w * 4:(row + 1) * w * 4]

    @staticmethod
    def from_rgb(data):
        out = bytearray(len(data) // 3 * 4)
        out[0::4], out[1::4], out[2::4] = data[2::3], data[1::3], data[0::3]
        return out

    def compact_length(self):
        value = 0
        for shift in (0, 7, 14):
            byte = self.recv(1)[0]
            value |= (byte & (0x7f if shift < 14 else 0xff)) << shift
            if not byte & 0x80:
                break
        return value

    def tight_rect(self, x, y, w, h):
        control = self.recv(1)[0]
        for i in range(4):
            if control & 1 << i:
                self.tight[i] = zlib.decompressobj()
                self.zlib_headers.pop(f"tight{i}", None)
        control >>= 4
        if control == 8:                # fill; TPIXEL is R,G,B
            self.kinds.append("fill")
            self.put(x, y, w, h, self.from_rgb(self.recv(3)) * (w * h))
            return
        if control == 9:
            self.kinds.append("jpeg")
            data = self.recv(self.compact_length())
            if data[:2] != b"\xff\xd8":
                raise ValueError("bad JPEG rectangle")
            self.jpegs.append(data)
            try:                        # only the PC tests look at the pixels
                from PIL import Image
            except ImportError:
                return
            import io
            image = Image.open(io.BytesIO(data))
            if image.size != (w, h):
                raise ValueError("JPEG of the wrong size")
            self.put(x, y, w, h, self.from_rgb(image.convert("RGB").tobytes()))
            return
        if control & 8:
            raise ValueError(f"unexpected Tight subencoding {control}")
        stream = control & 3
        kind = self.recv(1)[0] if control & 4 else 0
        palette = None
        if kind == 1:
            colors = self.recv(1)[0] + 1
            palette = [bytes(self.from_rgb(self.recv(3))) for _ in range(colors)]
            stride = (w + 7) // 8 if colors == 2 else w
            size = stride * h
            self.kinds.append("palette")
        elif kind == 0:
            size = w * h * 3
            self.kinds.append("copy")
        else:
            raise ValueError(f"unexpected Tight filter {kind}")
        if size < 12:
            data = self.recv(size)
        else:
            packed = self.recv(self.compact_length())
            self.zlib_headers.setdefault(f"tight{stream}", packed[:2])
            data = self.tight[stream].decompress(packed)
        if len(data) != size:
            raise ValueError("bad Tight rectangle")
        if palette is None:
            pixels = self.from_rgb(data)
        elif len(palette) == 2:
            pixels = b"".join(palette[data[row * stride + col // 8] >> (7 - col % 8) & 1]
                              for row in range(h) for col in range(w))
        else:
            pixels = b"".join(palette[i] for i in data)
        self.put(x, y, w, h, pixels)

    def zrle_rect(self, x, y, w, h):
        packed = self.recv(struct.unpack(">I", self.recv(4))[0])
        self.zlib_headers.setdefault("zrle", packed[:2])
        data = self.zrle.decompress(packed)
        at = 0

        def take(n):
            nonlocal at
            if at + n > len(data):
                raise ValueError("short ZRLE data")
            at += n
            return data[at - n:at]

        def color():                    # CPIXEL: the low three bytes
            return take(3) + b"\0"

        def run():
            length = 1
            while True:
                byte = take(1)[0]
                length += byte
                if byte != 255:
                    return length

        for ty in range(y, y + h, 64):
            for tx in range(x, x + w, 64):
                tw, th = min(64, x + w - tx), min(64, y + h - ty)
                sub = take(1)[0]
                if sub == 0:
                    pixels = b"".join(color() for _ in range(tw * th))
                elif sub == 1:
                    pixels = color() * (tw * th)
                elif sub <= 16:
                    palette = [color() for _ in range(sub)]
                    bits = 1 if sub == 2 else 2 if sub <= 4 else 4
                    stride = (tw * bits + 7) // 8
                    rows = [take(stride) for _ in range(th)]
                    pixels = b"".join(
                        palette[row[c * bits // 8] >> (8 - bits - c * bits % 8) & ((1 << bits) - 1)]
                        for row in rows for c in range(tw))
                elif sub == 128 or sub >= 130:
                    palette = [color() for _ in range(sub - 128)] if sub >= 130 else None
                    pixels = bytearray()
                    while len(pixels) < tw * th * 4:
                        if palette is None:
                            value = color()
                            pixels += value * run()
                        else:
                            index = take(1)[0]
                            pixels += palette[index & 127] * (run() if index & 128 else 1)
                else:
                    raise ValueError(f"unexpected ZRLE tile type {sub}")
                if len(pixels) != tw * th * 4:
                    raise ValueError("ZRLE tile of the wrong size")
                self.put(tx, ty, tw, th, pixels)
        if at != len(data):
            raise ValueError("ZRLE data left over")

    def rgb(self):
        """The screen as packed R,G,B (server pixels are B,G,R,X)."""
        out = bytearray(self.width * self.height * 3)
        out[0::3], out[1::3], out[2::3] = self.fb[2::4], self.fb[1::4], self.fb[0::4]
        return bytes(out)

    def pointer(self, buttons, x, y):
        self.send(struct.pack(">BBHH", 5, buttons, x, y))

    def key(self, keysym, down):
        self.send(struct.pack(">BBxxI", 4, down, keysym))

    def close(self):
        self.sock.close()
