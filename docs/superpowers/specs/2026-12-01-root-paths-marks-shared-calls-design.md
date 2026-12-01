# Root paths, name marks and shared calls: design

Status: approaches chosen by the user (2026-12-01): marks in the path
("B seem more promising. We just match jsonfilter to a point that help user
to match … We can modify to match our need too"), a root path per query ("I
don't want to repeatly type identical path on every value"), and queries
with the same call sharing it ("That's good enough without config
nightmare"). The config must stay as agreed and calls must drop.

## Why

- `Map "query.lookup"` replaces the key of the **last** `*`. Which key gets
  renamed is a hidden rule: the config does not show it, and a path whose
  MAC is not the last `*` (usteer's `*.*.measurements[*].rssi`) cannot be
  mapped at all.
- Every `<Value>` of a query repeats the same start of its path
  (`*.*.` ten times for usteer clients), and `Map` repeats on each value.
- Two queries on the same method (usteer `connected_clients` for client
  values and for measurements) call it twice per interval for one reply.

## Goals

- The path itself says which key is renamed and with which lookup.
- A query states the common start of its paths once.
- Queries asking the same call cost one ubus call per interval.
- Series names do not change for paths without marks.

## Non-goals and anti-goals

- No jsonfilter compatibility beyond what exists: a marked path is ours and
  `jsonfilter -e` will reject it. That is accepted.
- No guessing: nothing is renamed unless a mark says so (anti-goal: a
  default target for renaming).
- No new grouping blocks in the config (anti-goal: "config nightmare").
- Calls with different intervals are not merged (that would call faster
  than configured or serve stale data).

## Approaches

Which `*` to rename (user picked B):

- A. Position in `Map` (`Map "names.name" 2`). Explicit, path stays
  jsonfilter, but needs counting.
- **B. A mark in the path, `*{names.name}` (chosen).** Visible where the
  key is; costs jsonfilter compatibility of marked paths.
- C. `MapAt "*.*"`, a path prefix. No counting, but the path is written
  twice and the two can drift.

Repeated path starts: **a `Path` directly in `<Query>` as the root**, value
paths below it (chosen; one keyword at two levels). A separate `Root`
keyword was the alternative.

Calls on the same method: **automatic sharing** (chosen) against one query
holding several root/value groups (deeper config, user-chosen grouping).

## Syntax

### Marks

```
step  = "." ( label | "*" [ mark ] ) | bracket [ mark ]
mark  = "{" query "." lookup "}"
```

- A mark follows a `*` or `[*]` directly: `*.*{names.name}.signal`,
  `[*]{names.name}`. It names a lookup `<Value lookup>` of query `query`;
  the reference is split at its last dot (lookup names contain no dot).
- Several marks per path are allowed, each with its own lookup. A mark may
  name a lookup of its own query; the table is the one from the previous
  reply when the lookup comes later in the config (my call: no ordering
  rule to remember).
- `{` now ends a dot-form label, like `.` and `[`. A mark after a step
  that is not a wildcard (`signal{names.name}`, `["x"]{names.name}`) is an
  error, never a key. A key containing `{` is written in brackets,
  `["a{b"]`. (Correction to what was said in the conversation, where `{`
  kept its old meaning outside marks: making it end labels everywhere turns
  a misplaced mark into an error instead of a silent key that never
  matches. Paths with a literal `{` are not known to exist in ubus
  replies.)
- Errors at startup, with offsets: missing `}`, empty mark, no dot or an
  empty part, mark on a non-wildcard step; at init: no query with that
  name, or no lookup with that name in it.

### Root path

```
<Query "usteer-sta">
  Object "usteer"
  Method "connected_clients"
  Path "*.*{names.name}"
  <Value>
    Path "signal"
    Type "signal_power"
    TypeInstance "signal"
  </Value>
</Query>
```

- The full path of a value is root + "." + leaf, or root + leaf when the
  leaf starts with `[`. Without a root, value paths are full paths, as
  today.
- With a root, every value of the query is under it, lookups included.
- `@`/`$` may start the root only; a leaf starting with `@.`, `@[`, `$.`
  or `$[` is an error. Marks may be in the root or the leaf.
- A `<Value>` without `Path` under a root is the root itself (my call: lets
  a root that ends at a number be used without an empty leaf).
- Default type instance: the last step of the full path that is not `*`,
  as today. Series names for a full path without marks are unchanged.

### Removed

- `Map` in `<Value>`; UCI `option map`. Reason: the mark is the one place
  that says where a name goes. Only the user's router uses `Map` today
  (not yet released); they get the complete new file.

### Lookups

- `<Value NAME>` with `Path` only, as today. The lookup path needs
  **exactly one** `*` (was: at least one): its key is what marks look up,
  and a joined key of several `*` never equals one matched key. A lookup
  path may not hold marks.

## Renaming

- The walk keeps the key each `*` matched. At a leaf, each matched key
  whose step has a mark is replaced by the name its lookup holds for it
  (compared ignoring case, as now); a key without a name stays. The keys are
  then joined with "-" as today. This replaces the "ends with the last key"
  check of `Map`, since keys are no longer cut out of a joined string.

## Shared calls

- At init, queries with the same `Object`, `Method`, `Args` (byte-equal
  message) and interval (after the global default is applied) form a call
  group. Lookup queries take part like any other.
- One read callback per group; one ubus call per interval; the reply is
  walked by every query of the group in config order, each with its own
  root, values and names.
- Everything per call moves from the query to the group: object id cache,
  the request in flight and "one call in flight" (a slow call blocks the
  whole group; its late reply goes to all), the complaint state and its
  messages, which name the group's queries.
- Info at startup for each group of two or more: `queries "usteer-sta",
  "usteer-lm" share one call of usteer connected_clients`.
- A single query is a group of one; behaviour unchanged.

## UCI

- `option path '<root>'` on `ubus_query` writes the query's `Path`.
- `list value '<leaf> <type> [<type_instance> [<plugin_instance>]]'` and
  `list lookup '<leaf> <name>'` take paths below the root (full paths
  without a root). Marks ride inside them; no spaces in UCI paths, as now.
- `option map` is removed. A section that still has it is skipped with an
  error naming the new form, so an old config never silently loses its
  names (my call, consistent with "no assumption").

## Structure

- `src/utils/ubus_path/`: marks (a `map` string per step), `{` ending
  labels, a way to parse root and leaf into one step list with error
  offsets that name which of the two is wrong.
- `src/ubus.c`: root `Path` in `<Query>`, per-step resolved lookups,
  per-`*` keys in the walk, call groups (`ubus_call_t` or similar) holding
  the call state now in `ubus_query_t`.
- Packaging: `collectd.init` (`option path`, `option map` refused),
  POD text in the build-glue patch, README, examples.

## Tests

- Unit: mark syntax and every error with its offset; `{` ending labels;
  root + leaf joining (dot, bracket, prefix rules); per-`*` renaming with
  two marks, unknown keys kept, case-insensitive; lookup with not exactly
  one `*` rejected; group formation (same/different Args, interval,
  method).
- Integration: marked root renames; a `{` mark on a fixed key rejected; two
  queries on one call: `ubus monitor` counts one call per interval and both
  dispatch; a slow shared call blocks both and the late reply feeds both.
- VM .2: the user's config rewritten to the new form (root paths, marks,
  usteer-sta and usteer-lm kept apart and sharing), emulated usteer and
  hosthints, calls counted with `ubus monitor`. Then filogic rebuild and the
  complete new `01-ubus.conf` for the user.

## Left to the builder

Names of types and functions, how steps store marks, error wording beyond
what is quoted above, and where the group list lives.
