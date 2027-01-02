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
	const view = load(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/ftp.js'));
	const root = view.render(await view.load());
	const button = text => root.all().find(n => n.tag === 'button' && n.text === text);
	const press = b => b.attrs.click({ currentTarget: b, target: b });
	assert.doesNotMatch(root.text, /null|undefined|NaN|\[object/);
	return { root, ids, calls, view, button, press };
}

const mounts = { '/proc/mounts': 'usb /mnt/usb tmpfs ro 0 0\n/dev/sda1 /mnt/usb/sda1 ext4 rw,noatime 0 0\n' };

test('needs a password before the first start', async () => {
	const p = await page({ files: mounts });
	assert.match(p.root.text, /已接上：sda1/);
	p.ids['ftp-on'].checked = true;
	await p.press(p.button('套用本頁面設定'));
	assert.match(p.view.errors.text, /先設定密碼/);
	assert.deepEqual(p.calls, []);
});

test('the password goes into a file, not into the settings or arguments', async () => {
	const p = await page({});
	assert.match(p.root.text, /沒有接上硬碟/);
	p.ids['ftp-on'].checked = true;
	p.ids['ftp-password'].value = 'correct horse';
	await p.press(p.button('套用本頁面設定'));
	assert.deepEqual(p.calls.slice(0, 2), [ [ 'write', '/etc/ftp-share/password.new', 'correct horse\n', 384 ], [ 'exec', '/usr/sbin/ftp-share', 'passwd', '/etc/ftp-share/password' ] ]);
	assert.ok(!p.calls.slice(1).flat().some(x => String(x).includes('horse')));
	assert.ok(p.calls.some(c => c[0] === 'set' && c[1] === 'enabled' && c[2] === '1'));
	assert.equal(p.ids['ftp-password'].value, '');
});

test('bad values, and a program that refuses', async () => {
	const p = await page({ exec: { passwd: { code: 1, stderr: 'no space' } } });
	Object.assign(p.ids['ftp-port'], { value: '70000' }); Object.assign(p.ids['ftp-user'], { value: 'a b' });
	await p.press(p.button('套用本頁面設定'));
	assert.match(p.view.errors.text, /帳號.*連接埠/s);
	p.ids['ftp-port'].value = '21'; p.ids['ftp-user'].value = 'usb'; p.ids['ftp-password'].value = 'long enough';
	await p.press(p.button('套用本頁面設定'));
	assert.match(p.view.errors.text, /no space/);
	assert.ok(!p.calls.some(c => c[0] === 'apply'));
});
