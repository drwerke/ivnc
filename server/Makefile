# SPDX-License-Identifier: GPL-3.0-or-later
# Device build: make TC=/path/to/theos/toolchain
# PC test build: make test (the library is built without the shift-base check:
# its byte swap macros shift into the sign bit)
# Change the name in LVS (or run "make clean") after changing anything under
# patches/ or third_party/.
.DEFAULT_GOAL := all
TC ?= $(error set TC to the Theos toolchain folder)
BIN = $(TC)/linux/iphone/bin
SDK = $(TC)/iPhoneOS9.3.sdk
OUT = build
# the name changes with the patch set, so that a stale tree is never reused
LVS = $(OUT)/libvncserver-r4

# the parts of LibVNCServer the server needs (no httpd, TLS, websockets,
# file transfer, PNG or client)
LVS_C = $(addprefix libvncserver/, main rfbserver rfbregion auth sockets stats \
	corre hextile rre translate cutpaste cursor font draw selbox cargs ultra \
	scale zlib zrle zrleoutstream zrlepalettehelper tight) \
	$(addprefix common/, d3des vncauth sockets minilzo crypto_included sha1 turbojpeg)
LVS_INC = -I$(LVS)/include -I$(LVS)/src/common -I$(LVS)/src/libvncserver -Isrc

SERVER = src/ivncd.c src/input_map.c src/screen.c src/screen_check.c src/passwd.c src/rfb_stubs.c \
	src/settings.c src/status.c src/flow.c src/flow_window.c src/annexb.c src/video_params.c
SERVER_HDR = src/backend.h src/input_map.h src/screen.h src/passwd.h \
	src/settings.h src/config.h src/status.h src/flow.h src/flow_window.h src/annexb.h \
	src/video_params.h
SERVER_ENT = ent-server.plist
DEVICE = src/sym.c src/surface.c src/hid.c
PROBE = src/main.c src/capture.c src/input.c $(DEVICE)
HDR = src/common.h src/surface.h src/hid.h src/ios_keyboard.h

CFLAGS = -target armv7-apple-ios6.0 -isysroot $(SDK) -miphoneos-version-min=6.0 \
	-Werror=unguarded-availability -mllvm -enable-aa-sched-mi=false \
	-mllvm -post-RA-scheduler=false -Os -std=gnu11 \
	-ffile-prefix-map=$(CURDIR)=. -ffile-prefix-map=$(TC)=toolchain
JPEG_CFLAGS = -target armv7-apple-ios6.0 -isysroot $(SDK) -miphoneos-version-min=6.0 \
	-Werror=unguarded-availability -mllvm -enable-aa-sched-mi=false \
	-mllvm -post-RA-scheduler=false -ffile-prefix-map=$(CURDIR)=. \
	-ffile-prefix-map=$(TC)=toolchain -w
WARN = -Wall -Wextra
LIBS = -framework CoreFoundation -lz

HOSTCC ?= cc
HOSTFLAGS = -std=gnu11 -O1 -g -DIVNC_TEST -fsanitize=address,undefined \
	-fno-sanitize-recover=undefined -fno-omit-frame-pointer

# libjpeg-turbo, static, without the TurboJPEG API (LibVNCServer's own small
# wrapper is used instead)
JT = $(OUT)/libjpeg-turbo-3.2.2
JPEG_CMAKE = -DCMAKE_BUILD_TYPE=Release -DENABLE_SHARED=0 -DWITH_TURBOJPEG=0 \
	-DWITH_TOOLS=0 -DWITH_TESTS=0 -DWITH_ARITH_DEC=0 -DWITH_ARITH_ENC=0

$(JT)/.ready:
	sh tools/fetch-libjpeg-turbo.sh $(JT)
	touch $@

$(OUT)/jpeg-armv7/libjpeg.a: $(JT)/.ready tools/ios6-armv7.cmake
	TC='$(TC)' IVNC_CFLAGS='$(JPEG_CFLAGS)' cmake -S $(JT) -B $(OUT)/jpeg-armv7 \
		--toolchain $(CURDIR)/tools/ios6-armv7.cmake $(JPEG_CMAKE) \
		-DREQUIRE_SIMD=1 -DCMAKE_C_FLAGS_RELEASE='-O3 -DNDEBUG' >$(OUT)/jpeg-cmake.log
	cmake --build $(OUT)/jpeg-armv7 --target jpeg-static -j4 >>$(OUT)/jpeg-cmake.log

# for the PC tests; no SIMD needed there
$(OUT)/host/jpeg/libjpeg.a: $(JT)/.ready
	mkdir -p $(OUT)/host
	cmake -S $(JT) -B $(OUT)/host/jpeg $(JPEG_CMAKE) -DWITH_SIMD=0 \
		-DCMAKE_C_COMPILER=$(HOSTCC) >$(OUT)/host/jpeg-cmake.log
	cmake --build $(OUT)/host/jpeg --target jpeg-static -j4 >>$(OUT)/host/jpeg-cmake.log

all: $(OUT)/ivncd $(OUT)/ivnc-probe

# unpacked and patched sources
$(LVS)/.ready:
	sh tools/fetch-libvncserver.sh $(LVS)
	touch $@

# library objects are built apart so that its warnings do not hide ours
$(OUT)/liblvs.a: $(LVS)/.ready $(OUT)/jpeg-armv7/libjpeg.a Makefile
	mkdir -p $(OUT)/obj
	set -e; for f in $(LVS_C); do \
		$(BIN)/clang $(CFLAGS) -w -ffunction-sections $(LVS_INC) \
			-I$(JT)/src -I$(OUT)/jpeg-armv7 -c $(LVS)/src/$$f.c \
			-o $(OUT)/obj/$$(echo $$f | tr / -).o; done
	$(BIN)/ar rcS $@ $(OUT)/obj/*.o
	$(BIN)/ranlib $@

$(OUT)/ivncd: $(SERVER) $(SERVER_HDR) src/ios_backend.c src/ios_keyboard.c src/ios_video.c src/ios_notify.c src/config_cf.c $(DEVICE) $(HDR) src/ios_video.h $(OUT)/liblvs.a $(SERVER_ENT)
	$(BIN)/clang $(CFLAGS) $(WARN) $(LVS_INC) $(SERVER) src/ios_backend.c src/ios_keyboard.c src/ios_video.c src/ios_notify.c src/config_cf.c $(DEVICE) \
		$(OUT)/liblvs.a $(OUT)/jpeg-armv7/libjpeg.a $(LIBS) -Wl,-dead_strip -o $@.tmp
	$(BIN)/strip $@.tmp
	$(BIN)/ldid -S$(SERVER_ENT) $@.tmp
	mv $@.tmp $@

$(OUT)/ivnc-probe: $(PROBE) $(HDR) ent.plist Makefile
	mkdir -p $(OUT)
	$(BIN)/clang $(CFLAGS) $(WARN) $(PROBE) $(LIBS) -o $@.tmp
	$(BIN)/strip $@.tmp
	$(BIN)/ldid -Sent.plist $@.tmp
	mv $@.tmp $@

host: $(OUT)/host/ivncd

$(OUT)/host/ivncd: $(SERVER) $(SERVER_HDR) host/fake_backend.c host/fake_video.c host/fake_config.c host/fake.h $(LVS)/.ready $(OUT)/host/jpeg/libjpeg.a Makefile
	mkdir -p $(OUT)/host/obj
	set -e; for f in $(LVS_C); do \
		$(HOSTCC) $(HOSTFLAGS) -fno-sanitize=shift-base -w $(LVS_INC) \
			-I$(JT)/src -I$(OUT)/host/jpeg -c $(LVS)/src/$$f.c \
			-o $(OUT)/host/obj/$$(echo $$f | tr / -).o; done
	$(HOSTCC) $(HOSTFLAGS) -Wall -Wextra $(LVS_INC) $(SERVER) host/fake_backend.c host/fake_video.c host/fake_config.c \
		$(OUT)/host/obj/*.o $(OUT)/host/jpeg/libjpeg.a -lz -o $@

# screen.c with the NEON paths, using host/neon/arm_neon.h
$(OUT)/host/neon_test: tests/neon_test.c src/screen.c src/screen_check.c src/screen.h host/neon/arm_neon.h Makefile
	mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -Wall -Wextra -DIVNC_NEON_SHIM -Ihost/neon -Isrc \
		tests/neon_test.c src/screen.c src/screen_check.c -o $@

$(OUT)/host/annexb_test: tests/annexb_test.c src/annexb.c src/annexb.h Makefile
	mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -Wall -Wextra -Isrc tests/annexb_test.c src/annexb.c -o $@

$(OUT)/host/params_test: tests/params_test.c src/video_params.c src/video_params.h Makefile
	mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -Wall -Wextra -Isrc tests/params_test.c src/video_params.c -o $@

$(OUT)/host/window_test: tests/window_test.c src/flow_window.c src/flow_window.h src/settings.c src/settings.h src/config.h host/fake_config.c Makefile
	mkdir -p $(OUT)/host
	$(HOSTCC) $(HOSTFLAGS) -Wall -Wextra -Isrc tests/window_test.c src/flow_window.c src/settings.c host/fake_config.c -o $@

test: host $(OUT)/host/neon_test $(OUT)/host/annexb_test $(OUT)/host/params_test $(OUT)/host/window_test
	$(OUT)/host/neon_test
	$(OUT)/host/annexb_test
	$(OUT)/host/params_test
	$(OUT)/host/window_test $(OUT)/host/window_test.plist
	python3 -B tests/run.py

# check.sh: architecture, minimum system, imported symbols, no paths
# SYMLISTS: reviewed symbol lists; LIBNAMES: install names of the shared cache
check: $(OUT)/ivncd $(OUT)/ivnc-probe
	LIBNAMES="$(LIBNAMES)" sh tools/check.sh $(TC) $(OUT)/ivncd $(SYMLISTS)
	LIBNAMES="$(LIBNAMES)" sh tools/check.sh $(TC) $(OUT)/ivnc-probe $(SYMLISTS)

# the files to copy to the phone for the device tests
bundle: $(OUT)/ivncd
	mkdir -p $(OUT)/bundle
	cp $(OUT)/ivncd tests/vncclient.py tests/device_test.py \
		device-server-test.sh device-input-test.sh ../LICENSE $(OUT)/bundle/
	cp $(JT)/LICENSE.md $(OUT)/bundle/LICENSE.libjpeg-turbo.md
	cp $(JT)/README.ijg $(OUT)/bundle/

clean:
	rm -rf $(OUT)

.PHONY: all check clean

.PHONY: host test bundle
