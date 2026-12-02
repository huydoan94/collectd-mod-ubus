#!/bin/sh
# SPDX-License-Identifier: MIT
#
# ci-sdk-build.sh: runs inside an OpenWrt SDK container
# (ghcr.io/openwrt/sdk:<arch>-<branch>, working directory = the SDK) with an
# openwrt/packages checkout carrying the change at /feed. Builds collectd
# with only collectd-mod-ubus selected (selecting every module also builds
# perl, protobuf, iptables, ... and takes most of an hour), checks that the
# patches are refreshed as upstream's CI does, and copies the packages to
# /artifacts.
set -eu

# Snapshot images do not contain the SDK; their setup.sh downloads it with
# plain wget, which keeps going on a mirror that sends almost nothing. This
# does the same steps (signed checksum list, then the archive), but keeps
# the archive in /cache (saved between runs by the workflow). Mirrors often
# send the first tens of MB fast and then throttle to a trickle, so a
# download slower than 500 KB/s for 20 s is stopped and resumed where it
# stopped (a new connection starts fast again), up to 40 times.
fetch() { # URL FILE
	if ! command -v curl >/dev/null; then
		printf '%s\n' 'timeout = 60' 'tries = 20' 'waitretry = 5' \
			'retry_connrefused = on' 'continue = on' >/tmp/wgetrc
		WGETRC=/tmp/wgetrc wget -nv -O "$2" "$1"
		return
	fi
	tries=0
	until curl -fL -C - --no-progress-meter --connect-timeout 30 \
		--speed-limit 512000 --speed-time 20 -o "$2" "$1"; do
		status=$?
		tries=$((tries + 1))
		[ "$tries" -lt 40 ] || return "$status"
		# 33: the server cannot resume; start this file over.
		[ "$status" != 33 ] || rm -f "$2"
		echo "ci-sdk-build: ${1##*/} interrupted (curl $status)," \
			"resuming at $(wc -c <"$2" 2>/dev/null || echo 0) bytes" >&2
		sleep 5
	done
}

if [ ! -d scripts ]; then
	host=${UPSTREAM_URL:-${FILE_HOST:-https://downloads.openwrt.org}}
	case $host in http*) ;; *) host=https://$host ;; esac
	url=$host/${VERSION_PATH:-snapshots}/targets/$TARGET
	fetch "$url/sha256sums" sha256sums
	fetch "$url/sha256sums.asc" sha256sums.asc
	gpg --import /builder/keys/*.asc
	gpg --with-fingerprint --verify sha256sums.asc sha256sums
	file=$(grep "$DOWNLOAD_FILE" sha256sums | cut -d '*' -f 2 | head -n 1)
	[ -n "$file" ] || {
		echo "ci-sdk-build: no '$DOWNLOAD_FILE' in $url/sha256sums" >&2
		exit 1
	}
	sums=$PWD/sha256sums_min
	grep -F "*$file" sha256sums >"$sums"
	mkdir -p /cache
	if (cd /cache && sha256sum -c --status "$sums" 2>/dev/null); then
		echo "ci-sdk-build: $file from the cache"
	else
		rm -f /cache/*
		fetch "$url/$file" "/cache/$file"
		# A resumed download can splice in a different copy: start over once.
		if ! (cd /cache && sha256sum -c "$sums"); then
			rm -f "/cache/$file"
			fetch "$url/$file" "/cache/$file"
			(cd /cache && sha256sum -c "$sums")
		fi
	fi
	tar xf "/cache/$file" --strip=1 --no-same-owner -C .
	rm -f sha256sums sha256sums.asc "$sums"
fi

# Feeds: the base feed of this SDK (from the GitHub mirror, as upstream's
# CI does) and the checkout as "packages".
sed -n -e 's,https://git.openwrt.org/openwrt/,https://github.com/openwrt/,' \
	-e '/^src-git\( --[^ ]*\)* base /p' feeds.conf.default >feeds.conf
echo 'src-link packages /feed' >>feeds.conf
cat feeds.conf
./scripts/feeds update -a
./scripts/feeds install collectd

# Keep the SDK's own settings (target, toolchain); only the selection of
# packages changes.
touch .config
sed -i -e '/CONFIG_ALL_NONSHARED[= ]/d' -e '/CONFIG_ALL_KMODS[= ]/d' \
	-e '/CONFIG_ALL[= ]/d' -e '/CONFIG_SIGNED_PACKAGES[= ]/d' .config
cat >>.config <<'EOF'
# CONFIG_ALL_NONSHARED is not set
# CONFIG_ALL_KMODS is not set
# CONFIG_ALL is not set
# CONFIG_SIGNED_PACKAGES is not set
CONFIG_AUTOREMOVE=y
CONFIG_PACKAGE_collectd=m
CONFIG_PACKAGE_collectd-mod-ubus=m
EOF
make defconfig
grep -qx 'CONFIG_PACKAGE_collectd-mod-ubus=m' .config || {
	echo "ci-sdk-build: collectd-mod-ubus cannot be selected" >&2
	exit 1
}

# A quiet parallel build; on failure once more serially and verbose, so the
# log shows the error.
make -j"$(nproc)" package/collectd/compile ||
	make -j1 V=s package/collectd/compile

make package/collectd/refresh
git -c safe.directory='*' -C /feed diff --exit-code -- utils/collectd/patches || {
	echo "ci-sdk-build: patches are not refreshed (diff above)" >&2
	exit 1
}

mkdir -p /artifacts
cp bin/packages/*/packages/collectd* /artifacts/
ls -l /artifacts
