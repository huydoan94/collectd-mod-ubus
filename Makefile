# Host checks for collectd-mod-ubus. Target builds use tools/ scripts.
.PHONY: check docs init style

check: docs init style

docs:
	@sh tests/test_docs.sh

init:
	@sh tests/test_init.sh

style:
	@sh tools/style-check.sh $(wildcard src/*.c src/*.h src/utils/*/*.c \
		src/utils/*/*.h tests/*.c tests/*.h)

# Unit tests: tests/unit.c includes src/ubus.c; collectd helpers and its
# config parser come from the configured tree that tools/host-deps.sh
# builds.
CD := build/collectd-5.12.0
HOST := build/host
SANITIZE := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined
UNIT_CFLAGS := -std=gnu11 -Wall -Wextra $(SANITIZE) -DHAVE_CONFIG_H -Isrc \
	-isystem $(CD)/src -isystem $(CD)/src/daemon -isystem $(HOST)/include
UNIT_LIBS := -L$(HOST)/lib -Wl,-rpath,$(abspath $(HOST)/lib) \
	-lubus -lblobmsg_json -lubox -ljson-c -lpthread -lm
STRICT := -std=gnu11 -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror

.PHONY: unit strict
check: unit strict

build/unit: tests/unit.c tests/unit.h tests/stubs.c src/ubus.c Makefile
	@echo "  CC      $@"; $(CC) $(UNIT_CFLAGS) -o $@ tests/unit.c \
		tests/stubs.c \
		$(CD)/src/utils/common/common.c $(CD)/src/daemon/utils_complain.c \
		$(CD)/src/daemon/utils_time.c $(CD)/.libs/liboconfig.a $(UNIT_LIBS)

# The read tests start the host ubusd and build/fake_object.
unit: build/unit build/fake_object
	@UBSAN_OPTIONS=halt_on_error=1 ./build/unit

strict:
	@for f in src/ubus.c; do \
		$(CC) $(STRICT) -DHAVE_CONFIG_H -Isrc -isystem $(CD)/src \
			-isystem $(CD)/src/daemon -isystem $(HOST)/include \
			-c -o /dev/null $$f || exit 1; \
	done && echo "strict: clean"

build/fake_object: tests/fake_object.c Makefile
	@echo "  CC      $@"; $(CC) -std=gnu11 -Wall -Wextra -g -isystem $(HOST)/include \
		-o $@ tests/fake_object.c $(UNIT_LIBS)

# ucode tests: the module in ucode/ run by the host ucode (tools/host-deps.sh).
.PHONY: ucode-test
check: ucode-test
ucode-test:
	@LD_LIBRARY_PATH=$(HOST)/lib $(HOST)/bin/ucode -L $(abspath ucode) tests/ucode/run.uc

.PHONY: integration
check: integration
integration:
	@sh tools/host-test.sh integration
