'use strict';
'require view';
'require rpc';
'require uci';
'require ui';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const call = (method, params) => rpc.declare({ object: 'luci.tailnet', method, params, expect: { '': {} } });
const callStatus = call('status'), callStart = call('start', [ 'lan', 'exit' ]), callStop = call('stop'), callLogout = call('logout');
const ADMIN = 'https://login.tailscale.com/admin/machines';
const STEPS = { install: '正在下載並安裝 Tailscale，大約需要一分鐘…', connect: '正在連線…' };
const ERRORS = {
	space: '剩餘空間不夠，安裝需要約 40 MB。', install: '安裝失敗，請確認這台能上網後再試一次。', service: 'Tailscale 沒有啟動，請重新開機後再試。',
	login: '拿不到登入連結，請確認這台能上網後再試一次。', connect: '設定沒有套用成功，請再試一次。', logout: '已停用，但沒有通知到 Tailscale。請到管理後台刪除這台。'
};
const outside = (href, text, main) => h('a', { 'class': main ? 'rp-btn rp-btn-go' : 'rp-btn', 'href': href, 'target': '_blank', 'rel': 'noopener noreferrer' }, text);

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ callStatus(), rp.vpnTabs('main'), L.resolveDefault(uci.load('routermode'), null) ]);
	},

	run(action) {
		return action.then(r => {
			if (!r.started) ui.addTimeLimitedNotification(null, h('p', {}, '上一個動作還在進行，請稍候。'), 4000, 'info');
			return this.refresh();
		}).catch(e => ui.addNotification(null, h('p', {}, `操作失敗：${e.message}`), 'error'));
	},

	start() {
		return this.run(callStart(document.getElementById('ts-lan').checked, document.getElementById('ts-exit').checked));
	},

	/* Settings somebody is just changing stay as they are. */
	refresh() {
		return callStatus().then(s => {
			const text = JSON.stringify(s);
			if (text === this.shown) return;
			const form = this.box.querySelector('.rp-form'), same = this.last && !this.last.step === !s.step && this.last.state === s.state && this.last.running === s.running;
			this.draw(s, same && form);
		});
	},

	settings(s) {
		const ap = uci.get('routermode', 'main', 'mode') === 'ap', wait = o => s.state === 'Running' && o && o.on && !o.approved ? '還沒有在管理後台核准，目前沒有作用。' : null;
		return h('div', { 'class': 'rp-form' },
			rp.row('連到家裡的設備', rp.toggle('ts-lan', s.lan && s.running ? s.lan.on : true, '啟用'), wait(s.lan) || `在外面可以用原本的 IP 連到家裡所有設備${s.net ? `（${s.net}）` : ''}。`),
			rp.row('從家裡上網', rp.toggle('ts-exit', !!(s.exit && s.exit.on), '啟用'), wait(s.exit) || `手機在外面可以選擇全部流量都經過家裡，連公共 Wi-Fi 時比較安全。${ap ? '這台是 AP，開啟後也能連到家裡的設備。' : ''}`));
	},

	draw(s, form) {
		this.shown = JSON.stringify(s); this.last = s;
		const button = (text, kind, click) => h('button', { 'type': 'button', 'class': `rp-btn ${kind}`, 'click': click }, text);
		const actions = (...b) => h('div', { 'class': 'rp-actions rp-inline' }, b);
		const live = s.running && s.state === 'Running', pending = s.lan && s.lan.on && !s.lan.approved || s.exit && s.exit.on && !s.exit.approved;
		const soon = s.expires && Date.parse(s.expires);
		const off = button('停用', '', () => rp.confirm('停用 Tailscale', [ '從外面會連不回來。如果你現在就是透過 Tailscale 連線，畫面會中斷。登入資料會保留，之後可以再啟用。' ], '停用', true).then(ok => ok && this.run(callStop())));
		const out = button('登出', 'rp-btn-danger', () => rp.confirm('登出 Tailscale', [ '這台會離開你的 Tailscale 網路並停用，下次要重新登入。' ], '登出', true).then(ok => ok && this.run(callLogout())));
		let body;
		if (s.step)
			body = h('p', { 'role': 'status' }, rp.state('wait', STEPS[s.step] || STEPS.connect));
		else if (live)
			body = [ h('p', {}, rp.state('good', '已連線'), h('span', { 'class': 'rp-hint' }, `　${s.name}　${s.ip || ''}　${s.tailnet || ''}`)),
				pending ? h('div', { 'class': 'rp-alert' }, h('p', {}, `還差一步：到管理後台找到「${s.name}」，在選單選「Edit route settings」，勾選要開放的項目並儲存。`), h('div', { 'class': 'rp-actions' }, outside(ADMIN, '開啟管理後台', true))) : null,
				form || this.settings(s), actions(button('套用設定', 'rp-btn-go', () => this.start()), off, out),
				soon > 0 ? h('p', { 'class': 'rp-hint' }, `登入到 ${new Date(soon).toLocaleDateString('zh-TW')} 到期，之後要重新登入。在管理後台對這台選「Disable key expiry」就不會到期。`) : null ];
		else if (s.running && s.login)
			body = [ h('p', {}, rp.state('wait', '等待登入')), h('p', {}, '按下面的按鈕，用你的 Google、Microsoft、Apple 或 GitHub 帳號登入 Tailscale，再把這台加進去。完成後這一頁會自動更新。'), actions(outside(s.login, '登入 Tailscale', true), off) ];
		else if (s.running && s.state === 'NeedsMachineAuth')
			body = [ h('p', {}, rp.state('wait', '等待核准')), h('p', {}, '你的 Tailscale 網路要求核准新裝置，請到管理後台核准這台。'), actions(outside(ADMIN, '開啟管理後台', true), off) ];
		else
			body = [ s.running ? h('p', {}, rp.state('idle', '還沒有登入')) : h('p', {}, rp.state('idle', '沒有啟用')), form || this.settings(s),
				s.small ? h('p', { 'class': 'rp-hint' }, '這台的記憶體比較少。主路由器也有這個功能的話，建議在主路由器啟用，全家只要一台就夠。') : null,
				actions(button(s.installed ? '啟用 Tailscale' : '安裝並啟用', 'rp-btn-go', () => this.start()), s.running ? off : null) ];
		this.box.replaceChildren(...[
			s.error ? h('div', { 'class': 'rp-alert', 'role': 'alert' }, h('p', {}, ERRORS[s.error] || ERRORS.connect)) : null,
			s.open ? h('div', { 'class': 'rp-alert' }, h('p', {}, [ '這台還沒有設定密碼。連上 Tailscale 後，你網路裡的任何裝置都能直接進來改設定，請先', h('a', { 'href': L.url('admin/system/admin/password') }, '設定密碼'), '。' ])) : null,
			rp.section('internet', '從外面連回家', '在手機和電腦安裝 Tailscale，登入同一個帳號就能連回家。不需要公開 IP，也不用設定連接埠轉送。', body),
			live ? rp.section('lan', '你的裝置', null, s.peers.length ? h('ul', { 'class': 'rp-clients' }, s.peers.map(p => h('li', {}, h('strong', {}, p.name), h('span', {}, rp.state(p.online ? 'good' : 'idle', p.online ? '在線上' : '離線')), h('span', { 'class': 'rp-hint' }, [ p.ip, p.os ].filter(x => x).join('　')))))
				: h('p', { 'class': 'rp-empty' }, '還沒有其他裝置。請在手機或電腦安裝 Tailscale，並登入同一個帳號。'), actions(outside('https://tailscale.com/download', '下載 App'), outside(ADMIN, '管理後台'))) : null
		].filter(x => x));
	},

	render(data) {
		this.box = h('div', {});
		this.draw(data[0]);
		poll.add(() => this.refresh(), 5);
		return rp.page(rp.title('vpn', 'VPN'), data[1], this.box);
	}
});
