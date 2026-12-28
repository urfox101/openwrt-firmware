'use strict';
'require view';
'require fs';
'require uci';
'require routerpanel.common as rp';

/* The channel analysis of LuCI scans with iwinfo, which crashes the mt_wifi driver. */
const h = rp.h;
/* Channels to choose from. On 5 GHz networks are 80 MHz wide, so each block counts as one. */
const CHOICES = {
	'2g': [ [ 1 ], [ 6 ], [ 11 ] ],
	'5g': [ [ 36, 40, 44, 48 ], [ 52, 56, 60, 64 ], [ 100, 104, 108, 112 ], [ 116, 120, 124, 128 ], [ 149, 153, 157, 161 ] ]
};
const isDfs = block => block[0] >= 52 && block[0] <= 144;

/* How much of a network with this channel falls on ours, 0 to 1. */
function overlap(band, block, n) {
	if (band === '5g')
		return block.includes(n.channel) ? 1 : 0;
	const second = { ABOVE: 4, BELOW: -4 }[n.ext];
	return Math.max(...[ n.channel, second ? n.channel + second : n.channel ].map(c => Math.max(0, 1 - Math.abs(c - block[0]) / 5)));
}

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	async load() {
		const [ wireless ] = await Promise.all([ rp.callWireless(), uci.load('wireless') ]);
		return rp.radios(wireless).filter(r => r.mtwifi && CHOICES[r.band]);
	},

	/* Load 0 is an empty channel, 100 is one strong network right on it. */
	rate(band, nets) {
		return CHOICES[band].map(block => {
			const near = nets.filter(n => overlap(band, block, n) > 0);
			return {
				block: block, count: near.length, best: near.length ? Math.max(...near.map(n => n.signal)) : null,
				load: near.reduce((sum, n) => sum + overlap(band, block, n) * Math.min(Math.max((n.signal + 95) / 45, 0.05), 1) * 100, 0)
			};
		});
	},

	/* The present channel stays unless another one is clearly better. */
	advise(band, rates, channel) {
		const usable = rates.filter(r => !isDfs(r.block));
		const best = usable.reduce((a, b) => b.load < a.load ? b : a);
		const now = rates.find(r => r.block.includes(channel));
		return now && now.load <= best.load + 25 ? null : best.block[0];
	},

	async scan(r) {
		const res = await fs.exec('/usr/sbin/wifi-survey', [ r.band ]);
		if (res.code)
			throw new Error(res.stderr || `exit ${res.code}`);
		return JSON.parse(res.stdout).results;
	},

	draw(r, nets) {
		const channel = +r.info.channel || +r.dev.channel || null;
		const rates = this.rate(r.band, nets), advice = this.advise(r.band, rates, channel);
		const level = load => load < 40 ? [ 'good', '空閒' ] : load < 120 ? [ 'wait', '普通' ] : [ 'fail', '擁擠' ];
		nets.sort((a, b) => b.signal - a.signal);
		return [
			h('p', {}, !nets.length ? rp.state('good', '附近沒有其他 Wi-Fi，現在的頻道就可以。')
				: advice ? rp.state('wait', `建議改用頻道 ${advice}。`) : rp.state('good', `目前的頻道 ${channel} 已經合適，不用更換。`)),
			h('div', { 'class': 'rp-scroll' }, h('table', { 'class': 'rp-bands' },
				h('thead', {}, h('tr', {}, [ '頻道', '擁擠程度', '網路數', '最強訊號' ].map(t => h('th', { 'scope': 'col' }, t)))),
				h('tbody', {}, rates.map(x => {
					const l = level(x.load), name = x.block.length > 1 ? `${x.block[0]} 到 ${x.block[x.block.length - 1]}` : String(x.block[0]);
					return h('tr', {}, h('th', { 'scope': 'row' }, name + (x.block.includes(channel) ? '（使用中）' : isDfs(x.block) ? '（DFS）' : '')),
						h('td', {}, rp.state(l[0], l[1])), h('td', {}, String(x.count)), h('td', {}, x.best == null ? '－' : `${x.best} dBm`));
				})))),
			nets.length ? h('details', {}, h('summary', {}, `附近的 ${nets.length} 個 Wi-Fi`),
				h('ul', { 'class': 'rp-nets' }, nets.map(n => h('li', {}, h('strong', {}, n.ssid || '（隱藏名稱）'), rp.signal(n.signal),
					h('span', { 'class': 'rp-ch' }, `頻道 ${n.channel}`), h('span', { 'class': 'rp-none' }, n.bssid))))) : null
		];
	},

	async run() {
		this.button.disabled = true;
		/* One radio after the other, so that a device can stay on the second one. */
		for (const r of this.radios) {
			const box = this.boxes[r.name];
			box.replaceChildren(h('p', { 'class': 'spinning' }, '正在掃描，約 6 秒。'));
			try {
				box.replaceChildren(...h('div', {}, this.draw(r, await this.scan(r))).childNodes);
			} catch (e) {
				box.replaceChildren(h('p', {}, rp.state('fail', `掃描失敗：${e.message}`)));
			}
		}
		this.button.disabled = false;
		this.button.textContent = '重新掃描';
	},

	render(radios) {
		this.radios = radios.filter(r => r.up);
		this.boxes = {};
		this.button = h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.run() }, '開始掃描');
		if (!this.radios.length)
			return rp.page(rp.title('spectrum', '頻道分析'), h('p', { 'class': 'rp-empty' }, 'Wi-Fi 沒有開啟，無法掃描。請先到「Wi-Fi 設定」啟用。'));
		return rp.page(rp.title('spectrum', '頻道分析'),
			h('p', { 'class': 'rp-note' }, '看附近的 Wi-Fi 用了哪些頻道。掃描時 Wi-Fi 會短暫變慢，不會改變任何設定。'),
			this.radios.map(r => rp.section('wifi', rp.bandName(r.band), null,
				this.boxes[r.name] = h('div', { 'aria-live': 'polite' }, h('p', { 'class': 'rp-empty' }, '還沒有掃描。')))),
			h('p', { 'class': 'rp-hint' }, 'DFS 頻道要先偵測雷達才能使用，所以不列入建議。要換頻道請到',
				h('a', { 'href': L.url('admin/panel-wifi') }, 'Wi-Fi 設定'), '。'),
			h('div', { 'class': 'rp-actions' }, this.button));
	}
});
