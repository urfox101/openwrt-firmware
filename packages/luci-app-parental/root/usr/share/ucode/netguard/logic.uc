/*
 * Rules of netguard: who may be online now, and the nftables and dnsmasq
 * settings that follow. No side effects in here, so all of it can be tested.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

/* The MediaTek NAT engine leaves packets with this bit alone. Without it a
 * running download would never pass the rules below again. */
export const NO_OFFLOAD = 0x80;
const CUT = 0x100;		/* connection mark: refused, drop the answers too */
export const VPN = 0x200;	/* packet mark: leave through the VPN */
export const DNS_PORT = 5300;	/* plus the number of the person */
export const QUEUE = 5300;	/* the same */
export const FORBIDDEN = 0x400;	/* packet mark: appguard has recognised something this person may not use */

const FAMILY_DNS = [ '94.140.14.15', '94.140.15.16' ];	/* AdGuard DNS family protection */
const PRIVATE4 = '{ 0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8, 169.254.0.0/16, 172.16.0.0/12, 192.168.0.0/16, 224.0.0.0/3 }';
const LOCAL4 = [ '0.0.0.0/8', '127.0.0.0/8', '169.254.0.0/16', '224.0.0.0/3' ];
/* Well-known resolvers that apps ask over HTTPS to get around the filter. */
const DOH4 = '{ 1.0.0.1, 1.0.0.2, 1.0.0.3, 1.1.1.1, 1.1.1.2, 1.1.1.3, 8.8.4.4, 8.8.8.8, 9.9.9.9, 45.90.28.0/22, 76.76.2.0/24, 76.76.10.0/24, 94.140.14.0/24, 94.140.15.0/24, 149.112.112.112, 185.228.168.0/24, 185.228.169.0/24, 208.67.220.220, 208.67.222.222 }';
const DOH6 = '{ 2001:4860:4860::8844, 2001:4860:4860::8888, 2606:1a40::/48, 2606:4700:4700::/48, 2620:fe::/48, 2620:119:35::35, 2620:119:53::53, 2a07:a8c0::/44, 2a07:a8c1::/44, 2a0d:2a00:1::/48, 2a10:50c0::/32 }';
const DOH_NAMES = [ 'dns.google', 'dns.google.com', 'cloudflare-dns.com', 'one.one.one.one', 'dns.quad9.net', 'doh.opendns.com', 'dns.adguard-dns.com', 'dns.nextdns.io',
	'doh.cleanbrowsing.org', 'freedns.controld.com', 'use-application-dns.net', 'mask.icloud.com', 'mask-h2.icloud.com' ];
const VPN_PORTS = '{ 500, 1194, 1701, 1723, 4500, 51820 }';

/* For match(), $ is also true before a line break. */
const line = s => type(s) == 'string' && index(s, '\n') < 0;

export function is_mac(s) { return line(s) && match(s, /^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$/) != null; };
export function is_ip4(s) {
	const m = line(s) ? match(s, /^([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})$/) : null;
	return m != null && int(m[1], 10) < 256 && int(m[2], 10) < 256 && int(m[3], 10) < 256 && int(m[4], 10) < 256;
};
/* 80 or 8000-8010 */
export function is_ports(s) {
	const m = line(s) ? match(s, /^([0-9]{1,5})(-([0-9]{1,5}))?$/) : null;
	const a = m ? int(m[1], 10) : 0, b = m?.[3] ? int(m[3], 10) : a;
	return a > 0 && b >= a && b < 65536;
};
/* 1.2.3.4 or 1.2.3.0/24 */
export function is_net4(s) {
	const p = line(s) ? split(s, '/') : [];
	return length(p) in [ 1, 2 ] && is_ip4(p[0]) && (length(p) == 1 || match(p[1], /^[0-9]{1,2}$/) != null && int(p[1], 10) > 0 && int(p[1], 10) < 33);
};
const is_net6 = s => line(s) && match(s, /^[0-9a-f]{1,4}:[0-9a-f:]{1,34}\/[0-9]{1,3}$/) != null;
export function is_domain(s) {
	return line(s) && length(s) < 254 && match(s, /^([A-Za-z0-9_]([A-Za-z0-9_-]{0,61}[A-Za-z0-9_])?\.)+[A-Za-z][A-Za-z0-9-]{0,61}[A-Za-z0-9]$/) != null;
};
export function minutes(s) {
	const m = line(s) ? match(s, /^([0-9]{1,2}):([0-9]{2})(:[0-9]{2})?$/) : null;
	const v = m ? int(m[1], 10) * 60 + int(m[2], 10) : -1;
	return m && int(m[2], 10) < 60 && v < 1440 ? v : null;
};

const list = v => type(v) == 'array' ? v : v == null || v == '' ? [] : split(v, /[ \t]+/);
const macs = v => sort(uniq(map(filter(list(v), is_mac), lc)));
const amount = v => v != null && line(`${v}`) && match(`${v}`, /^[0-9]{1,4}$/) ? int(v, 10) : null;
const yes = v => v in [ '1', 'on', 'true', 'yes', 'enabled' ];

/* The networks at home (firewall zones lan, guest, pvlan) and the name servers in
 * them. Such a server has to reach the internet itself: sent back to this router,
 * which asks it in turn, a question would go round in circles. */
function home_dns(uci) {
	const devices = {}, servers = {};
	uci.foreach('firewall', 'zone', z => {
		if (z.name in [ 'lan', 'guest', 'pvlan' ])
			for (let n in list(z.network)) {
				const d = uci.get_all('network', n)?.device;
				if (d) devices[d] = true;
			}
	});
	const add = ip => { if (is_ip4(ip) && match(ip, /^(10|192\.168|172\.(1[6-9]|2[0-9]|3[01]))\./)) servers[ip] = true; };
	/* 192.168.1.2, 192.168.1.2#5353 or /example.com/192.168.1.2 */
	uci.foreach('dhcp', 'dnsmasq', s => { for (let x in list(s.server)) add(split(split(x, '/')[-1], '#')[0]); });
	uci.foreach('dhcp', 'dhcp', s => {
		for (let x in list(s.dhcp_option)) {
			const p = split(x, ',');
			if (p[0] in [ '6', 'option:dns-server' ])
				map(slice(p, 1), add);
		}
	});
	return { devices: sort(keys(devices)), servers: sort(keys(servers)) };
}

/* A uci cursor (or anything with get_all and foreach) to a checked configuration. */
export function config(uci, apps) {
	const main = uci.get_all('netguard', 'main') ?? {}, vpn = uci.get_all('netguard', 'vpnclient') ?? {};
	const by_id = {}, persons = [], quiet = {}, taken = {};

	for (let a in apps ?? [])
		by_id[a.id] = a;

	uci.foreach('netguard', 'quiet', s => {
		const rule = { days: map(filter(list(s.day), d => line(d) && match(d, /^[0-6]$/)), d => int(d, 10)), from: minutes(s.from), to: minutes(s.to) };
		if (s.person && length(rule.days) && rule.from != null && rule.to != null)
			push(quiet[s.person] ??= [], rule);
	});

	uci.foreach('netguard', 'person', s => {
		const m = match(s['.name'], /^person_([1-9][0-9]{0,2})$/);
		if (!m || yes(s.disabled))
			return;
		/* One device belongs to one person, the first one wins. */
		const mine = filter(macs(s.mac), x => !taken[x]);
		for (let x in mine)
			taken[x] = true;
		const mine_apps = filter(uniq(list(s.app)), id => by_id[id]), sites = map(filter(list(s.site), is_domain), lc);
		const block = [ ...sites ], nets = [];
		for (let id in mine_apps) {
			push(block, ...by_id[id].domains);
			push(nets, ...(by_id[id].nets ?? []));
		}
		const family = s.filter == 'family';
		push(persons, {
			id: s['.name'], n: int(m[1], 10), name: s.name ?? s['.name'], macs: mine,
			limit_weekday: amount(s.limit_weekday), limit_weekend: amount(s.limit_weekend),
			quiet: quiet[s['.name']] ?? [], family, block: sort(uniq(block)),
			apps: mine_apps, sites, nets: sort(uniq(nets)), filtered: family || length(block) > 0
		});
	});

	/* Ports that are open on purpose: knocking there is no scan. */
	const open = [], open_udp = [], friends = [];
	uci.foreach('firewall', 'rule', s => {
		const proto = list(s.proto), src = list(s.src_ip), ports = filter(map(list(s.dest_port), x => replace(x, ':', '-')), is_ports);
		if (s.src != 'wan' || s.dest || s.target != 'ACCEPT' || !yes(s.enabled ?? '1'))
			return;
		const has_tcp = !length(proto) || length(filter(proto, x => x in [ 'tcp', 'tcpudp', 'all', 'any' ])) > 0;
		const has_udp = !length(proto) || length(filter(proto, x => x in [ 'udp', 'tcpudp', 'all', 'any' ])) > 0;
		/* Source-restricted rules must not globally exempt a port for every IP. */
		if (length(ports) && !length(src)) {
			if (has_tcp) push(open, ...ports);
			if (has_udp) push(open_udp, ...ports);
		} else if (length(src) && has_tcp && s.family != 'ipv6') {
			push(friends, ...filter(src, is_net4));
		}
	});

	return {
		persons, open: sort(uniq(open)), open_udp: sort(uniq(open_udp)), friends: sort(uniq(friends)),
		approve: yes(main.approve), known: macs(main.known),
		scan_ban: yes(main.scan_ban), block_smtp: yes(main.block_smtp), block_smb: yes(main.block_smb),
		force_dns: yes(main.force_dns ?? '1'), home: home_dns(uci),
		min_packets: amount(main.min_packets) ?? 150,
		vpn: {
			enabled: yes(vpn.enabled), all: vpn.scope == 'all', macs: macs(vpn.mac), killswitch: yes(vpn.killswitch ?? '1'),
			dns: filter(list(vpn.dns), is_ip4)
		}
	};
};

/* t comes from localtime(). A rule belongs to the day on which it begins. */
export function is_quiet(rules, t) {
	const day = t.wday % 7, before = (day + 6) % 7, now = t.hour * 60 + t.min;
	for (let r in rules) {
		const today = day in r.days, yesterday = before in r.days;
		if (r.from < r.to ? (today && now >= r.from && now < r.to)
			: r.from == r.to ? (today && now >= r.from || yesterday && now < r.to)
			: (today && now >= r.from || yesterday && now < r.to))
			return true;
	}
	return false;
};

export function limit_of(person, t) {
	return t.wday % 7 in [ 0, 6 ] ? person.limit_weekend : person.limit_weekday;
};

/* u: { used (minutes today), pause (-1 or time), free (time) } */
export function decide(person, u, now, t) {
	const limit = limit_of(person, t);
	if (u.pause == -1 || u.pause > now)
		return { online: false, reason: 'paused', until: u.pause > 0 ? u.pause : null };
	if (u.free > now)
		return { online: true, reason: 'free', until: u.free };
	if (is_quiet(person.quiet, t))
		return { online: false, reason: 'quiet' };
	if (limit != null && u.used >= limit)
		return { online: false, reason: 'quota' };
	return { online: true, reason: 'ok' };
};

/* When does the quiet time end or begin? Looks at most two days ahead. */
export function next_change(person, now) {
	if (!length(person.quiet))
		return null;
	const start = now - now % 60, first = is_quiet(person.quiet, localtime(start));
	for (let s = start + 60; s <= start + 172800; s += 60)
		if (is_quiet(person.quiet, localtime(s)) != first)
			return s;
	return null;
};

const quoted = names => join(', ', map(filter(names, n => line(n) && match(n, /^[A-Za-z0-9_.@-]{1,15}$/)), n => `"${n}"`));
const set_of = (name, kind, items, extra) => `	set ${name} {\n		type ${kind}\n${extra ?? ''}${length(items) ? `		elements = { ${join(', ', items)} }\n` : ''}	}\n`;

/* env: { lan: device, wan: [ devices ], cut: [ MACs that are offline now ], dns_macs: [ MACs of the name servers at home ],
 * inspect: appguard looks at the first packets of each connection } */
export function nft(cfg, env) {
	const lan = quoted([ env.lan ]), wan = quoted(env.wan), any = length(cfg.persons) > 0;
	const hex = v => sprintf('0x%08x', v);
	let sets = '', counters = '', chains = '', out = '', dns = '', inspect = '', o = '';

	for (let p in cfg.persons) {
		sets += set_of(`p${p.n}`, 'ether_addr', p.macs);
		counters += `	counter p${p.n} { }\n`;
		out += `		ether saddr @p${p.n} jump p${p.n}\n`;
		chains += `	chain p${p.n} {\n		counter name p${p.n}\n		ct mark set ct mark | ${hex(NO_OFFLOAD)}\n		meta mark set meta mark | ${hex(NO_OFFLOAD)}\n`;
		if (p.filtered) {
			/* Names are only filtered as long as the device asks this router. */
			chains += `		meta l4proto { tcp, udp } th dport 853 jump refuse\n		ip daddr ${DOH4} meta l4proto { tcp, udp } th dport 443 jump refuse\n		ip6 daddr ${DOH6} meta l4proto { tcp, udp } th dport 443 jump refuse\n`;
			chains += `		meta l4proto { gre, esp } jump refuse\n		meta l4proto { tcp, udp } th dport ${VPN_PORTS} jump refuse\n`;
			dns += `		iifname ${lan} ether saddr @p${p.n} meta l4proto { tcp, udp } th dport 53 redirect to :${DNS_PORT + p.n}\n`;
		}
		const net4 = filter(p.nets, is_net4), net6 = filter(p.nets, is_net6);
		if (length(net4))
			chains += `		ip daddr { ${join(', ', net4)} } jump refuse\n`;
		if (length(net6))
			chains += `		ip6 daddr { ${join(', ', net6)} } jump refuse\n`;
		if (env.inspect) {
			/* QUIC hides the name of the server; without it apps and browsers use TLS, which shows it. */
			if (length(p.block))
				chains += '		udp dport 443 jump refuse\n';
			inspect += `		ether saddr @p${p.n} queue flags bypass to ${QUEUE + p.n}\n`;
		}
		chains += '	}\n';
	}

	o += `table inet netguard {\n${sets}${set_of('cut', 'ether_addr', env.cut ?? [])}`;
	if (cfg.approve)
		o += set_of('known', 'ether_addr', cfg.known);
	if (cfg.scan_ban)
		o += '	set scan4 {\n		type ipv4_addr\n		size 4096\n		flags dynamic, timeout\n		timeout 2m\n	}\n	set ban4 {\n		type ipv4_addr\n		size 4096\n		flags dynamic, timeout\n		timeout 1h\n	}\n';
	o += `${counters}	counter smtp { }\n	counter smb { }\n	counter banned { }\n`;

	o += `	chain refuse {\n		ct mark set ct mark | ${hex(CUT)}\n		meta l4proto tcp reject with tcp reset\n		reject with icmpx admin-prohibited\n	}\n${chains}`;

	/* Check cut/unapproved before per-person counters so blocked devices do not burn quota minutes. */
	o += `	chain out {\n		ct mark & ${hex(CUT)} != 0 ct mark set ct mark & ${hex(0xffffffff ^ CUT)}\n		ether saddr @cut jump refuse\n`;
	if (cfg.approve)
		o += '		ether saddr != @known jump refuse\n';
	o += out;
	if (cfg.block_smtp)
		o += '		tcp dport 25 counter name smtp jump refuse\n';
	if (cfg.block_smb)
		o += '		meta l4proto { tcp, udp } th dport { 135, 137, 138, 139, 445 } counter name smb jump refuse\n';
	o += '	}\n';

	o += `	chain forward {\n		type filter hook forward priority filter - 10; policy accept;\n		iifname != ${lan} ct mark & ${hex(CUT)} != 0 drop\n		iifname ${lan} oifname != ${lan} jump out\n		ct mark & ${hex(NO_OFFLOAD)} != 0 meta mark set meta mark | ${hex(NO_OFFLOAD)}\n`;
	if (cfg.scan_ban && wan)
		o += `		iifname { ${wan} } ct state new ip saddr @ban4 counter name banned drop\n`;
	o += '	}\n';

	/* The first packets of a connection tell where it goes. Behind all the rules above,
	 * because a queue ends this hook; what it marked is refused by the next one. */
	if (inspect)
		o += `	chain inspect {\n		type filter hook forward priority filter - 9; policy accept;\n		iifname != ${lan} accept\n		oifname ${lan} accept\n		meta l4proto != tcp accept\n		ct original packets > 15 accept\n${inspect}	}\n	chain inspected {\n		type filter hook forward priority filter - 8; policy accept;\n		meta mark & ${hex(FORBIDDEN)} != 0 jump refuse\n	}\n`;

	if (cfg.scan_ban && wan)
		o += `	chain input {\n		type filter hook input priority filter - 10; policy accept;\n		iifname { ${wan} } ct state new jump knock\n	}\n	chain knock {\n${join('', map(cfg.friends, x => `		ip saddr ${x} accept\n`))}${join('', map(cfg.open, x => `		tcp dport ${x} accept\n`))}${join('', map(cfg.open_udp ?? [], x => `		udp dport ${x} accept\n`))}		ip saddr @ban4 counter name banned drop\n		tcp flags & (fin | syn | rst | ack) == syn update @scan4 { ip saddr limit rate over 20/minute burst 20 packets } add @ban4 { ip saddr } counter name banned drop\n	}\n`;

	if (dns)
		o += `	chain dns {\n		type nat hook prerouting priority dstnat - 5; policy accept;\n${dns}	}\n`;

	/* Every other question goes to this router as well, whatever server the device wants.
	 * After the chains of the persons and of the VPN: the first one that redirects wins. */
	if (cfg.force_dns) {
		const servers = join(', ', cfg.home.servers), own = join(', ', macs(env.dns_macs));
		o += `	chain force_dns {\n		type nat hook prerouting priority dstnat - 3; policy accept;\n		iifname != { ${quoted(uniq([ env.lan, ...cfg.home.devices ]))} } accept\n`;
		if (servers)
			o += `		ip saddr { ${servers} } accept\n		ip daddr { ${servers} } accept\n`;
		if (own)
			o += `		ether saddr { ${own} } accept\n`;
		o += '		meta l4proto { tcp, udp } th dport 53 counter redirect to :53\n	}\n';
	}
	return `${o}}\n`;
};

/* Devices that use the tunnel. A table of its own, loaded before the network
 * comes up and kept while the service stops: nothing may leave next to the
 * tunnel in between. Empty when the tunnel is not in use. */
export function nft_vpn(cfg, env) {
	const lan = quoted([ env.lan ]), v = cfg.vpn, who = v.all ? '' : 'ether saddr @vpn ', mark = sprintf('0x%08x', VPN);
	if (!v.enabled)
		return '';
	const extra = [];
	if (env.lan_net && is_net4(env.lan_net)) push(extra, env.lan_net);
	const has_wg = !!(env.wg_net && is_net4(env.wg_net));
	if (has_wg) push(extra, env.wg_net);
	const bypass = length(extra) ? `{ ${join(', ', [ ...LOCAL4, ...extra ])} }` : PRIVATE4;
	const kill_ifs = has_wg ? `${lan}, "wgclient", "wgserver"` : `${lan}, "wgclient"`;
	const kill = v.killswitch ? `		iifname ${lan} oifname != { ${kill_ifs} } ${who}meta nfproto ipv4 drop\n` : '';
	const block_local_dns4 = !length(v.dns) ? `		iifname ${lan} ${who}meta nfproto ipv4 meta l4proto { tcp, udp } th dport 53 jump refuse\n` : '';
	/* The tunnel carries IPv4 only. */
	return `table inet netguard_vpn {\n${set_of('vpn', 'ether_addr', v.macs)}	chain refuse {\n		meta l4proto tcp reject with tcp reset\n		reject with icmpx admin-prohibited\n	}\n`
		+ `	chain forward {\n		type filter hook forward priority filter - 11; policy accept;\n		iifname ${lan} oifname != ${lan} ${who}meta nfproto ipv6 jump refuse\n${kill}	}\n`
		+ `	chain input {\n		type filter hook input priority filter - 11; policy accept;\n		iifname ${lan} ${who}meta nfproto ipv6 meta l4proto { tcp, udp } th dport 53 jump refuse\n${block_local_dns4}	}\n`
		+ (length(v.dns) ? `	chain dns {\n		type nat hook prerouting priority dstnat - 4; policy accept;\n		iifname ${lan} ${who}meta nfproto ipv4 meta l4proto { tcp, udp } th dport 53 dnat ip to ${v.dns[0]}\n	}\n` : '')
		+ `	chain route {\n		type filter hook prerouting priority mangle; policy accept;\n		iifname ${lan} ${who}meta nfproto ipv4 jump via_vpn\n	}\n	chain via_vpn {\n		meta l4proto { tcp, udp } th dport 53 meta mark set meta mark | ${mark} return\n		ip daddr != ${bypass} meta mark set meta mark | ${mark}\n	}\n}\n`;
};

/* What appguard has to know. Persons without a ban are in it as well: the page shows what they use. */
export function appguard(cfg, apps) {
	let o = '';
	for (let a in apps)
		if (match(a.id, /^[a-z0-9-]+$/))
			o += `app ${a.id} ${join(' ', filter(a.domains, is_domain))}\n`;
	for (let p in cfg.persons) {
		o += `person ${p.n} ${join(' ', p.apps)}\n`;
		if (length(p.sites))
			o += `site ${p.n} ${join(' ', p.sites)}\n`;
	}
	return o;
};

/* A small dnsmasq for one person; everything else is left to the main one. */
export function dnsmasq(person, env) {
	let o = `port=${DNS_PORT + person.n}\ninterface=${env.lan}\nbind-dynamic\nno-hosts\nno-resolv\nno-poll\nlocal-service\ncache-size=250\nuser=dnsmasq\ngroup=dnsmasq\npid-file=\nlog-facility=/dev/null\n`;
	/* Names of the home network and reverse look-ups stay in the house. */
	o += `server=/${is_domain(`${env.domain}.lan`) ? env.domain : 'lan'}/127.0.0.1\nserver=/168.192.in-addr.arpa/127.0.0.1\nserver=/10.in-addr.arpa/127.0.0.1\n`;
	for (let b = 16; b <= 31; b++)
		o += `server=/${b}.172.in-addr.arpa/127.0.0.1\n`;
	for (let s in person.family ? FAMILY_DNS : [ '127.0.0.1' ])
		o += `server=${s}\n`;
	for (let d in [ ...DOH_NAMES, ...person.block ])
		o += `address=/${d}/\n`;
	return o;
};
