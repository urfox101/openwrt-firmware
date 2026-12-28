// Run with node --test tests/schedule.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const base = { extend: o => o };
const env = { view: base, rpc: { declare: () => () => {} }, fs: {}, uci: {}, ui: {}, poll: {}, rp: { h: () => {} }, E: () => {}, document: {},
	L: { toArray: v => Array.isArray(v) ? v : v == null || v === '' ? [] : String(v).split(/\s+/) } };
const page = new Function(...Object.keys(env), readFileSync(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/parental.js'), 'utf8'))(...Object.values(env));
const blank = () => Array.from({ length: 7 }, () => Array(24).fill(false));

test('days with the same hours share a rule and midnight is 00:00', () => {
	const w = blank();
	[ 1, 2 ].forEach(d => [ 0, 1, 21, 22, 23 ].forEach(h => { w[d][h] = true; }));
	w[0].fill(true);
	assert.deepEqual(page.toRules(w), [
		{ day: [ '0' ], from: '00:00', to: '00:00' },
		{ day: [ '1', '2' ], from: '00:00', to: '02:00' },
		{ day: [ '1', '2' ], from: '21:00', to: '00:00' } ]);
	assert.deepEqual(page.toRules(blank()), []);
});

test('every schedule survives being saved and opened again', () => {
	let seed = 7;
	for (let i = 0; i < 200; i++) {
		const w = blank().map(d => d.map(() => (seed = seed * 48271 % 2147483647) % 3 === 0));
		assert.deepEqual(page.toWeek(page.toRules(w)), w);
	}
});

test('a bedtime becomes the matching hours, over the end of the week too', () => {
	const w = page.toWeek([ { day: [ '6' ], from: '21:30', to: '07:00' } ]);
	assert.deepEqual(w[6].map((v, h) => v ? h : -1).filter(h => h >= 0), [ 21, 22, 23 ]);
	assert.deepEqual(w[0].map((v, h) => v ? h : -1).filter(h => h >= 0), [ 0, 1, 2, 3, 4, 5, 6 ]);
	assert.equal(w[1].some(v => v), false);
});
