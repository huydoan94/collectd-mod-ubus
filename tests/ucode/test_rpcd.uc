// SPDX-License-Identifier: MIT
// The rpcd script's read method, with a stand-in ubus module
// (stub/ubus.uc) and a clock the test moves. exit() paths (caller and
// argument checks) are left to the integration test.
'use strict';

import { apply } from 'collectd.ubus';

let dir = match(sourcepath(), /^(.*)\/[^\/]+$/)[1];
let script = dir + '/../../ucode/rpcd/collectd-ubus';

// rpcd's globals, and a clock the test moves: ucode looks globals up in
// the scope of the running call, so the script is entered through call().
let now = 5000;
let scope = proto({ clock: () => [ int(now / 1000), (now % 1000) * 1000000 ] }, global);
for (let name, code in { OK: 0, INVALID_ARGUMENT: 2, NOT_FOUND: 4, PERMISSION_DENIED: 6,
                         TIMEOUT: 7, UNKNOWN_ERROR: 9, CONNECTION_FAILED: 10 })
	scope['UBUS_STATUS_' + name] = code;
let status = (name) => scope['UBUS_STATUS_' + name];

// fails: codes the next defer() calls fail with, in order; down: connect()
// fails.
function fake() {
	let f = { sockets: [], defers: [], fails: [], down: false, err: 0 };
	f.connect = function(socket) {
		push(f.sockets, socket);
		if (f.down) {
			f.err = status('CONNECTION_FAILED');
			return null;
		}
		return {
			defer: function(object, method, args, done) {
				if (length(f.fails)) {
					f.err = shift(f.fails);
					return null;
				}
				push(f.defers, { object, method, args, done: (code, reply) => call(done, null, scope, code, reply) });
				return {};
			}
		};
	};
	f.error = () => f.err;
	return global.fake_ubus = f;
}

// A fresh copy of the script: its connection, calls and caches start empty.
function load() {
	let fn = loadfile(script, {
		raw_mode: true,
		module_search_path: [ dir + '/stub/*.uc', dir + '/../../ucode/*.uc' ]
	});
	let handler = call(fn, null, scope)['collectd.ubus'].read.call;
	return (r) => call(handler, null, scope, r);
}

function request(args) {
	let r = { args, info: { acl: { user: 'root', group: 'root' } }, replies: [], deferred: 0 };
	r.reply = (data, code) => push(r.replies, [ data, code ]);
	r.defer = () => ++r.deferred;
	return r;
}

let x = { base: 'q', type: 'gauge', path: 'x' };
let args = (more) => ({ object: 'o', method: 'm', paths: [ x ], wait: 400, ...(more ?? {}) });

// Answered within the wait: deferred, then replied with the values; the
// connection is made once and kept.
let f = fake(), read = load(), r = request(args({ args: { n: 1 } }));
eq('deferred', read(r), 1);
eq('call', [ f.defers[0].object, f.defers[0].method, f.defers[0].args ], [ 'o', 'm', { n: 1 } ]);
eq('socket from UBUS_SOCKET', f.sockets, [ getenv('UBUS_SOCKET') ]);
now += 299;
f.defers[0].done(0, { x: 1 });
eq('answered', r.replies, [ [ { values: [ [ 0, 'q', 'x', 1 ] ] }, 0 ] ]);
r = request(args({ args: { n: 1 } }));
read(r);
eq('one connection', length(f.sockets), 1);
f.defers[1].done(0, { x: 2 });
eq('next call', r.replies[0][0].values[0][3], 2);

// No args: an empty object; the default wait is 2000 ms, answered 100 ms
// early.
r = request({ object: 'o', method: 'm', paths: [ x ] });
read(r);
eq('no args', f.defers[2].args, {});
now += 1900;
f.defers[2].done(0, { x: 3 });
eq('default wait', r.replies[0][1], 0);
r = request({ object: 'o', method: 'm', paths: [ x ], wait: 'soon' });
read(r);
now += 1901;
f.defers[3].done(0, { x: 4 });
eq('wait not an int: default, then too late', r.replies, [ [ null, status('TIMEOUT') ] ]);
eq('late kept', read(request({ object: 'o', method: 'm', paths: [ x ] })),
   { values: [ [ 0, 'q', 'x', 4 ] ], late: true });

// A call fails: its status, with the path errors.
f = fake(); read = load();
r = request(args({ paths: [ x, 'not an object', { path: '' } ] }));
read(r);
f.defers[0].done(status('INVALID_ARGUMENT'), null);
eq('failed call', r.replies, [ [ { errors: [ [ 1, 'invalid path entry' ],
                                            [ 2, 'invalid Path "": empty path' ] ] },
                                 status('INVALID_ARGUMENT') ] ]);
r = request(args());
read(r);
f.defers[1].done(status('UNKNOWN_ERROR'), null);
eq('failed call, no path errors', r.replies, [ [ null, status('UNKNOWN_ERROR') ] ]);

// Path errors go along with values; prepared paths are reused.
r = request(args({ paths: [ x, { path: 'a..b' }, x ] }));
read(r);
f.defers[2].done(0, { x: 7 });
eq('values and errors', r.replies[0][0], {
	values: [ [ 0, 'q', 'x', 7 ], [ 2, 'q', 'x', 7 ] ],
	errors: [ [ 1, 'invalid Path "a..b": unexpected "." at offset 1' ] ]
});
let many = [];
for (let i = 0; i < 1100; i++)
	push(many, { base: 'q', type: 'gauge', path: `k${i}` });
for (let round in [ 1, 2 ]) {
	r = request(args({ paths: many }));
	read(r);
	f.defers[length(f.defers) - 1].done(0, { k1099: round });
	eq(`past the cache size, round ${round}`, r.replies[0][0].values, [ [ 1099, 'q', 'k1099', round ] ]);
}

// Too late: the waiter gets TIMEOUT, the reply goes to the next read
// without a new call.
f = fake(); read = load();
r = request(args());
read(r);
now += 301;
f.defers[0].done(0, { x: 8 });
eq('waiter timed out', r.replies, [ [ null, status('TIMEOUT') ] ]);
r = request(args({ paths: [ x, { path: '.' } ] }));
eq('late reply', read(r), { values: [ [ 0, 'q', 'x', 8 ] ],
                            errors: [ [ 1, 'invalid Path ".": unexpected "." at offset 0' ] ],
                            late: true });
eq('no call for the late reply', length(f.defers), 1);
r = request(args());
read(r);
eq('then a new call', length(f.defers), 2);
now += 500;
f.defers[1].done(status('NOT_FOUND'), null);
r = request(args());
read(r);
eq('late failure', r.replies, [ [ null, status('NOT_FOUND') ] ]);

// A read while the call runs joins it: the earlier waiter gets TIMEOUT and
// the new one the reply, marked late.
f = fake(); read = load();
let first = request(args()), second = request(args());
read(first);
now += 1000;
eq('joined', read(second), 1);
eq('one call', length(f.defers), 1);
eq('first given up', first.replies, [ [ null, status('TIMEOUT') ] ]);
f.defers[0].done(0, { x: 9 });
eq('second answered, late', second.replies, [ [ { values: [ [ 0, 'q', 'x', 9 ] ], late: true }, 0 ] ]);

// Calls are told apart by object, method and args.
f = fake(); read = load();
let a = request(args({ args: { n: 1 } })), b = request(args({ args: { n: 2 } })), c = request(args({ method: 'n' }));
read(a); read(b); read(c);
eq('three calls', length(f.defers), 3);
f.defers[1].done(0, { x: 2 });
eq('b answered alone', [ length(a.replies), length(b.replies), length(c.replies) ], [ 0, 1, 0 ]);

// Lookups: the table from one read names the next read's values.
f = fake(); read = load();
let lookups = [ 'names.name' ];
let entries = [ { lookup: 'names.name', path: '*.name' }, { base: 'q', type: 'gauge', path: '*{names.name}.v' } ];
r = request(args({ paths: entries, lookups }));
read(r);
f.defers[0].done(0, { AA: { name: 'tv', v: 1 } });
eq('named in the same reply', r.replies[0][0].values, [ [ 1, 'q-tv', 'v', 1 ] ]);
r = request(args({ paths: [ entries[1] ], lookups }));
read(r);
f.defers[1].done(0, { aa: { v: 2 } });
eq('named from the earlier table', r.replies[0][0].values, [ [ 0, 'q-tv', 'v', 2 ] ]);
r = request(args({ paths: [ entries[1] ] }));
read(r);
f.defers[2].done(0, { aa: { v: 3 } });
eq('mark without the lookup listed', r.replies[0][0], { values: [], errors: [ [ 0, 'mark {names.name}: no query "names" with a lookup <Value name>' ] ] });

// Start failures: the object is missing, or the connection is down.
f = fake(); read = load();
push(f.fails, status('NOT_FOUND'));
r = request(args({ paths: [ 'bad' ] }));
read(r);
eq('object missing', r.replies, [ [ { errors: [ [ 0, 'invalid path entry' ] ] }, status('NOT_FOUND') ] ]);
eq('no reconnect for a missing object', length(f.sockets), 1);
push(f.fails, 0, 0);
r = request(args());
read(r);
eq('no code: NOT_FOUND', r.replies, [ [ null, status('NOT_FOUND') ] ]);
eq('no code: one reconnect', length(f.sockets), 2);

// ubusd restarted: the old connection fails, a new one is made once.
push(f.fails, status('CONNECTION_FAILED'));
r = request(args());
eq('reconnected', read(r), 1);
eq('new socket', length(f.sockets), 3);
f.defers[0].done(0, { x: 5 });
eq('answered after reconnect', r.replies[0][1], 0);
push(f.fails, status('CONNECTION_FAILED'), status('CONNECTION_FAILED'));
r = request(args());
read(r);
eq('reconnect fails too', r.replies, [ [ null, status('CONNECTION_FAILED') ] ]);

// ubusd down: no connection; the next read tries again.
f = fake(); read = load();
f.down = true;
r = request(args());
read(r);
eq('ubusd down', r.replies, [ [ null, status('CONNECTION_FAILED') ] ]);
f.down = false;
r = request(args());
eq('ubusd back', read(r), 1);
eq('connected again', length(f.sockets), 2);

// apply() is the module's; this checks only that it is the one used above.
eq('module apply', apply({ x: 1 }, [ null ], {}), []);

delete global.fake_ubus;
