'use strict';
'require view';
'require fs';
'require uci';
'require ui';
'require poll';
'require rpc';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const btn = (text, fn, extra, attrs) => h('button', Object.assign({ 'type': 'button', 'class': `rp-btn ${extra || ''}`, 'click': fn }, attrs || {}), text);
/* Programs answer with an exit code and say on stderr what is wrong. */
const run = (path, ...args) => fs.exec(path, args).then(r => {
	if (r.code) throw new Error((r.stderr || `exit ${r.code}`).trim());
	return r.stdout || '';
});
const CONF = 'mobile-net';
const callInterfaces = rpc.declare({ object: 'network.interface', method: 'dump', expect: { interface: [] } });
const WHY = {
	NO_DEVICE: '找不到網卡，請重新插拔。', MODEM_SILENT: '網卡沒有回應，請重新插拔。', NO_SIM: '沒有插入 SIM 卡。', BAD_SIM: 'SIM 卡無法使用。', SIM_NOT_READY: 'SIM 卡還沒有準備好，稍後會再試。',
	PIN_NEEDED: 'SIM 卡需要 PIN 碼，請在下面輸入。', PIN_WRONG: 'PIN 碼不正確。為了避免鎖卡，不會自動再試。',
	PIN_TRIES_LEFT: 'PIN 碼的剩餘次數太少，不再嘗試。請把 SIM 卡放進手機，輸入正確的 PIN 碼後再插回來。', PUK_NEEDED: 'SIM 卡已鎖住，請用手機輸入 PUK 碼解鎖。',
	ROAMING: '目前是漫遊網路。要使用的話請開啟漫遊，可能會產生高額費用。', NO_NETWORK: '找不到電信網路，請換個位置。', NETWORK_DENIED: '電信業者拒絕連線，請確認門號可以上網。',
	CONNECT_REFUSED: '無法建立連線，請確認 APN。', NO_ADDRESS: '沒有取得 IP 位址。', LOST: '連線中斷，正在重新連線。'
};

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ this.fetch(), uci.load(CONF) ]);
	},

	fetch() {
		return Promise.all([ run('/usr/sbin/mobile-net', 'detect').then(JSON.parse).catch(() => []), L.resolveDefault(callInterfaces(), []),
			fs.read('/var/run/mobile-net.json').then(JSON.parse).catch(() => null) ]).then(([ modems, interfaces, status ]) => ({ modems, interfaces, status }));
	},

	/* Returns false when nothing has to be changed. */
	async save(values) {
		const changed = Object.entries(values).filter(([ k, v ]) => rp.put(CONF, 'main', k, v)).length;
		if (!changed) return false;
		await uci.save();
		await ui.changes.apply(true);
		return true;
	},

	show({ modems, interfaces, status }) {
		const usable = modems.find(m => m.kind !== 'unknown'), on = rp.on(uci.get(CONF, 'main', 'enabled'));
		const mine = interfaces.filter(i => i.interface === 'mobile' || i.interface === 'mobile_4');
		const address = mine.flatMap(i => i['ipv4-address'] || []).map(a => a.address)[0];
		const error = mine.flatMap(i => i.errors || []).map(e => e.code)[0] || (status && status.state === 'failed' ? status.error : null);
		const dial = usable && usable.kind === 'mbim';
		const facts = [ [ '網卡', usable ? `${usable.name || usable.id}（${dial ? '由路由器撥號' : '網卡自己撥號'}）` : null ], [ 'IP 位址', on ? address : null ],
			[ '電信網路', on && dial && status && status.network ? `${status.network}${status.roaming ? '（漫遊）' : ''}` : null ] ].filter(f => f[1]);
		this.state.replaceChildren(
			h('p', {}, !modems.length ? rp.state('idle', '沒有插入網卡或手機') : !usable ? rp.state('fail', `不支援這個網卡：${modems[0].name || modems[0].id}（${modems[0].driver}）`) :
				!on ? rp.state('idle', '沒有啟用') : address ? rp.state('good', '已連線') : error ? rp.state('fail', WHY[error] || error) : rp.state('wait', '連線中')),
			facts.length ? h('dl', { 'class': 'rp-facts' }, facts.map(f => [ h('dt', {}, f[0]), h('dd', {}, f[1]) ])) : '',
			on && dial && status && status.signal != null ? h('p', {}, '訊號 ', rp.state(status.signal >= -85 ? 'good' : status.signal >= -101 ? 'wait' : 'fail', `${status.signal} dBm`)) : '');
	},

	async apply(ev) {
		const b = ev.currentTarget, v = id => el(id).value, errors = [], plain = /^[\x21-\x7e]{0,100}$/;
		if (!/^[A-Za-z0-9.-]{1,100}$/.test(v('mn-apn'))) errors.push('APN 只能用英文、數字、點和減號。');
		if (!/^(\d{4,8})?$/.test(v('mn-pin'))) errors.push('PIN 碼是 4 到 8 個數字，沒有就留空。');
		if (!plain.test(v('mn-user')) || !plain.test(v('mn-password'))) errors.push('帳號和密碼只能用英文、數字或符號。');
		if (!rp.showErrors(this.errors, errors)) return;
		if (el('mn-roaming').checked && !rp.on(uci.get(CONF, 'main', 'roaming')) && !await rp.confirm('開啟漫遊', [ '在國外使用可能會產生高額費用。' ], '開啟', true)) return;
		b.disabled = true;
		try {
			if (!await this.save({ enabled: el('mn-on').checked ? '1' : '0', apn: v('mn-apn'), pin: v('mn-pin'), auth: v('mn-auth'), user: v('mn-user'), password: v('mn-password'), roaming: el('mn-roaming').checked ? '1' : '0' }))
				ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
		} catch (e) {
			rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]);
		}
		b.disabled = false;
	},

	render([ state ]) {
		const get = k => uci.get(CONF, 'main', k);
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.state = h('div', { 'aria-live': 'polite' });
		this.show(state);
		poll.add(() => this.fetch().then(s => this.show(s)), 10);
		return rp.page(rp.title('antenna', '4G/5G 行動網路'), this.errors,
			rp.section('internet', '目前狀態', '支援自己撥號的網卡（例如華為 HiLink）、開啟 USB 網路共用的 Android 手機，以及 MBIM 網卡。', this.state,
				h('div', { 'class': 'rp-form' }, rp.row('行動網路', rp.toggle('mn-on', rp.on(get('enabled')), '啟用')))),
			rp.section('route', '主路由器也要設定', null, h('p', {}, '啟用後，這台會成為家裡的第二個閘道，但裝置仍然走主路由器。要在寬頻斷線時自動切換，主路由器要把這台的 IP 設成備援閘道。')),
			rp.section('key', 'SIM 卡與 APN', '只用於 MBIM 網卡。自己撥號的網卡和手機請在它們自己的設定頁修改。', h('div', { 'class': 'rp-form' },
				rp.row('APN', rp.input('mn-apn', get('apn') || 'internet', { 'spellcheck': 'false' }), '台灣的電信業者大多是 internet。'),
				rp.row('PIN 碼', rp.password('mn-pin', get('pin') || ''), '輸入錯誤只會試一次，避免鎖卡。'),
				rp.row('驗證方式', rp.select('mn-auth', [ [ 'none', '不需要' ], [ 'pap', 'PAP' ], [ 'chap', 'CHAP' ] ], get('auth') || 'none')),
				rp.row('帳號', rp.input('mn-user', get('user') || '', { 'spellcheck': 'false' }), '大多數門號不需要。'),
				rp.row('密碼', rp.password('mn-password', get('password') || '')),
				rp.row('漫遊', rp.toggle('mn-roaming', rp.on(get('roaming')), '允許在漫遊時連線')))),
			h('div', { 'class': 'rp-actions' }, btn('套用本頁面設定', ev => this.apply(ev), 'rp-btn-main')));
	}
});
