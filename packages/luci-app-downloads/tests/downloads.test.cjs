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
	const view = load(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/downloads.js'));
	const root = view.render(await view.load());
	const button = text => root.all().find(n => n.tag === 'button' && n.text === text);
	const press = b => b.attrs.click({ currentTarget: b, target: b });
	assert.doesNotMatch(root.text, /null|undefined|NaN|\[object/);
	return { root, ids, calls, view, button, press };
}

const task = o => ({ id: 1, kind: 'url', state: 'active', phase: 'active', name: 'a.iso', size: 4e9, done: 1e9, sent: 0, speed: 1e7, peers: 0, error: '', ...o });
const list = (tasks, more) => ({ list: JSON.stringify({ problem: '', directory: '/mnt/usb/sda1/Downloads', free: 5e11, tasks, ...more }) });
const config = { enabled: '1', disk: 'sda1' };

test('what the downloads do', async () => {
	const text = async t => (await page({ config, exec: list([ task(t) ]) })).view.list.text;
	assert.match(await text({}), /剩餘 500\.00 GB.*1\.00 GB \/ 4\.00 GB（25%），每秒 10\.0 MB，剩下約 5 分鐘/s);
	assert.match(await text({ size: 0, done: 0, speed: 0 }), /連線中/);
	assert.match(await text({ kind: 'magnet', phase: 'metadata', size: 0, done: 0, peers: 3 }), /種子內容，已連上 3 人/);
	assert.match(await text({ state: 'failed', error: 'No space left on device' }), /空間不足.*重試/s);
	assert.match(await text({ state: 'done' }), /完成，4\.00 GB/);
	assert.match((await page({ config, exec: list([], { problem: 'no disk', free: undefined, directory: undefined }) })).view.list.text, /沒有接上/);
});

test('nothing to add while the service is off', async () => {
	const p = await page({ exec: { list: { code: 1, stderr: 'downloads: the service does not run' } } });
	assert.match(p.root.text, /沒有啟用/);
	assert.doesNotMatch(p.root.text, /新增下載/);
});

test('adding', async () => {
	const p = await page({ config, exec: { ...list([]), 'add-file': { code: 1, stderr: 'downloads: not a torrent file\n' } } }), last = () => p.calls.filter(c => c[2] !== 'list').at(-1);
	p.ids['dl-url'].value = '-x file:///etc/passwd';
	await p.press(p.button('下載'));
	assert.match(p.view.errors.text, /請貼上/);
	assert.equal(last(), undefined);
	p.ids['dl-url'].value = ' magnet:?xt=urn:btih:abc&tr=x ';
	await p.press(p.button('下載'));
	assert.deepEqual(last(), [ 'exec', '/usr/sbin/downloads', 'add', 'magnet:?xt=urn:btih:abc&tr=x' ]);
	assert.equal(p.ids['dl-url'].value, '');
	await p.press(p.button('選擇種子檔'));
	assert.match(p.view.errors.text, /不是有效的種子檔/);
	assert.deepEqual(last(), [ 'remove', '/tmp/downloads-upload.torrent' ]);
});

test('removing asks first, unless it is done', async () => {
	for (const [ state, n ] of [ [ 'active', 0 ], [ 'done', 1 ] ]) {
		const p = await page({ config, exec: list([ task({ state }) ]), confirm: false });
		await p.press(p.button('移除'));
		assert.equal(p.calls.filter(c => c[2] === 'remove').length, n);
	}
});
