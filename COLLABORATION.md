# Collaboration notes

Project-specific additions to `~/ai-working-definitions/collaboration.md`.

- **Risky areas** (get one bounded review when changed): the connection,
  locking and reconnect code in `src/ubus.c`; `collectd.init` changes in
  `openwrt/packages.patch`; the build glue in `collectd/build-glue.patch`.
- **Helpers:** `tools/run-bg.sh` / `tools/wait-for.sh` for long jobs,
  `tools/host-test.sh` for unit and integration tests, `tools/style-check.sh`
  for formatting.
- **Paths:** generated output and downloads under `build/`; the OpenWrt SDK
  is used in place (`OPENWRT_SDK`), never copied.
