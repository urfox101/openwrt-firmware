// Run with node --test tests/order.test.cjs. No router or npm packages needed.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');

const source = readFileSync(join(__dirname, '../htdocs/luci-static/resources/view/routerpanel/switch.js'), 'utf8');
const inOrder = new Function(`${/^const inOrder = .*$/m.exec(source)[0]} return inOrder;`)();

test('jacks are in the order of the case', () => {
	assert.deepEqual(inOrder([ 'lan4', 'lan1', 'eth1', 'lan3', 'lan2' ], true), [ 'eth1', 'lan1', 'lan2', 'lan3', 'lan4' ]);
	assert.deepEqual(inOrder([ 'eth1', 'lan3', 'lan1', 'lan2' ], false), [ 'lan1', 'lan2', 'lan3', 'eth1' ]);
});
