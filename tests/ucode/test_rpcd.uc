// SPDX-License-Identifier: MIT
// The rpcd script's read method, with stand-in ubus and uloop modules
// (stub/). exit() paths (caller and argument checks) are left to the
// integration test.
'use strict';

let dir = match(sourcepath(), /^(.*)\/[^\/]+$/)[1];
let script = dir + '/../../ucode/rpcd/collectd-ubus';

// rpcd's globals: ucode looks globals up in the scope of the running call,
// so the script is entered through call().
let scope = proto({}, global);
for (let name, code in { OK: 0, INVALID_ARGUMENT: 2, NOT_FOUND: 4, NO_DATA: 5,
                         PERMISSION_DENIED: 6, TIMEOUT: 7, UNKNOWN_ERROR: 9,
                         CONNECTION_FAILED: 10 })
	scope['UBUS_STATUS_' + name] = code;
let status = (name) => scope['UBUS_STATUS_' + name];

// A callback as the ubus and uloop modules run it: an exception goes to
// the script's guard, if it set one.
function guarded(handler, cb, ...args) {
	try {
		call(cb, null, scope, ...args);
	} catch (e) {
		if (handler == null)
			die(e);
		call(handler, null, scope, e);
	}
}

// fails: codes the next defer() calls fail with, in order; down: connect()
// fails. defers: the calls made, each with done(code, reply).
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
				push(f.defers, { object, method, args,
					done: (code, reply) => guarded(f.guard, done, code, reply) });
				// Replies that arrive while defer() looks the next object up.
				f.during?.();
				return {};
			}
		};
	};
	f.error = () => f.err;
	global.fake_uloop = { timers: [] };
	global.fake_log = [];
	return global.fake_ubus = f;
}

// The last timer the script set, fired.
function fire() {
	let t = global.fake_uloop.timers[length(global.fake_uloop.timers) - 1];
	if (!t.cancelled)
		guarded(global.fake_uloop.guard, t.cb);
	return t;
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

let x = (base) => ({ base: base ?? 'q', type: 'gauge', path: 'x' });
let usteer = (more) => ({ object: 'usteer', method: 'get', paths: [ x() ], ...(more ?? {}) });
let hints = { object: 'hints', method: 'get', paths: [ { lookup: 'n.name', path: '*.name' } ] };
let read_args = (calls, more) => ({ calls, lookups: [ 'n.name' ], wait: 400, ...(more ?? {}) });

// One call answered within the wait: one reply with its values and status;
// the timer is cancelled; the connection is kept.
let f = fake(), read = load(), r = request(read_args([ usteer({ args: { n: 1 } }) ]));
eq('deferred', read(r), 1);
eq('call', [ f.defers[0].object, f.defers[0].method, f.defers[0].args ], [ 'usteer', 'get', { n: 1 } ]);
eq('socket from UBUS_SOCKET', f.sockets, [ getenv('UBUS_SOCKET') ]);
eq('timer: 100 ms before the wait', global.fake_uloop.timers[0].ms, 300);
f.defers[0].done(0, { x: 1 });
eq('answered', r.replies, [ [ { values: [ [ 0, 'q', 'x', 1 ] ], calls: [ [ 0, false ] ] }, 0 ] ]);
eq('timer cancelled', global.fake_uloop.timers[0].cancelled, true);
fire();
eq('a cancelled timer answers nothing more', length(r.replies), 1);
r = request(read_args([ usteer() ], { wait: null }));
read(r);
eq('one connection', length(f.sockets), 1);
eq('no args: an empty object', f.defers[1].args, {});
eq('default wait 2000 ms', global.fake_uloop.timers[1].ms, 1900);
r = request(read_args([ usteer() ], { wait: 100 }));
f.defers[1].done(0, { x: 2 });
read(r);
eq('short wait: a quarter earlier', global.fake_uloop.timers[2].ms, 75);
f.defers[2].done(0, { x: 2 });

// Two calls in one read: one reply when both are done; path indexes count
// across calls; a lookup names values of the same read even when its call
// answers last.
f = fake(); read = load();
let named = { base: 'q', type: 'gauge', path: '*{n.name}.v' };
r = request(read_args([ hints, usteer({ paths: [ x(), named ] }) ]));
read(r);
eq('two calls', map(f.defers, (d) => d.object), [ 'hints', 'usteer' ]);
f.defers[1].done(0, { x: 3, AA: { v: 4 } });
eq('waits for the other', length(r.replies), 0);
f.defers[0].done(0, { aa: { name: 'tv' } });
eq('both', r.replies, [ [ { values: [ [ 1, 'q', 'x', 3 ], [ 2, 'q-tv', 'v', 4 ] ],
                            calls: [ [ 0, false ], [ 0, false ] ] }, 0 ] ]);

// Path errors, numbered across calls, go with the values and with failed
// calls.
r = request(read_args([ usteer({ paths: [ x(), 'not an object' ] }),
                        { object: 'o', method: 'm', paths: [ { path: 'a..b' }, x('o') ] } ]));
read(r);
f.defers[2].done(0, { x: 5 });
f.defers[3].done(status('INVALID_ARGUMENT'), null);
eq('errors across calls', r.replies, [ [ {
	values: [ [ 0, 'q', 'x', 5 ] ],
	calls: [ [ 0, false ], [ status('INVALID_ARGUMENT'), false ] ],
	errors: [ [ 1, 'invalid path entry' ], [ 2, 'invalid Path "a..b": unexpected "." at offset 1' ] ]
}, 0 ] ]);
let many = [];
for (let i = 0; i < 1100; i++)
	push(many, { base: 'q', type: 'gauge', path: `k${i}` });
for (let round in [ 1, 2 ]) {
	r = request(read_args([ usteer({ paths: many }) ]));
	read(r);
	f.defers[length(f.defers) - 1].done(0, { k1099: round });
	eq(`past the prepared cache's size, round ${round}`, r.replies[0][0].values, [ [ 1099, 'q', 'k1099', round ] ]);
}

// A slow call: at the deadline the read gets the other call's values and
// TIMEOUT for it; its reply, when it comes, goes to the next read (late)
// without a new call; then a new call.
f = fake(); read = load();
r = request(read_args([ hints, usteer() ]));
read(r);
f.defers[0].done(0, { aa: { name: 'tv' } });
fire();
eq('deadline', r.replies, [ [ { values: [], calls: [ [ 0, false ], [ status('TIMEOUT'), false ] ] }, 0 ] ]);
f.defers[1].done(0, { x: 6 });
eq('nothing more to that read', length(r.replies), 1);
r = request(read_args([ hints, usteer() ]));
read(r);
eq('only hints called again', map(f.defers, (d) => d.object), [ 'hints', 'usteer', 'hints' ]);
f.defers[2].done(0, {});
eq('kept reply, late', r.replies[0][0], { values: [ [ 1, 'q', 'x', 6 ] ], calls: [ [ 0, false ], [ 0, true ] ] });
r = request(read_args([ usteer() ]));
read(r);
eq('then a new call', length(f.defers), 4);
// A kept failure, alone: answered at once.
fire();
f.defers[3].done(status('NOT_FOUND'), null);
eq('late failure, at once', read(request(read_args([ usteer() ]))),
   { values: [], calls: [ [ status('NOT_FOUND'), true ] ] });

// A read finding its call running joins it: no new call, the reply marked
// late. Two reads (two intervals) waiting on one call both get it.
f = fake(); read = load();
let first = request(read_args([ usteer() ]));
read(first);
fire();
let second = request(read_args([ usteer() ])), other = request(read_args([ usteer(), hints ]));
eq('joined', read(second), 1);
read(other);
eq('one usteer call', length(filter(f.defers, (d) => d.object == 'usteer')), 1);
f.defers[1].done(0, {});
f.defers[0].done(0, { x: 9 });
eq('second: late', second.replies, [ [ { values: [ [ 0, 'q', 'x', 9 ] ], calls: [ [ 0, true ] ] }, 0 ] ]);
eq('other: late, with hints', other.replies[0][0].calls, [ [ 0, true ], [ 0, false ] ]);

// A call completing inside the next call's defer() (rpcd runs replies
// while defer() looks the object up): the read is still answered once,
// when all are done.
f = fake(); read = load();
f.during = () => length(f.defers) == 2 ? f.defers[0].done(0, { aa: { name: 'tv' } }) : null;
r = request(read_args([ hints, usteer() ]));
eq('reentrant: deferred', read(r), 1);
eq('reentrant: not answered early', r.replies, []);
f.defers[1].done(0, { x: 1 });
eq('reentrant: answered once', r.replies, [ [ { values: [ [ 1, 'q', 'x', 1 ] ], calls: [ [ 0, false ], [ 0, false ] ] }, 0 ] ]);
f = fake(); read = load();
f.during = () => f.defers[length(f.defers) - 1].done(0, { x: 2 });
eq('reentrant: all done during the handler, answered at once',
   read(request(read_args([ usteer() ]))), { values: [ [ 0, 'q', 'x', 2 ] ], calls: [ [ 0, false ] ] });

// A call that changes the system is not made: each of its paths gets the
// refusal as its error, its status is PERMISSION_DENIED; the other calls
// of the read run.
f = fake(); read = load();
r = request(read_args([ { object: 'system', method: 'reboot', paths: [ x(), { lookup: 'n.name', path: '*.name' } ] },
                        usteer({ paths: [ x() ] }) ]));
read(r);
eq('refused: not called', map(f.defers, (d) => d.object), [ 'usteer' ]);
f.defers[0].done(0, { x: 7 });
let why = 'calling system reboot is refused: it may change the system; collectd-mod-ubus only reads';
eq('refused: errors, status, others run', r.replies, [ [ {
	values: [ [ 2, 'q', 'x', 7 ] ],
	calls: [ [ status('PERMISSION_DENIED'), false ], [ 0, false ] ],
	errors: [ [ 0, why ], [ 1, why ] ]
}, 0 ] ]);
eq('refused alone: answered at once', read(request(read_args([ { object: 'file', method: 'exec', paths: [ x() ] } ]))),
   { values: [], calls: [ [ status('PERMISSION_DENIED'), false ] ],
     errors: [ [ 0, 'calling file exec is refused: it may change the system; collectd-mod-ubus only reads' ] ] });
eq('refused: still not called', length(f.defers), 1);

// Calls are told apart by object, method and args.
f = fake(); read = load();
r = request(read_args([ usteer({ args: { n: 1 } }), usteer({ args: { n: 2 } }), usteer({ method: 'n' }) ]));
read(r);
eq('three calls', length(f.defers), 3);

// Start failures: the object is missing, or the connection is down; the
// other calls still run. All failed: answered at once.
f = fake(); read = load();
push(f.fails, status('NOT_FOUND'));
r = request(read_args([ usteer(), hints ]));
read(r);
f.defers[0].done(0, {});
eq('missing object, others run', r.replies[0][0].calls, [ [ status('NOT_FOUND'), false ], [ 0, false ] ]);
eq('no reconnect for a missing object', length(f.sockets), 1);
push(f.fails, 0, 0);
eq('no code: NOT_FOUND, at once', read(request(read_args([ usteer() ]))),
   { values: [], calls: [ [ status('NOT_FOUND'), false ] ] });
eq('no code: one reconnect', length(f.sockets), 2);
push(f.fails, status('CONNECTION_FAILED'));
r = request(read_args([ usteer() ]));
eq('ubusd restarted: reconnected', read(r), 1);
eq('new socket', length(f.sockets), 3);
push(f.fails, status('CONNECTION_FAILED'), status('CONNECTION_FAILED'));
eq('reconnect fails too', read(request(read_args([ hints ]))).calls, [ [ status('CONNECTION_FAILED'), false ] ]);
f = fake(); read = load();
f.down = true;
eq('ubusd down', read(request(read_args([ usteer() ]))).calls, [ [ status('CONNECTION_FAILED'), false ] ]);
f.down = false;
eq('ubusd back', read(request(read_args([ usteer() ]))), 1);

// An exception in a reply or timer callback goes to the script's guards
// (reported, rpcd keeps running); later reads work.
f = fake(); read = load();
eq('ubus guard set', type(f.guard), 'function');
eq('uloop guard set', type(global.fake_uloop.guard), 'function');
r = request(read_args([ usteer() ]));
r.reply = () => die('reply failed');
read(r);
f.defers[0].done(0, { x: 1 });
eq('reply callback exception to syslog', [ global.fake_log[0][0],
   match(global.fake_log[0][1], /^collectd\.ubus: Error: reply failed \(.*test_rpcd\.uc:[0-9]+\)$/) != null ], [ 3, true ]);
r = request(read_args([ usteer() ]));
r.reply = () => die('reply failed at the deadline');
read(r);
fire();
eq('timer callback exception to syslog', [ global.fake_log[1][0],
   match(global.fake_log[1][1], /^collectd\.ubus: Error: reply failed at the deadline \(.*test_rpcd\.uc:[0-9]+\)$/) != null ], [ 3, true ]);
f.defers[1].done(0, { x: 2 });
eq('then a kept reply, late', read(request(read_args([ usteer() ]))),
   { values: [ [ 0, 'q', 'x', 2 ] ], calls: [ [ 0, true ] ] });
r = request(read_args([ usteer() ]));
read(r);
f.defers[2].done(0, { x: 3 });
eq('and a new call', r.replies, [ [ { values: [ [ 0, 'q', 'x', 3 ] ], calls: [ [ 0, false ] ] }, 0 ] ]);

delete global.fake_ubus;
delete global.fake_uloop;
delete global.fake_log;
