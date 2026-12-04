// SPDX-License-Identifier: MIT
// Stand-in for the ubus module when test_rpcd.uc loads the rpcd script:
// every call goes to global.fake_ubus, which the test sets up.
'use strict';

export function connect(socket) {
	return global.fake_ubus.connect(socket);
};

export function error(numeric) {
	return global.fake_ubus.error(numeric);
};

export function guard(handler) {
	global.fake_ubus.guard = handler;
	return true;
};
