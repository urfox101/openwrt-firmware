/* ucode -L <package>/root/usr/share/ucode tests/core_test.uc */
'use strict';
import * as c from 'panelfilter.core';

let bad = 0, all = 0;
function ok(name, got, want) {
	all++;
	if (sprintf('%J', got) != sprintf('%J', want)) {
		bad++;
		print(`FAIL ${name}: ${sprintf('%J', got)} instead of ${sprintf('%J', want)}\n`);
	}
}

ok('address', c.parse_url(' http://192.168.1.2:8000/admin/ '), { url: 'http://192.168.1.2:8000', host: '192.168.1.2' });
ok('address with a name', c.parse_url('https://Pi.Hole'), { url: 'https://pi.hole', host: 'pi.hole' });
ok('address of IPv6', c.parse_url('http://[fd00::2]:80'), { url: 'http://[fd00::2]:80', host: 'fd00::2' });
for (let u in [ null, '', '192.168.1.2', 'ftp://1.2.3.4', 'http://a b', 'http://1.2.3.4:99999', 'http://1.2.3.4:0', 'http://1.2.3.4/x', 'http://a@b', 'http://1.2.3.4;reboot', 'http://-o', 'http://$(id)' ])
	ok(`no address: ${u}`, c.parse_url(u), null);

const conf = c.curl_config({ url: 'http://1.2.3.4/api', headers: { 'X-FTL-SID': 'a"b\\c\nurl = x' }, body: '/tmp/b' });
ok('curl quotes', index(conf, 'header = "X-FTL-SID: a\\"b\\\\curl = x"\n') > 0, true);
ok('curl body', index(conf, 'data-binary = "@/tmp/b"\n') > 0, true);
ok('curl code', index(conf, 'write-out = "\\n%{http_code}"\n') > 0, true);
ok('own certificate', [ index(conf, 'insecure') >= 0, index(c.curl_config({ url: 'https://x/' }), 'insecure') >= 0 ], [ false, true ]);

ok('answer', c.response('{"a":1}\n200'), { code: 200, body: { a: 1 } });
ok('no content', c.response('\n204'), { code: 204, body: null });
ok('no answer', [ c.response('\n000').code, c.response('').code, c.response(null).code ], [ 0, 0, 0 ]);
ok('list', c.response('null\n200'), { code: 200, body: null });

ok('logged in', c.session({ code: 200, body: { session: { valid: true, sid: 'x' } } }), { sid: 'x' });
ok('no password needed', c.session({ code: 200, body: { session: { valid: true, sid: null } } }), { sid: '' });
ok('wrong password', c.session({ code: 401, body: { session: { valid: false, totp: false } } }), { error: 'password' });
ok('second factor', c.session({ code: 400, body: { error: { message: 'No 2FA token found in JSON payload' } } }), { error: 'totp' });
ok('too often', c.session({ code: 429, body: {} }), { error: 'busy' });
ok('away', c.session({ code: 0 }), { error: 'down' });
ok('something else', c.session({ code: 404, body: null }), { error: 'answer' });

ok('encoded', c.encode('(\\.|^)a/b$'), '%28%5C.%7C%5E%29a%2Fb%24');
for (let d in [ 'example.com', 'a-b.example.co.uk', '_dmarc.example.com', 'xn--4ca.com' ])
	ok(`domain ${d}`, c.is_domain(d), true);
for (let d in [ null, '', 'com', 'a..b', '-a.com', 'a b.com', 'http://a.com', 'a.com/', '*.a.com', '1.2.3.4' ])
	ok(`no domain: ${d}`, c.is_domain(d), false);
ok('wildcard', c.wildcard('ads.example.com'), '(\\.|^)ads\\.example\\.com$');
ok('and back', c.plain(c.wildcard('ads.example.com')), 'ads.example.com');
ok('other expressions', [ c.plain('^ad[0-9]+\\.'), c.plain(null) ], [ null, null ]);
ok('rules', c.rules([ { domain: c.wildcard('a.com'), type: 'deny', kind: 'regex', enabled: true, unicode: 'x' }, { domain: 'xn--4ca.com', unicode: 'ä.com', type: 'allow', kind: 'exact', enabled: false }, { type: 'odd' } ]), [
	{ domain: '(\\.|^)a\\.com$', type: 'deny', kind: 'regex', enabled: true, name: 'a.com', sub: true },
	{ domain: 'xn--4ca.com', type: 'allow', kind: 'exact', enabled: false, name: 'ä.com', sub: false } ]);

const o = c.overview({ queries: { total: 100, blocked: 25, percent_blocked: 25.5 }, gravity: { domains_being_blocked: 9, last_update: 7 } }, { blocking: 'disabled', timer: 12.6 }, { domains: [ { domain: 'a.com', count: 3, x: 1 } ] });
ok('overview', o, { total: 100, blocked: 25, percent: 25.5, list: 9, updated: 7, blocking: 'disabled', timer: 12, top: [ { domain: 'a.com', count: 3 } ] });
ok('nothing known', c.overview(null, null, null).blocking, 'unknown');

const s = c.servers([ '10.0.0.2', '/lan.example/10.0.0.9', '1.1.1.1', '8.8.8.8' ], '10.0.0.2');
ok('servers', s, { used: true, first: true, spare: [ '1.1.1.1', '8.8.8.8' ], rest: [ '10.0.0.2', '/lan.example/10.0.0.9' ] });
ok('one server', c.servers('10.0.0.2', '10.0.0.2').spare, []);
ok('not used', [ c.servers([ '1.1.1.1' ], '10.0.0.2').used, c.servers(null, '10.0.0.2').used ], [ false, false ]);
ok('not first', c.servers([ '1.1.1.1', '10.0.0.2' ], '10.0.0.2').first, false);

ok('dropped', c.dropped({ nftables: [ { metainfo: {} }, { counter: { name: 'processed', packets: 50 } }, { counter: { name: 'crowdsec-blacklists-CAPI', packets: 3 } }, { counter: { name: 'crowdsec6-blacklists-CAPI', packets: 4 } } ] }), 7);
ok('no decisions', c.decisions(null), []);
ok('decisions', c.decisions([ { value: '1.2.3.4', type: 'ban', origin: 'CAPI', scenario: 'http:exploit', duration: '1h', id: 5 } ]), [ { value: '1.2.3.4', type: 'ban', origin: 'CAPI', scenario: 'http:exploit', duration: '1h' } ]);

print(`${all - bad} of ${all} ok\n`);
exit(bad ? 1 : 0);
