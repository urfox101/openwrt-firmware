'use strict';
'require view';
'require uci';
'require ui';
'require rpc';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const NAME = 'mesh0';
/* Every node has to stay on the same channel, so neither "auto" nor DFS. */
const CHANNELS = { '2g': [ '1', '6', '11' ], '5g': [ '36', '40', '44', '48', '149', '153', '157', '161' ] };
const wireless = rpc.declare({ object: 'luci-rpc', method: 'getWirelessDevices', expect: { '': {} } });
const peers = rpc.declare({ object: 'iwinfo', method: 'assoclist', params: [ 'device' ], expect: { results: [] } });

const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ uci.load('wireless'), uci.load('network') ]).then(() => this.status());
	},

	/* null while the mesh interface is not running, else the nodes in reach. */
	status() {
		return L.resolveDefault(wireless(), {}).then(all => {
			const live = Object.values(all).flatMap(r => r.interfaces || []).find(i => i.section === NAME && i.ifname);
			return live ? L.resolveDefault(peers(live.ifname), []) : null;
		});
	},

	drawStatus(list) {
		this.state.replaceChildren(h('p', {}, rp.state(!list ? 'idle' : list.length ? 'good' : 'wait', !list ? 'Mesh 沒有運作。' : list.length ? `已連上 ${list.length} 台。` : 'Mesh 已啟動，還沒找到其他台。')),
			(list || []).map(p => h('p', { 'class': 'rp-hint' }, `${p.mac} `, rp.signal(p.signal))));
		if (list && !list.length)
			this.state.append(h('p', { 'class': 'rp-hint' }, '請確認每一台的 Mesh 名稱、密碼、頻段和頻道都相同。'));
	},

	radio(band) {
		return uci.sections('wireless', 'wifi-device').find(r => r.band === band);
	},

	drawChannels() {
		const band = val('m-band'), now = String((this.radio(band) || {}).channel || '');
		const list = CHANNELS[band];
		this.channel.replaceChildren(rp.select('m-ch', list.map(c => [ c, c ]), list.includes(now) ? now : list[0]));
	},

	validate() {
		const errors = [];
		if (!checked('m-on'))
			return errors;
		if (!this.radio(val('m-band')))
			errors.push('找不到這個頻段的無線網卡，請改選另一個頻段。');
		if (!val('m-id').trim() || new TextEncoder().encode(val('m-id')).length > 32)
			errors.push('Mesh 名稱要有 1 到 32 個位元組，一個中文字算 3 個。');
		if (!/^[\x20-\x7e]{8,63}$/.test(val('m-key')))
			errors.push('密碼要有 8 到 63 個英文、數字或符號。');
		return errors;
	},

	commit() {
		let n = 0;
		const put = (conf, sec, opt, v) => { if (rp.put(conf, sec, opt, v)) n++; };
		if (!checked('m-on')) {
			if (uci.get('wireless', NAME)) put('wireless', NAME, 'disabled', '1');
			return n;
		}
		const dev = this.radio(val('m-band'));
		if (!uci.get('wireless', NAME)) { uci.add('wireless', 'wifi-iface', NAME); n++; }
		put('wireless', NAME, 'device', dev['.name']);
		put('wireless', NAME, 'mode', 'mesh');
		put('wireless', NAME, 'network', 'lan');
		put('wireless', NAME, 'mesh_id', val('m-id'));
		put('wireless', NAME, 'encryption', 'sae');
		put('wireless', NAME, 'key', val('m-key'));
		put('wireless', NAME, 'mesh_fwding', '1');
		put('wireless', NAME, 'disabled', '0');
		put('wireless', dev['.name'], 'channel', val('m-ch'));
		if (rp.on(dev.disabled)) put('wireless', dev['.name'], 'disabled', '0');
		if (!dev.country) put('wireless', dev['.name'], 'country', 'TW');
		/* Cable and mesh may both lead to the same network. */
		const bridge = uci.sections('network', 'device').find(d => d.name === 'br-lan');
		if (bridge) put('network', bridge['.name'], 'stp', '1');
		return n;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		return rp.confirm('套用無線 Mesh', [
			'Wi-Fi 會中斷約 10 到 30 秒，裝置要重新連線。',
			checked('m-on') ? '請先讓兩台都接著網路線設定好，看到「已連上」後再拔掉其中一台的網路線。' : '關閉後，沒有接網路線的分享器會斷線。'
		], '套用', !checked('m-on')).then(ok => {
			if (!ok)
				return;
			if (!this.commit())
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return uci.save().then(() => ui.changes.apply(true))
				.catch(e => ui.addNotification(null, h('p', {}, `套用失敗：${e.message}`), 'error'));
		});
	},

	render(list) {
		const cur = uci.get('wireless', NAME) || {};
		const band = (cur.device && uci.get('wireless', cur.device, 'band')) || '5g';
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.state = h('div', { 'aria-live': 'polite' });
		this.channel = h('div', {}, rp.select('m-ch', [ [ '', '' ] ], ''));
		this.drawStatus(list);
		poll.add(() => this.status().then(x => this.drawStatus(x)).catch(() => {}), 5);

		const page = rp.page(rp.title('mesh', '無線 Mesh'), this.errors,
			rp.section('status', '目前狀態', null, this.state),
			rp.section('mesh', 'Mesh 設定', '用無線把多台分享器接成同一個網路（802.11s）。每一台都要支援 802.11s，並填相同的設定。', h('div', { 'class': 'rp-form' },
				rp.row('無線 Mesh', rp.toggle('m-on', cur.mode === 'mesh' && !rp.on(cur.disabled), '啟用')),
				rp.row('Mesh 名稱', rp.input('m-id', cur.mesh_id || 'home-mesh', { 'maxlength': 32 }), '只供分享器之間使用，不是手機要連的 Wi-Fi 名稱。'),
				rp.row('密碼', rp.password('m-key', cur.key), '8 到 63 個英文、數字或符號。'),
				rp.row('頻段', rp.select('m-band', [ [ '5g', '5 GHz' ], [ '2g', '2.4 GHz' ] ], band, () => this.drawChannels()), '5 GHz 比較快，2.4 GHz 傳得比較遠。'),
				rp.row('頻道', this.channel, '這個頻段的 Wi-Fi 也會改用這個頻道。'))),
			h('p', { 'class': 'rp-note' }, '已經接網路線的分享器不需要 Mesh。兩種同時開著時，流量可能會走比較慢的無線。'),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));
		requestAnimationFrame(() => this.drawChannels());
		return page;
	}
});
