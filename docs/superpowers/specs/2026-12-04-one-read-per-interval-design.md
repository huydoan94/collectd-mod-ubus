# One read per interval

Date: 2026-12-04. Builds on `2026-12-02-rpcd-delegate-design.md`.

## Why

The plugin sent one `read` of `collectd.ubus` per call: a names lookup and
a usteer query at one interval made two requests, each with its own wait,
and a value could be named with the lookup table of the previous interval.
The A/B of 2026-12-04 (VM, 300 clients) also showed rpcd spending about
124 ms a second in `apply()`, walking the same root `Path` once per value.

## What

- C: calls are grouped by interval into reads (`ubus_read_t`): one read
  callback and one request per interval:
  `{ calls: [ { object, method, args, paths } ], lookups, wait }`.
  Path indexes count across the calls. The reply adds
  `calls: [ [ status, late ] ]` in request order; each call logs its
  failure once and its recovery, as before. A whole-request failure
  (connection, rpcd missing, rpcd not answering) applies to every call.
  Configuration is unchanged.
- rpcd script: per call (object, method, args) one state: running, the
  reads waiting for it, a reply none waited for. A read starts or joins
  each of its calls and is answered when all are done, or by a uloop timer
  at `wait - min(100, wait / 4)` with those that are (the others:
  `UBUS_STATUS_TIMEOUT`, their reply kept for the next read). Two reads
  (two intervals) can wait for one call. Lookup paths of all calls are
  applied before any value, so names are from the same interval.
  `ubus.defer()` looks the object up synchronously and runs replies that
  arrive meanwhile: a read is answered only once all its calls are started.
- `apply()`: lookups first; value paths grouped by root `Path`, the root
  walked once and its `*` keys named once per match; a path with no `*`
  below the root is followed directly. Output and its order unchanged.
- Package: `+ucode-mod-uloop` (the timer).

## Not done

- Reads of different intervals still share the plugin's one ubus context
  and lock.
