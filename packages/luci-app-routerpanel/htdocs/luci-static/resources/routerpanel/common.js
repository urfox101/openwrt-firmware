'use strict';
'require baseclass';
'require rpc';
'require uci';
'require ui';

const callBoard = rpc.declare({ object: 'system', method: 'board' });
const callInfo = rpc.declare({ object: 'system', method: 'info' });
const callWireless = rpc.declare({ object: 'luci-rpc', method: 'getWirelessDevices', expect: { '': {} } });
const callDevices = rpc.declare({ object: 'luci-rpc', method: 'getNetworkDevices', expect: { '': {} } });
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });
const callInterfaces = rpc.declare({ object: 'network.interface', method: 'dump', expect: { interface: [] } });
const callAssoc = rpc.declare({ object: 'iwinfo', method: 'assoclist', params: [ 'device' ], expect: { results: [] } });
const callFreq = rpc.declare({ object: 'iwinfo', method: 'freqlist', params: [ 'device' ], expect: { results: [] } });

/* Children always go in as an array: LuCI's E() parses a bare string as HTML,
 * and SSIDs and host names come from other people's devices. */
function h(tag, attrs, ...kids) {
	return E(tag, attrs || {}, kids.flat(Infinity).filter(k => k != null && k !== false));
}

/* Pictures from routerpanel/icons, always next to a text label. */
function icon(name) {
	return E('img', { 'class': 'rp-icon', 'src': L.resource(`routerpanel/icons/${name}.webp`), 'alt': '' });
}

const first = v => Array.isArray(v) ? v[0] : v;
const on = v => v === '1' || v === true || v === 'on' || v === 'true' || v === 'yes' || v === 'enabled';

return baseclass.extend({
	h: h,
	icon: icon,
	first: first,
	on: on,
	callFreq: callFreq,
	callWireless: callWireless,
	callInterfaces: callInterfaces,

	page(...content) {
		return h('div', { 'class': 'rp' },
			// Our own theme has it in the page head already.
			document.head.querySelector('link[href*="routerpanel/panel.css"]') ? [] :
				E('link', { 'rel': 'stylesheet', 'href': L.resource('routerpanel/panel.css') + '?v=8' }),
			content);
	},

	title(iconName, text) {
		return h('h2', {}, icon(iconName), text);
	},

	/* Pages that are switched off stay in the menu tree, only marked. */
	available(tree, path) {
		return !!path.split('/').reduce((node, part) => {
			const next = node?.children?.[part];
			return next && next.satisfied !== false ? next : null;
		}, tree);
	},

	/* A page and the one below it in the menu. That one can be missing, by package or by mode, and then there is nothing to choose. */
	async tabs(node, title, child, childTitle, current) {
		const tree = await L.resolveDefault(ui.menu.load(), {});
		if (!this.available(tree, `admin/${node}/${child}`))
			return null;
		return h('ul', { 'class': 'tabs' }, [ [ 'main', `admin/${node}`, title ], [ child, `admin/${node}/${child}`, childTitle ] ].map(t =>
			h('li', { 'class': t[0] === current ? 'active' : '' },
				h('a', Object.assign({ 'href': L.url(t[1]) }, t[0] === current ? { 'aria-current': 'page' } : {}), t[2]))));
	},

	wifiTabs(current) {
		return this.tabs('panel-wifi', '家用 Wi-Fi', 'guest', '客人 Wi-Fi', current);
	},

	modeTabs(current) {
		return this.tabs('panel-mode', '選擇模式', 'repeater', '中繼設定', current);
	},

	vpnTabs(current) {
		return this.tabs('panel-vpn', 'Tailscale', 'wireguard', 'WireGuard', current);
	},

	/* What the VPN and family pages need to know about the network. An access point leaves the rest to its gateway. */
	async network() {
		const [ all ] = await Promise.all([ L.resolveDefault(callInterfaces(), []), L.resolveDefault(uci.load('routermode'), null) ]);
		const find = name => all.find(i => i.interface === name) || {}, ip = i => (i['ipv4-address'] || [])[0];
		const lan = ip(find('lan')), wan = ip(find('wan')), p = wan ? wan.address.split('.').map(Number) : [];
		return {
			ap: uci.sections('routermode', 'routermode').length > 0 && uci.get('routermode', 'main', 'mode') !== 'router',
			gateway: ((find('lan').route || []).find(r => r.target === '0.0.0.0' && !r.mask) || {}).nexthop,
			lan: lan ? { address: lan.address, mask: [ 24, 16, 8, 0 ].map(n => ((0xffffffff << (32 - lan.mask)) >>> n) & 255).join('.') } : null,
			wan: wan ? { address: wan.address, private: p[0] === 10 || p[0] === 192 && p[1] === 168 || p[0] === 172 && p[1] >= 16 && p[1] < 32 || p[0] === 100 && p[1] >= 64 && p[1] < 128 } : null
		};
	},

	section(iconName, title, note, ...content) {
		return h('section', { 'class': 'rp-section' },
			h('h3', {}, icon(iconName), title), note ? h('p', { 'class': 'rp-note' }, note) : null, content);
	},

	row(label, field, hint) {
		const id = field.id || (field.querySelector && field.querySelector('[id]') || {}).id;
		return h('div', { 'class': 'rp-row' },
			h('label', id ? { 'class': 'rp-label', 'for': id } : { 'class': 'rp-label' }, label),
			h('div', { 'class': 'rp-field' }, field, hint ? h('p', { 'class': 'rp-hint' }, hint) : null));
	},

	/* tone: good, wait, fail or idle */
	state(tone, text) {
		return h('span', { 'class': `rp-state is-${tone}` }, text);
	},

	signal(dbm) {
		const level = dbm >= -60 ? 4 : dbm >= -70 ? 3 : dbm >= -80 ? 2 : 1;
		return h('span', { 'class': `rp-signal is-${level > 2 ? 'good' : level === 2 ? 'wait' : 'fail'}` },
			h('span', { 'class': 'rp-bars', 'aria-hidden': 'true' }, [ 1, 2, 3, 4 ].map(n => h('i', { 'class': n <= level ? 'on' : '' }))),
			`${[ '太弱', '偏弱', '普通', '很好' ][level - 1]}（${dbm} dBm）`);
	},

	input(id, value, attrs) {
		return E('input', Object.assign({ 'id': id, 'type': 'text', 'value': value ?? '', 'autocomplete': 'off' }, attrs || {}));
	},

	password(id, value) {
		const field = this.input(id, value, { 'type': 'password', 'autocomplete': 'new-password' });
		const toggle = h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'aria-pressed': 'false', 'click': () => {
			const show = field.type === 'password';
			field.type = show ? 'text' : 'password';
			toggle.textContent = show ? '隱藏' : '顯示';
			toggle.setAttribute('aria-pressed', show ? 'true' : 'false');
		} }, '顯示');
		return h('div', { 'class': 'rp-inline' }, field, toggle);
	},

	select(id, options, value, onchange) {
		const known = options.some(o => o[0] === value);
		const list = known || value == null ? options : options.concat([ [ value, value ] ]);
		const el = h('select', { 'id': id }, list.map(o => h('option', { 'value': o[0] }, o[1])));
		el.value = value ?? options[0][0];
		if (onchange)
			el.addEventListener('change', onchange);
		return el;
	},

	toggle(id, checked, label, onchange) {
		const box = E('input', { 'type': 'checkbox', 'id': id, 'role': 'switch' });
		box.checked = !!checked;
		if (onchange)
			box.addEventListener('change', onchange);
		return h('label', { 'class': 'rp-switch', 'for': id }, box, h('span', { 'class': 'rp-track', 'aria-hidden': 'true' }), h('span', {}, label));
	},

	showErrors(box, errors) {
		box.replaceChildren(...errors.map(e => h('p', {}, e)));
		box.hidden = !errors.length;
		if (errors.length)
			box.scrollIntoView({ block: 'center' });
		return !errors.length;
	},

	confirm(title, lines, action, danger) {
		return new Promise(resolve => {
			const done = ok => { ui.hideModal(); resolve(ok); };
			ui.showModal([ title ], [
				...lines.map(l => h('p', {}, l)),
				h('div', { 'class': 'right' },
					h('button', { 'class': 'btn cbi-button', 'click': () => done(false) }, '取消'), ' ',
					h('button', { 'class': 'btn cbi-button ' + (danger ? 'cbi-button-negative' : 'cbi-button-apply'), 'click': () => done(true) }, action))
			]);
		});
	},

	/* Set only what really changed, so an untouched field never ends up in the config. */
	put(config, section, option, value) {
		const old = uci.get(config, section, option);
		const next = value == null || value === '' ? null : value;
		if (String(first(old) ?? '') === String(first(next) ?? '') && !(Array.isArray(old) && old.length > 1))
			return false;
		if (next == null)
			uci.unset(config, section, option);
		else
			uci.set(config, section, option, next);
		return true;
	},

	bandName(band) {
		return { '2g': '2.4 GHz', '5g': '5 GHz', '6g': '6 GHz' }[band] || band;
	},

	/* One entry per radio, with its main LAN access point and live state. */
	radios(wireless) {
		const ifaces = uci.sections('wireless', 'wifi-iface');
		return uci.sections('wireless', 'wifi-device').map(dev => {
			const name = dev['.name'];
			const mine = ifaces.filter(i => first(i.device) === name);
			/* The guest network and the VLANs have pages of their own, meshd_* is the hidden link between mesh units. */
			const aps = mine.filter(i => (i.mode || 'ap') === 'ap' && !/^(guest|vlan\d+)$/.test(first(i.network)) && !i['.name'].startsWith('meshd_'));
			const ap = aps[0] || null;
			const state = wireless[name] || {};
			const live = ap ? (state.interfaces || []).find(i => i.section === ap['.name']) : null;
			const band = dev.band || (/a/.test(dev.hwmode || '') ? '5g' : '2g');
			return {
				name: name, band: band, dev: dev, ap: ap, extra: Math.max(aps.length - 1, 0),
				mesh: mine.filter(i => i.mode === 'mesh'),
				mtwifi: dev.type === 'mtwifi',
				ifname: live ? live.ifname : null,
				info: Object.assign({}, state.iwinfo, live ? live.iwinfo : null),
				enabled: !!ap && !on(dev.disabled) && !on(ap.disabled),
				up: !!(state.up && live)
			};
		}).sort((a, b) => a.band < b.band ? -1 : a.band > b.band ? 1 : 0);
	},

	status() {
		return Promise.all([
			callBoard(), callInfo(), callWireless(), callDevices(), callHints(), callInterfaces()
		]).then(r => {
			const s = { board: r[0], info: r[1], wireless: r[2], devices: r[3], hints: r[4], interfaces: r[5], time: Date.now() };
			s.radios = this.radios(s.wireless);
			return Promise.all(s.radios.map(x => x.ifname ? L.resolveDefault(callAssoc(x.ifname), []) : [])).then(lists => {
				s.radios.forEach((x, i) => { x.clients = lists[i]; });
				return s;
			});
		});
	},

	hostName(hints, mac) {
		const e = hints[String(mac).toUpperCase()] || {};
		return { name: e.name ? e.name.replace(/\.lan$/, '') : null, ip: (e.ipaddrs || [])[0] || null };
	},

	/* Host hints without the devices of the network outside and without this unit. */
	atHome(hints, lan) {
		const num = ip => ip.split('.').reduce((n, x) => n * 256 + +x, 0) >>> 0;
		if (!lan || !lan.address || !lan.mask) return hints;
		const mask = num(lan.mask), net = (num(lan.address) & mask) >>> 0;
		return Object.fromEntries(Object.entries(hints).filter(([ , e ]) => {
			const ips = e.ipaddrs || [];
			return !ips.length || ips.some(ip => ((num(ip) & mask) >>> 0) === net) && !ips.includes(lan.address);
		}));
	},

	speed(mbps) {
		return !(mbps > 0) ? '未連線' : mbps >= 1000 ? `${mbps / 1000} Gbps` : `${mbps} Mbps`;
	},

	rate(bytesPerSec) {
		const m = bytesPerSec * 8 / 1e6;
		return m >= 100 ? `${m.toFixed(0)} Mbps` : m >= 0.1 ? `${m.toFixed(1)} Mbps` : `${(m * 1000).toFixed(0)} Kbps`;
	},

	duration(sec) {
		const d = Math.floor(sec / 86400), hr = Math.floor(sec % 86400 / 3600), m = Math.floor(sec % 3600 / 60);
		return d ? `${d} 天 ${hr} 小時` : hr ? `${hr} 小時 ${m} 分` : `${m} 分鐘`;
	}
});
