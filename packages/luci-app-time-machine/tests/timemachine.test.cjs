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
	const view = load(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/timemachine.js'));
	const root = view.render(await view.load());
	const button = text => root.all().find(n => n.tag === 'button' && n.text === text);
	const press = b => b.attrs.click({ currentTarget: b, target: b });
	assert.doesNotMatch(root.text, /null|undefined|NaN|\[object/);
	return { root, ids, calls, view, button, press };
}

const mounts = list => ({ '/proc/mounts': list.map(([ d, t, o ]) => `/dev/${d} /mnt/usb/${d} ${t} ${o},noatime 0 0`).join('\n') });
const options = p => p.ids['tm-disk'].kids.map(o => o.text);

test('offers only disks that can take a backup', async () => {
	const p = await page({ files: mounts([ [ 'sda1', 'exfat', 'rw' ], [ 'sdb1', 'ext4', 'rw' ], [ 'sdc1', 'ext4', 'ro' ] ]) });
	assert.deepEqual(options(p), [ '請選擇', 'sdb1' ]);
	assert.doesNotMatch(p.root.text, /不是 ext4/);
	assert.match((await page({ files: mounts([ [ 'sda1', 'exfat', 'rw' ] ]) })).root.text, /不是 ext4.*清除/s);
});

test('a disk that is away stays chosen', async () => {
	const p = await page({ config: { enabled: '1', disk: 'sda1' } });
	assert.match(p.root.text, /等待硬碟 sda1/);
	assert.equal(p.ids['tm-disk'].value, 'sda1');
});

test('saving', async () => {
	const p = await page({ files: mounts([ [ 'sda1', 'ext4', 'rw' ] ]) }), go = p.button('套用本頁面設定');
	p.ids['tm-on'].checked = true;
	p.ids['tm-size'].value = '5';
	await p.press(go);
	assert.match(p.view.errors.text, /選擇.*容量/s);
	Object.assign(p.ids['tm-disk'], { value: 'sda1' }); p.ids['tm-size'].value = '800'; p.ids['tm-password'].value = 'correct horse';
	await p.press(go);
	assert.deepEqual(p.calls[1], [ 'exec', '/usr/sbin/time-machine', 'password', 'usb', '/etc/time-machine/password.new' ]);
	assert.deepEqual(p.calls.filter(c => c[0] === 'set').map(c => c.slice(1)), [ [ 'enabled', '1' ], [ 'disk', 'sda1' ], [ 'size_gb', '800' ] ]);
});
