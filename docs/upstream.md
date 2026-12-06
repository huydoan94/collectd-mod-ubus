# Sending collectd-mod-ubus to openwrt/packages

The plugin goes upstream as one commit to `openwrt/packages`, changing
`utils/collectd`: a new subpackage `collectd-mod-ubus`, the plugin as
`patches/950-add-ubus-plugin.patch`, the UCI handler in `collectd.init` and
commented examples in `collectd.uci`. This repository stays the workshop;
the commit is generated from it.

## Before opening the pull request

1. CI (`.github/workflows/build.yml`) is green for `packages master` on
   every architecture: the change applies to the newest openwrt/packages,
   builds with the newest snapshot SDK, passes upstream's patch-refresh
   check, and the functions we add to `collectd.init` are `shfmt`-clean.
   Upstream's own CI runs `shfmt` on the whole file, which already fails on
   existing lines (indentation, a brace, a quote); if it flags the pull
   request, say in it that those lines predate the change, or offer the
   reformat as a separate commit. Each run keeps a preview of the commit
   (`upstream/0001-collectd-add-ubus-plugin.patch`, placeholder author).
2. `make check` passes here.
3. In a fork of openwrt/packages, on a new branch from the newest master:

   ```sh
   sh tools/gen-patch.sh --any-base --author "Your Name <you@example.org>" \
     --signoff /path/to/packages
   ```

   This writes the 950 patch and applies `openwrt/packages.patch`. If that
   fails, master changed `utils/collectd`: rebase `openwrt/packages.patch`
   and move `openwrt/BASE` to the new commit.
4. Bump `PKG_RELEASE` in `utils/collectd/Makefile` (upstream wants it bumped
   whenever a package changes; this repository never bumps it by itself).
5. Commit with your real name and `Signed-off-by` (`git commit -s`), the
   subject `collectd: add ubus plugin`, and a body wrapped at 75 columns,
   as openwrt/packages' CONTRIBUTING.md asks. Its "FormalityCheck" job
   checks this on the pull request.
6. Build once with an SDK of your own target and run it on a device (the CI
   builds, it does not run the plugin).

## Pull request text

To copy into the pull request (adapt the tested list to your own runs):

> **collectd: add ubus plugin**
>
> Adds collectd-mod-ubus, a read plugin that calls ubus methods and
> dispatches chosen numeric fields of the replies, so any ubus object can
> be collected by configuration alone (system info, network.device
> status, dnsmasq metrics, usteer clients, ...).
>
> - `patches/950-add-ubus-plugin.patch`: the collectd plugin (`src/ubus.c`,
>   MIT) and its build glue. OpenWrt-only, like iwinfo and dhcpleases.
> - `files/usr/share/rpcd/ucode/collectd-ubus` and
>   `files/usr/share/ucode/collectd/ubus.uc`: an rpcd ucode script
>   publishing `collectd.ubus`, which calls the objects (deferred, so rpcd
>   never waits), applies the paths and lookups, and returns numbers, one
>   request per interval for all its calls; the C side keeps config,
>   scheduling and dispatch. Only local root (collectd) may call it, and
>   it refuses methods that change the system (set, reboot, exec, ...).
> - `Makefile`: new collectd-mod-ubus (libubus, libubox, libblobmsg-json,
>   rpcd, rpcd-mod-ucode, ucode-mod-ubus, ucode-mod-uloop, ucode-mod-log); an
>   install hook in BuildPlugin for the two ucode files; postinst reloads
>   rpcd (sessions kept).
> - `collectd.init`: `ubus_query` UCI sections become `<Query>` blocks;
>   `collectd.uci`: commented examples.
>
> Paths use jsonfilter's syntax without filters or unions (`@.a.b`,
> `["key.with.dots"]`, `[0]`, `[*]`); `*` takes every key and names each
> series by the keys it matched. A query can name keys with strings
> from another call, for example MAC addresses with host names from
> `luci-rpc getHostHints`: `option path '*.*{names.name}'`. Queries asking
> the same call share it; a slow object gets at most one call running.
>
> ```
> config plugin 'ubus'
>         option enable '1'
>
> config ubus_query 'system'
>         option object 'system'
>         option method 'info'
>         list value 'memory.free memory'
>         list value 'uptime uptime'
> ```
>
> Tested:
> - snapshot SDK builds for x86_64, aarch64_cortex-a53, mips_24kc and
>   arm_cortex-a9_vfpv3-d16 (CI); patch refresh clean;
> - host: C unit tests under ASan/UBSan (including randomised replies),
>   ucode tests of the rpcd script and module, and integration tests with
>   ubusd, rpcd and collectd (ubusd or rpcd restart, objects missing or
>   slow, replies changing shape, bad config);
> - x86/64 snapshot VM: UCI configuration with emulated usteer and host
>   hints; objects gone or slow, rpcd restart, reloads, 300-client
>   replies; exceptions injected into the rpcd script (rpcd keeps running,
>   one syslog line each).
> <!-- Add your own device runs here, e.g. "Tested on <device>, OpenWrt <version>". -->
