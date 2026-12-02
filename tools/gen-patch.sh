#!/bin/sh
# gen-patch.sh: writes the change for openwrt/packages into a checkout.
#
# Usage: sh tools/gen-patch.sh --author "Name <email>" [--signoff]
#        [--any-base] CHECKOUT
#
# CHECKOUT must be a clean openwrt/packages working tree at the commit in
# openwrt/BASE (with --any-base: at any commit, such as the newest master,
# as long as openwrt/packages.patch still applies). The script writes
# utils/collectd/patches/950-add-ubus-plugin.patch (git-am header, the
# collectd build glue and the plugin sources, in the form quilt refresh writes), applies openwrt/packages.patch
# (Makefile, init handler, UCI examples, plugin JSON) and copies the rpcd
# script and ucode module from ucode/ into utils/collectd/files/usr/share/.
# It commits nothing.
# --signoff adds "Signed-off-by" with the author: only the author passes it.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
author=
signoff=0
any_base=0
while [ "$#" -gt 1 ]; do
	case $1 in
	--author) author=$2; shift 2 ;;
	--signoff) signoff=1; shift ;;
	--any-base) any_base=1; shift ;;
	*) break ;;
	esac
done
[ "$#" -eq 1 ] && [ -n "$author" ] || {
	echo 'usage: gen-patch.sh --author "Name <email>" [--signoff] [--any-base] CHECKOUT' >&2
	exit 2
}
checkout=$1
base=$(cat "$repo/openwrt/BASE")

[ "$any_base" = 1 ] || [ "$(git -C "$checkout" rev-parse HEAD)" = "$base" ] || {
	echo "gen-patch: $checkout is not at $base (openwrt/BASE)" >&2
	exit 1
}
[ -z "$(git -C "$checkout" status --porcelain)" ] || {
	echo "gen-patch: $checkout has local changes" >&2
	exit 1
}
git -C "$checkout" apply --check "$repo/openwrt/packages.patch"

out=$checkout/utils/collectd/patches/950-add-ubus-plugin.patch
# The plugin's own files, in the order quilt lists them (sorted by path).
plugin_files="src/ubus.c"
{
	printf 'From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001\n'
	printf 'From: %s\n' "$author"
	printf 'Date: %s\n' "$(LC_ALL=C date -u -R)"
	printf 'Subject: [PATCH] add ubus plugin\n'
	printf '\n'
	printf 'Calls methods of objects on OpenWrt'"'"'s ubus and dispatches numeric\n'
	printf 'fields of their replies. It needs libubus and is OpenWrt-only, like\n'
	printf 'the iwinfo and dhcpleases plugins, so it is not sent upstream.\n'
	[ "$signoff" = 0 ] || printf '\nSigned-off-by: %s\n' "$author"
	printf -- '---\n'
	cat "$repo/collectd/build-glue.patch"
	for f in $plugin_files; do
		printf -- '--- /dev/null\n'
		printf '+++ b/%s\n' "$f"
		printf '@@ -0,0 +1,%s @@\n' "$(wc -l <"$repo/$f")"
		sed 's/^/+/' "$repo/$f"
	done
} >"$out"

git -C "$checkout" apply "$repo/openwrt/packages.patch"

# The rpcd script and its ucode module, installed by collectd-mod-ubus.
files=$checkout/utils/collectd/files/usr/share
mkdir -p "$files/rpcd/ucode" "$files/ucode/collectd"
cp "$repo/ucode/rpcd/collectd-ubus" "$files/rpcd/ucode/collectd-ubus"
cp "$repo/ucode/collectd/ubus.uc" "$files/ucode/collectd/ubus.uc"
echo "gen-patch: wrote ${out#"$checkout"/}, applied openwrt/packages.patch, copied the ucode files"
