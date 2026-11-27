# Status

Plan `docs/superpowers/plans/2026-11-27-collectd-mod-ubus.md`: tasks 0–8
done; task 9 (real routers) and the `openwrt/packages` PR are the
maintainer's.

- Verified: host unit and integration tests (`make check`); x86/64
  snapshot SDK build with no warnings in `ubus.c`, quilt refresh a no-op;
  one end-to-end run on an x86/64 snapshot VM (UCI config generation,
  values, Args, wildcard, recovery after a ubusd restart).
- Not verified: other targets (arm, mips), real Wi-Fi/usteer, CPU and
  memory cost.
- Known limit: `ubus_lookup_id()` and connecting have no timeout in libubus.
- Deferred minors: queries share one lock, so slow queries can make others
  wait several timeouts; a change of failure kind is not logged again until
  recovery; reconnects are not logged.
