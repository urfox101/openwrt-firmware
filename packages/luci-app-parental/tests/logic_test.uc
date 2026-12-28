/* ucode -L <package>/root/usr/share/ucode tests/logic_test.uc */
'use strict';
import { readfile } from 'fs';
import * as g from 'netguard.logic';

let bad = 0, n = 0;
const ok = (what, got, want) => { n++; if (sprintf('%J', got) != sprintf('%J', want)) { bad++; warn(sprintf('FAIL %s: got %J, want %J\n', what, got, want)); } };
const has = (what, text, part, want) => ok(what, index(text, part) >= 0, want ?? true);
const fake = data => ({ get_all: (c, s) => data[s], foreach: (c, t, f) => { for (let k in data) if (data[k]['.type'] == t) f({ ...data[k], '.name': k }); } });
const at = (wday, hour, min) => ({ wday, hour, min: min ?? 0 });

ok('mac', map([ 'AA:bb:cc:dd:ee:0f', 'aa:bb:cc:dd:ee', 'aa:bb:cc:dd:ee:gg', "aa:bb:cc:dd:ee:ff\n}", null ], g.is_mac), [ true, false, false, false, false ]);
ok('domain', map([ 'a.com', 'x', '-a.com', 'a.com/', 'a b.com', "a.com\nserver=1.1.1.1", 'xn--fiqs8s.xn--p1ai' ], g.is_domain), [ true, false, false, false, false, false, true ]);
ok('ip', map([ '1.2.3.4', '1.2.3.256', '1.2.3', '1.2.3.4 }' ], g.is_ip4), [ true, false, false, false ]);
ok('minutes', map([ '21:30', '00:00', '24:00', '7:5', '08:09', '23:60' ], g.minutes), [ 1290, 0, null, null, 489, null ]);

/* Sunday to Thursday evening, 21:30 to 07:00. ucode counts Monday 1 to Sunday 7. */
const night = [ { days: [ 0, 1, 2, 3, 4 ], from: 1290, to: 420 } ];
ok('night', map([ at(7, 21, 29), at(7, 21, 30), at(1, 6, 59), at(1, 7), at(5, 6, 59), at(5, 22), at(6, 3), at(7, 3) ], t => g.is_quiet(night, t)), [ false, true, true, false, true, false, false, false ]);
const noon = [ { days: [ 6 ], from: 720, to: 780 } ];
ok('noon', map([ at(6, 11, 59), at(6, 12), at(6, 13), at(7, 12) ], t => g.is_quiet(noon, t)), [ false, true, false, false ]);
const whole = [ { days: [ 2 ], from: 0, to: 0 } ];
ok('whole day', map([ at(2, 0), at(2, 23, 59), at(3, 0), at(1, 23, 59) ], t => g.is_quiet(whole, t)), [ true, true, false, false ]);

const evening = [ { days: [ 2 ], from: 1260, to: 0 } ];
ok('until midnight', map([ at(2, 20, 59), at(2, 21), at(2, 23, 59), at(3, 0), at(2, 0) ], t => g.is_quiet(evening, t)), [ false, true, true, false, false ]);

const p = { quiet: night, limit_weekday: 60, limit_weekend: null };
const d = (u, t) => g.decide(p, { used: 0, pause: 0, free: 0, ...u }, 1000, t).reason;
ok('decide', [ d({}, at(1, 12)), d({ used: 59 }, at(1, 12)), d({ used: 60 }, at(1, 12)), d({ used: 600 }, at(6, 12)), d({}, at(1, 23)), d({ free: 1001 }, at(1, 23)), d({ free: 1000 }, at(1, 23)),
	d({ free: 2000, used: 99 }, at(1, 12)), d({ pause: -1, free: 2000 }, at(1, 12)), d({ pause: 1001 }, at(1, 12)), d({ pause: 1000 }, at(1, 12)) ],
	[ 'ok', 'ok', 'quota', 'ok', 'quiet', 'free', 'quiet', 'free', 'paused', 'paused', 'ok' ]);
ok('zero minutes means none', g.decide({ quiet: [], limit_weekday: 0 }, { used: 0, pause: 0, free: 0 }, 1, at(1, 1)).online, false);
{
	const now = 1766600000, c = g.next_change({ quiet: night }, now);
	ok('next change', [ c % 60, g.is_quiet(night, localtime(c)) != g.is_quiet(night, localtime(c - 60)) ], [ 0, true ]);
}

const apps = json(readfile(`${replace(sourcepath(), /[^\/]*$/, '')}../root/usr/share/netguard/apps.json`));
for (let a in apps)
	for (let x in a.domains)
		ok(`${a.id}: ${x}`, g.is_domain(x), true);

const c = g.config(fake({
	main: { '.type': 'netguard', approve: '1', known: [ 'AA:00:00:00:00:01' ], scan_ban: '1', block_smtp: '1', block_smb: '0' },
	vpnclient: { '.type': 'vpnclient', enabled: '1', scope: 'some', mac: [ 'aa:00:00:00:00:09' ], dns: [ '10.64.0.1', 'evil }' ] },
	person_1: { '.type': 'person', name: 'A"; }', mac: [ 'AA:00:00:00:00:01', 'junk', 'aa:00:00:00:00:02' ], filter: 'family', app: [ 'tiktok', 'nothing' ], site: [ 'bad.example', 'no good' ], limit_weekday: '90' },
	person_2: { '.type': 'person', mac: 'aa:00:00:00:00:02 aa:00:00:00:00:03', limit_weekday: '9x' },
	someone: { '.type': 'person', mac: 'aa:00:00:00:00:04' },
	r1: { '.type': 'rule', src: 'wan', target: 'ACCEPT', proto: [ 'tcp' ], dest_port: '443 8000:8010 x 99999 20-10 0' },
	r2: { '.type': 'rule', src: 'wan', target: 'ACCEPT', proto: 'udp', dest_port: '68' },
	r3b: { '.type': 'rule', src: 'wan', target: 'ACCEPT', src_ip: '5.6.7.8', dest_port: '8443', proto: 'tcp' },
	r3: { '.type': 'rule', src: 'wan', target: 'ACCEPT', src_ip: [ '1.2.3.0/24', '1.2.3.4/99', '1.2.3.4/' ], proto: 'tcp' },
	r4: { '.type': 'rule', src: 'wan', dest: 'lan', target: 'ACCEPT', dest_port: '81' },
	r5: { '.type': 'rule', src: 'wan', target: 'ACCEPT', dest_port: '82', enabled: '0' },
	quiet_1: { '.type': 'quiet', person: 'person_2', day: [ '0', '9' ], from: '21:30', to: '07:00' }
}), apps);
ok('persons', map(c.persons, x => [ x.n, x.macs, x.filtered, x.limit_weekday, x.quiet ]), [ [ 1, [ 'aa:00:00:00:00:01', 'aa:00:00:00:00:02' ], true, 90, [] ], [ 2, [ 'aa:00:00:00:00:03' ], false, null, [ { days: [ 0 ], from: 1290, to: 420 } ] ] ]);
ok('open on purpose', [ c.open, c.friends ], [ [ '443', '8000-8010' ], [ '1.2.3.0/24', '5.6.7.8' ] ]);
ok('dns of the VPN', c.vpn.dns, [ '10.64.0.1' ]);

const text = g.nft(c, { lan: 'br-lan', wan: [ 'pppoe-wan', 'x"y' ], cut: [ 'aa:00:00:00:00:03' ] });
has('no name of a person', text, 'A"', false);
has('bad interface left out', text, 'x"y', false);
has('own dns', text, 'th dport 53 redirect to :5301');
has('no dns for the unfiltered', text, ':5302', false);
has('offline now', text, 'elements = { aa:00:00:00:00:03 }');
has('smb off', text, 'counter name smb jump', false);
const tunnel = g.nft_vpn(c, { lan: 'br-lan' });
has('ipv6 does not pass the tunnel', tunnel, 'oifname != "br-lan" ether saddr @vpn meta nfproto ipv6 jump refuse');
has('killswitch drops ipv4 outside wgclient', tunnel, 'oifname != { "br-lan", "wgclient" } ether saddr @vpn meta nfproto ipv4 drop');
has('no names over ipv6', tunnel, 'ether saddr @vpn meta nfproto ipv6 meta l4proto { tcp, udp } th dport 53 jump refuse');
has('names through the tunnel', tunnel, 'dnat ip to 10.64.0.1');
has('open ports are no scan', text, 'tcp dport 8000-8010 accept');
has('open udp exempt from ban4', text, 'udp dport 68 accept');
has('cut before person counter', index(text, 'ether saddr @cut jump refuse') < index(text, 'ether saddr @p1 jump p1'), true);
const tunnel_lan = g.nft_vpn(c, { lan: 'br-lan', lan_net: '192.168.10.0/24', wg_net: '10.3.28.0/24' });
has('narrow vpn bypass uses lan_net', tunnel_lan, '192.168.10.0/24');
has('narrow vpn bypass includes wg_net', tunnel_lan, '10.3.28.0/24');
has('killswitch allows wgserver when active', tunnel_lan, 'oifname != { "br-lan", "wgclient", "wgserver" }');
has('narrow vpn bypass does not exclude 10.0.0.0/8', tunnel_lan, '10.0.0.0/8', false);
ok('no queue without appguard', index(text, 'queue'), -1);
const inspected = g.nft(c, { lan: 'br-lan', wan: [], cut: [], inspect: true });
has('one queue for each person', inspected, 'ether saddr @p2 queue flags bypass to 5302');
ok('no QUIC only for persons with a ban', length(split(inspected, 'udp dport 443 jump refuse')), 2);
const chat = g.config(fake({ person_1: { '.type': 'person', mac: 'aa:00:00:00:00:01', app: [ 'telegram', 'line', 'gone' ], site: 'x.example' } }), apps);
has('addresses of an app', g.nft(chat, { lan: 'br-lan', wan: [] }), 'ip daddr { 149.154.160.0/20');
has('addresses of an app, ipv6', g.nft(chat, { lan: 'br-lan', wan: [] }), 'ip6 daddr { 2001:67c:4e8::/48');
const list_of = g.appguard(chat, apps);
has('apps', list_of, 'app line line.me ');
has('ban', list_of, 'person 1 telegram line\nsite 1 x.example\n');
const home = g.config(fake({
	main: { '.type': 'netguard' },
	z1: { '.type': 'zone', name: 'lan', network: [ 'lan' ] }, z2: { '.type': 'zone', name: 'wan', network: [ 'wan' ] }, z3: { '.type': 'zone', name: 'pvlan', network: 'vlan20' },
	lan: { '.type': 'interface', device: 'br-lan' }, wan: { '.type': 'interface', device: 'eth1' }, vlan20: { '.type': 'interface', device: 'br-lan.20' },
	d: { '.type': 'dnsmasq', server: [ '192.168.80.168', '1.1.1.1', '/corp.example/10.1.2.3#5353', '172.32.0.1', '/x/' ] },
	pool: { '.type': 'dhcp', dhcp_option: [ '6,192.168.80.1,192.168.80.5', '3,192.168.80.9' ] }
}), []);
ok('name servers at home', home.home, { devices: [ 'br-lan', 'br-lan.20' ], servers: [ '10.1.2.3', '192.168.80.1', '192.168.80.168', '192.168.80.5' ] });
const forced = g.nft(home, { lan: 'br-lan', wan: [], cut: [], dns_macs: [ '00:02:c9:52:ff:94', 'junk' ] });
has('dns of all networks at home, not of the wan', forced, 'iifname != { "br-lan", "br-lan.20" } accept');
has('the servers themselves stay out', forced, 'ip saddr { 10.1.2.3, 192.168.80.1, 192.168.80.168, 192.168.80.5 } accept');
has('over ipv6 too', forced, 'ether saddr { 00:02:c9:52:ff:94 } accept');
has('everybody else', forced, 'th dport 53 counter redirect to :53');
ok('server first', index(forced, 'ether saddr { 00:02') < index(forced, 'redirect to :53'), true);
has('on by default without a server', g.nft(g.config(fake({}), []), { lan: 'br-lan', wan: [] }), 'iifname != { "br-lan" } accept\n		meta l4proto');
const plain = g.nft(g.config(fake({ main: { '.type': 'netguard', force_dns: '0' } }), []), { lan: 'br-lan', wan: [], cut: [] });
has('nothing asked, no nat', plain, 'chain dns', false);
ok('nothing asked, no tunnel', g.nft_vpn(g.config(fake({}), []), { lan: 'br-lan' }), '');

const conf = g.dnsmasq(c.persons[0], { lan: 'br-lan', domain: 'lan' });
has('app', conf, 'address=/tiktok.com/\n');
has('site', conf, 'address=/bad.example/\n');
has('bad site left out', conf, 'no good', false);
has('family', conf, 'server=94.140.14.15\n');
has('home names', conf, 'server=/lan/127.0.0.1\n');

if (ARGV[0] == 'inspected') print(inspected); else if (ARGV[0] == 'chat') print(g.nft(chat, { lan: 'br-lan', wan: [], inspect: true })); else if (ARGV[0] == 'apps') print(list_of); else if (ARGV[0] == 'nft') print(text); else if (ARGV[0] == 'vpn') print(tunnel); else if (ARGV[0] == 'forced') print(forced); else if (ARGV[0] == 'plain') print(plain); else if (ARGV[0] == 'dns') print(conf);
warn(`${n - bad} of ${n} passed\n`);
exit(bad ? 1 : 0);
