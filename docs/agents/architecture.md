# Architecture

Design of the current split: `docs/superpowers/specs/2026-12-02-rpcd-delegate-design.md`
(the all-C version before it is on branch `legacy`, tag v0.1.0).

- Two parts. `ucode/rpcd/collectd-ubus` is an rpcd ucode script publishing
  ubus object `collectd.ubus` (one method, `read`); `ucode/collectd/ubus.uc`
  (module `collectd.ubus`) holds its pure logic: the path syntax (dot keys,
  jsonfilter's `@`, `["…"]`, `[N]`, `[*]`, marks `{query.lookup}` on `*`,
  leaf paths below a query `Path`), `prepare` (parses one path entry,
  checks marks against the configured lookups and the lookup rules, and
  sanitises the naming parts; an error message otherwise), and `apply`
  (refills lookup tables first, then walks each shared root `Path` once
  for the value paths below it, applies marks, returns `[index,
  plugin_instance, type_instance, number]` in path order). A path entry
  with a mistake gets `[index, message]` in `errors`, also on a failed
  call. The
  script calls targets with `ubus.defer` (never blocking rpcd), keeps the
  lookup tables between reads, and serves local root only (not
  `ubus_rpc_session` callers). Path syntax history:
  `2026-11-29-bracket-paths-design.md`,
  `2026-12-01-root-paths-marks-shared-calls-design.md`.
- `src/ubus.c` is the collectd plugin: config (unchanged options), call
  groups (same Object, Method, Args and interval form one `ubus_call_t`,
  one read callback each), one `read` request per call
  (`call_request_build()`: each path with its naming parts `base`, `type`,
  `ti`, or its `lookup`; every configured lookup; `wait`; path index ->
  query and value in `slots`), and `read_reply()` dispatching the values
  and logging each error once: the query is dropped and the request
  rebuilt without it. Two values with one series name are not detected
  (collectd logs "Value too old"). Every reply attribute is validated
  (`blobmsg_check_attr`).
- Side effects: one shared `ubus_context` guarded by one mutex. Each call
  keeps rpcd's object id with the connection it was looked up on
  (`ubus_conn`) and looks up again only on "Not found" (rpcd restarted, or
  a missing target) or after a reconnect: `ubus_lookup_id()` has no
  timeout. A read is one synchronous `ubus_invoke()` of rpcd's `read`
  with `Timeout`. The script keeps at most one call running per object,
  method and args: a read joins a running call, and a reply that comes
  after the caller's `wait` is kept and returned at once by the next read
  with `late: true` (also for a read that joined an earlier read's call);
  C logs recovery only for replies that are not late. ucode's deferred
  calls time out after 30 s.
- Tests: `tests/unit.c` includes `src/ubus.c` (request building, errors
  dropping queries, reply dispatch, malformed and random replies under ASan);
  `tests/ucode/` tests the module with the host ucode; `tests/
  integration.sh` runs ubusd, rpcd (with the script), fake objects and
  collectd on the host.
- `collectd/build-glue.patch`: autotools, conf and pod changes in collectd's
  tree. `openwrt/packages.patch`: `utils/collectd` Makefile (deps, install
  hook for the two ucode files, postinst restarting rpcd), init handler
  (`process_ubus`), UCI examples, `ubus.json`; `tools/gen-patch.sh` adds
  the patch and copies the ucode files.
