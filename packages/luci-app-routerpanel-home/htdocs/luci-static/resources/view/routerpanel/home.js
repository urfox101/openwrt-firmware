'use strict';
'require view';
'require poll';
'require rpc';
'require uci';
'require routerpanel.common as rp';
'require routerpanel.glyphs as glyphs';
'require routerpanel.connections as connections';

const h = rp.h, g = (n, c) => glyphs.get(n, c), svg = (...a) => glyphs.svg(...a);
const { bits, bytes, choice } = connections;
const callHome = rpc.declare({ object: 'panel.stats', method: 'home' });
const callTraffic = rpc.declare({ object: 'panel.stats', method: 'traffic', params: [ 'range' ] });
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });
const callBoard = rpc.declare({ object: 'system', method: 'board' });
const callReboot = rpc.declare({ object: 'system', method: 'reboot' });
const callSetNat = rpc.declare({ object: 'panel.stats', method: 'set_nat', params: [ 'mode' ] });
const NAT = { cone: [ '全錐形', '遊戲和 P2P 較容易連線' ], restricted: [ '連接埠限制型', '一般用途，預設值' ], symmetric: [ '對稱型', '較嚴格，遊戲和 P2P 可能不順' ] };
const RANGES = { '15m': 900, '24h': 86400, '7d': 604800 };
const SHOWN = 8;
const STUN = [ 'stun:stun.cloudflare.com:3478', 'stun:stun.l.google.com:19302' ];

const pad = n => String(n).padStart(2, '0');
const isPrivate = ip => /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\.)/.test(ip || '');

/* An IPv6 address turned into a name says nothing. */
const named = n => n && !/^[0-9a-f]*(-[0-9a-f]*){3,}(\.|$)/i.test(n) ? n.replace(/\.lan$/, '') : null;

/* Guessed from the name only, it just makes the list easier to read. */
function glyphFor(name) {
	const n = (name || '').toLowerCase();
	return [ [ /iphone|android|phone|redmi|poco|oppo|vivo|galaxy|pixel|^sm-|^lg-|^m\d{4}|realme|huawei/, 'phone' ], [ /ipad|tablet|-tab/, 'tablet' ],
		[ /macbook|laptop|notebook|book/, 'laptop' ], [ /tv|chromecast|roku|shield/, 'tv' ], [ /cam|c\d{3}[_-]|tapo|ipc|dvr|nvr/, 'camera' ],
		[ /epson|canon|brother|printer|^hp/, 'printer' ], [ /nas|dva|^ds\d|server|proxmox/, 'server' ], [ /^ap\d|router|switch|tplink|rtlplay|openwrt|mesh/, 'router' ],
		[ /wlan|esp|shelly|tuya|plug|iot/, 'chip' ] ].find(([ re ]) => re.test(n))?.[1] || 'screen';
}

function niceTop(v) {
	const unit = Math.pow(10, Math.floor(Math.log10(Math.max(v, 1e5))));
	return [ 1, 2, 4, 5, 8, 10 ].map(x => x * unit).find(x => x >= v);
}

function card(cls, glyph, title, extra, ...content) {
	return h('section', { 'class': `hm-card ${cls}` }, h('div', { 'class': 'hm-head' }, h('h3', {}, g(glyph), title), extra), content);
}

const meter = (percent, tone) => h('div', { 'class': `hm-bar${tone ? ` is-${tone}` : ''}` }, h('i', { 'style': `width:${Math.min(Math.max(percent, 1), 100)}%` }));

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,
	range: '15m', period: 'today', online: true, all: false,

	load() {
		return Promise.all([ callHome(), callTraffic(this.range), L.resolveDefault(callHints(), {}), callBoard(), L.resolveDefault(uci.load('turboacc'), null) ]);
	},

	portName(n) {
		if (n === 'eth1') {
			if (this.boardName === 'nokia,ea0326gmp' || this.boardName === 'asus,tuf-ax6000') return 'WAN 孔';
			if (this.boardName === 'jdcloud,re-cp-03') return '2.5G 孔';
		}
		return /^lan\d+$/.test(n) ? 'LAN ' + n.slice(3) : n;
	},

	title(d) {
		return named(d.name) || named(this.hints[d.mac.toUpperCase()]?.name) || d.ip || d.mac;
	},

	refresh() {
		if (document.hidden)
			return Promise.resolve();
		const calls = [ callHome() ];
		/* The long ranges change every five minutes only. */
		if (this.range === '15m' || Date.now() - this.trafficAt > 60000)
			calls.push(callTraffic(this.range));
		return Promise.all(calls).then(([ s, t ]) => {
			this.s = s;
			if (t)
				this.setTraffic(t);
			this.draw();
		});
	},

	setTraffic(t) {
		this.traffic = t;
		this.trafficAt = Date.now();
	},

	/* ---- the top ---- */

	drawTop() {
		const s = this.s, count = s.devices.filter(d => d.online).length, nodes = s.mesh?.nodes || [];
		const [ tone, text ] = !s.up ? [ 'fail', '沒有連上網路' ] : s.online === false ? [ 'wait', '連不到外網' ] : [ 'good', '網路正常' ];
		this.banner.className = `hm-banner is-${tone}`;
		this.banner.replaceChildren(this.bears[tone === 'good' ? 0 : 1], h('strong', {}, text), h('span', {}, g('screen'), `${count} 台裝置在線`), h('span', {}, g('clock'), `已運作 ${rp.duration(s.uptime)}`),
			...(nodes.length > 1 ? [ h('span', {}, g('mesh'), `Mesh ${nodes.filter(n => n.online).length} / ${nodes.length} 台在線`) ] : []));
		const speed = (tone, glyph, label, v) => {
			const [ n, unit ] = bits(v).split(' ');
			return h('section', { 'class': `hm-card hm-number is-${tone}` }, h('h3', {}, g(glyph), label), h('p', {}, h('strong', {}, n), ` ${unit}`),
				h('small', {}, s.routed ? '目前的外網速率' : s.dev ? `目前通過 ${this.portName(s.dev)} 的速率` : '找不到往主路由器的網路孔'));
		};
		const used = s.flows.count / (s.flows.max || 1) * 100;
		this.numbers.replaceChildren(speed('down', 'down', '下載速率', s.rates[0]), speed('up', 'up', '上傳速率', s.rates[1]));
		if (s.routed) {
			this.flowCount.replaceChildren(h('strong', {}, s.flows.count.toLocaleString()), ` / ${s.flows.max.toLocaleString()}`);
			this.flowBar.replaceChildren(meter(used), h('small', {}, `${used.toFixed(1)}%`));
			this.numbers.append(this.flowCard, this.natCard);
			if (!this.natTest)
				this.showNat();
		} else {
			const wifi = s.wifi.reduce((n, w) => n + w.clients, 0), gw = s.wan.gateway;
			this.numbers.append(
				h('section', { 'class': 'hm-card hm-number' }, h('h3', {}, g('wifi'), 'Wi-Fi 裝置'), h('p', {}, h('strong', {}, wifi), ' 台'), h('small', {}, '連在這台基地台上')),
				h('section', { 'class': 'hm-card hm-number' }, h('h3', {}, g('router'), '主路由器'), h('p', { 'class': 'hm-address' }, h('strong', {}, gw || '找不到')),
					gw ? h('a', { 'href': `http://${gw}/`, 'target': '_blank', 'rel': 'noreferrer' }, '開啟主路由器管理頁') : null));
		}
	},

	drawNat([ tone, text ], note) {
		this.natState.replaceChildren(h('span', { 'class': `hm-badge is-${tone}` }, text));
		this.natNote.textContent = note;
	},

	showNat() {
		const s = this.s, mode = s.nat_active || 'restricted';
		if (this.natBusy)
			return;
		if (this.natShown !== s.nat) {
			this.natShown = s.nat;
			this.natBox.replaceChildren(choice('NAT 類型', [ [ 'cone', '全錐形' ], [ 'restricted', '限制型' ], [ 'symmetric', '對稱型' ] ], s.nat, v => this.setNat(v)));
		}
		if (s.nat !== mode)
			return this.drawNat([ 'wait', NAT[mode][0] ], `已選${NAT[s.nat][0]}，還沒有生效`);
		this.drawNat([ mode === 'symmetric' ? 'wait' : mode === 'cone' ? 'good' : 'idle', NAT[mode][0] ], NAT[mode][1]);
	},

	setNat(mode) {
		if (this.natBusy || mode === this.s.nat)
			return Promise.resolve();
		this.natBusy = true;
		const ask = mode === 'cone' ? rp.confirm('改成全錐形', [ '裝置用 UDP 連網時，網際網路上的任何位址都能連到它正在使用的連接埠。遊戲和 P2P 較容易連線，但防護較少。' ], '改成全錐形') : Promise.resolve(true);
		return ask.then(ok => {
			if (!ok)
				return null;
			this.drawNat([ 'wait', '套用中' ], '');
			return callSetNat(mode).then(r => {
				if (r?.nat) {
					this.s.nat = r.nat;
					this.s.nat_active = r.nat_active;
				}
				return r?.error || !r?.nat ? '設定失敗，請再試一次' : null;
			}, () => '設定失敗，請再試一次');
		}).then(error => {
			/* Also puts the buttons back after a no. */
			this.natBusy = this.natTest = false;
			this.natShown = null;
			this.showNat();
			if (error)
				this.drawNat([ 'fail', NAT[this.s.nat_active || 'restricted'][0] ], error);
		});
	},

	/* Two servers see the same outside port: the mapping does not depend on the other end. */
	testNat() {
		const wan = this.s.wan.address, seen = new Map();
		this.natTest = true;
		this.natButton.disabled = true;
		this.drawNat([ 'wait', '測試中' ], '從這台電腦向兩台 STUN 伺服器詢問');
		let pc, failed = 0;
		const done = () => {
			if (!pc)
				return;
			pc.close(); pc = null;
			this.natButton.disabled = false;
			const outside = [ ...seen.values() ], ports = new Set(outside.map(c => c.port));
			if (!outside.length)
				return this.drawNat([ 'fail', '測不出來' ], 'STUN 被擋下，或瀏覽器不支援');
			if (wan && !outside.some(c => c.address === wan))
				return this.drawNat([ 'wait', '外面還有一層 NAT' ], '對外 IP 和這台的 WAN 位址不同，也可能是 VPN');
			if (ports.size > 1)
				return this.drawNat([ this.s.nat_active === 'symmetric' ? 'wait' : 'fail', '對稱型' ], '已測試，遊戲和 P2P 可能不順');
			if (failed)
				return this.drawNat([ 'wait', '測不完整' ], '只有一台 STUN 伺服器回應');
			this.drawNat([ 'good', this.s.nat_active === 'cone' ? '全錐形' : '連接埠限制型' ], '已測試，適合遊戲和視訊通話');
		};
		try {
			pc = new RTCPeerConnection({ iceServers: STUN.map(u => ({ urls: u })) });
			pc.onicecandidate = ev => {
				if (!ev.candidate)
					return done();
				const c = ev.candidate;
				if (c.type === 'srflx' && !(c.address || '').includes(':'))
					seen.set(`${c.address}:${c.port}`, c);
			};
			pc.onicecandidateerror = ev => { if (ev.errorCode === 701 && !/\[/.test(ev.address || '')) failed++; };
			pc.createDataChannel('nat');
			pc.createOffer().then(o => pc.setLocalDescription(o)).catch(done);
			setTimeout(done, 8000);
		} catch (e) {
			pc = pc || { close() {} };
			done();
		}
	},

	/* ---- traffic ---- */

	drawTraffic() {
		const W = this.chart.clientWidth || 760, H = 300, L0 = 74, R = 10, T = 12, B = 30, span = RANGES[this.range], now = this.traffic.time;
		const points = this.traffic.points.filter(p => p[0] > now - span && p[0] <= now);
		const top = niceTop(Math.max(...points.map(p => Math.max(p[1], p[2])), 1e6) * 1.05);
		const x = t => L0 + (t - now + span) / span * (W - L0 - R), y = v => T + (1 - v / top) * (H - T - B);
		const clock = t => { const d = new Date(t * 1000); return this.range === '7d' ? `${d.getMonth() + 1}/${d.getDate()}` : `${pad(d.getHours())}:${pad(d.getMinutes())}`; };
		/* A pause, for example while the router was off, is a gap and not a line. */
		const gap = { '15m': 60, '24h': 900, '7d': 10800 }[this.range], runs = [];
		points.forEach((p, i) => { if (!i || p[0] - points[i - 1][0] > gap) runs.push([]); runs[runs.length - 1].push(p); });
		const line = (r, k) => r.map((p, i) => `${i ? 'L' : 'M'}${x(p[0]).toFixed(1)} ${y(p[k]).toFixed(1)}`).join('');
		const area = (r, k) => `${line(r, k)}L${x(r[r.length - 1][0]).toFixed(1)} ${y(0)}L${x(r[0][0]).toFixed(1)} ${y(0)}Z`;
		const ticks = W < 520 ? 3 : 5;
		const cursor = svg('g', { 'class': 'hm-cursor', visibility: 'hidden' }, svg('line', { y1: T, y2: H - B }), svg('circle', { r: 4, 'class': 'is-down' }), svg('circle', { r: 4, 'class': 'is-up' }));
		const tip = h('div', { 'class': 'hm-tip', 'hidden': '' });
		const move = ev => {
			if (!points.length)
				return;
			const px = (ev.clientX - picture.getBoundingClientRect().left) * W / picture.getBoundingClientRect().width;
			const p = points.reduce((a, b) => Math.abs(x(b[0]) - px) < Math.abs(x(a[0]) - px) ? b : a), cx = x(p[0]);
			cursor.setAttribute('visibility', 'visible');
			cursor.children[0].setAttribute('x1', cx); cursor.children[0].setAttribute('x2', cx);
			[ 1, 2 ].forEach(k => { cursor.children[k].setAttribute('cx', cx); cursor.children[k].setAttribute('cy', y(p[k])); });
			const d = new Date(p[0] * 1000);
			tip.replaceChildren(h('b', {}, `${this.range === '15m' ? '' : `${d.getMonth() + 1}/${d.getDate()} `}${pad(d.getHours())}:${pad(d.getMinutes())}${this.range === '15m' ? `:${pad(d.getSeconds())}` : ''}`),
				h('span', { 'class': 'hm-down' }, `下載 ${bits(p[1])}`), h('span', { 'class': 'hm-up' }, `上傳 ${bits(p[2])}`));
			tip.hidden = false;
			tip.style.left = `${Math.min(Math.max(cx, 80), W - 80)}px`;
			this.pointer = ev;
		};
		const picture = svg('svg', { viewBox: `0 0 ${W} ${H}`, height: H, role: 'img', 'aria-label': `流量圖，最高下載 ${bits(Math.max(...points.map(p => p[1]), 0))}，最高上傳 ${bits(Math.max(...points.map(p => p[2]), 0))}`,
			pointermove: move, pointerleave: () => { cursor.setAttribute('visibility', 'hidden'); tip.hidden = true; this.pointer = null; } },
			svg('defs', {}, [ 'down', 'up' ].map(n => svg('linearGradient', { id: `hm-fill-${n}`, x1: 0, y1: 0, x2: 0, y2: 1 }, svg('stop', { offset: 0, 'class': `is-${n}`, 'stop-opacity': .28 }), svg('stop', { offset: 1, 'class': `is-${n}`, 'stop-opacity': 0 })))),
			[ 0, .25, .5, .75, 1 ].map(f => [ svg('line', { 'class': f ? 'hm-grid' : 'hm-axis', x1: L0, x2: W - R, y1: y(top * f), y2: y(top * f) }), svg('text', { x: L0 - 10, y: y(top * f) + 4, 'text-anchor': 'end' }, f ? bits(top * f).replace('.0 ', ' ') : '0') ]),
			Array.from({ length: ticks + 1 }, (_, i) => svg('text', { x: x(now - span + span * i / ticks), y: H - 8, 'text-anchor': i === ticks ? 'end' : i ? 'middle' : 'start' }, clock(now - span + span * i / ticks))),
			runs.map(r => [ 1, 2 ].map(k => [ svg('path', { d: area(r, k), fill: `url(#hm-fill-${k === 1 ? 'down' : 'up'})` }), svg('path', { d: line(r, k), 'class': `hm-line is-${k === 1 ? 'down' : 'up'}` }) ])),
			cursor);
		this.chart.replaceChildren(picture, tip, points.length < 2 ? h('p', { 'class': 'hm-empty' }, '剛開始記錄，稍後就會有圖。') : '');
		if (this.pointer)
			move(this.pointer);
	},

	/* ---- devices ---- */

	spark(list, tone) {
		const top = Math.max(...list, 1), v = list.length > 1 ? list : [ 0, 0 ];
		return svg('svg', { 'class': `hm-spark is-${tone}`, viewBox: '0 0 72 20', width: 50, height: 20, preserveAspectRatio: 'none', 'aria-hidden': 'true' },
			svg('path', { d: v.map((x, i) => `${i ? 'L' : 'M'}${(1 + i * 70 / (v.length - 1)).toFixed(1)} ${(18 - x / top * 16).toFixed(1)}`).join('') }));
	},

	drawDevices() {
		const s = this.s, sum = u => u ? u[0] + u[1] : 0, usage = s.routed && s.accounting !== 'none';
		const groups = [ true, false ].map(on => s.devices.filter(d => d.online === on));
		this.onlineBox.querySelectorAll('button').forEach((b, i) => { b.lastChild.textContent = `${i ? '離線' : '在線'} ${groups[i].length}`; });
		this.periodBox.hidden = !usage;
		const list = groups[this.online ? 0 : 1].sort((a, b) => sum(b[this.period]) - sum(a[this.period]) || (b.signal || -200) - (a.signal || -200) || this.title(a).localeCompare(this.title(b)));
		const via = d => d.band ? [ g('wifi'), h('span', {}, rp.bandName(d.band), d.node ? h('small', {}, d.node) : null) ] : d.port ? [ g('tree'), h('span', {}, '有線', h('small', {}, this.portName(d.port))) ] : '—';
		const speed = (d, k, tone) => h('td', { 'class': `hm-speed hm-${tone}` }, this.spark(d[k], tone), bits(d[k][d[k].length - 1] || 0));
		const ago = t => t ? `${rp.duration(Math.max(s.time - t, 60))}前` : '未知';
		this.table.replaceChildren(h('thead', {}, h('tr', {}, [ '裝置', '連接方式', ...(this.online ? usage ? [ '下載', '上傳' ] : [ '訊號' ] : [ '最後出現' ]), ...(usage ? [ this.period === 'today' ? '今日流量' : '本月流量' ] : []) ].map(t => h('th', {}, t)))),
			h('tbody', {}, (this.all ? list : list.slice(0, SHOWN)).map(d => h('tr', {},
				h('td', {}, h('div', { 'class': 'hm-device' }, h('i', {}, g(d.unit ? 'router' : glyphFor(this.title(d)))), h('div', {}, h('b', {}, this.title(d)), h('small', {}, d.ip && d.ip !== this.title(d) ? d.ip : d.mac !== this.title(d) ? d.mac : '沒有名稱')))),
				h('td', {}, h('div', { 'class': 'hm-via' }, via(d))),
				this.online ? usage ? [ speed(d, 'down', 'down'), speed(d, 'up', 'up') ] : h('td', {}, d.signal != null ? rp.signal(d.signal) : '—') : h('td', {}, ago(d.seen)),
				usage ? h('td', { 'title': `下載 ${bytes(d[this.period]?.[0] || 0)}，上傳 ${bytes(d[this.period]?.[1] || 0)}` }, h('b', {}, bytes(sum(d[this.period])))) : null))));
		this.moreButton.hidden = list.length <= SHOWN;
		this.moreButton.textContent = this.all ? '收合' : `顯示全部 ${list.length} 台`;
		this.deviceNote.replaceChildren(...(!list.length ? [ this.online ? '目前沒有裝置在線。' : '沒有離線的裝置。' ] : !usage ? [] : s.accounting === 'part'
			? [ '硬體加速中的流量沒有算進來，數字會偏低。', h('button', { 'type': 'button', 'class': 'hm-link', 'click': ev => this.countAll(ev.currentTarget) }, '改成完整統計') ]
			: [ '流量是估計值，含封包標頭。只算外網，不算家裡裝置互傳。' ]));
	},

	/* TurboACC copies the counters of the hardware when this is on. */
	countAll(button) {
		return rp.confirm('改成完整統計', [ '會請硬體加速回報每條連線的流量，網速不受影響。', '套用時網路加速會重新載入，連線不會中斷。' ], '套用').then(ok => {
			if (!ok)
				return;
			button.disabled = true;
			uci.set('turboacc', 'config', 'fastpath_mh_update_nfct', '1');
			return uci.save().then(() => uci.apply()).then(() => this.refresh());
		});
	},

	/* ---- the right side ---- */

	drawSide() {
		const s = this.s, w = s.wan, chips = l => h('span', { 'class': 'hm-chips' }, l.map(x => h('span', {}, x)));
		const kind = { pppoe: 'PPPoE 撥號', dhcp: '自動取得 IP', static: '固定 IP' }[w.proto] || w.proto;
		const row = (k, v, cls) => v == null || v === '' || Array.isArray(v) && !v.length ? null : [ h('dt', {}, k), h('dd', { 'class': cls || '' }, v) ];
		this.netBadge.replaceChildren(s.up ? h('span', { 'class': 'hm-badge is-good' }, s.routed ? kind : '基地台模式') : h('span', { 'class': 'hm-badge is-fail' }, '未連線'));
		const lag = s.ping == null ? s.online === false ? h('span', { 'class': 'hm-badge is-fail' }, '沒有回應') : '測試中' : h('span', { 'class': `hm-badge is-${s.ping < 50 ? 'good' : 'wait'}` }, `${s.ping < 10 ? s.ping.toFixed(1) : Math.round(s.ping)} ms`);
		this.net.replaceChildren(...[ s.routed ? row('外網 IPv4', [ w.address || '沒有取得', isPrivate(w.address) ? h('small', {}, '內部位址，上層還有路由器') : null ]) : row('這台的位址', s.lan),
			row('閘道', w.gateway), row('外網延遲', lag), row('DNS', w.dns.length ? chips(w.dns) : null),
			row('IPv6', w.ipv6.length || w.prefixes.length ? [ ...w.ipv6, ...w.prefixes.map(p => h('small', {}, `配發網段 ${p}`)) ] : s.routed ? '沒有取得' : null, 'hm-ip'),
			s.routed ? row('已連線', w.uptime ? rp.duration(w.uptime) : null) : null ].flat(2).filter(x => x));

		const m = s.memory || {}, free = m.available ?? m.free ?? 0, mem = m.total ? (m.total - free) / m.total * 100 : 0, disk = s.disk ? (s.disk.total - s.disk.free) / s.disk.total * 100 : null;
		const gauge = (k, v, note) => [ h('dt', {}, k), h('dd', {}, h('b', {}, `${Math.round(v)}%`), meter(v, v > 90 ? 'fail' : v > 75 ? 'wait' : ''), h('small', {}, note)) ];
		const heat = { cpu_thermal: 'CPU' };
		this.health.replaceChildren(...[ h('dl', { 'class': 'hm-gauges' }, gauge('CPU', s.cpu.load || 0, `${s.cpu.cores} 核心`), gauge('記憶體', mem, `可用 ${bytes(free)}`),
			disk == null ? null : gauge('儲存空間', disk, `剩餘 ${bytes(s.disk.free)}`)),
			s.temperatures.length ? h('div', { 'class': 'hm-heat' }, s.temperatures.map(t => h('div', {}, h('span', {}, heat[t.name] || (/^mdio/.test(t.name) ? '網路晶片' : t.name)), h('b', {}, `${t.value.toFixed(1)}°C`), meter(t.value, t.value >= 95 ? 'fail' : t.value >= 80 ? 'wait' : 'good')))) : null,
			s.routed ? h('div', { 'class': 'hm-flags' }, [ [ '流量加速', { hardware: '硬體加速', software: '軟體加速' }[s.offload] ], [ '壅塞控制', (s.congestion || '').toUpperCase() ], [ 'NAT 類型', NAT[s.nat_active || 'restricted'][0] ] ]
				.map(([ k, v ]) => h('div', { 'class': v ? 'is-good' : 'is-idle' }, h('span', {}, k), h('b', {}, v || '未開啟')))) : null ].filter(x => x));

		const generation = m => /^EHT/.test(m) ? 'Wi-Fi 7' : /^HE/.test(m) ? 'Wi-Fi 6' : /^VHT/.test(m) ? 'Wi-Fi 5' : 'Wi-Fi 4';
		const lock = e => ({ psk2: 'WPA2', sae: 'WPA3', 'sae-mixed': 'WPA2/3', none: '未加密', owe: 'OWE' })[(e || 'none').split('+')[0]] || e.toUpperCase();
		this.wifi.replaceChildren(...(s.wifi.length ? s.wifi.slice().sort((a, b) => a.band < b.band ? 1 : a.band > b.band ? -1 : 0).map(w => h('li', {},
			h('span', { 'class': `hm-badge ${w.band === '2g' ? 'is-good' : 'is-up'}` }, w.band === '2g' ? '2.4G' : '5G'),
			h('div', {}, h('strong', {}, w.ssid || '沒有名稱', h('em', {}, lock(w.encryption))), h('small', {}, [ w.channel ? `頻道 ${w.channel}` : '啟動中', generation(w.htmode || ''), /(\d+)$/.test(w.htmode || '') ? `${/(\d+)$/.exec(w.htmode)[1]} MHz` : null ].filter(x => x).join(' · '))),
			h('span', {}, `${w.clients} 台`))) : [ h('li', { 'class': 'hm-empty' }, 'Wi-Fi 已關閉。') ]));
	},

	drawPorts() {
		/* The RE-CP-03 as on the back of its case, where the 2.5G jack is left of LAN 1. Elsewhere the WAN comes first. */
		const fast = p => p.name === 'eth1', place = this.boardName === 'jdcloud,re-cp-03' ? (a, b) => fast(b) - fast(a) : (a, b) => b.wan - a.wan || fast(a) - fast(b);
		const s = this.s, ports = s.ports.slice().sort((a, b) => place(a, b) || (a.name < b.name ? -1 : 1));
		const speed = v => v >= 1000 ? `${v / 1000}G` : `${v}M`;
		this.portCount.textContent = `已連接 ${ports.filter(p => p.up).length} / ${ports.length}`;
		const port = (cls, glyph, name, note, mark) => h('li', { 'class': cls }, h('i', {}, g(glyph), mark ? h('em', {}, mark) : null), h('b', {}, name), h('span', {}, note));
		this.ports.replaceChildren(...ports.map(p => port(!p.up ? '' : p.speed < 1000 ? 'is-wait' : 'is-good', 'jack', this.portName(p.name),
				p.up ? speed(p.speed) : '未連接', p.wan ? '外網' : p.uplink ? '上層' : null)),
			...s.usb.devices.map(d => port('is-good hm-usb', 'usb', d.name, d.speed >= 5000 ? 'USB 3' : 'USB 2')));
	},

	draw() {
		this.drawTop(); this.drawTraffic(); this.drawDevices(); this.drawSide(); this.drawPorts();
	},

	reboot() {
		return rp.confirm('重新啟動', [ '網路和 Wi-Fi 會中斷約 2 分鐘。' ], '重新啟動', true).then(ok => {
			if (ok)
				callReboot().then(() => { this.banner.className = 'hm-banner is-wait'; this.banner.replaceChildren(h('strong', {}, '正在重新啟動，約 2 分鐘後重新整理這一頁')); poll.stop(); });
		});
	},

	openConnections() {
		const by = new Map(this.s.devices.map(d => [ d.mac, d ]));
		connections.open((mac, ip, name) => {
			const title = by.has(mac) ? this.title(by.get(mac)) : named(name) || named(mac && this.hints[mac.toUpperCase()]?.name) || ip;
			return { title: title, glyph: glyphFor(title) };
		}, this.root.classList.contains('hm-dark'));
	},

	render([ s, traffic, hints, board ]) {
		this.boardName = board.board_name;
		this.s = s; this.hints = hints; this.setTraffic(traffic);
		const button = (cls, glyph, text, click) => h('button', { 'type': 'button', 'class': `hm-btn ${cls}`, 'click': click }, glyph ? g(glyph) : null, text);
		this.banner = h('div', { 'role': 'status' });
		this.bears = [ 'bear', 'bear-off' ].map(n => E('img', { 'src': L.resource(`routerpanel/${n}.webp`), 'alt': '', 'width': 56, 'height': 56 }));
		this.numbers = h('div', { 'class': 'hm-numbers' });
		this.flowCount = h('p', {}); this.flowBar = h('div', { 'class': 'hm-used' });
		this.flowCard = h('section', { 'class': 'hm-card hm-number' }, h('div', { 'class': 'hm-head' }, h('h3', {}, g('link'), '連線數'), h('button', { 'type': 'button', 'class': 'hm-link', 'click': () => this.openConnections() }, '查看明細')), this.flowCount, this.flowBar);
		this.natState = h('p', {}); this.natNote = h('small', {}); this.natBox = h('div', { 'class': 'hm-nat' });
		this.natButton = button('hm-btn-small', 'refresh', '測試', () => this.testNat());
		this.natCard = h('section', { 'class': 'hm-card hm-number hm-nat-card' }, h('div', { 'class': 'hm-head' }, h('h3', {}, g('nat'), 'NAT 類型'), this.natButton), this.natState, this.natBox, this.natNote);
		this.chart = h('div', { 'class': 'hm-chart' });
		this.table = h('table', { 'class': 'hm-table' }); this.deviceNote = h('p', { 'class': 'hm-note' });
		this.moreButton = h('button', { 'type': 'button', 'class': 'hm-more', 'click': () => { this.all = !this.all; this.drawDevices(); } });
		this.onlineBox = choice('在線或離線', [ [ true, '在線' ], [ false, '離線' ] ], true, v => { this.online = v; this.all = false; this.drawDevices(); });
		this.periodBox = choice('流量期間', [ [ 'today', '今日' ], [ 'month', '本月' ] ], this.period, v => { this.period = v; this.drawDevices(); });
		this.netBadge = h('span', {}); this.net = h('dl', { 'class': 'hm-facts' }); this.health = h('div', {}); this.wifi = h('ul', { 'class': 'hm-wifi' });
		this.portCount = h('span', { 'class': 'hm-pill' }); this.ports = h('ul', { 'class': 'hm-ports' });

		const dark = document.head.querySelector('link[href*="/routerslate/"]');
		this.root = h('div', { 'class': `hm${dark ? ' hm-dark' : ''}` },
			document.head.querySelector('link[href*="routerpanel/panel.css"]') ? null : E('link', { 'rel': 'stylesheet', 'href': L.resource('routerpanel/panel.css') + '?v=8' }),
			E('link', { 'rel': 'stylesheet', 'href': L.resource('routerpanel/home.css') + '?v=4' }),
			h('div', { 'class': 'hm-title' }, h('h2', {}, board.hostname, h('small', {}, board.model)), button('hm-btn-main', 'power', '重新啟動', () => this.reboot())),
			this.banner, this.numbers,
			h('div', { 'class': 'hm-columns' },
				card('hm-wide', 'chart', '流量', h('div', { 'class': 'hm-tools' }, h('span', { 'class': 'hm-key is-down' }, '下載'), h('span', { 'class': 'hm-key is-up' }, '上傳'),
					choice('時間範圍', [ [ '15m', '15 分鐘' ], [ '24h', '24 小時' ], [ '7d', '7 天' ] ], this.range, v => {
						this.range = v;
						return callTraffic(v).then(t => { if (this.range === v) { this.setTraffic(t); this.drawTraffic(); } });
					})), this.chart),
				card('', 'globe', '網路資訊', this.netBadge, this.net),
				card('hm-wide hm-tall', 'screen', '裝置', h('div', { 'class': 'hm-tools' }, this.onlineBox, this.periodBox), h('div', { 'class': 'hm-scroll' }, this.table), this.moreButton, this.deviceNote),
				card('', 'router', '路由器狀態', null, this.health),
				card('', 'wifi', '無線網路', h('a', { 'class': 'hm-link', 'href': L.url('admin/panel-wifi') }, '管理'), this.wifi)),
			card('', 'ports', '網路孔', this.portCount, this.ports));
		poll.add(() => this.refresh(), 5);
		requestAnimationFrame(() => this.draw());
		new ResizeObserver(() => { if (this.chart.clientWidth && this.chart.clientWidth !== this.width) { this.width = this.chart.clientWidth; this.drawTraffic(); } }).observe(this.chart);
		return this.root;
	}
});
