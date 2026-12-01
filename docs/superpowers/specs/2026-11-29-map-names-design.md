# Map: names instead of keys (MAC → host name)

Status: chosen by the user (2026-11-29): "replace A FIELD that is mac
address with name lookup from other ubus query"; config syntax theirs
(`<Value name>` lookup, `Map "names"`); the reference was then made
explicit, `Map "names.name"` always (user, 2026-12-01: "Make it consistent.
No assumption").

## Why

Series of per-client queries are named by MAC address
(`usteer-sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01`). The user wants host
names in that place, taken from another ubus call such as
`luci-rpc getHostHints` (`{"AA:BB:CC:DD:EE:01": {"name": "…"}}`).

## Behaviour

- `<Value NAME>` with only a `Path` (which needs a `*`) is a lookup: never
  dispatched; each reply of its query replaces its table, key matched by
  the `*` (joined with `-` for several) → the string at the path. Non-string
  and empty leaves are skipped. A failed call keeps the table.
- `Map "query.lookup"` on a value (whose path needs a `*`): the key its
  last `*` matched is replaced by the table's name for it, compared ignoring
  case; no name → the key stays. Always both parts, split at the last dot;
  lookup names may not contain a dot. A reference without a dot is a config
  error; one to a missing query or lookup is an error at init. Either way
  that query is ignored.
- Names are cleaned like every instance (`[A-Za-z0-9._-]`, else `_`).
- Accepted consequences (user's choice over an info series joined in
  Grafana): series name changes when a host's name changes; until the first
  lookup reply the MAC is used; two clients with the same name share a
  series name.
- UCI: `list lookup '<path> <name>'`, `option map '<query>'` (applies to
  every value of that query).

## Approaches considered

- Info series (`1` with the name as type_instance) joined in Grafana: keeps
  series stable across renames, but needs a join in every panel. Not chosen.
- `<Map>` block and a separate lookup query type: same result, more syntax.
  The user's `<Value name>` form chosen.

## Tests

Unit: table build (names, missing, empty, non-string; failed call keeps,
new reply replaces), replacement of the last key with one and two `*`,
case, cleaning, resolution of `query` and `query.NAME`. Integration: fake
names and usteer objects, renamed host picked up, config errors. VM:
emulated `luci-rpc getHostHints` and usteer, configured by UCI.
