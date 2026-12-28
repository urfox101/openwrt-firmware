'use strict';
'require view';
'require rpc';
'require uci';
'require ui';
'require uqr';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const val = id => el(id).value.trim();
const callKeys = rpc.declare({ object: 'luci.wireguard', method: 'generateKeyPair', expect: { keys: {} } });
const callPsk = rpc.declare({ object: 'luci.wireguard', method: 'generatePsk', expect: { psk: '' } });
const callInstances = rpc.declare({ object: 'luci.wireguard', method: 'getWgInstances', expect: { '': {} } });
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });

const NET = '10.3.28', MARK = '0x200/0x200', TABLE = '100';
const isKey = s => /^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$/.test(s || '');
const isIp = s => /^(\d{1,3}\.){3}\d{1,3}$/.test(s) && s.split('.').every(x => +x <= 255);
const isHost = s => isIp(s) || /^([A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)+[A-Za-z][A-Za-z0-9-]*$/.test(s);

/* A WireGuard configuration file as the VPN provider hands it out. */
function parse(text) {
	const r = { interface: {}, peers: [] };
	let part = null;
	text.split(/\r?\n/).forEach(line => {
		line = line.replace(/#.*$/, '').trim();
		if (/^\[interface\]$/i.test(line)) part = r.interface;
		else if (/^\[peer\]$/i.test(line)) r.peers.push(part = {});
		else if (part && line.includes('=')) {
			const i = line.indexOf('='), k = line.slice(0, i).trim().toLowerCase(), v = line.slice(i + 1).trim();
			part[k] = part[k] ? `${part[k]},${v}` : v;
		}
	});
	const i = r.interface, p = r.peers[0] || {}, split = v => (v || '').split(',').map(x => x.trim()).filter(x => x);
	const end = /^(?:\[([0-9a-f:]+)\]|([^:]+)):(\d+)$/i.exec(p.endpoint || '');
	const e = [];
	if (!isKey(i.privatekey) || !isKey(p.publickey) || (p.presharedkey && !isKey(p.presharedkey))) e.push('設定檔裡的金鑰不完整，請重新下載。');
	const v4 = split(i.address).filter(a => {
		const [ ip, bits ] = a.split('/');
		return isIp(ip) && (bits == null || (/^\d{1,2}$/.test(bits) && +bits >= 1 && +bits <= 32));
	});
	const host = end && (end[1] || end[2]);
	if (!v4.length) e.push('設定檔裡沒有有效的 IPv4 位址。');
	if (!end || !(+end[3] > 0 && +end[3] < 65536) || !(end[1] || isHost(end[2]))) e.push('設定檔裡沒有有效的伺服器位址（Endpoint）。');
	if (r.peers.length > 1) e.push('設定檔裡有多個伺服器，請只留一個。');
	const mtu = /^\d{3,4}$/.test(i.mtu || '') && +i.mtu >= 576 && +i.mtu <= 9000 ? i.mtu : null;
	return { errors: e, key: i.privatekey, address: v4, dns: split(i.dns).filter(isIp), mtu, peer: p.publickey, psk: p.presharedkey, host, port: end && end[3] };
}

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ rp.network(), L.resolveDefault(callInstances(), {}), L.resolveDefault(callHints(), {}), uci.load([ 'network', 'firewall', 'netguard', 'dhcp' ]), L.resolveDefault(uci.load('ddns'), null), rp.vpnTabs('wireguard') ]);
	},

	peers() {
		return uci.sections('network', 'wireguard_wgserver').filter(p => /^wgp_\d+$/.test(p['.name']));
	},

	set(conf, type, name, options) {
		if (!uci.get(conf, name)) uci.add(conf, type, name);
		Object.entries(options).forEach(([ o, v ]) => v == null || v === '' ? uci.unset(conf, name, o) : uci.set(conf, name, o, v));
	},

	drop(conf, name) {
		if (uci.get(conf, name)) uci.remove(conf, name);
	},

	apply() {
		return uci.save().then(() => uci.changes()).then(c => Object.keys(c || {}).length ? ui.changes.apply(true) : ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info'));
	},

	/* The VPN into the house */
	saveServer() {
		const on = el('vs-on').checked, port = val('vs-port'), host = val('vs-host'), e = [];
		if (on && (!/^\d{1,5}$/.test(port) || +port < 1 || +port > 65535)) e.push('連接埠請填 1 到 65535 的整數。');
		if (on && !isHost(host)) e.push('請填這個家的公開 IP 或網域名稱，手機要用它連回來。');
		if (!rp.showErrors(this.errors, e)) return;
		const has = uci.get('network', 'wgserver', 'private_key');
		return (on && !has ? callKeys() : Promise.resolve(null)).then(k => {
			if (on && !has && (!k || !isKey(k.priv) || !isKey(k.pub)))
				throw new Error('無法產生 WireGuard 金鑰，請稍後再試。');
			if (on) {
				this.set('network', 'interface', 'wgserver', { proto: 'wireguard', listen_port: port, addresses: [ `${NET}.1/24` ], disabled: '0', wanted: '1', public_host: host });
				if (k) this.set('network', 'interface', 'wgserver', { private_key: k.priv, public_key: k.pub });
				this.set('firewall', 'zone', 'wgserver', { name: 'vpn', network: [ 'wgserver' ], input: 'ACCEPT', output: 'ACCEPT', forward: 'ACCEPT', mtu_fix: '1' });
				[ [ 'vpn', 'lan' ], [ 'vpn', 'wan' ], [ 'lan', 'vpn' ] ].forEach(f => this.set('firewall', 'forwarding', `wgserver_${f[0]}_${f[1]}`, { src: f[0], dest: f[1] }));
				this.set('firewall', 'rule', 'wgserver_in', { name: 'VPN-Server', src: 'wan', proto: [ 'udp' ], dest_port: port, target: 'ACCEPT', enabled: '1' });
			} else if (uci.get('network', 'wgserver')) {
				this.set('network', 'interface', 'wgserver', { disabled: '1', wanted: '0' });
				if (uci.get('firewall', 'wgserver_in')) uci.set('firewall', 'wgserver_in', 'enabled', '0');
			}
			return this.apply();
		}).catch(err => ui.addNotification(null, h('p', {}, `套用失敗：${err.message}`), 'error'));
	},

	config(p) {
		const s = uci.get('network', 'wgserver'), ip = String(rp.first(p.allowed_ips)).split('/')[0], lan = this.status.lan;
		let home = `${NET}.0/24`;
		if (lan && isIp(lan.address || '')) {
			const mask = isIp(lan.mask || '') ? lan.mask : '255.255.255.0';
			const toInt = a => a.split('.').reduce((n, x) => (n * 256) + +x, 0) >>> 0;
			const mInt = toInt(mask);
			const net = (toInt(lan.address) & mInt) >>> 0;
			let bits = 0;
			for (let b = 31; b >= 0 && ((mInt >>> b) & 1); b--) bits++;
			const netStr = [ 24, 16, 8, 0 ].map(sh => (net >>> sh) & 255).join('.');
			home = `${netStr}/${bits || 24}, ${NET}.0/24`;
		}
		return [ '[Interface]', `PrivateKey = ${p.private_key}`, `Address = ${ip}/32`, `DNS = ${NET}.1`, '', '[Peer]', `PublicKey = ${s.public_key}`, `PresharedKey = ${p.preshared_key}`,
			`Endpoint = ${s.public_host}:${s.listen_port}`, `AllowedIPs = ${p.scope === 'home' ? home : '0.0.0.0/0, ::/0'}`, 'PersistentKeepalive = 25', '' ].join('\n');
	},

	show(p) {
		const text = this.config(p), code = h('div', { 'class': 'rp-qr' });
		code.innerHTML = uqr.renderSVG(text, { pixelSize: 4, whiteColor: 'white', blackColor: 'black' });
		ui.showModal([ `連線設定：${p.description}` ], [
			h('p', {}, '手機安裝「WireGuard」App，選「從 QR code 掃描」。電腦請下載設定檔，再用 WireGuard 匯入。'), code,
			h('p', {}, '這份設定等於家裡的鑰匙，不要傳給別人。路由器會保留一份，也會包含在設定備份裡。'),
			h('div', { 'class': 'right' },
				h('button', { 'class': 'btn cbi-button', 'click': () => {
					const url = URL.createObjectURL(new Blob([ text ], { type: 'text/plain' }));
					const a = E('a', { 'href': url, 'download': `home-${p['.name'].slice(4)}.conf` });
					a.click();
					setTimeout(() => URL.revokeObjectURL(url), 1000);
				} }, '下載設定檔'), ' ',
				h('button', { 'class': 'btn cbi-button cbi-button-apply', 'click': ui.hideModal }, '完成'))
		]);
	},

	addPeer() {
		const name = val('vs-name'), used = this.peers().map(p => +String(rp.first(p.allowed_ips)).split('/')[0].split('.')[3]);
		let n = 2;
		while (used.includes(n)) n++;
		if (!rp.showErrors(this.errors, [ !name ? '請填裝置名稱，例如「我的手機」。' : null, n > 254 ? '裝置太多了，請先刪除不用的。' : null ].filter(x => x))) return;
		return Promise.all([ callKeys(), callPsk() ]).then(r => {
			if (!r[0] || !isKey(r[0].pub) || !isKey(r[0].priv) || !isKey(r[1]))
				throw new Error('無法產生 WireGuard 金鑰，請稍後再試。');
			this.set('network', 'wireguard_wgserver', `wgp_${n}`, { description: name, public_key: r[0].pub, private_key: r[0].priv, preshared_key: r[1], allowed_ips: [ `${NET}.${n}/32` ], route_allowed_ips: '1', scope: val('vs-scope') });
			return this.apply();
		}).catch(err => ui.addNotification(null, h('p', {}, `新增裝置失敗：${err.message}`), 'error'));
	},

	/* The VPN out of the house */
	importClient() {
		const c = parse(el('vc-conf').value);
		if (!rp.showErrors(this.errors, c.errors)) return;
		this.set('network', 'interface', 'wgclient', { proto: 'wireguard', private_key: c.key, addresses: c.address, mtu: c.mtu, disabled: '0', wanted: '1' });
		uci.sections('network', 'wireguard_wgclient').forEach(p => uci.remove('network', p['.name']));
		this.set('network', 'wireguard_wgclient', 'wgclient_peer', { public_key: c.peer, preshared_key: c.psk, endpoint_host: c.host, endpoint_port: c.port, allowed_ips: [ '0.0.0.0/0' ], route_allowed_ips: '0', persistent_keepalive: '25' });
		this.set('network', 'route', 'wgclient_route', { interface: 'wgclient', target: '0.0.0.0/0', table: TABLE });
		this.set('network', 'rule', 'wgclient_rule', { mark: MARK, lookup: TABLE, priority: '1000' });
		this.set('firewall', 'zone', 'wgclient', { name: 'vpnout', network: [ 'wgclient' ], input: 'REJECT', output: 'ACCEPT', forward: 'REJECT', masq: '1', mtu_fix: '1' });
		this.set('firewall', 'forwarding', 'wgclient_lan', { src: 'lan', dest: 'vpnout' });
		uci.set('netguard', 'vpnclient', 'dns', c.dns.length ? c.dns : [ '1.1.1.1' ]);
		uci.set('netguard', 'vpnclient', 'enabled', '1');
		this.killswitch(rp.on(uci.get('netguard', 'vpnclient', 'killswitch') ?? '1'));
		return this.apply();
	},

	/* Without a way out through the VPN, this route swallows the traffic instead of letting it out in the open. */
	killswitch(on) {
		uci.set('netguard', 'vpnclient', 'killswitch', on ? '1' : '0');
		if (on) this.set('network', 'route', 'wgclient_block', { interface: 'loopback', type: 'blackhole', target: '0.0.0.0/0', metric: '9999', table: TABLE });
		else this.drop('network', 'wgclient_block');
	},

	saveClient() {
		const on = el('vc-on').checked, macs = Array.from(document.querySelectorAll('.vc-mac:checked'), x => x.value.toLowerCase());
		if (!rp.showErrors(this.errors, on && val('vc-scope') === 'some' && !macs.length ? [ '請至少選一個要走 VPN 的裝置。' ] : [])) return;
		this.set('network', 'interface', 'wgclient', { disabled: on ? '0' : '1', wanted: on ? '1' : '0' });
		uci.set('netguard', 'vpnclient', 'enabled', on ? '1' : '0');
		uci.set('netguard', 'vpnclient', 'scope', val('vc-scope'));
		macs.length ? uci.set('netguard', 'vpnclient', 'mac', macs) : uci.unset('netguard', 'vpnclient', 'mac');
		this.killswitch(el('vc-kill').checked);
		return this.apply();
	},

	forget() {
		return rp.confirm('刪除 VPN 設定', [ '所有裝置會改回直接上網。' ], '刪除', true).then(ok => {
			if (!ok) return;
			[ 'wgclient', 'wgclient_route', 'wgclient_rule', 'wgclient_block' ].forEach(n => this.drop('network', n));
			uci.sections('network', 'wireguard_wgclient').forEach(p => uci.remove('network', p['.name']));
			[ 'wgclient', 'wgclient_lan' ].forEach(n => this.drop('firewall', n));
			uci.set('netguard', 'vpnclient', 'enabled', '0');
			uci.set('netguard', 'vpnclient', 'scope', 'some');
			uci.unset('netguard', 'vpnclient', 'mac');
			uci.unset('netguard', 'vpnclient', 'dns');
			return this.apply();
		});
	},

	seen(iface, key) {
		const p = ((this.live[iface] || {}).peers || []).find(x => x.public_key === key), t = p && +p.latest_handshake;
		return t && Date.now() / 1000 - t < 180 ? [ 'good', '已連線' ] : t ? [ 'idle', `上次連線：${new Date(t * 1000).toLocaleString('zh-TW')}` ] : [ 'idle', '還沒有連線過' ];
	},

	render(data) {
		if (data[0].ap)
			return rp.page(rp.title('vpn', 'VPN'), data[5], rp.section('router', '請在主路由器設定', 'WireGuard 要由負責上網的主路由器處理，這台目前是 AP。只是想從外面連回家的話，可以改用 Tailscale，AP 也能使用。',
				h('div', { 'class': 'rp-actions rp-inline' }, h('a', { 'class': 'rp-btn rp-btn-go', 'href': L.url('admin/panel-vpn') }, '使用 Tailscale'),
					data[0].gateway ? h('a', { 'class': 'rp-btn', 'href': `http://${data[0].gateway}/cgi-bin/luci/admin/panel-vpn/wireguard` }, '開啟主路由器') : null)));
		this.status = data[0]; this.live = data[1]; data[2] = rp.atHome(data[2], this.status.lan);
		const w = this.status.wan || {}, s = uci.get('network', 'wgserver') || {}, on = !!s.proto && !rp.on(s.disabled);
		const ddns = uci.sections('ddns', 'service').find(x => rp.on(x.enabled) && x.lookup_host), peers = this.peers();
		const c = uci.get('network', 'wgclient'), con = !!c && !rp.on(c.disabled), cp = uci.sections('network', 'wireguard_wgclient')[0] || {};
		const scope = uci.get('netguard', 'vpnclient', 'scope') || 'some', picked = L.toArray(uci.get('netguard', 'vpnclient', 'mac')).map(x => x.toUpperCase());
		const macs = Array.from(new Set(picked.concat(Object.keys(data[2]).filter(m => rp.hostName(data[2], m).ip))));
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });

		const devices = rp.row('走 VPN 的裝置', h('div', { 'class': 'rp-checks' }, macs.map(m => { const x = rp.hostName(data[2], m); return h('label', { 'class': 'rp-check' },
			Object.assign(E('input', { 'type': 'checkbox', 'class': 'vc-mac', 'value': m }), { checked: picked.includes(m) }), h('span', {}, x.name || x.ip || m)); })));
		devices.hidden = scope === 'all';
		const state = c && con ? this.seen('wgclient', cp.public_key) : [ 'idle', '沒有啟用' ];
		const file = E('input', { 'type': 'file', 'id': 'vc-file', 'accept': '.conf,text/plain', 'change': ev => { const f = ev.target.files[0]; if (f && f.size < 20000) f.text().then(t => { el('vc-conf').value = t; }); } });

		return rp.page(rp.title('vpn', 'VPN'), data[5], this.errors,
			rp.section('internet', '從外面連回家', '在外面也能用家裡的網路、印表機和監視器，連公共 Wi-Fi 時也比較安全。', [
				w.private ? h('div', { 'class': 'rp-alert' }, h('p', {}, '這台沒有公開 IP，從外面可能連不進來。請向電信業者申請固定或浮動的公開 IP；前面如果還有路由器，要在那台把下面的 UDP 連接埠轉到這台。')) : null,
				h('div', { 'class': 'rp-form' },
					rp.row('VPN 伺服器', rp.toggle('vs-on', on, '啟用')),
					rp.row('家裡的位址', rp.input('vs-host', s.public_host || (ddns && ddns.lookup_host) || (w.private ? '' : w.address), { 'placeholder': 'myhome.example.com' }), [ '公開 IP 或網域名稱。IP 會變動的話，請先設定', h('a', { 'href': L.url('admin/services/ddns') }, '動態 DNS'), '。' ]),
					rp.row('連接埠（UDP）', rp.input('vs-port', s.listen_port || '51820', { 'inputmode': 'numeric' }))),
				h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-go', 'click': () => this.saveServer() }, '套用伺服器設定')),
				s.private_key ? [ h('h4', {}, '可以連回家的裝置'),
					peers.length ? h('ul', { 'class': 'rp-clients rp-rules' }, peers.map(p => { const x = this.seen('wgserver', p.public_key); return h('li', {}, h('strong', {}, p.description), h('span', {}, rp.state(x[0], x[1])),
						h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'aria-label': `顯示 ${p.description} 的 QR code`, 'click': () => this.show(p) }, 'QR code'),
						h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'aria-label': `移除 ${p.description}`, 'click': () => rp.confirm('移除裝置', [ `「${p.description}」將不能再連回家。` ], '移除', true).then(ok => { if (ok) { uci.remove('network', p['.name']); return this.apply(); } }) }, '移除')); }))
						: h('p', { 'class': 'rp-empty' }, '還沒有裝置。加入後會產生 QR code，用手機掃描就能連線。'),
					h('div', { 'class': 'rp-form' }, rp.row('新增裝置', h('div', {}, h('div', { 'class': 'rp-inline' }, rp.input('vs-name', '', { 'maxlength': 30, 'placeholder': '我的手機' }),
						rp.select('vs-scope', [ [ 'all', '所有流量都經過家裡' ], [ 'home', '只有連家裡設備時' ] ], 'all')), h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.addPeer() }, '加入裝置')))))
				] : null ]),
			rp.section('vpn', '家裡的裝置走 VPN 出去', '把 VPN 服務商（例如 Mullvad、Proton）提供的 WireGuard 設定檔匯入，指定的裝置就會自動經過 VPN。', c ? [
				h('p', {}, rp.state(state[0], state[1]), cp.endpoint_host ? h('span', { 'class': 'rp-hint' }, `　伺服器：${cp.endpoint_host}`) : null),
				h('div', { 'class': 'rp-form' },
					rp.row('使用 VPN', rp.toggle('vc-on', con, '啟用')),
					rp.row('範圍', rp.select('vc-scope', [ [ 'some', '只有選擇的裝置' ], [ 'all', '家裡所有裝置（不含客人 Wi-Fi）' ] ], scope, ev => { devices.hidden = ev.target.value === 'all'; })), devices,
					rp.row('VPN 斷線時', rp.toggle('vc-kill', rp.on(uci.get('netguard', 'vpnclient', 'killswitch') ?? '1'), '停止上網，不要改走一般網路'), '關閉後，VPN 沒有啟動時會改用原本的 IP 上網。VPN 伺服器沒有回應時，兩種設定都會斷網。')),
				h('div', { 'class': 'rp-actions rp-inline' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-go', 'click': () => this.saveClient() }, '套用 VPN 設定'),
					h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-danger', 'click': () => this.forget() }, '刪除 VPN 設定')),
				h('p', { 'class': 'rp-hint' }, '走 VPN 的裝置不使用 IPv6，廣告阻擋和內容過濾也以 VPN 的 DNS 為準（家長控制裡設了過濾的裝置除外）。')
			] : [
				h('div', { 'class': 'rp-form' }, rp.row('設定檔', h('div', {}, file, h('textarea', { 'id': 'vc-conf', 'rows': 9, 'spellcheck': 'false', 'aria-label': '設定檔內容', 'placeholder': '[Interface]\nPrivateKey = …\n\n[Peer]\nPublicKey = …\nEndpoint = …' })), '選擇 .conf 檔，或直接貼上內容。')),
				h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-go', 'click': () => this.importClient() }, '匯入'))
			]));
	}
});
