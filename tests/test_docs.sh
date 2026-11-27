#!/bin/sh
# Fails when agent docs outgrow their limits: Codex drops AGENTS.md past 32 KiB.
# Usage: sh tests/test_docs.sh [DIR]   (DIR defaults to the repository root)
set -u
dir=${1:-$(dirname "$0")/..}
status=0

check() {
	file=$dir/$1
	limit=$2
	[ -f "$file" ] || return 0
	size=$(wc -c <"$file")
	if [ "$size" -gt "$limit" ]; then
		printf 'FAIL: %s is %s bytes, limit %s\n' "$1" "$size" "$limit"
		status=1
	fi
}

[ -f "$dir/AGENTS.md" ] || { printf 'FAIL: AGENTS.md missing\n'; exit 1; }
check AGENTS.md 24576
check HANDOFF.md 8192
[ "$status" -eq 0 ] && printf 'PASS: docs sizes\n'
exit "$status"
