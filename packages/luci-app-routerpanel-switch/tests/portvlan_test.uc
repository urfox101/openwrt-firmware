/* ucode -L <package>/root/usr/share/ucode tests/portvlan_test.uc <empty dir> */
'use strict';
import { cursor } from 'uci';
import { writefile } from 'fs';
import { active, wanted, commands, missing, jumbo, frame_limit } from 'portvlan';

let bad = 0, n = 0;
const ok = (what, got, want) => { n++; if (sprintf('%J', got) != sprintf('%J', want)) { bad++; warn(sprintf('FAIL %s: got %J, want %J\n', what, got, want)); } };
const load = text => { writefile(`${ARGV[0]}/network`, text); return cursor(ARGV[0], `${ARGV[0]}/save`); };
const DEV = "config device\n\toption name 'br-lan'\n\toption type 'bridge'\n";
const ON = DEV + "\toption vlan_filtering '1'\n";
const PV = "config portvlan 'pv20'\n\toption vid '20'\n\tlist ports 'lan2:u'\n\tlist ports 'eth1:t'\nconfig portvlan 'pv30'\n\toption vid '30'\n\tlist ports 'lan2:u'\n\tlist ports 'eth1:t'\n";
const HOME = { vlan: 1, flags: [ 'PVID', 'Egress Untagged' ] };
const line = l => map(l, c => join(' ', c));

ok('off', active(load(DEV + PV)), false);
ok('on', active(load(ON + PV)), true);
ok('VLANs of netifd', active(load(ON + PV + "config bridge-vlan\n\toption device 'br-lan'\n\toption vlan '5'\n")), false);

let w = wanted(load(ON + PV), { ra1: [ 'vlan30' ], ra0: [ 'lan' ] });
ok('vids', w.vids, [ 20, 30 ]);
ok('first untagged wins', w.untagged, { lan2: 20, ra1: 30 });
ok('tagged', w.tagged, { eth1: [ 20, 30 ] });
for (let v in [ '0', '1', '4095', 'x', '20;reboot', '' ])
	ok(`bad vid ${v}`, wanted(load(`config portvlan\n\toption vid '${v}'\n\tlist ports 'lan1:u'\n`), {}).vids, []);
ok('bad port', wanted(load("config portvlan\n\toption vid '9'\n\tlist ports 'lan1;x:u'\n\tlist ports 'lan1'\n"), {}).untagged, {});

const fresh = map([ 'br-lan', 'lan1', 'lan2', 'eth1', 'ra0', 'ra1', 'br-guest' ], i => ({ ifname: i, vlans: [ HOME ] }));
const ports = [ 'lan1', 'lan2', 'eth1', 'ra0', 'ra1' ];
ok('from scratch', line(commands(w, fresh, ports)), [
	'bridge vlan add dev br-lan vid 20 self', 'bridge vlan add dev br-lan vid 30 self',
	'bridge vlan del dev lan2 vid 1', 'bridge vlan add dev lan2 vid 20 pvid untagged',
	'bridge vlan add dev eth1 vid 20', 'bridge vlan add dev eth1 vid 30',
	'bridge vlan del dev ra1 vid 1', 'bridge vlan add dev ra1 vid 30 pvid untagged' ]);
const done = [
	{ ifname: 'br-lan', vlans: [ HOME, { vlan: 20, flags: [] }, { vlan: 30, flags: [] } ] }, { ifname: 'lan1', vlans: [ HOME ] }, { ifname: 'ra0', vlans: [ HOME ] },
	{ ifname: 'lan2', vlans: [ { vlan: 20, flags: [ 'PVID', 'Egress Untagged' ] } ] }, { ifname: 'eth1', vlans: [ HOME, { vlan: 20, flags: [] }, { vlan: 30, flags: [] } ] },
	{ ifname: 'ra1', vlans: [ { vlan: 30, flags: [ 'PVID', 'Egress Untagged' ] } ] } ];
ok('nothing left to do', commands(w, done, ports), []);
ok('all removed', line(commands(wanted(load(ON), {}), done, [ 'lan2' ])), [
	'bridge vlan del dev br-lan vid 20 self', 'bridge vlan del dev br-lan vid 30 self',
	'bridge vlan del dev lan2 vid 20', 'bridge vlan add dev lan2 vid 1 pvid untagged' ]);
ok('range', slice(line(commands(w, [ { ifname: 'lan1', vlans: [ HOME, { vlan: 7, vlanEnd: 8, flags: [] } ] } ], [ 'lan1' ])), -2), [ 'bridge vlan del dev lan1 vid 7', 'bridge vlan del dev lan1 vid 8' ]);

ok('Wi-Fi to attach', missing(w, { ra1: [ 'vlan30' ], ra0: [ 'lan' ], ra2: [ 'vlan99' ], rax1: [ 'vlan20' ] }, [ 'ra0', 'rax1' ]), [ 'ra1' ]);
ok('jumbo off', jumbo(load(DEV)), false);
ok('jumbo on', jumbo(load("config portswitch 'ports'\n\toption jumbo '1'\n")), true);
ok('raise', frame_limit(true, 0x3e3c, null), { write: 0x3e2b, save: 0x3c });
ok('raised', frame_limit(true, 0x3e2b, 0x3c), { write: null, save: 0x3c });
ok('the kernel changed it', frame_limit(true, 0x3e0b, 0x3c), { write: 0x3e2b, save: 0x0b });
ok('put back', frame_limit(false, 0x3e2b, 0x3c), { write: 0x3e3c, save: null });
ok('not ours any more', frame_limit(false, 0x3e08, 0x3c), { write: null, save: null });
printf('%d checks, %d failed\n', n, bad);
exit(bad ? 1 : 0);
