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

# Unit tests: tests/unit.c includes src/ubus.c, tests/unit_path.c tests the
# path parser; collectd helpers come from the configured tree that
# tools/host-deps.sh builds.
CD := build/collectd-5.12.1
HOST := build/host
SANITIZE := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined
UNIT_CFLAGS := -std=gnu11 -Wall -Wextra $(SANITIZE) -DHAVE_CONFIG_H -Isrc \
	-isystem $(CD)/src -isystem $(CD)/src/daemon -isystem $(HOST)/include
UNIT_LIBS := -L$(HOST)/lib -Wl,-rpath,$(abspath $(HOST)/lib) \
	-lubus -lblobmsg_json -lubox -ljson-c -lpthread -lm
STRICT := -std=gnu11 -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror

.PHONY: unit strict
check: unit strict

PATH_SRC := src/utils/ubus_path/ubus_path.c

build/unit: tests/unit.c tests/unit_path.c tests/unit.h tests/stubs.c \
		src/ubus.c $(PATH_SRC) src/utils/ubus_path/ubus_path.h Makefile
	@echo "  CC      $@"; $(CC) $(UNIT_CFLAGS) -o $@ tests/unit.c \
		tests/unit_path.c tests/stubs.c $(PATH_SRC) \
		$(CD)/src/utils/common/common.c $(CD)/src/daemon/utils_complain.c \
		$(CD)/src/daemon/utils_time.c $(UNIT_LIBS)

unit: build/unit
	@UBSAN_OPTIONS=halt_on_error=1 ./build/unit

strict:
	@for f in src/ubus.c $(PATH_SRC); do \
		$(CC) $(STRICT) -DHAVE_CONFIG_H -Isrc -isystem $(CD)/src \
			-isystem $(CD)/src/daemon -isystem $(HOST)/include \
			-c -o /dev/null $$f || exit 1; \
	done && echo "strict: clean"

build/fake_object: tests/fake_object.c Makefile
	@echo "  CC      $@"; $(CC) -std=gnu11 -Wall -Wextra -g -isystem $(HOST)/include \
		-o $@ tests/fake_object.c $(UNIT_LIBS)

.PHONY: integration
check: integration
integration:
	@sh tools/host-test.sh integration

# Benchmark of the reply path, without sanitizers (not part of check).
.PHONY: bench
BENCH_WRAP := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=strdup
build/bench: tests/bench.c tests/real_config.c tests/real_config.h tests/stubs.c src/ubus.c $(PATH_SRC) Makefile
	@echo "  CC      $@"; $(CC) -std=gnu11 -O2 -DSTUBS_REAL_CONFIG -DHAVE_CONFIG_H -Isrc \
		-isystem $(CD)/src -isystem $(CD)/src/daemon -isystem $(HOST)/include \
		-o $@ tests/bench.c tests/real_config.c tests/stubs.c $(PATH_SRC) \
		$(CD)/src/utils/common/common.c $(CD)/src/daemon/utils_complain.c \
		$(CD)/src/daemon/utils_time.c $(BENCH_WRAP) $(UNIT_LIBS)

bench: build/bench
	@./build/bench

# libFuzzer targets (clang): the path parser, and any bytes as a reply.
# make fuzz runs each for FUZZ_SECONDS (default 60), keeping its corpus in
# build/fuzz/; check runs each for 5 seconds.
.PHONY: fuzz fuzz-short
FUZZ_SECONDS ?= 60
FUZZ_CC := clang -std=gnu11 -g -O1 -fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=undefined -DHAVE_CONFIG_H -Isrc -isystem $(CD)/src \
	-isystem $(CD)/src/daemon -isystem $(HOST)/include
build/fuzz_path: tests/fuzz_path.c $(PATH_SRC) src/utils/ubus_path/ubus_path.h Makefile
	@echo "  CC      $@"; $(FUZZ_CC) -o $@ tests/fuzz_path.c $(PATH_SRC)
build/fuzz_reply: tests/fuzz_reply.c tests/real_config.c tests/real_config.h \
		tests/stubs.c src/ubus.c $(PATH_SRC) Makefile
	@echo "  CC      $@"; $(FUZZ_CC) -DSTUBS_REAL_CONFIG -o $@ tests/fuzz_reply.c \
		tests/real_config.c tests/stubs.c $(PATH_SRC) \
		$(CD)/src/utils/common/common.c $(CD)/src/daemon/utils_complain.c \
		$(CD)/src/daemon/utils_time.c $(UNIT_LIBS)
fuzz: build/fuzz_path build/fuzz_reply
	@sh tools/fuzz.sh $(FUZZ_SECONDS)
fuzz-short: build/fuzz_path build/fuzz_reply
	@sh tools/fuzz.sh 5
check: fuzz-short
