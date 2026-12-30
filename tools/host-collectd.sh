#!/bin/sh
# host-collectd.sh: builds collectd with the ubus plugin for the host.
# The tree is collectd 5.13.4 plus OpenWrt's patches (as the package applies
# them), collectd/build-glue.patch and the plugin sources; autotools come from the
# OpenWrt SDK in OPENWRT_SDK (default: ../openwrt-sdk/x86-sdk-snapshot next to
# this repository), used in place. The plugin is built to read its ACL files
# from build/acl.d. Later runs only rebuild ubus.la, unless the glue or
# the OpenWrt patches changed. Full output: build/host-collectd.log.
# Usage: sh tools/host-collectd.sh
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
build=$repo/build
tree=$build/collectd-ubus
host=$build/host
log=$build/host-collectd.log
checkout=$build/openwrt-packages
base=$(cat "$repo/openwrt/BASE")
sanitize="-g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined"
: >"$log"

run() {
	if [ "${VERBOSE:-0}" = 1 ]; then "$@" 2>&1 | tee -a "$log"; else "$@" >>"$log" 2>&1; fi || {
		printf 'host-collectd: FAILED: %s; last lines of %s:\n' "$*" "$log"
		tail -n 30 "$log"
		exit 1
	}
}

git -C "$checkout" cat-file -e "$base" 2>/dev/null || {
	echo "host-collectd: $checkout does not have openwrt/BASE ($base)"
	exit 1
}
# OpenWrt's own patches as tracked at BASE; a 960 patch written into the
# checkout by tools/gen-patch.sh must not be applied twice.
owrt_patches() {
	git -C "$checkout" ls-tree --name-only "$base" utils/collectd/patches/ | sort
}
[ -f "$build/dl/collectd-5.13.4.tar.bz2" ] || { echo "host-collectd: run tools/host-deps.sh first"; exit 1; }
# The SDK's autotools find their data through STAGING_DIR_HOST, as in
# OpenWrt's include/autotools.mk.
sdk=${OPENWRT_SDK:-$repo/../openwrt-sdk/x86-sdk-snapshot}
sdk_host=$sdk/staging_dir/host
[ -x "$sdk_host/bin/autoreconf" ] || { echo "host-collectd: no SDK host tools in $sdk_host (set OPENWRT_SDK)"; exit 1; }
export STAGING_DIR_HOST="$sdk_host" PATH="$sdk_host/bin:$PATH"
export AUTOM4TE="$sdk_host/bin/autom4te" AUTOCONF="$sdk_host/bin/autoconf"
export AUTOMAKE="$sdk_host/bin/automake" ACLOCAL="$sdk_host/bin/aclocal"
export AUTOHEADER="$sdk_host/bin/autoheader" M4="$sdk_host/bin/m4"
export LIBTOOLIZE="$sdk_host/bin/libtoolize --install" AUTOPOINT=true GTKDOCIZE=true

stamp=$({ cat "$repo/collectd/build-glue.patch"; echo "$base"; owrt_patches; } | sha256sum | cut -c1-16)
if [ "$(cat "$tree/.glue-stamp" 2>/dev/null)" != "$stamp" ]; then
	echo "host-collectd: preparing tree (OpenWrt patches + build glue)"
	rm -rf "$tree" "$build/collectd-ubus.tmp"
	mkdir -p "$build/collectd-ubus.tmp"
	run tar -C "$build/collectd-ubus.tmp" -xjf "$build/dl/collectd-5.13.4.tar.bz2"
	mv "$build/collectd-ubus.tmp/collectd-5.13.4" "$tree"
	rmdir "$build/collectd-ubus.tmp"
	for p in $(owrt_patches); do
		git -C "$checkout" show "$base:$p" >"$build/owrt.patch"
		run patch -d "$tree" -p1 -s --no-backup-if-mismatch -i "$build/owrt.patch"
	done
	rm -f "$build/owrt.patch"
	run patch -d "$tree" -p1 -s --no-backup-if-mismatch -i "$repo/collectd/build-glue.patch"
	echo "host-collectd: autoreconf and configure"
	(cd "$tree" && run autoreconf -v -f -i -B "$sdk_host/share/aclocal")
	(cd "$tree" && run ./configure --disable-all-plugins --enable-ubus --enable-csv \
		--enable-logfile CPPFLAGS="-I$host/include" CFLAGS="$sanitize" \
		LDFLAGS="-fsanitize=address,undefined -L$host/lib -Wl,-rpath,$host/lib")
	grep -q '^    ubus  . . . . . . . . yes' "$log" || {
		echo "host-collectd: FAILED: configure did not enable ubus"
		grep -E 'libubus|ubus  \.' "$log"
		exit 1
	}
	echo "$stamp" >"$tree/.glue-stamp"
fi

# The plugin's sources; copied only when changed so make rebuilds only them.
for f in src/ubus.c src/utils/ubus_path/ubus_path.c src/utils/ubus_path/ubus_path.h; do
	mkdir -p "$tree/$(dirname "$f")"
	cmp -s "$repo/$f" "$tree/$f" || cp "$repo/$f" "$tree/$f"
done
echo "host-collectd: make"
# The host plugin reads its ACL files from build/acl.d, which
# tests/integration.sh fills; make does not track flags, so a plugin built
# for another directory is built again.
acl_flag="-DUBUS_ACL_DIR=\\\"$build/acl.d\\\""
[ "$(cat "$tree/.acl-flag" 2>/dev/null)" = "$acl_flag" ] || {
	rm -f "$tree/src/ubus.lo" "$tree/ubus.la"
	echo "$acl_flag" >"$tree/.acl-flag"
}
run make -C "$tree" -j"$(nproc)" CPPFLAGS="-I$host/include $acl_flag" collectd ubus.la csv.la logfile.la
echo "host-collectd: done ($tree)"
