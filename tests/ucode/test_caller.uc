// SPDX-License-Identifier: MIT
// Who may use collectd.ubus: local root (collectd), nothing else.
'use strict';

import { caller_allowed } from 'collectd.ubus';

eq('local root', caller_allowed({ info: { acl: { user: 'root', group: 'root' } }, args: {} }), true);
eq('other user', caller_allowed({ info: { acl: { user: 'nobody', group: 'nogroup' } }, args: {} }), false);
eq('no acl info', caller_allowed({ info: {}, args: {} }), false);
eq('no info', caller_allowed({ args: {} }), false);
eq('web session (root)', caller_allowed({ info: { acl: { user: 'root' } }, args: { ubus_rpc_session: 'abc' } }), false);
