/* Run on a router: ucode -L "$PWD/root/usr/share/ucode" tests/panelstats_test.uc */
'use strict';
import { parse_flow, parse_net, in_net, view_flow, flow_key, added, add_average, add_usage, forget_old, cpu_load } from 'panelstats';

let failed = 0;
function is(what, got, want) {
	if (sprintf('%J', got) == sprintf('%J', want))
		return;
	failed++;
	warn(`${what}: got ${got}, expected ${want}\n`);
}

const own = { '192.168.1.1': true, '203.0.113.9': true }, lan = parse_net('192.168.1.1', 24);
const local = ip => in_net(ip, lan);
const tcp = parse_flow('ipv4     2 tcp      6 7439 ESTABLISHED src=192.168.1.20 dst=198.51.100.7 sport=5000 dport=443 packets=3 bytes=300 src=198.51.100.7 dst=203.0.113.9 sport=443 dport=5000 packets=9 bytes=9000 [ASSURED] mark=0 zone=0 use=2');
is('state', [ tcp.proto, tcp.state ], [ 'tcp', 'ESTABLISHED' ]);
is('key', flow_key(tcp), 'tcp 192.168.1.20 5000 198.51.100.7 443');
let v = view_flow(tcp, own, local);
is('outgoing', [ v.host, v.remote, v.port, v.down, v.up, v.inside ], [ '192.168.1.20', '198.51.100.7', 443, 9000, 300, false ]);
const udp = parse_flow('ipv4     2 udp      17 55 src=192.168.1.20 dst=192.168.1.1 sport=5353 dport=53 packets=1 bytes=60 [UNREPLIED] src=192.168.1.1 dst=192.168.1.20 sport=53 dport=5353 packets=0 bytes=0 mark=0 use=2');
is('udp has no state', [ udp.proto, udp.state ], [ 'udp', '' ]);
is('to the router', view_flow(udp, own, local).inside, true);
const forwarded = parse_flow('ipv4     2 tcp      6 99 ESTABLISHED src=198.51.100.50 dst=203.0.113.9 sport=40000 dport=8080 packets=3 bytes=400 src=192.168.1.30 dst=198.51.100.50 sport=80 dport=40000 packets=9 bytes=7000 [ASSURED] use=2');
v = view_flow(forwarded, own, local);
is('forwarded port', [ v.host, v.remote, v.port, v.down, v.up, v.incoming ], [ '192.168.1.30', '198.51.100.50', 80, 400, 7000, true ]);
v = view_flow(parse_flow('ipv4     2 tcp      6 99 ESTABLISHED src=203.0.113.9 dst=198.51.100.50 sport=4 dport=443 bytes=1 src=198.51.100.50 dst=203.0.113.9 sport=443 dport=4 bytes=2 use=2'), own, local);
is('the router itself', v.host, '');
is('IPv6 in short', parse_flow('ipv6     10 tcp      6 99 TIME_WAIT src=2001:0db8:0000:0000:0000:0000:0000:0001 dst=2001:0db8:0000:0000:0000:0000:0000:0002 sport=1 dport=2 bytes=1 src=2001:0db8:0000:0000:0000:0000:0000:0002 dst=2001:0db8:0000:0000:0000:0000:0000:0001 sport=2 dport=1 bytes=1 use=2').o.src, '2001:db8::1');
const ping = parse_flow('ipv4     2 icmp     1 29 src=192.168.1.20 dst=1.1.1.1 type=8 code=0 id=7 packets=1 bytes=84 src=1.1.1.1 dst=203.0.113.9 type=0 code=0 id=7 packets=1 bytes=85 mark=0 use=2');
is('ping', [ ping.proto, ping.o.bytes, ping.r.src, ping.r.bytes, ping.o.dport ], [ 'icmp', 84, '1.1.1.1', 85, null ]);
is('with tos', parse_flow('ipv4     2 tcp      6 9 CLOSE src=1.0.0.1 dst=1.0.0.2 sport=1 dport=2 packets=1 bytes=11 tos=0 src=1.0.0.2 dst=1.0.0.1 sport=2 dport=1 packets=1 bytes=12 tos=0 use=2').r.bytes, 12);
is('garbage', parse_flow('nonsense'), null);
is('mask /20', [ in_net('10.1.31.9', parse_net('10.1.16.1', 20)), in_net('10.1.32.9', parse_net('10.1.16.1', 20)) ], [ true, false ]);
is('other family', in_net('::1', lan), false);

is('added', [ added(50, null), added(50, 20), added(5, 20) ], [ 50, 30, 5 ]);

const list = [];
add_average(list, 300, 2, 1000, 10, 2);
add_average(list, 300, 2, 1100, 30, 4);
is('average', list, [ [ 900, 20, 3, 2 ] ]);
add_average(list, 300, 2, 1200, 1, 1);
add_average(list, 300, 2, 1500, 1, 1);
is('only what is kept', map(list, b => b[0]), [ 1200, 1500 ]);
add_average(list, 300, 2, 1300, 1, 1);
is('clock set back', map(list, b => b[0]), [ 1200 ]);

const u = { day: null, devices: {} };
add_usage(u, '2026-12-30', 'a', 100, 10, 1);
add_usage(u, '2026-12-31', 'a', 5, 1, 2);
is('new day', [ u.devices.a.d, u.devices.a.m ], [ [ 5, 1 ], [ 105, 11 ] ]);
add_usage(u, '2026-12-01', 'a', 1, 0, 3);
is('clock not set yet', [ u.day, u.devices.a.d ], [ '2026-12-31', [ 6, 1 ] ]);
add_usage(u, '2027-01-01', null, 0, 0, 4);
is('new month', [ u.devices.a.d, u.devices.a.m ], [ [ 0, 0 ], [ 0, 0 ] ]);
add_usage(u, '2027-01-01', 'b', 1, 1, 50);
add_usage(u, '2027-01-01', 'c', 1, 1, 60);
forget_old(u, 10, 1);
is('forgotten', keys(u.devices), [ 'c' ]);

const one = cpu_load('cpu  100 0 100 800 0 0 0 0 0 0', null);
is('first look', one.load, null);
is('load', int(cpu_load('cpu  150 0 150 1100 0 0 0 0 0 0', one).load), 25);

print(failed ? `${failed} failed\n` : 'all passed\n');
exit(failed ? 1 : 0);
