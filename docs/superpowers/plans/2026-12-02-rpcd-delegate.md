# rpcd does the work, the plugin collects: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
> This project: the primary agent executes every task itself, on main (user rules).

**Goal:** Move the ubus call, JSON walk, paths, lookups and marks from C into a ucode module used by an rpcd plugin `collectd.ubus`; the C plugin keeps config, call groups, robustness, naming and dispatch.

**Architecture:** A ucode module `collectd/ubus.uc` holds the pure logic (path parser, `check`, `apply` with lookup tables); the rpcd script `collectd-ubus` publishes object `collectd.ubus` (`check`, `read`) using it and `ubus.defer`. `src/ubus.c` sends one `read` per call group and dispatches the returned `[index, key, number]` triples; it runs `check` once per connection before reading.

**Tech Stack:** C (collectd 5.12 plugin API, libubus/blobmsg), ucode (rpcd-mod-ucode, ucode-mod-ubus/fs), POSIX sh tests, OpenWrt SDK.

**Spec:** `docs/superpowers/specs/2026-12-02-rpcd-delegate-design.md`

## Global Constraints

- Configuration, series names and logged behaviour stay as today; error texts for paths and marks keep today's wording and "at offset N".
- Object `collectd.ubus`, methods `check` and `read`, shapes as in the spec; every call to a target is deferred (never `ubus.call` inside rpcd).
- Packaging: script `/usr/share/rpcd/ucode/collectd-ubus` (0644), module `/usr/share/ucode/collectd/ubus.uc` (0644); collectd-mod-ubus depends on `+rpcd +rpcd-mod-ucode +ucode-mod-ubus`; postinst restarts rpcd unless `$IPKG_INSTROOT`/`$PKG_INSTROOT` is set.
- MIT SPDX header in every source file (`// SPDX-License-Identifier: MIT` in ucode); placeholders only (AA:BB:…, phone-N.lan, 192.0.2.N).
- `make check` before every commit; no AI trailers; never push; never bump versions; downloads only the approved ucode, uci and rpcd sources, pinned to OpenWrt's commits.

## Review Focus

- rpcd starts after collectd (boot order) → reads retry `check` quietly, one warning, data once rpcd is up.
- rpcd restarted while collecting → names fall back to keys until the next lookup read, no error storm, data continues.
- A config that `check` rejects entirely (all queries invalid) → errors once, plugin keeps running, no reads sent.
- Target object slower than Timeout → plugin's one-call-in-flight still holds (rpcd's deferred call stays pending); rpcd answers other callers.
- A reply value that is a huge integer, negative for counter, or a double → same conversion as today (value_convert unchanged).

---

### Task 1: Host ucode, uci and rpcd

**Files:**
- Modify: `tools/host-deps.sh` (pins: ucode `dfc64d41fd720163ac21d9feb9cb224d1a80fd75`, uci `66127cd76c5d0bd46d5a90302cc6110f53a4e2f8`, rpcd `469d7852316ef692805396d8af744ec43604b842`, from `https://git.openwrt.org/project/{ucode,uci,rpcd}.git`)
- Create: `tools/host-rpcd.sh` (starts ubusd + rpcd for tests: `--socket SOCK --ucode-dir DIR`)

**Interfaces:**
- Produces: `build/host/bin/ucode` with modules `ubus`, `fs`, `uloop` under `build/host/lib/ucode/`; `build/host/sbin/rpcd` whose ucode plugin loads scripts from a directory the tests choose (if the directory is compiled in, build rpcd with it pointing at `build/host/share/rpcd/ucode` and have tests copy scripts there).
- Produces: `sh tools/host-rpcd.sh start DIR SOCK` / `stop` usable by tests/integration.sh under its existing `unshare -r` setup.

- [ ] Step 1: Add the three checkouts and cmake builds (ucode with `-DUBUS_SUPPORT=ON -DFS_SUPPORT=ON -DULOOP_SUPPORT=ON`, others off as OpenWrt sets them; rpcd with its ucode plugin on). If ucode needs a newer libubox, move the libubox pin to OpenWrt's `a396f38a8568a1d670c240465cd8d24fdfdf6463` (record the ruling).
- [ ] Step 2: Smoke test (manual, recorded in the ledger): `tools/host-rpcd.sh` with a script returning `{ t: { m: { call: () => ({ ok: 1 }) } } }`; `build/host/bin/ubus -s SOCK call t m` prints `"ok": 1`.
- [ ] Step 3: `make check` (unchanged suite) passes; commit `Build ucode, uci and rpcd for host tests`.

### Task 2: ucode module: paths, check, apply

**Files:**
- Create: `ucode/collectd/ubus.uc`
- Create: `tests/ucode/run.uc` (assert helpers, runs every `tests/ucode/test_*.uc`), `tests/ucode/test_paths.uc`, `tests/ucode/test_apply.uc`
- Modify: `Makefile` (target `ucode-test`: `build/host/bin/ucode -L build/host/lib/ucode -L ucode tests/ucode/run.uc`, added to `check`)

**Interfaces:**
- Produces (exports): `parse(path) -> { steps: [ {kind: 'key'|'index'|'any', key, index, mark} ], wildcards } | { error: "… at offset N" }`; `check(paths, lookups) -> [ {wildcards, last, marks} | {error} ]` where `paths[i]` is a string or `{path, lookup}`; `apply(reply, parsed_paths, tables) -> [[i, key, number]]`, refilling `tables[lookup]` (an object of lower-cased key → name, first wins) for lookup paths, in path order.

- [ ] Step 1: Port every case of `tests/unit_path.c` (dot form, jsonfilter form, several wildcards, escapes, 127-byte limit, errors with exact texts and offsets, marks incl. `signal{a.b}` at offset 6, leaf rules) to `test_paths.uc`; `check` tests: wildcards/last (`memory.free` → 0/"free", `load[2]` → "2", `*.*{n.m}.signal` → 2/"signal", marks ["n.m"]); lookup without exactly one `*` → `needs exactly one "*"`; unknown mark → `mark {x.y}: no query "x" with a lookup <Value y>`.
- [ ] Step 2: `test_apply.uc`: usteer-shaped reply → `*.*.signal` keys `hostapd.phy1-ap0-aa:bb:cc:dd:ee:01`; `[0]` and `["a.b"]`; booleans → 1/0, strings skipped; lookup entry `{path: "*.name", lookup: "names.name"}` on a hints reply fills the table (upper-case key found by lower-case MAC); mark renames, unknown key kept; lookup earlier in the same paths names a later one; output order = path order then reply order.
- [ ] Step 3: Run `make ucode-test`: FAIL (module missing).
- [ ] Step 4: Implement the module (parser from the spike, extended to today's full syntax and messages; parsed-path cache bounded at 1024).
- [ ] Step 5: `make ucode-test` PASS; `make check` PASS; commit `Paths, lookups and marks in a ucode module`.

### Task 3: rpcd script `collectd.ubus`

**Files:**
- Create: `ucode/rpcd/collectd-ubus`
- Modify: `tests/integration.sh` (new case `rpcd_methods`, starts ubusd, rpcd with the script and module, and `build/fake_object`)

**Interfaces:**
- Consumes: Task 2 exports; Task 1 host rpcd.
- Produces: object `collectd.ubus`: `check {paths, lookups}` → `{results: [...]}`; `read {object, method, args, paths}` → `{values: [[i, key, number]]}`; NOT_FOUND for a missing target (defer returned null), INVALID_ARGUMENT for a malformed request, the target's status otherwise; lookup tables kept in the script between reads.

- [ ] Step 1: Integration case `rpcd_methods`: `ubus call collectd.ubus check` with a bad path returns its error text; `read` on the fake object returns the expected triples; missing object → `Not found`; a `slow` fake call (3000 ms) under `read` while `check` answers within 200 ms (rpcd not blocked).
- [ ] Step 2: Run the case: FAIL (no script).
- [ ] Step 3: Implement the script (thin: argument checks, `defer`, module calls).
- [ ] Step 4: Case PASS, `make check` PASS; commit `rpcd object collectd.ubus`.

### Task 4: C plugin reads through rpcd

**Files:**
- Modify: `src/ubus.c`; `tests/unit.c`, `tests/stubs.c`; `tests/integration.sh` (every case runs rpcd with the script; marks/lookups/brackets cases unchanged in what they assert)
- Delete: `src/utils/ubus_path/`, `tests/unit_path.c`; Makefile references to them

**Interfaces:**
- Consumes: Task 3 object and shapes.
- Produces: `ubus_value_t` keeps `path` (whole path text), `lookup` (`"query.name"` for lookups) and from `check`: `wildcards`, `last`; `static int request_paths(struct blob_buf *, const ubus_call_t *)`, `static int check_apply(struct blob_attr *reply)` (marks queries invalid, logs today's messages with `query "%s": invalid Path "%s": %s`), `static void read_dispatch(ubus_call_t *, struct blob_attr *reply)`.

- [ ] Step 1: Unit tests: paths blob for a call group (config order, lookups as tables); `check_apply` with a fabricated reply sets `last`/`wildcards`, drops a query with an error and logs it once; duplicate detection uses `wildcards`/`last` (same cases as `dup_detect` today); `read_dispatch` maps triples to the right query/value with today's names (`ubus-sta-hostapd.phy1-ap0-phone-1.lan/signal_power-signal`), skips out-of-range indexes and non-numbers, converts per DS type.
- [ ] Step 2: `make unit`: FAIL.
- [ ] Step 3: Implement: call groups call `collectd.ubus read`; `check` once per connection before reads (until it succeeds a read only retries it; one warning while `collectd.ubus` is missing: `rpcd object collectd.ubus not found: is collectd-mod-ubus's rpcd script installed and rpcd restarted?`); delete the parser, walk tree, lookup tables and marks code.
- [ ] Step 4: Integration suite adapted; add `rpcd_restart` (restart rpcd mid-run: data continues, at most one warning and one recovery) and `rpcd_late` (rpcd starts 5 s after collectd: data after it starts, one warning).
- [ ] Step 5: `make check` PASS (twice for timing); commit `Read through rpcd's collectd.ubus`.

### Task 5: Packaging and docs

**Files:**
- Modify: `tools/gen-patch.sh` (copies `ucode/collectd/ubus.uc` and `ucode/rpcd/collectd-ubus` into `utils/collectd/files/`), `openwrt/packages.patch` (collectd-mod-ubus install of both files, DEPENDS, postinst), `collectd/build-glue.patch` (no `ubus_path` sources), `README.md`, `docs/agents/architecture.md`, `docs/agents/build-and-test.md`, `docs/upstream.md`, `.github/workflows/build.yml` paths filter (`ucode/**`)

- [ ] Step 1: Regenerate; x86 SDK build (downloads blocked) produces collectd-mod-ubus containing both ucode files; quilt refresh a no-op.
- [ ] Step 2: README: requirements (rpcd-mod-ucode), the one-time LuCI logout on install, "how it works" in two sentences; architecture notes.
- [ ] Step 3: `make check` PASS; commit `Package and document the rpcd script`.

### Task 6: VM and comparison

- [ ] Step 1: VM .2 by UCI with the usteer emulator and names (as in `build/evidence/2026-12-01-vm2-marks-shared`): same series as v0.1.0, rpcd restart, rpcd missing then installed.
- [ ] Step 2: A/B CPU (collectd + rpcd) against v0.1.0, three alternating rounds; evidence under `build/evidence/`.
- [ ] Step 3: Filogic 25.12 rebuild; HANDOFF.
