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
- Back to all-C (2026-12-14), with one ubus thread, reused lookup tables and names made once per
  key: host `make check` (unit, fuzzing, 19 integration cases) only; not
  yet built in the SDK or run on a VM or router. Real-hardware results
  above are for 0.1/0.2 builds.
- Read list (2026-12-29, after the upstream review asked for a defined
  list instead of the exclusions): ubusd ACL files for the user
  `collectd`; host `make check` (unit, 20 integration cases); x86/64
  snapshot and 25.12 SDK builds; one run on the x86/64 25.12 VM (package
  installs the file and the user, an unlisted call refused until an
  admin's file grants it, a file others can write ignored, and ubusd
  itself holding a process of user `collectd` to the list). Not yet on a
  router. Cut from 35 objects to 9 on 2026-12-30 at the maintainer's
  request; the VM run was with the long list.
- Cost: on the host, the reply path for 300 Wi-Fi clients with a lookup
  and three values each takes about 0.2 ms per reply (`make bench`; about
  0.36 ms before the per-reply work was cut). 0.2.4 measured on a filogic
  router: rpcd 1.8 ms and collectd 21 ms of CPU per second.
- Not verified: other targets (mips).
- Failure handling (host, `make check`): reply changing shape, object
  flapping, ubusd killed mid-call, ubusd frozen; a randomized reply test
  under ASan. Object ids are cached, so a frozen ubusd costs a timeout.
  One call in flight per call group: a method slower than the interval
  gets one call per reply (host: 3-5 calls in 16 s to a 3 s method at 1 s
  interval). Slow objects hold up only themselves (host: three objects
  taking 5 s with Timeout 900 left a 1 s query at most 1.5 s apart; v0.1.0
  had gaps of 4.7 s).
- Known limit: `ubus_lookup_id()` and connecting have no timeout in libubus;
  they run only at start, after a reconnect or "Not found", and ubusd
  answers lookups itself. A ubusd frozen during one stops the plugin's
  thread (not collectd) until it resumes.
- Deferred minors: a change of failure kind is not logged again until
  recovery; reconnects are not logged.
