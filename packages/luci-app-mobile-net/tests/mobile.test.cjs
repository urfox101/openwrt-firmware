// Run with node --test. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

/* Just enough of a page to read its text and press its buttons. */
async function page({ config = {}, files = {}, exec = {}, interfaces = [], confirm = true }) {
	const ids = {}, calls = [];
	class Node {
		constructor(tag, attrs, kids) {
			this.tag = tag; this.attrs = attrs || {}; this.kids = []; this.hidden = 'hidden' in this.attrs; this.value = this.attrs.value ?? ''; this.disabled = 'disabled' in this.attrs;
			if (this.attrs.id) ids[this.attrs.id] = this;
			this.replaceChildren(...(Array.isArray(kids) ? kids : kids == null ? [] : [ kids ]));
		}
		replaceChildren(...kids) { this.kids = kids.map(k => k instanceof Node ? k : String(k)); }
		addEventListener(name, fn) { this.attrs[name] = fn; }
		querySelector() { return this.all().find(n => n.attrs.id) || null; }
		setAttribute(k, v) { this.attrs[k] = v; }
		scrollIntoView() {}
		all() { return [ this, ...this.kids.flatMap(k => k instanceof Node ? k.all() : []) ]; }
		get text() { return this.hidden ? '' : this.kids.map(k => k instanceof Node ? k.text : k).join(' '); }
	}
	const base = { extend: o => o };
	const env = {
		E: (tag, attrs, kids) => new Node(tag, attrs, kids), view: base, baseclass: base, poll: { add() {} },
		ui: { changes: { apply: async () => calls.push([ 'apply' ]) }, addTimeLimitedNotification() {}, uploadFile: async p => calls.push([ 'upload', p ]) },
		uci: { load: async () => {}, get: (c, s, o) => config[o], set: (c, s, o, v) => { calls.push([ 'set', o, v ]); config[o] = v; }, unset: (c, s, o) => { calls.push([ 'unset', o ]); delete config[o]; }, save: async () => {}, sections: () => [] },
		fs: {
			read: async p => { if (!(p in files)) throw new Error('not found'); return files[p]; },
			write: async (...a) => { calls.push([ 'write', ...a ]); }, remove: async p => { calls.push([ 'remove', p ]); },
			exec: async (p, a) => { calls.push([ 'exec', p, ...a ]); const r = exec[a[0]]; return typeof r === 'object' ? r : { code: 0, stdout: r ?? '', stderr: '' }; }
		},
		document: { getElementById: id => ids[id], head: { querySelector: () => null } }, L: { resource: p => p, resolveDefault: (p, d) => Promise.resolve(p).catch(() => d) },
		requestAnimationFrame: fn => fn(), setTimeout: fn => fn(),
		rpc: { declare: () => async () => interfaces }
	};
	const load = file => new Function(...Object.keys(env), readFileSync(file, 'utf8'))(...Object.values(env));
	env.rp = load(join(__dirname, '../../luci-app-routerpanel/htdocs/luci-static/resources/routerpanel/common.js'));
	env.rp.confirm = async () => confirm;
	const view = load(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/mobile.js'));
	const root = view.render(await view.load());
	const button = text => root.all().find(n => n.tag === 'button' && n.text === text);
	const press = b => b.attrs.click({ currentTarget: b, target: b });
	assert.doesNotMatch(root.text, /null|undefined|NaN|\[object/);
	return { root, ids, calls, view, button, press };
}

const stick = { kind: 'mbim', device: 'wwan0', control: '/dev/cdc-wdm0', driver: 'cdc_mbim', name: 'Quectel EM05', id: '2c7c:030a' };
const up = [ { interface: 'lan' }, { interface: 'mobile', 'ipv4-address': [ { address: '10.1.2.3' } ] } ];
const state = async o => (await page({ config: { enabled: '1' }, ...o, exec: { detect: JSON.stringify(o.modems || [ stick ]) }, files: o.status ? { '/var/run/mobile-net.json': JSON.stringify(o.status) } : {} })).view.state.text;

test('the state of the modem', async () => {
	assert.match(await state({ modems: [] }), /沒有插入/);
	assert.match(await state({ modems: [ { ...stick, kind: 'unknown', driver: 'qmi_wwan' } ] }), /不支援.*qmi_wwan/s);
	assert.match(await state({ config: {} }), /沒有啟用/);
	assert.match(await state({}), /連線中/);
	assert.match(await state({ interfaces: up, status: { state: 'connected', error: '', network: '中華電信', roaming: false, signal: -73 } }), /已連線.*10\.1\.2\.3.*中華電信.*-73 dBm/s);
	assert.match(await state({ interfaces: [ { interface: 'mobile', errors: [ { code: 'PIN_WRONG' } ] } ] }), /PIN 碼不正確/);
	assert.match(await state({ modems: [ { ...stick, kind: 'net', driver: 'cdc_ether', name: 'HUAWEI' } ], interfaces: [ { interface: 'mobile_4', 'ipv4-address': [ { address: '192.168.8.100' } ] } ] }), /已連線.*網卡自己撥號.*192\.168\.8\.100/s);
});

test('a wrong PIN is refused, and roaming asks first', async () => {
	const p = await page({ exec: { detect: '[]' }, confirm: false }), go = p.button('套用本頁面設定');
	p.ids['mn-pin'].value = '12';
	await p.press(go);
	assert.match(p.view.errors.text, /PIN/);
	p.ids['mn-pin'].value = '1234'; p.ids['mn-roaming'].checked = true;
	await p.press(go);
	assert.ok(!p.calls.some(c => c[0] === 'set'));
	p.ids['mn-roaming'].checked = false; p.ids['mn-on'].checked = true;
	await p.press(go);
	assert.ok(p.calls.some(c => c[1] === 'pin' && c[2] === '1234') && p.calls.some(c => c[1] === 'enabled' && c[2] === '1') && p.calls.at(-1)[0] === 'apply');
});
