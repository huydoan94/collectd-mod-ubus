// SPDX-License-Identifier: MIT
// Runs the ucode tests: ucode -L ucode tests/ucode/run.uc
'use strict';

import { glob } from 'fs';

let failures = 0, checks = 0;

global.fail = function(msg) {
	failures++;
	warn(`FAIL: ${msg}\n`);
};

global.eq = function(what, got, want) {
	checks++;
	if (sprintf('%J', got) != sprintf('%J', want))
		fail(`${what}: got ${sprintf('%J', got)}, want ${sprintf('%J', want)}`);
};

let dir = match(sourcepath(), /^(.*)\/[^\/]+$/)[1];
for (let file in glob(dir + '/test_*.uc')) {
	try {
		include(file);
	} catch (e) {
		fail(`${file}: ${e.message}\n${e.stacktrace[0]?.context}`);
	}
}

if (failures) {
	warn(`ucode tests: ${failures} failure(s) in ${checks} checks\n`);
	exit(1);
}
print(`ucode tests: all ${checks} checks passed\n`);
