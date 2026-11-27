# Architecture

- `src/ubus.c` is the whole plugin. It is copied into collectd's source tree
  (`src/ubus.c`) by `tools/gen-patch.sh`.
- Pure parts (path parsing, reply walking, naming, number conversion) are
  separate functions with no ubus or collectd side effects, so
  `tests/unit.c` can `#include "../src/ubus.c"` and drive them with
  synthetic blobmsg replies.
- Side effects: one shared `ubus_context` guarded by one mutex; one collectd
  read callback per `<Query>`; dispatch from inside the synchronous
  `ubus_invoke` reply callback.
- `collectd/build-glue.patch`: autotools, conf and pod changes in collectd's
  tree. `openwrt/packages.patch`: `utils/collectd` Makefile, init handler
  (`process_ubus`), UCI examples, `ubus.json`.
