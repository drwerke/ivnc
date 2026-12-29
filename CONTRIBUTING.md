# Contributing

- Contributions come under GPL-3.0-or-later. Start new files with the SPDX line and `Copyright (C) 2026 iVNC contributors`. Files
  taken from other projects keep their notices; add a dated note if changed.
- Everything in the repository is in English. Do not add personal data: `make check` looks for it. Screenshots show whatever is on
  the phone: check them before sharing.
- The server listens on 127.0.0.1 unless the user asks for more, never without a password, and never logs passwords or typed text.
- Nothing newer than iOS 6 without a check at run time. Private functions are loaded at run time.
- Before sending a change: `make test` and `make check`. Say what was only compiled and on which device the rest was tried.
- No visible text in the code of the panel: use the `Localizable.strings` files. English is the reference.
