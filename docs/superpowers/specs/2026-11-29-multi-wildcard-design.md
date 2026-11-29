# Several `*` in one path: design

Status: chosen by the user (2026-11-29, "Please do option 2"), naming as
proposed in that conversation.

## Why

usteer's `connected_clients` nests clients under access points:

```json
{ "hostapd.phy1-ap0": { "aa:bb:cc:dd:ee:01": { "signal": -67 } } }
```

With one `*` per path, every access point needs its own query
(`["hostapd.phy1-ap0"].*.signal`), and an access point added later is
missed until someone adds a query. `*.*.signal` was rejected with
`more than one "*"`.

## Decision

- A path may contain any number of `*` (dot form `*` or `[*]`).
- Each value matched under several `*` is named by appending every matched
  key, in path order, to the plugin instance:
  `<plugin_instance or query>-<key1>-<key2>…`, for example
  `usteer-sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01`. Sanitizing is unchanged
  (characters outside `[A-Za-z0-9._-]` become `_`); the whole plugin
  instance is cut at collectd's 127-character limit as before.
- One `*` behaves exactly as today.

## Approaches

- **Append all matched keys (chosen).** Unique as long as the keys are, one
  query covers access points added later.
- Name by the last matched key only (`usteer-sta-aa_bb…`): shorter, but a
  client seen under two access points at once (mid-roam) gives two values
  with one name.
- Keep one `*` and require one query per access point: no code, but the
  configuration has to follow the access points.

## Consequences

- Two values of one query are a configuration error when they would always
  get the same name. The check compares names built with one placeholder
  key per `*`, so `*.a` and `*.*.a` (different numbers of keys) are not
  flagged, as their names differ in practice except when a key itself
  contains `-`.
- The parser drops the `more than one "*"` error; `ubus_path_t` counts the
  `*` steps instead of recording the position of the only one.

## Tests

Unit: paths with two and three `*` parse; walks over tables and arrays
yield every combination with keys joined in order; names and the
duplicate check. Integration: a usteer-shaped reply read with `*.*`.
VM .2: the emulated usteer read with `*.*.signal` by UCI.
