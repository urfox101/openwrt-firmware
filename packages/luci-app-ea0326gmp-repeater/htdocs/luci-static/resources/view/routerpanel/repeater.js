'use strict';
'require view';
'require fs';
'require uci';
'require ui';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const helper = (...args) => fs.exec('/usr/sbin/repeater-link', args).then(r => {
	if (r.code) throw new Error(r.stderr || `exit ${r.code}`);
	return JSON.parse(r.stdout);
});
const TONES = { off: 'idle', connecting: 'wait', checking: 'wait', wired: 'good', wireless: 'good' };
const STATES = {
	off: '關閉。目前是一般 AP，靠網路線上網。',
	connecting: '正在連線到上游 Wi-Fi。一直停在這裡的話，請檢查密碼和訊號。',
	checking: '上游 Wi-Fi 已連上，正在確認網路線的狀態，約 20 秒。',
	wired: '上游 Wi-Fi 已連上，待命中。現在走網路線，拔掉後會自動改走 Wi-Fi。',
	wireless: '中繼中。這台正透過 Wi-Fi 連到上游。',
	error: '設定的頻段不存在，請重新選擇上游 Wi-Fi。',
	stopped: '中繼服務沒有執行，請重新開機。'
};

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ L.resolveDefault(helper('status'), {}), uci.load('wireless'), L.resolveDefault(uci.load('meshd'), null), rp.modeTabs('repeater') ]);
	},

	device(band) {
		return (uci.sections('wireless', 'wifi-device').find(d => d.band === band) || {})['.name'];
	},

	scan(button) {
		const band = val('rep-band');
		button.disabled = true;
		this.list.replaceChildren(h('p', { 'class': 'spinning' }, '正在搜尋附近的 Wi-Fi，約 6 秒。'));
		return helper('scan', band).then(r => {
			const best = {};
			r.results.sort((a, b) => b.signal - a.signal).forEach(n => { best[n.ssid] = best[n.ssid] || n; });
			const nets = Object.values(best);
			this.list.replaceChildren(nets.length ? h('ul', { 'class': 'rp-nets' }, nets.map(n => h('li', {}, h('strong', {}, n.ssid), rp.signal(n.signal), h('span', { 'class': 'rp-ch' }, `頻道 ${n.channel}`),
				n.encryption === 'unsupported' ? h('span', { 'class': 'rp-none' }, '不支援這種加密')
					: h('button', { 'type': 'button', 'class': 'rp-btn', 'aria-label': `選擇 ${n.ssid}`, 'aria-pressed': 'false', 'click': ev => this.pick(n, ev.currentTarget) }, '選擇'))))
				: h('p', { 'class': 'rp-empty' }, '沒有找到 Wi-Fi，請靠近上游分享器再搜尋一次。'));
		}).catch(e => this.list.replaceChildren(h('p', { 'class': 'rp-empty' }, `搜尋失敗：${e.message}`)))
			.finally(() => { button.disabled = false; });
	},

	pick(n, button) {
		this.list.querySelectorAll('button').forEach(b => {
			b.textContent = b === button ? '已選擇' : '選擇';
			b.setAttribute('aria-pressed', b === button ? 'true' : 'false');
			b.parentNode.classList.toggle('is-picked', b === button);
		});
		document.getElementById('rep-ssid').value = n.ssid;
		document.getElementById('rep-enc').value = n.encryption;
		this.channel = { band: val('rep-band'), ssid: n.ssid, channel: String(n.channel) };
		/* Same name as one of our own networks: very likely the same password. */
		const own = uci.sections('wireless', 'wifi-iface').find(i => i.mode === 'ap' && i.ssid === n.ssid && i.key);
		if (own && !val('rep-key'))
			document.getElementById('rep-key').value = own.key;
		document.getElementById('rep-key').focus();
	},

	validate() {
		const e = [], enc = val('rep-enc'), band = val('rep-band');
		if (!checked('rep-on'))
			return e;
		if (rp.on(uci.get('meshd', 'main', 'enabled')))
			e.push('EasyMesh 開著，不能同時使用中繼模式。請先到「EasyMesh」關閉。');
		if (!this.device(band))
			e.push('找不到這個頻段的無線網卡，請改選另一個頻段。');
		if (!val('rep-ssid').trim() || new TextEncoder().encode(val('rep-ssid')).length > 32)
			e.push('請先搜尋並選擇上游 Wi-Fi。');
		if (![ 'sae-mixed', 'psk2', 'sae', 'psk', 'none' ].includes(enc))
			e.push('請選擇有效的加密方式。');
		if (enc !== 'none' && !/^[\x20-\x7e]{8,63}$/.test(val('rep-key')))
			e.push('上游 Wi-Fi 的密碼要有 8 到 63 個英文、數字或符號。');
		return e;
	},

	commit() {
		let n = 0;
		const put = (s, o, v) => { if (rp.put('wireless', s, o, v)) n++; };
		const cur = uci.get('wireless', 'repeater');
		if (!checked('rep-on')) {
			if (cur && !rp.on(cur.disabled))
				put('repeater', 'disabled', '1');
			return n;
		}
		if (!cur) {
			uci.add('wireless', 'wifi-iface', 'repeater');
			n++;
		}
		const band = val('rep-band'), dev = this.device(band), enc = val('rep-enc');
		/* No "network" option: repeater-link decides when this joins the LAN. */
		put('repeater', 'device', dev);
		put('repeater', 'mode', 'sta');
		put('repeater', 'ssid', val('rep-ssid'));
		put('repeater', 'encryption', enc);
		put('repeater', 'key', enc === 'none' ? null : val('rep-key'));
		put('repeater', 'disabled', '0');
		/* One radio has one channel, so our own Wi-Fi has to follow the upstream. */
		if (this.channel && this.channel.band === band && this.channel.ssid === val('rep-ssid'))
			put(dev, 'channel', this.channel.channel);
		if (checked('rep-same'))
			uci.sections('wireless', 'wifi-iface')
				.filter(i => (i.mode || 'ap') === 'ap' && rp.first(i.network) !== 'guest' && !i['.name'].startsWith('meshd_'))
				.forEach(i => {
					put(i['.name'], 'ssid', val('rep-ssid'));
					put(i['.name'], 'encryption', enc);
					put(i['.name'], 'key', enc === 'none' ? null : val('rep-key'));
				});
		return n;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		const on = checked('rep-on');
		return rp.confirm('套用中繼模式', [
			'Wi-Fi 會中斷約 10 到 30 秒，裝置要重新連線。',
			on ? '套用後先看這頁的狀態，顯示「待命中」再拔網路線。' : '關閉後要接網路線才能上網。',
			on && val('rep-enc') === 'none' && checked('rep-same') ? '上游沒有加密，這台的 Wi-Fi 也會變成不用密碼就能連。' : null
		].filter(x => x), '套用', !on).then(ok => {
			if (!ok)
				return;
			if (!this.commit())
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return uci.save().then(() => ui.changes.apply(true));
		});
	},

	drawStatus(s) {
		this.status.replaceChildren(h('p', {}, rp.state(TONES[s.state] || 'fail', STATES[s.state] || '讀不到狀態。')),
			s.ssid ? h('p', { 'class': 'rp-hint' }, `上游：${s.ssid}（${s.bssid}）`) : '');
	},

	render(data) {
		const s = data[0], cur = uci.get('wireless', 'repeater') || {};
		const band = cur.device ? uci.get('wireless', cur.device, 'band') : '5g';
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.status = h('div', { 'aria-live': 'polite' });
		this.list = h('div', {});
		this.drawStatus(s);
		poll.add(() => helper('status').then(x => this.drawStatus(x)).catch(() => {}), 5);

		return rp.page(rp.title('route', '運作模式'), data[3], this.errors,
			rp.section('repeater', '中繼狀態', null, this.status),
			rp.section('wifi', '上游 Wi-Fi', '選擇這台要連到哪個 Wi-Fi，它會把訊號延伸出去。', h('div', { 'class': 'rp-form' },
				rp.row('中繼模式', rp.toggle('rep-on', cur.mode === 'sta' && !rp.on(cur.disabled), '啟用')),
				rp.row('使用頻段', h('div', { 'class': 'rp-inline' },
					rp.select('rep-band', [ [ '5g', '5 GHz' ], [ '2g', '2.4 GHz' ] ], band),
					h('button', { 'type': 'button', 'class': 'rp-btn', 'click': ev => this.scan(ev.currentTarget) }, '搜尋 Wi-Fi')), '5 GHz 比較快，2.4 GHz 傳得比較遠。訊號最好在 -70 dBm 以上。')),
				this.list),
			rp.section('key', '上游的名稱與密碼', '在上面按「選擇」會自動填入名稱和加密方式。', h('div', { 'class': 'rp-form' },
				rp.row('名稱（SSID）', rp.input('rep-ssid', cur.ssid, { 'maxlength': 32 })),
				rp.row('加密方式', rp.select('rep-enc', [ [ 'sae-mixed', 'WPA2 / WPA3' ], [ 'psk2', 'WPA2' ], [ 'sae', 'WPA3' ], [ 'psk', 'WPA' ], [ 'none', '不加密' ] ], cur.encryption || 'psk2')),
				rp.row('密碼', rp.password('rep-key', cur.key)))),
			rp.section('antenna', '這台的 Wi-Fi', null, h('div', { 'class': 'rp-form' },
				rp.row('名稱與密碼', rp.toggle('rep-same', false, '改成和上游相同的名稱與密碼'), '不勾選就維持這台原本的名稱與密碼。'))),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')),
			rp.section('ap', '登入這台', `裝置連到這台的 Wi-Fi 後，中繼時固定開 http://${s.admin || '10.3.26.1'}/ 就能登入，不用查 IP。`));
	}
});
