'use strict';
'require view';
'require rpc';
'require fs';
'require uci';
'require ui';
'require routerpanel.common as rp';
'require routerpanel.internet as net';

/* The setup guide: what a new or reset unit shows first. Nothing changes before the last step. */
const h = rp.h;
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const callStatus = rpc.declare({ object: 'luci.routermode', method: 'getStatus', expect: { '': {} } });
const callFinish = rpc.declare({ object: 'luci.routermode', method: 'finishSetup', params: [ 'mode', 'auto_wan', 'router', 'wifi', 'upstream' ], expect: { '': {} } });
const callSkip = rpc.declare({ object: 'luci.routermode', method: 'skipSetup', expect: { '': {} } });
const callPassword = rpc.declare({ object: 'luci', method: 'setPassword', params: [ 'username', 'password' ], expect: { result: false } });

const MODES = [
	[ 'router', 'router', '路由器', '接數據機，負責讓全家上網。家裡只有這一台時選這個。' ],
	[ 'ap', 'ap', 'AP', '家裡已經有路由器，用網路線接過去，只提供 Wi-Fi。' ],
	[ 'repeater', 'repeater', '中繼', '沒有網路線可接，用 Wi-Fi 連到家裡的路由器，延伸訊號。' ],
	[ 'mesh', 'mesh', 'EasyMesh 成員', '家裡已經有一台 EasyMesh 主控，這台加入它，共用 Wi-Fi 設定。' ]
];
const STEPS = { mode: '模式', network: '網路', wifi: 'Wi-Fi', password: '管理密碼', confirm: '確認' };
const SECURITY = [ [ 'psk2', 'WPA2（所有裝置都能連）' ], [ 'sae-mixed', 'WPA2 / WPA3' ], [ 'sae', 'WPA3（只限新裝置）' ] ];
const WRONG = Object.assign({}, net.WRONG, {
	ssid: 'Wi-Fi 名稱要有 1 到 32 個位元組，一個中文字算 3 個。',
	key: 'Wi-Fi 密碼要有 8 到 63 個英文、數字或符號。',
	upstream: '請先搜尋並選擇要連到哪個 Wi-Fi。',
	upstream_key: '上游 Wi-Fi 的密碼要有 8 到 63 個英文、數字或符號。'
});
const keyOk = k => /^[\x20-\x7e]{8,63}$/.test(k);
const ssidOk = s => !!s.trim() && new TextEncoder().encode(s).length <= 32;

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ callStatus(), L.resolveDefault(uci.load('wireless')) ]).then(r => r[0]);
	},

	steps() {
		return Object.keys(STEPS).filter(s => !(s === 'wifi' && this.mode === 'mesh'));
	},

	/* The computer that is plugged in directly would end up outside. */
	outside() {
		const s = this.status, j = this.mode === 'router' && s.direct && s.jacks.find(x => x.name === val('md-port'));
		return j && j.carrier ? `電腦如果插在${net.JACK[j.name]}，套用前請改插別的孔，這個孔要接數據機。` : null;
	},

	/* Passwords are left out of the summary. */
	summary() {
		const s = this.status, m = this.mode, rows = [ [ '模式', MODES.find(x => x[0] === m)[2] ] ];
		if (m === 'router') {
			const o = net.values();
			rows.push([ '網際網路', `${net.JACK[o.port]}，${net.PROTO[o.proto]}` ], [ '這台的 IP', o.lan_ip ]);
		} else if (m === 'repeater') {
			rows.push([ '連到', `${this.upstream.ssid}（${rp.bandName(this.upstream.band)}）` ]);
		}
		if (m !== 'mesh')
			rows.push([ 'Wi-Fi 名稱', this.wifi().ssid ]);
		rows.push([ '管理密碼', val('wz-pw') ? '改用新密碼' : s.empty_password ? '沒有設定' : '維持原本的密碼' ]);
		return h('dl', { 'class': 'rp-facts' }, rows.map(([ k, v ]) => [ h('dt', {}, k), h('dd', {}, v) ]));
	},

	next() {
		return {
			router: '套用後網路會中斷約 30 秒，接著用新的 Wi-Fi 名稱和密碼連線。',
			ap: '套用後，用網路線把家裡路由器的 LAN 孔接到這台的任何一個孔。',
			repeater: '套用後，這台會自己連到上游 Wi-Fi，大約需要 1 分鐘。',
			mesh: '套用後會重新開機一次，約 2 分鐘。接著用網路線接到家裡的網路，到主控和這台的「EasyMesh」頁互相確認，就會拿到 Wi-Fi 設定。之後可以拔掉網路線。'
		}[this.mode];
	},

	show(step) {
		const list = this.steps(), at = list.indexOf(step);
		this.step = step;
		rp.showErrors(this.errors, []);
		Object.entries(this.panels).forEach(([ k, el ]) => { el.hidden = k !== step; });
		Object.entries(this.net).forEach(([ k, el ]) => { el.hidden = k !== this.mode; });
		this.same.hidden = this.mode !== 'repeater';
		this.own.hidden = this.mode === 'repeater' && checked('wz-same');
		if (step === 'confirm')
			this.review.replaceChildren(this.summary(), h('p', { 'class': 'rp-hint' }, this.next()), this.outside() ? h('p', {}, rp.state('wait', this.outside())) : '');
		this.progress.replaceChildren(...list.map((s, i) => h('li', { 'class': i < at ? 'is-done' : '', 'tabindex': '-1', 'aria-current': i === at ? 'step' : null }, STEPS[s])));
		this.back.hidden = at === 0;
		this.forward.textContent = step === 'confirm' ? '套用並完成' : '下一步';
		this.skip.hidden = at !== 0 || !this.status.setup;
	},

	move(step) {
		this.show(step);
		this.progress.scrollIntoView({ block: 'center' });
		this.progress.querySelector('[aria-current]').focus({ preventScroll: true });
	},

	wifi() {
		return this.mode === 'repeater' && checked('wz-same') ? { ssid: this.upstream.ssid, key: this.upstream.key, encryption: this.upstream.encryption }
			: { ssid: val('wz-ssid'), key: val('wz-key'), encryption: val('wz-enc') };
	},

	/* The unit checks everything again at the end. */
	validate() {
		const e = [], m = this.mode;
		if (this.step === 'network' && m === 'router') {
			const o = net.values();
			if (!/^(\d{1,3}\.){3}\d{1,3}$/.test(o.lan_ip)) e.push(WRONG.lan);
			if (o.proto === 'pppoe' && !(o.username && o.password)) e.push(WRONG.account);
			if (o.proto === 'static' && !(o.ipaddr && o.netmask && o.gateway)) e.push(WRONG.address);
		}
		if (this.step === 'network' && m === 'repeater') {
			if (!this.upstream) e.push(WRONG.upstream);
			else {
				this.upstream.key = val('wz-upkey');
				if (this.upstream.encryption !== 'none' && !keyOk(this.upstream.key)) e.push(WRONG.upstream_key);
			}
		}
		if (this.step === 'wifi') {
			const w = this.wifi();
			if (!ssidOk(w.ssid)) e.push(WRONG.ssid);
			if (![ 'psk2', 'sae-mixed', 'sae' ].includes(w.encryption)) e.push('上游 Wi-Fi 沒有使用 WPA2 或 WPA3。請關閉「和上游相同」，替這台另外設定密碼。');
			else if (!keyOk(w.key)) e.push(WRONG.key);
		}
		if (this.step === 'password') {
			const a = val('wz-pw');
			if (a || this.status.empty_password) {
				if (a.length < 8 || !a.trim()) e.push('管理密碼至少要 8 個字，而且不能全是空白。');
				else if (a !== val('wz-pw2')) e.push('兩次輸入的管理密碼不一樣。');
			}
		}
		return e;
	},

	advance() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		const list = this.steps(), at = list.indexOf(this.step);
		return this.step === 'confirm' ? this.apply() : this.move(list[at + 1]);
	},

	apply() {
		const m = this.mode, password = val('wz-pw');
		this.forward.disabled = this.back.disabled = true;
		/* The password first: from then on nobody else can finish the job. */
		return (password ? callPassword('root', password) : Promise.resolve(true)).then(ok => {
			if (!ok) throw new Error('管理密碼沒有變更');
			return callFinish(m, m === 'router' && net.autoWan(), m === 'router' ? net.values() : {}, m === 'mesh' ? {} : this.wifi(), m === 'repeater' ? this.upstream : {});
		}).then(r => {
			if (!rp.showErrors(this.errors, (r.errors || []).map(e => WRONG[e] || e)))
				return;
			ui.menu.flushCache();
			this.wait(r.address);
		}).catch(e => rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]))
			.finally(() => { this.forward.disabled = this.back.disabled = false; });
	},

	wait(address) {
		const m = this.mode, link = a => h('a', { 'href': `http://${a}/` }, `http://${a}/`);
		const name = `ap${this.status.number || 1}.lan`;
		ui.showModal('正在套用', [ h('p', { 'class': 'spinning' }, m === 'mesh' ? '正在重新開機，約 2 分鐘。' : '正在套用設定，約 30 秒。') ]);
		setTimeout(() => ui.showModal('設定完成', [
			m === 'mesh' ? h('p', {}, '請用網路線接到家裡的網路，再到主控的「EasyMesh」頁核准這台，這台的「EasyMesh」頁也要確認主控。')
				: h('p', {}, `請用「${this.wifi().ssid}」這個 Wi-Fi 名稱和你設定的密碼連線。`),
			m === 'ap' ? h('p', {}, '還沒接線的話，請用網路線接到家裡路由器的 LAN 孔。') : null,
			h('p', {}, '以後的管理頁：', ...(address ? [ link('openwrt.lan'), ' 或 ', link(address) ] : [ link(name), '。編號已經有人用時會往後加一。' ])),
			h('div', { 'class': 'right' }, h('button', { 'class': 'btn cbi-button cbi-button-apply', 'click': () => { location.href = `http://${address || name}/`; } }, '開啟管理頁'))
		].filter(x => x)), m === 'mesh' ? 120000 : 32000);
	},

	leave() {
		return rp.confirm('略過設定導覽', [ '這台會維持目前的狀態：Wi-Fi 用預設的名稱和密碼，也沒有管理密碼，附近的人可能連得進來。', '之後可以在「運作模式」頁重新開啟導覽。' ], '略過', true).then(ok => {
			if (ok)
				return callSkip().then(() => { ui.menu.flushCache(); location.href = L.url('admin/panel-map'); });
		});
	},

	choose(mode) {
		this.mode = mode;
		this.tiles.querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', b.dataset.mode === mode ? 'true' : 'false'));
		this.show('mode');
	},

	scan(button) {
		const band = val('wz-band');
		button.disabled = true;
		this.list.replaceChildren(h('p', { 'class': 'spinning' }, '正在搜尋附近的 Wi-Fi，約 6 秒。'));
		return fs.exec('/usr/sbin/repeater-link', [ 'scan', band ]).then(r => {
			if (r.code) throw new Error(r.stderr || `exit ${r.code}`);
			const best = {};
			JSON.parse(r.stdout).results.sort((a, b) => b.signal - a.signal).forEach(n => { best[n.ssid] = best[n.ssid] || n; });
			const nets = Object.values(best);
			this.list.replaceChildren(nets.length ? h('ul', { 'class': 'rp-nets' }, nets.map(n => h('li', {}, h('strong', {}, n.ssid), rp.signal(n.signal), h('span', { 'class': 'rp-ch' }, `頻道 ${n.channel}`),
				n.encryption === 'unsupported' ? h('span', { 'class': 'rp-none' }, '不支援這種加密')
					: h('button', { 'type': 'button', 'class': 'rp-btn', 'aria-label': `選擇 ${n.ssid}`, 'aria-pressed': 'false', 'click': ev => this.pick(n, band, ev.currentTarget) }, '選擇'))))
				: h('p', { 'class': 'rp-empty' }, '沒有找到 Wi-Fi，請靠近家裡的路由器再搜尋一次。'));
		}).catch(e => this.list.replaceChildren(h('p', { 'class': 'rp-empty' }, `搜尋失敗：${e.message}`)))
			.finally(() => { button.disabled = false; });
	},

	pick(n, band, button) {
		this.list.querySelectorAll('button').forEach(b => {
			b.textContent = b === button ? '已選擇' : '選擇';
			b.setAttribute('aria-pressed', b === button ? 'true' : 'false');
			b.parentNode.classList.toggle('is-picked', b === button);
		});
		this.upstream = { band, ssid: n.ssid, encryption: n.encryption, channel: String(n.channel), key: val('wz-upkey') };
		this.upkey.hidden = n.encryption === 'none';
		if (!this.upkey.hidden)
			document.getElementById('wz-upkey').focus();
	},

	render(s) {
		this.status = s;
		/* When the guide is used again later. */
		const own = s.setup ? {} : uci.sections('wireless', 'wifi-iface').find(i => i.mode === 'ap' && rp.first(i.network) === 'lan' && !/^(meshd_|pvlan)/.test(i['.name']) && !rp.on(i.disabled)) || {};
		const can = s.can || {}, modes = MODES.filter(m => (m[0] !== 'repeater' || can.repeater) && (m[0] !== 'mesh' || can.mesh));
		this.mode = s.setup ? 'router' : s.mode === 'router' ? 'router' : s.repeater && can.repeater ? 'repeater' : s.mesh.enabled && s.mesh.role === 'agent' && can.mesh ? 'mesh' : 'ap';
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.progress = h('ol', { 'class': 'rp-steps', 'aria-label': '進度' });
		this.review = h('div', {});
		this.list = h('div', { 'aria-live': 'polite' });
		this.tiles = h('div', { 'class': 'rp-tiles rp-choices', 'role': 'group', 'aria-label': '模式' }, modes.map(m =>
			h('button', { 'type': 'button', 'class': 'rp-tile', 'data-mode': m[0], 'aria-pressed': m[0] === this.mode ? 'true' : 'false', 'click': () => this.choose(m[0]) },
				rp.icon(m[1]), h('div', {}, h('strong', {}, m[2]), h('span', {}, m[3])))));

		const wired = s.lan && s.lan.address
			? h('p', {}, rp.state('good', `已經接到家裡的網路，這台的 IP 是 ${s.lan.address}。`))
			: h('p', {}, rp.state('wait', '還沒接到家裡的路由器。可以先完成設定，最後再接線。'));
		this.upkey = h('div', {}, rp.row('密碼', rp.password('wz-upkey', ''), '上面選的那個 Wi-Fi 的密碼。'));
		this.net = {
			router: h('div', {}, net.form(s)),
			ap: rp.section('ap', '接線', null, wired, h('p', {}, '用網路線把家裡路由器的 LAN 孔，接到這台的任何一個孔。IP 會由家裡的路由器分配，不需要其他設定。')),
			repeater: rp.section('repeater', '要連到哪個 Wi-Fi', '選擇家裡路由器的 Wi-Fi，這台會把它的訊號延伸出去。', h('div', { 'class': 'rp-form' },
				rp.row('使用頻段', h('div', { 'class': 'rp-inline' }, rp.select('wz-band', [ [ '5g', '5 GHz' ], [ '2g', '2.4 GHz' ] ], '5g'),
					h('button', { 'type': 'button', 'class': 'rp-btn', 'click': ev => this.scan(ev.currentTarget) }, '搜尋 Wi-Fi')), '5 GHz 比較快，2.4 GHz 傳得比較遠。')),
				this.list, h('div', { 'class': 'rp-form' }, this.upkey)),
			mesh: rp.section('mesh', '加入 EasyMesh', null, wired, h('p', {}, '第一次加入要用網路線接到家裡的網路。Wi-Fi 名稱和密碼會由主控提供，所以不用在這裡設定。'))
		};
		this.same = h('div', { 'class': 'rp-lead' }, rp.toggle('wz-same', true, '和上游相同的名稱與密碼', () => this.show('wifi')),
			h('p', { 'class': 'rp-hint' }, '走動時裝置會自己換到訊號較好的那一台。'));
		this.own = h('div', { 'class': 'rp-form' }, rp.row('名稱（SSID）', rp.input('wz-ssid', own.ssid, { 'maxlength': 32 })),
			rp.row('密碼', rp.password('wz-key', own.key), '8 到 63 個英文、數字或符號。'), rp.row('加密方式', rp.select('wz-enc', SECURITY, SECURITY.some(x => x[0] === own.encryption) ? own.encryption : 'psk2')));
		this.panels = {
			mode: rp.section('route', '這台要怎麼使用？', '不確定的話：直接接數據機選「路由器」，接在另一台路由器後面選「AP」。', this.tiles),
			network: h('div', {}, Object.values(this.net)),
			wifi: rp.section('wifi', '這台的 Wi-Fi', '2.4 GHz 和 5 GHz 會用相同的名稱，裝置會自己選頻段。', this.same, this.own),
			password: rp.section('key', '管理密碼', s.empty_password ? '登入這個管理頁用的密碼，和 Wi-Fi 密碼不同。沒有密碼的話，連上網路的人都能更改設定。' : '已經有管理密碼了，不想改就留空白。', h('div', { 'class': 'rp-form' },
				rp.row('新密碼', rp.password('wz-pw', ''), '至少 8 個字。忘記時，只能按住 Reset 鍵 5 秒以上還原成全新狀態。'), rp.row('再輸入一次', rp.password('wz-pw2', '')))),
			confirm: rp.section('status', '確認設定', null, this.review)
		};
		this.back = h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => { const l = this.steps(); this.move(l[l.indexOf(this.step) - 1]); } }, '上一步');
		this.forward = h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.advance() }, '下一步');
		this.skip = h('button', { 'type': 'button', 'class': 'rp-btn', 'click': () => this.leave() }, '略過');

		const page = rp.page(rp.title('setup', '設定導覽'), this.progress, this.errors, Object.values(this.panels),
			h('div', { 'class': 'rp-actions rp-wizard' }, this.back, this.skip, this.forward));
		page.classList.add('rp-setup');
		/* The fields are looked up by id, so wait until the page is attached. */
		requestAnimationFrame(() => this.show('mode'));
		return page;
	}
});
