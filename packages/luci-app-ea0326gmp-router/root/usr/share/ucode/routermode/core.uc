/*
 * Operating modes of the EA0326GMP: which ports, addresses and services belong
 * to a router and which to an access point.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

const BRIDGE = 'br-lan';
export const JACKS = [ 'lan1', 'lan2', 'lan3', 'eth1' ];
/* What each mode remembers while the other one is in use. */
const KEEP = {
	router: [ [ 'network', 'lan' ], [ 'network', 'wan' ], [ 'network', 'wan6' ], [ 'dhcp', 'lan' ] ],
	ap: [ [ 'network', 'lan' ], [ 'dhcp', 'lan' ] ]
};
export const SERVICES = [ 'netguard-vpn', 'netguard', 'wan-detect', 'ddns', 'miniupnpd', 'https-dns-proxy', 'eqos', 'banip', 'adblock-fast' ];
export const VPNS = [ 'wgserver', 'wgclient' ];

const yes = v => v in [ '1', 'on', 'true', 'yes', 'enabled' ];
const list = v => type(v) == 'array' ? v : v ? split(v, ' ') : [];

function copy(uci, from, to) {
	const s = uci.get_all(from[0], from[1]);
	uci.delete(to[0], to[1]);
	if (!s)
		return false;
	uci.set(to[0], to[1], s['.type']);
	for (let k, v in s)
		if (substr(k, 0, 1) != '.')
			uci.set(to[0], to[1], k, v);
	return true;
}

function stash(uci, mode) {
	for (let s in KEEP[mode])
		copy(uci, s, [ 'routermode', `${mode}_${s[0]}_${s[1]}` ]);
}

function unstash(uci, mode) {
	if (!uci.get('routermode', `${mode}_network_lan`))
		return false;
	for (let s in KEEP[mode])
		copy(uci, [ 'routermode', `${mode}_${s[0]}_${s[1]}` ], s);
	return true;
}

/* The jacks of br-lan; interfaces of other kinds and VLANs stay as they are. */
function set_jacks(uci, wanted) {
	uci.foreach('network', 'device', s => {
		if (s.name != BRIDGE)
			return;
		const ports = filter(list(s.ports), p => !(p in JACKS) || p in wanted);
		for (let p in wanted)
			if (!(p in ports))
				push(ports, p);
		uci.set('network', s['.name'], 'ports', ports);
	});
}

export function repeater_on(uci) {
	return uci.get('wireless', 'repeater', 'mode') == 'sta' && !yes(uci.get('wireless', 'repeater', 'disabled'));
};

/* For a unit that had its settings before this program came along. */
export function detect(uci) {
	const wan = uci.get('network', 'wan', 'device');
	let bridged = false;
	uci.foreach('network', 'device', s => { if (s.name == BRIDGE && wan in list(s.ports)) bridged = true; });
	return wan && !bridged && uci.get('network', 'lan', 'proto') == 'static' && !uci.get('network', 'lan', 'gateway')
		&& !yes(uci.get('dhcp', 'lan', 'ignore')) ? 'router' : 'ap';
};

export function mode(uci) {
	const m = uci.get('routermode', 'main', 'mode');
	return m in [ 'router', 'ap' ] ? m : detect(uci);
};

const ip4 = s => type(s) == 'string' && index(s, '\n') < 0 && match(s, /^((25[0-5]|2[0-4][0-9]|1?[0-9]?[0-9])\.){3}(25[0-5]|2[0-4][0-9]|1?[0-9]?[0-9])$/) != null;
const number = s => { let n = 0; for (let x in split(s, '.')) n = n * 256 + int(x, 10); return n; };
const mask_ok = s => ip4(s) && number(s) >= 0xff000000 && ((~number(s) & 0xffffffff) & ((~number(s) & 0xffffffff) + 1)) == 0 && number(s) <= 0xfffffffc;
const host_ok = (ip, mask) => { const h = number(ip) & (~number(mask) & 0xffffffff); return h != 0 && h != (~number(mask) & 0xffffffff); };
export function same_net(a, b, mask) { return (number(a) & number(mask)) == (number(b) & number(mask)); };

/* Used by this unit itself: management address, guests, VPN. */
const RESERVED = [ '10.3.26.1', '10.3.27.1', '10.3.28.1' ];

/* A private address that a device can really have. */
export function lan_ok(ip, mask) {
	if (!ip4(ip) || !mask_ok(mask))
		return false;
	const p = map(split(ip, '.'), x => int(x, 10)), host = number(ip) & (~number(mask) & 0xffffffff);
	return (p[0] == 10 || p[0] == 172 && p[1] >= 16 && p[1] < 32 || p[0] == 192 && p[1] == 168)
		&& host != 0 && host != (~number(mask) & 0xffffffff)
		&& !length(filter(RESERVED, r => same_net(ip, r, mask) || same_net(ip, r, '255.255.255.0')));
};

/* o: lan_ip, lan_mask, proto (dhcp, pppoe, static), username, password, ipaddr, netmask, gateway, dns, port.
 * Returns a list of what is wrong; empty when all is well. */
export function check(o) {
	const e = [];
	if (!lan_ok(o.lan_ip, o.lan_mask ?? '255.255.255.0'))
		push(e, 'lan');
	if (!(o.proto in [ 'dhcp', 'pppoe', 'static' ]))
		push(e, 'proto');
	if (o.proto == 'pppoe' && (!length(o.username) || !length(o.password) || match(`${o.username}${o.password}`, /[[:cntrl:]]/)))
		push(e, 'account');
	if (o.proto == 'static' && (!ip4(o.ipaddr) || !mask_ok(o.netmask) || !ip4(o.gateway)
		|| !host_ok(o.ipaddr, o.netmask) || !host_ok(o.gateway, o.netmask) || o.ipaddr == o.gateway
		|| !same_net(o.ipaddr, o.gateway, o.netmask)))
		push(e, 'address');
	if (o.proto == 'static' && length(filter(list(o.dns), d => !ip4(d))))
		push(e, 'dns');
	if (o.proto == 'static' && !length(e) && (same_net(o.lan_ip, o.ipaddr, o.lan_mask ?? '255.255.255.0') || same_net(o.lan_ip, o.ipaddr, o.netmask)))
		push(e, 'overlap');
	if (o.port != null && !(o.port in JACKS))
		push(e, 'port');
	return e;
};

function leave_mesh(uci) {
	/* A satellite gets its network from the main unit, so it cannot be the router. */
	if (yes(uci.get('meshd', 'main', 'enabled')) && uci.get('meshd', 'main', 'role') != 'controller') {
		const agent = uci.get('meshd', 'main', 'role') == 'agent';
		uci.set('routermode', 'main', 'mesh_role', uci.get('meshd', 'main', 'role') ?? 'auto');
		if (agent)
			uci.set('meshd', 'main', 'enabled', '0');
		else
			uci.set('meshd', 'main', 'role', 'controller');
	}
}

function join_mesh(uci) {
	const role = uci.get('routermode', 'main', 'mesh_role');
	if (role) {
		uci.set('meshd', 'main', 'role', role);
		uci.set('meshd', 'main', 'enabled', '1');
		uci.delete('routermode', 'main', 'mesh_role');
	}
}

/* Everything in uci, nothing is started here. Commit is up to the caller. */
export function switch_to(uci, wanted, o) {
	const now = mode(uci);
	if (now != wanted)
		stash(uci, now);

	if (wanted == 'router') {
		if (now != 'router' && !unstash(uci, 'router')) {
			for (let k in [ 'gateway', 'dns', 'broadcast' ])
				uci.delete('network', 'lan', k);
			uci.set('network', 'lan', 'ip6assign', '60');
			if (!uci.get('dhcp', 'lan'))
				uci.set('dhcp', 'lan', 'dhcp');
			for (let k, v in { interface: 'lan', start: '100', limit: '150', leasetime: '12h', dhcpv4: 'server', dhcpv6: 'server', ra: 'server' })
				uci.set('dhcp', 'lan', k, v);
		}
		uci.delete('dhcp', 'lan', 'ignore');
		uci.set('network', 'lan', 'device', BRIDGE);
		uci.set('network', 'lan', 'proto', 'static');
		uci.set('network', 'lan', 'ipaddr', o.lan_ip);
		uci.set('network', 'lan', 'netmask', o.lan_mask ?? '255.255.255.0');

		const port = o.port ?? uci.get('network', 'wan', 'device') ?? 'eth1';
		for (let n in [ 'wan', 'wan6' ])
			if (uci.get('network', n) != 'interface')
				uci.set('network', n, 'interface');
		uci.set('network', 'wan', 'device', port);
		uci.set('network', 'wan', 'proto', o.proto);
		for (let k in [ 'username', 'password', 'ipaddr', 'netmask', 'gateway', 'dns' ])
			uci.delete('network', 'wan', k);
		for (let k in { pppoe: [ 'username', 'password' ], static: [ 'ipaddr', 'netmask', 'gateway', 'dns' ], dhcp: [] }[o.proto])
			if (length(o[k]))
				uci.set('network', 'wan', k, o[k]);
		/* Behind PPPoE, IPv6 comes through the dialled connection. */
		uci.set('network', 'wan6', 'device', o.proto == 'pppoe' ? '@wan' : port);
		uci.set('network', 'wan6', 'proto', 'dhcpv6');
		set_jacks(uci, filter(JACKS, j => j != port));
		if (uci.get('system', 'led_wan'))
			uci.set('system', 'led_wan', 'dev', port);

		if (repeater_on(uci))
			uci.set('wireless', 'repeater', 'disabled', '1');
		leave_mesh(uci);
	} else {
		if (now != 'ap') {
			uci.delete('network', 'wan');
			uci.delete('network', 'wan6');
			if (!unstash(uci, 'ap')) {
				for (let k in [ 'ipaddr', 'netmask', 'gateway', 'dns', 'ip6assign' ])
					uci.delete('network', 'lan', k);
				uci.set('network', 'lan', 'proto', 'dhcp');
				if (!uci.get('dhcp', 'lan'))
					uci.set('dhcp', 'lan', 'dhcp');
				uci.set('dhcp', 'lan', 'interface', 'lan');
			}
			if (!o?.repeater)
				join_mesh(uci);
		}
		/* The main router hands out addresses here. A second server would break the home network. */
		uci.set('dhcp', 'lan', 'ignore', '1');
		uci.set('dhcp', 'lan', 'dhcpv6', 'disabled');
		uci.set('dhcp', 'lan', 'ra', 'disabled');
		set_jacks(uci, JACKS);
		if (uci.get('system', 'led_wan'))
			uci.set('system', 'led_wan', 'dev', 'eth1');
		if (o?.repeater != null && uci.get('wireless', 'repeater'))
			uci.set('wireless', 'repeater', 'disabled', o.repeater ? '0' : '1');
		if (o?.repeater && uci.get('meshd', 'main'))
			uci.set('meshd', 'main', 'enabled', '0');
		uci.delete('routermode', 'main', 'repeater');
	}

	for (let v in VPNS)
		if (uci.get('network', v))
			uci.set('network', v, 'disabled', wanted == 'router' && yes(uci.get('network', v, 'wanted') ?? '1') ? '0' : '1');
	uci.set('routermode', 'main', 'mode', wanted);
	uci.delete('routermode', 'main', 'setup');
};

/* The Wi-Fi part of the setup guide. */
const SECURITY = [ 'psk2', 'sae-mixed', 'sae' ], UPSTREAM_SECURITY = [ ...SECURITY, 'psk', 'none' ];
const ssid_ok = s => type(s) == 'string' && length(trim(s)) > 0 && length(s) <= 32 && !match(s, /[[:cntrl:]]/);
const key_ok = s => type(s) == 'string' && index(s, '\n') < 0 && match(s, /^[ -~]{8,63}$/) != null;

export function check_wifi(w) {
	const e = [];
	if (!ssid_ok(w?.ssid))
		push(e, 'ssid');
	if (!(w?.encryption in SECURITY) || !key_ok(w?.key))
		push(e, 'key');
	return e;
};

function radio(uci, band) {
	let name;
	uci.foreach('wireless', 'wifi-device', s => { if (s.band == band) name ??= s['.name']; });
	return name;
}

export function check_upstream(uci, w) {
	const e = [];
	if (!ssid_ok(w?.ssid) || !(w?.encryption in UPSTREAM_SECURITY))
		push(e, 'upstream');
	if (w?.encryption != 'none' && !key_ok(w?.key))
		push(e, 'upstream_key');
	if (!(w?.band in [ '2g', '5g' ]) || !radio(uci, w.band))
		push(e, 'upstream');
	return e;
};

/* Every radio gets the same name. Guests, VLANs and the hidden mesh link have settings of their own. */
export function set_wifi(uci, w) {
	uci.foreach('wireless', 'wifi-device', s => {
		uci.delete('wireless', s['.name'], 'disabled');
		/* 160 MHz has to listen for radar first, and the 5 GHz network comes up minutes later. */
		if (s.band == '5g' && s.htmode == 'HE160' && (s.channel ?? 'auto') == 'auto')
			uci.set('wireless', s['.name'], 'htmode', 'HE80');
	});
	uci.foreach('wireless', 'wifi-iface', s => {
		if ((s.mode ?? 'ap') != 'ap' || !('lan' in list(s.network)) || match(s['.name'], /^(meshd_|pvlan)/))
			return;
		uci.set('wireless', s['.name'], 'ssid', w.ssid);
		uci.set('wireless', s['.name'], 'encryption', w.encryption);
		if (w.encryption == 'none')
			uci.delete('wireless', s['.name'], 'key');
		else
			uci.set('wireless', s['.name'], 'key', w.key);
		uci.set('wireless', s['.name'], 'disabled', '0');
	});
};

/*
 * A new unit. Not the name of the home network, or phones would move to a unit that has no internet yet.
 * With a key, because the unit may already be connected to that network.
 */
export function setup_wifi(mac) {
	const end = uc(substr(replace(trim(mac ?? ''), ':', '', 6), -4));
	return { ssid: length(end) == 4 ? `EA0326GMP-${end}` : 'EA0326GMP', key: '12345678', encryption: 'psk2' };
};

/* As on the repeater page: no network option, repeater-link decides when it joins the LAN. */
export function set_upstream(uci, w) {
	const device = radio(uci, w.band);
	uci.set('wireless', 'repeater', 'wifi-iface');
	for (let k, v in { device, mode: 'sta', ssid: w.ssid, encryption: w.encryption, disabled: '0' })
		uci.set('wireless', 'repeater', k, v);
	if (w.encryption == 'none')
		uci.delete('wireless', 'repeater', 'key');
	else
		uci.set('wireless', 'repeater', 'key', w.key);
	/* One radio has one channel, so our own Wi-Fi has to follow the upstream. */
	if (match(`${w.channel ?? ''}`, /^[1-9][0-9]{0,2}$/))
		uci.set('wireless', device, 'channel', `${w.channel}`);
};

/* The Wi-Fi settings arrive from the main unit once both sides have agreed. */
export function set_mesh_member(uci) {
	uci.set('meshd', 'main', 'enabled', '1');
	uci.set('meshd', 'main', 'role', 'agent');
	if (uci.get('meshd', 'uplink'))
		uci.set('meshd', 'uplink', 'enabled', '1');
};

/* Host names given by the firmware; one that somebody has chosen stays. */
export function name_is_ours(name) {
	return type(name) != 'string' || index(name, '\n') < 0 && match(name, /^(|openwrt|immortalwrt|ea0326gmp|ea0326gmp-ap|ea0326gmp-[0-9a-f]{4}|ap[1-9][0-9]?)$/i) != null;
};

/* What nslookup says: a list of IPv4 addresses, empty when nobody has the name, null without an answer. */
export function name_owners(text) {
	const r = [];
	let named = false;
	for (let l in split(text ?? '', '\n')) {
		if (match(l, /^Name:/))
			named = true;
		const m = named ? match(l, /^Address[^:]*:[ \t]*([0-9.]+)([ \t\r]|$)/) : null;
		if (m && ip4(m[1]))
			push(r, m[1]);
	}
	return length(r) || match(text ?? '', /NXDOMAIN|can't find [^\n]*: (No answer|NXDOMAIN)/) ? r : null;
};

/* The first number of which no other device has the name. owners(n) as above, mine: our address. */
export function pick_number(before, mine, owners) {
	const wish = match(`${before ?? ''}`, /^[1-9][0-9]?$/) ? int(before, 10) : null;
	for (let n in [ ...(wish ? [ wish ] : []), 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 ]) {
		const who = owners(n);
		if (who == null)
			return null;
		if (!length(filter(who, a => a != mine)))
			return n;
	}
	return null;
};

export const CONFIGS = [ 'network', 'dhcp', 'wireless', 'meshd', 'routermode', 'system' ];

/* Started at boot in this mode? Their own switches still decide whether they do anything. */
export function service_wanted(uci, name) {
	if (mode(uci) != 'router')
		return false;
	return name == 'https-dns-proxy' ? yes(uci.get('routermode', 'main', 'doh')) : true;
};
