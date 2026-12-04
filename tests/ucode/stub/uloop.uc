// SPDX-License-Identifier: MIT
// Stand-in for the uloop module when test_rpcd.uc loads the rpcd script:
// timers are recorded in global.fake_uloop for the test to fire.
'use strict';

export function timer(ms, cb) {
	let t = { ms, cb, cancelled: false };
	t.cancel = () => (t.cancelled = true);
	push(global.fake_uloop.timers, t);
	return t;
};

export function guard(handler) {
	global.fake_uloop.guard = handler;
	return true;
};
