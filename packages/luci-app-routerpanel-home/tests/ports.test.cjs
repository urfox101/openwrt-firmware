'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const source = readFileSync(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/home.js'), 'utf8');

function home(board_name, speed) {
	const h = (tag, attrs, ...children) => ({
		tag, children: children.flat(Infinity).filter(v => v != null),
		replaceChildren(...items) { this.children = items; },
		querySelectorAll() { return []; }
	});
	const page = new Function('view', 'rpc', 'rp', 'glyphs', 'connections', 'E', 'L', 'document',
		'poll', 'requestAnimationFrame', 'ResizeObserver', source)(
		{ extend: o => o }, { declare() {} }, { h }, { get() {} }, { choice: h },
		h, { resource() {}, url() {} }, { head: { querySelector() {} } },
		{ add() {} }, () => {}, class { observe() {} });
	const ports = [ { name: 'eth1', speed, up: true, uplink: true }, { name: 'lan1', up: false } ];
	const devices = [ { name: 'desktop', online: true, port: 'eth1' } ];
	page.render([ { ports, devices, usb: { devices: [] } }, {}, {}, { board_name } ]);
	page.drawPorts();
	page.drawDevices();
	return page;
}

function text(node) {
	return node.children ? node.children.map(text).join('') : String(node);
}

function portRows(page) {
	return page.ports.children.map(li => li.children.map(text));
}

test('EA0326GMP shows the physical WAN jack in AP mode, independently of link speed and uplink', () => {
	const page = home('nokia,ea0326gmp', 1000);
	assert.deepEqual(portRows(page), [ [ '', 'LAN 1', '未連接' ], [ '上層', 'WAN 孔', '1G' ] ]);
	assert.match(text(page.table), /有線WAN 孔/);
	page.s.ports = [ { name: 'eth1', up: false }, { name: 'lan1', up: true, speed: 100, uplink: true } ];
	page.drawPorts();
	assert.deepEqual(portRows(page), [ [ '上層', 'LAN 1', '100M' ], [ '', 'WAN 孔', '未連接' ] ]);
});

test('router mode indicates the WAN role separately from the jack name', () => {
	const page = home('nokia,ea0326gmp', 100);
	page.s.ports = [ { name: 'eth1', up: true, speed: 100, wan: true } ];
	page.drawPorts();
	assert.deepEqual(portRows(page), [ [ '外網', 'WAN 孔', '100M' ] ]);
});

test('RE-CP-03 keeps its 2.5G label with a 1G link', () => {
	const page = home('jdcloud,re-cp-03', 1000);
	assert.deepEqual(portRows(page)[0], [ '上層', '2.5G 孔', '1G' ]);
	assert.match(text(page.table), /有線2\.5G 孔/);
});

test('RE-CP-03 shows its jacks in the order of the case, whichever is the WAN', () => {
	const page = home('jdcloud,re-cp-03', 1000);
	page.s.ports = [ 'lan4', 'lan2', 'eth1', 'lan1', 'lan3' ].map(name => ({ name, up: false, wan: name === 'lan4' }));
	page.drawPorts();
	assert.deepEqual(portRows(page).map(r => r[1]), [ '2.5G 孔', 'LAN 1', 'LAN 2', 'LAN 3', 'LAN 4' ]);
});

test('TUF-AX6000 and TX-AX6000 show the WAN jack after the LAN ones', () => {
	const page = home('asus,tuf-ax6000', 2500);
	assert.deepEqual(portRows(page), [ [ '', 'LAN 1', '未連接' ], [ '上層', 'WAN 孔', '2.5G' ] ]);
});

test('unrecognized boards do not guess the eth1 connector speed', () => {
	const page = home(undefined, 100);
	assert.deepEqual(portRows(page)[1], [ '上層', 'eth1', '100M' ]);
	assert.match(text(page.table), /有線eth1/);
});
