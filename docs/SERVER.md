# The server (`ivncd`)

`ivncd` is a small VNC server for jailbroken iOS 6 (armv7; developed for the
iPhone 3GS, 320x480, 256 MB). It is a command line program of its own: nothing
is injected into SpringBoard. Provided as-is, without warranty.

**VNC is not encrypted.** By default `ivncd` listens on 127.0.0.1 only: reach it
through an SSH tunnel.

## Use

    ivncd passwd                 # asked on the terminal, or one line on stdin
    ivncd passwd --stdin         # one line, no questions (see below)
    ivncd                        # foreground; Ctrl+C stops it
    ivncd [-p port] [-f fps] [-s 1|0.5] [--view-only] [--lan] [--h264 auto|off]
          [--config FILE] [--passwd-file FILE]

From the computer:

    ssh -N -L 5901:127.0.0.1:5900 root@PHONE
    vncviewer 127.0.0.1::5901         # TigerVNC; or Remmina: 127.0.0.1:5901

| Option | Meaning |
|---|---|
| `-p` | TCP port, default 5900 |
| `-f` | captures (and updates) per second, 1..30, default 20 (software encoders: at most 20) |
| `--h264` | `auto` (default) or `off`: the hardware encoder, see below |
| `--no-status` | with `--config`, leave the state file alone (for tests beside an installed server) |
| `-s 0.5` | half width and height (160x240) |
| `--view-only` | ignore pointer and keys |
| `--lan` | listen on every IPv4 interface. Unencrypted: screen and keystrokes can be read by others on the network |
| `--config` | read a property list, see below |
| `--passwd-file` | default `/var/mobile/Library/ivnc/passwd` when run as mobile, else `$HOME/.ivncd.passwd` |

### Pointer and keyboard

| Viewer | Device |
|---|---|
| left button | touch and drag |
| right button | Home (held as long as the button, 5 s at most) |
| middle button | lock button (same limit) |
| wheel | short drag, 40 points per notch |

Keys assume the **US hardware keyboard layout** on the device. Printable ASCII,
Return, Backspace, Tab, Esc, Delete, arrows, Shift, Ctrl, Alt (Option) and
Super (Cmd) are sent. A character is typed when its key goes down, with the
Shift state it needs. Latin-1 accented letters are typed as Option dead key
plus letter (Option+C for the cedilla): **not verified on iOS 6**. Anything
else (AltGr itself, function keys, the euro sign, emoji) is ignored; there is
no clipboard.

Held touches, buttons and keys are released when the client disconnects, on
SIGINT/SIGTERM/SIGHUP/SIGQUIT, when a stalled client is dropped, and after 30 s
without input. Nothing can do that after SIGKILL or a crash.

### Behaviour

- One client at a time. A second connection is closed; the first one stays.
  A connection that does not authenticate within 10 s is dropped.
- After a wrong password new connections are refused for 1, 2, 4 ... 60 s.
  On a LAN this also lets someone keep you out.
- VNC authentication uses 8 characters only; at least 6 are required. The
  server does not start without a password. The file holds the traditional
  vncpasswd obfuscation, which is not encryption: it is protected by its mode
  (600) and owner, both checked.
- The screen is captured only while an authenticated client is waiting for an
  update. A still screen slows down to 2 captures per second, a black one
  (display off) to 1; input restores the full rate at once. An injected touch
  does not turn the display on: use the right button (Home).
- Changed 16x16 tiles are sent as merged rectangles, with the encoding the
  viewer asks for (Tight with JPEG, ZRLE, Zlib, Hextile, RRE, CoRRE, Ultra,
  Raw; no TightPNG).
- zlib always runs at level 1: on this CPU higher levels cost far more time
  than the bytes they save. JPEG is used only if the viewer asks for a quality
  level; the quality is capped (75, 4:2:2 by default). Without a quality
  request Tight stays lossless.
- What went out as JPEG is sent again without losses, in bands of 64 rows, once
  there has been no change and no input for 0.5 s (`Quality` sharp: 0.3 s,
  fast: 1 s). A change or input stops it.
- Nothing piles up: the next frame is captured only when the last one has left
  the (small) socket buffer, and pointer and key messages are handled while an
  update is being written.
- With viewers that offer them (TigerVNC does), Fence and ContinuousUpdates are
  used: updates leave without waiting for a request, at most two are not yet
  acknowledged, and the round trip is in the session statistics. While there was
  input or a change in the last 3 s a fence goes out every 40 ms, so that the
  Wi-Fi of the device does not doze off between messages; on a still screen it
  stops. Other viewers get no such traffic.

## Hardware video

Viewers that offer the Open H.264 encoding (50), such as TigerVNC built with
H.264 support, get the screen as H.264 from the hardware encoder of the device;
the others get Tight or ZRLE as before. The choice does not depend on the
viewer's preferred encoding.

- In motion the framebuffer surface goes straight to the encoder, without a
  copy. When it has not changed for 150 ms (and at least every 2 s) a render
  capture follows, which puts right anything the framebuffer showed late.
- On a still screen nothing is sent; after a moment the picture is sent once
  more without loss with Tight, band by band.
- Quality sets the bit rate: fast 1, balanced 2, sharp 4 Mbit/s.
- The stream starts over with a key frame for a new viewer and when everything
  is asked for again.
- If the encoder cannot be had (another program may be using it) or fails, the
  session goes on in software and hardware is tried again 5 s later.
- `HardwareVideo` (or `--h264 off`) turns it off; the change applies to a
  running session. At scale 0.5 the software encoders are used.
- When a session ends, a `motion:` block in the log tells where the time went
  while the framebuffer was feeding the encoder: how often it had nothing new,
  and the time spent hashing, encoding, writing, oversleeping and held back by
  the socket or by the fences.
- `VideoToolbox` is private: it is loaded at run time, and only when used.
- The image is in the panel's native portrait layout: landscape apps appear
  rotated.
- If the render server leaves a private surface untouched (it does on the 3GS),
  a **global IOSurface** is used: while a client is connected, any process on
  the device that guesses its id can read the screen. It is released when the
  client leaves.
- Nothing is written to disk except the password and status files. Passwords and typed
  text are never logged; library messages are discarded.

### Keyboard methods

`gs`, the default, sends GraphicsServices key events to the frontmost app. Tried
on an iPhone 3GS with iOS 6.1.6: letters, digits, symbols, accented letters, the
euro sign, Return and Backspace work. Arrow keys have no effect. Only the key
down is sent, iOS 6 types the character again on a key up.

`hid`, `hid-sender0`, `hid-home` and `hid-attached` imitate a hardware keyboard;
iOS 6.1.6 ignored them all. To try a method in a text field:

    ivncd keytest --method gs 'hello World 123'

The server takes another one with `--keyboard METHOD`.

## Configuration file

`--config FILE` reads a property list (XML or binary), the one written by the
iVNC page in Settings (`panel/`). Order: defaults, file, command line.

| Key | Type | Default |
|---|---|---|
| `Enabled` | boolean | NO: the program exits at once with status 0 |
| `Port` | integer 1..65535 | 5900 |
| `FPS` | integer 1..30; the software encoders stop at 20 | 20 |
| `Scale` | number, 1 or 0.5 | 1 |
| `ViewOnly` | boolean | NO (YES if present but not a boolean) |
| `AllowLAN` | boolean | NO |
| `Quality` | `fast`, `balanced`, `sharp`: highest JPEG quality 50, 75, 92; H.264 at 1, 2, 4 Mbit/s | `balanced` |
| `HardwareVideo` | boolean; NO (also if present but not a boolean) uses the software encoders only | YES |

A missing or damaged file means disabled. A value of the wrong type or range
takes the safe choice; only a real boolean `true` enables anything. A file that
cannot be read is tried again after 300 ms. SIGHUP, or the Darwin notification
`io.github.drwerke.ivnc/changed`, reads the file and the password again: disabled means a clean exit, a change of
port, LAN access, scale, view only or password drops the client and reopens the
listener, a change of FPS or Quality applies to the running session. Without `--config`,
SIGHUP stops the server. The password is never taken from this file.

### For the panel and launchd

- `ivncd passwd --stdin` exits with 0 (saved), 3 (shorter than 6), 4 (not
  printable ASCII) or 1 (anything else).
- With `--config`, a missing password is logged and the exit status is 0, so
  that launchd has nothing to retry.
- With `--config`, running as mobile, `/var/mobile/Library/ivnc/status` (600)
  holds `state=listening|connected|error port=N lan=0|1 message=CODE
  codec=h264|tight|other|none pid=N`. It
  is rewritten only on changes, followed by the notification
  `io.github.drwerke.ivnc/status`, and removed on a normal stop. An error that
  makes the server quit stays there. Codes: `ok`, `no-password`, `port-busy`,
  `no-input`, `no-capture`, `no-keyboard`. The file never holds anything secret.

## Privileges

`ivncd` needs the entitlements in `ent-server.plist` (render the screen of other
processes, dispatch HID events). The package runs it as `mobile`, which works on
an iPhone 3GS with iOS 6.1.6; root is not needed.

## Build

    make -C server TC=/path/to/theos/toolchain        # build/ivncd and build/ivnc-probe
    make -C server check TC=... SYMLISTS="reviewed-symbols.txt ..." LIBNAMES=cache-libs.txt
    make -C server test                               # PC build and tests (gcc, ASan, UBSan;
                                            # Pillow to check the JPEG pixels)
    make -C server bundle TC=...                      # build/bundle: files for the device

The first build downloads LibVNCServer 0.9.15 and libjpeg-turbo 3.2.2 (`curl`),
checks their SHA-256 and applies `server/patches/` to the former (`tools/fetch-*.sh`).
libjpeg-turbo is built with `cmake`. After changing a patch or
`third_party/rfbconfig.h`, change the folder name `LVS` in the Makefile.

### libjpeg-turbo

Linked statically and unchanged, with its NEON code for armv7 (every armv7 iOS
device has NEON, so it is chosen at build time). No TurboJPEG library, no
arithmetic coding: LibVNCServer's own small wrapper calls the libjpeg API.
This software is based in part on the work of the Independent JPEG Group. Its
licenses (IJG, modified BSD, zlib for the SIMD code) are in `LICENSE.md` and
`README.ijg` of the release, copied into the bundle.

### LibVNCServer and its patches

Built statically, without threads, IPv6, TLS, websockets, HTTP, SASL, gcrypt,
PNG, file transfer or the client library; system zlib.

`server/patches/security/`, taken from upstream after 0.9.15:

| Commit | Why it is here |
|---|---|
| eae4f703 | no invalid descriptors in `FD_SET` |
| 5ea5fc30 | no more update writes on a client being closed |
| eb17538d | uninitialised heap through the extended clipboard (GHSA-vw2g-fhj8-cq76) |
| f0f6ee76 | stale scaled framebuffers (GHSA-8hxq-pj3x-c2pj); not reachable here |
| 1183e8a6, ee369da5 | Tight with unusual pixel formats (GHSA-h6cx-vwvv-2xf4) |

Not applied: the
libvncclient and httpd fixes (CVE-2026-32853, -32854, -44988, -50538; not
built) and the threading fixes (no threads).

`server/patches/hardening/` (ours): the authentication challenge comes from the system
random generator instead of `random()` seeded with time and pid; UltraVNC and
PalmVNC messages close the connection. `server/patches/ios6/`: no `__thread`.
`server/patches/performance/`: ZRLE compresses at level 1.

## Tests

`make test` runs the server with a fake screen and fake input, in independent
groups run in parallel. On the device, from a folder made by `make bundle`
(needs `python3`, standard library only):

    sh device-server-test.sh <folder>        # sends no input
    sh device-input-test.sh <folder> --send-input home swipe left

The first one starts a view only server on 127.0.0.1 with a random temporary
password and takes one screenshot; the second one **sends real input**. The
screenshots stay in the folder: delete them.

## ivnc-probe

The earlier feasibility tool, still useful to check capture and input on a new
device.

    ivnc-probe info
    ivnc-probe shot file.png|file.ppm [render|fb]
    ivnc-probe bench [render|fb] [seconds, max 10] [--fps N]
    ivnc-probe listen [seconds, max 10]
    ivnc-probe tap|drag|button|key ...      # these SEND INPUT

`fb` (the IOMobileFramebuffer surface) can be one frame behind, so `ivncd` only
uses `render`. `--dry-run`, `--sender ID`, `--hold MS`, `--global` and `--gs`
are options of the probe; `device-test.sh <folder>` runs its read-only checks.

## License

GPL-3.0-or-later (see `LICENSE`). LibVNCServer is GPL-2.0-or-later;
libjpeg-turbo: see above.
