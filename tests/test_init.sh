#!/bin/sh
# SPDX-License-Identifier: MIT
# Tests the quoting helpers the patch adds to collectd.init: values from
# UCI must not add lines to collectd.conf.
# Usage: sh tests/test_init.sh
set -u
dir=$(dirname "$0")/..
fail=0
funcs=$(mktemp)
trap 'rm -f "$funcs"' EXIT
# The helpers as the patch adds them (lines of collectd.init's hunk).
sed -n 's/^+//; /^ubus_quote() {$/,/^}$/p; /^ubus_number() {$/,/^}$/p' \
	"$dir/openwrt/packages.patch" >"$funcs"
. "$funcs"

number() {
	if ubus_number "$2"; then got=yes; else got=no; fi
	[ "$got" = "$1" ] || { printf 'FAIL: ubus_number [%s]: %s, want %s\n' "$2" "$got" "$1"; fail=1; }
}
quote() {
	got=$(ubus_quote "$1")
	[ "$got" = "$2" ] || { printf 'FAIL: ubus_quote [%s]: [%s], want [%s]\n' "$1" "$got" "$2"; fail=1; }
}

type ubus_number >/dev/null 2>&1 && type ubus_quote >/dev/null 2>&1 ||
	{ echo 'FAIL: helpers not found in openwrt/packages.patch'; exit 1; }
for v in 1 10 2000 0.5 10.25; do number yes "$v"; done
nl='
'
for v in '' . 1.2.3 -1 1e3 '5 ' ' 5' abc "5${nl}LoadPlugin exec"; do number no "$v"; done
quote 'a b' '"a b"'
quote 'say "hi"' '"say \"hi\""'
quote 'back\slash' '"back\\slash"'
quote 'x\"' '"x\\\""'
quote "a${nl}b" "\"a${nl}b\""

[ "$fail" = 0 ] && echo 'init helpers: all passed'
exit "$fail"
