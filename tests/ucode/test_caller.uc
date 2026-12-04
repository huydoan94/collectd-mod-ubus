// SPDX-License-Identifier: MIT
// Who may use collectd.ubus: local root (collectd), nothing else; which
// calls it refuses: those that change the system.
'use strict';

import { caller_allowed, call_refused } from 'collectd.ubus';

eq('local root', caller_allowed({ info: { acl: { user: 'root', group: 'root' } }, args: {} }), true);
eq('other user', caller_allowed({ info: { acl: { user: 'nobody', group: 'nogroup' } }, args: {} }), false);
eq('no acl info', caller_allowed({ info: {}, args: {} }), false);
eq('no info', caller_allowed({ args: {} }), false);
eq('web session (root)', caller_allowed({ info: { acl: { user: 'root' } }, args: { ubus_rpc_session: 'abc' } }), false);

// Reads collectors use are allowed.
for (let c in [ [ 'system', 'info' ], [ 'system', 'board' ], [ 'network.device', 'status' ],
                [ 'network.interface.wan', 'status' ], [ 'network.interface', 'dump' ],
                [ 'network.wireless', 'status' ], [ 'dnsmasq', 'metrics' ],
                [ 'usteer', 'connected_clients' ], [ 'usteer', 'get_clients' ],
                [ 'hostapd.phy0-ap0', 'get_clients' ], [ 'hostapd.phy0-ap0', 'get_status' ],
                [ 'iwinfo', 'assoclist' ], [ 'iwinfo', 'survey' ], [ 'luci-rpc', 'getHostHints' ],
                [ 'luci', 'getVersion' ], [ 'uci', 'get' ], [ 'uci', 'state' ], [ 'rc', 'list' ],
                [ 'service', 'list' ], [ 'file', 'stat' ], [ 'hwinfo', 'temps' ],
                [ 'x', 'settings' ], [ 'x', 'uptime' ], [ 'x', 'addresses' ], [ 'x', 'download_stats' ],
                [ 'x', 'stats' ], [ 'x', 'requests' ] ])
	eq(`allowed: ${c[0]} ${c[1]}`, call_refused(c[0], c[1]), null);
// Calls that change the system are refused.
for (let c in [ [ 'system', 'reboot' ], [ 'system', 'sysupgrade' ], [ 'system', 'signal' ],
                [ 'system', 'watchdog' ], [ 'file', 'exec' ], [ 'file', 'write' ], [ 'file', 'remove' ],
                [ 'rc', 'init' ], [ 'service', 'set' ], [ 'service', 'delete' ], [ 'service', 'state' ],
                [ 'uci', 'set' ], [ 'uci', 'commit' ], [ 'uci', 'apply' ], [ 'uci', 'rollback' ],
                [ 'session', 'create' ], [ 'session', 'grant' ], [ 'session', 'login' ],
                [ 'network', 'restart' ], [ 'network', 'add_host_route' ],
                [ 'network.interface.wan', 'up' ], [ 'network.interface.wan', 'down' ],
                [ 'network.interface.wan', 'renew' ], [ 'network.device', 'set_state' ],
                [ 'network.wireless', 'reconfigure' ], [ 'hostapd.phy0-ap0', 'del_client' ],
                [ 'hostapd.phy0-ap0', 'bss_transition_request' ], [ 'hostapd.phy0-ap0', 'switch_chan' ],
                [ 'hostapd.phy0-ap0', 'rrm_nr_set' ], [ 'hostapd.phy0-ap0', 'link_measurement_req' ],
                [ 'hostapd.phy0-ap0', 'wps_start' ], [ 'luci', 'setPassword' ],
                [ 'luci', 'setInitAction' ], [ 'log', 'write' ], [ 'usteer', 'set_config' ],
                [ 'iwinfo', 'scan' ] ])
	eq(`refused: ${c[0]} ${c[1]}`, call_refused(c[0], c[1]) != null, true);
eq('refusal message', call_refused('system', 'reboot'),
   'calling system reboot is refused: it may change the system; collectd-mod-ubus only reads');
