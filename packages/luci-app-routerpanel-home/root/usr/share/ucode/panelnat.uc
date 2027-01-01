/*
 * The type of NAT, as rules of nftables in a table of their own.
 *
 * restricted: what firewall4 does itself, so no table at all.
 * cone:       a UDP port that a device uses towards the internet can be reached from any address.
 * symmetric:  every connection gets a random port.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

export const MODES = [ 'cone', 'restricted', 'symmetric' ];
const TABLE = 'table inet panel_nat';

export function valid_mode(m) {
	return index(MODES, m) >= 0 ? m : 'restricted';
};

/* "5000", "5000-5010" or "5000:5010" of the firewall config. Returns null for anything else. */
export function parse_ports(s) {
	const m = match(`${s ?? ''}`, /^([0-9]{1,5})([-:]([0-9]{1,5}))?$/);
	if (!m)
		return null;
	const a = +m[1], b = m[3] != null ? +m[3] : a;
	return a >= 1 && b <= 65535 && a <= b ? [ a, b ] : null;
};

/* Sorted and without overlaps, which a set of nftables refuses. */
export function merge_ports(list) {
	const out = [];
	for (let r in sort(filter(list, r => r != null), (x, y) => x[0] - y[0] || x[1] - y[1])) {
		const last = out[length(out) - 1];
		if (last && r[0] <= last[1] + 1)
			last[1] = max(last[1], r[1]);
		else
			push(out, [ r[0], r[1] ]);
	}
	return out;
};

/* own: UDP ports the router itself answers on, those never go to a device. */
export function rules(mode, devices, own) {
	const clear = `${TABLE}\ndelete ${TABLE}\n`;
	devices = uniq(sort(filter(devices, d => match(d ?? '', /^[A-Za-z0-9_.@-]{1,15}$/))));
	if (valid_mode(mode) == 'restricted' || !length(devices))
		return clear;
	const wan = `{ ${join(', ', map(devices, d => `"${d}"`))} }`;
	if (mode == 'symmetric')
		/* Before firewall4. Not for the router itself: VPNs need their port. */
		return clear + `${TABLE} {
	chain srcnat {
		type nat hook postrouting priority 99; policy accept;
		oifname ${wan} meta nfproto ipv4 meta l4proto { tcp, udp } fib saddr type != local masquerade fully-random
	}
}
`;
	const ports = merge_ports(own ?? []);
	const not = length(ports) ? join(', ', map(ports, p => p[0] == p[1] ? `${p[0]}` : `${p[0]}-${p[1]}`)) : null;
	const skip = what => not ? ` udp ${what} != { ${not} }` : '';
	/* After firewall4, so its port forwards come first. */
	return clear + `${TABLE} {
	map cone {
		typeof udp sport : ip saddr . udp sport
		size 16384
		flags dynamic,timeout
		timeout 5m
	}
	chain learn {
		type filter hook forward priority 1; policy accept;
		oifname ${wan} meta nfproto ipv4 udp sport >= 1024${skip('sport')} update @cone { udp sport : ip saddr . udp sport }
	}
	chain dstnat {
		type nat hook prerouting priority -90; policy accept;
		iifname ${wan} meta nfproto ipv4 fib daddr type local udp dport >= 1024${skip('dport')} dnat ip to udp dport map @cone
	}
}
`;
};
