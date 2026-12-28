'use strict';
'require baseclass';
'require rpc';
'require routerpanel.common as rp';
'require routerpanel.glyphs as glyphs';
'require routerpanel.flows as flows';

const h = rp.h, g = (n, c) => glyphs.get(n, c), svg = (...a) => glyphs.svg(...a);
const callConnections = rpc.declare({ object: 'panel.stats', method: 'connections' });
const callNames = rpc.declare({ object: 'network.rrdns', method: 'lookup', params: [ 'addrs', 'timeout', 'limit' ], expect: { '': {} } });
const ROW = 66, BOX = 56, EVERY = 3000, LINES = 200;
const PHASES = { open: '已建立', start: '連線中', end: '等待關閉' };

function bits(v) {
	return v >= 1e9 ? `${(v / 1e9).toFixed(2)} Gbps` : v >= 1e6 ? `${(v / 1e6).toFixed(1)} Mbps` : v >= 1000 ? `${Math.round(v / 1000)} Kbps` : '0 Kbps';
}
function bytes(v) {
	return v >= 1e12 ? `${(v / 1e12).toFixed(2)} TB` : v >= 1e9 ? `${(v / 1e9).toFixed(1)} GB` : v >= 1e6 ? `${(v / 1e6).toFixed(1)} MB` : `${Math.round(v / 1000)} KB`;
}

/* A row of buttons of which one is chosen. */
function choice(label, options, value, onchange) {
	const box = h('div', { 'class': 'hm-choice', 'role': 'group', 'aria-label': label }, options.map(([ v, text, glyph ]) =>
		h('button', { 'type': 'button', 'aria-pressed': v === value ? 'true' : 'false', 'click': ev => {
			box.querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', b === ev.currentTarget ? 'true' : 'false'));
			onchange(v);
		} }, glyph ? g(glyph) : null, text)));
	return box;
}

return baseclass.extend({
	bits: bits, bytes: bytes, choice: choice,

	/* deviceOf(mac, ip, name): { title, glyph } */
	open(deviceOf, dark) {
		if (this.dialog)
			return;
		this.deviceOf = deviceOf;
		this.f = { proto: '', phase: '', who: null, text: '', inside: false };
		this.by = 'ip'; this.weight = 'rate'; this.paused = false; this.before = this.data = null; this.order = null; this.lookedUp = {};
		this.view = innerWidth < 900 ? 'list' : 'graph';
		this.total = h('span', { 'class': 'hm-pill' });
		this.stats = h('div', { 'class': 'hm-c-stats' });
		this.people = h('div', { 'class': 'hm-c-people' });
		this.body = h('div', { 'class': 'hm-c-body' }, h('p', { 'class': 'hm-empty' }, '讀取中…'));
		this.foot = h('span', {}, '');
		this.graphOnly = h('div', { 'class': 'hm-c-filters' },
			h('span', {}, '目標'), choice('目標', [ [ 'ip', 'IP' ], [ 'port', 'IP 和連接埠' ], [ 'block', '網段' ] ], this.by, v => { this.by = v; this.order = null; this.draw(); }),
			h('span', {}, '線的粗細'), choice('線的粗細', [ [ 'rate', '速率' ], [ 'count', '連線數' ], [ 'bytes', '流量' ] ], this.weight, v => { this.weight = v; this.order = null; this.draw(); }),
			h('button', { 'type': 'button', 'class': 'hm-btn', 'click': () => { this.order = null; this.draw(); } }, '重新排序'));
		const pause = h('button', { 'type': 'button', 'class': 'hm-btn', 'click': () => {
			this.paused = !this.paused;
			pause.replaceChildren(g(this.paused ? 'play' : 'pause'), h('span', {}, this.paused ? '繼續更新' : '暫停更新'));
			this.note();
		} }, g('pause'), h('span', {}, '暫停更新'));
		const search = h('input', { 'type': 'search', 'placeholder': '搜尋裝置、IP 或連接埠', 'aria-label': '搜尋裝置、IP 或連接埠', 'input': ev => { this.f.text = ev.target.value; this.order = null; this.draw(); } });
		this.dialog = h('dialog', { 'class': `hm hm-c${dark ? ' hm-dark' : ''}`, 'aria-label': '即時連線' },
			h('div', { 'class': 'hm-c-top' }, h('h2', {}, g('link'), '即時連線', this.total),
				h('div', { 'class': 'hm-c-tools' },
					choice('顯示方式', [ [ 'graph', '關係圖', 'nat' ], [ 'list', '清單', 'list' ] ], this.view, v => { this.view = v; this.draw(); }),
					pause,
					h('button', { 'type': 'button', 'class': 'hm-btn hm-btn-bare', 'aria-label': '關閉', 'click': () => this.dialog.close() }, g('close')))),
			h('div', { 'class': 'hm-c-scroll' }, this.stats, this.people,
				h('div', { 'class': 'hm-c-filters' },
					choice('協定', [ [ '', '全部' ], [ 'tcp', 'TCP' ], [ 'udp', 'UDP' ] ], '', v => { this.f.proto = v; this.order = null; this.draw(); }),
					choice('狀態', [ [ '', '全部狀態' ], [ 'open', '已建立' ], [ 'start', '連線中' ], [ 'end', '等待關閉' ] ], '', v => { this.f.phase = v; this.order = null; this.draw(); }),
					choice('範圍', [ [ false, '只看外網' ], [ true, '包含內網' ] ], false, v => { this.f.inside = v; this.order = null; this.draw(); }),
					h('label', { 'class': 'hm-c-search' }, g('search'), search)),
				this.graphOnly, this.body),
			h('div', { 'class': 'hm-c-foot' }, this.foot));
		this.dialog.addEventListener('close', () => { clearTimeout(this.timer); this.dialog.remove(); this.dialog = null; });
		this.dialog.addEventListener('click', ev => { if (ev.target === this.dialog) this.dialog.close(); });
		document.body.appendChild(this.dialog);
		this.dialog.showModal();
		this.load();
	},

	load() {
		clearTimeout(this.timer);
		const dialog = this.dialog;
		if (!dialog)
			return;
		const next = () => { if (this.dialog === dialog) this.timer = setTimeout(() => this.load(), EVERY); };
		if (this.paused || document.hidden)
			return next();
		return callConnections().then(d => {
			if (this.dialog !== dialog)
				return;
			this.before = this.data;
			this.data = d;
			this.rows = flows.rates(d, this.before);
			/* IPv4 and IPv6 of a device belong together. */
			this.hosts = {};
			this.rows.forEach(r => {
				const mac = d.macs[r.host] || null;
				r.who = r.host === '' ? '' : mac || r.host;
				this.hosts[r.who] ??= r.who === '' ? { title: '路由器本身', glyph: 'router', ip: '' }
					: Object.assign({ ip: r.host }, this.deviceOf(mac, r.host, mac ? d.names[mac] : null));
				if (r.host && !r.host.includes(':'))
					this.hosts[r.who].ip = r.host;
			});
			this.note();
			this.draw();
		}).catch(e => {
			if (this.dialog === dialog && !this.data)
				this.body.replaceChildren(h('p', { 'class': 'hm-empty' }, `讀不到連線資料：${e.message}`));
		}).finally(next);
	},

	note() {
		this.foot.textContent = this.paused ? '已暫停更新' : '每 3 秒更新一次。速率是兩次讀取之間的平均。';
	},

	draw() {
		if (!this.data)
			return;
		const all = this.rows, n = f => all.filter(f).length, max = this.data.max || 1;
		this.total.textContent = `共 ${all.length} 條`;
		const stat = (label, value, sub, bar) => h('div', {}, h('span', {}, label), h('strong', {}, value), bar != null ? h('div', { 'class': 'hm-bar' }, h('i', { 'style': `width:${Math.max(bar, .5)}%` })) : null, h('span', {}, sub));
		this.stats.replaceChildren(
			stat('TCP', n(r => r.proto === 'tcp'), `已建立 ${n(r => r.proto === 'tcp' && r.phase === 'open')}，等待關閉 ${n(r => r.phase === 'end')}`),
			stat('UDP', n(r => r.proto === 'udp'), 'QUIC、DNS、通話等'),
			stat('其他協定', n(r => r.proto !== 'tcp' && r.proto !== 'udp'), 'ICMP 等'),
			stat('連線表用量', `${(all.length / max * 100).toFixed(1)}%`, `${all.length.toLocaleString()} / ${max.toLocaleString()}`, all.length / max * 100));

		const scope = all.filter(r => this.f.inside || !r.inside), per = new Map();
		scope.forEach(r => per.set(r.who, (per.get(r.who) || 0) + 1));
		if (this.f.who != null && !per.has(this.f.who))
			per.set(this.f.who, 0);
		const most = Math.max(...per.values(), 1), focus = this.people.contains(document.activeElement) ? document.activeElement.dataset.who : null;
		const person = (who, title, glyph, count) => h('button', { 'type': 'button', 'data-who': who ?? '*', 'aria-pressed': this.f.who === who ? 'true' : 'false',
			'click': () => { this.f.who = this.f.who === who ? null : who; this.order = null; this.draw(); } },
			h('span', {}, g(glyph), h('b', {}, title), `${count} 條`), h('div', { 'class': 'hm-bar' }, h('i', { 'style': `width:${count / (who == null ? count || 1 : most) * 100}%` })));
		this.people.replaceChildren(person(null, '全部裝置', 'screen', scope.length),
			...[ ...per.entries() ].sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)).slice(0, 14).map(([ who, count ]) => person(who, this.hosts[who]?.title || who, this.hosts[who]?.glyph || 'screen', count)));
		if (focus != null)
			[ ...this.people.children ].find(b => b.dataset.who === focus)?.focus({ preventScroll: true });

		const rows = flows.filter(all, this.f, r => this.hosts[r.who].title);
		this.graphOnly.hidden = this.view !== 'graph';
		this.body.replaceChildren(!rows.length ? h('p', { 'class': 'hm-empty' }, '沒有符合條件的連線。') : this.view === 'graph' ? this.drawGraph(rows) : this.drawList(rows));
	},

	drawGraph(rows) {
		const m = flows.graph(rows, this.by, this.weight, 8);
		/* Keep everybody in place while the numbers change, until somebody new comes in. */
		const stay = (list, old) => old && list.length === old.length && list.every(e => old.includes(e.key)) ? list.sort((a, b) => old.indexOf(a.key) - old.indexOf(b.key)) : list;
		m.left = stay(m.left, this.order?.left); m.right = stay(m.right, this.order?.right);
		this.order = { left: m.left.map(e => e.key), right: m.right.map(e => e.key) };
		this.lookUp(m.right.map(e => e.remote));

		const height = Math.max(m.left.length, m.right.length) * ROW, y = i => i * ROW + ROW / 2;
		const at = list => new Map(list.map((e, i) => [ e.key, y(i) ]));
		const ly = at(m.left), ry = at(m.right);
		const speed = e => e.rd >= 1000 || e.ru >= 1000 ? e.rd >= e.ru ? `↓ ${bits(e.rd)}` : `↑ ${bits(e.ru)}` : null;
		const path = e => `M0 ${ly.get(e.from)}C40 ${ly.get(e.from)} 60 ${ry.get(e.to)} 100 ${ry.get(e.to)}`;
		const labels = [], taken = [];
		m.lines.slice(0, 7).forEach(e => {
			const text = speed(e) || (e.tone === 'start' ? `連線中 ×${e.start}` : null), mid = (ly.get(e.from) + ry.get(e.to)) / 2;
			if (!text || taken.some(v => Math.abs(v - mid) < 27))
				return;
			taken.push(mid);
			labels.push(h('span', { 'class': `hm-c-label is-${e.tone}`, 'style': `top:${mid}px` }, text));
		});
		const mark = (e, side) => m.lines.find(x => x[side] === e.key)?.tone || 'end';
		const pick = key => () => { this.f.who = this.f.who === key ? null : key; this.order = null; this.draw(); };
		return h('div', { 'class': 'hm-c-graph' },
			h('div', { 'class': 'hm-c-map' },
				h('ul', {}, m.left.map(e => h('li', { 'class': `is-${mark(e, 'from')}`, 'style': `height:${BOX}px;margin:${(ROW - BOX) / 2}px 0` },
					h('button', { 'type': 'button', 'title': '只看這台', 'click': pick(e.key) }, g(this.hosts[e.key].glyph),
						h('span', {}, h('b', {}, this.hosts[e.key].title), h('small', {}, [ this.hosts[e.key].ip, `${e.count} 條`, speed(e) ].filter(x => x).join(' · '))))))),
				h('div', { 'class': 'hm-c-lines', 'style': `height:${height}px` },
					svg('svg', { viewBox: `0 0 100 ${height}`, preserveAspectRatio: 'none', 'aria-hidden': 'true' },
						m.lines.slice().reverse().map(e => svg('path', { d: path(e), 'class': `is-${e.tone}`, 'stroke-width': e.width.toFixed(1), 'vector-effect': 'non-scaling-stroke' }))), labels),
				h('ul', {}, m.right.map(e => {
					const name = flows.known[e.remote] || this.lookedUp[e.remote];
					return h('li', { 'class': `is-${mark(e, 'to')}`, 'style': `height:${BOX}px;margin:${(ROW - BOX) / 2}px 0` },
						h('div', {}, h('span', {}, h('b', { 'title': name ? `${name}（${e.key}）` : e.key }, this.by !== 'block' && name || e.key),
							h('small', {}, [ this.by !== 'block' && name ? e.key : null, e.service, `${e.count} 條`, `${e.others.size} 台`, speed(e) ].filter(x => x).join(' · ')))));
				}))),
			h('div', { 'class': 'hm-c-legend' }, [ [ 'down', '下載' ], [ 'up', '上傳' ], [ 'open', '已建立，閒置中' ], [ 'start', '連線中' ], [ 'end', '等待關閉' ] ].map(([ t, text ]) => h('span', { 'class': `is-${t}` }, text)),
				m.hidden.left || m.hidden.right ? h('em', {}, `另有 ${m.hidden.left} 台裝置、${m.hidden.right} 個目標沒有畫出來，可以用搜尋或清單查看`) : null));
	},

	/* Names from the reverse DNS of the own resolver, asked once per address. */
	lookUp(list) {
		const ask = list.filter(ip => !(ip in this.lookedUp) && !flows.known[ip]);
		if (!ask.length)
			return;
		ask.forEach(ip => { this.lookedUp[ip] = null; });
		callNames(ask, 2000, ask.length).then(r => {
			Object.entries(r).forEach(([ ip, name ]) => { this.lookedUp[ip] = name; });
			if (this.dialog && this.view === 'graph' && Object.keys(r).length)
				this.draw();
		}).catch(() => {});
	},

	drawList(rows) {
		const list = rows.slice().sort((a, b) => (b.rd + b.ru) - (a.rd + a.ru) || (b.down + b.up) - (a.down + a.up));
		return h('div', { 'class': 'hm-scroll' }, h('table', { 'class': 'hm-table' },
			h('thead', {}, h('tr', {}, [ '裝置', '目標', '服務', '狀態', '速率', '下載', '上傳' ].map(t => h('th', {}, t)))),
			h('tbody', {}, list.slice(0, LINES).map(r => h('tr', {},
				h('td', {}, h('b', {}, this.hosts[r.who].title)), h('td', { 'class': 'hm-ip' }, r.remote, r.incoming ? h('small', {}, '從外面連入') : null),
				h('td', {}, flows.service(r.proto, r.port)), h('td', {}, h('span', { 'class': `hm-c-state is-${r.phase}` }, r.proto === 'tcp' ? PHASES[r.phase] : r.proto.toUpperCase())),
				h('td', {}, r.rd >= 1000 || r.ru >= 1000 ? h('span', { 'class': r.rd >= r.ru ? 'hm-down' : 'hm-up' }, r.rd >= r.ru ? `↓ ${bits(r.rd)}` : `↑ ${bits(r.ru)}`) : '—'),
				h('td', {}, bytes(r.down)), h('td', {}, bytes(r.up)))))),
			list.length > LINES ? h('p', { 'class': 'hm-note' }, `只列出最忙的 ${LINES} 條，共 ${list.length} 條。用搜尋可以縮小範圍。`) : null);
	}
});
