// SPDX-License-Identifier: MIT
// Path syntax: jsonfilter's, plus marks.
'use strict';

import { parse, prepare } from 'collectd.ubus';

// The keys of a parsed path ("*" for any), or its error.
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
ok('a]b.c\'d"e', 0, [ 'a]b', 'c\'d"e' ]);
ok('a*.*b', 0, [ 'a*', '*b' ]);
ok('@', 0, [ '@' ]);
ok('@foo.$bar', 0, [ '@foo', '$bar' ]);
ok('*.*.signal', 2, [ '*', '*', 'signal' ]);

// jsonfilter form.
ok('@.memory.free', 0, [ 'memory', 'free' ]);
ok('$.memory.free', 0, [ 'memory', 'free' ]);
ok('@["hostapd.phy1-ap0"][*].signal', 1, [ 'hostapd.phy1-ap0', '*', 'signal' ]);
ok('["hostapd.phy1-ap0"].*.signal', 1, [ 'hostapd.phy1-ap0', '*', 'signal' ]);
ok('clients[0].signal', 0, [ 'clients', '0', 'signal' ]);
ok("a['b.c']['d']", 0, [ 'a', 'b.c', 'd' ]);
ok('@.a["b"][12][*]', 1, [ 'a', 'b', '12', '*' ]);
ok("@['ipv4-address'][0].address", 0, [ 'ipv4-address', '0', 'address' ]);
ok('["*"]', 0, [ '*' ]);	// a key named "*", not a wildcard
ok('[""]', 0, [ '' ]);
ok('[*][*][*]', 3, [ '*', '*', '*' ]);

// Double-quoted keys are JSON strings.
ok('["a\\"b"]', 0, [ 'a"b' ]);
ok('["\\\\"]', 0, [ '\\' ]);
ok('["\\u00e9"]', 0, [ 'é' ]);
let long = join('', map([ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 ], () => 'kkkkkkkk'));
ok(`["${long}"]`, 0, [ long ]);

// Errors.
bad('', 'empty path');
bad('a..b', 'unexpected "." at offset 1');
bad('.a', 'unexpected "." at offset 0');
bad('a.', 'unexpected "." at offset 1');
bad('@.', 'unexpected "." at offset 1');
bad('a.[0]', 'unexpected "." at offset 1');
bad('["a', 'unexpected "[" at offset 0');
bad('["a"', 'unexpected "[" at offset 0');
bad('["\\x41"]', 'unexpected "[" at offset 0');	// not a JSON escape
bad("['it\\'s']", 'unexpected "[" at offset 0');	// no escapes in single quotes
bad('[]', 'unexpected "[" at offset 0');
bad('["a","b"]', 'unexpected "[" at offset 0');
bad('@[@.x>1]', 'unexpected "[" at offset 1');
bad('[-1]', 'unexpected "[" at offset 0');
bad('[ 0 ]', 'unexpected "[" at offset 0');
bad('["a"]x', 'unexpected "x" at offset 5');

// Marks.
ok('*.*{names.name}.signal', 2, [ '*', '*', 'signal' ]);
marks('*.*{names.name}.signal', [ '-', 'names.name', '-' ]);
marks('[*]{a.b}', [ 'a.b' ]);
marks('*{a.b}.*{c.d}', [ 'a.b', 'c.d' ]);
marks('*{a.b.c}', [ 'a.b.c' ]);
marks('@["x"][*]{q.l}.y', [ '-', 'q.l', '-' ]);
ok('["a{b"]', 0, [ 'a{b' ]);
ok('a}b', 0, [ 'a}b' ]);
bad('*{names.name', 'unexpected "{" at offset 1');
bad('*{}', 'mark must be "query.lookup" at offset 1');
bad('*{names}', 'mark must be "query.lookup" at offset 1');
bad('*{.x}', 'mark must be "query.lookup" at offset 1');
bad('*{x.}', 'mark must be "query.lookup" at offset 1');
bad('signal{a.b}', 'a mark needs a "*" before it at offset 6');
bad('["*"]{a.b}', 'a mark needs a "*" before it at offset 5');
bad('{a.b}', 'a mark needs a "*" before it at offset 0');
bad('*{a.b}{c.d}', 'a mark needs a "*" before it at offset 6');
bad('*{a.b}x', 'unexpected "x" at offset 6');

// prepare(): errors as the plugin logs them for the query.
let known = { 'names.name': true, 'a.b.c': true };
function error(e) {
	return prepare(e, known).error;
}
eq('error: path', error({ path: 'a..b' }), 'invalid Path "a..b": unexpected "." at offset 1');
eq('error: leaf', error({ root: '*', path: 'x..y' }),
	'invalid Path "x..y" (below the query\'s Path "*"): unexpected "." at offset 1');
eq('error: root', error({ root: '[', path: 'x' }), 'invalid Path "[": unexpected "[" at offset 0');
eq('root and leaf', prepare({ root: '@[*]{names.name}', path: '["a.b"]', base: 'q', type: 'gauge' }, known).steps[1].key, 'a.b');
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
