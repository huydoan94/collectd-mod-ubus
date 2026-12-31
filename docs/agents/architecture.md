# Architecture

All in C, as in v0.1.0; 0.2.x read through an rpcd ucode script instead
(work order and reasons: `build/work-orders/2026-12-14-back-to-c.md`,
local). Path syntax: jsonfilter's for strings and brackets (checked against
its lexer), dot labels taking any character but `.`, `[` and `{`.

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
  once at init (`value_names_set()`). Per reply: one `value_list_t`
  (`dispatch_ctx_t`), and the plugin instance is made once for the values
  under one matched key (`name_cached()`); a lookup refills its table into
  a kept entry array and string buffer, so steady replies allocate nothing.
- Side effects: one `ubus_context`, used only by the plugin's thread
  (`ubus_thread_main()`, started at init with `plugin_thread_create()`);
  no read callbacks and no lock. Queries with the same Object, Method,
  Args and interval form one `ubus_call_t` at init; its reply is read by
  every query of the call in config order. The thread sends each call
  when due (`call_tick()`, monotonic clock), sleeps in `poll()` on the
  ubus socket and a wake-up pipe until a reply, the next call or a
  Timeout, and dispatches replies from `ubus_handle_event()`. Not uloop:
  `uloop_run` installs SIGINT/SIGTERM/SIGCHLD handlers.
- At most one call in flight per call (`ubus_invoke_async()`); after
  Timeout a "still waiting" warning (once until recovery; a reply later
  than Timeout is dispatched but is no recovery); after 60 s it is dropped
  and the next is sent. Each call keeps its object id with the connection
  it was looked up on (`ubus_conn`) and looks up again (at once, once) on
  "Not found" or after a reconnect: `ubus_lookup_id()` has no timeout, and
  ubusd answers it itself. Reconnect at most once per second. Requests are
  aborted before reuse, before a reconnect and at shutdown; shutdown wakes
  the thread through the pipe and joins it.
- Read list: at init, queries whose call no ACL file grants are marked and
  never called (`queries_mark_refused()`); marks still find their lookups,
  which stay empty, so keys keep their names. The files are ubusd's (`/usr/share/acl.d`,
  `UBUS_ACL_DIR`), read with `blobmsg_add_json_from_file()`: entries for
  the user `collectd`, object names matched as ubusd does (`*` at the end
  for a prefix, method `*` for all), from files of root (or of the user
  collectd runs as) that no one else can write. ubusd exempts root, so
  the plugin checks; the method names are in no C code. The shipped list
  is `openwrt/acl.d/collectd-mod-ubus.json`, kept short on purpose (the
  upstream maintainer's wish): core services and usteer, numeric replies;
  users add the rest in their own file, also `luci-rpc getHostHints` for
  names. A method goes in only after its handler was read: no change of
  state with any arguments, no argument that names a file or socket for a
  root process to open, no secrets in the reply (`tests/unit.c` names
  ones left out). `tools/gen-patch.sh`
  copies into the package; `packages.patch` installs it and creates the
  user (`BuildPlugin`'s fifth argument).
- `collectd/build-glue.patch`: autotools, conf and pod changes in collectd's
  tree. `openwrt/packages.patch`: `utils/collectd` Makefile, init handler
  (`process_ubus`), UCI examples, `ubus.json`, the ACL file's install and
  the `collectd` user.
