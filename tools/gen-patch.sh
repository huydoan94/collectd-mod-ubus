#!/bin/sh
# gen-patch.sh: writes the change for openwrt/packages into a checkout.
#
# Usage: sh tools/gen-patch.sh --author "Name <email>" [--signoff]
#        [--any-base] CHECKOUT
#
# CHECKOUT must be a clean openwrt/packages working tree at the commit in
# openwrt/BASE (with --any-base: at any commit, such as the newest master,
# as long as openwrt/packages.patch still applies). The script writes
# utils/collectd/patches/960-add-ubus-plugin.patch (git-am header, the
# collectd build glue and the plugin sources, in the form quilt refresh writes) and applies openwrt/packages.patch
# (Makefile, init handler, UCI examples, plugin JSON) and copies the ACL file
# openwrt/acl.d/collectd-mod-ubus.json to files/usr/share/acl.d/. It commits
# nothing.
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

out=$checkout/utils/collectd/patches/960-add-ubus-plugin.patch
# The plugin's own files, in the order quilt lists them (sorted by path).
plugin_files="src/ubus.c src/utils/ubus_path/ubus_path.c src/utils/ubus_path/ubus_path.h"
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
# The read list: the ubus methods the plugin may call, as a ubusd ACL file.
mkdir -p "$checkout/utils/collectd/files/usr/share/acl.d"
cp "$repo/openwrt/acl.d/collectd-mod-ubus.json" "$checkout/utils/collectd/files/usr/share/acl.d/"
echo "gen-patch: wrote ${out#"$checkout"/}, applied openwrt/packages.patch and copied the ACL file"
