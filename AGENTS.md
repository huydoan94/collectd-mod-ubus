# Agent guide: collectd-mod-ubus

This guide extends the user's general rules in `~/ai-working-definitions/`
(read its `README.md` and the session-start files it lists). This file and the
files it names take precedence over those; the user's explicit instructions
take precedence over both.

## What this is

A collectd read plugin for OpenWrt (`ubus.so`, package `collectd-mod-ubus`)
that calls ubus methods and dispatches chosen numeric fields. It is released
as a patch to `openwrt/packages` `utils/collectd`; this repository is the
public workshop. Design: `docs/superpowers/specs/2026-11-27-collectd-mod-ubus-design.md`.

## Before you …, read …

| Before you … | Read |
| --- | --- |
| change code or tests | `docs/agents/architecture.md`, `~/ai-working-definitions/engineering-principles.md` |
| build, test or touch the SDK | `docs/agents/build-and-test.md`, `~/ai-working-definitions/test-systems.md` |
| resume work | `HANDOFF.md` (local only), `docs/agents/status.md` |
| delegate or review | `COLLABORATION.md` |

## Rules that always hold

- **Public repository.** No hostnames, addresses, router names or models,
  accounts, local paths or machine details in any tracked file or commit
  message. Those live only in `HANDOFF.md`, which is never committed.
- **No tool trailers.** Never add `Co-Authored-By` or any AI attribution to a
  commit. The upstream commit carries only the user's own `Signed-off-by`;
  the user opens and handles the `openwrt/packages` PR.
- **Version control.** Work on the checked-out branch only; never push, fetch
  or touch remotes; never rewrite history.
- **Downloads and builds.** Ask before any new download, SDK change or
  installation; confirm each build target. Everything fetched or built lives
  under `build/`. Never install system-wide. Use the OpenWrt SDK in place
  (`OPENWRT_SDK`, default `../openwrt-sdk/x86-sdk-snapshot`); never copy it
  or other large trees into `build/` (user, 2026-11-27). Link source
  tarballs into its `dl/` instead of copying, and record what you add to it
  in `HANDOFF.md`.
- **Out of bounds.** Windows mounts (`/mnt/c`, `/mnt/d`) and the Windows host
  unless the user says exactly what to do; production routers. Only the test
  VM named in `HANDOFF.md` may be used, and only after recording its state.
- **Versions.** Never bump `PKG_RELEASE` or any version unless asked.
- **Style.** C follows collectd's `.clang-format` (platform style wins);
  `src/ubus.c` also compiles clean with the strict warnings in
  `docs/agents/build-and-test.md`; ucode follows OpenWrt's style (tabs,
  `'use strict'`). Run `make check`
  before every commit and read its output.
- **Licence.** MIT, SPDX header in every source file.
