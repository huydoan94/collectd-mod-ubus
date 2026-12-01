# Root paths, name marks and shared calls Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
> This project: the primary agent executes every task itself (user rule, no subagents).

**Goal:** Replace `Map` with `{query.lookup}` marks on `*` steps, add a root `Path` per query, and let queries with the same call share one ubus call per interval.

**Architecture:** The path parser learns marks and gains a leaf mode and a concatenation helper. `src/ubus.c` builds each value's steps from root and leaf, resolves marks per step at init, keeps the key of every `*` during the walk and renames at dispatch. The call state moves from `ubus_query_t` into a new `ubus_call_t` group that owns the request, the object id cache and the complaint, and fans the reply out to its queries.

**Tech Stack:** C (gnu11), collectd 5.12 plugin API, libubus/libubox blobmsg, POSIX sh (init script, tests).

**Spec:** `docs/superpowers/specs/2026-12-01-root-paths-marks-shared-calls-design.md`

## Global Constraints

- C follows collectd's `.clang-format`; `src/ubus.c` and `src/utils/ubus_path/` compile clean with the strict flags in the Makefile.
- MIT SPDX header in every source file; no hostnames, addresses, real MACs or router names in tracked files (placeholders `AA:BB:CC:DD:EE:0N`, `phone-N.lan`, `192.0.2.N`).
- `make check` passes before every commit; no AI trailers in commits; never push; never bump versions.
- Series names for paths without marks are unchanged (root + leaf = same name as the full path).
- Mark syntax: `{query.lookup}` directly after `*` or `[*]`, split at the last dot.
- Lookup paths: exactly one `*`, no marks.
- Shared call key: same Object, Method, Args (byte-equal blob) and resolved interval.
- Startup info for groups of two or more: `queries "a", "b" share one call of OBJECT METHOD`.

## Review Focus

- A mark whose lookup holds no name for a key → the key stays as matched (MAC kept), no error per read.
- A root that ends at a number and a `<Value>` without `Path` → dispatches the root's numbers.
- A group whose call fails or is in flight → one warning naming every query of the group, one recovery line.
- ubusd restart with a group in flight → the group's request is dropped once, not once per query (no double abort).
- A key containing `{` written in brackets (`["a{b"]`) still matches; the dot form `a{b` is an error.

---

### Task 1: Path parser: marks, `{` ends labels, leaf mode, concatenation

**Files:**
- Modify: `src/utils/ubus_path/ubus_path.h`, `src/utils/ubus_path/ubus_path.c`
- Test: `tests/unit_path.c`

**Interfaces:**
- Produces: `ubus_path_step_t.map` (`char *`, NULL without a mark; the text between the braces).
- Produces: `int ubus_path_parse_leaf(ubus_path_t *path, const char *str, char *err, size_t err_size);` like `ubus_path_parse`, but `@`/`$` followed by `.` or `[` is the error `"prefix \"@\" or \"$\" only on the query's Path"` at offset 0, and a leading `[` is allowed as the first step.
- Produces: `int ubus_path_concat(ubus_path_t *dst, const ubus_path_t *root, const ubus_path_t *leaf);` deep copy of root's then leaf's steps into an empty `dst`; returns 0 or -1 (out of memory); `wildcards` summed.

- [ ] **Step 1: Write failing tests in `tests/unit_path.c`** (extend `path_syntax_tests()`):
  - `*.*{names.name}.signal` → 3 steps `*`, `*`, `signal`; step 1 `map == "names.name"`, steps 0 and 2 `map == NULL`.
  - `[*]{a.b}` and `*{a.b}.*{c.d}` → marks on each wildcard.
  - `*{a.b.c}` → map `"a.b.c"` (split later at last dot).
  - Errors with offsets: `*{names.name` → `missing "}" at offset 1`; `*{}` → `empty mark at offset 1`; `*{names}` → `mark must be "query.lookup" at offset 1`; `*{.x}` and `*{x.}` same message; `signal{a.b}` → `a mark needs a "*" before it at offset 6`; `["x"]{a.b}` → same message at offset 5.
  - `a{b` → error (`{` ends a label; the step after it is a mark on a non-wildcard): `a mark needs a "*" before it at offset 1`.
  - `["a{b"]` → one key step `a{b`.
  - Leaf: `ubus_path_parse_leaf("@.x")` and `("$[0]")` fail with the prefix message; `("[\"k\"].x")` → 2 steps; `("signal")` → 1 step.
  - Concat: root `*.*{n.m}` + leaf `measurements[*].rssi` → 5 steps, wildcards 3, step 1 map `n.m`; freeing `dst` leaves root and leaf intact.

- [ ] **Step 2: Run `make unit`; expect the new path tests to FAIL** (unknown field `map`, missing functions).

- [ ] **Step 3: Implement.** `parse_label` stops at `.`, `[` or `{`; after any step, if the next char is `{`, parse a mark: content up to `}` (no nesting, no escapes), validate non-empty with a dot that has text on both sides, attach to the step just added; a mark on a non-`UBUS_PATH_ANY` step is the error above. Update the file's syntax comment. `ubus_path_free` frees `map`.

- [ ] **Step 4: Run `make unit strict style`; expect PASS.**

- [ ] **Step 5: Commit** `Parse name marks on "*" in paths`.

### Task 2: Plugin: root Path, marks replace Map

**Files:**
- Modify: `src/ubus.c`
- Test: `tests/unit.c` (replace `map_replaces_last_key` and `map_resolution`), `tests/integration.sh` (`case_map`, `case_bad_config`)

**Interfaces:**
- Consumes: Task 1's `map` field, `ubus_path_parse_leaf`, `ubus_path_concat`.
- Produces: `ubus_query_t.root` (`char *`, NULL) and `root_steps` (`ubus_path_t`); `ubus_value_t.path` holds the full path text (root, `.` unless the leaf starts with `[`, leaf) for messages and the duplicate check; `ubus_value_t.marks` (`const struct ubus_value_s **`, one entry per step, NULL where no mark), resolved in `query_init`; `ubus_value_t.map`/`mapped` removed.
- Produces: `walk_cb` signature becomes `(const ubus_query_t *q, const ubus_value_t *v, const char *const *keys, size_t keys_num, struct blob_attr *leaf, void *ctx)`, where `keys[i]` is what the i-th `*` matched; a helper `static void keys_join(const ubus_value_t *v, const char *const *keys, size_t n, bool rename, char *out, size_t size)` joins with "-" and, when `rename`, replaces keys whose step has a resolved mark and a name (case-insensitive lookup).

- [ ] **Step 1: Write failing unit tests in `tests/unit.c`:**
  - `marks_rename_marked_key`: reply `{"hostapd.phy1-ap0":{"aa:bb:cc:dd:ee:01":{"signal":-61},"aa:bb:cc:dd:ee:02":{"signal":-70}}}`, lookup table `AA:BB:CC:DD:EE:01 → phone-1.lan`, value `*.*{names.name}.signal` → dispatched instances `sta-hostapd.phy1-ap0-phone-1.lan` and `sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02`.
  - `marks_two_wildcards`: `*{aps.name}.*{names.name}.signal` with `hostapd.phy1-ap0 → 5g` → `sta-5g-phone-1.lan`.
  - `marks_middle_wildcard`: `*.*{names.name}.measurements[*].rssi` → `lm-hostapd.phy1-ap0-phone-1.lan-0`.
  - `root_and_leaf`: query root `*.*`, leaves `signal` and `["signal"]`-style bracket leaf `[0]` on an array → same instances as the full paths; value without Path under root `*.*.signal` dispatches.
  - `mark_resolution`: `names.name` resolves; `names.nosuch`, `nosuch.name` fail init with `no query "names" with a lookup <Value nosuch>` / `no query "nosuch" …`; `a.b.c` splits as query `a.b`, lookup `c`.
  - `lookup_rules`: lookup path with two `*` → config error `needs exactly one "*"`; lookup with a mark → error; `Map` option → error `unknown option "Map" in <Value>; mark the "*" instead, for example Path "*.*{names.name}.signal"`.
- [ ] **Step 2: Run `make unit`; expect FAIL.**
- [ ] **Step 3: Implement** root `Path` in `query_config` (parsed once, kept as text and steps; a query-level Path after values must still apply, so build value steps at the end of `query_config`, not in `value_config`); value Path optional only under a root; `query_check_duplicates` uses full steps; `value_identity` takes the joined key as today. Walk keeps a `const char *keys[]` stack sized by `wildcards` (index buffers per depth for array keys).
- [ ] **Step 4: Update `case_map` in `tests/integration.sh`** to `Path "*.*{names.name}.signal"` (no Map), add a root variant query `sta2` with `Path "*.*{names.name}"` and leaf `signal` expecting `sta2-hostapd.phy1-ap0-phone-1.lan`; add to `case_bad_config`: `Map "names.name"` → `unknown option "Map"`, `Path "signal{names.name}"` → `a mark needs`, lookup with two `*` → `exactly one`.
- [ ] **Step 5: Run `make check`; expect ALL PASSED.**
- [ ] **Step 6: Commit** `Mark the renamed "*" in the path; add a query root Path`.

### Task 3: Shared calls

**Files:**
- Modify: `src/ubus.c`
- Test: `tests/unit.c`, `tests/integration.sh`

**Interfaces:**
- Produces: `typedef struct { ubus_query_t **queries; size_t queries_num; char *object, *method (borrowed from first query); struct blob_buf *args (borrowed); cdtime_t interval; c_complain_t complaint; uint32_t object_id; uint64_t object_conn; struct ubus_request req; bool in_flight; cdtime_t sent; int last_status; } ubus_call_t;` with a static list `calls`/`calls_num`; the per-call fields leave `ubus_query_t`.
- Produces: `static bool query_same_call(const ubus_query_t *a, const ubus_query_t *b)` (object, method, `blob_len` + `memcmp` of args, interval) and `static int calls_build(void)` run in `ubus_plugin_init` after `query_init` of every valid query, in config order.
- The read callback, `query_call`, `query_send`, `query_wait`, `query_drop`, `query_lookup`, `query_complete` and `query_reply` operate on `ubus_call_t`; `query_reply` dispatches to each query of the call in order. Read callback name `ubus-<first query name>`. Messages name the group as `query "a"` for one, `queries "a", "b"` for several.

- [ ] **Step 1: Write failing unit tests:** `same_call_rules` (equal; differ by method, by Args `{"a":1}` vs `{"a":2}`, by interval → not same; empty Args vs none → same); `shared_reply_dispatches_all` (two queries in one call, one reply → both instances dispatched; a lookup in the group fills its table before a later query uses it in the same reply).
- [ ] **Step 2: Run `make unit`; expect FAIL.**
- [ ] **Step 3: Implement**, including the startup info line and shutdown freeing the calls.
- [ ] **Step 4: Add `case_shared_call` to `tests/integration.sh`:** two queries `sta` and `lm` on `usteer get` with Interval 1, `ubus monitor` for 8 s: calls to `get` between 7 and 9 (one per interval, not two); both series present; info line `queries "sta", "lm" share one call of usteer get` in the log. Add `case_shared_slow`: two queries on `slowobj slow` with `{"ms":3000}`, Timeout 300: calls in 16 s between 3 and 5, both dispatch late replies, exactly one "still waiting" warning naming both.
- [ ] **Step 5: Run `make check` (and the integration suite twice more for timing); expect ALL PASSED.**
- [ ] **Step 6: Commit** `Share one call among queries asking the same`.

### Task 4: UCI, docs and packaging

**Files:**
- Modify: `build/openwrt-packages/utils/collectd/files/collectd.init` (then regenerate `openwrt/packages.patch` with `git diff`), `collectd/build-glue.patch` (POD), `README.md`, `examples/usteer.conf`, `examples/usteer.uci`, `docs/agents/architecture.md`, `docs/agents/status.md`
- Test: `tests/test_docs.sh` via `make check`; init script by `sh -n` and a generated-config check on the VM (Task 5)

- [ ] **Step 1:** `collectd.init`: `option path` → `\t\tPath "<root>"` before values; `option map` present → `$LOG err "ubus: query '$name': option map was removed; mark the \"*\" in the path, for example list value '*.*{names.name}.signal signal_power'"` and skip the section; remove `ubus_map`.
- [ ] **Step 2:** POD: document query `Path`, marks (with `{` ending labels and the bracket escape), lookups with exactly one `*`, shared calls; remove `Map`. README and examples: usteer config in the new form (root `*.*{names.name}`), "who is on which radio" example, shared calls paragraph.
- [ ] **Step 3:** Regenerate the 950 patch (`tools/gen-patch.sh` into `build/openwrt-packages`, placeholder author) and `openwrt/packages.patch`; `make package/collectd/refresh` in the x86 SDK must be a no-op.
- [ ] **Step 4:** Run `make check`; grep tracked files for private data; expect clean.
- [ ] **Step 5: Commit** `Document root paths, marks and shared calls; UCI option path`.

### Task 5: Verify on VM .2 and rebuild filogic

- [ ] **Step 1:** x86 SDK build (downloads blocked), stage hashes; record VM state.
- [ ] **Step 2:** VM run by UCI with emulators (usteer, hosthints): root + marks rename; usteer-sta and usteer-lm share one call (`ubus monitor` count over 20 s at Interval 2 ≈ 10, not 20); `option map` section refused with the error; lookups not dispatched; collectd running. Evidence under `build/evidence/2026-12-01-vm2-marks-shared/`.
- [ ] **Step 3:** Restore and reboot the VM; state hashes equal.
- [ ] **Step 4:** Filogic 25.12 rebuild; update `build/filogic-25.12/SHA256SUMS`; HANDOFF.md.
- [ ] **Step 5:** Give the user the complete new `01-ubus.conf`.
