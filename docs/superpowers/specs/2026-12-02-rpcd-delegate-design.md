# rpcd does the work, the plugin collects: design

Status: approach chosen by the user (2026-12-02): "He want us to try 2,
since rpcd and ucode is heavily invested in and will be better soon";
replace the C implementation on main ("you keep working on main and
replace it"; the user keeps the all-C state on a branch "legacy", and
tag v0.1.0 is the last all-C release); split A ("Go with your pick").

Implementation notes (2026-12-02), where the code differs from the
design below: there is no `check` method. `read` takes each path with its
naming parts (`base`, `type`, `ti`) and every configured lookup, and
returns `[index, plugin_instance, type_instance, number]` plus `errors:
[[index, message]]`, also on a failed call; a path mistake is logged at
the first read and drops its query, and two values with one series name
are not detected. rpcd keeps at most one call running per object, method
and args, and a reply that comes after the caller's wait is returned by
the next read with `late: true`. A path is keys joined with dots or a
JSON list of keys; jsonfilter's forms are not supported.

## Why

An OpenWrt maintainer reviewing the plugin asked for the ubus side to
live in ucode under rpcd, where OpenWrt is investing, so that less C has
to be reviewed and maintained in openwrt/packages. Two spikes on VM .2
(build/evidence/2026-12-02-vm2-rpcd-delegate*/) showed it works: rpcd
calls the object without blocking itself (ubus.defer), applies our paths
in ucode and returns the numbers.

## Goals

- The C plugin no longer parses paths or walks replies; one ucode script
  shipped in collectd-mod-ubus does: the call to the target object, the
  path syntax, wildcards, lookups and marks.
- Configuration does not change: UCI and collectd.conf, paths, marks,
  lookups, query Path, Type/TypeInstance/PluginInstance, Args, Interval,
  Timeout. Series names do not change.
- Behaviour users see does not change: shared calls, at most one call in
  flight per call group, recovery after ubusd or rpcd restarts, a problem
  logged once and its recovery once.
- Path and mark mistakes are still reported with their position, once.

## Non-goals

- New path features. A ucode-only feature can come later, but this change
  is a move, not a redesign of the syntax.
- Keeping the C path walker as an option (the user rejected running both).
- Making rpcd faster; the cost below is accepted.

## Anti-goals

- rpcd waiting on a target object: every call to a target is deferred. A
  blocking call froze rpcd (and LuCI) for 2 s in the spike.
- A plugin that silently collects nothing: if the rpcd object is missing,
  the log says what to install or restart.

## Accepted cost (measured, VM x86_64)

rpcd CPU per read: about 0.7 ms per 15 KB of reply plus about 14 us per
value returned (390 values from usteer, 30 clients: about 6 ms; one value
from system info: 0.26 ms). Read latency 9-13 ms instead of 2.6 ms for
the 390 values. The C plugin's own walk was about 0.2 ms of a 5.3 ms read.

## Approaches

- **A. ucode does everything about the data (chosen).** C sends the call
  and its paths; ucode calls, applies paths, keeps lookup tables, applies
  marks, returns ready keys and numbers. Least C; lookup tables live in
  rpcd (an rpcd restart drops names until the next lookup read, as a
  collectd start does today).
- B. Split: ucode walks, C keeps lookups and renames. Names survive an
  rpcd restart, but both sides must understand marks.
- Both C and ucode paths, chosen by an option: rejected (twice the code
  to test and review, against the reason for the change).

## Interface: ubus object `collectd.ubus`

Published by `/usr/share/rpcd/ucode/collectd-ubus` (my call: a dotted
name groups it with collectd, like `network.device`). Two methods.

### `check`

Request: `{ "paths": [ "…", … ], "lookups": [ "query.name", … ] }`: every
path of every value of every query (value paths already joined with the
query Path, as today), and the names of all configured lookups.

Reply: one entry per path, in order:
`{ "results": [ { "wildcards": N, "last": "key" | null, "marks": [ "query.name", … ] } | { "error": "message at offset N" }, … ] }`.

- `wildcards`: number of `*`; `last`: the last step that is not `*` (its
  key, or an index's digits), for the default type instance.
- An error has today's wording and offset ("a mark needs a \"*\" before it
  at offset 6"), and covers a mark naming a lookup not in `lookups`
  ("no query \"x\" with a lookup <Value y>") and a lookup path without
  exactly one `*`.
- C uses it for what it checks today: invalid paths and marks drop their
  query with an error, the default type instance, and the duplicate-name
  check. Lookup paths are sent with a flag (`{ "path": "…", "lookup":
  "query.name" }`) so `check` applies the lookup rules.

### `read`

Request: `{ "object": "…", "method": "…", "args": {…}, "paths": [ "…" |
{ "path": "…", "lookup": "query.name" }, … ] }`: the paths of one call
group, in config order.

Reply: `{ "values": [ [ path index, "key", number ], … ] }`.

- ucode calls `object method args` with `ubus.defer`; a target that does
  not exist gives NOT_FOUND, a failed call its ubus status, a malformed
  request INVALID_ARGUMENT.
- Paths are applied in request order. A lookup path (with `lookup`)
  refills the table `query.name` from its string leaves (key compared
  ignoring case, first entry wins on repeats) and returns nothing. A mark
  `{query.name}` replaces the key its `*` matched with the name from that
  table, as today; keys without a name stay. So a lookup earlier in the
  same reply already names later values, as today.
- `key` is the keys matched by the `*` steps, joined with `-`, after
  renaming; "" without wildcards. Numbers: integers and doubles; booleans
  as 0/1; everything else skipped.
- Parsed paths are cached (bounded) since a collector asks the same paths
  every interval.

### Who may call it

`read` makes rpcd (root) call whatever object and method its caller
names, so both methods serve local root only (`request.info.acl.user`,
which is collectd on OpenWrt) and refuse calls carrying
`ubus_rpc_session` (rpcd's HTTP gateway), with PERMISSION_DENIED. No rpcd
ACL grants `collectd.ubus`.

## C plugin

Keeps: config parsing (unchanged options and errors other than path and
mark checks), call groups (same Object, Method, Args, interval), the read
callbacks, connection and reconnect, one call in flight, Timeout, the
60 s give-up, complaint logging, type checks against types.db, naming
(PluginInstance or query name + "-" + key; TypeInstance or `last`, empty
when it equals the type), sanitizing, value conversion per data-source
type, dispatch.

Changes:
- A call group calls `collectd.ubus read` with its paths instead of the
  target. The call-group key and logging stay; messages name the target
  (`calling usteer connected_clients failed: Not found`).
- `check` runs once per connection to ubus, before the first read; until
  it succeeds, reads only retry it. Invalid queries are dropped then (with
  today's errors) instead of at init. Type and Timeout checks stay at
  init.
- If `collectd.ubus` itself is missing: one warning, "rpcd object
  collectd.ubus not found: is collectd-mod-ubus's rpcd script installed
  and rpcd restarted?", then recovery as for any object.

Removed: src/utils/ubus_path/ (parser), the walk tree, lookup tables and
marks code, and their build glue.

## Packaging

- collectd-mod-ubus installs the script (mode 0644, rpcd ignores
  world-writable scripts) and depends on +rpcd +rpcd-mod-ucode
  +ucode-mod-ubus.
- Installing or upgrading restarts rpcd so the object appears (postinst,
  skipped when building an image). rpcd keeps LuCI's login sessions in
  memory, so this logs LuCI users out once (my call: accepted, as for
  other packages that add rpcd plugins; the README says so).
- The UCI handler and examples are unchanged.

## Tests

- ucode script: the path syntax and error tests of tests/unit_path.c,
  ported; walking, wildcards, lookups and marks against fixed replies.
- C: config, naming, duplicate detection from `check` results, call
  groups, one call in flight, recovery, with a fake `collectd.ubus`.
- Where: on the host, as today (user, 2026-12-02, "Please proceed" to
  the proposal): tools/host-deps.sh also fetches pinned, hash-checked
  ucode, uci and rpcd sources and builds them under build/host, so
  `make check` runs the ucode tests and the integration tests through a
  real rpcd without the VM.
- Integration and VM: as today, now through rpcd: the usteer emulator
  with names; rpcd restart mid-collection; rpcd object missing; a slow
  target (rpcd stays responsive); the CPU A/B against v0.1.0.

## Left to the builder

The exact request/reply field names beyond the above, cache limits, how
the C side stores `check` results, the Makefile hook for installing the
script, and message wording not quoted above.
