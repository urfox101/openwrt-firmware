/* ucode -L <package>/root/usr/share/ucode tests/core_test.uc */
'use strict';
import * as c from 'tailnet.core';

let bad = 0, all = 0;
function ok(name, got, want) {
	all++;
	if (sprintf('%J', got) != sprintf('%J', want)) {
		bad++;
		print(`FAIL ${name}: ${sprintf('%J', got)} instead of ${sprintf('%J', want)}\n`);
	}
}

ok('network', c.network_of('192.168.80.87', 24), '192.168.80.0/24');
ok('network of another size', c.network_of('10.4.21.9', 23), '10.4.20.0/23');
ok('no address', c.network_of(null, null), null);

ok('flags', c.flags('192.168.80.0/24', true, false), [ '--accept-dns=false', '--advertise-routes=192.168.80.0/24', '--advertise-exit-node=false' ]);
ok('no routes', c.flags('192.168.80.0/24', false, true)[1], '--advertise-routes=');
ok('unknown network', c.flags(null, true, false)[1], '--advertise-routes=');

const to = f => [ f.tailnet_lan?.dest, f.tailnet_wan?.dest ];
ok('home only', to(c.firewall(true, false, true)), [ 'lan', null ]);
ok('internet only', to(c.firewall(false, true, true)), [ null, 'wan' ]);
ok('internet through an access point', to(c.firewall(false, true, false)), [ 'lan', null ]);
ok('nothing', to(c.firewall(false, false, true)), [ null, null ]);

const waiting = c.summary({ BackendState: 'NeedsLogin', AuthURL: 'https://login.tailscale.com/a/abc123', Self: { HostName: 'ap1', TailscaleIPs: null }, Peer: null }, { AdvertiseRoutes: [ '192.168.80.0/24' ] }, '192.168.80.0/24');
ok('login link', waiting.login, 'https://login.tailscale.com/a/abc123');
ok('waiting', [ waiting.state, waiting.name, waiting.lan, waiting.peers ], [ 'NeedsLogin', 'ap1', { on: true, approved: false }, [] ]);
for (let u in [ 'https://login.tailscale.com.evil.example/a/abc', 'javascript:alert(1)', 'http://login.tailscale.com/a/abc', '' ])
	ok(`no link for ${u}`, c.summary({ AuthURL: u }, null, null).login, null);

const live = c.summary({ Version: '1.106.4-2 (OpenWrt)', BackendState: 'Running', CurrentTailnet: { Name: 'home' },
	Self: { HostName: 'x', DNSName: 'jd.tail1.ts.net.', TailscaleIPs: [ 'fd7a::1', '100.70.0.1' ], AllowedIPs: [ '100.70.0.1/32', '192.168.80.0/24' ], KeyExpiry: '2027-06-01T00:00:00Z' },
	Peer: { a: { HostName: 'pc', DNSName: '', Online: false }, b: { DNSName: 'phone.tail1.ts.net.', Online: true, OS: 'iOS', TailscaleIPs: [ '100.70.0.2' ] } } },
	{ AdvertiseRoutes: [ '192.168.80.0/24', '0.0.0.0/0', '::/0' ] }, '192.168.80.0/24');
ok('self', [ live.name, live.ip, live.version, live.tailnet, live.login ], [ 'jd', '100.70.0.1', '1.106.4', 'home', null ]);
ok('approved', [ live.lan, live.exit ], [ { on: true, approved: true }, { on: true, approved: false } ]);
ok('online first', map(live.peers, p => p.name), [ 'phone', 'pc' ]);
ok('nothing at all', c.summary(null, null, null).state, 'NoState');

print(`${all - bad} of ${all} passed\n`);
exit(bad ? 1 : 0);
