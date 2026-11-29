# Build and test

- `make check`: docs-size test, style check, unit tests, integration tests.
- `tools/host-deps.sh`: fetches the pinned sources (hash-checked) and builds
  them into `build/host`; collectd is configured in `build/collectd-5.12.0`.
- Autotools, quilt and clang-format come from the OpenWrt SDK, used in
  place: `OPENWRT_SDK`, default `../openwrt-sdk/x86-sdk-snapshot` next to
  this repository. Its `feeds.conf` links the base feed and
  `build/openwrt-packages`; its `dl/` holds symlinks to source tarballs.
- Strict local compile of `src/ubus.c` and `src/utils/ubus_path/ubus_path.c`:
  `-Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror`.
- Unit tests and the host collectd build use
  `-fsanitize=address,undefined`; any report fails the run.
- Long jobs: `sh tools/run-bg.sh LOG CMD…`, then `sh tools/wait-for.sh LOG`.
