'use strict';
'require view';
'require fs';
'require rpc';
'require uci';
'require ui';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const callHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });
const callReboot = rpc.declare({ object: 'system', method: 'reboot' });

const run = (path, ...args) => fs.exec(path, args).then(r => {
	try { return JSON.parse(r.stdout); }
	catch (e) { throw new Error(r.stderr || `exit ${r.code}`); }
});
const ctl = (...args) => run('/usr/sbin/meshd', 'ctl', ...args).then(r => {
	if (!r.ok) throw new Error(r.error || '沒有說明原因');
	return r;
});

const AGENT = {
	'searching': [ 'wait', '正在找主控。請確認主控已開啟 EasyMesh，而且兩台在同一個網路。' ],
	'waiting-for-confirmation': [ 'wait', '已找到主控，請在下面確認要加入哪一台。' ],
	'waiting-for-approval': [ 'wait', '已找到主控，等待核准。請到主控的這一頁按「核准」。' ],
	'waiting-for-settings': [ 'wait', '主控已核准，正在接收 Wi-Fi 設定。' ],
	'configured': [ 'good', '已加入，Wi-Fi 設定由主控管理。' ]
};
const UPLINK = {
	off: [ 'idle', '沒有使用' ],
	connecting: [ 'wait', '正在連線到主控' ],
	checking: [ 'wait', '已連上，正在確認不會形成迴圈' ],
	standby: [ 'good', '待命中。現在走網路線，拔掉後會自動改走 Wi-Fi' ],
	active: [ 'good', '使用中。這台正透過 Wi-Fi 連到主控' ],
	blocked: [ 'fail', '偵測到網路迴圈，已暫停，稍後會自動再試' ]
};

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ this.fetch(), L.resolveDefault(callHints(), {}), uci.load([ 'meshd', 'wireless' ]), L.resolveDefault(uci.load('routermode'), null) ]);
	},

	fetch() {
		return ctl('status').catch(e => ({ ok: false, error: e.message }));
	},

	refresh() {
		return this.fetch().then(s => this.draw(s));
	},

	act(button, title, lines, action, danger, ...args) {
		return rp.confirm(title, lines, action, danger).then(ok => {
			if (!ok) return;
			button.disabled = true;
			return ctl(...args).then(() => {
				if (args[0] === 'restore') {
					uci.unload('meshd');
					return uci.load('meshd').then(() => {
						const onBox = document.getElementById('em-on');
						if (onBox) onBox.checked = rp.on(uci.get('meshd', 'main', 'enabled'));
					});
				}
			}).then(() => this.refresh())
				.catch(e => ui.addNotification(null, h('p', {}, `沒有完成：${e.message}`), 'error'))
				.finally(() => { button.disabled = false; });
		});
	},

	button(label, onclick, cls) {
		return h('button', { 'type': 'button', 'class': `rp-btn ${cls || ''}`, 'click': ev => onclick(ev.currentTarget) }, label);
	},

	hostLabel(mac) {
		const host = rp.hostName(this.hints, mac);
		return host.name || host.ip || mac;
	},

	reboot(button) {
		return rp.confirm('重新開機', [ '這台的 Wi-Fi 和網路會中斷約 1 到 2 分鐘。' ], '重新開機', true).then(ok => {
			if (!ok) return;
			button.disabled = true;
			return callReboot().then(() => ui.showModal('正在重新開機', [ h('p', { 'class': 'spinning' }, '完成後會自動重新載入。') ]))
				.then(() => ui.awaitReconnect(location.host))
				.catch(e => ui.addNotification(null, h('p', {}, `重新開機失敗：${e.message}`), 'error'))
				.finally(() => { button.disabled = false; });
		});
	},

	drawStatus(s) {
		const lines = [];
		if (!s.ok) {
			lines.push(h('p', {}, rp.state('fail', `讀不到狀態：${s.error}`)));
		} else if (!s.enabled) {
			lines.push(h('p', {}, rp.state('idle', '關閉。這台是一般 AP。')));
		} else if (s.driver === 'restart-needed') {
			lines.push(h('p', {}, rp.state('wait', '要重新開機一次，EasyMesh 才會生效。')),
				h('div', { 'class': 'rp-actions' }, this.button('重新開機', b => this.reboot(b))));
		} else if (s.driver !== 'ready') {
			lines.push(h('p', {}, rp.state('fail', 'Wi-Fi 驅動還沒準備好。請在下面按「套用本頁面設定」。')));
		} else if (!s.running) {
			lines.push(h('p', {}, rp.state('fail', 'EasyMesh 服務沒有執行，請重新開機。')));
		} else if (s.role === 'controller') {
			const others = s.nodes.filter(n => !n.local && n.approved), waiting = s.nodes.filter(n => !n.approved).length;
			lines.push(h('p', {}, rp.state('good', `這台是主控，管理 ${others.length} 台節點，${others.filter(n => n.online).length} 台在線上。`)));
			if (waiting) lines.push(h('p', {}, rp.state('wait', `有 ${waiting} 台機器等待核准。`)));
		} else {
			const a = AGENT[(s.agent || {}).state] || [ 'fail', '狀態不明' ];
			lines.push(h('p', {}, rp.state(...a)));
			if (s.agent && s.agent.bound_to && !s.agent.reachable)
				lines.push(h('p', { 'class': 'rp-hint' }, '目前聯絡不到主控。Wi-Fi 會照原本的設定繼續運作。'));
		}
		if (s.ok) {
			const notes = (s.problems || []).concat(s.agent && s.agent.problem ? [ s.agent.problem ] : []);
			if (s.repeater) notes.push('中繼模式開著。請先關閉中繼模式，再使用 EasyMesh。');
			[ ...new Set(notes) ].forEach(t => lines.push(h('p', { 'class': 'rp-hint' }, t)));
			if (s.enabled && s.role === 'agent' && s.uplink.enabled) {
				const u = UPLINK[s.uplink.state] || UPLINK.off;
				lines.push(h('p', {}, '無線回程：', rp.state(...u)));
			}
		}
		this.status.replaceChildren(...lines);
	},

	node(n, names) {
		const tone = !n.approved ? 'wait' : n.online ? 'good' : 'fail';
		const text = n.local ? '主控（這台）' : !n.approved ? '等待核准' : !n.online ? '離線' : n.configured ? '運作中' : '正在設定';
		const link = n.local ? null : !n.uplink ? '未知' : `${n.wireless_uplink ? 'Wi-Fi' : '網路線'}，接到 ${names[n.uplink] || n.uplink}`;
		const facts = [ [ '位址', n.al_mac ], link && n.approved ? [ '連接方式', link ] : null,
			...n.radios.map(r => [ rp.bandName(r.band), `頻道 ${r.channel}，忙碌 ${Math.round(r.utilization / 2.55)}%` ]) ].filter(x => x);
		return h('div', { 'class': 'rp-section' },
			h('h3', {}, rp.icon(n.local ? 'router' : 'ap'), n.name || '沒有名稱'),
			h('p', {}, rp.state(tone, text)),
			n.note ? h('p', { 'class': 'rp-hint' }, n.note) : null,
			h('dl', { 'class': 'rp-facts' }, facts.map(f => [ h('dt', {}, f[0]), h('dd', {}, f[1]) ])),
			n.approved ? [ h('h4', {}, `已連線裝置：${n.clients.length} 台`),
				h('ul', { 'class': 'rp-clients' }, n.clients.slice().sort((a, b) => b.signal - a.signal).map(c =>
					h('li', {}, h('strong', {}, this.hostLabel(c.mac)), rp.signal(c.signal)))) ] : null,
			n.local ? null : h('div', { 'class': 'rp-actions' }, n.approved
				? this.button('移除', b => this.act(b, `移除 ${n.name || n.al_mac}`, [
					'之後不會再收到這台主控的設定。',
					'它仍然知道你的 Wi-Fi 密碼，也會繼續用同樣的名稱發送。如果機器已經不在你手上，請更換 Wi-Fi 密碼。' ], '移除', true, 'remove', n.al_mac))
				: this.button('核准', b => this.act(b, `核准 ${n.name || n.al_mac}`, [
					`位址：${n.al_mac}`,
					'核准後，它會拿到你的 Wi-Fi 名稱和密碼。請先在那台機器的這一頁，核對「這台的位址」相同。' ], '核准', false, 'approve', n.al_mac), 'rp-btn-main')));
	},

	drawControllers(s) {
		const found = s.ok && s.running && s.role === 'agent' && s.agent && s.agent.state === 'waiting-for-confirmation' ? s.agent.controllers || [] : [];
		this.controllers.hidden = !found.length;
		this.controllers.replaceChildren(...found.map(c => h('div', { 'class': 'rp-section' },
			h('h3', {}, rp.icon('router'), c.name || '找到的主控'),
			h('dl', { 'class': 'rp-facts' }, h('dt', {}, '位址'), h('dd', {}, c.al_mac)),
			h('p', { 'class': 'rp-hint' }, '請先打開主控的這一頁，確認「這台的位址」和上面相同。不是你的機器就不要加入。'),
			h('div', { 'class': 'rp-actions' }, this.button('加入這台主控', b => this.act(b, '加入這台主控', [
				`位址：${c.al_mac}`, '主控核准後，這台的 Wi-Fi 名稱和密碼會換成主控的。原本的設定會先備份。' ], '加入', false, 'join', c.al_mac), 'rp-btn-main')))));
	},

	drawNodes(s) {
		const show = s.ok && s.running && s.role === 'controller';
		this.nodes.hidden = !show;
		if (!show) return;
		const names = {};
		s.nodes.forEach(n => { names[n.al_mac] = n.name || n.al_mac; });
		const rank = n => n.local ? 0 : !n.approved ? 1 : 2;
		const cards = s.nodes.slice().sort((a, b) => rank(a) - rank(b) || names[a.al_mac].localeCompare(names[b.al_mac])).map(n => this.node(n, names));
		this.nodes.replaceChildren(...cards, s.nodes.length < 2
			? h('div', { 'class': 'rp-section' }, h('h3', {}, rp.icon('mesh'), '加入其他機器'), h('p', { 'class': 'rp-note' },
				'在另一台的這一頁啟用 EasyMesh，角色選「節點」，並用網路線接到同一個網路。先在那台確認加入這台主控，它出現在這裡之後再按「核准」，就會自動套用這台的 Wi-Fi 設定。')) : '');
	},

	drawSteering(s) {
		this.steering.hidden = !(s.ok && s.running && s.role === 'controller');
		if (this.steering.hidden) return;
		const g = s.steering, mode = g.enabled ? g.dry_run ? 'dry-run' : 'on' : 'off';
		if (document.activeElement !== this.mode) this.mode.value = mode;
		this.bands.querySelector('input').checked = !!g.band_steering;
		this.bandRow.hidden = mode === 'off';
		this.log.replaceChildren(g.log.length ? h('ul', { 'class': 'rp-clients' }, g.log.map(x => h('li', {},
			h('strong', {}, this.hostLabel(x.station)), h('span', {}, `${rp.duration(x.seconds_ago)}前`),
			h('span', { 'class': 'rp-link-info' }, x.result)))) : h('p', { 'class': 'rp-empty' }, '還沒有紀錄。'));
	},

	draw(s) {
		/* Do not take a button away from under the finger. */
		if (document.querySelector('.modal') && document.body.classList.contains('modal-overlay-active')) return;
		this.drawStatus(s);
		this.drawControllers(s);
		this.drawNodes(s);
		this.drawSteering(s);
		this.address.textContent = s.al_mac || '讀不到';
		this.leave.hidden = !(s.ok && s.agent && s.agent.bound_to);
	},

	validate() {
		const e = [];
		if (!checked('em-on')) return e;
		const rep = uci.get('wireless', 'repeater');
		if (rep && rep.mode === 'sta' && !rp.on(rep.disabled))
			e.push('中繼模式開著，不能同時使用。請先到「運作模式」的「中繼設定」關閉。');
		if (val('em-role') === 'agent' && uci.get('routermode', 'main', 'mode') === 'router')
			e.push('這台目前是路由器模式，只能當「主控」，不能當「節點」。若要當節點，請先到「運作模式」切回 AP 模式。');
		if (val('em-role') === 'controller' && checked('em-uplink')) {
			const dev = uci.sections('wireless', 'wifi-device').find(d => d.band === val('em-band')) || {};
			if (!(+dev.channel > 0) || (+dev.channel >= 52 && +dev.channel <= 144))
				e.push(`${rp.bandName(val('em-band'))} 要先設成固定頻道，無線回程才找得到這台。請到「Wi-Fi 設定」選一個頻道，5 GHz 請用 36 到 48 或 149 以上。`);
		}
		return e;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate())) return;
		const on = checked('em-on'), agent = val('em-role') === 'agent';
		return rp.confirm('套用 EasyMesh 設定', !on ? [ '這台會離開 Mesh，並維持目前的 Wi-Fi 名稱和密碼。', '如果它現在靠 Wi-Fi 連到主控，要接網路線才能再連到它。' ] : [
			agent ? '加入後，這台的 Wi-Fi 名稱和密碼會換成主控的。原本的設定會先備份，可以在本頁還原。' : '這台的 Wi-Fi 設定不會改變。',
			'第一次啟用要重新開機一次。', checked('em-uplink') ? '開啟無線回程時，Wi-Fi 會中斷約 10 到 30 秒。' : null ].filter(x => x), '套用', !on).then(ok => {
			if (!ok) return;
			return (on ? run('/usr/sbin/meshd-prepare', 'enable') : Promise.resolve({})).then(p => {
				if (p.state === 'refused' || p.state === 'unknown' || p.state === 'incomplete')
					throw new Error(p.message);
				let n = 0;
				const put = (s, o, v) => { if (rp.put('meshd', s, o, v)) n++; };
				put('main', 'enabled', on ? '1' : '0');
				put('main', 'role', val('em-role'));
				put('uplink', 'enabled', checked('em-uplink') ? '1' : '0');
				put('uplink', 'band', val('em-band'));
				if (!n) {
					ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
					return this.refresh();
				}
				return uci.save().then(() => ui.changes.apply(true));
			}).catch(e => ui.addNotification(null, h('p', {}, `沒有套用：${e.message}`), 'error'));
		});
	},

	uplinkHint() {
		const agent = val('em-role') === 'agent';
		document.getElementById('em-uplink-text').textContent = agent ? '沒有網路線時，用 Wi-Fi 連到主控' : '讓節點用 Wi-Fi 連到這台';
	},

	render(data) {
		const s = data[0], main = uci.get('meshd', 'main') || {}, up = uci.get('meshd', 'uplink') || {};
		this.hints = data[1];
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.status = h('div', { 'aria-live': 'polite' });
		this.nodes = h('div', {});
		this.controllers = h('div', {});
		this.address = h('span', {});
		this.log = h('div', {});
		this.mode = rp.select('em-steer', [ [ 'off', '關閉' ], [ 'dry-run', '只記錄，不移動裝置' ], [ 'on', '開啟' ] ], 'off', ev => {
			const wanted = ev.target.value;
			ctl('steering', wanted).then(() => this.refresh()).catch(e => ui.addNotification(null, h('p', {}, `沒有變更：${e.message}`), 'error'));
		});
		this.bands = rp.toggle('em-bands', false, '啟用', ev => {
			ctl('steering', `band_steering=${ev.target.checked ? 1 : 0}`).then(() => this.refresh()).catch(e => ui.addNotification(null, h('p', {}, `沒有變更：${e.message}`), 'error'));
		});
		this.bandRow = rp.row('頻段引導', this.bands, '兩個頻段要用同一個 Wi-Fi 名稱。靠近時請裝置改用 5 GHz，5 GHz 變弱時改用 2.4 GHz。裝置不支援或拒絕時不會強迫它。');
		this.steering = rp.section('antenna', '漫遊與頻段引導', '裝置離這台太遠、而別台訊號明顯更好時，請它換過去。建議先用「只記錄」觀察幾天。',
			h('div', { 'class': 'rp-form' }, rp.row('引導方式', this.mode, '改了立刻生效，不會中斷 Wi-Fi。'), this.bandRow), h('h4', {}, '最近的紀錄'), this.log);
		this.leave = h('span', {}, this.button('解除主控綁定', b => this.act(b, '解除主控綁定', [
			'解除後可以改加入另一台主控。無線回程會一起關閉。', '如果這台沒有接網路線，解除後就連不到它了。請先接上網路線。' ], '解除', true, 'forget-controller')));

		const role = main.role === 'agent' || (main.role !== 'controller' && s.role === 'agent' && rp.on(main.enabled)) ? 'agent' : 'controller';
		const uplink = rp.toggle('em-uplink', rp.on(up.enabled), h('span', { 'id': 'em-uplink-text' }));
		const page = rp.page(rp.title('mesh', 'EasyMesh'), this.errors,
			rp.section('status', '目前狀態', null, this.status),
			this.controllers,
			this.nodes,
			rp.section('setup', '設定', '幾台機器共用同一組 Wi-Fi 設定，由一台主控統一管理。', h('div', { 'class': 'rp-form' },
				rp.row('EasyMesh', rp.toggle('em-on', rp.on(main.enabled), '啟用')),
				rp.row('這台的角色', rp.select('em-role', [ [ 'controller', '主控' ], [ 'agent', '節點' ] ], role, () => this.uplinkHint()), '只能有一台主控，通常是最靠近主路由器的那台。其他都選節點。'),
				rp.row('無線回程', uplink, '主控和節點都要開。有網路線時會優先走網路線。'),
				rp.row('回程頻段', rp.select('em-band', [ [ '5g', '5 GHz' ], [ '2g', '2.4 GHz' ] ], up.band || '5g'), '主控和節點要選一樣的頻段。'),
				rp.row('這台的位址', this.address, '主控核准節點時，用來確認是不是這一台。'))),
			this.steering,
			rp.section('key', '安全須知', '這個協定不會驗證對方身分。只核准你自己的機器，也不要讓不信任的人用網路線或主要 Wi-Fi 連進來，因為惡意裝置假冒已核准的機器時，可能取得 Wi-Fi 密碼。訪客請用「客人 Wi-Fi」。'),
			rp.section('tools', '離開 Mesh', '還原成加入 Mesh 之前的 Wi-Fi 名稱和密碼，並關閉 EasyMesh。', h('div', { 'class': 'rp-actions' },
				this.button('還原原本的 Wi-Fi', b => this.act(b, '還原原本的 Wi-Fi', [ 'Wi-Fi 會中斷約 10 到 30 秒，名稱和密碼會變回加入之前的樣子。' ], '還原', true, 'restore'), 'rp-btn-danger'), this.leave)),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));
		this.draw(s);
		requestAnimationFrame(() => this.uplinkHint());
		poll.add(() => this.refresh(), 5);
		return page;
	}
});
