// Run with node --test tests/channels.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const base = { extend: o => o };
const env = { view: base, baseclass: base, fs: {}, ui: {}, uci: {}, rpc: { declare: () => async () => ({}) }, L: {}, document: {} };
const load = file => new Function(...Object.keys(env), readFileSync(join(__dirname, '../..', file), 'utf8'))(...Object.values(env));
env.rp = load('luci-app-routerpanel/htdocs/luci-static/resources/routerpanel/common.js');
const c = load('luci-app-channels/htdocs/luci-static/resources/view/routerpanel/channels.js');

test('channel advice leaves out DFS, counts 40 MHz neighbours and keeps a channel that is good enough', () => {
	const net = (channel, signal, ext) => ({ channel, signal, ext });
	const five = c.rate('5g', [ net(36, -50), net(48, -60), net(149, -90) ]);
	assert.deepEqual(five.map(r => r.count), [ 2, 0, 0, 0, 1 ]);
	assert.equal(c.advise('5g', five, 44), 149);
	assert.equal(c.advise('5g', five, 149), null);
	assert.equal(c.rate('2g', [ net(6, -50) ])[2].load, 0);
	assert.ok(c.rate('2g', [ net(7, -50, 'ABOVE') ])[2].load > 90, 'the upper half of channel 7 is on 11');
	assert.equal(c.advise('2g', c.rate('2g', [ net(1, -50), net(6, -50) ]), 1), 11);
	assert.equal(c.advise('2g', c.rate('2g', []), 6), null);
});
