'use strict';
'require view';
'require rpc';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const interfaces = rpc.declare({ object: 'network.interface', method: 'dump', expect: { interface: [] } });
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });

/* Standard rules of OpenWrt: id, rule names, title, explanation */
const SWITCHES = [
	[ 'fw-ping', [ 'Allow-Ping' ], '回應外面的 Ping', '關閉後，外面的人測不到這台是否在線上。不影響上網。' ],
	[ 'fw-iptv', [ 'Allow-IGMP', 'Allow-MLD' ], '支援 IPTV', '看電信業者的網路電視（例如 MOD）時才需要。' ],
	[ 'fw-ipsec', [ 'Allow-IPSec-ESP', 'Allow-ISAKMP' ], '允許 IPsec VPN 連進來', '家裡有 IPsec VPN 伺服器時才需要。從家裡連出去的 VPN 不受影響。' ]
];
const NEEDED = [ 'Allow-DHCP-Renew', 'Allow-DHCPv6', 'Allow-ICMPv6-Input', 'Allow-ICMPv6-Forward' ];
const TIMES = [ [ 'always', '全天' ], [ 'daily', '每天的固定時段' ] ];
const PROTOS = [ [ 'tcp udp', 'TCP 和 UDP（不確定就選這個）' ], [ 'tcp', '只有 TCP' ], [ 'udp', '只有 UDP' ] ];
const BLOCK = 'easy_block_', FORWARD = 'easy_fwd_';

const expandProto = v => {
	const raw = (Array.isArray(v) ? v : String(v || 'tcp udp').split(/\s+/)).filter(x => x);
	const out = new Set();
	raw.forEach(p => { if (p === 'all' || p === 'any' || p === 'tcpudp') { out.add('tcp'); out.add('udp'); } else out.add(p); });
	return Array.from(out);
};
const clock = v => String(v || '').slice(0, 5);

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ L.resolveDefault(interfaces(), []), L.resolveDefault(callHints(), {}), uci.load([ 'firewall', 'network' ]), L.resolveDefault(uci.load('routermode'), null) ]);
	},

	rules(name) {
		return uci.sections('firewall', 'rule').filter(r => r.name === name);
	},

	mine(type, prefix) {
		return uci.sections('firewall', type).filter(s => s['.name'].startsWith(prefix));
	},

	/* Highest number plus one, so a name is never used twice in one go. */
	add(type, prefix, options) {
		const last = Math.max(0, ...this.mine(type, prefix).map(s => +s['.name'].slice(prefix.length) || 0));
		const name = uci.add('firewall', type, prefix + (last + 1));
		Object.keys(options).forEach(o => { if (options[o] != null) uci.set('firewall', name, o, options[o]); });
	},

	deviceLabel(mac) {
		const host = rp.hostName(this.hints, mac);
		return host.name || host.ip || mac;
	},

	draw() {
		const item = (title, note, name) => h('li', {}, h('strong', {}, title), h('span', {}, note),
			h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'aria-label': `移除 ${title}`, 'click': () => { uci.remove('firewall', name); this.dirty = true; this.draw(); } }, '移除'));
		const blocked = this.mine('rule', BLOCK), open = this.mine('redirect', FORWARD);
		this.blocked.replaceChildren(blocked.length ? h('ul', { 'class': 'rp-clients rp-rules' }, blocked.map(r => item(this.deviceLabel(rp.first(r.src_mac)),
			r.start_time ? `每天 ${clock(r.start_time)} 到 ${clock(r.stop_time)} 不能上網` : '全天不能上網', r['.name'])))
			: h('p', { 'class': 'rp-empty' }, '目前沒有限制任何裝置。'));
		this.open.replaceChildren(open.length ? h('ul', { 'class': 'rp-clients rp-rules' }, open.map(r => item(r.name,
			`外面的 ${r.src_dport} 轉到 ${r.dest_ip} 的 ${r.dest_port || r.src_dport}`, r['.name'])))
			: h('p', { 'class': 'rp-empty' }, '目前沒有開放任何服務。'));
		if (this.pending)
			this.pending.hidden = !this.dirty;
	},

	addBlock() {
		const mac = val('fw-mac'), daily = val('fw-when') === 'daily', from = val('fw-from'), to = val('fw-to'), e = [];
		const validTime = t => { const m = /^(\d\d):(\d\d)$/.exec(t); return !!m && +m[1] <= 23 && +m[2] <= 59; };
		if (!mac) e.push('請先選擇裝置。');
		else if (this.mine('rule', BLOCK).some(r => String(rp.first(r.src_mac) || '').toLowerCase() === mac.toLowerCase())) e.push('這個裝置已經在清單裡，請先移除再重新加入。');
		if (daily && (!validTime(from) || !validTime(to) || from === to)) e.push('請填寫正確的開始和結束時間（00:00–23:59），兩個時間不能相同。');
		if (!rp.showErrors(this.errors, e)) return;
		this.add('rule', BLOCK, { name: `禁止上網 ${this.deviceLabel(mac)}`, src: 'lan', dest: 'wan', src_mac: [ mac ], proto: [ 'all' ], target: 'REJECT',
			start_time: daily ? `${from}:00` : null, stop_time: daily ? `${to}:00` : null });
		this.dirty = true;
		this.draw();
	},

	addForward() {
		const name = val('fw-name').trim(), ip = val('fw-ip').trim(), port = val('fw-port').trim().replace(':', '-'), e = [];
		const m = /^(\d{1,5})(?:-(\d{1,5}))?$/.exec(port), lo = m ? +m[1] : 0, hi = m ? +(m[2] || m[1]) : 0;
		const wantedProto = expandProto(val('fw-proto'));
		if (!name) e.push('請取一個名稱，例如「監視器」。');
		if (!/^(\d{1,3}\.){3}\d{1,3}$/.test(ip) || ip.split('.').some(n => +n > 255)) e.push('請選擇裝置，或填寫正確的 IP 位址。');
		if (!(lo >= 1 && hi <= 65535 && lo <= hi)) e.push('連接埠請填 1 到 65535 的數字，或像 8000-8010 的範圍。');
		else if (uci.sections('firewall', 'redirect').some(r => {
			if (!rp.on(r.enabled ?? '1') || r.src !== 'wan' || r.target === 'SNAT') return false;
			const o = /^(\d+)(?:[-:](\d+))?$/.exec(String(r.src_dport || '').trim());
			return o && !(+o[1] > hi || +(o[2] || o[1]) < lo) && expandProto(r.proto).some(p => wantedProto.includes(p));
		})) e.push('這個連接埠已經開放給別的裝置。');
		if (!rp.showErrors(this.errors, e)) return;
		this.add('redirect', FORWARD, { name: name, target: 'DNAT', src: 'wan', dest: 'lan', proto: val('fw-proto').split(' '), src_dport: port, dest_ip: ip, dest_port: port });
		[ 'fw-name', 'fw-port' ].forEach(id => { document.getElementById(id).value = ''; });
		this.dirty = true;
		this.draw();
	},

	apply() {
		SWITCHES.forEach(s => {
			const box = document.getElementById(s[0]);
			if (box) s[1].forEach(n => this.rules(n).forEach(r => {
				if (rp.on(r.enabled ?? '1') !== box.checked) uci.set('firewall', r['.name'], 'enabled', box.checked ? '1' : '0');
			}));
		});
		return uci.save().then(() => uci.changes()).then(c => {
			if (!Object.keys(c || {}).length)
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return ui.changes.apply(true);
		});
	},

	render(data) {
		const up = data[0].find(i => i.up && (i.route || []).some(r => r.target === '0.0.0.0' && r.mask === 0));
		const rmMode = uci.get('routermode', 'main', 'mode');
		const ap = rmMode ? rmMode !== 'router' : (up ? up.interface === 'lan' : !uci.get('network', 'wan', 'proto'));
		const gateway = ap && up ? up.route.find(r => r.target === '0.0.0.0').nexthop : null;
		this.hints = data[1];
		this.dirty = false;
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.pending = h('div', { 'class': 'rp-alert', 'role': 'status', 'hidden': '' }, h('p', {}, '清單已修改，請按下方「套用本頁面設定」才會生效。'));
		this.blocked = h('div', { 'aria-live': 'polite' });
		this.open = h('div', { 'aria-live': 'polite' });

		const hosts = Object.keys(this.hints).map(mac => Object.assign({ mac: mac }, rp.hostName(this.hints, mac))).filter(x => x.ip && x.ip !== gateway)
			.sort((a, b) => a.ip.localeCompare(b.ip, 'en', { numeric: true }));
		const label = x => x.name ? `${x.name}（${x.ip}）` : x.ip;
		const broken = NEEDED.filter(n => this.rules(n).some(r => !rp.on(r.enabled ?? '1')));
		const wan = uci.sections('firewall', 'zone').find(z => z.name === 'wan') || {};
		const safe = [ 'REJECT', 'DROP' ].includes(wan.input) && [ 'REJECT', 'DROP' ].includes(wan.forward);
		const times = h('div', { 'class': 'rp-inline', 'hidden': '' }, rp.input('fw-from', '22:00', { 'type': 'time', 'aria-label': '開始' }), '到',
			rp.input('fw-to', '07:00', { 'type': 'time', 'aria-label': '結束' }));

		const form = h('div', { 'hidden': ap ? '' : null },
			rp.section('lan', '禁止裝置上網', '例如晚上不讓小孩的平板上網。它仍然能使用家裡的印表機和其他設備。', this.blocked, h('div', { 'class': 'rp-form' },
				rp.row('裝置', rp.select('fw-mac', [ [ '', '請選擇' ] ].concat(hosts.map(x => [ x.mac, label(x) ])), ''), '手機若開了「私人 Wi-Fi 位址」，換了位址就要重新選。'),
				rp.row('時間', h('div', {}, rp.select('fw-when', TIMES, 'always', ev => { times.hidden = ev.target.value !== 'daily'; }), times))),
				h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.addBlock() }, '加入清單'))),
			rp.section('forward', '讓外面連進家裡的設備', '例如監視器或遊戲主機。只開放真的需要的，並替那台設備設好密碼。', this.open, h('div', { 'class': 'rp-form' },
				rp.row('名稱', rp.input('fw-name', '', { 'maxlength': 40, 'placeholder': '監視器' })),
				rp.row('裝置', h('div', {}, rp.input('fw-ip', '', { 'list': 'fw-hosts', 'placeholder': '192.168.1.20' }),
					h('datalist', { 'id': 'fw-hosts' }, hosts.map(x => h('option', { 'value': x.ip }, label(x))))), '點一下可以從清單選。'),
				rp.row('連接埠', rp.input('fw-port', '', { 'placeholder': '8080', 'inputmode': 'text' }), '看那台設備的說明書，也可以填範圍，例如 8000-8010。'),
				rp.row('種類', rp.select('fw-proto', PROTOS, 'tcp udp'))),
				h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.addForward() }, '加入清單'))),
			rp.section('internet', '其他選項', null, h('div', { 'class': 'rp-form' }, SWITCHES.filter(s => s[1].some(n => this.rules(n).length)).map(s =>
				rp.row(s[2], rp.toggle(s[0], s[1].every(n => this.rules(n).every(r => rp.on(r.enabled ?? '1'))), '開啟'), s[3])))),
			this.pending,
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));

		const page = rp.page(rp.title('firewall', '防火牆'), this.errors,
			rp.section('status', '目前狀態', null, ap ? [
				h('p', {}, rp.state('idle', '這台是 AP，防火牆由主路由器負責。')),
				h('p', { 'class': 'rp-note' }, '家裡裝置的上網流量不會經過這台的防火牆，在這裡設定不會有效果。要禁止裝置上網或開放連接埠，請到主路由器設定。'),
				h('div', { 'class': 'rp-actions rp-inline' },
					gateway ? h('a', { 'class': 'rp-btn rp-btn-main', 'href': `http://${gateway}/`, 'target': '_blank', 'rel': 'noreferrer' }, '開啟主路由器管理頁') : null,
					h('button', { 'type': 'button', 'class': 'rp-btn', 'aria-expanded': 'false', 'click': ev => {
						form.hidden = !form.hidden;
						ev.currentTarget.setAttribute('aria-expanded', form.hidden ? 'false' : 'true');
						ev.currentTarget.textContent = form.hidden ? '仍要在這台設定' : '收起設定';
					} }, '仍要在這台設定')),
				h('p', { 'class': 'rp-hint' }, '在這台設定的內容，要等它改當路由器時才會生效。')
			] : [
				h('p', {}, safe ? rp.state('good', '保護中。外面的人無法主動連進家裡。') : rp.state('fail', '外面的連線沒有被擋下。請到「一般設定」把 wan 的傳入和轉送改成「拒絕」。')),
				broken.length ? h('p', {}, rp.state('wait', `有 ${broken.length} 條必要的規則被關閉，可能會斷線。請到「流量規則」重新啟用：${broken.join('、')}`)) : null
			]),
			form, h('p', { 'class': 'rp-hint' }, '需要更細的規則時，請用上方的其他分頁。'));
		this.draw();
		return page;
	}
});
