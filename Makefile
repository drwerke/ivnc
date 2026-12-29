# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 iVNC contributors
#   tools/setup_toolchain.sh    once: toolchain/
#   make deb                    the Cydia package, in build/
#   make test                   tests on this computer (gcc, ASan, UBSan)
#   make check                  static checks of the built files and of personal data
TC ?= $(CURDIR)/toolchain
TC_ABS = $(abspath $(TC))
VERSION := $(shell sed -n 's/^Version: //p' packaging/control)
DEB = build/io.github.drwerke.ivnc_$(VERSION)_iphoneos-arm.deb
STAGE = build/deb

all: deb

server:
	$(MAKE) -C server TC='$(TC_ABS)'

panel:
	$(MAKE) -C panel TC='$(TC_ABS)'

# server first: its downloads and libraries are the long part
deb: server panel
	rm -rf $(STAGE)
	mkdir -p $(STAGE)/usr/libexec
	cp -R panel/build/root/. $(STAGE)/
	cp -R panel/build/DEBIAN $(STAGE)/DEBIAN
	cp packaging/control $(STAGE)/DEBIAN/control
	cp THIRD_PARTY.md $(STAGE)/Library/PreferenceBundles/iVNC.bundle/THIRD_PARTY.txt
	cp server/build/ivncd $(STAGE)/usr/libexec/ivncd
	(cd $(STAGE) && find . -type f ! -path './DEBIAN/*' | sed 's|^\./||' | LC_ALL=C sort | \
		xargs -d '\n' md5sum) > build/md5sums
	mv build/md5sums $(STAGE)/DEBIAN/md5sums
	find $(STAGE) -type d -exec chmod 755 {} +
	find $(STAGE) -type f -exec chmod 644 {} +
	chmod 755 $(STAGE)/usr/libexec/ivncd $(STAGE)/DEBIAN/postinst $(STAGE)/DEBIAN/prerm \
		$(STAGE)/Library/PreferenceBundles/iVNC.bundle/iVNC
	dpkg-deb -Zgzip --root-owner-group -b $(STAGE) $(DEB)

test:
	$(MAKE) -C server test
	$(MAKE) -C panel test

check: deb
	$(MAKE) -C server check TC='$(TC_ABS)' SYMLISTS='$(SYMLISTS)'
	$(MAKE) -C panel check TC='$(TC_ABS)' SYMLISTS='$(SYMLISTS)'
	python3 -B tools/check_private.py $(STAGE)

clean:
	rm -rf build panel/build server/build

.PHONY: all server panel deb test check clean
