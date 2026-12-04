# Build and test

- `make check`: docs-size test, UCI helper test (`tests/test_init.sh`),
  style check, C unit tests (`make unit`: each plugin function, configs through collectd's own parser, and the
  read flow against a host ubusd started under `unshare -r` and
  `build/fake_object`), ucode tests (`make ucode-test`: `tests/ucode/` with
  the host ucode; `test_rpcd.uc` runs the rpcd script with
  `tests/ucode/stub/ubus.uc` and a test clock), strict build,
  integration tests (host ubusd, rpcd with `ucode/rpcd/collectd-ubus`,
  fake objects, collectd).
- `tools/host-deps.sh`: fetches the pinned sources (hash-checked tarballs,
  git commits as OpenWrt builds them: libubox, ubus, uci, ucode, rpcd) and
  builds them into `build/host`; collectd is configured in
  `build/collectd-5.12.0`. The host rpcd loads ucode scripts from
  `build/host/share/rpcd/ucode` (compiled in); tests install the script and
  module there. Unix socket paths must stay short (about 108 bytes).
- Autotools, quilt and clang-format come from the OpenWrt SDK, used in
  place: `OPENWRT_SDK`, default `../openwrt-sdk/x86-sdk-snapshot` next to
  this repository. Its `feeds.conf` links the base feed and
  `build/openwrt-packages`; its `dl/` holds symlinks to source tarballs.
- Strict local compile of `src/ubus.c`:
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
