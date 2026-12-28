'use strict';
'require baseclass';

/* The calculations of the connection monitor. A row of panel.stats connections:
 * [ proto, state, host, remote, port, lport, down, up, inside, incoming ] */
const PORTS = {
	'tcp:443': 'HTTPS', 'udp:443': 'QUIC', 'tcp:80': 'HTTP', 'udp:53': 'DNS', 'tcp:53': 'DNS', 'tcp:853': 'DNS（加密）', 'udp:123': 'NTP 校時',
	'tcp:22': 'SSH', 'tcp:5228': 'Google 推播', 'tcp:5223': 'Apple 推播', 'udp:3478': '通話（STUN）', 'udp:51820': 'WireGuard', 'udp:4500': 'IPsec',
	'tcp:993': '郵件', 'tcp:587': '郵件', 'tcp:465': '郵件', 'tcp:445': '檔案分享', 'tcp:3389': '遠端桌面', 'tcp:8883': 'MQTT', 'tcp:1883': 'MQTT', 'udp:1900': 'UPnP', 'udp:5353': 'mDNS'
};
const KNOWN = {
	'1.1.1.1': 'Cloudflare DNS', '1.0.0.1': 'Cloudflare DNS', '8.8.8.8': 'Google DNS', '8.8.4.4': 'Google DNS', '9.9.9.9': 'Quad9 DNS',
	'168.95.1.1': 'HiNet DNS', '168.95.192.1': 'HiNet DNS', '2606:4700:4700::1111': 'Cloudflare DNS', '2001:4860:4860::8888': 'Google DNS'
};

return baseclass.extend({
	known: KNOWN,

	service(proto, port) {
		return PORTS[`${proto}:${port}`] || (port ? `${proto.toUpperCase()}:${port}` : proto.toUpperCase());
	},

	/* open: in use, start: no answer yet, end: about to be forgotten */
	phase(proto, state) {
		if (proto !== 'tcp')
			return 'open';
		return state === 'ESTABLISHED' ? 'open' : /^SYN/.test(state) ? 'start' : 'end';
	},

	/* Bits per second for every row, from the bytes of the look before. */
	rates(next, before) {
		const dt = before ? next.time - before.time : 0;
		const old = new Map(dt > 0 ? before.rows.map(r => [ r.slice(0, 6).filter((_, i) => i !== 1).join(' '), r ]) : []);
		return next.rows.map(r => {
			const o = old.get(r.slice(0, 6).filter((_, i) => i !== 1).join(' '));
			const d = o && r[6] >= o[6] ? (r[6] - o[6]) * 8 / dt : 0, u = o && r[7] >= o[7] ? (r[7] - o[7]) * 8 / dt : 0;
			return { proto: r[0], state: r[1], phase: this.phase(r[0], r[1]), host: r[2], remote: r[3], port: r[4], lport: r[5], down: r[6], up: r[7], inside: !!r[8], incoming: !!r[9], rd: d, ru: u };
		});
	},

	/* IPv4: the /24, IPv6: the /48. */
	block(ip) {
		if (!ip.includes(':'))
			return ip.split('.').slice(0, 3).join('.') + '.0/24';
		const [ a, b ] = ip.split('::'), left = a ? a.split(':') : [], right = b ? b.split(':') : [];
		const all = b == null ? left : [ ...left, ...Array(Math.max(8 - left.length - right.length, 0)).fill('0'), ...right ];
		return all.slice(0, 3).join(':') + '::/48';
	},

	target(row, by) {
		return by === 'port' ? (row.remote.includes(':') ? `[${row.remote}]:${row.port}` : `${row.remote}:${row.port}`) : by === 'block' ? this.block(row.remote) : row.remote;
	},

	/* f: { proto, phase, who, text, inside }, nameOf(row): what a search may find too */
	filter(rows, f, nameOf) {
		const text = (f.text || '').trim().toLowerCase();
		return rows.filter(r => (f.inside || !r.inside) && (!f.proto || r.proto === f.proto) && (!f.phase || r.phase === f.phase) && (f.who == null || r.who === f.who) &&
			(!text || [ r.host, r.remote, String(r.port), this.service(r.proto, r.port), KNOWN[r.remote] || '', nameOf(r) ].some(x => x.toLowerCase().includes(text))));
	},

	/* The lines of the picture between devices and targets, heaviest first, and the rest as a number. */
	graph(rows, by, weight, max) {
		const left = new Map(), right = new Map(), edges = new Map();
		const add = (map, key, r, extra) => {
			let e = map.get(key);
			if (!e)
				map.set(key, e = Object.assign({ key: key, count: 0, rd: 0, ru: 0, bytes: 0, open: 0, start: 0, end: 0, services: new Map(), others: new Set() }, extra));
			e.count++; e.rd += r.rd; e.ru += r.ru; e.bytes += r.down + r.up; e[r.phase]++;
			const s = this.service(r.proto, r.port);
			e.services.set(s, (e.services.get(s) || 0) + 1);
			return e;
		};
		rows.forEach(r => {
			const t = this.target(r, by);
			add(left, r.who, r).others.add(t);
			add(right, t, r, { remote: r.remote }).others.add(r.who);
			add(edges, `${r.who}\n${t}`, r, { from: r.who, to: t });
		});
		const value = e => weight === 'count' ? e.count : weight === 'bytes' ? e.bytes : e.rd + e.ru;
		const order = (a, b) => value(b) - value(a) || b.count - a.count || (a.key < b.key ? -1 : 1);
		const l = [ ...left.values() ].sort(order).slice(0, max), r = [ ...right.values() ].sort(order).slice(0, max);
		const lk = new Set(l.map(e => e.key)), rk = new Set(r.map(e => e.key));
		const lines = [ ...edges.values() ].filter(e => lk.has(e.from) && rk.has(e.to)).sort(order);
		const top = Math.max(...lines.map(value), 0);
		lines.forEach(e => {
			e.value = value(e);
			e.width = top > 0 ? 1.5 + 6.5 * Math.sqrt(e.value / top) : 1.5;
			e.tone = e.rd + e.ru >= 1000 ? (e.rd >= e.ru ? 'down' : 'up') : e.open ? 'open' : e.start ? 'start' : 'end';
		});
		const service = e => [ ...e.services.entries() ].sort((a, b) => b[1] - a[1])[0][0];
		r.forEach(e => { e.service = service(e); });
		return { left: l, right: r, lines: lines, hidden: { left: left.size - l.length, right: right.size - r.length } };
	}
});
