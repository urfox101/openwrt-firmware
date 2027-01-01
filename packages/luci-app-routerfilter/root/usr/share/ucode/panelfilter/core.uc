/*
 * What the page for Pi-hole and CrowdSec needs to know, without touching the system.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

/* "http://192.168.1.2:8000/admin/" -> { url: "http://192.168.1.2:8000", host: "192.168.1.2" } */
export function parse_url(text) {
	const m = match(lc(trim(text ?? '')), /^(https?):\/\/([a-z0-9][a-z0-9.-]*|\[[0-9a-f:]+\])(:([0-9]{1,5}))?(\/admin)?\/?$/);
	if (!m || m[4] && !(int(m[4], 10) > 0 && int(m[4], 10) < 65536))
		return null;
	return { url: `${m[1]}://${m[2]}${m[3] ?? ''}`, host: replace(m[2], /[][]/g, '') };
};

const quote = s => `"${replace(replace(replace(`${s}`, '\\', '\\\\'), '"', '\\"'), /[\r\n]/g, '')}"`;

/* A file for curl -K, so that no secret shows up in the list of processes. */
export function curl_config(o) {
	const out = [ 'silent', 'globoff', 'noproxy = "*"', 'connect-timeout = 1', `max-time = ${o.time ?? 4}`, `url = ${quote(o.url)}`, `request = ${quote(o.method ?? 'GET')}` ];
	/* Pi-hole signs its certificate itself. */
	if (substr(o.url, 0, 6) == 'https:')
		push(out, 'insecure');
	for (let k, v in o.headers ?? {})
		push(out, `header = ${quote(`${k}: ${v}`)}`);
	if (o.body)
		push(out, 'header = "Content-Type: application/json"', `data-binary = ${quote(`@${o.body}`)}`);
	push(out, o.output ? `output = ${quote(o.output)}` : 'write-out = "\\n%{http_code}"');
	return join('\n', out) + '\n';
};

/* The body, and the status on a line of its own behind it. No answer is code 0. */
export function response(text) {
	const at = rindex(text ?? '', '\n');
	const code = at >= 0 ? int(substr(text, at + 1), 10) : 0;
	let body = null;
	try { body = json(substr(text, 0, at)); } catch (e) { }
	return { code: code > 0 ? code : 0, body };
};

/* What a login was answered with: a session, or the reason why there is none. */
export function session(r) {
	const s = r.body?.session;
	if (r.code == 200 && s?.valid)
		return { sid: s.sid ?? '' };
	if (!r.code)
		return { error: 'down' };
	if (r.code == 429)
		return { error: 'busy' };
	if (s?.totp || index(lc(r.body?.error?.message ?? ''), '2fa') >= 0)
		return { error: 'totp' };
	return { error: r.code == 401 ? 'password' : 'answer' };
};

/* Everything but letters, digits and "-._~" as %XX. */
export function encode(s) {
	return replace(s, /[^A-Za-z0-9._~-]/g, c => sprintf('%%%02X', ord(c)));
};

export function is_domain(s) {
	return length(s ?? '') <= 253 && !!match(s ?? '', /^([a-z0-9_]([a-z0-9_-]{0,61}[a-z0-9_])?\.)+[a-z]([a-z0-9-]{0,61}[a-z0-9])?$/);
};

/* The same expression as the one that Pi-hole makes for "add as wildcard". */
export function wildcard(domain) {
	return `(\\.|^)${replace(domain, '.', '\\.')}$`;
};

/* The domain of such an expression, null for any other one. */
export function plain(regex) {
	const m = match(regex ?? '', /^\(\\\.\|\^\)([a-z0-9_\\.-]+)\$$/), d = m ? replace(m[1], '\\.', '.') : null;
	return is_domain(d) ? d : null;
};

export function rules(list) {
	return map(filter(list ?? [], d => d.type in [ 'allow', 'deny' ] && d.kind in [ 'exact', 'regex' ]), d => {
		const inner = d.kind == 'regex' ? plain(d.domain) : null;
		return { domain: d.domain, type: d.type, kind: d.kind, enabled: !!d.enabled, name: inner ?? d.unicode ?? d.domain, sub: !!inner };
	});
};

export function overview(summary, blocking, top) {
	const q = summary?.queries ?? {}, g = summary?.gravity ?? {};
	return {
		total: q.total ?? 0, blocked: q.blocked ?? 0, percent: q.percent_blocked ?? 0,
		list: g.domains_being_blocked ?? 0, updated: g.last_update ?? 0,
		blocking: blocking?.blocking ?? 'unknown', timer: blocking?.timer != null ? int(blocking.timer) : null,
		top: map(top?.domains ?? [], d => ({ domain: d.domain, count: d.count }))
	};
};

/* The DNS servers of dnsmasq: Pi-hole, those for a single domain, and those that step in. */
export function servers(value, host) {
	const all = type(value) == 'array' ? value : value ? [ value ] : [];
	const spare = filter(all, s => s != host && substr(s, 0, 1) != '/');
	return { used: host in all, first: filter(all, s => substr(s, 0, 1) != '/')[0] == host, spare, rest: filter(all, s => !(s in spare)) };
};

/* Packets that the lists have stopped, from "nft -j list counters". */
export function dropped(data) {
	let n = 0;
	for (let x in data?.nftables ?? [])
		if (match(x.counter?.name ?? '', /^crowdsec6?-blacklists/))
			n += x.counter.packets;
	return n;
};

export function decisions(list) {
	return map(filter(list ?? [], d => type(d) == 'object'), d => ({ value: d.value, type: d.type, origin: d.origin, scenario: d.scenario, duration: d.duration }));
};
