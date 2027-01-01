// Run with node --test tests/filter.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

/* Just enough of a page to read its text and press its buttons. */
function page(answers) {
	const ids = {}, calls = [];
	class Node {
		constructor(tag, attrs, kids) {
			this.tag = tag; this.attrs = attrs || {}; this.kids = []; this.hidden = 'hidden' in this.attrs; this.disabled = 'disabled' in this.attrs; this.value = this.attrs.value ?? '';
			if (this.attrs.id) ids[this.attrs.id] = this;
			this.replaceChildren(...(Array.isArray(kids) ? kids : kids == null ? [] : [ kids ]));
		}
		/* The same as in a browser: whatever is no node becomes text, null as well. */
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
		E: (tag, attrs, kids) => new Node(tag, attrs, kids), view: base, baseclass: base, ui: {}, uci: {}, poll: { add() {} },
		document: { getElementById: id => ids[id], head: { querySelector: () => null } }, L: { resource: p => p },
		requestAnimationFrame: fn => fn(), setTimeout: fn => fn(),
		rpc: { declare: ({ method }) => async (...args) => { calls.push([ method, ...args ]); const a = answers[method]; return typeof a === 'function' ? a(...args) : a ?? {}; } }
	};
	const load = file => new Function(...Object.keys(env), readFileSync(file, 'utf8'))(...Object.values(env));
	env.rp = load(join(__dirname, '../../luci-app-routerpanel/htdocs/luci-static/resources/routerpanel/common.js'));
	env.rp.confirm = async () => answers.confirm !== false;
	const view = load(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/filter.js'));
	const root = view.render(answers.status);
	return { root, ids, calls, view, button: text => root.all().find(n => n.tag === 'button' && n.text === text), press: b => b.attrs.click({ currentTarget: b, target: b }) };
}
const pihole = { url: 'http://192.168.1.2:8000', total: 1234, blocked: 100, percent: 8.1, list: 5000, updated: 1, blocking: 'enabled', timer: null, top: [], update: null };
const crowdsec = { enabled: true, ipv4: true, ipv6: false, log: false, running: true, server: 'ok', listed4: 5, listed6: 0, dropped: 1 };
const dns = { used: true, first: true, strict: true, answers: true, spare: [ '1.1.1.1' ] };
const settle = () => new Promise(r => setImmediate(r));

test('before there is a connection only the other parts are shown', () => {
	const p = page({ status: { pihole: { error: 'setup' }, dns: null, crowdsec } });
	assert.match(p.root.text, /還沒有設定連線/);
	assert.match(p.root.text, /防護中/);
	assert.doesNotMatch(p.root.text, /自訂網域|備用 DNS|null|undefined/);
	assert.equal(p.ids['pf-cs-ipv6'].checked, false);
});

test('numbers, and no null or undefined anywhere', async () => {
	const p = page({ status: { pihole, dns, crowdsec: null }, domains: { rules: [ { domain: 'a.com', name: 'a.com', type: 'deny', kind: 'exact', enabled: true, sub: false } ] } });
	await settle();
	assert.match(p.root.text, /1,234 次/);
	assert.match(p.root.text, /a\.com 封鎖/);
	assert.doesNotMatch(p.root.text, /null|undefined|CrowdSec/);
});

test('what DNS does', () => {
	const text = d => page({ status: { pihole, dns: { ...dns, ...d }, crowdsec }, domains: { rules: [] } }).view.dns.text;
	assert.match(text({}), /正常回應.*1\.1\.1\.1/s);
	assert.match(text({ strict: false }), /部分查詢/);
	assert.match(text({ strict: false, spare: [] }), /正常回應/);
	assert.match(text({ answers: false }), /由備用 DNS 回答/);
	assert.match(text({ answers: false, spare: [] }), /無法查詢網址/);
	assert.match(text({ used: false }), /沒有使用這台 Pi-hole/);
});

test('pausing, and leaving alone what was not confirmed', async () => {
	const p = page({ status: { pihole, dns, crowdsec }, domains: { rules: [] }, blocking: { ok: true }, confirm: false });
	await p.press(p.button('暫停 5 分鐘'));
	assert.deepEqual(p.calls.find(c => c[0] === 'blocking'), [ 'blocking', false, 300 ]);
	await p.press(p.button('關閉過濾'));
	assert.equal(p.calls.filter(c => c[0] === 'blocking').length, 1);
	p.ids['pf-fallback'].checked = false;
	await p.ids['pf-fallback'].attrs.change({ target: p.ids['pf-fallback'] });
	assert.equal(p.ids['pf-fallback'].checked, true);
	assert.ok(!p.calls.some(c => c[0] === 'fallback'));
});

test('a refused change is explained, and the button works again', async () => {
	const p = page({ status: { pihole, dns, crowdsec }, domains: { rules: [] }, domain_add: { error: 'exists' } });
	p.ids['pf-domain'].value = 'https://Ads.Example.com/x?y';
	const b = p.button('封鎖');
	await p.press(b);
	assert.deepEqual(p.calls.find(c => c[0] === 'domain_add'), [ 'domain_add', 'deny', 'ads.example.com', true ]);
	assert.match(p.view.errors.text, /已經在清單裡/);
	assert.equal(b.disabled, false);
});
