# Status

Plan `docs/superpowers/plans/2026-11-27-collectd-mod-ubus.md`: tasks 0–8
done; task 9 (real routers) and the `openwrt/packages` PR are the
maintainer's.

- Verified: host unit and integration tests (`make check`); x86/64
  snapshot SDK build with no warnings in `ubus.c`, quilt refresh a no-op;
  one end-to-end run on an x86/64 snapshot VM (UCI config generation,
  values, Args, wildcard, recovery after a ubusd restart).
- Bracket paths (jsonfilter subset, 2026-11-29): host unit and integration
  tests; x86/64 SDK build, quilt refresh a no-op; on the x86/64 VM, UCI
  queries with bracket paths read an emulated usteer `connected_clients`
  that returns a reply captured on a real router. Several `*` per path
  (keys joined with `-`) added the same day.
- Names from another call (2026-11-29 as `Map`; 2026-12-01 replaced by
  marks `*{query.lookup}` in the path, with a query `Path` and shared
  calls): unit and integration tests (shared calls counted with `ubus
  monitor`); on the x86/64 VM by UCI with emulated usteer and getHostHints.
- Real hardware: an aarch64 filogic 25.12 router collects
  `network.device status` with a `*` path, and a second one collects
  usteer `connected_clients` with `*.*` paths (signal, BTM capability and
  status of every client on both radios), sent to a metrics store.
- Not verified: other targets (mips), CPU and memory cost.
- Failure handling (host, `make check`): reply changing shape, object
  flapping, ubusd killed mid-call, ubusd frozen; a randomized reply test
  under ASan. Object ids are cached, so a frozen ubusd costs a timeout.
  One call running per object, method and args, kept by rpcd: a method
  slower than the interval gets one call per reply (host: 3-5 calls in 16 s
  to a 3 s method at 1 s interval).
- Known limit: `ubus_lookup_id()` and connecting have no timeout in libubus;
  they now run only at the first read, after a reconnect or "Not found".
- Deferred minors: reads of different intervals share one lock, so one can
  wait for another's Timeout (calls of one interval are one read, answered
  by rpcd at the deadline with what is done); a change of failure kind is
  not logged again until recovery; reconnects are not logged.
