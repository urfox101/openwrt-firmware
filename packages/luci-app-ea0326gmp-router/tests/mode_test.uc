/* ucode -L <package>/root/usr/share/ucode tests/mode_test.uc <empty dir>: works on copies of the settings there */
'use strict';
import { cursor } from 'uci';
import { writefile, mkdir } from 'fs';
import * as m from 'routermode.core';

let bad = 0, n = 0;
const ok = (what, got, want) => { n++; if (sprintf('%J', got) != sprintf('%J', want)) { bad++; warn(sprintf('FAIL %s: got %J, want %J\n', what, got, want)); } };
const dir = ARGV[0];
let u;
function fresh(files) {
	mkdir(`${dir}/save`);
	system(`rm -f ${dir}/save/*`);
	for (let c in [ 'network', 'dhcp', 'wireless', 'meshd', 'routermode' ])
		writefile(`${dir}/${c}`, files[c] ?? '');
	u = cursor(dir, `${dir}/save`);
}
const dump = () => { const r = {}; for (let c in [ 'network', 'dhcp', 'wireless', 'meshd' ]) r[c] = u.get_all(c); return r; };
const ports = () => { let p; u.foreach('network', 'device', s => { if (s.name == 'br-lan') p = sort(s.ports); }); return p; };
const AP = {
	network: "config device\n\toption name 'br-lan'\n\toption type 'bridge'\n\tlist ports 'lan1'\n\tlist ports 'lan2'\n\tlist ports 'lan3'\n\tlist ports 'eth1'\n\toption stp '1'\n\nconfig interface 'lan'\n\toption device 'br-lan'\n\toption proto 'static'\n\toption ipaddr '192.168.80.9'\n\toption netmask '255.255.255.0'\n\toption gateway '192.168.80.1'\n\tlist dns '192.168.80.1'\n\nconfig interface 'wgserver'\n\toption proto 'wireguard'\n",
	dhcp: "config dhcp 'lan'\n\toption interface 'lan'\n\toption start '100'\n\toption ignore '1'\n\toption ra 'disabled'\n",
	wireless: "config wifi-iface 'repeater'\n\toption mode 'sta'\n\toption ssid 'up'\n\toption disabled '0'\n",
	meshd: "config meshd 'main'\n\toption enabled '1'\n\toption role 'agent'\n",
	routermode: "config routermode 'main'\n\toption mode ''\n"
};
const R = { lan_ip: '192.168.10.1', proto: 'pppoe', username: 'u@hinet.net', password: "p'w \"d", port: 'lan2' };

fresh(AP);
ok('is an AP', m.mode(u), 'ap');
const before = dump();
m.switch_to(u, 'router', R);
ok('router', m.mode(u), 'router');
ok('ports', ports(), [ 'eth1', 'lan1', 'lan3' ]);
ok('wan', [ u.get('network', 'wan', 'device'), u.get('network', 'wan', 'proto'), u.get('network', 'wan', 'password'), u.get('network', 'wan6', 'device') ], [ 'lan2', 'pppoe', R.password, '@wan' ]);
ok('lan', [ u.get('network', 'lan', 'proto'), u.get('network', 'lan', 'ipaddr'), u.get('network', 'lan', 'gateway'), u.get('network', 'lan', 'dns') ], [ 'static', '192.168.10.1', null, null ]);
ok('dhcp', [ u.get('dhcp', 'lan', 'ignore'), u.get('dhcp', 'lan', 'dhcpv4'), u.get('dhcp', 'lan', 'ra') ], [ null, 'server', 'server' ]);
ok('no repeater', u.get('wireless', 'repeater', 'disabled'), '1');
ok('no satellite', u.get('meshd', 'main', 'enabled'), '0');
ok('services', map(m.SERVICES, s => m.service_wanted(u, s)), [ true, true, true, true, true, false, true, true, true ]);
u.set('dhcp', 'lan', 'start', '50');
m.switch_to(u, 'ap', {});
const after = dump();
ok('no wan left', [ after.network.wan, after.network.wan6 ], [ null, null ]);
ok('lan as before', { ...after.network.lan, '.index': 0 }, { ...before.network.lan, '.index': 0 });
ok('dhcp stays off', [ after.dhcp.lan.ignore, after.dhcp.lan.start ], [ '1', '100' ]);
ok('all ports again', ports(), [ 'eth1', 'lan1', 'lan2', 'lan3' ]);
ok('satellite again', [ after.meshd.main.enabled, after.meshd.main.role ], [ '1', 'agent' ]);
ok('vpn off', after.network.wgserver.disabled, '1');
ok('services off', length(filter(m.SERVICES, s => m.service_wanted(u, s))), 0);
m.switch_to(u, 'router', { ...R, proto: 'dhcp', port: null });
ok('second time: keeps its own settings', [ u.get('dhcp', 'lan', 'start'), u.get('network', 'wan', 'device'), u.get('network', 'wan', 'username'), u.get('network', 'wan6', 'device') ], [ '50', 'lan2', null, 'lan2' ]);
ok('vpn on', u.get('network', 'wgserver', 'disabled'), '0');
m.switch_to(u, 'router', { ...R, port: 'eth1' });
ok('router to router', [ ports(), u.get('routermode', 'ap_network_lan', 'gateway') ], [ [ 'lan1', 'lan2', 'lan3' ], '192.168.80.1' ]);

fresh({ ...AP, network: "config device\n\toption name 'br-lan'\n\tlist ports 'lan1'\n\tlist ports 'lan2.5'\nconfig interface 'lan'\n\toption proto 'static'\n\toption ipaddr '192.168.1.1'\nconfig interface 'wan'\n\toption device 'eth1'\n", dhcp: "config dhcp 'lan'\n" });
ok('found as a router', m.mode(u), 'router');
m.switch_to(u, 'ap', { repeater: true });
ok('AP without a past', [ u.get('network', 'lan', 'proto'), u.get('network', 'lan', 'ipaddr'), u.get('dhcp', 'lan', 'ignore'), ports() ], [ 'dhcp', null, '1', [ 'eth1', 'lan1', 'lan2', 'lan2.5', 'lan3' ] ]);
ok('repeater on', m.repeater_on(u), true);
ok('repeater disables meshd', u.get('meshd', 'main', 'enabled'), '0');

const e = o => m.check({ lan_ip: '192.168.10.1', proto: 'dhcp', ...o });
ok('check', [ e({}), e({ lan_ip: '1.2.3' }), e({ lan_mask: '255.0.255.0' }), e({ proto: 'pppoe' }), e({ proto: 'x' }), e({ port: 'ra0' }), e({ lan_ip: "192.168.1.1\n" }),
	e({ proto: 'static', ipaddr: '1.2.3.4', netmask: '255.255.255.0', gateway: '1.2.3.1', dns: [ '8.8.8.8' ] }), e({ proto: 'static', ipaddr: '1.2.3.4', netmask: '255.255.255.0', gateway: '1.2.4.1' }),
	e({ proto: 'static', ipaddr: '1.2.3.4', netmask: '255.255.255.0', gateway: '1.2.3.4' }), e({ proto: 'static', ipaddr: '1.2.3.0', netmask: '255.255.255.0', gateway: '1.2.3.1' }),
	e({ proto: 'static', ipaddr: '192.168.10.4', netmask: '255.255.255.0', gateway: '192.168.10.9' }), e({ proto: 'pppoe', username: 'a', password: "b\nc" }) ],
	[ [], [ 'lan' ], [ 'lan' ], [ 'account' ], [ 'proto' ], [ 'port' ], [ 'lan' ], [], [ 'address' ], [ 'address' ], [ 'address' ], [ 'overlap' ], [ 'account' ] ]);
ok('usable address', map([ '192.168.10.1', '192.168.10.0', '192.168.10.255', '0.0.0.0', '127.0.0.1', '224.0.0.1', '8.8.8.8', '10.3.26.9', '10.3.27.1', '10.3.28.2', '10.0.0.1', '172.32.0.1', '172.31.0.1' ], a => m.lan_ok(a, '255.255.255.0')),
	[ true, false, false, false, false, false, false, false, false, false, true, false, true ]);
ok('names of ours', map([ 'OpenWrt', 'EA0326GMP-AP', 'EA0326GMP-3CDD', 'ap2', 'ap0', 'ap100', 'living-room', "ap1\nx", null ], m.name_is_ours), [ true, true, true, true, false, false, false, false, true ]);
const found = "Server:\t\t192.168.80.1\nAddress:\t192.168.80.1:53\n\nName:\tap1.lan\nAddress: 192.168.80.87\n\n";
const found_bb = "Server:\t\t192.168.80.1\nAddress 1: 192.168.80.1\n\nName:\tap1.lan\nAddress 1: 192.168.80.87 ap1.lan\n";
ok('owners', [ m.name_owners(found), m.name_owners(found_bb), m.name_owners("Server:\t\t192.168.80.1\nAddress:\t192.168.80.1:53\n\n** server can't find ap1.lan: NXDOMAIN\n"), m.name_owners(';; connection timed out; no servers could be reached\n'), m.name_owners(null) ], [ [ '192.168.80.87' ], [ '192.168.80.87' ], [], null, null ]);
const taken = { '1': [ '10.0.0.1' ], '2': [ '10.0.0.2' ] };
const pick = (before, mine) => m.pick_number(before, mine, n => taken[`${n}`] ?? []);
ok('number', [ pick(null, '10.0.0.9'), pick(null, '10.0.0.1'), pick('2', '10.0.0.2'), pick('2', '10.0.0.9'), pick('7', '10.0.0.9'), pick('x', '10.0.0.9'), m.pick_number('1', '10.0.0.1', n => null) ], [ 3, 1, 2, 3, 7, 3, null ]);
ok('wide network over the reserved ones', m.lan_ok('10.1.1.1', '255.0.0.0'), false);

/* setup guide */
const WIFI = "config wifi-device 'r2'\n\toption band '2g'\n\toption channel 'auto'\n\toption htmode 'HE40'\nconfig wifi-iface 'd2'\n\toption device 'r2'\n\toption mode 'ap'\n\toption network 'lan'\n\toption ssid 'x'\n\toption encryption 'none'\n\toption disabled '1'\n"
	+ "config wifi-device 'r5'\n\toption band '5g'\n\toption channel 'auto'\n\toption htmode 'HE160'\n\toption disabled '1'\nconfig wifi-iface 'd5'\n\toption device 'r5'\n\toption network 'lan'\n\toption disabled '1'\n"
	+ "config wifi-iface 'guest_r5'\n\toption device 'r5'\n\toption network 'guest'\n\toption ssid 'g'\n\toption disabled '1'\nconfig wifi-iface 'meshd_r5'\n\toption device 'r5'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid 'm'\n";
const NEW = { ...AP, wireless: WIFI, meshd: "config meshd 'main'\n\toption enabled '0'\n\toption role 'auto'\nconfig uplink 'uplink'\n\toption enabled '0'\n", routermode: "config routermode 'main'\n\toption mode 'ap'\n\toption setup 'pending'\n" };
const G = { ssid: '家裡', key: 'pass word', encryption: 'psk2' }, UP = { band: '5g', ssid: 'up', key: '12345678', encryption: 'sae-mixed', channel: '44' };
fresh(NEW);
ok('good Wi-Fi', m.check_wifi(G), []);
ok('bad Wi-Fi', map([ null, { ...G, ssid: ' ' }, { ...G, ssid: 'a\nb' }, { ...G, ssid: '一二三四五六七八九十一' }, { ...G, key: '1234567' }, { ...G, key: "12345678\n" }, { ...G, encryption: 'none' } ], m.check_wifi),
	[ [ 'ssid', 'key' ], [ 'ssid' ], [ 'ssid' ], [ 'ssid' ], [ 'key' ], [ 'key' ], [ 'key' ] ]);
ok('upstream', map([ UP, { ...UP, band: '6g' }, { ...UP, key: '' }, { ...UP, encryption: 'none', key: null }, { ...UP, encryption: 'wep' } ], w => m.check_upstream(u, w)), [ [], [ 'upstream' ], [ 'upstream_key' ], [], [ 'upstream' ] ]);
m.switch_to(u, 'ap', {});
m.set_wifi(u, G);
ok('guide is done', u.get('routermode', 'main', 'setup'), null);
ok('both bands', map([ 'd2', 'd5' ], i => [ u.get('wireless', i, 'ssid'), u.get('wireless', i, 'key'), u.get('wireless', i, 'encryption'), u.get('wireless', i, 'disabled') ]), [ [ '家裡', 'pass word', 'psk2', '0' ], [ '家裡', 'pass word', 'psk2', '0' ] ]);
ok('others stay', [ u.get('wireless', 'guest_r5', 'ssid'), u.get('wireless', 'guest_r5', 'disabled'), u.get('wireless', 'meshd_r5', 'ssid') ], [ 'g', '1', 'm' ]);
ok('radio on, no radar', [ u.get('wireless', 'r5', 'disabled'), u.get('wireless', 'r5', 'htmode'), u.get('wireless', 'r2', 'htmode') ], [ null, 'HE80', 'HE40' ]);
ok('Wi-Fi of a new unit', [ m.setup_wifi('c8:9c:bb:b2:13:b8\n'), m.check_wifi(m.setup_wifi(null)) ], [ { ssid: 'EA0326GMP-13B8', key: '12345678', encryption: 'psk2' }, [] ]);
fresh(NEW);
m.set_upstream(u, UP);
m.switch_to(u, 'ap', { repeater: true });
ok('repeater from the guide', [ m.repeater_on(u), u.get('wireless', 'repeater', 'device'), u.get('wireless', 'repeater', 'key'), u.get('wireless', 'repeater', 'network'), u.get('wireless', 'r5', 'channel') ], [ true, 'r5', '12345678', null, '44' ]);
fresh(NEW);
m.switch_to(u, 'ap', { repeater: false });
m.set_mesh_member(u);
ok('mesh member from the guide', [ u.get('meshd', 'main', 'enabled'), u.get('meshd', 'main', 'role'), u.get('meshd', 'uplink', 'enabled') ], [ '1', 'agent', '1' ]);
warn(`${n - bad} of ${n} passed\n`);
exit(bad ? 1 : 0);
