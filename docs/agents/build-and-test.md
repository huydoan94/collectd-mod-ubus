# Build and test

- `make check`: docs-size test, UCI helper test (`tests/test_init.sh`),
  style check, unit tests (`tests/unit.c`, `tests/unit_path.c`, under
  ASan/UBSan, with a randomized reply test comparing the shared walk with
  single walks), strict build, 5 s of each libFuzzer target, integration
  tests (host ubusd, `build/fake_object`, collectd; 20 cases, among them a
  slow object not holding up a fast query, shutdown with a call in
  flight, and the read list; the host plugin is built with
  `UBUS_ACL_DIR` set to `build/acl.d`, which the tests fill).
- `make fuzz` (`FUZZ_SECONDS`, default 60): `tests/fuzz_path.c` (the path
  parser) and `tests/fuzz_reply.c` (any bytes as reply data, read by
  queries with a lookup, marks, several `*`, indexes and a query Path),
  built with clang `-fsanitize=fuzzer,address,undefined`; corpora and any
  crashing input in `build/fuzz/`.
- `make bench`: `tests/bench.c` times the reply path (300 Wi-Fi clients,
  a host-name lookup, three values each) at -O2 without sanitizers, with
  allocations counted; the host is noisy, so compare builds in alternating
  rounds.
- `tools/host-deps.sh`: fetches the pinned sources (hash-checked) and builds
  them into `build/host`; collectd is configured in `build/collectd-5.13.4`.
  Unix socket paths must stay short (about 108 bytes).
- Autotools, quilt and clang-format come from the OpenWrt SDK, used in
  place: `OPENWRT_SDK`, default `../openwrt-sdk/x86-sdk-snapshot` next to
  this repository. Its `feeds.conf` links the base feed and
  `build/openwrt-packages`; its `dl/` holds symlinks to source tarballs.
- Strict local compile of `src/ubus.c` and `src/utils/ubus_path/ubus_path.c`:
  `-Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Werror`.
- Unit tests and the host collectd build use
  `-fsanitize=address,undefined`; any report fails the run.
- Long jobs: `sh tools/run-bg.sh LOG CMD…`, then `sh tools/wait-for.sh LOG`.
- CI: `.github/workflows/build.yml` applies the change with
  `tools/gen-patch.sh` to openwrt/packages master (`--any-base`) and to
  `openwrt/BASE`, and builds in the newest snapshot SDK images (pushes
  and pull requests touching src/, collectd/, openwrt/, the two build
  scripts or the workflow: x86_64, aarch64_cortex-a53, mips_24kc,
  arm_cortex-a9_vfpv3-d16; tags and manual runs: every architecture from
  OpenWrt's `dump-target-info.pl`; a tag `v*` then publishes a release)
  with only
  collectd and collectd-mod-ubus selected (`tools/ci-sdk-build.sh`;
  selecting every module builds perl, protobuf, … for most of an hour),
  plus upstream's refresh check and shfmt on the functions we add to
  `collectd.init` (upstream's file is not shfmt-clean as a whole). The
  SDK archive is cached between runs (keyed by its checksum), and a
  download slower than 500 KB/s for 20 s is stopped and resumed, up to
  40 times. It does not run `make check`. Upstream steps:
  `docs/upstream.md`.
