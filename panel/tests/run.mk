# SPDX-License-Identifier: GPL-3.0-or-later
# PC tests: make -f tests/run.mk (independent groups, run in parallel by "make test")
HOSTCC ?= cc
OUT = build/host
CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Werror -Isrc -fsanitize=address,undefined \
	-fno-sanitize-recover=undefined -fno-omit-frame-pointer
GROUPS_C = prefs files parsing alive process

test: $(GROUPS_C:%=run-%) run-data

$(OUT)/test_core: tests/test_core.c src/core.c src/core.h
	mkdir -p $(OUT)
	$(HOSTCC) $(CFLAGS) tests/test_core.c src/core.c -o $@

$(GROUPS_C:%=run-%): run-%: $(OUT)/test_core
	rm -rf $(OUT)/work-$* && mkdir -p $(OUT)/work-$*
	timeout 30 $(OUT)/test_core $* $(OUT)/work-$* tests/fake_ivncd.sh

run-data: run-files
	python3 -B tests/check_data.py $(OUT)/work-files

.PHONY: test run-data $(GROUPS_C:%=run-%)
