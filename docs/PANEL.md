# iVNC settings panel

The iVNC page of the Settings app on jailbroken iOS 6 (armv7), loaded by
PreferenceLoader. It configures `ivncd`, the server. Provided
as-is, without warranty.

## Build and test

    make -C panel TC=/path/to/theos/toolchain      # build/root and build/DEBIAN
    make -C panel test                             # PC tests of the logic and the data files
    make -C panel check TC=... SYMLISTS="reviewed-symbols.txt ..."
    python3 panel/tools/make_icon.py panel/bundle     # draws the icon again (Pillow)

## What goes where

`build/root` is the file tree of the package, `build/DEBIAN` the maintainer
scripts. All files belong to root:wheel.

| Path | Mode |
|---|---|
| `/Library/PreferenceBundles/iVNC.bundle/` and folders inside | 755 |
| `/Library/PreferenceBundles/iVNC.bundle/iVNC` | 755 |
| other files of the bundle | 644 |
| `/Library/PreferenceLoader/Preferences/iVNC.plist` | 644 |
| `/Library/LaunchDaemons/io.github.drwerke.ivnc.plist` | 644 (launchd refuses a file writable by others or not owned by root) |
| `DEBIAN/postinst`, `DEBIAN/prerm` | 755 |

The package also needs `/usr/libexec/ivncd` (root:wheel 755, from the server)
and depends on `preferenceloader`.

Created on the device by `postinst` (only if missing):

| Path | Owner, mode |
|---|---|
| `/var/mobile/Library/ivnc/` | mobile 700 |
| `/var/mobile/Library/ivnc/trigger` | mobile |
| `/var/mobile/Library/Preferences/io.github.drwerke.ivnc.plist` (Enabled = NO) | mobile 644 |

## What the panel expects from ivncd

- `ivncd passwd --stdin`: one line on standard input; exit 0 saved, 3 too
  short, 4 invalid characters, anything else failed. It writes
  `/var/mobile/Library/ivnc/passwd`, which the server also reads by default.
- `ivncd --config <plist>`: keys `Enabled`, `Port`, `FPS` (1..30, default 20),
  `Scale` (1 or 0.5; the panel's "Image size" writes it only for Full or Half,
  and removes it for Automatic, where the server chooses by the screen; any
  other value counts as Automatic), `ViewOnly`, `AllowLAN`, `Quality` (`fast`, `balanced`, `sharp`),
  `HardwareVideo` (default yes; a value that is not a boolean means no),
  `Network` (`auto`, `fast`, `slow`; default and any other value: `auto`).
  Keys the panel does not know are kept when it rewrites the file.
  Exit 0 when disabled.
- Reads the file again on the Darwin notification `io.github.drwerke.ivnc/changed`.
- Writes `/var/mobile/Library/ivnc/status`
  (`state=listening|connected|error port=N lan=0|1 message=CODE codec=h264|tight|other|none pid=N`), removes
  it when it stops, and posts `io.github.drwerke.ivnc/status`. While the page is
  visible the panel checks every 2 s that `pid` exists: a stale file reads as
  off, or as an error when `Enabled` is on. Without `pid` it is believed as is.

## launchd

The job runs as `mobile`, at load and when a watched file changes. The panel
replaces the preferences by rename. Older launchd versions watch the file with
kqueue and open the path again after a rename; launchd 442 (the generation of
iOS 6) passes `WatchPaths` to a separate event agent whose source is not public,
so the panel also rewrites `ivnc/trigger` in place, which keeps its inode.
There is no `KeepAlive`: after a crash the server stays off until the switch is
turned off and on, or a setting changes, or the device restarts.
`ThrottleInterval` is 5 s, so a quick off and on may take that long.

## Removing by hand

If Settings misbehaves, as root over SSH:

    rm /Library/PreferenceLoader/Preferences/iVNC.plist   # the row disappears
    killall Preferences

To stop the server as well:

    launchctl unload /Library/LaunchDaemons/io.github.drwerke.ivnc.plist

Removing the package keeps preferences and password. To delete them:
`rm -r /var/mobile/Library/ivnc /var/mobile/Library/Preferences/io.github.drwerke.ivnc.plist`.

## License

GPL-3.0-or-later (see `LICENSE`).
