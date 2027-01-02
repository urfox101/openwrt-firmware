'use strict';
'require view';
'require fs';
'require poll';
'require rpc';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const HOME = 1, BRIDGE = 'br-lan';
const PRIVATE = [ '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '169.254.0.0/16', '100.64.0.0/10' ];
const callDevices = rpc.declare({ object: 'luci-rpc', method: 'getNetworkDevices', expect: { '': {} } });

const isJack = name => /^(lan\d+|eth1)$/.test(name);
/* On a router with LAN 4 but no LAN 5 (RE-CP-03) any jack may be the WAN, and eth1 is the fast one. */
let uplink = 'WAN 孔', fastFirst = false;
const label = name => name === 'eth1' ? `${uplink}（eth1）` : `LAN ${name.slice(3)}`;
/* From left to right as on the back of the case: the fast jack of the RE-CP-03 is next to LAN 1. */
const inOrder = (names, first) => names.sort((a, b) => a === 'eth1' ? (first ? -1 : 1) : b === 'eth1' ? (first ? 1 : -1) : a < b ? -1 : 1);
const list = v => Array.isArray(v) ? v : v ? String(v).split(/\s+/) : [];
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
/* What the kernel says about a port in the bridge. */
const STATES = { 0: [ 'idle', '停用' ], 1: [ 'wait', '檢查迴圈中' ], 2: [ 'wait', '檢查迴圈中' ], 3: [ 'good', '正常' ], 4: [ 'fail', '已擋下迴圈' ] };

const quad = ip => /^(\d{1,3}\.){3}\d{1,3}$/.test(ip) && ip.split('.').every(x => +x < 256) ? ip.split('.').map(Number) : null;
const BANDS = [ [ 'all', '2.4 GHz 和 5 GHz' ], [ '2g', '只用 2.4 GHz（智慧家電建議）' ], [ '5g', '只用 5 GHz' ] ];
const net24 = ip => ip.split('.').slice(0, 3).join('.');

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ callDevices(), uci.load([ 'network', 'dhcp', 'firewall', 'wireless' ]), L.resolveDefault(uci.load('routermode'), null),
			L.resolveDefault(uci.load('wan-detect'), null) ]);
	},

	/* The Wi-Fi sections of a VLAN, those switched off included. */
	wifis(vid) {
		return uci.sections('wireless', 'wifi-iface').filter(i => i['.name'].startsWith(`pvlan${vid}_`));
	},

	read() {
		this.radios = uci.sections('wireless', 'wifi-device');
		this.bridge = uci.sections('network', 'device').find(s => s.name === BRIDGE);
		this.jacks = inOrder(list(this.bridge && this.bridge.ports).filter(isJack), fastFirst);
		this.foreign = uci.sections('network', 'bridge-vlan').some(s => s.device === BRIDGE);
		this.vlans = uci.sections('network', 'portvlan').map(s => {
			const net = uci.get('network', `vlan${s.vid}`) || {}, wifis = this.wifis(s.vid), on = wifis.filter(i => !rp.on(i.disabled)), w = on[0] || wifis[0] || {};
			const bands = (on.length ? on : wifis).map(i => (uci.get('wireless', i.device) || {}).band);
			return { vid: String(s.vid || ''), name: s.name || '', gateway: net.proto === 'static', ip: rp.first(net.ipaddr) || '', ports: list(s.ports),
				iot: net.proto === 'static' || on.length > 0, wifi: on.length > 0, ssid: w.ssid || '', key: w.key || '', enc: w.encryption || 'psk2', band: bands.length === 1 ? bands[0] : 'all' };
		});
		this.ports = {};
		this.jacks.forEach(j => {
			const u = this.vlans.find(v => v.ports.includes(`${j}:u`));
			this.ports[j] = { own: u || null, tagged: new Set(this.vlans.filter(v => v !== u && v.ports.includes(`${j}:t`))) };
		});
	},

	/* The jacks with their speed and what the loop protection made of them. */
	drawPorts(devices) {
		const names = inOrder(Object.keys(devices).filter(isJack), fastFirst);
		return Promise.all(names.map(n => devices[n].master === BRIDGE ? L.resolveDefault(fs.trimmed(`/sys/class/net/${n}/brport/state`), '') : null)).then(states => {
			const wan = uci.get('network', 'wan', 'device');
			this.status.replaceChildren(...names.map((n, i) => {
				const link = devices[n].link || {}, up = !!link.carrier;
				const role = n === wan ? '接外網（WAN）' : devices[n].master !== BRIDGE ? '其他用途' : null;
				const state = !up ? [ 'idle', '沒有插線' ] : role ? [ 'good', role ] : STATES[states[i]] || [ 'good', '正常' ];
				return h('li', { 'class': !up ? 'is-down' : state[0] === 'fail' || link.speed < 1000 ? 'is-slow' : '' },
					h('strong', {}, label(n)),
					up ? h('span', {}, rp.speed(link.speed) + (link.duplex === 'half' ? '（半雙工）' : '')) : null,
					rp.state(state[0], state[1]));
			}));
			this.loop.hidden = !states.some((s, i) => s === '4' && (devices[names[i]].link || {}).carrier);
		});
	},

	addVlan() {
		let vid = 20;
		while (this.vlans.some(v => +v.vid === vid)) vid += 10;
		this.vlans.push({ vid: String(vid), name: '', gateway: false, ip: '', ports: [], iot: false, wifi: false, ssid: '', key: '', enc: 'psk2', band: 'all' });
		this.drawVlans();
	},

	removeVlan(v) {
		this.vlans = this.vlans.filter(x => x !== v);
		Object.values(this.ports).forEach(p => { if (p.own === v) p.own = null; p.tagged.delete(v); });
		this.drawVlans();
	},

	/* Off by default. An access point leaves the addresses to the main router. */
	setIot(v, on) {
		v.iot = v.wifi = on;
		v.gateway = on && (uci.get('routermode', 'main', 'mode') || (uci.get('network', 'wan', 'proto') ? 'router' : 'ap')) === 'router';
		if (!on)
			return;
		v.name ||= 'IoT';
		v.ssid ||= 'Home-IoT';
		if (v.gateway && !v.ip) v.ip = `10.4.${+v.vid % 250}.1`;
		if (!v.key) v.band = '2g';
	},

	title(v) {
		return v.name ? `${v.name}（${v.vid}）` : `VLAN ${v.vid}`;
	},

	drawVlans() {
		const change = (el, fn) => { el.addEventListener('change', () => { fn(el); this.drawVlans(); }); return el; };
		const rows = this.vlans.map((v, i) => h('div', { 'class': 'rp-form' },
			h('h4', {}, this.title(v)),
			rp.row('編號', change(rp.input(`v-vid-${i}`, v.vid, { 'inputmode': 'numeric', 'maxlength': 4 }), el => { v.vid = el.value.trim(); }), '2 到 4094。另一端的交換器或分享器要用同一個編號。'),
			rp.row('名稱', change(rp.input(`v-name-${i}`, v.name, { 'maxlength': 32, 'placeholder': '例如：監視器' }), el => { v.name = el.value.trim(); })),
			rp.row('IoT 網路', change(rp.toggle(`v-iot-${i}`, v.iot, '啟用'), el => this.setIot(v, el.querySelector('input').checked)),
				'給智慧家電、監視器用的隔離網路，可以有專用的 Wi-Fi。關閉時只區分網路孔。'),
			v.iot ? [
				rp.row('由這台分配 IP', change(rp.toggle(`v-gw-${i}`, v.gateway, '啟用'), el => {
					v.gateway = el.querySelector('input').checked;
					if (v.gateway && !v.ip) v.ip = `10.4.${+v.vid % 250}.1`;
				}), '開啟後，這個 VLAN 可以上網，但連不到家裡的裝置。如果主路由器已經在這個 VLAN 分配 IP，請保持關閉。'),
				v.gateway ? rp.row('這台在 VLAN 的位址', change(rp.input(`v-ip-${i}`, v.ip, { 'inputmode': 'decimal' }), el => { v.ip = el.value.trim(); })) : null,
				this.radios.length ? rp.row('專用 Wi-Fi', change(rp.toggle(`v-wifi-${i}`, v.wifi, '啟用'), el => { v.wifi = el.querySelector('input').checked; }),
					'連上這個 Wi-Fi 名稱的裝置都屬於這個 VLAN。') : null,
				v.wifi ? [
					rp.row('Wi-Fi 名稱（SSID）', change(rp.input(`v-ssid-${i}`, v.ssid, { 'maxlength': 32 }), el => { v.ssid = el.value; })),
					rp.row('Wi-Fi 密碼', change(rp.password(`v-key-${i}`, v.key), el => { v.key = el.querySelector('input').value; }), '8 到 63 個英文、數字或符號。'),
					rp.row('加密方式', rp.select(`v-enc-${i}`, [ [ 'psk2', 'WPA2' ], [ 'sae-mixed', 'WPA2 / WPA3' ] ], v.enc, ev => { v.enc = ev.target.value; })),
					rp.row('頻段', rp.select(`v-band-${i}`, BANDS, v.band, ev => { v.band = ev.target.value; })) ] : null ] : null,
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'click': () => this.removeVlan(v) }, `刪除 ${this.title(v)}`))));

		const table = this.vlans.length ? h('div', { 'class': 'rp-scroll' }, h('table', { 'class': 'rp-bands' },
			h('thead', {}, h('tr', {}, h('th', {}, '網路孔'), h('th', {}, '插上的裝置屬於'), h('th', {}, '另外帶標籤通過'))),
			h('tbody', {}, this.jacks.map(j => {
				const p = this.ports[j];
				const own = rp.select(`p-own-${j}`, [ [ 'home', '家用網路' ], ...this.vlans.map((v, i) => [ String(i), this.title(v) ]) ], p.own ? String(this.vlans.indexOf(p.own)) : 'home', ev => {
					p.own = ev.target.value === 'home' ? null : this.vlans[+ev.target.value];
					p.tagged.delete(p.own);
					this.drawVlans();
				});
				own.setAttribute('aria-label', `${label(j)}：插上的裝置屬於`);
				return h('tr', {}, h('th', {}, label(j)), h('td', {}, own), h('td', {}, this.vlans.filter(v => v !== p.own).map(v => {
					const box = E('input', { 'type': 'checkbox', 'aria-label': `${label(j)}：${this.title(v)} 帶標籤` });
					box.checked = p.tagged.has(v);
					box.addEventListener('change', () => { box.checked ? p.tagged.add(v) : p.tagged.delete(v); });
					return h('label', { 'class': 'rp-check' }, box, this.title(v));
				})));
			})))) : h('p', { 'class': 'rp-empty' }, '目前沒有 VLAN，所有網路孔都在家用網路。');

		this.editor.replaceChildren(...[ ...rows,
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.addVlan() }, '新增 VLAN')),
			h('h4', {}, '每個網路孔'), table,
			this.vlans.length ? h('p', { 'class': 'rp-hint' }, '接電腦、監視器這類一般裝置，只要選「插上的裝置屬於」。接另一台支援 VLAN 的交換器或分享器時，才勾選「另外帶標籤通過」。') : null ].filter(x => x));
	},

	validate() {
		const errors = [], vids = this.vlans.map(v => v.vid), used = {};
		uci.sections('network', 'interface').forEach(i => {
			if (!/^vlan\d+$/.test(i['.name']) && quad(String(rp.first(i.ipaddr) || '').split('/')[0]))
				used[net24(rp.first(i.ipaddr))] = true;
		});
		this.vlans.forEach(v => {
			if (!/^[1-9]\d{0,3}$/.test(v.vid) || +v.vid < 2 || +v.vid > 4094)
				errors.push(`「${v.vid}」不能當 VLAN 編號，請填 2 到 4094。`);
			else if (vids.filter(x => x === v.vid).length > 1)
				errors.push(`VLAN 編號 ${v.vid} 重複了。`);
			if (v.wifi) {
				if (!v.ssid.trim() || new TextEncoder().encode(v.ssid).length > 32)
					errors.push(`${this.title(v)} 的 Wi-Fi 名稱要有 1 到 32 個位元組，一個中文字算 3 個。`);
				else if (this.vlans.some(x => x !== v && x.wifi && x.ssid === v.ssid) || uci.sections('wireless', 'wifi-iface').some(i => !/^pvlan\d+_/.test(i['.name']) && !rp.on(i.disabled) && i.ssid === v.ssid))
					errors.push(`Wi-Fi 名稱「${v.ssid}」已經有別的網路在用，請換一個。`);
				if (!/^[\x20-\x7e]{8,63}$/.test(v.key))
					errors.push(`${this.title(v)} 的 Wi-Fi 密碼要有 8 到 63 個英文、數字或符號。`);
			}
			if (!v.gateway)
				return;
			const q = quad(v.ip);
			if (!q || !(q[0] === 10 || q[0] === 192 && q[1] === 168 || q[0] === 172 && q[1] >= 16 && q[1] < 32) || q[3] < 1 || q[3] > 254)
				errors.push(`${this.title(v)} 的位址要是內部網路的 IP，例如 10.4.20.1。`);
			else if (used[net24(v.ip)])
				errors.push(`${this.title(v)} 的位址和其他網路的網段重複了，請換一個。`);
			else
				used[net24(v.ip)] = true;
		});
		if (this.vlans.length && !this.jacks.some(j => !this.ports[j].own))
			errors.push('至少要有一個網路孔留在家用網路，否則可能連不到這台。');
		return [ ...new Set(errors) ];
	},

	commit() {
		let n = 0;
		const put = (conf, sec, opt, v) => { if (rp.put(conf, sec, opt, v)) n++; };
		const lists = (conf, sec, opt, v) => {
			if (JSON.stringify(list(uci.get(conf, sec, opt))) !== JSON.stringify(v)) { uci.set(conf, sec, opt, v.length ? v : null); n++; }
		};
		const ensure = (conf, type, name) => { if (!uci.get(conf, name)) { uci.add(conf, type, name); n++; } };
		const drop = (conf, name) => { if (uci.get(conf, name)) { uci.remove(conf, name); n++; } };
		const br = this.bridge['.name'];

		const stp = checked('s-stp');
		if (rp.on(this.bridge.stp) !== stp) put('network', br, 'stp', stp ? '1' : '0');
		put('network', br, 'priority', stp ? val('s-prio') : null);
		if (rp.on(this.bridge.igmp_snooping) !== checked('s-igmp')) put('network', br, 'igmp_snooping', checked('s-igmp') ? '1' : '0');
		if (checked('s-jumbo') || uci.get('network', 'ports')) {
			ensure('network', 'portswitch', 'ports');
			put('network', 'ports', 'jumbo', checked('s-jumbo') ? '1' : '0');
		}
		if (this.autoWan)
			put('wan-detect', 'main', 'enabled', checked('s-auto') ? '1' : '0');
		if (this.foreign)
			return n;

		const keep = this.vlans.map(v => v.vid);
		uci.sections('network', 'portvlan').forEach(s => {
			if (keep.includes(String(s.vid)) && s['.name'] === `pv${s.vid}`) return;
			drop('network', s['.name']);
			if (!keep.includes(String(s.vid))) { drop('network', `vlan${s.vid}`); drop('dhcp', `vlan${s.vid}`); }
		});
		if (keep.length || this.bridge.vlan_filtering != null)
			put('network', br, 'vlan_filtering', keep.length ? '1' : null);

		uci.sections('wireless', 'wifi-iface').forEach(i => {
			const m = /^pvlan(\d+)_/.exec(i['.name']);
			if (m && !keep.includes(m[1])) drop('wireless', i['.name']);
		});
		this.vlans.forEach(v => this.radios.forEach(r => {
			const name = `pvlan${v.vid}_${r['.name']}`;
			if (!v.wifi || v.band !== 'all' && r.band !== v.band)
				return uci.get('wireless', name) ? put('wireless', name, 'disabled', '1') : null;
			ensure('wireless', 'wifi-iface', name);
			const o = { device: r['.name'], mode: 'ap', network: `vlan${v.vid}`, ssid: v.ssid, encryption: v.enc, key: v.key, disabled: '0' };
			Object.keys(o).forEach(k => put('wireless', name, k, o[k]));
		}));

		this.vlans.forEach(v => {
			const pv = `pv${v.vid}`, net = `vlan${v.vid}`;
			ensure('network', 'portvlan', pv);
			put('network', pv, 'vid', v.vid);
			put('network', pv, 'name', v.name);
			/* Always the same order in the config, or a page that nobody touched would have changes. */
			lists('network', pv, 'ports', inOrder(this.jacks.slice(), false).map(j => this.ports[j].own === v ? `${j}:u` : this.ports[j].tagged.has(v) ? `${j}:t` : null).filter(x => x)
				/* The jack that is the WAN now may come back. */
				.concat(v.ports.filter(p => !this.jacks.includes(p.replace(/:.*/, '')))));
			ensure('network', 'interface', net);
			put('network', net, 'device', `${BRIDGE}.${v.vid}`);
			put('network', net, 'proto', v.gateway ? 'static' : 'none');
			put('network', net, 'ipaddr', v.gateway ? v.ip : null);
			put('network', net, 'netmask', v.gateway ? '255.255.255.0' : null);
			if (!v.gateway)
				return drop('dhcp', net);
			ensure('dhcp', 'dhcp', net);
			const dhcp = { interface: net, start: '10', limit: '200', leasetime: '12h', dhcpv4: 'server', dhcpv6: 'disabled', ra: 'disabled' };
			Object.keys(dhcp).forEach(o => put('dhcp', net, o, dhcp[o]));
		});

		const gateways = this.vlans.filter(v => v.gateway);
		if (!gateways.length) {
			uci.sections('firewall').filter(s => /^pvlan(_|$)/.test(s['.name'])).forEach(s => drop('firewall', s['.name']));
			return n;
		}
		ensure('firewall', 'zone', 'pvlan');
		const zone = { name: 'pvlan', input: 'REJECT', output: 'ACCEPT', forward: 'REJECT' };
		Object.keys(zone).forEach(o => put('firewall', 'pvlan', o, zone[o]));
		lists('firewall', 'pvlan', 'network', gateways.map(v => `vlan${v.vid}`));
		/* As an access point the way out is the LAN, as a router it is the WAN. From home into a VLAN is allowed. */
		[ [ 'pvlan', 'lan' ], [ 'pvlan', 'wan' ], [ 'lan', 'pvlan' ] ].forEach(([ src, dest ]) => {
			const f = src === 'lan' ? 'pvlan_home' : `pvlan_${dest}`;
			ensure('firewall', 'forwarding', f);
			put('firewall', f, 'src', src);
			put('firewall', f, 'dest', dest);
		});
		const rule = (name, title, opts) => {
			ensure('firewall', 'rule', name);
			put('firewall', name, 'name', title);
			put('firewall', name, 'src', 'pvlan');
			Object.keys(opts).forEach(o => (Array.isArray(opts[o]) ? lists : put)('firewall', name, o, opts[o]));
		};
		rule('pvlan_dhcp', 'VLAN-DHCP', { family: 'ipv4', proto: [ 'udp' ], dest_port: '67', target: 'ACCEPT' });
		rule('pvlan_dns', 'VLAN-DNS', { family: 'ipv4', proto: [ 'tcp', 'udp' ], dest_port: '53', target: 'ACCEPT' });
		rule('pvlan_block', 'VLAN-Block-Private', { family: 'ipv4', dest: '*', proto: [ 'all' ], dest_ip: PRIVATE, target: 'REJECT' });
		rule('pvlan_block6', 'VLAN-Block-IPv6', { family: 'ipv6', dest: '*', proto: [ 'all' ], target: 'REJECT' });
		/* The main router has no route back to the VLANs. */
		uci.sections('firewall', 'nat').filter(s => /^pvlan_nat\d+$/.test(s['.name']) && !gateways.some(v => s['.name'] === `pvlan_nat${v.vid}`)).forEach(s => drop('firewall', s['.name']));
		gateways.forEach(v => {
			const nat = `pvlan_nat${v.vid}`;
			ensure('firewall', 'nat', nat);
			const o = { name: `VLAN-NAT-${v.vid}`, family: 'ipv4', src: 'lan', src_ip: `${net24(v.ip)}.0/24`, target: 'MASQUERADE' };
			Object.keys(o).forEach(k => put('firewall', nat, k, o[k]));
			lists('firewall', nat, 'proto', [ 'all' ]);
		});
		return n;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		return rp.confirm('套用交換器設定', [
			'網路線和 Wi-Fi 可能中斷約 30 秒。',
			'如果 90 秒內連不回這台，會自動還原成原本的設定，請不要關掉這個頁面。',
			this.vlans.length ? '改到你目前使用的網路孔時，這台電腦會換到另一個網路。' : null
		].filter(x => x), '套用').then(ok => {
			if (!ok)
				return;
			if (!this.commit())
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return uci.save().then(() => ui.changes.apply(true));
		});
	},

	render(data) {
		if (data[0].lan4 && data[0].eth1 && !data[0].lan5) { uplink = '2.5G 孔'; fastFirst = true; }
		this.read();
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		if (!this.bridge)
			return rp.page(rp.title('network', '交換器與 VLAN'), rp.section('lan', '無法使用', `這台沒有名為 ${BRIDGE} 的橋接器。`));
		/* Where there is a router mode, its page has this switch. */
		this.autoWan = !!uci.get('wan-detect', 'main') && !uci.get('routermode', 'main');
		this.status = h('ul', { 'class': 'rp-ports' });
		this.loop = h('div', { 'class': 'rp-alert', 'role': 'status', 'hidden': '' }, h('p', {}, '有網路線接成迴圈，或同時接了備用線路。防迴圈已經擋下其中一個孔，網路可以正常使用。如果不是刻意接的，請拔掉多餘的線。'));
		this.editor = h('div', {});
		this.drawVlans();
		const update = () => callDevices().then(d => this.drawPorts(d));
		poll.add(update, 5);

		const prio = rp.row('這台的角色', rp.select('s-prio', [ [ '', '自動' ], [ '4096', '主要交換器' ], [ '61440', '一般節點' ] ], this.bridge.priority || ''), '主要交換器通常是主路由器，全家只設一台。不確定就選「自動」。');
		const stp = rp.toggle('s-stp', rp.on(this.bridge.stp), '啟用', ev => { prio.hidden = !ev.target.checked; });
		prio.hidden = !rp.on(this.bridge.stp);

		return this.drawPorts(data[0]).then(() => rp.page(rp.title('network', '交換器與 VLAN'), this.errors, this.loop,
			rp.section('lan', '網路孔', null, this.status),
			this.autoWan ? rp.section('route', '自動辨識 WAN 孔', '數據機插在哪個孔，就把那個孔當成 WAN，其他孔都當 LAN。', h('div', { 'class': 'rp-form' },
				rp.row('自動辨識', rp.toggle('s-auto', uci.get('wan-detect', 'main', 'enabled') === '1', '啟用'), '支援 PPPoE 和自動取得 IP。換孔後約一分鐘會恢復上網；目前的 WAN 能上網時不會變動。'))) : null,
			rp.section('route', '防止迴圈（STP）', '網路線兩頭接到同一個網路時，整個網路會癱瘓。STP 會自動擋下多出來的那條路。', h('div', { 'class': 'rp-form' },
				rp.row('防止迴圈', stp, '建議保持開啟。插線後要等約 20 秒才會通。'),
				prio,
				rp.row('多播只送給需要的孔', rp.toggle('s-igmp', rp.on(this.bridge.igmp_snooping), '啟用（IGMP Snooping）'), 'IPTV 影響其他裝置的網速時再開。開啟後如果找不到投影或智慧家電，請關閉。'))),
			rp.section('speed', '大型封包（Jumbo Frame）', '電腦和 NAS 用網路線互傳大檔案時，可以減輕負擔。', h('div', { 'class': 'rp-form' },
				rp.row('大型封包', rp.toggle('s-jumbo', rp.on(uci.get('network', 'ports', 'jumbo')), '允許 LAN 孔之間傳送（MTU 9000）'),
					'兩端的裝置都要插在這台的 LAN 孔，並各自把 MTU 設成 9000。上網、Wi-Fi 和 WAN 孔維持 1500。中間如果還有其他交換器，也要支援。'))),
			rp.section('tag', 'VLAN', '把網路孔和 Wi-Fi 分成互相隔開的網路，例如監視器一組、家用電腦一組。家用網路就是沒有標籤的那一個（編號 1）。',
				this.foreign ? h('p', {}, '這台已經用「網路 → 介面 → 裝置」設定過 VLAN，請在那裡修改，這裡不會變更它。') : this.editor,
				this.foreign ? null : h('p', { 'class': 'rp-hint' }, '每台的 VLAN 要分別設定。用無線回程連線的 EasyMesh 節點不能傳送 VLAN 標籤，那台請開啟「由這台分配 IP」。')),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定'))));
	}
});
