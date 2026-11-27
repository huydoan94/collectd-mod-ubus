# collectd-mod-ubus — design

Status: draft for approval, 2026-11-27.

## Intent

A collectd read plugin for OpenWrt that calls ubus methods and hands selected
numeric fields to collectd. Collectd's own output plugins (network, csv,
rrdtool, write_http, mqtt, …) then send the values wherever the user points
them. The plugin itself never transmits anything.

It is a community project, not tied to one deployment. People adapt it to a
new ubus object or field by **configuration only**, without writing code and,
through UCI, without hand-editing collectd's config syntax. usteer on a Wi-Fi
router is the first real test case, not the target.

## Goals

- Read any ubus object/method that returns numbers, on collectd's read
  interval, and dispatch chosen fields with a chosen collectd type.
- Configure it from UCI (`/etc/config/collectd`) as well as from native
  `collectd.conf` blocks; the UCI shape is the one a later LuCI page will edit.
- Ship ready-made, disabled examples people can copy or switch on.
- Survive ubusd restarts and objects that come and go, without log floods.
- Be accepted into `openwrt/packages` (`utils/collectd`), the place users
  install it from (`collectd-mod-ubus`).

## Non-goals (v1)

- Sending data anywhere (collectd's output plugins do that).
- A LuCI page: a second, later PR to `openwrt/luci`.
- Multi-data-source types (one `<Value>` filling several data sources).
- Automatic "dispatch every number in the reply" mode.
- Upstreaming to collectd itself.
- A separate OpenWrt feed from this repository.

## Anti-goals

- A config that only works for its author: names, paths and behaviour must
  make sense for any ubus object.
- Unbounded series: nothing is dispatched that the config did not ask for.
- Log floods when an object is missing or ubusd is down.
- A read that can block collectd forever.
- Private data in the public repository (hosts, addresses, router names).

## Constraints (verified 2026-11-27 unless marked)

Sources: `openwrt/packages` master, collectd tag `collectd-5.12.0`,
`openwrt/ubus`, `openwrt/libubox` and `openwrt/luci` master.

- OpenWrt ships OpenWrt-only collectd plugins (iwinfo, dhcpleases,
  ipstatistics) as one quilt patch each in `utils/collectd/patches/`,
  touching `configure.ac`, `Makefile.am`, `src/collectd.conf.in`,
  `src/collectd.conf.pod`, `README` and adding `src/<name>.c`.
- A plugin's library comes in through its `BuildPlugin` line only; iwinfo
  uses `+PACKAGE_collectd-mod-iwinfo:libiwinfo`, no `PKG_BUILD_DEPENDS`.
  ubus needs `libubus`, `libubox` and `libblobmsg-json`; `ubusd` itself
  depends on `libblobmsg-json` (`openwrt/openwrt` `package/system/ubus`), so
  it is present on every system the plugin can run on.
- `collectd.init` builds `collectd.conf` from UCI. A plugin is processed only
  if `/usr/lib/collectd/<name>.so` **and**
  `/usr/share/collectd/plugin/<name>.json` exist. Plugins with repeated blocks
  get a hand-written `process_<name>` function in the `case` of
  `process_plugins` (exec, curl, network, iptables, write_http, mqtt), reading
  their own section types (for example `network_server`).
- The stock `/etc/config/collectd` sets `alt_config_file "/etc/collectd.conf"`,
  so UCI generation is opt-in: users remove that option to use UCI. Examples
  for other plugins sit as commented sections in `files/collectd.uci`.
- The default `Include` directory is `/tmp/collectd.d` (RAM); files there do
  not survive a reboot.
- LuCI Statistics generates its own collectd config (`stat-genconfig`); plugins
  with repeated blocks have their own function there, keyed on UCI section
  types such as `collectd_curl_page`.
- OpenWrt's `ReadThreads` default is 2, so two queries can run at once.
- libubus can complete a request synchronously without uloop; with no uloop,
  the default connection-lost handler does nothing, so the plugin must notice
  failure itself.
- Licences: collectd daemon MIT; plugins MIT or GPL individually; libubus
  LGPL-2.1; libubox ISC. All compatible with an MIT plugin.
- Contribution rules of `openwrt/packages`: LLM use disclosed in the PR; no
  `Co-authored-by` or tool trailers; only the author's `Signed-off-by`; the
  author opens the PR and handles review; tests stated truthfully.

## Approaches considered

| Approach | Trade-off | Decision |
| --- | --- | --- |
| **A. Config lists the fields** (`<Query>` with `<Value>` path → type) | Controlled, stable series; follows the iwinfo precedent; each new field needs a config line | **Chosen** |
| B. Dispatch every number automatically | No config, but unbounded series, names change as replies grow, everything becomes `gauge` | Rejected; possible later option on top of A |
| C. `exec` plugin running `ubus call … \| jsonfilter` | No C, but several processes per interval and not an upstream contribution | Rejected |

| Distribution | Trade-off | Decision |
| --- | --- | --- |
| **1. Upstream to `openwrt/packages`**, this repo as public workshop | Same build as collectd, so ABI always matches; changes ship at OpenWrt's pace | **Chosen** |
| 2. This repo as an OpenWrt feed | Must rebuild or exactly track collectd; breaks on every collectd bump | Rejected |
| 3. Both | Double upkeep from day one | Rejected |

| Config for non-LuCI users | Trade-off | Decision |
| --- | --- | --- |
| **1. UCI handler in `collectd.init` in v1** | Bigger PR (init handler + JSON + examples); config survives reboots and LuCI later edits the same sections | **Chosen** |
| 2. Native blocks only | Smaller PR, but users must hand-write collectd syntax via `alt_config_file` | Rejected |

Licence: **MIT** (chosen, user agreed), SPDX header in `ubus.c`.

## Design

### Data flow

```
ubusd ──ubus_invoke (sync, bounded timeout)──▶ ubus.c read callback
      ──walk reply per <Value>──▶ plugin_dispatch_values() ──▶ collectd core
      ──▶ any output plugin (network, csv, rrdtool, mqtt, …)
```

One shared `ubus_context`, guarded by one mutex. Each `<Query>` registers its
own read callback (so each can have its own `Interval`).

### Native config (`collectd.conf`)

```apache
LoadPlugin ubus
<Plugin ubus>
  # Socket "/var/run/ubus/ubus.sock"   # optional; default: libubus default
  # Timeout 2000                        # ms per call, default 2000

  <Query "system">
    Object "system"
    Method "info"
    # Interval 30                       # optional, per query
    # Args "{\"key\":\"value\"}"        # optional JSON object
    <Value>
      Path "memory.free"
      Type "memory"
      # TypeInstance "free"            # default: last literal path segment
    </Value>
    <Value>
      Path "uptime"
      Type "uptime"
    </Value>
  </Query>

  <Query "usteer">
    Object "usteer"
    Method "local_info"
    <Value>
      Path "*.load"
      Type "percent"
    </Value>
  </Query>
</Plugin>
```

### UCI config (`/etc/config/collectd`)

```
config plugin 'ubus'
	option enable '1'
	option Timeout '2000'

config ubus_query 'system'
	option enable '1'
	option object 'system'
	option method 'info'
	# option interval '30'
	# option args '{"key":"value"}'
	list value 'memory.free memory'
	list value 'uptime uptime'
```

`value` entries are `<path> <type> [<type_instance> [<plugin_instance>]]`,
space-separated. `process_ubus` in `collectd.init` turns each enabled
`ubus_query` section into a `<Query>` block; the plugin never reads UCI
itself. `files/usr/share/collectd/plugin/ubus.json` holds `{}` so
`process_plugins` accepts the plugin (as `network.json` does).

### Paths and naming

- `Path` is a dot-separated key path into the reply. Array elements are
  addressed by index (`clients.0.signal`).
- At most one segment may be `*`; it matches every key of a table or every
  index of an array at that level.
- `plugin` = `ubus`.
- `plugin_instance` = `PluginInstance` if set, else the query name; with a
  wildcard, `-<matched key>` is appended.
- `type_instance` = `TypeInstance` if set, else the last literal path segment,
  or empty when that segment equals the type name (`uptime` → `uptime`, not
  `uptime-uptime`).
- Instance strings: characters outside `[A-Za-z0-9._-]` become `_`
  (so a MAC `aa:bb:…` becomes `aa_bb_…`), cut to collectd's name limit.
- Config load rejects two `<Value>`s in one query that would always produce
  the same identifier.

### Values

- `Type` must exist in `types.db` and have exactly one data source; checked at
  init, failing that query with a clear error.
- Numeric leaves only: INT8 (including BOOL, as 0/1), INT16, INT32, INT64,
  DOUBLE. A string, table or array at a leaf, or a missing path, is skipped
  with a `DEBUG` message.
- Conversion follows the data source type: GAUGE → double; DERIVE → int64;
  COUNTER/ABSOLUTE → uint64, skipping negatives. DOUBLE into an integer type
  is truncated if finite, else skipped.

### Connection and failure handling

- `init`: try `ubus_connect(Socket)`; on failure log a WARNING and continue
  (ubusd may come later).
- Each read: lock; connect if there is no context; `ubus_lookup_id`; then
  `ubus_invoke` with `Timeout`; unlock.
- On a connection failure: `ubus_reconnect` once and retry once, then give up
  until the next interval. ⚠️ Which status codes a dead socket actually returns
  is verified by restarting ubusd in a test, not assumed.
- Per query, log a WARNING when it changes state (OK → not found / timeout /
  failed) and an INFO when it recovers; nothing on repeated identical failures.
  Use collectd's existing complaint helper if it fits (⚠️ check
  `utils_complain` in 5.12.0) rather than a new one.
- Every wait is bounded: one call is bounded by `Timeout`; the lock is held
  only for the call. `Timeout` must be below the query's interval (checked at
  config load).
- `shutdown`: free the context and all config.

### Call arguments

- Optional per query: `Args '{"device":"phy0-ap0"}'` (UCI: `option args`), a
  JSON object. Without it the call sends an empty message.
- Parsed once at config load with `blobmsg_add_json_from_string()` into the
  query's own `blob_buf`, reused on every read. Invalid JSON, or JSON that is
  not an object, is a config error for that query.
- Needed by many objects, for example `iwinfo info {"device":"phy0-ap0"}` and
  `network.device status {"name":"eth0"}`.

### Code shape

- One file, `src/ubus.c`, as with other OpenWrt-only plugins, following
  collectd's own `.clang-format` (platform style wins over the generic C
  style). Built locally with strict warnings as an extra check.
- Inside it, the pure parts (path parsing, reply walking, naming, conversion)
  are separate from the ubus/collectd side effects so host tests can drive
  them with synthetic blobmsg replies.

## Repository layout (builder's starting point)

```
src/ubus.c                      the plugin (copied into collectd's tree)
collectd/                       collectd-tree changes besides ubus.c
                                (configure.ac, Makefile.am, conf.in, pod, README)
openwrt/                        utils/collectd changes (Makefile, collectd.init,
                                collectd.uci examples, plugin/ubus.json) and the
                                pinned openwrt/packages base commit
examples/                       ready-made configs, UCI and native
tests/                          host unit tests and the host integration test
tools/                          patch generator, quiet build/test wrappers
docs/                           user guide; agent docs per the user's layout
```

`tools/` generates `utils/collectd/patches/950-add-ubus-plugin.patch` (git-am
header with `Date:`, no tool trailers) and the `utils/collectd` diff from
these files; the author applies them in their own fork to open the PR.

## Examples shipped (all disabled)

- `system info`: memory free/shared/buffered/available, load, uptime.
- `usteer local_info`: per-radio load and channel data (paths to be confirmed
  against a real reply before writing them).
- `dnsmasq metrics` (⚠️ check presence and field names on current OpenWrt).
- `network.interface.<name> status`: uptime.
- `network.device status {"name":"<dev>"}`: per-device counters, showing
  `Args` (⚠️ confirm field names on current OpenWrt).

## Verification

In increasing realism; every build target is confirmed with the user before
building, and every download is approved first.

1. Host unit tests: path parsing, wildcard over tables and arrays, naming and
   sanitising, type conversion, duplicate detection; one deliberate mutant to
   prove the key tests fail.
2. Host integration: real `ubusd`, a small test object serving fixed replies,
   real collectd with the csv plugin, built from pinned sources in `build/`.
   Covers ubusd restart, object missing then appearing, timeout, bad config.
3. OpenWrt SDK builds (targets to confirm), no warnings in `ubus.c`.
4. x86/64 in QEMU: package install, UCI → config generation, values arrive.
5. A wired-only router and a Wi-Fi router with usteer: values reach a real
   collector; CPU and RAM compared with and without the plugin.

## Left to the builder

- Exact function split inside `ubus.c`, test framework (plain C asserts are
  enough), wrapper scripts.
- Exact complaint/log wording.
- How `tools/` stores and regenerates the `utils/collectd` diff.

## Release and contribution

- `PKG_RELEASE` bump and the PR itself happen only when the user asks; the
  user signs off, discloses LLM use and opens the PR.
- No `Co-authored-by` or tool trailers in commits meant for upstream.
