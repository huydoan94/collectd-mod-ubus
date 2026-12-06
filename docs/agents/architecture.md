# Architecture

Design of the current split: `docs/superpowers/specs/2026-12-02-rpcd-delegate-design.md`
(the all-C version before it is on branch `legacy`, tag v0.1.0); one read
per interval: `2026-12-04-one-read-per-interval-design.md`.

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
  `ubus_rpc_session` callers). It refuses calls whose method looks like it
  changes the system (`call_refused()` in the module: verb prefixes and
  `_set`/`_req` suffixes, `service state`): their paths get the refusal as
  errors, so the plugin drops those queries. Path syntax history:
  `2026-11-29-bracket-paths-design.md`,
  `2026-12-01-root-paths-marks-shared-calls-design.md`.
- `src/ubus.c` is the collectd plugin: config (unchanged options), call
  groups (same Object, Method, Args and interval form one `ubus_call_t`),
  read groups (every call of one interval forms one `ubus_read_t`, one
  read callback, one `read` request: `read_request_build()`: `calls`, each
  with its paths and their naming parts `base`, `type`, `ti`, or a
  `lookup`; every configured lookup; `wait`; path index, counted across
  the calls -> query and value in `slots`; call index -> call in `sent`),
  and `read_reply()` dispatching the values, taking each call's
  `[status, late]` (logged per call by `call_log()`) and logging each
  error once: the query is dropped and the request rebuilt without it. Two values with one series name are not detected
  (collectd logs "Value too old"). Every reply attribute is validated
  (`blobmsg_check_attr`).
- Side effects: one shared `ubus_context` guarded by one mutex. Each read
  keeps rpcd's object id with the connection it was looked up on
  (`ubus_conn`) and looks up again only on "Not found" (rpcd restarted)
  or after a reconnect: `ubus_lookup_id()` has no
  timeout. A read is one synchronous `ubus_invoke()` of rpcd's `read`
  with `Timeout`. The script keeps at most one call running per object,
  method and args, with every read waiting for it (reads of two intervals
  can share one): a read joins a running call; it is answered when its
  calls are done or by a uloop timer just before the caller's `wait`
  (calls still running: `UBUS_STATUS_TIMEOUT`); a reply no read waits for
  is kept and returned by the next read as late (so is a reply to a call
  an earlier read started); C logs recovery only for replies that are not
  late. `defer()` runs arriving replies while it looks an object up, so a
  read is answered only after all its calls are started. Lookup paths of
  all calls are applied before values. ucode's deferred calls time out
  after 30 s. The script sets ubus and uloop `guard()`s: an exception in
  a reply or timer callback would otherwise end rpcd's loop; it goes to
  syslog (`user.err : collectd.ubus: …` in logread), and that read is
  answered by rpcd's 30 s guard.
- Tests: `tests/unit.c` includes `src/ubus.c` (request building, errors
  dropping queries, reply dispatch, malformed and random replies under ASan);
  `tests/ucode/` tests the module with the host ucode; `tests/
  integration.sh` runs ubusd, rpcd (with the script), fake objects and
  collectd on the host.
- `collectd/build-glue.patch`: autotools, conf and pod changes in collectd's
  tree. `openwrt/packages.patch`: `utils/collectd` Makefile (deps, install
  hook for the two ucode files, postinst reloading rpcd: SIGHUP, rpcd re-executes itself and keeps
  its sessions), init handler
  (`process_ubus`), UCI examples, `ubus.json`; `tools/gen-patch.sh` adds
  the patch and copies the ucode files.
