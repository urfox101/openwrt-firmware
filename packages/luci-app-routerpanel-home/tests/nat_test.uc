/* Run on a router: ucode -L "$PWD/root/usr/share/ucode" tests/nat_test.uc [cone|symmetric|restricted: only print the rules] */
'use strict';
import { valid_mode, parse_ports, merge_ports, rules } from 'panelnat';

const OWN = [ [ 51820, 51820 ], null, [ 41641, 41641 ], [ 5000, 5010 ], [ 5005, 5020 ] ];
if (ARGV[0]) {
	print(rules(ARGV[0], [ 'pppoe-wan', 'eth1' ], OWN));
	exit(0);
}

let failed = 0;
function is(what, got, want) {
	if (sprintf('%J', got) == sprintf('%J', want))
		return;
	failed++;
	warn(`${what}: got ${got}, expected ${want}\n`);
}
const has = (text, part) => index(text, part) >= 0;

is('modes', map([ 'cone', 'restricted', 'symmetric', 'x', null, '' ], valid_mode), [ 'cone', 'restricted', 'symmetric', 'restricted', 'restricted', 'restricted' ]);
is('ports', map([ '53', '5000-5010', '5000:5010', '9-3', '0', '70000', 'x', null, '1; drop' ], parse_ports), [ [ 53, 53 ], [ 5000, 5010 ], [ 5000, 5010 ], null, null, null, null, null, null ]);
is('merged', merge_ports(OWN), [ [ 5000, 5020 ], [ 41641, 41641 ], [ 51820, 51820 ] ]);
is('next to each other', merge_ports([ [ 7, 8 ], [ 5, 6 ] ]), [ [ 5, 8 ] ]);
is('inside another', merge_ports([ [ 1, 9 ], [ 2, 3 ] ]), [ [ 1, 9 ] ]);

const clear = 'table inet panel_nat\ndelete table inet panel_nat\n';
is('restricted', rules('restricted', [ 'eth1' ], []), clear);
is('unknown mode', rules('open', [ 'eth1' ], []), clear);
is('no WAN', [ rules('cone', [], []), rules('symmetric', [ null ], null) ], [ clear, clear ]);
is('bad name', rules('cone', [ 'a" accept' ], []), clear);

const cone = rules('cone', [ 'pppoe-wan', 'eth1', 'eth1' ], OWN), symmetric = rules('symmetric', [ 'eth1' ], OWN);
is('replaces the old table', [ index(cone, clear), index(symmetric, clear) ], [ 0, 0 ]);
is('devices', has(cone, 'iifname { "eth1", "pppoe-wan" }') && has(cone, 'oifname { "eth1", "pppoe-wan" }'), true);
is('own ports', has(cone, 'udp sport != { 5000-5020, 41641, 51820 }') && has(cone, 'udp dport != { 5000-5020, 41641, 51820 }'), true);
is('no own ports', has(rules('cone', [ 'eth1' ], []), '!= {'), false);
is('cone does not change ports', has(cone, 'masquerade'), false);
is('symmetric', has(symmetric, 'fully-random') && has(symmetric, 'fib saddr type != local') && !has(symmetric, 'dnat'), true);

exit(failed ? 1 : 0);
