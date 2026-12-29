# SPDX-License-Identifier: GPL-3.0-or-later
#   make TC=/path/to/theos/toolchain   files for the package, in build/root and build/DEBIAN
#   make test                          PC tests (gcc, ASan, UBSan, Pillow not needed)
#   make check TC=... SYMLISTS="reviewed-symbols.txt ..."
TC ?= $(error set TC to the Theos toolchain folder)
BIN = $(TC)/linux/iphone/bin
SDK = $(TC)/iPhoneOS9.3.sdk
ROOT = build/root
BUNDLE = $(ROOT)/Library/PreferenceBundles/iVNC.bundle
LANGS = en it de es fr

TARGET = -target armv7-apple-ios6.0 -isysroot $(SDK) -miphoneos-version-min=6.0
CFLAGS = $(TARGET) -Os -Wall -Wextra -Wno-unused-parameter -Werror=unguarded-availability \
	-mllvm -enable-aa-sched-mi=false -mllvm -post-RA-scheduler=false \
	-ffile-prefix-map=$(CURDIR)=. -ffile-prefix-map=$(TC)=toolchain -Isrc
FRAMEWORKS = -framework UIKit -framework Foundation -framework CoreFoundation -framework CoreGraphics \
	-F$(SDK)/System/Library/PrivateFrameworks -framework Preferences

SRC_M = $(wildcard src/*.m)
HDR = $(wildcard src/*.h)
OBJ = build/obj/core.o $(SRC_M:src/%.m=build/obj/%.o)

all: stage

build/obj/core.o: src/core.c $(HDR) Makefile
	@mkdir -p $(@D)
	$(BIN)/clang $(CFLAGS) -std=gnu11 -c $< -o $@
build/obj/%.o: src/%.m $(HDR) Makefile
	@mkdir -p $(@D)
	$(BIN)/clang $(CFLAGS) -fobjc-arc -c $< -o $@

# no -fobjc-arc when linking: it would look for libarclite
build/iVNC: $(OBJ)
	$(BIN)/clang $(TARGET) -fuse-ld=$(abspath $(BIN)/ld) -bundle -Wl,-dead_strip -o $@.tmp $^ \
		$(FRAMEWORKS) 2>$@.log; rc=$$?; \
		grep -vE 'built for iOS Simulator|iOS 6.0.0 is deprecated' $@.log >&2; exit $$rc
	$(BIN)/strip -x $@.tmp
	$(BIN)/ldid -S $@.tmp
	mv $@.tmp $@

stage: build/iVNC
	rm -rf $(ROOT) build/DEBIAN
	mkdir -p $(BUNDLE) build/DEBIAN
	cp -R layout/. $(ROOT)/
	cp build/iVNC bundle/Info.plist bundle/icon.png bundle/icon@2x.png $(BUNDLE)/
	cp ../LICENSE $(BUNDLE)/LICENSE.txt
	for l in $(LANGS); do mkdir -p $(BUNDLE)/$$l.lproj && \
		cp bundle/$$l.lproj/Localizable.strings $(BUNDLE)/$$l.lproj/ || exit 1; done
	cp debian/postinst debian/prerm build/DEBIAN/
	find $(ROOT) build/DEBIAN -type d -exec chmod 755 {} +
	find $(ROOT) -type f -exec chmod 644 {} +
	chmod 755 $(BUNDLE)/iVNC build/DEBIAN/*

test:
	$(MAKE) -j4 -f tests/run.mk test

check: stage
	LIBNAMES="$(LIBNAMES)" sh tools/check.sh $(TC) $(BUNDLE)/iVNC $(SYMLISTS)

clean:
	rm -rf build

.PHONY: all stage test check clean
