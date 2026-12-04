// SPDX-License-Identifier: MIT
// Stand-in for the log module when test_rpcd.uc loads the rpcd script:
// messages are recorded in global.fake_log.
'use strict';

export const LOG_ERR = 3;

export function syslog(priority, fmt, ...args) {
	push(global.fake_log, [ priority, sprintf(fmt, ...args) ]);
	return true;
};
