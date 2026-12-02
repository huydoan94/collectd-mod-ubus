#!/bin/sh
# host-deps.sh: fetches the pinned sources and builds them for the host.
# Output: build/host/{bin,include,lib,sbin,share} (json-c, libubox,
# libblobmsg_json, libubus, ubusd, uci, ucode with its ubus, uloop and fs
# modules, rpcd with its ucode plugin) and a configured, built collectd in
# build/collectd-5.12.0. Commits are those OpenWrt builds.
# Full output goes to build/host-deps.log; VERBOSE=1 shows it.
# Usage: sh tools/host-deps.sh    (a second run does nothing already done)
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
build=$repo/build
prefix=$build/host
dl=$build/dl
log=$build/host-deps.log
mkdir -p "$prefix" "$dl"
: >"$log"

collectd_version=5.12.0
collectd_sha256=5bae043042c19c31f77eb8464e56a01a5454e0b39fa07cf7ad0f1bfc9c3a09d6
collectd_url=https://github.com/collectd/collectd/releases/download/collectd-$collectd_version/collectd-$collectd_version.tar.bz2
jsonc_version=0.19
jsonc_sha256=704927172443309a8efeb162060bb215548e1286e5568514007dd2cc35a0a164
jsonc_url=https://github.com/json-c/json-c/releases/download/json-c-$jsonc_version-20260627/json-c-$jsonc_version-nodoc.tar.gz
libubox_commit=184418767364cacbab01525b533a8717d5e117e1
libubox_url=https://git.openwrt.org/project/libubox.git
ubus_commit=db20eff5535fe3126c05dc0edc029caf0e82fe10
ubus_url=https://git.openwrt.org/project/ubus.git
uci_commit=66127cd76c5d0bd46d5a90302cc6110f53a4e2f8
uci_url=https://git.openwrt.org/project/uci.git
ucode_commit=dfc64d41fd720163ac21d9feb9cb224d1a80fd75
ucode_url=https://github.com/ucode-lang/ucode.git
rpcd_commit=469d7852316ef692805396d8af744ec43604b842
rpcd_url=https://git.openwrt.org/project/rpcd.git

sanitize="-g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined"

step() { printf '%s\n' "host-deps: $*"; }
run() {
	if [ "${VERBOSE:-0}" = 1 ]; then "$@" 2>&1 | tee -a "$log"; else "$@" >>"$log" 2>&1; fi || {
		printf 'host-deps: FAILED: %s; last lines of %s:\n' "$*" "$log"
		tail -n 30 "$log"
		exit 1
	}
}

fetch() { # URL FILE SHA256
	if [ ! -f "$dl/$2" ]; then
		run curl -fsSL --max-time 300 -o "$dl/$2.part" "$1"
		mv "$dl/$2.part" "$dl/$2"
	fi
	echo "$3  $dl/$2" | sha256sum -c - >>"$log" 2>&1 || {
		echo "host-deps: FAILED: sha256 mismatch for $2"
		exit 1
	}
}

checkout() { # URL DIR COMMIT
	if [ ! -d "$build/src/$2/.git" ]; then
		run git clone -q "$1" "$build/src/$2"
	fi
	run git -C "$build/src/$2" -c advice.detachedHead=false checkout -q "$3"
	[ "$(git -C "$build/src/$2" rev-parse HEAD)" = "$3" ] || {
		echo "host-deps: FAILED: $2 is not at $3"
		exit 1
	}
}

# OBJDIR is the source dir for libubox and ubus: their install rules expect
# generated files (libubox.pc) there, as OpenWrt's in-source build has them.
cmake_build() { # SRCDIR OBJDIR [CMAKE ARGS...]
	src=$1 obj=$2
	shift 2
	run cmake -S "$src" -B "$obj" -DCMAKE_INSTALL_PREFIX="$prefix" \
		-DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_BUILD_TYPE=Debug "$@"
	run cmake --build "$obj" -j"$(nproc)"
	run cmake --install "$obj"
}

mkdir -p "$build/src" "$build/obj"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

if [ ! -f "$prefix/lib/libjson-c.so" ]; then
	step "json-c $jsonc_version"
	fetch "$jsonc_url" "json-c-$jsonc_version-nodoc.tar.gz" "$jsonc_sha256"
	rm -rf "$build/src/json-c-$jsonc_version"
	run tar -C "$build/src" -xzf "$dl/json-c-$jsonc_version-nodoc.tar.gz"
	cmake_build "$build/src/json-c-$jsonc_version" "$build/obj/json-c" -DBUILD_TESTING=OFF \
		-DBUILD_STATIC_LIBS=OFF -DDISABLE_EXTRA_LIBS=ON
fi

if [ ! -f "$prefix/lib/libblobmsg_json.so" ]; then
	step "libubox ${libubox_commit%"${libubox_commit#???????}"}"
	checkout "$libubox_url" libubox "$libubox_commit"
	cmake_build "$build/src/libubox" "$build/src/libubox" -DBUILD_LUA=OFF -DBUILD_EXAMPLES=OFF
fi

if [ ! -f "$prefix/sbin/ubusd" ]; then
	step "ubus ${ubus_commit%"${ubus_commit#???????}"}"
	checkout "$ubus_url" ubus "$ubus_commit"
	cmake_build "$build/src/ubus" "$build/src/ubus" -DBUILD_LUA=OFF -DBUILD_EXAMPLES=OFF
fi

if [ ! -f "$prefix/lib/libuci.so" ]; then
	step "uci ${uci_commit%"${uci_commit#???????}"}"
	checkout "$uci_url" uci "$uci_commit"
	cmake_build "$build/src/uci" "$build/obj/uci" -DBUILD_LUA=OFF -DBUILD_STATIC=OFF
fi

if [ ! -x "$prefix/bin/ucode" ]; then
	step "ucode ${ucode_commit%"${ucode_commit#???????}"}"
	checkout "$ucode_url" ucode "$ucode_commit"
	cmake_build "$build/src/ucode" "$build/obj/ucode" -DBUILD_OPTIMIZE_SIZE=OFF \
		-DUBUS_SUPPORT=ON -DULOOP_SUPPORT=ON -DFS_SUPPORT=ON -DUCI_SUPPORT=OFF \
		-DNL80211_SUPPORT=OFF -DRTNL_SUPPORT=OFF -DFFI_SUPPORT=OFF \
		-DZLIB_SUPPORT=OFF -DDIGEST_SUPPORT=OFF -DSOCKET_SUPPORT=OFF \
		-DSERIAL_SUPPORT=OFF -DRESOLV_SUPPORT=OFF
fi

if [ ! -x "$prefix/sbin/rpcd" ]; then
	step "rpcd ${rpcd_commit%"${rpcd_commit#???????}"}"
	checkout "$rpcd_url" rpcd "$rpcd_commit"
	cmake_build "$build/src/rpcd" "$build/obj/rpcd" -DFILE_SUPPORT=OFF \
		-DIWINFO_SUPPORT=OFF -DRPCSYS_SUPPORT=OFF -DUCODE_SUPPORT=ON
fi

cd_dir=$build/collectd-$collectd_version
if [ ! -x "$cd_dir/collectd" ]; then
	step "collectd $collectd_version"
	fetch "$collectd_url" "collectd-$collectd_version.tar.bz2" "$collectd_sha256"
	if [ ! -f "$cd_dir/configure" ]; then
		run tar -C "$build" -xjf "$dl/collectd-$collectd_version.tar.bz2"
	fi
	(cd "$cd_dir" && run ./configure --disable-all-plugins --enable-csv --enable-logfile \
		CFLAGS="$sanitize" LDFLAGS="-fsanitize=address,undefined")
	run make -C "$cd_dir" -j"$(nproc)"
fi

step "done ($prefix, $cd_dir)"
