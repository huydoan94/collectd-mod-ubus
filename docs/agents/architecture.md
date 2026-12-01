# Architecture

- `src/ubus.c` is the plugin; `src/utils/ubus_path/ubus_path.c` and `.h`
  parse `Path` strings (dot keys plus jsonfilter's `@`, `["…"]`, `[N]`,
  `[*]`; design `docs/superpowers/specs/2026-11-29-bracket-paths-design.md`;
  marks `{query.lookup}` on `*`, leaf paths below a query `Path`; design
  `docs/superpowers/specs/2026-12-01-root-paths-marks-shared-calls-design.md`)
  into steps, with no ubus or collectd dependency. Both keep these paths in
  collectd's source tree, into which `tools/gen-patch.sh` copies them
  (collectd's layout for plugin helpers, like `src/utils/ovs/`).
- Pure parts (reply walking, naming, number conversion) are separate
  functions with no ubus or collectd side effects, so `tests/unit.c` can
  `#include "../src/ubus.c"` and drive them with synthetic blobmsg replies;
  `tests/unit_path.c` covers the path syntax and its error messages.
- Each query's values form walk trees at init (`walk_part_t`): paths with
  the same first steps share nodes, so a reply is walked once per query,
  in reply order; a lookup is a part of its own, so tables change in config
  order. The walk records the key each `*` matched; at dispatch, keys whose
  `*` carries a mark are replaced with the name the lookup (`<Value NAME>`,
  resolved at init to `ubus_value_t.marks`, a table sorted for binary
  search) holds for them. Identifier parts other than the keys are made
  once at init (`value_names_set()`).
- Side effects: one shared `ubus_context` guarded by one mutex. Queries with
  the same Object, Method, Args and interval form one `ubus_call_t` at
  init: one collectd read callback per call, and its reply is read by every
  query of the call in config order. Each call keeps its object id with
  the connection it was looked up on (`ubus_conn`), and looks up again only
  on "Not found" or after a reconnect: `ubus_lookup_id()` has no timeout.
- Calls are asynchronous (`ubus_invoke_async()`), at most one in flight per
  call; reads poll the ubus socket themselves (`ubus_receive()`), so a
  late reply is dispatched by whichever read comes next. Requests are
  aborted before reuse, before a reconnect and at shutdown. Design:
  `docs/superpowers/specs/2026-11-29-one-call-in-flight-design.md`.
- `collectd/build-glue.patch`: autotools, conf and pod changes in collectd's
  tree. `openwrt/packages.patch`: `utils/collectd` Makefile, init handler
  (`process_ubus`), UCI examples, `ubus.json`.
