#!/bin/sh
# Host integration test: real ubusd, tests/fake_object and collectd with the
# ubus, csv and logfile plugins, all from build/. Each case has its own
# directory under build/it/ and is bounded by CASE_TIMEOUT seconds.
# Usage: sh tests/integration.sh [CASE...]   (default: all cases)
set -u

# ubusd lets only root register objects without root-owned ACL files; a user
# namespace makes the test processes uid 0 without real privileges.
if [ "$(id -u)" != 0 ] && [ -z "${IT_IN_NS:-}" ]; then
	command -v unshare >/dev/null && unshare -r true 2>/dev/null || {
		echo "integration: CANNOT TEST: needs root or unprivileged user namespaces (unshare -r)"
		exit 1
	}
	IT_IN_NS=1 exec unshare -r sh "$0" "$@"
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
build=$repo/build
host=$build/host
tree=$build/collectd-ubus
fake=$build/fake_object
export LD_LIBRARY_PATH="$host/lib"
# Leaks are checked by the unit tests; collectd's own exit path is not ours.
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 UBSAN_OPTIONS=halt_on_error=1
failures=0
pids=

fail() {
	printf 'FAIL %s: %s\n' "$case" "$*"
	failures=$((failures + 1))
	case_failed=1
}

start() { # NAME COMMAND... ; runs in background, remembers the pid in pid_NAME
	name=$1
	shift
	"$@" >>"$dir/$name.out" 2>&1 &
	eval "pid_$name=$!"
	pids="$pids $!"
}

stop() { # NAME
	eval "p=\${pid_$1:-}"
	[ -n "$p" ] || return 0
	kill "$p" 2>/dev/null
	wait "$p" 2>/dev/null
	eval "pid_$1="
}

stop_all() {
	for p in $pids; do kill "$p" 2>/dev/null; done
	for p in $pids; do wait "$p" 2>/dev/null; done
	pids=
}

# wait_for SECONDS 'shell condition': polls every 0.2 s, bounded.
wait_for() {
	limit=$(($1 * 5))
	i=0
	while [ "$i" -lt "$limit" ]; do
		eval "$2" && return 0
		sleep 0.2
		i=$((i + 1))
	done
	return 1
}

start_ubusd() {
	rm -f "$dir/ubus.sock"
	start ubusd "$host/sbin/ubusd" -s "$dir/ubus.sock"
	wait_for 5 '[ -S "$dir/ubus.sock" ]' || fail "ubusd did not start"
}

start_object() { # NAME OBJECT REPLY_JSON
	object=$2
	start "$1" "$fake" "$dir/ubus.sock" "$object" "$3"
	wait_for 5 '"$host/bin/ubus" -s "$dir/ubus.sock" list "$object" >/dev/null 2>&1' ||
		fail "object $object did not appear"
}

# write_conf BODY: a collectd config with the ubus block BODY.
write_conf() {
	cat >"$dir/collectd.conf" <<CONF
Hostname "it"
FQDNLookup false
Interval 1
ReadThreads 2
BaseDir "$dir"
PIDFile "$dir/collectd.pid"
PluginDir "$tree/.libs"
TypesDB "$tree/src/types.db"
LoadPlugin logfile
<Plugin logfile>
  LogLevel "info"
  File "$dir/collectd.log"
  PrintSeverity true
</Plugin>
LoadPlugin csv
<Plugin csv>
  DataDir "$dir/csv"
</Plugin>
LoadPlugin ubus
<Plugin ubus>
  Socket "$dir/ubus.sock"
  Timeout 500
$1
</Plugin>
CONF
}

start_collectd() { start collectd "$tree/collectd" -f -C "$dir/collectd.conf"; }

# csv_last PLUGIN_INSTANCE TYPE_INSTANCE: last value written, or empty.
csv_last() {
	f=$(ls "$dir/csv/it/ubus-$1/$2"-* 2>/dev/null | tail -n 1)
	[ -n "$f" ] && tail -n 1 "$f" | cut -d, -f2
}

csv_lines() {
	f=$(ls "$dir/csv/it/ubus-$1/$2"-* 2>/dev/null | tail -n 1)
	if [ -n "$f" ]; then n=$(grep -vc epoch "$f"); else n=0; fi
	echo "${n:-0}"
}

log_count() { # SEVERITY PATTERN
	n=$(grep -c "\[$1\] ubus plugin: .*$2" "$dir/collectd.log" 2>/dev/null)
	echo "${n:-0}"
}

json() { printf '%s\n' "$2" >"$dir/$1"; }

system_json='{"uptime": 1234, "memory": {"free": 4096, "total": 8192}, "radios": {"phy0": {"load": 12}, "phy1": {"load": 40}}}'
basic_queries='  <Query "test">
    Object "test"
    Method "get"
    <Value>
      Path "memory.free"
      Type "gauge"
    </Value>
    <Value>
      Path "uptime"
      Type "uptime"
    </Value>
    <Value>
      Path "radios.*.load"
      Type "percent"
    </Value>
  </Query>'

case_basic() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_last test-phy1 percent-load)" = "40.000000" ]' ||
		fail "no percent-load for phy1"
	[ "$(csv_last test gauge-free)" = "4096.000000" ] || fail "gauge-free is '$(csv_last test gauge-free)'"
	[ "$(csv_last test uptime)" = "1234.000000" ] || fail "uptime is '$(csv_last test uptime)'"
	[ "$(csv_last test-phy0 percent-load)" = "12.000000" ] || fail "phy0 load wrong"
}

case_args() {
	json reply.json '{"uptime": 1}'
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf '  <Query "args">
    Object "test"
    Method "get"
    Args "{\"n\": 42}"
    <Value>
      Path "echo"
      Type "gauge"
    </Value>
  </Query>'
	start_collectd
	wait_for 10 '[ "$(csv_last args gauge-echo)" = "42.000000" ]' ||
		fail "echo is '$(csv_last args gauge-echo)'"
}

# usteer keys its clients by hostapd object name, which contains a dot;
# *.*.signal reads every client of every access point.
case_brackets() {
	json reply.json '{"hostapd.phy1-ap0": {"aa:bb:cc:dd:ee:01": {"signal": -67, "roam-state-machine": {"kick-count": 2}}}}'
	start_ubusd
	start_object test usteer "$dir/reply.json"
	write_conf '  <Query "usteer">
    Object "usteer"
    Method "get"
    <Value>
      Path "[\"hostapd.phy1-ap0\"].*.signal"
      Type "signal_power"
    </Value>
    <Value>
      Path "@[\"hostapd.phy1-ap0\"][*][\"roam-state-machine\"]['"'"'kick-count'"'"']"
      Type "gauge"
    </Value>
    <Value>
      Path "*.*.signal"
      Type "signal_power"
    </Value>
  </Query>'
	start_collectd
	wait_for 10 '[ "$(csv_last usteer-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01 signal_power-signal)" = "-67.000000" ]' ||
		fail "*.*.signal is '$(csv_last usteer-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01 signal_power-signal)'"
	c=usteer-aa_bb_cc_dd_ee_01
	wait_for 10 '[ "$(csv_last $c signal_power-signal)" = "-67.000000" ]' ||
		fail "signal is '$(csv_last $c signal_power-signal)'"
	wait_for 10 '[ "$(csv_last $c gauge-kick-count)" = "2.000000" ]' ||
		fail "kick-count is '$(csv_last $c gauge-kick-count)'"
}

alive() { kill -0 "$pid_collectd" 2>/dev/null || fail "collectd is not running"; }

# The service changes its reply: wrong types, missing fields, empty, very
# deep and very wide replies. Values stop and come back; nothing crashes.
case_reply_changes() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values at start"
	deep=$(awk 'BEGIN { for (i = 0; i < 300; i++) printf "{\"a\":"; printf "1"; for (i = 0; i < 300; i++) printf "}" }')
	wide=$(awk 'BEGIN { printf "{\"radios\":{"; for (i = 0; i < 500; i++) printf "%s\"phy%d\":{\"load\":%d}", (i ? "," : ""), i, i; printf "}}" }')
	for shape in '{"memory": "lots", "uptime": "1h", "radios": [1, 2]}' \
		'{"memory": {"free": {"x": 1}}, "radios": {"phy0": "busy"}}' \
		'{}' '{"memory": [4096], "uptime": true, "radios": {"phy0": {"load": "12"}}}' \
		'{"memory": {"free": 1e300}, "uptime": -5, "radios": {"": {"load": null}}}' \
		"$deep" "$wide"; do
		json reply.json "$shape"
		sleep 1.5
		alive
	done
	wait_for 10 '[ "$(ls -d "$dir"/csv/it/ubus-test-phy* | wc -l)" -ge 500 ]' ||
		fail "wide reply not read"
	json reply.json "$system_json"
	resumed test gauge-free || fail "values did not resume"
	[ "$(csv_last test gauge-free)" = "4096.000000" ] || fail "free is '$(csv_last test gauge-free)'"
	[ "$(grep -c '\[error\]' "$dir/collectd.log")" = 0 ] || fail "errors logged"
	alive
}

# The object disappears and returns, with a new id each time.
case_object_flapping() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values at start"
	for i in 1 2 3 4 5; do
		stop test
		sleep 1.3
		start_object test test "$dir/reply.json"
		sleep 1.3
		alive
	done
	resumed test gauge-free || fail "values did not resume"
	w=$(log_count warning 'test') r=$(log_count info 'test.*recovered')
	[ "$w" -le 5 ] && [ "$w" = "$r" ] || fail "warnings $w, recoveries $r"
	alive
}

# ubusd killed while a call is waiting for its reply.
case_ubusd_killed_mid_call() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "  Timeout 900
$basic_queries
  <Query \"slow\">
    Object \"test\"
    Method \"slow\"
    Args \"{\\\"ms\\\": 700}\"
    Interval 2
    <Value>
      Path \"uptime\"
      Type \"uptime\"
    </Value>
  </Query>"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 1 ]' || fail "no values at start"
	for i in 1 2 3; do
		sleep 0.7
		stop test
		stop ubusd
		sleep 1
		alive
		start_ubusd
		start_object test test "$dir/reply.json"
	done
	resumed test gauge-free || fail "values did not resume"
	alive
}

# ubusd alive but not answering (stopped), then answering again. Reads must
# time out rather than wait for ubusd, and resume afterwards.
case_ubusd_frozen() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values at start"
	kill -STOP "$pid_ubusd"
	wait_for 10 '[ "$(log_count warning "test.*still waiting")" -ge 1 ]' ||
		fail "no warning while ubusd was frozen"
	kill -CONT "$pid_ubusd"
	resumed test gauge-free || fail "values did not resume"
	[ "$(log_count info 'test.*recovered')" -ge 1 ] || fail "no recovery logged"
	alive
}

# Marks: a lookup query's names replace the MAC the marked "*" matched,
# in a whole path and below a query Path.
case_map() {
	json names.json '{"AA:BB:CC:DD:EE:01": {"name": "phone-1.lan"}, "AA:BB:CC:DD:EE:02": {"ipaddrs": ["192.0.2.2"]}}'
	json reply.json '{"hostapd.phy1-ap0": {"aa:bb:cc:dd:ee:01": {"signal": -61}, "aa:bb:cc:dd:ee:02": {"signal": -70}}}'
	start_ubusd
	start_object names names "$dir/names.json"
	start_object test usteer "$dir/reply.json"
	write_conf '  <Query "names">
    Object "names"
    Method "get"
    <Value name>
      Path "*.name"
    </Value>
  </Query>
  <Query "sta">
    Object "usteer"
    Method "get"
    <Value>
      Path "*.*{names.name}.signal"
      Type "signal_power"
    </Value>
  </Query>
  <Query "sta2">
    Object "usteer"
    Method "get"
    Interval 2
    Path "*.*{names.name}"
    <Value>
      Path "signal"
      Type "signal_power"
    </Value>
  </Query>'
	start_collectd
	wait_for 10 '[ "$(csv_last sta-hostapd.phy1-ap0-phone-1.lan signal_power-signal)" = "-61.000000" ]' ||
		fail "no series named by the lookup: $(ls "$dir/csv/it" 2>/dev/null | tr '\n' ' ')"
	wait_for 10 '[ "$(csv_last sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02 signal_power-signal)" = "-70.000000" ]' ||
		fail "client without a name lost its MAC series"
	wait_for 10 '[ "$(csv_last sta2-hostapd.phy1-ap0-phone-1.lan signal_power-signal)" = "-61.000000" ]' ||
		fail "query Path with a mark did not name the series"
	[ ! -d "$dir/csv/it/ubus-names" ] || fail "lookup values were dispatched"
	# A renamed host: the next lookup reply names the series anew.
	json names.json '{"AA:BB:CC:DD:EE:01": {"name": "phone-2.lan"}}'
	wait_for 10 '[ -n "$(csv_last sta-hostapd.phy1-ap0-phone-2.lan signal_power-signal)" ]' ||
		fail "rename not picked up"
	[ "$(grep -c '\[error\]' "$dir/collectd.log")" = 0 ] || fail "errors logged"
	alive
}

case_object_missing() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries
  <Query \"missing\">
    Object \"nosuch\"
    Method \"get\"
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 5 ]' || fail "test values stopped"
	[ "$(log_count warning 'missing')" = 1 ] ||
		fail "expected 1 warning for missing, got $(log_count warning 'missing')"
}

# resumed PLUGIN_INSTANCE TYPE_INSTANCE: waits until 2 new lines arrive.
resumed() {
	r_pi=$1 r_ti=$2
	before=$(csv_lines "$r_pi" "$r_ti")
	wait_for 10 '[ "$(csv_lines "$r_pi" "$r_ti")" -ge $((before + 2)) ]'
}

case_object_restart() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values before restart"
	stop test
	sleep 2
	start_object test test "$dir/reply.json"
	resumed test gauge-free || fail "values did not resume after object restart"
}

case_ubusd_restart() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values before restart"
	stop test
	stop ubusd
	sleep 3
	start_ubusd
	start_object test test "$dir/reply.json"
	resumed test gauge-free || fail "values did not resume after ubusd restart"
	[ "$(log_count warning 'test')" = 1 ] || fail "expected 1 warning, got $(log_count warning 'test')"
	[ "$(log_count warning 'test.*Connection failed')" = 1 ] ||
		fail "lost connection not reported as 'Connection failed'"
	[ "$(log_count info 'test.*recovered')" = 1 ] || fail "expected 1 recovery info"
}

case_ubusd_late() {
	json reply.json "$system_json"
	write_conf "$basic_queries"
	start_collectd
	sleep 3
	start_ubusd
	start_object test test "$dir/reply.json"
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values after late ubusd"
	[ "$(log_count warning 'test')" = 1 ] || fail "expected 1 warning, got $(log_count warning 'test')"
	[ "$(log_count info 'test.*recovered')" = 1 ] || fail "expected 1 recovery info"
}

# A method slower than Timeout: the read gives up waiting but the call stays
# in flight; its values are dispatched when it answers. The fast query on
# another object keeps its schedule.
case_timeout() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	start_object slowobj slowobj "$dir/reply.json"
	write_conf "  Timeout 200
$basic_queries
  <Query \"slow\">
    Object \"slowobj\"
    Method \"slow\"
    Args \"{\\\"ms\\\": 1500}\"
    <Value>
      Path \"uptime\"
      Type \"uptime\"
    </Value>
  </Query>"
	start_collectd
	sleep 6
	n=$(csv_lines test gauge-free)
	[ "$n" -ge 4 ] || fail "fast query delayed: $n values in 6 s"
	wait_for 10 '[ "$(csv_lines slow uptime)" -ge 2 ]' ||
		fail "late replies not dispatched: $(csv_lines slow uptime)"
	[ "$(log_count warning 'slow.*still waiting')" = 1 ] ||
		fail "expected 1 'still waiting' warning, got $(log_count warning 'slow')"
}

# The user's case: replies take far longer than the interval. The plugin
# must not send a new call while one is in flight.
case_slow_no_hammer() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	start_object slowobj slowobj "$dir/reply.json"
	write_conf "  Timeout 300
$basic_queries
  <Query \"slow\">
    Object \"slowobj\"
    Method \"slow\"
    Args \"{\\\"ms\\\": 3000}\"
    <Value>
      Path \"uptime\"
      Type \"uptime\"
    </Value>
  </Query>"
	# Count the calls sent to ubusd ("<-"), not the ones the object got
	# round to: it answers one at a time, so a backlog would hide there.
	start monitor "$host/bin/ubus" -s "$dir/ubus.sock" monitor
	start_collectd
	# A cycle is the 3 s reply plus up to one interval until the next read
	# picks it up and sends the next call: about 4 s, so 3 to 5 calls in
	# 16 s. Without the limit it was one call per second.
	sleep 16
	stop monitor
	calls=$(grep -c '^<-.*"method":"slow"' "$dir/monitor.out")
	[ "$calls" -ge 3 ] && [ "$calls" -le 5 ] ||
		fail "$calls calls sent in 16 s to a method taking 3 s (one per reply expected, not one per second)"
	[ "$(csv_lines slow uptime)" -ge 3 ] || fail "late replies not dispatched: $(csv_lines slow uptime)"
	n=$(csv_lines test gauge-free)
	[ "$n" -ge 13 ] || fail "fast query delayed: $n values in 16 s"
	[ "$(grep -c '\[error\]' "$dir/collectd.log")" = 0 ] || fail "errors logged"
	alive
}

# Two queries asking the same call share it: one call per interval, both
# dispatch, and an info line says so.
case_shared_call() {
	json reply.json '{"hostapd.phy1-ap0": {"aa:bb:cc:dd:ee:01": {"signal": -61, "measurements": [{"rssi": -55}]}}}'
	start_ubusd
	start_object test usteer "$dir/reply.json"
	write_conf '  <Query "sta">
    Object "usteer"
    Method "get"
    Path "*.*"
    <Value>
      Path "signal"
      Type "signal_power"
    </Value>
  </Query>
  <Query "lm">
    Object "usteer"
    Method "get"
    Path "*.*"
    <Value>
      Path "measurements[*].rssi"
      Type "signal_power"
    </Value>
  </Query>'
	start monitor "$host/bin/ubus" -s "$dir/ubus.sock" monitor
	start_collectd
	sleep 8
	stop monitor
	calls=$(grep -c '^<-.*"method":"get"' "$dir/monitor.out")
	[ "$calls" -ge 6 ] && [ "$calls" -le 9 ] ||
		fail "$calls calls in 8 s at a 1 s interval (one shared call expected, not two)"
	[ "$(csv_lines sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01 signal_power-signal)" -ge 5 ] ||
		fail "sta not dispatched"
	[ "$(csv_lines lm-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01-0 signal_power-rssi)" -ge 5 ] ||
		fail "lm not dispatched"
	[ "$(log_count info 'queries "sta", "lm" share one call of usteer get')" = 1 ] ||
		fail "no info line about the shared call"
	[ "$(grep -c '\[error\]' "$dir/collectd.log")" = 0 ] || fail "errors logged"
	alive
}

# A slow shared call: one call per reply for the group, late replies feed
# both queries, one warning naming both.
# csv_max_gap PLUGIN_INSTANCE TYPE_INSTANCE: the longest time between two
# values written, in milliseconds.
csv_max_gap() {
	f=$(ls "$dir/csv/it/ubus-$1/$2"-* 2>/dev/null | tail -n 1)
	[ -n "$f" ] && grep -v epoch "$f" | cut -d, -f1 |
		awk 'NR > 1 && $1 - p > m { m = $1 - p } { p = $1 } END { printf "%d\n", m * 1000 }'
}

# Slow objects, each waited for up to Timeout, must not hold up a fast
# query: its values keep their interval.
case_slow_others_on_time() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	slow_queries=
	for slow in slow1 slow2 slow3; do
		start_object "$slow" "$slow" "$dir/reply.json"
		slow_queries="$slow_queries
  <Query \"$slow\">
    Object \"$slow\"
    Method \"slow\"
    Args \"{\\\"ms\\\": 5000}\"
    <Value>
      Path \"uptime\"
      Type \"uptime\"
    </Value>
  </Query>"
	done
	write_conf "  Timeout 900
$basic_queries$slow_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 1 ]' || fail "no values at start"
	sleep 12
	gap=$(csv_max_gap test gauge-free)
	[ "${gap:-99999}" -le 1500 ] || fail "fast query held up: ${gap} ms between two values"
	[ "$(csv_lines slow1 uptime)" -ge 1 ] || fail "slow replies not dispatched"
	alive
}

# collectd stops promptly and cleanly while a call is in flight.
case_shutdown_in_flight() {
	json reply.json "$system_json"
	start_ubusd
	start_object slowobj slowobj "$dir/reply.json"
	write_conf '  <Query "slow">
    Object "slowobj"
    Method "slow"
    Args "{\"ms\": 8000}"
    <Value>
      Path "uptime"
      Type "uptime"
    </Value>
  </Query>'
	start_collectd
	wait_for 10 '[ "$(log_count warning "slow.*still waiting")" -ge 1 ]' ||
		fail "the call was not in flight"
	kill "$pid_collectd"
	wait_for 5 '! kill -0 "$pid_collectd" 2>/dev/null' ||
		fail "collectd did not stop within 5 s"
	grep -q 'Exiting normally' "$dir/collectd.log" || fail "collectd did not exit normally"
	grep -q 'AddressSanitizer\|runtime error' "$dir/collectd.out" && fail "sanitizer report"
	pid_collectd=
}

case_shared_slow() {
	json reply.json "$system_json"
	start_ubusd
	start_object slowobj slowobj "$dir/reply.json"
	q='    Object "slowobj"
    Method "slow"
    Args "{\"ms\": 3000}"'
	write_conf "  Timeout 300
  <Query \"a\">
$q
    <Value>
      Path \"uptime\"
      Type \"uptime\"
    </Value>
  </Query>
  <Query \"b\">
$q
    <Value>
      Path \"memory.free\"
      Type \"memory\"
    </Value>
  </Query>"
	start monitor "$host/bin/ubus" -s "$dir/ubus.sock" monitor
	start_collectd
	sleep 16
	stop monitor
	calls=$(grep -c '^<-.*"method":"slow"' "$dir/monitor.out")
	[ "$calls" -ge 3 ] && [ "$calls" -le 5 ] ||
		fail "$calls calls in 16 s for two queries sharing a 3 s method"
	[ "$(csv_lines a uptime)" -ge 3 ] && [ "$(csv_lines b memory-free)" -ge 3 ] ||
		fail "late replies not dispatched to both: $(csv_lines a uptime), $(csv_lines b memory-free)"
	[ "$(log_count warning 'queries "a", "b": still waiting')" = 1 ] ||
		fail "expected 1 'still waiting' warning naming both"
	alive
}

# bad CONF_BODY PATTERN: collectd -T must log an ERROR matching PATTERN.
bad() {
	write_conf "$1"
	: >"$dir/collectd.log"
	"$tree/collectd" -T -C "$dir/collectd.conf" >"$dir/t.out" 2>&1
	grep -q "\[error\] ubus plugin: .*$2" "$dir/collectd.log" ||
		fail "no error matching '$2' for: $(echo "$1" | tr -s ' \n' ' ')"
}

case_bad_config() {
	q='  <Query "q">
    Object "test"
    Method "get"'
	bad "$q
    <Value>
      Path \"x\"
      Type \"nosuchtype\"
    </Value>
  </Query>" 'nosuchtype'
	bad "$q
    <Value>
      Path \"x\"
      Type \"if_octets\"
    </Value>
  </Query>" 'if_octets'
	bad "  Timeout 1000
$q
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>" 'Timeout'
	bad "$q
    Args \"{bad\"
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>" 'Args'
	bad "$q
    <Value>
      Type \"gauge\"
    </Value>
  </Query>" 'Path'
	bad "$q
    <Value>
      Path \"a..b\"
      Type \"gauge\"
    </Value>
  </Query>" 'a\.\.b'
	bad "$q
    <Value>
      Path \"[\\\"a\"
      Type \"gauge\"
    </Value>
  </Query>" 'unterminated string at offset 1'
	bad '  <Query "q">
    Method "get"
    <Value>
      Path "x"
      Type "gauge"
    </Value>
  </Query>' 'Object'
	bad "$q
  </Query>" 'Value'
	bad "$q
    <Value>
      Path \"*{nosuch.name}.x\"
      Type \"gauge\"
    </Value>
  </Query>" 'mark {nosuch.name}: no query "nosuch" with a lookup <Value name>'
	bad "$q
    <Value>
      Path \"signal{names.name}\"
      Type \"gauge\"
    </Value>
  </Query>" 'a mark needs a "\*" before it at offset 6'
	bad "$q
    <Value>
      Path \"*{names}.x\"
      Type \"gauge\"
    </Value>
  </Query>" 'mark must be "query.lookup" at offset 1'
	bad "$q
    Path \"*\"
    <Value>
      Path \"@.x\"
      Type \"gauge\"
    </Value>
  </Query>" 'below the query.s Path "\*"'
	bad "$q
    <Value n>
      Path \"*.*.name\"
    </Value>
  </Query>" 'exactly one "\*"'
	bad "$q
    <Value \"a.b\">
      Path \"*.name\"
    </Value>
  </Query>" 'lookup name "a.b" must not contain a dot'
	bad "$q
    <Value n>
      Path \"*.name\"
      Type \"gauge\"
    </Value>
  </Query>" 'is a lookup'
	bad "$q
    <Value n>
      Path \"name\"
    </Value>
  </Query>" 'exactly one "\*"'
	bad "$q
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>" 'both'
	bad "$q
    Colour \"red\"
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>" 'Colour'
	bad '  <Query "q">
    Object "system"
    Method "reboot"
    <Value>
      Path "x"
      Type "gauge"
    </Value>
  </Query>' 'calling system reboot is refused'
}

# The plugin calls only what an ACL file grants to user collectd; the host
# build reads them from build/acl.d (tools/host-collectd.sh).
acl_dir=$build/acl.d
write_acl() {
	rm -rf "$acl_dir"
	mkdir -p "$acl_dir"
	cat >"$acl_dir/it.json" <<'ACL'
{
	"user": "collectd",
	"access": {
		"test": { "methods": [ "get", "slow" ] },
		"usteer": { "methods": [ "get" ] },
		"names": { "methods": [ "get" ] },
		"nosuch": { "methods": [ "get" ] },
		"slow*": { "methods": [ "slow" ] }
	}
}
ACL
	chmod 644 "$acl_dir/it.json"
}

# Queries run only for calls a trusted ACL file grants to user collectd.
case_acl() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	start_object other other "$dir/reply.json"
	start_object own own "$dir/reply.json"
	start_object loose loose "$dir/reply.json"
	json clients.json '{"ap0": {"aa:bb:cc:dd:ee:01": {"signal": -61}}}'
	start_object clients usteer "$dir/clients.json"
	# A second file adds an object; one for another user and one that
	# others can write add nothing.
	cat >"$acl_dir/own.json" <<'ACL'
{ "user": "collectd", "access": { "own": { "methods": [ "get" ] } } }
ACL
	cat >"$acl_dir/other.json" <<'ACL'
{ "user": "nobody", "access": { "other": { "methods": [ "get" ] } } }
ACL
	cat >"$acl_dir/loose.json" <<'ACL'
{ "user": "collectd", "access": { "loose": { "methods": [ "get" ] } } }
ACL
	chmod 644 "$acl_dir/own.json" "$acl_dir/other.json"
	chmod 666 "$acl_dir/loose.json"
	q() { # NAME OBJECT METHOD
		printf '  <Query "%s">\n    Object "%s"\n    Method "%s"\n' "$1" "$2" "$3"
		printf '    <Value>\n      Path "uptime"\n      Type "uptime"\n    </Value>\n  </Query>\n'
	}
	write_conf "$(q granted test get; q added own get; q otheruser other get
		q loosefile loose get; q notlisted own slow; q unknown system info)
  <Query \"hosts\">
    Object \"own\"
    Method \"slow\"
    <Value name>
      Path \"*.name\"
    </Value>
  </Query>
  <Query \"sta\">
    Object \"usteer\"
    Method \"get\"
    <Value>
      Path \"*.*{hosts.name}.signal\"
      Type \"signal_power\"
    </Value>
  </Query>"
	start_collectd
	wait_for 10 '[ "$(csv_last added uptime)" = "1234.000000" ]' || fail "no value for the object of the second file"
	[ "$(csv_last granted uptime)" = "1234.000000" ] || fail "no value for the granted call"
	for name in otheruser loosefile notlisted unknown; do
		[ "$(log_count error "query \"$name\": calling .* is refused: no file in $acl_dir grants it to user \"collectd\"")" = 1 ] ||
			fail "query $name was not refused"
		[ -z "$(csv_last "$name" uptime)" ] || fail "refused query $name wrote a value"
	done
	# A refused lookup leaves the keys as they are; its users still run.
	wait_for 10 '[ "$(csv_last sta-ap0-aa_bb_cc_dd_ee_01 signal_power-signal)" = "-61.000000" ]' ||
		fail "a refused lookup stopped the query that marks it"
	[ "$(log_count warning "$acl_dir/loose.json is writable by group or others; ignored")" = 1 ] ||
		fail "no warning for the writable ACL file"
	start monitor "$host/bin/ubus" -s "$dir/ubus.sock" monitor
	sleep 3
	stop monitor
	grep -q '"method":"get"' "$dir/monitor.out" || fail "monitor saw no call at all"
	grep -q '"method":"slow"' "$dir/monitor.out" && fail "a refused method was called"
	write_acl
}

all="acl basic args brackets map shared_call shared_slow slow_others_on_time shutdown_in_flight object_missing object_restart ubusd_restart ubusd_late timeout slow_no_hammer reply_changes object_flapping ubusd_killed_mid_call ubusd_frozen bad_config"
[ ! -x "$tree/collectd" ] || [ ! -f "$tree/.libs/ubus.so" ] && {
	echo "integration: CANNOT TEST: build with tools/host-collectd.sh first"
	exit 1
}
trap 'stop_all' 0 INT TERM
write_acl
for case in ${*:-$all}; do
	dir=$build/it/$case
	rm -rf "$dir"
	mkdir -p "$dir"
	case_failed=0
	"case_$case"
	stop_all
	[ "$case_failed" = 0 ] && printf 'PASS %s\n' "$case"
done
if [ "$failures" -gt 0 ]; then
	echo "integration: $failures failure(s); logs in build/it/<case>/"
	exit 1
fi
echo "integration: all passed"
