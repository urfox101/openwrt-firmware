/*
 * What the Tailscale page needs to know, without touching the system.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

/* "192.168.80.87", 24 -> "192.168.80.0/24" */
export function network_of(address, bits) {
	const p = map(split(address ?? '', '.'), x => int(x, 10));
	if (length(p) != 4 || !(bits >= 8 && bits <= 30))
		return null;
	const net = (p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]) & (0xffffffff << (32 - bits));
	return `${(net >> 24) & 255}.${(net >> 16) & 255}.${(net >> 8) & 255}.${net & 255}/${bits}`;
};

/* The settings as arguments of "tailscale up" and "tailscale set". The router keeps its own DNS. */
export function flags(lan_net, lan, exit) {
	return [ '--accept-dns=false', `--advertise-routes=${lan && lan_net ? lan_net : ''}`, `--advertise-exit-node=${exit ? 'true' : 'false'}` ];
};

/* Sections of /etc/config/firewall. An access point has no way out but its LAN. */
export function firewall(lan, exit, router) {
	return {
		tailnet: { '.type': 'zone', name: 'tailnet', device: [ 'tailscale0' ], input: 'ACCEPT', output: 'ACCEPT', forward: 'REJECT', mtu_fix: '1' },
		tailnet_lan: lan || exit && !router ? { '.type': 'forwarding', src: 'tailnet', dest: 'lan' } : null,
		tailnet_wan: exit && router ? { '.type': 'forwarding', src: 'tailnet', dest: 'wan' } : null
	};
};

const short = p => split(p?.DNSName ?? '', '.')[0] || p?.HostName || '';
const ip4 = p => filter(p?.TailscaleIPs ?? [], a => index(a, ':') < 0)[0];

/* From "tailscale status --json" and "tailscale debug prefs". */
export function summary(s, prefs, lan_net) {
	const self = s?.Self ?? {}, wants = prefs?.AdvertiseRoutes ?? [], has = self.AllowedIPs ?? [];
	const peers = [];
	for (let k, p in s?.Peer ?? {})
		push(peers, { name: short(p), ip: ip4(p), os: p.OS, online: !!p.Online, seen: p.LastSeen });
	const url = s?.AuthURL ?? '';
	return {
		state: s?.BackendState ?? 'NoState',
		/* Only ever a link to the real thing. */
		login: match(url, /^https:\/\/login\.tailscale\.com\/a\/[A-Za-z0-9]+$/) ? url : null,
		name: short(self), ip: ip4(self), tailnet: s?.CurrentTailnet?.Name, version: split(s?.Version ?? '', '-')[0],
		expires: self.KeyExpiry,
		lan: { on: lan_net in wants, approved: lan_net in has },
		exit: { on: '0.0.0.0/0' in wants, approved: '0.0.0.0/0' in has },
		peers: sort(peers, (a, b) => a.online != b.online ? (a.online ? -1 : 1) : a.name < b.name ? -1 : a.name > b.name ? 1 : 0)
	};
};
