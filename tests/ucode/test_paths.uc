// SPDX-License-Identifier: MIT
// Path syntax: keys joined with dots, or a JSON list of keys.
'use strict';

import { parse, prepare } from 'collectd.ubus';

// The steps of a parsed path: "*" for any, else the key.
function shown(r) {
	return r.error ?? map(r.steps, (s) => s.key);
}

function ok(path, wildcards, steps) {
	let r = parse(path);
	eq(`parse ${path}`, shown(r), steps);
	eq(`wildcards ${path}`, length(filter(r.steps ?? [], (s) => s.kind == 'any')), wildcards);
}

function bad(path, error) {
	eq(`error ${path}`, parse(path).error, error);
}

function marks(path, want) {
	let r = parse(path);
	eq(`marks ${path}`, r.error ?? map(r.steps, (s) => s.mark ?? '-'), want);
}

// Dot form.
ok('memory.free', 0, [ 'memory', 'free' ]);
ok('uptime', 0, [ 'uptime' ]);
ok('*.load', 1, [ '*', 'load' ]);
ok('clients.0.signal', 0, [ 'clients', '0', 'signal' ]);
ok('aa:bb:cc.roam-state-machine.kick-count', 0, [ 'aa:bb:cc', 'roam-state-machine', 'kick-count' ]);
ok('a\'b.c"d', 0, [ 'a\'b', 'c"d' ]);
ok('a*.*b', 0, [ 'a*', '*b' ]);
ok('@', 0, [ '@' ]);
ok('@foo.$bar', 0, [ '@foo', '$bar' ]);
ok('*.*.signal', 2, [ '*', '*', 'signal' ]);

// JSON list form: keys taken as written, numbers as list entries.
ok('["hostapd.phy1-ap0", "*", "signal"]', 1, [ 'hostapd.phy1-ap0', '*', 'signal' ]);
ok('["ipv4-address", 0, "address"]', 0, [ 'ipv4-address', '0', 'address' ]);
ok('["a{b", "c]", ""]', 0, [ 'a{b', 'c]', '' ]);
ok('["a\\"b", "\\u00e9"]', 0, [ 'a"b', 'é' ]);
let long = join('', map([ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 ], () => 'kkkkkkkk'));
ok(`["${long}"]`, 0, [ long ]);

// Errors.
bad('', 'empty path');
bad('[]', 'empty path');
bad('a..b', 'empty key, or text right after a mark');
bad('.a', 'empty key, or text right after a mark');
bad('a.', 'empty key, or text right after a mark');
bad('@.memory.free', 'no "@" or "$" prefix: start with the first key');
bad('$[0]', 'no "@" or "$" prefix: start with the first key');
bad('a[0]', 'key "a[0]": "[", "]", "{" and "}" only in the JSON list form, or as *{query.lookup}');
bad('["a"', 'not a JSON list of keys: Failed to parse JSON string: unexpected end of data');
bad('["a", -1]', 'not a JSON list of keys: only strings and indexes');
bad('[{"a": 1}]', 'not a JSON list of keys: only strings and indexes');

// Marks.
ok('*.*{names.name}.signal', 2, [ '*', '*', 'signal' ]);
marks('*.*{names.name}.signal', [ '-', 'names.name', '-' ]);
marks('*{a.b}.*{c.d}', [ 'a.b', 'c.d' ]);
marks('*{a.b.c}', [ 'a.b.c' ]);
marks('["x", "*{q.l}", "y"]', [ '-', 'q.l', '-' ]);
bad('*{names.name', 'key "*{names": "[", "]", "{" and "}" only in the JSON list form, or as *{query.lookup}');
bad('*{}', 'mark "*{}" must be *{query.lookup}');
bad('*{names}', 'mark "*{names}" must be *{query.lookup}');
bad('*{.x}', 'mark "*{.x}" must be *{query.lookup}');
bad('*{x.}', 'mark "*{x.}" must be *{query.lookup}');
bad('signal{a.b}', 'key "signal{a": "[", "]", "{" and "}" only in the JSON list form, or as *{query.lookup}');
bad('*{a.b}x', 'empty key, or text right after a mark');

// prepare(): errors as the plugin logs them for the query.
let known = { 'names.name': true, 'a.b.c': true };
function error(e) {
	return prepare(e, known).error;
}
eq('error: path', error({ path: 'a..b' }), 'invalid Path "a..b": empty key, or text right after a mark');
eq('error: leaf', error({ root: '*', path: '@.x' }),
	'invalid Path "@.x" (below the query\'s Path "*"): no "@" or "$" prefix: start with the first key');
eq('error: root', error({ root: '[', path: 'x' }),
	'invalid Path "[": not a JSON list of keys: Failed to parse JSON string: unexpected end of data');
eq('root and leaf', prepare({ root: '*{names.name}', path: '["a.b"]', base: 'q', type: 'gauge' }, known).steps[1].key, 'a.b');
eq('error: no path', error({}), '<Value> needs a Path');
eq('error: path not a string', error({ path: 5 }), 'invalid path: not a string');
eq('error: root not a string', error({ root: [ 'a' ], path: 'x' }), 'invalid root: not a string');
eq('error: unknown mark', error({ path: '*{nosuch.name}.x' }),
	'mark {nosuch.name}: no query "nosuch" with a lookup <Value name>');
eq('mark split at its last dot', error({ path: '*{a.b.c}.x' }), null);
eq('error: lookup with two *', error({ path: '*.*.name', lookup: 'names.name' }),
	'<Value "name">: its Path needs exactly one "*", for the keys to look up');
eq('error: lookup without *', error({ path: 'name', lookup: 'names.name' }),
	'<Value "name">: its Path needs exactly one "*", for the keys to look up');
eq('error: lookup with a mark', error({ path: '*{a.b.c}', lookup: 'names.name' }),
	'<Value "name">: a lookup Path cannot hold marks');
eq('lookup', prepare({ path: '*.name', lookup: 'names.name' }, known).lookup, 'names.name');
