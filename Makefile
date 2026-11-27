# Host checks for collectd-mod-ubus. Target builds use tools/ scripts.
.PHONY: check docs style

check: docs style

docs:
	@sh tests/test_docs.sh

style:
	@sh tools/style-check.sh $(wildcard src/*.c src/*.h tests/*.c tests/*.h)

# Unit tests: tests/unit.c includes src/ubus.c; collectd helpers come from the
# configured tree that tools/host-deps.sh builds.
CD := build/collectd-5.12.0
HOST := build/host
SANITIZE := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined
UNIT_CFLAGS := -std=gnu11 -Wall -Wextra $(SANITIZE) -DHAVE_CONFIG_H \
	-isystem $(CD)/src -isystem $(CD)/src/daemon -isystem $(HOST)/include
UNIT_LIBS := -L$(HOST)/lib -Wl,-rpath,$(abspath $(HOST)/lib) \
	-lubus -lblobmsg_json -lubox -ljson-c -lpthread -lm
STRICT := -std=gnu11 -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror

.PHONY: unit strict
check: unit strict

build/unit: tests/unit.c tests/unit.h tests/stubs.c src/ubus.c Makefile
	@echo "  CC      $@"; $(CC) $(UNIT_CFLAGS) -o $@ tests/unit.c tests/stubs.c \
		$(CD)/src/utils/common/common.c $(CD)/src/daemon/utils_complain.c \
		$(CD)/src/daemon/utils_time.c $(UNIT_LIBS)

unit: build/unit
	@UBSAN_OPTIONS=halt_on_error=1 ./build/unit

strict:
	@$(CC) $(STRICT) -DHAVE_CONFIG_H -isystem $(CD)/src -isystem $(CD)/src/daemon \
		-isystem $(HOST)/include -c -o /dev/null src/ubus.c && echo "strict: clean"

build/fake_object: tests/fake_object.c Makefile
	@echo "  CC      $@"; $(CC) -std=gnu11 -Wall -Wextra -g -isystem $(HOST)/include \
		-o $@ tests/fake_object.c $(UNIT_LIBS)

.PHONY: integration
check: integration
integration:
	@sh tools/host-test.sh integration
