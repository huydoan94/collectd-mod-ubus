# collectd-mod-ubus

A collectd plugin for OpenWrt that reads numbers from ubus, the system bus
that OpenWrt services answer on (`ubus call system info`,
`ubus call network.device status`, …). You pick objects, methods and fields
in configuration; collectd then sends the values wherever its output plugins
point: `network`, `csv`, `rrdtool`, `mqtt`, `write_http` and others.

No code is needed to read a new object: if `ubus call` shows a number, the
plugin can collect it.

Status: in development, to be proposed to `openwrt/packages` as
`collectd-mod-ubus`. Licence: MIT.

## Quick start (UCI)

1. Install `collectd` and `collectd-mod-ubus` from the same build.
2. OpenWrt's default `/etc/config/collectd` uses the hand-written
   `/etc/collectd.conf` instead of UCI. Switch to UCI:

   ```sh
   uci delete collectd.globals.alt_config_file
   uci commit collectd
   ```

3. Add a query, for example memory and uptime (from
   [`examples/system-info.uci`](examples/system-info.uci)):

   ```sh
   uci set collectd.ubus=plugin
   uci set collectd.ubus.enable=1
   uci set collectd.system=ubus_query
   uci set collectd.system.object=system
   uci set collectd.system.method=info
   uci add_list collectd.system.value='memory.free memory'
   uci add_list collectd.system.value='uptime uptime'
   uci commit collectd
   /etc/init.d/collectd restart
   ```

   Enable an output plugin as well (for example `network` or `csv`), or
   collectd collects the values but writes them nowhere.

## Finding paths

Run the call by hand and read the path off the reply:

```sh
ubus call system info
# { "uptime": 6689, "memory": { "total": 238059520, "free": 80130048, ... } }
```

- `uptime` is the path to the top-level `uptime`.
- `memory.free` is the path to `free` inside `memory`.
- `clients.0.signal` reads `signal` of the first element of an array
  `clients`.
- A key may be `*`: `radios.*.load` reads `load` of every entry of
  `radios`, and each entry becomes its own series (`radio-phy0`,
  `radio-phy1`, …). Several `*` are allowed; the matched keys are joined
  with `-` in path order (`*.*.signal` on usteer gives
  `usteer-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01`).
- A key that contains a dot (or a `[`) goes in brackets and quotes, as
  with `jsonfilter`. usteer keys its clients by access point:

  ```sh
  ubus call usteer connected_clients
  # { "hostapd.phy1-ap0": { "aa:bb:cc:dd:ee:01": { "signal": -67, ... } } }
  ```

  `["hostapd.phy1-ap0"].*.signal` reads every client's signal on that
  access point; `hostapd.phy1-ap0.*.signal` would look for a key `hostapd`.
  `*.*.signal` reads every client of every access point.

A path that works with `jsonfilter -e` works here too, as long as it only
selects keys, indexes and `*`: `@["hostapd.phy1-ap0"][*].signal`,
`@.memory.free` and `clients[0].signal` are all accepted. jsonfilter's
filters (`[@.x > 1]`) and unions (`[a,b]`) are not: such a path is an error,
logged with what is wrong and where, and that query is ignored. Quoted keys
take jsonfilter's escapes (`\"`, `\\`, `\n`, `\x41`, `\u00e9`, …) and up to
127 bytes. In UCI a path cannot contain spaces. A `{` after a `*` starts a
mark (see [Names instead of MAC addresses](#names-instead-of-mac-addresses-marks));
a key containing `{` goes in brackets (`["a{b"]`).

Only numbers are collected (booleans as 0 or 1). Strings, tables, missing
fields and values that do not fit the type are skipped.

## UCI reference (`/etc/config/collectd`)

```
config plugin 'ubus'
	option enable '1'
	option Timeout '2000'        # ms per call, default 2000
	option Socket '/var/run/ubus/ubus.sock'   # default: the libubus default

config ubus_query 'system'      # the section name is the query name
	option enable '1'            # default 1
	option object 'system'       # required
	option method 'info'         # required
	option args '{"name":"eth0"}'  # optional JSON object sent with the call
	option interval '30'         # seconds, default: collectd's interval
	option path 'memory'         # optional: the start of every path below
	list value 'free memory'     # = memory.free
	list value 'available memory'
```

Each `value` is `<path> <type> [<type_instance> [<plugin_instance>]]`:

| Part | Meaning |
| --- | --- |
| path | where the number is, as above |
| type | a type from collectd's `types.db` with one value: `gauge`, `derive` (counters, turned into rates), `memory`, `uptime`, `percent`, `bytes`, `signal_power`, … |
| type_instance | default: the last key of the path that is not `*`, or empty when that key equals the type |
| plugin_instance | default: the query name; for each `*` in the path, `-<matched key>` is appended |

`list lookup '<path> <name>'` adds a lookup (see below). With `option path`,
every `value` and `lookup` path continues it.

## collectd.conf reference

The same settings in collectd's own syntax, for `/etc/collectd.conf`:

```apache
LoadPlugin ubus
<Plugin ubus>
  Timeout 2000
  <Query "eth0">
    Object "network.device"
    Method "status"
    Args "{\"name\":\"eth0\"}"
    Interval 30
    Path "statistics"            # optional: the start of every value's path
    <Value>
      Path "rx_bytes"            # = statistics.rx_bytes
      Type "derive"
      TypeInstance "rx_bytes"
      # PluginInstance "lan"
    </Value>
  </Query>
</Plugin>
```

## Names

Values are dispatched as
`<host>/ubus-<plugin_instance>/<type>-<type_instance>`, for example
`router/ubus-system/memory-free`. Characters other than letters, digits,
`.`, `_` and `-` in instances become `_` (a MAC address `aa:bb:…` becomes
`aa_bb_…`). Two values of one query that would always get the same name are
a configuration error.

### A common start for every path (query `Path`)

A `Path` directly inside `<Query>` is the start of every value path in that
query. Each value's `Path` continues it, after a dot, or directly when it
starts with `[`; a value without `Path` is the query's path itself. The
names are those the whole path gives, so moving a common start into the
query changes no series name. Only the query's `Path` may start with `@` or
`$`.

### Names instead of MAC addresses (marks)

A key a `*` matched can be replaced by a name another ubus call gives for
it. A lookup is a `<Value NAME>` with only a `Path`, which needs exactly
one `*`: it is not dispatched; each reply of its query refills a table from
the key its `*` matched to the string found there. A mark `{QUERY.NAME}`
right after a `*` in a value's path replaces the key that `*` matched with
the name from that table; keys without a name stay as they are. Keys are
compared ignoring case.

The mark always names both the query and the lookup; it is split at its
last dot, so lookup names cannot contain a dot. A path can carry several
marks, each on its own `*` (`*{aps.band}.*{names.name}.signal`). A query can
hold several lookups from the same reply (`<Value name>` with `Path
"*.name"`, `<Value ip>` with `Path "*.ipaddrs[0]"`). A mark naming a query
or lookup that does not exist, or placed after anything but `*`, is an
error, and that query is ignored.

```apache
<Query "names">
  Object "luci-rpc"
  Method "getHostHints"
  Interval 60
  <Value name>
    Path "*.name"
  </Value>
</Query>
<Query "usteer-sta">
  Object "usteer"
  Method "connected_clients"
  Path "*.*{names.name}"
  <Value>
    Path "signal"
    Type "signal_power"
  </Value>
</Query>
```

gives `usteer-sta-hostapd.phy1-ap0-phone-1.lan` instead of
`usteer-sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01`. In UCI: `list lookup
'*.name name'` on the lookup query, and the mark inside the paths of the
other (`option path '*.*{names.name}'`). The name is cleaned like any
instance (`Living Room TV` becomes `Living_Room_TV`). Until the first
lookup reply, and for keys without a name, the key stays; when a name
changes, the series name changes with it.

The mark may be on any `*`, not only the last: `*.*{names.name}.measurements[*].rssi`
names usteer's link measurements by client (`…-phone-1.lan-0`).

### Shared calls

Queries with the same `Object`, `Method`, `Args` and interval share one
call: the method is called once per interval, and each of them reads the
reply with its own paths and names. Two queries on `usteer
connected_clients` (client values and link measurements, say) cost one
call, and keep their own series names. The log says so at start (`queries
"usteer-sta", "usteer-lm" share one call of usteer connected_clients`);
while a shared call fails or is slow, one warning names all its queries.

## Examples

Ready-made configurations, as UCI (`.uci`) and as `collectd.conf` blocks
(`.conf`), in [`examples/`](examples/):

| Example | Reads |
| --- | --- |
| `system-info` | free, available, buffered and shared memory; uptime |
| `network-interface` | how long `wan` has been up |
| `network-device` | byte and packet rates of one device (uses `args`) |
| `dnsmasq` | DNS query and cache rates |
| `usteer` | signal and steering counters of every client of every access point (`*.*`) |

## Behaviour when things go wrong

- **ubusd down or restarted:** the plugin reconnects on the next read. It
  logs one warning when a query starts failing and one info line when it
  recovers, not one per interval.
- **Object missing** (for example a service not running): same, one warning
  and one recovery line. When the service comes back, under a new object id,
  the plugin finds it on the next read.
- **Reply changes shape** (after an update, or a service misbehaving):
  fields that are missing or not numbers are skipped; nothing is logged per
  interval. Tested with wrong types, empty, 300-level deep and 500-entry
  wide replies.
- **Slow method or ubusd not answering:** a query never has more than one
  call in flight. A read waits up to `Timeout`; if the reply has not come,
  the call stays open and the following reads send nothing until it
  answers. Its values are dispatched when it does, as the newest values.
  So a method that takes 10 s with a 1 s interval gets one call per reply,
  not ten. One warning (`still waiting for the reply …`), one recovery line
  when a call answers within `Timeout` again. A call with no reply for 60 s
  is given up and a new one sent.
- **Few messages:** the plugin looks each object up once and keeps its id,
  so it sends one message per query and interval at most.
- **Invalid query** (unknown type, bad path, bad `args`, missing field,
  `Timeout` not shorter than the interval): an error names the query and the
  problem; that query is ignored and the others run.
- **Limit:** looking up an object and connecting have no timeout in
  libubus. They happen at the first read, after a reconnect and when an
  object went away; if ubusd stops answering at exactly that moment, the
  ubus queries wait until it answers again. collectd and its other plugins
  keep running.

## Development

See [`docs/agents/build-and-test.md`](docs/agents/build-and-test.md):
`make check` runs the unit tests, a strict-warnings build, the style check
and an integration test against a real `ubusd` and collectd on the host.
