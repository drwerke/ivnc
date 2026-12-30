# iVNC 0.1.3

A VNC server for jailbroken devices with **iOS 6** (armv7), with its own page in Settings. See the screen of the phone on the
computer and use it with mouse and keyboard. It is a separate program: nothing is injected into SpringBoard.

> **VNC is not encrypted.** By default iVNC only accepts connections through an SSH tunnel. Access from Wi-Fi is a switch, with a
> warning: use it only on networks you trust.

| | | |
|---|---|---|
| ![Settings page: on, state, address, password](docs/images/settings-top.png) | ![Quality, hardware video, image size](docs/images/settings-video.png) | ![How to connect](docs/images/settings-connect.png) |

The address in the pictures is an example.

## Status

**Early version.** It is developed on an iPhone 3GS with iOS 6.1.6
and tried on an iPad 4 with iOS 6.1.3. "Tried" means used and checked on the 3GS; "Reported working" means used without
measurements; everything else says so.

| Feature | Status |
|---|---|
| Screen, touches, dragging, wheel, Home (right button), lock (middle button) | Tried |
| Keyboard: letters, digits, symbols, accents, euro sign, Return, Backspace | Tried. Arrow keys have no effect |
| Hardware H.264 video, for viewers that support it (TigerVNC does) | Tried: 12-14 frames per second while pages move |
| Software encoders (Tight with JPEG, ZRLE and others) for all other viewers | Tried: about 9 frames per second while pages move |
| Settings page: on and off, state, Wi-Fi access, quality, hardware video | Tried |
| Settings page: Network (Automatic, Fast, Slow) | Tried: it changes without disconnecting. Speed measured on a computer with a simulated 150 ms round trip: 15-20 updates per second instead of 5-10 |
| Settings page: changing port and password | Tried. If the new port is taken, the page shows the error and iVNC waits for another port |
| Restart of the device with iVNC on: it comes back by itself | Reported working |
| Off by default; when off no process stays in memory | Tried |
| English, Italian, German, French, Spanish | de/fr/es not reviewed by native speakers |
| iPad with Retina display | Tried briefly on an iPad 4: upright picture at half size (768x1024) by default, touches, Home, H.264 at about 15 frames per second. At full size only the software encoders are used, about 4 per second. Keyboard and wheel: reported working |

### Known problems

- A connected viewer keeps the device awake, which uses the battery. The display can still turn off.
- Films: the camera preview was tried; a full screen film was reported to show without flicker, without measurements.
- The picture is always in the portrait layout: landscape apps appear rotated.
- One viewer at a time, no clipboard, no sound.
- Settings has to be closed from the app switcher after an update, or it shows the old page.

## Install

It needs a jailbreak, iOS 6 and PreferenceLoader, which Cydia installs by itself.

- In Cydia add the source `https://drwerke.github.io/cydia/` and install **iVNC**; or
- download the `.deb` from [Releases](https://github.com/drwerke/ivnc/releases), copy it to the device and run `dpkg -i` as root.

If Settings was open, close it from the app switcher and open it again.

## Use

1. **Settings > iVNC**: set a password (6 to 8 characters count, VNC ignores the rest), then turn iVNC on.
2. On the computer, through SSH:

       ssh -L 5901:127.0.0.1:5900 mobile@PHONE
       vncviewer 127.0.0.1::5901

   or, with "Also from Wi-Fi" on: `vncviewer PHONE::5900`.
3. Right button: Home. Middle button: lock. Wheel: scroll. The page "How to connect" in Settings shows these commands with the
   address of the phone.

If the picture has problems, turn off "Hardware Video". Change the default passwords of `root` and `mobile` before you leave SSH
reachable.

## Enhanced compatibility with VNCview

[VNCview](https://github.com/drwerke/VNCview) is a VNC viewer for iOS 6 by the same author: see and use one device from another,
for example the iPhone from the iPad. Any VNC server works with it; with iVNC it does more:

- It recognizes iVNC by its desktop name and switches by itself to direct touch (a setting for each server: Automatic,
  Computer, iOS). One finger taps, swipes and scrolls as on the device; two fingers zoom and move the local view.
- A bar with Home (held as long as the finger, so double click and Siri work; iVNC holds it 5 s at most) and Lock.
- Tight with JPEG, ZRLE and the other software encoders. VNCview does not decode H.264: iVNC uses the software encoders for it
  by itself. Big screens are sent at half size by default (see [docs/SERVER.md](docs/SERVER.md)).

Checked on a computer with both programs (identical pixels in Tight, ZRLE, Hextile, Zlib and Raw) and used to see an iPhone 3GS
from an iPad 4.

VNCview 0.3.0 and later use Fence and ContinuousUpdates: updates leave without waiting for a request, and with Network set to
Automatic iVNC adapts how many travel at the same time to the round trip. With a simulated 150 ms round trip on a computer this
gave 15-20 updates per second instead of 13 with requests sent ahead; not measured on the devices yet. VNCview 0.2.0 sends
requests ahead without Fence, so the Network setting makes no difference for it.

## Privacy and security

- No analytics, no connections started by the program. Typed text and passwords are never logged.
- The password file holds the traditional VNC obfuscation, which is not encryption; only its owner can read it.
- After a wrong password new attempts wait 1, 2, 4 ... 60 seconds.
- While a viewer is connected the phone may have to use a shared surface for the screen: other programs on the device could read
  it. Details in [docs/SERVER.md](docs/SERVER.md).
- iOS 6 no longer receives security updates.

## Build (Linux)

    tools/setup_toolchain.sh     # once: cross toolchain and SDK in toolchain/ (about 150 MB, checked)
    make deb                     # build/io.github.drwerke.ivnc_0.1.3_iphoneos-arm.deb
    make test                    # tests on this computer
    make check                   # architecture, minimum system, symbols, paths, personal data

Needs `make`, `gcc`, `cmake`, `curl`, `dpkg-deb`, Python 3 with Pillow. The first build downloads LibVNCServer 0.9.15 and
libjpeg-turbo 3.2.2 and checks their SHA-256.

| Folder | What |
|---|---|
| `server/` | `ivncd`, the server, and `ivnc-probe`, a diagnostic tool ([docs/SERVER.md](docs/SERVER.md)) |
| `panel/` | the page in Settings and the launchd job ([docs/PANEL.md](docs/PANEL.md)) |
| `packaging/` | the Cydia package |

## License

GPL-3.0-or-later ([LICENSE](LICENSE)), provided as-is, without warranty. Other components: [THIRD_PARTY.md](THIRD_PARTY.md).
Not affiliated with Apple, RealVNC or TigerVNC.
