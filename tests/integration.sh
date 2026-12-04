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

# start_ubusd: ubusd, and rpcd with collectd.ubus as on a router (a new one
# each time, like procd after a ubusd restart).
start_ubusd() {
	rm -f "$dir/ubus.sock"
	start ubusd "$host/sbin/ubusd" -s "$dir/ubus.sock"
	wait_for 5 '[ -S "$dir/ubus.sock" ]' || fail "ubusd did not start"
	stop rpcd
	[ -n "${NO_RPCD:-}" ] || start_rpcd
}

start_object() { # NAME OBJECT REPLY_JSON
	object=$2
	start "$1" "$fake" "$dir/ubus.sock" "$object" "$3"
	wait_for 5 '"$host/bin/ubus" -s "$dir/ubus.sock" list "$object" >/dev/null 2>&1' ||
		fail "object $object did not appear"
}

# start_rpcd: rpcd with collectd-mod-ubus's script and module, installed
# where the host rpcd and ucode look for them.
start_rpcd() {
	mkdir -p "$host/share/rpcd/ucode" "$host/share/ucode/collectd"
	cp "$repo/ucode/rpcd/collectd-ubus" "$host/share/rpcd/ucode/collectd-ubus"
	cp "$repo/ucode/collectd/ubus.uc" "$host/share/ucode/collectd/ubus.uc"
	chmod 644 "$host/share/rpcd/ucode/collectd-ubus" "$host/share/ucode/collectd/ubus.uc"
	UBUS_SOCKET="$dir/ubus.sock" start rpcd "$host/sbin/rpcd" -s "$dir/ubus.sock"
	wait_for 5 '"$host/bin/ubus" -s "$dir/ubus.sock" list collectd.ubus >/dev/null 2>&1' ||
		fail "rpcd object collectd.ubus did not appear: $(cat "$dir/rpcd.out")"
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
	# Start-up lines, once each, as daemons such as dnsmasq log them.
	[ "$(log_count info 'started: 1 query in 1 call, read through rpcd.s collectd.ubus')" = 1 ] ||
		fail "no start-up line: $(grep 'ubus plugin' "$dir/collectd.log" | head -3)"
	[ "$(log_count info 'connected to ubus at ')" = 1 ] || fail "no connected line"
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
	# One warning that ubus is not there yet, then data.
	[ "$(log_count warning 'cannot connect to ubus')" = 1 ] ||
		fail "expected 1 connect warning, got $(log_count warning 'cannot connect to ubus')"
}

# rpcd starts after collectd (boot order): one warning naming rpcd's
# object, data once it is up.
case_rpcd_late() {
	json reply.json "$system_json"
	NO_RPCD=1 start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	sleep 3
	[ "$(csv_lines test gauge-free)" = 0 ] || fail "values without rpcd"
	start_rpcd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values after rpcd started"
	[ "$(log_count warning 'collectd.ubus not found')" = 1 ] ||
		fail "expected 1 warning about rpcd, got $(log_count warning 'collectd.ubus not found')"
	alive
}

# rpcd restarted while collecting: data continues, one warning and one
# recovery at most.
case_rpcd_restart() {
	json reply.json "$system_json"
	start_ubusd
	start_object test test "$dir/reply.json"
	write_conf "$basic_queries"
	start_collectd
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge 2 ]' || fail "no values at start"
	stop rpcd
	sleep 2
	start_rpcd
	n=$(csv_lines test gauge-free)
	wait_for 10 '[ "$(csv_lines test gauge-free)" -ge $((n + 2)) ]' || fail "values did not continue"
	[ "$(log_count warning 'test')" -le 1 ] || fail "more than 1 warning: $(log_count warning 'test')"
	[ "$(log_count warning 'test')" = "$(log_count info 'test.*recovered')" ] || fail "warning without recovery"
	[ "$(grep -c '\[error\]' "$dir/collectd.log")" = 0 ] || fail "errors logged"
	alive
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
	calls=$(grep -c '^<-.*invoke: {"objid":[-0-9]*,"method":"slow"' "$dir/monitor.out")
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
	calls=$(grep -c '^<-.*invoke: {"objid":[-0-9]*,"method":"get"' "$dir/monitor.out")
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

# All calls of one interval go in one read of collectd.ubus: three objects
# at 1 s (one of them the lookup naming another's keys) and one query at
# 3 s make about 1 + 1/3 reads a second; names apply from the first read.
case_one_read() {
	json reply.json "$system_json"
	json names.json '{"PHY0": {"name": "radio-a"}}'
	start_ubusd
	start_object test test "$dir/reply.json"
	start_object names names "$dir/names.json"
	start_object other other "$dir/reply.json"
	write_conf '  <Query "names">
    Object "names"
    Method "get"
    <Value name>
      Path "*.name"
    </Value>
  </Query>
  <Query "radio">
    Object "test"
    Method "get"
    Path "radios.*{names.name}"
    <Value>
      Path "load"
      Type "percent"
    </Value>
  </Query>
  <Query "free">
    Object "other"
    Method "get"
    <Value>
      Path "memory.free"
      Type "gauge"
    </Value>
  </Query>
  <Query "slow">
    Object "other"
    Method "get"
    Interval 3
    <Value>
      Path "uptime"
      Type "uptime"
    </Value>
  </Query>'
	start monitor "$host/bin/ubus" -s "$dir/ubus.sock" monitor
	start_collectd
	sleep 9
	stop monitor
	reads=$(grep -c '^<-.*invoke: {"objid":[-0-9]*,"method":"read"' "$dir/monitor.out")
	[ "$reads" -ge 9 ] && [ "$reads" -le 14 ] ||
		fail "$reads reads of collectd.ubus in 9 s (about 12 expected: 9 at 1 s, 3 at 3 s)"
	[ "$(csv_lines radio-radio-a percent-load)" -ge 7 ] || fail "named radio not dispatched"
	[ ! -d "$dir/csv/it/ubus-radio-PHY0" ] && [ ! -d "$dir/csv/it/ubus-radio-phy0" ] ||
		fail "a value named before its lookup applied"
	[ "$(csv_lines free gauge-free)" -ge 7 ] || fail "free not dispatched"
	[ "$(csv_lines slow uptime)" -ge 2 ] || fail "slow (3 s) not dispatched"
	[ "$(log_count info 'in 2 requests')" = 1 ] || fail "no start line with 2 requests"
	[ "$(grep -c '\[error\]\|\[warning\]' "$dir/collectd.log")" = 0 ] || fail "errors or warnings logged"
	alive
}

# A slow shared call: one call per reply for the group, late replies feed
# both queries, one warning naming both.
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
	calls=$(grep -c '^<-.*invoke: {"objid":[-0-9]*,"method":"slow"' "$dir/monitor.out")
	[ "$calls" -ge 3 ] && [ "$calls" -le 5 ] ||
		fail "$calls calls in 16 s for two queries sharing a 3 s method"
	[ "$(csv_lines a uptime)" -ge 3 ] && [ "$(csv_lines b memory-free)" -ge 3 ] ||
		fail "late replies not dispatched to both: $(csv_lines a uptime), $(csv_lines b memory-free)"
	[ "$(log_count warning 'queries "a", "b": still waiting')" = 1 ] ||
		fail "expected 1 'still waiting' warning naming both"
	alive
}

# The rpcd object alone: reads of several calls, names, path errors,
# lookups within a read and kept between reads, a slow call answered at
# the deadline beside a fast one, and rpcd answering while it is pending.
case_rpcd_methods() {
	json reply.json "$system_json"
	json names.json '{"PHY0": {"name": "radio-a"}}'
	start_ubusd
	start_object test test "$dir/reply.json"
	start_object names names "$dir/names.json"
	start_object fast fast "$dir/reply.json"
	start_rpcd
	u() { "$host/bin/ubus" -s "$dir/ubus.sock" "$@" 2>&1; }
	rd() { u -t 10 call collectd.ubus read "{\"calls\": [$1]${2:-}}" | tr -d ' \n\t'; }
	free='{"path": "memory.free", "base": "q", "type": "gauge"}'
	load='{"path": "radios.*.load", "base": "q", "type": "percent"}'
	up='{"path": "uptime", "base": "q", "type": "uptime"}'
	marked='{"path": "radios.*{names.name}.load", "base": "q", "type": "percent"}'
	names='{"object": "names", "method": "get", "paths": [{"path": "*.name", "lookup": "names.name"}]}'
	slow3='{"object": "test", "method": "slow", "args": {"ms": 3000}, "paths": ['"$up"']}'
	r=$(rd "{\"object\": \"test\", \"method\": \"get\", \"paths\": [$free, $load]}")
	[ "$r" = '{"values":[[0,"q","free",4096],[1,"q-phy0","load",12],[1,"q-phy1","load",40]],"calls":[[0,false]]}' ] || fail "read: $r"
	r=$(rd "{\"object\": \"test\", \"method\": \"get\", \"paths\": [$free, {\"path\": \"a..b\", \"base\": \"q\", \"type\": \"gauge\"}, \"x\"]}")
	[ "$r" = '{"values":[[0,"q","free",4096]],"calls":[[0,false]],"errors":[[1,"invalidPath\"a..b\":unexpected\".\"atoffset1"],[2,"invalidpathentry"]]}' ] ||
		fail "read with bad paths: $r"
	# The lookup call names the other call's values in the same read, and
	# its table is kept for later reads.
	r=$(rd "{\"object\": \"test\", \"method\": \"get\", \"paths\": [$marked]}, $names" ', "lookups": ["names.name"]')
	[ "$r" = '{"values":[[0,"q-radio-a","load",12],[0,"q-phy1","load",40]],"calls":[[0,false],[0,false]]}' ] || fail "read with a mark: $r"
	r=$(rd "{\"object\": \"test\", \"method\": \"get\", \"paths\": [$marked]}" ', "lookups": ["names.name"]')
	[ "$r" = '{"values":[[0,"q-radio-a","load",12],[0,"q-phy1","load",40]],"calls":[[0,false]]}' ] || fail "table kept: $r"
	r=$(u call collectd.ubus read "{\"calls\": [{\"object\": \"test\", \"method\": \"get\", \"paths\": [$up]}], \"ubus_rpc_session\": \"00000000000000000000000000000000\"}")
	echo "$r" | grep -q 'Permission denied' || fail "web session not refused: $r"
	r=$(rd '{"object": "nosuch", "method": "get", "paths": [{"path": "a..b"}]}')
	echo "$r" | grep -q '"calls":\[\[4,false\]\]' || fail "missing object: $r"
	echo "$r" | grep -q 'unexpected.*atoffset1' || fail "path errors not sent with a failure: $r"
	for bad in '{"calls": [{"object": "test", "method": "get", "paths": "a"}]}' '{"calls": []}' \
		'{"calls": [5]}' '{"object": "test", "method": "get", "paths": []}'; do
		r=$(u call collectd.ubus read "$bad")
		echo "$r" | grep -q 'Invalid argument' || fail "not refused: $bad: $r"
	done
	# A slow call beside a fast one, default wait (2 s): answered at the
	# deadline with the fast call's values; rpcd answers others meanwhile.
	a=$(date +%s%N)
	rd "$slow3, {\"object\": \"fast\", \"method\": \"get\", \"paths\": [$free]}" >"$dir/slow.out" &
	slow=$!
	sleep 0.5
	b=$(date +%s%N)
	rd "$names" >/dev/null
	c=$(date +%s%N)
	[ $(((c - b) / 1000000)) -lt 500 ] || fail "rpcd blocked by a slow call: $(((c - b) / 1000000)) ms"
	wait "$slow"
	d=$(date +%s%N)
	[ "$(cat "$dir/slow.out")" = '{"values":[[1,"q","free",4096]],"calls":[[7,false],[0,false]]}' ] ||
		fail "slow beside fast: $(cat "$dir/slow.out")"
	t=$(((d - a) / 1000000))
	[ "$t" -ge 1800 ] && [ "$t" -lt 2500 ] || fail "deadline answer after $t ms, want ~1900"
	sleep 1.5
	# The reply that came too late is kept for the next read, marked late.
	r=$(rd "$slow3")
	[ "$r" = '{"values":[[0,"q","",1234]],"calls":[[0,true]]}' ] || fail "late reply: $r"
	r=$(rd '{"object": "test", "method": "slow", "args": {"ms": 1000}, "paths": ['"$up"']}' ', "wait": 5000')
	[ "$r" = '{"values":[[0,"q","",1234]],"calls":[[0,false]]}' ] || fail "slow read within its wait: $r"
}

# bad CONF_BODY PATTERN: collectd -T must log an ERROR matching PATTERN.
bad() {
	write_conf "$1"
	: >"$dir/collectd.log"
	"$tree/collectd" -T -C "$dir/collectd.conf" >"$dir/t.out" 2>&1
	grep -q "\[error\] ubus plugin: .*$2" "$dir/collectd.log" ||
		fail "no error matching '$2' for: $(echo "$1" | tr -s ' \n' ' ')"
	# The one query is gone, at config or at the first read: said once.
	[ "$(log_count warning 'no valid <Query> configured')" = 1 ] ||
		fail "no 'no valid <Query>' warning for: $(echo "$1" | tr -s ' \n' ' ')"
}

case_bad_config() {
	# Path mistakes are reported by rpcd at the first read.
	start_ubusd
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
	# A method that changes the system is refused by rpcd, never called.
	bad '  <Query "q">
    Object "test"
    Method "reboot"
    <Value>
      Path "x"
      Type "gauge"
    </Value>
  </Query>' 'calling test reboot is refused: it may change the system'
	bad "$q
    <Value>
      Path \"[\\\"a\"
      Type \"gauge\"
    </Value>
  </Query>" 'unexpected "\[" at offset 0'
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
      Path \"*.x\"
      Type \"gauge\"
      Map \"names.name\"
    </Value>
  </Query>" 'unknown option "Map" in <Value>; mark the'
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
      Path \"x..y\"
      Type \"gauge\"
    </Value>
  </Query>" 'below the query.s Path "\*"): unexpected "\." at offset 1'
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
    Colour \"red\"
    <Value>
      Path \"x\"
      Type \"gauge\"
    </Value>
  </Query>" 'Colour'
}

all="rpcd_methods rpcd_late rpcd_restart basic args brackets map shared_call one_read shared_slow object_missing object_restart ubusd_restart ubusd_late timeout slow_no_hammer reply_changes object_flapping ubusd_killed_mid_call ubusd_frozen bad_config"
[ ! -x "$tree/collectd" ] || [ ! -f "$tree/.libs/ubus.so" ] && {
	echo "integration: CANNOT TEST: build with tools/host-collectd.sh first"
	exit 1
}
trap 'stop_all' 0 INT TERM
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
