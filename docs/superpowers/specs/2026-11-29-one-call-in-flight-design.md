# One call in flight per query: design

Status: behaviour specified by the user (2026-11-29): "if ubus take 10
second to reply but our interval is 1s, then just drop new call and wait
for the old call to finish and send it as newest. Don't hammer ubus".

## Problem

Each read called `ubus_invoke()`, which gives up after `Timeout`. Giving up
is local: the request was delivered and stays queued at the service. A
service slower than the interval (a 10 s reply, a 1 s interval) got a new
request every interval while the old ones were still waiting, so its
backlog grew, and the replies that did arrive were thrown away.

## Behaviour

- A query has at most one call in flight.
- A read waits up to `Timeout` for the reply, as before (reads stay short
  and other queries keep their schedule).
- If the reply has not come by then, the call is **not abandoned**. Reads
  of that query send nothing while it is in flight.
- When the reply arrives, its values are dispatched then, stamped with that
  time, so they are the newest values. Replies are picked up at the start of
  every read of any query, so at most one interval late.
- The next read after the reply sends the next call.
- A call with no reply for 60 s is given up (the reply was lost, for
  example the service died mid-call without ubusd answering for it); then a
  new call is sent. So a service that never answers gets one message a
  minute.
- Logging: one warning when a query is still waiting
  (`still waiting for the reply to the call made 3 s ago; not calling
  again`), one info line when a call answers within `Timeout` again.
- ubusd connection lost: every call in flight is dropped (libubus also
  fails them), then the plugin reconnects as before.

## Approaches

- **Asynchronous call kept across reads (chosen).** `ubus_invoke_async()`
  plus `ubus_complete_request_async()`; the plugin polls the ubus socket
  itself, up to `Timeout`, and at the start of each read without waiting.
  Exactly the requested behaviour.
- Back off after timeouts (skip 1, 2, 4… intervals). Fewer requests, but
  still sends while one is queued and still throws replies away.
- Synchronous call with a timeout as long as the slowest reply. Blocks the
  read thread for 10 s and delays every other ubus query behind the lock.

## Implementation notes

- `ubus_query_t` holds its `struct ubus_request`, whether it is in flight,
  since when, and the status of the last completed call. The request stays
  on libubus's list only while in flight; it is aborted
  (`ubus_abort_request()`) before reuse, before a reconnect and at shutdown,
  so the list never holds a stale entry.
- "Not found" on a cached object id still looks the object up again and
  retries once in the same read.
- Unchanged: `Timeout` must be shorter than the interval; the lock is held
  while waiting.

## Tests

- Integration: a method taking 3 s with a 1 s interval and 300 ms
  `Timeout`: the object receives about one call per 3 s, not one per
  second; its values are dispatched; another query on the same plugin keeps
  its 1 s schedule; one warning. The frozen-ubusd case expects the "still
  waiting" warning and resumes after ubusd continues.
- VM: the usteer emulator slowed to answer in 5 s with a 1 s interval,
  calls counted with `ubus monitor`.
