'use strict';
'require view';
'require rpc';
'require fs';
'require uci';
'require ui';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const callStatus = rpc.declare({ object: 'netguard', method: 'status', expect: { '': {} } });
const callPause = rpc.declare({ object: 'netguard', method: 'pause', params: [ 'person', 'seconds' ], expect: { '': {} } });
const callFree = rpc.declare({ object: 'netguard', method: 'free', params: [ 'person', 'seconds' ], expect: { '': {} } });
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });

/* The evening before a school day, and the evening before a day off. */
const NIGHTS = [ [ 'school', '上學日前一晚', '星期日到星期四的晚上', [ '0', '1', '2', '3', '4' ], '21:30', '07:00' ], [ 'free', '假日前一晚', '星期五和星期六的晚上', [ '5', '6' ], '23:00', '08:00' ] ];
const LIMITS = [ [ '', '不限制' ], ...[ 30, 60, 90, 120, 180, 240, 360 ].map(n => [ String(n), n % 60 ? `${Math.floor(n / 60) ? `${Math.floor(n / 60)} 小時 ` : ''}${n % 60} 分鐘` : `${n / 60} 小時` ]), [ '0', '不能上網' ] ];
const PLANS = [ [ 'none', '不限制時段' ], [ 'night', '就寢時間' ], [ 'week', '每週時間表' ] ];
const DAYS = [ [ 1, '一' ], [ 2, '二' ], [ 3, '三' ], [ 4, '四' ], [ 5, '五' ], [ 6, '六' ], [ 0, '日' ] ];
const HOURS = Array.from({ length: 24 }, (_, i) => i);
const list = v => L.toArray(v).map(String);
const clock = t => new Date(t * 1000).toLocaleTimeString('zh-TW', { hour: '2-digit', minute: '2-digit', hour12: false, timeZone: undefined });
const span = n => n >= 60 ? `${Math.floor(n / 60)} 小時${n % 60 ? ` ${n % 60} 分` : ''}` : `${n} 分鐘`;

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	async load() {
		const [ net ] = await Promise.all([ rp.network(), uci.load('netguard') ]);
		/* An access point does not see where its devices go, only the main router does. */
		if (net.ap)
			return net;
		this.lan = net.lan;
		return Promise.all([ L.resolveDefault(callStatus().catch(() => new Promise(r => setTimeout(r, 2500)).then(() => callStatus())), null), L.resolveDefault(callHints(), {}), L.resolveDefault(fs.read('/usr/share/netguard/apps.json').then(JSON.parse), []) ]);
	},

	persons() {
		return uci.sections('netguard', 'person').filter(p => /^person_\d+$/.test(p['.name']));
	},

	label(mac) {
		const x = rp.hostName(this.hints, mac);
		return x.name ? `${x.name}${x.ip ? `（${x.ip}）` : ''}` : x.ip ? `${x.ip}（${mac.toUpperCase()}）` : mac.toUpperCase();
	},

	describe(s) {
		if (!s)
			return [ 'idle', '套用設定後才會開始管理。' ];
		const left = s.limit != null ? Math.max(s.limit - s.used, 0) : null;
		return {
			ok: [ 'good', left != null ? `可以上網，今天還剩 ${span(left)}。` : '可以上網。' ],
			free: [ 'good', `額外時間，到 ${clock(s.until)} 為止。` ],
			paused: [ 'fail', s.until ? `已暫停上網，到 ${clock(s.until)} 恢復。` : '已暫停上網。' ],
			quiet: [ 'wait', `休息時間${s.until ? `，${clock(s.until)} 後可以上網` : ''}。` ],
			quota: [ 'wait', '今天的時間用完了。' ]
		}[s.reason] || [ 'idle', s.reason ];
	},

	/* What appguard has recognised during the last day, latest first. */
	used(s) {
		const seen = s && s.apps || {}, name = id => (this.apps.find(a => a.id === id) || { name: id }).name;
		const ids = Object.keys(seen).sort((a, b) => seen[b].last - seen[a].last);
		const part = (label, field) => { const x = ids.filter(i => seen[i][field] > 0).slice(0, 8); return x.length ? `${label}${x.map(name).join('、')}` : null; };
		const text = [ part('最近用過：', 'count'), part('擋下：', 'blocked') ].filter(x => x).join('。');
		return text ? h('p', { 'class': 'rp-hint' }, `${text}。`) : null;
	},

	act(call, id, seconds) {
		return call(id, seconds).then(s => { this.status = s; this.draw(); }).catch(e => rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]));
	},

	draw() {
		const people = this.persons();
		this.list.replaceChildren(...(people.length ? people.map(p => {
			const id = p['.name'], s = this.status && this.status.persons[id], d = this.describe(s), n = list(p.mac).length;
			const btn = (text, fn, extra) => h('button', { 'type': 'button', 'class': `rp-btn ${extra || ''}`, 'aria-label': `${p.name}：${text}`, 'click': fn }, text);
			return h('div', { 'class': 'rp-person' },
				h('div', {}, h('strong', {}, p.name), h('p', {}, rp.state(d[0], d[1])),
					h('span', { 'class': 'rp-hint' }, `${n ? `${n} 個裝置` : '還沒有選裝置'}${s ? `，今天用了 ${span(s.used)}` : ''}${p.filter === 'family' ? '，已過濾成人內容' : ''}`), this.used(s)),
				h('div', { 'class': 'rp-inline' }, s ? [
					s.reason === 'paused' ? btn('恢復上網', () => this.act(callPause, id, 0), 'rp-btn-go') : btn('暫停上網', () => this.act(callPause, id, -1)),
					s.reason === 'free' ? btn('結束額外時間', () => this.act(callFree, id, 0)) : null,
					s.online && s.reason !== 'free' && s.limit == null ? null : btn('再給 30 分鐘', () => this.act(callFree, id, 1800))
				] : null, btn('修改', () => this.edit(id))));
		}) : [ h('p', { 'class': 'rp-empty' }, '還沒有設定。先新增一個人，再選他的裝置。') ]));
	},

	/* Blocked hours as [ day ][ hour ], Sunday is 0. An hour counts when at least its second half is blocked. */
	toWeek(rules) {
		const week = Array.from({ length: 7 }, () => Array(24).fill(false));
		const min = s => { const p = s.split(':'); return +p[0] * 60 + +p[1]; };
		rules.forEach(r => list(r.day).forEach(d => {
			const from = min(r.from), to = min(r.to), end = to > from ? to : to + 1440;
			for (let m = 30; m < 2880; m += 60)
				if (m >= from && m < end)
					week[(+d + Math.floor(m / 1440)) % 7][Math.floor(m / 60) % 24] = true;
		}));
		return week;
	},

	/* The other way round, days with the same hours share a rule. Midnight at the end is 00:00. */
	toRules(week) {
		const found = {}, two = n => String(n % 24).padStart(2, '0');
		week.forEach((hours, day) => {
			for (let h = 0; h < 24; h++) {
				if (!hours[h])
					continue;
				const from = h;
				while (h < 24 && hours[h]) h++;
				(found[`${two(from)}:00-${two(h)}:00`] ||= []).push(String(day));
			}
		});
		return Object.keys(found).sort().map(k => ({ day: found[k], from: k.slice(0, 5), to: k.slice(6) }));
	},

	weekGrid() {
		const cells = {}, week = this.week;
		let paint = false, mouse = false;
		const set = (d, n, v) => { week[d][n] = v; const c = cells[`${d}-${n}`]; c.setAttribute('aria-pressed', v); c.textContent = v ? '✕' : ''; };
		/* All of them become blocked, or free if they were blocked already. */
		const many = keys => { const v = !keys.every(k => week[k[0]][k[1]]); keys.forEach(k => set(k[0], k[1], v)); };
		const head = (scope, text, label, keys) => h('th', { 'scope': scope }, h('button', { 'type': 'button', 'aria-label': label, 'click': () => many(keys) }, text));
		const cell = (d, n) => cells[`${d[0]}-${n}`] = h('button', {
			'type': 'button', 'aria-pressed': 'false', 'aria-label': `星期${d[1]} ${n} 點到 ${n + 1} 點`,
			'pointerdown': ev => { if (ev.pointerType === 'mouse' && ev.button === 0) { mouse = true; paint = !week[d[0]][n]; set(d[0], n, paint); } },
			'pointerover': ev => { if (mouse && ev.buttons === 1) set(d[0], n, paint); },
			'click': () => { if (!mouse) set(d[0], n, !week[d[0]][n]); }
		});
		const table = h('table', { 'class': 'rp-week', 'aria-label': '禁止上網的時段' },
			h('thead', {}, h('tr', {}, h('td', {}), DAYS.map(d => head('col', d[1], `星期${d[1]} 整天`, HOURS.map(n => [ d[0], n ]))))),
			h('tbody', {}, HOURS.map(n => h('tr', {}, head('row', `${n}:00`, `每天 ${n} 點`, DAYS.map(d => [ d[0], n ])), DAYS.map(d => h('td', {}, cell(d, n)))))));
		/* The click comes after the button is released, and only if it is still over the same cell. */
		document.addEventListener('pointerup', () => setTimeout(() => { mouse = false; }, 0));
		DAYS.forEach(d => HOURS.forEach(n => set(d[0], n, week[d[0]][n])));
		return h('div', {}, table, h('div', { 'class': 'rp-inline' },
			h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'click': () => DAYS.forEach(d => HOURS.forEach(n => set(d[0], n, false))) }, '全部清除')));
	},

	/* The form for one person, new when id is null. */
	edit(id) {
		const p = id ? uci.get('netguard', id) : {}, mine = list(p.mac).map(m => m.toUpperCase());
		const owner = {};
		this.persons().filter(x => x['.name'] !== id).forEach(x => list(x.mac).forEach(m => { owner[m.toUpperCase()] = x.name; }));
		const macs = Array.from(new Set(mine.concat(Object.keys(this.hints).filter(m => rp.hostName(this.hints, m).ip)))).sort((a, b) => mine.includes(b) - mine.includes(a) || this.label(a).localeCompare(this.label(b)));
		const check = (cls, value, on, text, off) => h('label', { 'class': 'rp-check' }, Object.assign(E('input', { 'type': 'checkbox', 'class': cls, 'value': value }), { checked: on, disabled: !!off }), h('span', {}, text));
		const quiet = id ? uci.sections('netguard', 'quiet').filter(q => q.person === id) : [];
		const plan = quiet.some(q => /_w\d+$/.test(q['.name'])) ? 'week' : quiet.length ? 'night' : 'none';
		this.week = this.toWeek(quiet);
		const nights = NIGHTS.map(n => {
			const r = uci.get('netguard', `quiet_${(id || '').slice(7)}_${n[0]}`);
			const times = h('div', { 'class': 'rp-inline', 'hidden': r ? null : '' }, rp.input(`ng-${n[0]}-from`, r ? r.from : n[4], { 'type': 'time', 'aria-label': '開始' }), '到隔天', rp.input(`ng-${n[0]}-to`, r ? r.to : n[5], { 'type': 'time', 'aria-label': '結束' }));
			return rp.row(n[1], h('div', {}, rp.toggle(`ng-${n[0]}`, !!r, '晚上停止上網', ev => { times.hidden = !ev.target.checked; }), times), n[2]);
		});
		const night = h('div', {}, nights), week = h('div', {}, rp.row('禁止上網的時段', this.weekGrid(), '按格子切換，✕ 是不能上網。用滑鼠可以拖曳選取，按星期或時間可以選一整排。'));
		const show = v => { night.hidden = v !== 'night'; week.hidden = v !== 'week'; };
		show(plan);
		const group = g => {
			const boxes = this.apps.filter(a => a.group === g).map(a => check('ng-app', a.id, list(p.app).includes(a.id), a.name));
			const inputs = boxes.map(b => b.querySelector('input')), all = check('ng-group', g, inputs.every(i => i.checked), `全部${g}`), whole = all.querySelector('input');
			whole.addEventListener('change', () => inputs.forEach(i => { i.checked = whole.checked; }));
			inputs.forEach(i => i.addEventListener('change', () => { whole.checked = inputs.every(x => x.checked); }));
			return h('fieldset', { 'class': 'rp-checks' }, h('legend', {}, g), all, boxes);
		};
		const groups = Array.from(new Set(this.apps.map(a => a.group)));
		this.form.replaceChildren(rp.section('setup', id ? `修改：${p.name}` : '新增一個人', null, h('div', { 'class': 'rp-form' },
			rp.row('名稱', rp.input('ng-name', p.name, { 'maxlength': 30, 'placeholder': '例如：小明' })),
			rp.row('裝置', macs.length ? h('div', { 'class': 'rp-checks' }, macs.map(m => check('ng-mac', m, mine.includes(m), this.label(m) + (owner[m] ? `，屬於${owner[m]}` : ''), owner[m]))) : h('p', { 'class': 'rp-empty' }, '目前沒有看到裝置，請先讓它連上這台的 Wi-Fi。'),
				'手機要關閉「私人 Wi-Fi 位址」（Android 叫「隨機 MAC」），否則換了位址就管不到。'),
			rp.row('上網時段', rp.select('ng-plan', PLANS, plan, ev => show(ev.target.value))),
			night, week,
			rp.row('平日時間', rp.select('ng-weekday', LIMITS, p.limit_weekday || ''), '星期一到星期五，每天可以上網的總時間。'),
			rp.row('假日時間', rp.select('ng-weekend', LIMITS, p.limit_weekend || ''), '只計算裝置真的在使用網路的分鐘數。'),
			rp.row('內容過濾', rp.toggle('ng-family', p.filter === 'family', '擋成人、賭博和危險網站'), 'Google、Bing 和 YouTube 會強制使用安全搜尋。網址查詢會交給 AdGuard 的家庭保護 DNS。'),
			rp.row('禁止的 App', h('div', {}, groups.map(group)), '禁止 Facebook 時，Messenger 也無法正常使用。同一家公司的服務共用網域，例如禁止 LINE 也會影響 LINE Pay。'),
			rp.row('禁止的網站', rp.input('ng-site', list(p.site).join(' '), { 'placeholder': 'example.com game.example' }), '多個請用空格分開，子網域也會一起擋。')),
			h('div', { 'class': 'rp-actions rp-inline' },
				h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-go', 'click': () => this.save(id) }, '儲存'),
				h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.form.replaceChildren() }, '取消'),
				id ? h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-danger', 'click': () => this.remove(id) }, '刪除這個人') : null)));
		this.form.scrollIntoView({ block: 'start' });
		el('ng-name').focus({ preventScroll: true });
	},

	save(id) {
		const e = [], name = el('ng-name').value.trim(), picked = c => Array.from(this.form.querySelectorAll(`.${c}:checked`), x => x.value);
		const sites = el('ng-site').value.trim().toLowerCase().split(/[\s,]+/).filter(x => x).map(x => x.replace(/^https?:\/\//, '').replace(/[/:].*$/, '').replace(/^www\./, ''));
		if (!name) e.push('請填名稱。');
		if (!picked('ng-mac').length) e.push('請至少選一個裝置。');
		const odd = sites.filter(x => !/^([a-z0-9_]([a-z0-9_-]{0,61}[a-z0-9_])?\.)+[a-z][a-z0-9-]{0,61}[a-z0-9]$/.test(x));
		if (odd.length) e.push(`看不懂這些網址：${odd.join('、')}`);
		const plan = el('ng-plan').value;
		if (plan === 'night') NIGHTS.forEach(n => {
			if (!el(`ng-${n[0]}`).checked) return;
			const f = el(`ng-${n[0]}-from`).value, t = el(`ng-${n[0]}-to`).value;
			if (!f || !t || f.slice(0, 5) === t.slice(0, 5))
				e.push(`請填「${n[1]}」的開始和結束時間，兩個時間不能相同。`);
		});
		if (!rp.showErrors(this.errors, e)) return;

		if (!id) {
			/* Reuse the lowest free ID (max 16, skip 53 so DNS port 5353 never collides with mDNS). */
			const usedIds = new Set(this.persons().map(p => +p['.name'].slice(7)));
			if (usedIds.size >= 16)
				return rp.showErrors(this.errors, [ '最多只能新增 16 位成員，請先刪除不再使用的成員。' ]);
			let next = 1;
			while (usedIds.has(next) || next === 53) next++;
			id = uci.add('netguard', 'person', `person_${next}`);
		}
		const set = (o, v) => v && v.length ? uci.set('netguard', id, o, v) : uci.unset('netguard', id, o);
		set('name', name); set('mac', picked('ng-mac').map(m => m.toLowerCase())); set('app', picked('ng-app')); set('site', sites);
		set('limit_weekday', el('ng-weekday').value); set('limit_weekend', el('ng-weekend').value);
		set('filter', el('ng-family').checked ? 'family' : null);
		const rules = {};
		if (plan === 'week')
			this.toRules(this.week).forEach((r, i) => { rules[`quiet_${id.slice(7)}_w${i + 1}`] = r; });
		if (plan === 'night') NIGHTS.forEach(n => {
			if (!el(`ng-${n[0]}`).checked)
				return;
			/* A night that begins after midnight belongs to the next day. */
			const late = el(`ng-${n[0]}-from`).value < el(`ng-${n[0]}-to`).value && el(`ng-${n[0]}-from`).value < '12:00';
			rules[`quiet_${id.slice(7)}_${n[0]}`] = { day: late ? n[3].map(d => String((+d + 1) % 7)) : n[3], from: el(`ng-${n[0]}-from`).value.slice(0, 5), to: el(`ng-${n[0]}-to`).value.slice(0, 5) };
		});
		uci.sections('netguard', 'quiet').filter(q => q.person === id && !rules[q['.name']]).forEach(q => uci.remove('netguard', q['.name']));
		Object.keys(rules).forEach(q => {
			if (!uci.get('netguard', q)) uci.add('netguard', 'quiet', q);
			uci.set('netguard', q, 'person', id);
			Object.keys(rules[q]).forEach(o => uci.set('netguard', q, o, rules[q][o]));
		});
		return this.apply();
	},

	remove(id) {
		return rp.confirm('刪除', [ `「${uci.get('netguard', id, 'name')}」的裝置會恢復成不受限制。` ], '刪除', true).then(ok => {
			if (!ok) return;
			uci.sections('netguard', 'quiet').filter(q => q.person === id).forEach(q => uci.remove('netguard', q['.name']));
			uci.remove('netguard', id);
			return this.apply();
		});
	},

	apply() {
		return uci.save().then(() => uci.changes()).then(c => Object.keys(c || {}).length ? ui.changes.apply(true) : ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info'));
	},

	drawNew() {
		const known = list(uci.get('netguard', 'main', 'known')).map(m => m.toUpperCase());
		const fresh = Object.keys(this.hints).filter(m => rp.hostName(this.hints, m).ip && !known.includes(m.toUpperCase()));
		this.fresh.replaceChildren(fresh.length ? h('ul', { 'class': 'rp-clients rp-rules' }, fresh.map(m => h('li', {}, h('strong', {}, this.label(m)), h('span', {}, '不能上網，等待核准'),
			h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-small', 'aria-label': `允許 ${this.label(m)}`, 'click': () => { uci.set('netguard', 'main', 'known', known.concat(m).map(x => x.toLowerCase())); return this.apply(); } }, '允許'))))
			: h('p', { 'class': 'rp-empty' }, '沒有等待核准的裝置。'));
	},

	approve(on) {
		const all = Object.keys(this.hints).map(m => m.toLowerCase());
		return rp.confirm(on ? '核准新裝置' : '停止核准', on ? [ `目前看得到的 ${all.length} 個裝置會自動允許，之後第一次連上的裝置要在這裡按「允許」才能上網。`, '沒開機的裝置下次連上時也需要核准。' ] : [ '所有裝置連上後都可以直接上網。' ], '套用', on).then(ok => {
			if (!ok) { el('ng-approve').checked = !on; return; }
			if (on) uci.set('netguard', 'main', 'known', Array.from(new Set(list(uci.get('netguard', 'main', 'known')).map(m => m.toLowerCase()).concat(all))));
			uci.set('netguard', 'main', 'approve', on ? '1' : '0');
			return this.apply();
		});
	},

	render(data) {
		if (data.ap)
			return rp.page(rp.title('guest', '家長控制'), rp.section('router', '請在主路由器設定', '這台是 AP，裝置的上網流量由主路由器管理，所以家長控制要在主路由器上設定。連到這台 Wi-Fi 的裝置也會受到限制。',
				data.gateway ? h('div', { 'class': 'rp-actions' }, h('a', { 'class': 'rp-btn rp-btn-go', 'href': `http://${data.gateway}/cgi-bin/luci/admin/panel-family` }, '開啟主路由器')) : null));
		this.status = data[0] && data[0].persons ? data[0] : null; this.hints = rp.atHome(data[1], this.lan); this.apps = data[2];
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.list = h('div', { 'aria-live': 'polite' }); this.form = h('div', {}); this.fresh = h('div', {});
		const approve = rp.on(uci.get('netguard', 'main', 'approve'));
		this.fresh.hidden = !approve;
		this.draw();
		if (approve) this.drawNew();
		poll.add(() => {
			const on = rp.on(uci.get('netguard', 'main', 'approve'));
			this.fresh.hidden = !on;
			return Promise.all([
				callStatus().catch(() => null),
				on ? callHints().catch(() => null) : Promise.resolve(null)
			]).then(([ s, hints ]) => {
				if (s && s.persons) { this.status = s; this.draw(); }
				if (on && hints) { this.hints = rp.atHome(hints, this.lan); this.drawNew(); }
			});
		}, 30);
		return rp.page(rp.title('guest', '家長控制'), this.errors,
			this.status && this.status.working ? null : h('div', { 'class': 'rp-alert' }, h('p', {}, '管理服務沒有正常執行，下面的限制目前無效。請重新開機。')),
			this.status && this.status.bypass ? h('div', { 'class': 'rp-alert' }, h('p', {}, '目前使用軟體加速，時間到時進行中的連線可能不會中斷。請到 TurboACC 改用 MediaTek HNAT。')) : null,
			rp.section('status', '家人', '每個人可以有多個裝置，時間會合併計算。時間到了，正在看的影片也會中斷；家裡的印表機和其他設備仍然可以使用。', this.list,
				h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.edit(null) }, '新增一個人'))),
			this.form,
			rp.section('key', '新裝置', '避免陌生人或小孩用新裝置上網。', h('div', { 'class': 'rp-form' }, rp.row('先核准才能上網', rp.toggle('ng-approve', approve, '啟用', ev => this.approve(ev.target.checked)))), this.fresh),
			rp.section('internet', 'DNS', null, h('div', { 'class': 'rp-form' }, rp.row('強制使用這台的 DNS', rp.toggle('ng-dns', rp.on(uci.get('netguard', 'main', 'force_dns') || '1'), '啟用', ev => {
				uci.set('netguard', 'main', 'force_dns', ev.target.checked ? '1' : '0');
				return this.apply();
			}), '裝置自行指定 8.8.8.8 等 DNS 時，查詢仍會由這台路由器回答，廣告過濾才不會被繞過。客人和 IoT 網路也適用；家裡自己的 DNS 伺服器除外。加密 DNS（DoH、DoT）不受影響。'))),
			h('p', { 'class': 'rp-hint' }, '客人 Wi-Fi 不受這裡的限制，請不要把它的密碼給要管理的人。'),
			h('p', { 'class': 'rp-hint' }, '裝置改用手機行動網路，或安裝 VPN App 時，過濾可能會被繞過。常見的 VPN 已經擋掉，但無法保證全部擋住。'));
	}
});
