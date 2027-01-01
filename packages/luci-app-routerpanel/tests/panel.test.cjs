// Run with node --test tests/panel.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

function panel() {
	const calls = [], document = { hidden: false };
	const data = {
		getWirelessDevices: {}, getNetworkDevices: {}, getHostHints: {},
		dump: [ { interface: 'lan' } ], assoclist: [], freqlist: [], getTimezones: {}
	};
	const configs = {
		'wifi-device': [ { '.name': 'radio0', band: '2g', type: 'mtwifi' }, { '.name': 'radio1', band: '5g', type: 'mtwifi' } ],
		'wifi-iface': []
	};
	for (const [ i, dev ] of configs['wifi-device'].entries()) {
		const section = 'main' + i;
		configs['wifi-iface'].push({ '.name': section, device: dev['.name'], network: 'lan' });
		data.getWirelessDevices[dev['.name']] = { up: true, interfaces: [ { section, ifname: 'ap' + i } ] };
	}
	const rpc = { declare: ({ method }) => async device => {
		calls.push(device ? method + '/' + device : method);
		if (data[method] instanceof Error) throw data[method];
		return data[method];
	} };
	const uci = {
		load: async name => { if (name === 'usteer' || name === 'routermode') throw Error('not installed'); },
		sections: (_, type) => configs[type] || [], get: () => undefined
	};
	const base = { extend: o => o };
	const env = {
		document, rpc, uci, view: base, baseclass: base, ui: { menu: { load: async () => ({}) } },
		L: { resolveDefault: (p, fallback) => p.catch(() => fallback) },
		fs: { exec: async () => { calls.push('ping'); return { code: 0, stdout: 'time=8 ms' }; } }
	};
	function load(file) {
		const source = readFileSync(join(__dirname, '../htdocs/luci-static/resources', file + '.js'), 'utf8');
		return new Function(...Object.keys(env), source)(...Object.values(env));
	}
	env.rp = load('routerpanel/common');
	return { calls, data, configs, document, uci, rp: env.rp, view: name => load('view/routerpanel/' + name) };
}

test('settings needs only time zones and live interfaces, even without router mode', async () => {
	const p = panel();
	p.data.getWirelessDevices = Error('offline');
	const result = await p.view('setup').load();
	assert.deepEqual(result[1], p.data.dump);
	assert.deepEqual(p.calls.sort(), [ 'dump', 'getTimezones' ]);
});

test('Wi-Fi waits for UCI and filters channels without querying the map or clients', async () => {
	const p = panel();
	p.data.getHostHints = Error('offline');
	p.data.freqlist = [ { band: 2, channel: 6 }, { band: 5, channel: 36 }, { band: 5, channel: 52, restricted: true } ];
	let ready;
	const original = p.uci.load;
	p.uci.load = name => name === 'wireless' ? new Promise(resolve => { ready = resolve; }) : original(name);
	const pending = p.view('wifi').load();
	assert.deepEqual(p.calls, [ 'getWirelessDevices' ]);
	ready();
	const radios = await pending;
	assert.deepEqual(radios.map(r => [ r.enabled, r.channels ]), [ [ true, [ 6 ] ], [ true, [ 36 ] ] ]);
	assert.deepEqual(p.calls, [ 'getWirelessDevices', 'freqlist/ap0', 'freqlist/ap1' ]);
});

test('Wi-Fi handles a missing live interface, failed frequency query and no radios', async () => {
	const p = panel();
	p.data.freqlist = Error('unavailable');
	delete p.data.getWirelessDevices.radio1;
	const wifi = p.view('wifi');
	const radios = await wifi.load();
	assert.equal(radios[1].up, false);
	assert.ok(radios[1].channels.includes(149));
	assert.ok(p.calls.includes('freqlist/radio1'));
	p.configs['wifi-device'] = [];
	assert.deepEqual(await wifi.load(), []);
});

test('map keeps gateway first, sorts IPs numerically and excludes parent ports and wireless clients', async () => {
	const p = panel(), map = p.view('map');
	p.data.getNetworkDevices = { eth0: { name: 'eth0' }, lan1: { name: 'lan1', parent: 'eth0' } };
	p.data.assoclist = [ { mac: 'aa' } ];
	p.data.getHostHints = { AA: { ipaddrs: [ '10.0.0.1' ] }, BB: { ipaddrs: [ '10.0.0.10' ] },
		CC: { ipaddrs: [ '10.0.0.2' ] }, DD: { ipaddrs: [ '10.0.0.254' ] } };
	p.data.dump[0].up = true;
	p.data.dump[0].route = [ { target: '0.0.0.0', mask: 0, nexthop: '10.0.0.254' } ];
	const state = map.digest(await map.load());
	assert.deepEqual(state.ports.map(x => x.name), [ 'lan1' ]);
	assert.deepEqual(state.others.map(x => x.mac), [ 'DD', 'CC', 'BB' ]);
	assert.deepEqual(state.radios.map(r => r.clients.length), [ 1, 1 ]);
});

test('map drops stale rates after a counter reset, missing samples and disconnect', async () => {
	const p = panel(), map = p.view('map');
	let time = 0;
	async function sample(bytes, carrier = true) {
		p.data.getNetworkDevices = { lan1: { name: 'lan1', link: { carrier },
			stats: bytes == null ? null : { rx_bytes: bytes, tx_bytes: bytes * 2 } } };
		map.digest({ ...await map.load(), time: time += 5000 });
		return map.rates.lan1;
	}
	await sample(100);
	assert.deepEqual(await sample(200), { rx: 20, tx: 40 });
	assert.equal(await sample(0), undefined);
	assert.equal(await sample(null), undefined);
	assert.equal(await sample(100), undefined);
	assert.equal(await sample(120, false), undefined);
	assert.equal(await sample(140), undefined);
	assert.deepEqual(await sample(160), { rx: 4, tx: 8 });
});

test('hidden map skips polling and recovers on the next visible tick after an RPC error', async () => {
	const p = panel(), map = p.view('map');
	let draws = 0;
	map.draw = () => draws++;
	map.prev = {};
	p.document.hidden = true;
	await map.refresh();
	assert.deepEqual(p.calls, []);
	assert.equal(map.prev, null);
	p.document.hidden = false;
	p.data.dump = Error('offline');
	await map.refresh();
	assert.equal(draws, 0);
	p.data.dump = [];
	await map.refresh();
	assert.equal(draws, 1);
	assert.equal(map.net.ms, 8);
	assert.equal(p.calls.filter(x => x === 'ping').length, 1);
});


test('pages that are switched off count as missing', () => {
	const rp = panel().rp, tree = { children: { admin: { satisfied: true, children: { a: { satisfied: false, children: { b: { satisfied: true } } }, c: {} } } } };
	assert.equal(rp.available(tree, 'admin/a'), false);
	assert.equal(rp.available(tree, 'admin/a/b'), false);
	assert.equal(rp.available(tree, 'admin/c'), true);
	assert.equal(rp.available({}, 'admin'), false);
});

/* Just enough of a page: fields can be found by id and have a value. */
function wifiPage(p) {
	const fields = {};
	p.document.getElementById = id => fields[id];
	const rp = p.rp, rows = {};
	rp.select = (id, options, value) => fields[id] = { id, options, value };
	rp.toggle = (id, on) => fields[id] = { id, checked: !!on };
	rp.input = (id, value) => fields[id] = { id, value };
	rp.row = (label, field) => rows[label] = field;
	rp.section = (...x) => x;
	rp.h = (...x) => x;
	return { fields, rows, view: p.view('wifi') };
}

test('each band has its own threshold for weak devices, and saving leaves the other one alone', async () => {
	const p = panel(), ifaces = p.configs['wifi-iface'];
	ifaces[0].kicklow = '0';
	ifaces[1].kicklow = '-82';
	const { fields, rows, view } = wifiPage(p);
	view.radios = await view.load();
	view.roamingSection();
	assert.deepEqual(Object.keys(rows).filter(r => r.startsWith('剔除')), [ '剔除弱訊號裝置（2.4 GHz）', '剔除弱訊號裝置（5 GHz）' ]);
	const a = fields['roam-kick-radio0'], b = fields['roam-kick-radio1'];
	assert.deepEqual([ a.value, b.value ], [ '0', '-82' ]);
	const best = f => f.options.filter(o => o[1].includes('建議')).map(o => o[0]);
	assert.deepEqual([ best(a), best(b) ], [ [ '0' ], [ '-82' ] ]);
	const saved = () => { const out = []; view.commitRoaming((...x) => out.push(x)); return out; };
	assert.deepEqual(saved(), []);
	b.value = '-80';
	assert.deepEqual(saved(), [ [ 'main1', 'kicklow', '-80' ] ]);
});
