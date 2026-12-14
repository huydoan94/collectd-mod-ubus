#!/bin/sh
# fuzz.sh SECONDS: runs build/fuzz_path and build/fuzz_reply for SECONDS
# each, with their corpora in build/fuzz/; a crash fails (its input is
# left in build/fuzz/).
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd)
seconds=${1:-60}
for target in path reply; do
	corpus=$repo/build/fuzz/$target
	mkdir -p "$corpus"
	log=$repo/build/fuzz/$target.log
	if ! FUZZ_SEED_DIR=$corpus UBSAN_OPTIONS=halt_on_error=1 \
		"$repo/build/fuzz_$target" -max_total_time="$seconds" -max_len=4096 \
		-artifact_prefix="$repo/build/fuzz/$target-" "$corpus" >"$log" 2>&1; then
		echo "fuzz $target: FAILED; see build/fuzz/$target.log"
		exit 1
	fi
	echo "fuzz $target: $(grep -o '^Done [0-9]* runs' "$log" | cut -d' ' -f2) runs in $seconds s, no crash"
done
