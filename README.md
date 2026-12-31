# collectd-mod-ubus

Graph any number your OpenWrt router knows, using configuration only.

OpenWrt's services answer questions on **ubus**, the router's internal
message bus. You can ask them yourself:

```sh
ubus call system info
```

```json
{ "uptime": 6689, "memory": { "total": 238059520, "free": 80130048 } }
```

This plugin lets **collectd** ask the same questions every few seconds and
record the numbers you pick, and collectd sends them wherever you already
send its data: InfluxDB, Prometheus or VictoriaMetrics, MQTT, RRD or CSV
files, and others. If `ubus call` shows a number, you can graph it; you write
no scripts or code.

Status: in development, to be proposed to `openwrt/packages` as
`collectd-mod-ubus`. Licence: MIT.

## Installing

Install `collectd` and `collectd-mod-ubus` **from the same build**: the
plugin must match the collectd it runs in. Other `collectd-mod-*` packages
from the official feed keep working alongside.

- **Snapshot firmware:** download both packages for your architecture
  (`apk --print-arch` on the router shows it) from the
  [releases page](../../releases), copy them to the router, then:

  ```sh
  apk add --allow-untrusted ./<arch>_collectd-5*.apk ./<arch>_collectd-mod-ubus-*.apk
  ```

- **Release firmware (for example 25.12):** build both packages with the
  SDK of your release; see [Building it yourself](#building-it-yourself).

## Quick start: ready-made examples

Pick an example, add it to your config and restart collectd. On the router:

```sh
# Once: OpenWrt's default setup reads /etc/collectd.conf instead of UCI.
uci delete collectd.globals.alt_config_file && uci commit collectd

# Add an example (here: memory and uptime), then restart.
wget -O - https://raw.githubusercontent.com/huydoan94/collectd-mod-ubus/main/examples/system-info.uci \
  >> /etc/config/collectd
/etc/init.d/collectd restart
```

| Example | Collects |
| --- | --- |
| [`system-info`](examples/system-info.uci) | free, available, buffered and shared memory; uptime |
| [`network-interface`](examples/network-interface.uci) | how long `wan` has been up |
| [`network-device`](examples/network-device.uci) | bytes and packets per second of `eth0` (edit the name for yours) |
| [`dnsmasq`](examples/dnsmasq.uci) | DNS queries and cache hits per second |
| [`usteer`](examples/usteer.uci) | signal and steering counters of every Wi-Fi client (needs usteer) |

You can add several; each also comes as a [`.conf`](examples/) file for
`/etc/collectd.conf`. collectd also needs an **output** to store the
values: for example its `network`, `csv` or `rrdtool` plugin, as you
already use for other collectd data. (LuCI's statistics pages only draw
plugins they know, so they do not show these series.)

Check with `logread -e 'ubus plugin'`: no errors means it is collecting.

## Writing your own query

A short version of the `system-info` example, written by hand:

```sh
uci set collectd.ubus=plugin
uci set collectd.ubus.enable=1
uci set collectd.system=ubus_query          # a query: one ubus call
uci set collectd.system.object=system
uci set collectd.system.method=info
uci add_list collectd.system.value='memory.free memory'
uci add_list collectd.system.value='uptime uptime'
uci commit collectd
/etc/init.d/collectd restart
```

Each `value` line says **where the number is** in the reply and **what
kind of number it is**:

| Value line | Takes | Kind |
| --- | --- | --- |
| `memory.free memory` | `free` inside `memory` | `memory` (an amount of memory) |
| `uptime uptime` | `uptime` | `uptime` (a duration) |

Your output gets series named `ubus-system/memory-free` and
`ubus-system/uptime`.

## Picking the numbers (paths)

Run the call yourself and follow the keys down to the number, joining them
with dots.

```sh
ubus call system info
# { "uptime": 6689, "memory": { "total": 238059520, "free": 80130048 } }
```

| You want | Path |
| --- | --- |
| uptime | `uptime` |
| free memory | `memory.free` |
| total memory | `memory.total` |

**Lists** are counted from 0: `clients.0.signal` is the `signal` of the
first entry of `clients`.

**Every entry at once:** write `*` for a key and the plugin takes all of
them, one graph each. For example, a reply like

```json
{ "radios": { "phy0": { "load": 23 }, "phy1": { "load": 41 } } }
```

with the path `radios.*.load` gives two series, one for `phy0` and one for
`phy1`. Radios or clients that appear later are picked up by themselves.

**Keys with dots in their name** go in brackets and quotes, as with
OpenWrt's `jsonfilter` tool. usteer, for example, groups its clients by
access point, and the access point names contain dots:

```sh
ubus call usteer connected_clients
# { "hostapd.phy1-ap0": { "aa:bb:cc:dd:ee:01": { "signal": -67 } } }
```

| You want | Path |
| --- | --- |
| signal of every client on every access point | `*.*.signal` |
| signal of every client on `hostapd.phy1-ap0` only | `["hostapd.phy1-ap0"].*.signal` |

`hostapd.phy1-ap0.*.signal` would not work: the plugin would look for a key
called `hostapd`.

Only numbers are collected (true/false count as 1/0); text and missing
fields are skipped. Tip: try a path with
`ubus call usteer connected_clients | jsonfilter -e '@[*][*].signal'` first.

## Kinds of numbers (types)

collectd needs to know what kind of number it gets. The common ones:

| Type | Use it for | Example |
| --- | --- | --- |
| `gauge` | a value at this moment | a signal level, a count of clients |
| `derive` | a counter that only goes up; collectd graphs how fast it grows | bytes or packets sent |
| `memory`, `uptime`, `percent`, `bytes`, `signal_power`, … | the same as gauge, with a clearer label | |

The full list is collectd's `types.db`; only types with a single value can
be used.

## How the series are named

Each number becomes a series named

```
<router>/ubus-<query>[-<what each * matched>]/<type>-<last key>
```

| Query | Path | Type | Series |
| --- | --- | --- | --- |
| `system` | `memory.free` | `memory` | `ubus-system/memory-free` |
| `radio` | `radios.*.load` | `percent` | `ubus-radio-phy0/percent-load` |
| `sta` | `*.*.signal` | `signal_power` | `ubus-sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01/signal_power-signal` |

Characters other than letters, digits, `.`, `_` and `-` become `_`, so a
MAC address `aa:bb:cc:dd:ee:01` becomes `aa_bb_cc_dd_ee_01`. You can choose
the last part yourself (the third field of a `value` line, or
`TypeInstance`) and the middle part (the fourth field, or
`PluginInstance`).

## Host names instead of MAC addresses

Series named after MAC addresses are hard to read. The plugin can swap a
MAC for the host name another ubus call knows. It takes two steps:

1. **A query that collects names.** LuCI's `getHostHints` lists every known
   host by MAC address. A **lookup** (`list lookup`) builds a table from
   MAC address to name; it is not graphed itself:

   ```
   config ubus_query 'names'
   	option object 'luci-rpc'
   	option method 'getHostHints'
   	option interval '60'
   	list lookup '*.name name'      # MAC -> name, a table called "name"
   ```

2. **A mark where the MAC is.** In the other query, put `{names.name}`
   right after the `*` that matches the MAC address: "replace what this `*`
   matched with its name from the table `name` of the query `names`":

   ```
   config ubus_query 'sta'
   	option object 'usteer'
   	option method 'connected_clients'
   	list value '*.*{names.name}.signal signal_power'
   ```

The series becomes `ubus-sta-hostapd.phy1-ap0-phone-1.lan/…` instead of
`…-aa_bb_cc_dd_ee_01/…`. Hosts without a name keep their MAC address, and a
renamed host moves to its new name within a minute. MAC addresses match in
upper or lower case. `getHostHints` needs LuCI installed (`luci-rpc`).

`getHostHints` is not on the plugin's read list, so allow it once with a
file of your own (see "Which calls are allowed"):

```sh
cat > /usr/share/acl.d/collectd-names.json <<'EOF'
{
	"user": "collectd",
	"access": {
		"luci-rpc": { "methods": [ "getHostHints" ] }
	}
}
EOF
echo /usr/share/acl.d/collectd-names.json >> /etc/sysupgrade.conf
/etc/init.d/collectd restart
```

Until then the log says the call is refused, and the series keep their MAC
addresses.

## Less typing: a common start

When all values of a query start the same way, write that start once with
`option path` (UCI) or a `Path` in the `<Query>` (collectd.conf); each
value then continues from there. These two are the same:

```
list value '*.*{names.name}.signal signal_power'
list value '*.*{names.name}.connected gauge connected_ms'
```

```
option path '*.*{names.name}'
list value 'signal signal_power'
list value 'connected gauge connected_ms'
```

The series names do not change.

## Which calls are allowed

The plugin calls only the methods on its read list,
`/usr/share/acl.d/collectd-mod-ubus.json`. It is a ubus ACL file for the
user `collectd`, which the package creates. It is a short starting list
of core services with numeric replies:

| Object | Methods |
| --- | --- |
| `system` | `info` |
| `network.device` | `status` |
| `network.interface.*` | `status` |
| `odhcp6c.*` | `get_statistics` |
| `dnsmasq`, `dnsmasq.*` | `metrics` |
| `hostapd.*` | `get_clients`, `get_status` |
| `iwinfo` | `assoclist`, `info` |
| `usteer` | `connected_clients`, `get_clients`, `local_info`, `remote_info` |

A query for any other method is skipped at start with "calling OBJECT
METHOD is refused". The file also lets programs running as `collectd`
make these calls.

To allow more, add a file of your own next to it; a package update
replaces the shipped one. Before you add a method, check that it only
reads: some change something or start a scan (`iwinfo scan`), and some
replies hold secrets (`network.wireless status` has the Wi-Fi keys).

```sh
cat > /usr/share/acl.d/collectd-local.json <<'EOF'
{
	"user": "collectd",
	"access": {
		"wireguard": { "methods": [ "status" ] },
		"hwinfo": { "methods": [ "temps" ] }
	}
}
EOF
echo /usr/share/acl.d/collectd-local.json >> /etc/sysupgrade.conf
/etc/init.d/collectd restart
```

The file must belong to root and be writable by root only, or it is
ignored with a warning. An object name may end in `*` to cover every
object starting with it (`"hostapd.*"`). The line for `sysupgrade.conf`
keeps the file over a firmware upgrade.

## Numbers no service offers yet

Any ubus object works, including one you publish yourself. A small rpcd
ucode script in `/usr/share/rpcd/ucode/` can read a file or a command and
answer with the numbers (for example CPU temperatures per thermal zone);
after `service rpcd reload` it is a ubus object like any other. Allow its
method as shown above, and a query collects it.

## If something goes wrong

The plugin is built to keep running quietly when the router is busy or a
service misbehaves, and to say so once in the log (`logread -e 'ubus plugin'`)
rather than every few seconds:

- **A service is not running** (its ubus object is missing): one warning,
  and one "recovered" line when it is back. Nothing else to do.
- **ubus restarts:** the plugin reconnects by itself.
- **A service answers slowly:** the plugin never asks again while it is
  still waiting, so a slow service is not flooded with requests. The values
  arrive when the answer does. After 60 s without an answer it asks again.
  A slow service holds up only its own queries; the others keep their
  interval.
- **A reply changes after an update:** numbers that are missing or no
  longer numbers are skipped; the others keep coming.
- **"calling OBJECT METHOD is refused":** the method is not on the read
  list; see "Which calls are allowed".
- **A mistake in the configuration:** an error in the log names the query
  and the problem (with the position in the path). That query is skipped;
  the others run.

One limit: if ubus itself stops responding at the exact moment the plugin
first connects or looks up a service, the ubus queries wait until it
responds. collectd and its other plugins keep running.

## Reference

### UCI (`/etc/config/collectd`)

```
config plugin 'ubus'
	option enable '1'
	option Timeout '2000'          # ms to wait per call, default 2000
	option Socket '/var/run/ubus/ubus.sock'   # default: the usual socket

config ubus_query 'eth0'          # the section name is the query name
	option enable '1'              # default 1
	option object 'network.device' # required
	option method 'status'         # required
	option args '{"name":"eth0"}'  # optional: arguments, as JSON
	option interval '30'           # seconds, default: collectd's interval
	option path 'statistics'       # optional: the common start
	list value 'rx_bytes derive'   # <path> <type> [<last part> [<middle part>]]
	list lookup '*.name name'      # <path> <table name>
```

`Timeout` must be shorter than the interval. In UCI a path cannot contain
spaces (use collectd.conf for keys with spaces).

### collectd.conf (`/etc/collectd.conf`)

```apache
LoadPlugin ubus
<Plugin ubus>
  Timeout 2000
  <Query "eth0">
    Object "network.device"
    Method "status"
    Args "{\"name\":\"eth0\"}"
    Interval 30
    Path "statistics"        # optional: the common start
    <Value>
      Path "rx_bytes"
      Type "derive"
      TypeInstance "rx_bytes"     # optional: the last part of the name
      # PluginInstance "lan"      # optional: replaces the query name
    </Value>
  </Query>
  <Query "names">
    Object "luci-rpc"
    Method "getHostHints"
    <Value name>                  # a lookup: only a Path, not graphed
      Path "*.name"
    </Value>
  </Query>
</Plugin>
```

### Path rules

- Keys are joined with dots; `*` takes every key or list entry at that
  level, and a path may hold several `*`.
- Brackets select one key or entry: `["key.with.dots"]` or
  `['key']`, `[0]`, `[*]`. Spaces just inside brackets are allowed.
- A path may start with `@` or `$` as in jsonfilter (`@.memory.free`); with
  a common start, only the common start may.
- jsonfilter's filters (`[@.x > 1]`) and lists of keys (`[a,b]`) are not
  supported: such a path is a configuration error.
- Quoted keys take jsonfilter's escapes (`\"`, `\\`, `\n`, `\x41`,
  `é`, …) and may be up to 127 bytes.
- `{` right after a `*` starts a mark `{query.table}`, split at its last
  dot; a mark anywhere else is an error, and a key that contains `{` goes
  in brackets (`["a{b"]`). A path can carry several marks, each on its own
  `*`.
- A lookup's path needs exactly one `*` (the key the names are looked up
  by) and no marks.
- Two values of one query that would always get the same series name are a
  configuration error.

### Calls

- Each query is one ubus call per interval. Queries with the same object,
  method, `args` and interval share one call, and each reads the reply in
  its own way; the log says so at start.
- A query never has more than one call waiting. A call that gets no answer
  within `Timeout` stays open, and the values are recorded when the answer
  comes; after 60 s without an answer it is given up and a new call is
  sent.
- The plugin looks each service up once and remembers it, so it sends at
  most one message per call and interval.
- One thread of the plugin sends every call when it is due and records
  each answer when it arrives; collectd's own read threads never wait on
  ubus.
- The plugin only reads: it calls a method only if an ACL file in
  `/usr/share/acl.d` grants it to the user `collectd` (see "Which calls
  are allowed"), and reads those files when collectd starts. ubus applies
  its ACLs to every user but root, and collectd runs as root, so the
  plugin checks them itself; should collectd run as its own user one day,
  ubus enforces the same files.

## Building it yourself

With the SDK of your OpenWrt release and a checkout of `openwrt/packages`
on the matching branch. `main` follows `openwrt/packages` master (collectd
5.13); for 25.12 (collectd 5.12), use the tag `v1.0.0`:

```sh
git clone -b openwrt-25.12 https://github.com/openwrt/packages.git
git clone -b v1.0.0 https://github.com/huydoan94/collectd-mod-ubus.git
sh collectd-mod-ubus/tools/gen-patch.sh --any-base \
  --author "Your Name <you@example.org>" packages
```

Then, in the SDK:

```sh
sed -i 's|^src-git packages .*|src-link packages /path/to/packages|' feeds.conf.default
./scripts/feeds update -a
./scripts/feeds install collectd
echo 'CONFIG_PACKAGE_collectd-mod-ubus=m' >> .config
make defconfig
make package/collectd/compile -j"$(nproc)"
```

The packages land in `bin/packages/<arch>/packages/`.

## Development

[`docs/agents/build-and-test.md`](docs/agents/build-and-test.md) explains
the tests: `make check` runs unit tests, a strict-warnings build, the style
check, short fuzzing runs, and integration tests against a real ubusd and
collectd on the host. `make fuzz` fuzzes longer; `make bench` times the
reply path for 300 Wi-Fi clients.

CI ([`.github/workflows/build.yml`](.github/workflows/build.yml)) builds
the packages with the newest OpenWrt snapshot SDK against the newest
`openwrt/packages`, and runs that repository's patch-refresh and `shfmt`
checks: four architectures on pushes that change what goes into the
packages; all of OpenWrt's (about 35) on a tag and a manual run. A tag `v*` publishes the packages of every
architecture on the [releases page](../../releases). Sending the plugin
upstream: [`docs/upstream.md`](docs/upstream.md).
