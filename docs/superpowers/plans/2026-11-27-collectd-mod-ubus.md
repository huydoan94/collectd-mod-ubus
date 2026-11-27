# collectd-mod-ubus Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A collectd read plugin (`ubus.so`) plus OpenWrt packaging (UCI handler, examples) that reads numeric fields from ubus methods, ready to submit to `openwrt/packages` `utils/collectd`.

**Architecture:** One C file, `src/ubus.c`, that lives in collectd's source tree. The parts with no side effects (path parsing, walking a reply, naming values, converting numbers) are kept apart from the parts that call ubus and collectd, so host unit tests can drive them with synthetic blobmsg replies. A host integration test runs a real `ubusd`, a fake ubus object and a real collectd. Then come the OpenWrt SDK builds, a QEMU run and real routers.

**Tech Stack:** C (collectd 5.12.0 plugin API), libubus, libubox (blobmsg, blobmsg_json), POSIX sh, autotools (collectd's build), OpenWrt SDK and quilt.

**Spec:** `docs/superpowers/specs/2026-11-27-collectd-mod-ubus-design.md`

## Global Constraints

- Licence MIT; first line of `src/ubus.c` header carries `SPDX-License-Identifier: MIT`.
- Code style: collectd's own `.clang-format` (copied from collectd 5.12.0); every changed C file formatter-stable.
- Extra local compile check: `-Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror` on `src/ubus.c` (host build only; not forced into collectd's build).
- Unit tests and the host collectd build run with `-fsanitize=address,undefined`. Any sanitizer report fails the test.
- Pinned sources (from OpenWrt Makefiles, 2026-11-27):
  - collectd `5.12.0`, `collectd-5.12.0.tar.bz2`, sha256 `5bae043042c19c31f77eb8464e56a01a5454e0b39fa07cf7ad0f1bfc9c3a09d6`;
  - libubox `184418767364cacbab01525b533a8717d5e117e1`;
  - ubus `db20eff5535fe3126c05dc0edc029caf0e82fe10`;
  - json-c `0.19`, sha256 `704927172443309a8efeb162060bb215548e1286e5568514007dd2cc35a0a164`;
  - openwrt/packages base `b3b37d4f602b96fd2e7a5f03ca0e966ca2bb23a7` (`PKG_RELEASE:=59`).
- Everything downloaded or built goes under `build/` (git-ignored). Nothing is installed system-wide.
- **Gates that need the user:** each download set is approved before it is fetched; each build target is confirmed before it is built; test machines and routers are touched only with the user's go-ahead.
- Commits: only when the user has authorised commits for this plan. Explicit paths, no `Co-Authored-By` or any tool trailer. The upstream commit carries only the user's `Signed-off-by`.
- Public repository: no hostnames, addresses, router names or models, private paths or accounts in any tracked file or commit message.
- Defaults pinned by the spec: `Timeout` 2000 ms; `plugin` = `ubus`; at most one `*` segment per path; instance characters outside `[A-Za-z0-9._-]` → `_`; names cut to `DATA_MAX_NAME_LEN`; single-data-source types only.

## Review Focus

1. **Reply shape differs from the path** (string or number where a table is expected, path deeper than the reply). The value is skipped with a DEBUG message, nothing crashes, and the other values in the same query still dispatch. Pinned in Task 3 (`walk_through_scalar_skips`).
2. **The object restarts and gets a new ubus id** (for example `service usteer restart`). The next read works without a collectd restart. Pinned in Task 5 (integration case `object_restart`).
3. **A wildcard matches an empty table or a large one** (0 or 200 clients). With 0 there's nothing to dispatch and no warning; with 200, exactly 200 dispatches. Pinned in Task 3 (`wildcard_empty_table`, `wildcard_many_keys`).
4. **Hostile keys**: very long keys, spaces, `/`, `:`, non-ASCII bytes. Names are cleaned up and cut to length, with no overflow. Pinned in Task 3 (`sanitize_long_and_odd_keys`).
5. **ubusd is down when collectd starts and comes up later.** Exactly one WARNING appears, then one INFO on recovery, and values flow afterwards. Pinned in Task 5 (integration case `ubusd_late`).

---

## File map

| Path | Responsibility |
| --- | --- |
| `src/ubus.c` | the plugin |
| `collectd/build-glue.patch` | collectd-tree changes besides `ubus.c`: `configure.ac`, `Makefile.am`, `src/collectd.conf.in`, `src/collectd.conf.pod`, `README` |
| `openwrt/packages.patch` | changes to `utils/collectd/` in openwrt/packages: `Makefile`, `files/collectd.init` (`process_ubus`), `files/collectd.uci` (commented examples), new `files/usr/share/collectd/plugin/ubus.json` |
| `openwrt/BASE` | the pinned openwrt/packages commit |
| `examples/*.conf`, `examples/*.uci` | ready-made configs |
| `tests/unit.c`, `tests/stubs.c` | host unit tests (`#include "../src/ubus.c"`), stubs of `plugin_dispatch_values` and `plugin_log` that record calls |
| `tests/fake_object.c` | test ubus object: methods `get` (replies from a JSON file), `slow` (sleeps longer than the timeout) |
| `tests/integration.sh` | host integration cases |
| `tools/host-deps.sh` | fetch pinned sources (hash-checked) and build them into `build/host` |
| `tools/host-test.sh` | quiet wrapper: unit and integration tests, `ALL PASSED` / `CANNOT TEST` |
| `tools/gen-patch.sh` | produce `950-add-ubus-plugin.patch` and the `utils/collectd` tree for the PR |
| `tools/run-bg.sh`, `tools/wait-for.sh` | copied unchanged from `~/cake-adapt/tools/` |
| `tools/style-check.sh` | clang-format stability (pinned major version, else skip with a note) |
| `tests/test_docs.sh` | `AGENTS.md` ≤ 24 KiB, `HANDOFF.md` ≤ 8 KiB |
| `Makefile` | `make check` runs the checkers, unit tests and integration tests |
| `AGENTS.md`, `COLLABORATION.md`, `docs/agents/*.md` | agent docs (`~/ai-working-definitions/agent-docs-layout.md`) |
| `HANDOFF.md` | current state, ignored by git |
| `README.md`, `LICENSE`, `.gitignore`, `.ignore`, `.clang-format` | repository basics |

---

### Task 0: Repository bootstrap

**Files:** Create `AGENTS.md`, `COLLABORATION.md`, `docs/agents/{architecture,build-and-test,status}.md`, `HANDOFF.md`, `README.md` (short: what it is, status "in development"), `LICENSE` (MIT, the user's name as copyright holder; ask for the exact form), `.gitignore` (`build/`, `HANDOFF.md`, `PLAN-*.md`), `.ignore` (`build/`), `tools/run-bg.sh`, `tools/wait-for.sh`, `tools/style-check.sh`, `tests/test_docs.sh`, `Makefile`.

- [ ] **Step 1:** Write `tests/test_docs.sh` so it fails when `AGENTS.md` is over 24576 bytes or `HANDOFF.md` is over 8192. Run it against a padded copy and check it FAILs, then against the real files and check it PASSes.
- [ ] **Step 2:** Write the agent docs. `AGENTS.md` says near the top that it extends `~/ai-working-definitions/`. It carries the one-line rules: no tool trailers; ask before downloads; confirm build targets; nothing private in tracked files; collectd's style for C.
- [ ] **Step 3:** Copy `run-bg.sh` and `wait-for.sh` unchanged. Write `style-check.sh`: it uses `clang-format` from `build/sdk/*/staging_dir/host/llvm-bpf/bin/` or from PATH, and prints `SKIP: no clang-format` when there's none. Make it fail on purpose once with a misformatted file.
- [ ] **Step 4:** Run `make check`. Expected: docs PASS, style SKIP or PASS.
- [ ] **Step 5:** Commit, if authorised: `git add` the files above; message `Add project scaffolding and agent docs`.

### Task 1: Host dependencies (needs download approval)

**Files:** Create `tools/host-deps.sh`.

**Produces:**
- `build/host/{include,lib,sbin}`: libubox, libblobmsg_json, libubus, `ubusd`, json-c.
- `build/collectd-5.12.0/`: unpacked and configured with `--disable-all-plugins --enable-csv --enable-logfile`, and built once (the `collectd` binary works).

- [ ] **Step 1:** Ask the user to approve the downloads: collectd tarball, json-c tarball, and git archives of libubox and ubus at the pinned commits, all into `build/`. Also ask how to get autotools, which the host lacks: the SDK's host tools (Task 7's SDK, so that SDK download is pulled forward), or building autoconf/automake/libtool into `build/host`. Wait for the answer.
- [ ] **Step 2:** Write `host-deps.sh`. It checks each tarball's sha256 against the Global Constraints, builds with cmake/make into `build/host`, logs to `build/host-deps.log` and prints only its step lines. Running it twice must do nothing the second time.
- [ ] **Step 3:** Run it. Expected: `build/host/sbin/ubusd` starts with `-s build/t.sock`, and `build/collectd-5.12.0/src/collectd -h` prints usage.
- [ ] **Step 4:** Commit `tools/host-deps.sh`, if authorised.

### Task 2: Path parsing and config model

**Files:** Create `src/ubus.c` (header, data types, path parsing), `tests/unit.c`, `tests/stubs.c`, and add a `unit` target to `Makefile`.

**Interfaces (Produces):**

```c
typedef struct {
  char *path;            /* as configured */
  char **segments;       /* split on '.' */
  size_t segments_num;
  int wildcard;          /* index of the "*" segment, -1 if none */
  char *type;
  char *type_instance;   /* NULL = default rule */
  char *plugin_instance; /* NULL = query name */
  int ds_type;           /* DS_TYPE_*, set at init from plugin_get_ds() */
} ubus_value_t;

typedef struct {
  char *name, *object, *method;
  struct blob_buf args;  /* empty message when no Args */
  cdtime_t interval;     /* 0 = global */
  ubus_value_t *values;
  size_t values_num;
  c_complain_t complaint;
  int state;             /* last result: 0 OK, else UBUS_STATUS_* */
} ubus_query_t;

static int path_parse(ubus_value_t *v, const char *path); /* 0 ok, -1 invalid */
static void value_free(ubus_value_t *v);
```

- [ ] **Step 1: Failing tests.**
  - `path_simple`: `"memory.free"` gives 2 segments, `wildcard == -1`.
  - `path_wildcard`: `"*.load"` gives `wildcard == 0`.
  - `path_index`: `"clients.0.signal"` gives 3 segments.
  - `path_rejects`: `""`, `"a..b"`, `".a"`, `"a."` and `"*.x.*"` each return -1.
- [ ] **Step 2:** Run `make unit`. Expected: compile FAIL (`path_parse` undefined).
- [ ] **Step 3:** Implement `path_parse` and `value_free`. Use collectd's `strsplit`/`sstrdup` from `utils/common/common.h` where they fit; link `common.c` from the collectd tree if it builds standalone, otherwise stub only what's missing in `tests/stubs.c`.
- [ ] **Step 4:** Run `make unit`. Expected: PASS. Run the strict-warnings compile of `src/ubus.c`. Expected: no warnings.
- [ ] **Step 5:** Commit, if authorised: `Add ubus plugin path parsing`.

### Task 3: Reply walking, conversion, naming

**Files:** Modify `src/ubus.c`, `tests/unit.c`.

**Interfaces:**
- Consumes: `ubus_value_t`, `ubus_query_t` (Task 2).
- Produces:

```c
/* Calls cb once per numeric leaf matched by v; key is the wildcard match or NULL. */
typedef void (*walk_cb)(const ubus_query_t *q, const ubus_value_t *v,
                        const char *key, const struct blob_attr *leaf, void *ctx);
static void reply_walk(const ubus_query_t *q, const ubus_value_t *v,
                       const struct blob_attr *msg, walk_cb cb, void *ctx);
static int value_convert(const struct blob_attr *leaf, int ds_type, value_t *out); /* 0 ok, -1 skip */
static void name_sanitize(char *s);
static void value_identity(const ubus_query_t *q, const ubus_value_t *v,
                           const char *key, value_list_t *vl); /* plugin, plugin_instance, type, type_instance */
```

- [ ] **Step 1: Failing tests.** Replies are built with `blob_buf_init` and `blobmsg_add_*`.
  - `walk_table_leaf`: reply `{memory:{free:1024}}` with path `memory.free` gives one callback, leaf INT64 1024.
  - `walk_array_index`: reply `{clients:[{signal:-60},{signal:-70}]}` with path `clients.1.signal` gives -70.
  - `walk_wildcard_table`: reply `{phy0:{load:12},phy1:{load:40}}` with path `*.load` gives keys `phy0` and `phy1`, in reply order.
  - `walk_wildcard_array`: path `clients.*.signal` gives keys `"0"` and `"1"`.
  - `walk_through_scalar_skips`: reply `{memory:"x"}` with path `memory.free` gives 0 callbacks, and no crash.
  - `wildcard_empty_table` gives 0 callbacks.
  - `wildcard_many_keys`: 200 keys give 200 callbacks.
  - `convert`:
    - BOOL true becomes GAUGE 1.0;
    - INT32 -5 is skipped for COUNTER;
    - INT32 -5 becomes DERIVE -5;
    - DOUBLE 2.9 becomes DERIVE 2;
    - DOUBLE NaN is skipped for DERIVE;
    - a string leaf is skipped.
  - `identity_defaults`:
    - query `system`, path `memory.free`, type `memory` gives `ubus` / `system` / `memory` / `free`;
    - path `uptime`, type `uptime` gives type_instance `""`;
    - wildcard key `phy0` gives plugin_instance `system-phy0`;
    - with PluginInstance `radio` set, the wildcard key gives `radio-phy0`.
  - `sanitize_long_and_odd_keys`:
    - `"aa:bb/c d"` becomes `"aa_bb_c_d"`;
    - a 300-byte key is cut to `DATA_MAX_NAME_LEN - 1`, NUL-terminated;
    - the byte `0xc3` becomes `_`.
- [ ] **Step 2:** Run `make unit`. Expected: FAIL.
- [ ] **Step 3:** Implement the functions. Walk with `blobmsg_for_each_attr` and match on `blobmsg_name`. For arrays, count elements to match the index. Convert with `blobmsg_cast_s64` and `blobmsg_get_double`.
- [ ] **Step 4:** Run `make unit` (PASS) and the strict-warnings compile (clean).
- [ ] **Step 5:** Mutant check: change the wildcard branch to stop after the first match, confirm `walk_wildcard_table` FAILs, then revert.
- [ ] **Step 6:** Commit, if authorised: `Add reply walking and value naming`.

### Task 4: Config, Args, duplicates, dispatch

**Files:** Modify `src/ubus.c`, `tests/unit.c`.

**Interfaces:**
- Consumes: Tasks 2–3.
- Produces:

```c
static int query_args_set(ubus_query_t *q, const char *json); /* 0 ok, -1 invalid or not an object */
static int query_check_duplicates(const ubus_query_t *q);     /* 0 ok, -1 two values same identity */
static void query_dispatch_reply(ubus_query_t *q, const struct blob_attr *msg);
static int ubus_config(oconfig_item_t *ci);                   /* registered via plugin_register_complex_config("ubus", …) */
```

Config keys exactly: top level `Socket`, `Timeout`, `<Query "name">`; inside a query `Object`, `Method`, `Interval`, `Args`, `<Value>`; inside a value `Path`, `Type`, `TypeInstance`, `PluginInstance`. Read them with `cf_util_get_string`, `cf_util_get_int` and `cf_util_get_cdtime`.

- [ ] **Step 1: Failing tests.**
  - `args_valid`: `{"device":"phy0-ap0"}` gives 0, and the blob has one string attr `device`.
  - `args_invalid`: `{bad`, `[1,2]` and `"x"` each give -1.
  - `dup_detect`: two values `memory.free memory` in one query give -1. The same path with different TypeInstances gives 0. Two wildcard values with different literal tails give 0.
  - `dispatch_reply`: the `system info` fixture reply with 3 values gives 3 recorded `plugin_dispatch_values` calls with the expected identities and values.
- [ ] **Step 2:** Run `make unit`. Expected: FAIL.
- [ ] **Step 3:** Implement. `query_args_set` calls `blobmsg_add_json_from_string`. `ubus_config` rejects a query that's missing `Object`, `Method` or any `<Value>`, and a value that's missing `Path` or `Type`, with an ERROR naming the query and the key. It also rejects `Timeout` ≤ 0. The check that `Timeout` is shorter than the interval happens at init (Task 5), when the global interval is known.
- [ ] **Step 4:** Run `make unit` (PASS) and the strict-warnings compile (clean).
- [ ] **Step 5:** Commit, if authorised: `Add ubus plugin config and dispatch`.

### Task 5: Connection, read loop, collectd build glue, host integration

**Files:** Modify `src/ubus.c`. Create `collectd/build-glue.patch`, `tests/fake_object.c`, `tests/integration.sh`, `tools/host-test.sh`, and add `integration` to the `Makefile`.

**Interfaces:**
- Consumes: Task 4.
- Produces:
  - `module_register()`, which registers config, `ubus_init`, `ubus_shutdown`, and one `plugin_register_complex_read("ubus", <query name>, ubus_read, interval, &ud)` per query.
  - `ubus_read(user_data_t *)`: lock, connect if needed, `ubus_lookup_id` every read, `ubus_invoke(…, Timeout)`, then unlock. On a connection failure it runs `ubus_reconnect` and retries once.
  - `c_complain`/`c_release` on each query's state changes.
  - `ubus_init` checks every Type through `plugin_get_ds` (exactly one data source) and `Timeout` < the interval, in ms. A query that fails is dropped with an ERROR, and the others continue.
- Glue: model `collectd/build-glue.patch` on OpenWrt's `900-add-iwinfo-plugin.patch`:
  - `AC_CHECK_LIB(ubus, ubus_connect)`, plus `blobmsg_json`;
  - `AC_PLUGIN([ubus], …)`;
  - `ubus_la_LIBADD = -lubus -lubox -lblobmsg_json`;
  - a commented example in `collectd.conf.in`;
  - a pod section documenting every key and its default;
  - a README line.

- [ ] **Step 1: Write the failing integration cases.** Each case starts its own `ubusd -s build/it/ubus.sock`, `fake_object` and `collectd -f -C <case>.conf` with the `csv` and `logfile` plugins, and has a 30 s cap.
  - `basic`: within 3 intervals of 1 s, the csv files for `ubus-test/gauge-free` and `ubus-test-phy0/percent-load` exist, with the fixture values.
  - `args`: the fake object echoes `device` back as a number field, and the value arrives.
  - `object_missing`: query `nosuch`. The log has exactly one WARNING for it over 5 intervals, and the other queries keep flowing.
  - `object_restart`: kill and restart `fake_object`. Values resume within 3 intervals, with no collectd restart.
  - `ubusd_restart`: kill and restart `ubusd` and `fake_object`. Values resume, with one WARNING and one INFO.
  - `ubusd_late`: start collectd first and `ubusd` 3 s later. Same expectations as `ubusd_restart`.
  - `timeout`: method `slow` with `Timeout 200`. The read returns within about 200 ms (logged), and other queries aren't delayed by more than one timeout.
  - `bad_config`: each of these makes `collectd -t` exit non-zero, or logs an ERROR naming the key:
    - an unknown Type;
    - a type with 2 data sources (`if_octets`);
    - `Timeout` ≥ the interval;
    - bad `Args` JSON;
    - a missing `Path`;
    - duplicate values.
- [ ] **Step 2:** Apply `build-glue.patch` to `build/collectd-5.12.0`, copy in `src/ubus.c`, `autoreconf -fi`, then configure `--enable-ubus` and build. Run `tools/host-test.sh integration`. Expected: FAIL, because `ubus_read` isn't there yet.
- [ ] **Step 3:** Implement the connection and read parts. Keep the mutex held only around lookup and invoke. Dispatch happens inside the invoke callback, which libubus calls synchronously within `ubus_invoke`.
- [ ] **Step 4:** Run `tools/host-test.sh` (unit and integration). Expected: `ALL PASSED`. Also run the style check, and read its output.
- [ ] **Step 5:** Self-check the concurrency invariant: every use of the `ubus_context` sits inside the mutex, and no wait is unbounded. The design marks this area as risky, so a bounded reviewer gets `src/ubus.c` and the test results (per `collaboration.md`).
- [ ] **Step 6:** Commit, if authorised: `Add ubus read loop, build glue and integration tests`.

### Task 6: OpenWrt packaging and patch generation

**Files:** Create `openwrt/BASE`, `openwrt/packages.patch`, `tools/gen-patch.sh`, `examples/system-info.{conf,uci}`, `examples/network-interface.{conf,uci}`, `examples/network-device.{conf,uci}`.

**Produces:**
- `tools/gen-patch.sh <openwrt-packages-checkout>`. It checks that the checkout is at `openwrt/BASE`, writes `utils/collectd/patches/950-add-ubus-plugin.patch`, and applies `openwrt/packages.patch`.
- The patch has a `git am` header with `From:`, `Date:` and `Subject: collectd: add ubus plugin`, plus a body saying it's OpenWrt-only. Author and Signed-off-by come from the user's git config, filled in only when the user runs it.
- `packages.patch` contents:
  - add `ubus` to `COLLECTD_PLUGINS_SELECTED`, in alphabetical order;
  - `$(eval $(call BuildPlugin,ubus,ubus method values,ubus,+PACKAGE_collectd-mod-ubus:libubus +PACKAGE_collectd-mod-ubus:libubox +PACKAGE_collectd-mod-ubus:libblobmsg-json))`;
  - `ubus.json` containing `{}`;
  - `ubus) process_ubus "$cfg" ;;` in `process_plugins`;
  - `process_ubus`, which turns each `ubus_query` section with `enable 1` into a `<Query>` block (options `object`, `method`, `interval`, `args`, `list value`);
  - commented examples in `collectd.uci`.
  - `PKG_RELEASE` is **not** bumped. That waits for the user's request at PR time.

- [ ] **Step 1:** Clone openwrt/packages at `BASE` into `build/openwrt-packages`. This is a download: ask first, unless Task 1's approval covered it.
- [ ] **Step 2:** Write the patch and generator, then run the generator against the checkout. Expected: `git -C build/openwrt-packages apply --check` is clean, and `git am --show-current-patch`-style header validation passes (an `[a-zA-Z]*: ` header with all 4 lines).
- [ ] **Step 3:** Commit, if authorised: `Add OpenWrt packaging and patch generator`.

### Task 7: SDK builds (needs target confirmation and SDK download approval)

- [ ] **Step 1:** Ask the user to confirm the targets and releases (the earlier notes suggest `mediatek/filogic` master and 25.12, plus `x86/64`) and approve the SDK downloads into `build/sdk/`. Wait for the answer.
- [ ] **Step 2:** In each SDK, use `build/openwrt-packages` as a feed, select `collectd-mod-ubus`, and run `make package/collectd/{clean,compile}`. Then refresh the patch with quilt (`make package/collectd/refresh`) and confirm it matches the generated one, or copy the refresh back and regenerate.
- [ ] **Step 3:** Expected: no warnings from `ubus.c` in the build log, and `collectd-mod-ubus` contains `/usr/lib/collectd/ubus.so` and `/usr/share/collectd/plugin/ubus.json`. Record the package checksums in the handoff.

### Task 8: QEMU x86/64 run (needs the user's go-ahead for the VM)

- [ ] **Step 1:** Write a bounded run plan (`test-systems.md`), and record the VM's original packages and config.
- [ ] **Step 2:** Install `collectd` and `collectd-mod-ubus` from the same build. Remove `alt_config_file`, enable the `system-info` example by `uci`, then `/etc/init.d/collectd restart`.
- [ ] **Step 3:** Check that the generated `/tmp/collectd.conf` contains the `<Query>` block, and that the csv output has values that match `ubus call system info`. Then `service ubus restart`: the values resume and the log shows one WARNING and one INFO.
- [ ] **Step 4:** Restore the VM to the recorded state. Keep the raw logs in a local, uncommitted evidence folder.

### Task 9: Real routers (the user drives; read-only captures first)

- [ ] **Step 1:** The user captures `ubus -v list usteer`, `ubus call usteer local_info` and `ubus call dnsmasq metrics` from a Wi-Fi router. Write `examples/usteer.*` and `examples/dnsmasq.*` from the real fields, and add their replies (anonymised) as unit-test fixtures.
- [ ] **Step 2:** With the user's go-ahead, install on a wired-only router, then a Wi-Fi router. Values reach the user's collector, and CPU and RAM are compared with and without the plugin.

### Task 10: Docs and PR preparation (the user submits)

- [ ] **Step 1:** Write the user guide in `README.md`: what it does, UCI and native config, every key with its default, how names are formed, the examples, and how to remove `alt_config_file`.
- [ ] **Step 2:** Draft the PR description: what it adds, where it was tested (only the runs that actually happened), the LLM-use disclosure line, and no tool trailers. The user bumps `PKG_RELEASE` on request, signs off and opens the PR.
