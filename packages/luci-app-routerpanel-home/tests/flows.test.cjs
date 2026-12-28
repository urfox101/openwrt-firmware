// Run with node --test tests/flows.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const flows = new Function('baseclass', readFileSync(join(__dirname, '../htdocs/luci-static/resources/routerpanel/flows.js'), 'utf8'))({ extend: o => o });
// proto, state, host, remote, port, lport, down, up, inside, incoming
const row = (o = {}) => Object.values({ proto: 'tcp', state: 'ESTABLISHED', host: '192.168.1.2', remote: '203.0.113.9', port: 443, lport: 50000, down: 0, up: 0, inside: 0, incoming: 0, ...o });
const look = (time, ...rows) => ({ time, rows });
const named = rows => rows.map(r => ({ ...r, who: r.host }));

test('speed is the difference of two looks', () => {
	const [ r ] = flows.rates(look(13, row({ down: 4000, up: 1000 })), look(10, row({ down: 1000, up: 1000 })));
	assert.equal(r.rd, 8000);
	assert.equal(r.ru, 0);
});

test('no speed for a new, a restarted or a first seen connection', () => {
	assert.equal(flows.rates(look(13, row({ down: 9e6 })), null)[0].rd, 0);
	assert.equal(flows.rates(look(13, row({ down: 9e6, lport: 50001 })), look(10, row()))[0].rd, 0);
	assert.equal(flows.rates(look(13, row({ down: 10 })), look(10, row({ down: 9e6 })))[0].rd, 0);
	assert.equal(flows.rates(look(10, row({ down: 9e6 })), look(10, row()))[0].rd, 0);
});

test('a changed state keeps the connection the same', () => {
	const [ r ] = flows.rates(look(11, row({ state: 'TIME_WAIT', down: 1000 })), look(10, row()));
	assert.equal(r.rd, 8000);
	assert.equal(r.phase, 'end');
});

test('phases', () => {
	assert.deepEqual([ [ 'udp', '' ], [ 'tcp', 'ESTABLISHED' ], [ 'tcp', 'SYN_SENT' ], [ 'tcp', 'CLOSE_WAIT' ] ].map(a => flows.phase(...a)), [ 'open', 'open', 'start', 'end' ]);
});

test('blocks of addresses', () => {
	assert.equal(flows.block('203.0.113.9'), '203.0.113.0/24');
	assert.equal(flows.block('2001:db8:1:2::9'), '2001:db8:1::/48');
	assert.equal(flows.block('2001:db8::9'), '2001:db8:0::/48');
	assert.equal(flows.target({ remote: '2001:db8::9', port: 443 }, 'port'), '[2001:db8::9]:443');
});

test('filter by reach, protocol, device and text', () => {
	const rows = named(flows.rates(look(1, row(), row({ proto: 'udp', host: '192.168.1.3', port: 53 }), row({ remote: '192.168.1.9', inside: 1 })), null));
	const n = (f, name = 'nas') => flows.filter(rows, f, () => name).length;
	assert.equal(n({}), 2);
	assert.equal(n({ inside: true }), 3);
	assert.equal(n({ proto: 'udp' }), 1);
	assert.equal(n({ who: '192.168.1.3' }), 1);
	assert.equal(n({ text: ' dns' }), 1);
	assert.equal(n({ text: 'NAS' }), 2);
	assert.equal(n({ text: 'nothing' }), 0);
});

test('the picture shows the busiest and counts the rest', () => {
	const rows = named(flows.rates(look(11, ...[ 1, 2, 3 ].map(i => row({ host: `192.168.1.${i}`, remote: `203.0.113.${i}`, down: i * 1000 }))), look(10, ...[ 1, 2, 3 ].map(i => row({ host: `192.168.1.${i}`, remote: `203.0.113.${i}` })))));
	const g = flows.graph(rows, 'ip', 'rate', 2);
	assert.deepEqual(g.left.map(e => e.key), [ '192.168.1.3', '192.168.1.2' ]);
	assert.deepEqual(g.hidden, { left: 1, right: 1 });
	assert.equal(g.lines.length, 2);
	assert.equal(g.lines[0].width, 8);
	assert.equal(g.lines[0].tone, 'down');
	assert.equal(g.right[0].service, 'HTTPS');
});

test('an idle network draws thin lines and no NaN', () => {
	const g = flows.graph(named(flows.rates(look(1, row()), null)), 'ip', 'rate', 8);
	assert.equal(g.lines[0].width, 1.5);
	assert.equal(g.lines[0].tone, 'open');
	assert.deepEqual(flows.graph([], 'ip', 'rate', 8).lines, []);
});
