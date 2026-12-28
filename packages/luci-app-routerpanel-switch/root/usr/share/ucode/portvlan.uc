/*
 * Which VLANs each port of br-lan has to carry, and the commands to get there.
 *
 * The home network stays VLAN 1, untagged on br-lan itself, so everything that uses
 * br-lan works as without VLANs. With "bridge-vlan" sections the netifd of this
 * release takes VLAN 1 away from Wi-Fi and from br-lan, hence sections of our own:
 *
 *	config portvlan 'pv20'
 *		option vid '20'
 *		option name 'Cameras'
 *		list ports 'lan2:u'	untagged
 *		list ports 'eth1:t'	tagged
 *
 * The network of VLAN 20 is the interface "vlan20" on br-lan.20. A Wi-Fi of that
 * network belongs to the VLAN as well.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

export const BRIDGE = 'br-lan';
export const HOME = 1;

const yes = v => v in [ '1', 'on', 'true', 'yes', 'enabled' ];
const list = v => type(v) == 'array' ? v : v ? split(v, ' ') : [];

/* The bridge is set up for us, and nobody uses the VLANs of netifd on it. */
export function active(uci) {
	let on = false, foreign = false;
	uci.foreach('network', 'device', s => { if (s.name == BRIDGE && yes(s.vlan_filtering)) on = true; });
	uci.foreach('network', 'bridge-vlan', s => { if (s.device == BRIDGE) foreign = true; });
	return on && !foreign;
};

/* wifi: { ifname: [ networks ] }. Returns { vids: [], untagged: { port: vid }, tagged: { port: [ vid ] } } */
export function wanted(uci, wifi) {
	const w = { vids: [], untagged: {}, tagged: {} };
	uci.foreach('network', 'portvlan', s => {
		const vid = match(s.vid ?? '', /^[1-9][0-9]{0,3}$/) ? int(s.vid, 10) : 0;
		if (vid < 2 || vid > 4094 || vid in w.vids || yes(s.disabled))
			return;
		push(w.vids, vid);
		for (let p in list(s.ports)) {
			const m = match(p, /^([A-Za-z0-9_.-]+):([ut])$/);
			if (!m)
				continue;
			if (m[2] == 'u')
				w.untagged[m[1]] ??= vid;
			else
				push(w.tagged[m[1]] ??= [], vid);
		}
		for (let ifname, networks in wifi)
			if (`vlan${vid}` in networks)
				w.untagged[ifname] ??= vid;
	});
	return w;
};

/* Frames up to about 9000 bytes between the LAN jacks: "config portswitch 'ports'", "option jumbo '1'". */
export function jumbo(uci) {
	return yes(uci.get('network', 'ports', 'jumbo'));
};

/* The register GMACCR of the MT7531: bits 0-1 choose the limit, 3 means bits 2-5 in KB. The way to the
 * CPU stays at 2 KB, so the kernel cannot be told by an MTU. saved: the bits before our change or null.
 * Returns { write, save }: what to write, if anything, and what to remember from now on. */
export function frame_limit(on, now, saved) {
	const JUMBO = 10 << 2 | 3, bits = now & 0x3f;
	if (on)
		return { write: bits == JUMBO ? null : now & ~0x3f | JUMBO, save: bits == JUMBO ? saved ?? 0 : bits };
	return { write: saved != null && bits == JUMBO ? now & ~0x3f | saved : null, save: null };
};

/* The Wi-Fi interfaces of VLANs that are not in the bridge yet. netifd leaves them out, because it
 * knows nothing of the VLANs. */
export function missing(w, wifi, members) {
	return sort(filter(keys(wifi), i => !(i in members) && length(filter(w.vids, v => `vlan${v}` in wifi[i]))));
};

/* shown: what "bridge -j vlan show" says, members: the ports of br-lan now. */
export function commands(w, shown, members) {
	const out = [];
	for (let port in [ BRIDGE, ...members ]) {
		const self = port == BRIDGE, own = self ? HOME : w.untagged[port] ?? HOME;
		const want = { [own]: true }, have = {};
		for (let v in (self ? w.vids : w.tagged[port] ?? []))
			if (v != own)
				want[v] = false;
		for (let e in shown)
			if (e.ifname == port)
				for (let v in e.vlans)
					for (let n = v.vlan; n <= (v.vlanEnd ?? v.vlan); n++)
						have[n] = 'PVID' in v.flags && 'Egress Untagged' in v.flags ? true : length(v.flags) ? null : false;
		const tail = self ? [ 'self' ] : [];
		/* Leaving comes first: a port is rather without a network than in the wrong one. */
		for (let n in keys(have))
			if (!(n in want))
				push(out, [ 'bridge', 'vlan', 'del', 'dev', port, 'vid', n, ...tail ]);
		for (let n, plain in want)
			if (!(n in have) || have[n] !== plain)
				push(out, [ 'bridge', 'vlan', 'add', 'dev', port, 'vid', n, ...(plain ? [ 'pvid', 'untagged' ] : []), ...tail ]);
	}
	return out;
};
