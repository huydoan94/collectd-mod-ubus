#!/bin/sh
# host-test.sh: unit tests, then host collectd build and integration tests.
# Prints step lines and ALL PASSED, or CANNOT TEST with the failing step.
# Full output: build/host-test.log; VERBOSE=1 shows it.
# Usage: sh tools/host-test.sh [unit|integration]   (default: both)
set -u

repo=$(cd "$(dirname "$0")/.." && pwd)
log=$repo/build/host-test.log
mkdir -p "$repo/build"
: >"$log"
cd "$repo" || exit 1

step() { # NAME COMMAND...
	name=$1
	shift
	printf 'host-test: %s\n' "$name"
	if [ "${VERBOSE:-0}" = 1 ]; then "$@" 2>&1 | tee -a "$log"; else "$@" >>"$log" 2>&1; fi && return 0
	echo "CANNOT TEST: failed: $name; see build/host-test.log"
	grep -E 'FAIL|error|expected' "$log" | tail -n 20
	exit 1
}

what=${1:-all}
if [ "$what" = all ] || [ "$what" = unit ]; then
	step unit make unit
	step strict make strict
fi
if [ "$what" = all ] || [ "$what" = integration ]; then
	step "host collectd" sh tools/host-collectd.sh
	step "fake object" make build/fake_object
	step integration sh tests/integration.sh
fi
echo "ALL PASSED"
