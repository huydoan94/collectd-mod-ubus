// SPDX-License-Identifier: MIT
// Walking replies, lookups and marks.
'use strict';

import { prepare, apply } from 'collectd.ubus';

// Entries as the plugin sends them: a string is a value path of query "q"
// with type "gauge".
let known = { 'names.name': true, 'other.name': true, 'q.name': true };
function prep(list) {
	return map(list, (e) => {
		if (type(e) == 'string')
			e = { path: e };
		if (e.lookup == null)
			e = { base: 'q', type: 'gauge', ...e };
		let p = prepare(e, known);
		if (p.error)
			fail(`prepare ${e.path}: ${p.error}`);
		return p;
	});
}

let usteer = {
	'hostapd.phy0-ap0': {
		'aa:bb:cc:dd:ee:04': { signal: -26, btm: true, name: 'x', measurements: [] },
	},
	'hostapd.phy1-ap0': {
		'aa:bb:cc:dd:ee:01': { signal: -61, btm: false, measurements: [ { rssi: -55 }, { rssi: -60 } ] },
		'aa:bb:cc:dd:ee:02': { signal: -70.5, measurements: [ { rssi: -72 } ] },
	},
};
let hints = {
	'AA:BB:CC:DD:EE:01': { name: 'phone-1.lan', ipaddrs: [ '192.0.2.10' ] },
	'AA:BB:CC:DD:EE:02': { ipaddrs: [ '192.0.2.11' ] },
	'AA:BB:CC:DD:EE:03': { name: '' },
	'aa:bb:cc:dd:ee:01': { name: 'second-entry.lan' },
	'AA:BB:CC:DD:EE:04': { name: 4 },
};

let t = {};
eq('wildcards', apply(usteer, prep([ '*.*.signal' ]), t), [
	[ 0, 'q-hostapd.phy0-ap0-aa_bb_cc_dd_ee_04', 'signal', -26 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'signal', -61 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02', 'signal', -70.5 ],
]);
eq('brackets, index, booleans, strings skipped', apply(usteer, prep([
	'["hostapd.phy1-ap0"]["aa:bb:cc:dd:ee:01"].measurements[1].rssi',
	'*.*.btm',
	'*.*.name',
	'*.*.measurements.0.rssi',
	'nope.x',
]), t), [
	[ 0, 'q', 'rssi', -60 ],
	[ 1, 'q-hostapd.phy0-ap0-aa_bb_cc_dd_ee_04', 'btm', 1 ],
	[ 1, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'btm', 0 ],
	[ 3, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'rssi', -55 ],
	[ 3, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02', 'rssi', -72 ],
]);
eq('array wildcard keys', apply(usteer, prep([ '*.*.measurements[*].rssi' ]), t), [
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01-0', 'rssi', -55 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01-1', 'rssi', -60 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02-0', 'rssi', -72 ],
]);
eq('root and leaf', apply(usteer, prep([ { root: '*.*', path: 'signal' }, { root: '@["hostapd.phy0-ap0"].*.signal' } ]), t), [
	[ 0, 'q-hostapd.phy0-ap0-aa_bb_cc_dd_ee_04', 'signal', -26 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'signal', -61 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02', 'signal', -70.5 ],
	[ 1, 'q-aa_bb_cc_dd_ee_04', 'signal', -26 ],
]);
eq('a null entry is skipped', apply({ x: 1 }, [ null, ...prep([ 'x' ]) ], t), [ [ 1, 'q', 'x', 1 ] ]);

// Names: TypeInstance, base and keys sanitised; the default type instance
// is the last key that is not "*", unless it repeats the type.
let sys = { load: [ 1, 2 ], memory: { free: 5 }, 'a b': { 'é': 3 } };
eq('names', apply(sys, prep([
	'load[1]',
	{ path: 'memory.free', type: 'memory' },
	{ path: 'memory.free', type: 'free' },
	{ path: 'load[*]' },
	{ path: '*.*', base: 'my query', ti: 'x y' },
]), t), [
	[ 0, 'q', '1', 2 ],
	[ 1, 'q', 'free', 5 ],
	[ 2, 'q', '', 5 ],
	[ 3, 'q-0', 'load', 1 ],
	[ 3, 'q-1', 'load', 2 ],
	[ 4, 'my_query-load-0', 'x_y', 1 ],
	[ 4, 'my_query-load-1', 'x_y', 2 ],
	[ 4, 'my_query-memory-free', 'x_y', 5 ],
	[ 4, 'my_query-a_b-__', 'x_y', 3 ],
]);

// A lookup fills its table and returns nothing; first entry wins, keys
// compare ignoring case, empty and non-text names are skipped.
let tables = {};
eq('lookup returns nothing', apply(hints, prep([ { path: '*.name', lookup: 'names.name' } ]), tables), []);
eq('lookup table', tables['names.name'], { 'aa:bb:cc:dd:ee:01': 'phone-1.lan' });

eq('marks rename', apply(usteer, prep([ '*.*{names.name}.signal' ]), tables), [
	[ 0, 'q-hostapd.phy0-ap0-aa_bb_cc_dd_ee_04', 'signal', -26 ],
	[ 0, 'q-hostapd.phy1-ap0-phone-1.lan', 'signal', -61 ],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02', 'signal', -70.5 ],
]);
eq('mark on the first *, no name there', apply(usteer, prep([ '*{names.name}.*.signal' ]), tables)[1],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'signal', -61 ]);
eq('mark before an index *', apply(usteer, prep([ '*.*{names.name}.measurements[*].rssi' ]), tables)[0],
	[ 0, 'q-hostapd.phy1-ap0-phone-1.lan-0', 'rssi', -55 ]);
eq('empty table keeps keys', apply(usteer, prep([ '*.*{other.name}.signal' ]), tables)[1],
	[ 0, 'q-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'signal', -61 ]);

// A lookup earlier in the same reply already names later paths.
let both = { 'aa:bb:cc:dd:ee:09': { name: 'tv lan', signal: -40 } };
let fresh = {};
eq('lookup then mark in one reply', apply(both, prep([ { path: '*.name', lookup: 'q.name' }, '*{q.name}.signal' ]), fresh),
	[ [ 1, 'q-tv_lan', 'signal', -40 ] ]);
eq('a new reply replaces the table', (apply({}, prep([ { path: '*.name', lookup: 'q.name' } ]), fresh), fresh['q.name']), {});
eq('huge index matches nothing', apply({ a: [ 1, 2 ] }, prep([ 'a[99999999999999999999]' ]), {}), []);

// Lookups are applied before values, wherever they are listed.
let late_lookup = {};
eq('lookup listed after the value', apply(both, prep([ '*{q.name}.signal', { path: '*.name', lookup: 'q.name' } ]), late_lookup),
	[ [ 0, 'q-tv_lan', 'signal', -40 ] ]);

// Paths below one root: walked once, values still in path order, each
// path with its own base; a leaf "*" and a mark below the root.
let shared = prep([
	{ root: '*.*{names.name}', path: 'signal' },
	{ root: '*.*{names.name}', path: 'measurements[*].rssi', base: 'lm' },
	{ root: '*.*{names.name}', path: 'measurements[0].rssi', base: 'first' },
	{ root: '*', path: '*.signal', base: 'other' }
]);
let got = apply(usteer, shared, tables);
eq('path order kept', map(got, (v) => v[0]), [ 0, 0, 0, 1, 1, 1, 2, 2, 3, 3, 3 ]);
eq('root named once, leaf * after it', got[3], [ 1, 'lm-hostapd.phy1-ap0-phone-1.lan-0', 'rssi', -55 ]);
eq('plain path through a list index', got[6], [ 2, 'first-hostapd.phy1-ap0-phone-1.lan', 'rssi', -55 ]);
eq('another root', got[9], [ 3, 'other-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01', 'signal', -61 ]);
eq('plain path missing or not a number', apply({ a: { b: 'x' }, c: [ 1 ] },
	prep([ 'a.b', 'a.z', 'c.0', 'c[5]', 'c.k', 'a.b.c' ]), {}), [ [ 2, 'q', '0', 1 ] ]);
eq('a key of digits is a table key in an object', apply({ m: { '7': 2 } }, prep([ 'm.7' ]), {}), [ [ 0, 'q', '7', 2 ] ]);
