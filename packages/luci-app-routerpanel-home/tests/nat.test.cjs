'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const source = readFileSync(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/home.js'), 'utf8');

function home(state, { confirm = true, reply } = {}) {
	const calls = [], boxes = [];
	const h = (tag, attrs, ...children) => ({ tag, attrs, children: children.flat(Infinity).filter(v => v != null), replaceChildren(...items) { this.children = items; } });
	const rpc = { declare: d => (...args) => { calls.push([ d.method, ...args ]); return reply(...args); } };
	const choice = (label, options, value, click) => { const b = { label, options, value, click }; boxes.push(b); return b; };
	const page = new Function('view', 'rpc', 'rp', 'glyphs', 'connections', 'E', 'L', 'document', 'poll', 'requestAnimationFrame', 'ResizeObserver', source)(
		{ extend: o => o }, rpc, { h, confirm: () => Promise.resolve(confirm) }, { get() {} }, { choice }, h, { resource() {}, url() {} },
		{ head: { querySelector() {} } }, { add() {} }, () => {}, class { observe() {} });
	page.render([ { ports: [], devices: [], usb: { devices: [] }, ...state }, {}, {}, {} ]);
	page.showNat();
	return { page, calls, box: () => boxes.filter(b => b.label === 'NAT 類型').at(-1), badge: () => page.natState.children[0].children[0], note: () => page.natNote.textContent };
}

test('the buttons follow the setting, the badge what is in use', () => {
	const t = home({ nat: 'cone', nat_active: 'restricted' });
	assert.equal(t.box().value, 'cone');
	assert.equal(t.badge(), '連接埠限制型');
	assert.match(t.note(), /還沒有生效/);
});

test('full cone is asked for first, and a no changes nothing', async () => {
	const t = home({ nat: 'restricted', nat_active: 'restricted' }, { confirm: false });
	await t.page.setNat('cone');
	assert.deepEqual(t.calls, []);
	assert.equal(t.box().value, 'restricted');
	assert.equal(t.badge(), '連接埠限制型');
});

test('a new type is saved and shown', async () => {
	const t = home({ nat: 'restricted', nat_active: 'restricted' }, { reply: mode => Promise.resolve({ nat: mode, nat_active: mode }) });
	await t.page.setNat('cone');
	assert.deepEqual(t.calls, [ [ 'set_nat', 'cone' ] ]);
	assert.equal(t.badge(), '全錐形');
	await t.page.setNat('symmetric');
	assert.equal(t.box().value, 'symmetric');
	assert.equal(t.badge(), '對稱型');
});

test('a failure keeps what is in use and allows another try', async () => {
	for (const reply of [ () => Promise.reject(new Error('x')), () => Promise.resolve({ error: 'mode' }), () => Promise.resolve({}) ]) {
		const t = home({ nat: 'restricted', nat_active: 'restricted' }, { reply });
		await t.page.setNat('symmetric');
		assert.equal(t.box().value, 'restricted');
		assert.equal(t.badge(), '連接埠限制型');
		assert.match(t.note(), /設定失敗/);
		assert.equal(t.page.natBusy, false);
	}
});
