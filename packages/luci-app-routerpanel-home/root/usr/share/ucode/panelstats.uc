/*
 * The calculations behind the home page, without any access to the system.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

/* /proc/net/nf_conntrack writes IPv6 in full, "ip neigh" in short. */
const short_forms = {};
let short_count = 0;
export function plain_ip(ip) {
	if (index(ip, ':') < 0)
		return ip;
	let known = short_forms[ip];
	if (known == null) {
		if (++short_count > 5000) {
			for (let k in keys(short_forms))
				delete short_forms[k];
			short_count = 1;
		}
		const a = iptoarr(ip);
		known = short_forms[ip] = a ? arrtoip(a) : ip;
	}
	return known;
};

/* Where the values are, for lines cut at "=". Each piece is "value nextname". */
function layout(f) {
	const at = [ {}, {} ];
	let side = -1, name = 'src';
	for (let i = 1; i < length(f) && side < 2; i++) {
		if (name == 'src')
			side++;
		if (side < 2)
			at[side][name] ??= i;
		name = substr(f[i], rindex(f[i], ' ') + 1);
	}
	return at[1].dst ? [ at[0].dst, at[0].sport, at[0].dport, at[0].bytes, at[1].src, at[1].dst, at[1].sport, at[1].dport, at[1].bytes ] : null;
}

const layouts = {};
const value = piece => substr(piece, 0, index(piece, ' '));

/*
 * One line of nf_conntrack. o: as the first packet went, r: as the answers come.
 * This runs for a thousand lines every few seconds, and all lines of a kind look the
 * same, so the names are only read once.
 */
export function parse_flow(line) {
	const f = split(line, '='), head = split(f[0], /[ ]+/);
	if (length(f) < 5 || head[-1] != 'src')
		return null;
	const kind = `${head[2]} ${length(f)} ${index(line, ' tos=') > 0} ${index(line, ' type=') > 0}`;
	const at = layouts[kind] ??= layout(f) ?? [];
	if (!length(at))
		return null;
	return {
		v6: head[0] == 'ipv6', proto: head[2], state: length(head) > 6 ? head[5] : '',
		o: { src: plain_ip(value(f[1])), dst: plain_ip(value(f[at[0]])), sport: at[1] ? +value(f[at[1]]) : null, dport: at[2] ? +value(f[at[2]]) : null, bytes: at[3] ? +value(f[at[3]]) : 0 },
		r: { src: plain_ip(value(f[at[4]])), dst: plain_ip(value(f[at[5]])), sport: at[6] ? +value(f[at[6]]) : null, dport: at[7] ? +value(f[at[7]]) : null, bytes: at[8] ? +value(f[at[8]]) : 0 }
	};
};

export function parse_net(address, mask) {
	const a = iptoarr(address);
	return a ? { a, mask: +mask } : null;
};

export function in_net(ip, net) {
	const a = iptoarr(ip);
	if (!a || length(a) != length(net.a))
		return false;
	let left = net.mask;
	for (let i = 0; i < length(a) && left > 0; i++, left -= 8) {
		const m = left >= 8 ? 255 : (0xff << (8 - left)) & 0xff;
		if ((a[i] & m) != (net.a[i] & m))
			return false;
	}
	return true;
};

/*
 * Who at home a connection belongs to. own: { ip: true } of this router, local: ip => bool.
 * Returns { host, remote, port, lport, down, up, inside }; host '' is the router itself.
 */
export function view_flow(c, own, local) {
	const o = c.o, r = c.r;
	const mine = ip => own[ip] ? '' : local(ip) ? ip : null;
	let host = mine(o.src);
	if (host != null) {
		/* With NAT the answers come from the real other end. */
		const other = mine(r.src);
		return { host, remote: r.src, port: o.dport ?? 0, lport: o.sport ?? 0, up: o.bytes, down: r.bytes, inside: other != null || o.dst == '255.255.255.255' || match(o.dst, /^(2(2[4-9]|3[0-9])\.|ff)/) != null };
	}
	host = mine(r.src);
	if (host == null)
		return null;
	return { host, remote: o.src, port: r.sport ?? 0, lport: o.sport ?? 0, up: r.bytes, down: o.bytes, inside: false, incoming: true };
};

export function flow_key(c) {
	const o = c.o;
	return `${c.proto} ${o.src} ${o.sport} ${o.dst} ${o.dport}`;
};

/* What has been added since the last look. A smaller number means that it is another connection. */
export function added(now, before) {
	return before == null || now < before ? now : now - before;
};

/* Averages of a fixed length: [ start, down, up, samples ]. */
export function add_average(list, step, keep, t, down, up) {
	const start = t - t % step;
	/* The clock went back, for example when the time came from the network. */
	while (length(list) && list[-1][0] > start)
		pop(list);
	let b = list[-1];
	if (!b || b[0] != start) {
		b = [ start, 0, 0, 0 ];
		push(list, b);
	}
	b[1] = (b[1] * b[3] + down) / (b[3] + 1);
	b[2] = (b[2] * b[3] + up) / (b[3] + 1);
	b[3]++;
	while (length(list) && list[0][0] <= start - step * keep)
		shift(list);
};

/* Usage per device: d is today, m this month, [ down, up ] each. */
export function add_usage(usage, day, mac, down, up, t) {
	/* An older day is a clock that has not been set yet. */
	if (day > (usage.day ?? '')) {
		const month = substr(day, 0, 7), next = month != substr(usage.day ?? '', 0, 7);
		for (let k, u in usage.devices) {
			u.d = [ 0, 0 ];
			if (next)
				u.m = [ 0, 0 ];
		}
		usage.day = day;
	}
	if (mac == null)
		return;
	const u = usage.devices[mac] ??= { d: [ 0, 0 ], m: [ 0, 0 ] };
	u.d[0] += down; u.d[1] += up;
	u.m[0] += down; u.m[1] += up;
	u.t = t;
};

export function forget_old(usage, before, keep) {
	const all = usage.devices;
	for (let k in keys(all))
		if ((all[k].t ?? 0) < before)
			delete all[k];
	const rest = sort(keys(all), (a, b) => all[b].t - all[a].t);
	for (let i = keep; i < length(rest); i++)
		delete all[rest[i]];
};

/* "cpu  user nice system idle iowait ..." */
export function cpu_load(line, before) {
	const n = map(filter(split(trim(line), /[ ]+/), (x, i) => i > 0), x => +x);
	const now = { idle: n[3] + n[4], total: 0 };
	for (let i = 0; i < 8; i++)
		now.total += n[i] ?? 0;
	const all = before ? now.total - before.total : 0;
	now.load = all > 0 ? 100.0 * (all - (now.idle - before.idle)) / all : null;
	return now;
};
