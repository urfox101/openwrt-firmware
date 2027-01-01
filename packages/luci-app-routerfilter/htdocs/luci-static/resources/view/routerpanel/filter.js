'use strict';
'require view';
'require rpc';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const declare = (method, params) => rpc.declare({ object: 'luci.panelfilter', method, params, expect: { '': {} } });
const call = {
	status: declare('status'), domains: declare('domains'), lookup: declare('lookup', [ 'ip' ]),
	connect: declare('connect', [ 'url', 'password' ]), forget: declare('forget'),
	blocking: declare('blocking', [ 'on', 'seconds' ]), gravity: declare('gravity'),
	add: declare('domain_add', [ 'type', 'domain', 'sub' ]), remove: declare('domain_remove', [ 'type', 'kind', 'domain' ]),
	crowdsec: declare('crowdsec', [ 'enabled', 'ipv4', 'ipv6', 'log' ]), fallback: declare('fallback', [ 'on' ])
};
const WHY = {
	setup: '還沒有設定連線。', down: '連不上，請確認主機已開機，網址和連接埠正確。', password: '密碼不正確，請重新輸入。',
	totp: 'Pi-hole 開啟了兩步驟驗證，請改用「應用程式密碼」。', busy: 'Pi-hole 拒絕登入：嘗試太多次或連線數已滿，請過幾分鐘再試。',
	url: '網址格式不正確，例如 http://192.168.1.2:8000。', nopassword: '請輸入密碼。', domain: '網域格式不正確，例如 example.com。',
	exists: '這個網域已經在清單裡。', missing: '找不到這個項目，可能已經被刪除。', running: '清單正在更新。', ip: 'IP 位址格式不正確。',
	key: 'CrowdSec 不接受這台路由器的金鑰。', family: 'IPv4 和 IPv6 至少要開啟一個。', unused: '這台路由器的 DNS 沒有使用這台 Pi-hole。', store: '無法儲存設定。', start: '無法啟動服務。'
};
const number = n => Number(n || 0).toLocaleString('zh-TW');
const when = t => t ? new Date(t * 1000).toLocaleString('zh-TW', { month: 'numeric', day: 'numeric', hour: '2-digit', minute: '2-digit', hour12: false }) : '未知';
const wait = ms => new Promise(r => setTimeout(r, ms));
const btn = (text, fn, extra, attrs) => h('button', Object.assign({ 'type': 'button', 'class': `rp-btn ${extra || ''}`, 'click': fn }, attrs || {}), text);
const facts = rows => h('dl', { 'class': 'rp-facts' }, rows.map(r => [ h('dt', {}, r[0]), h('dd', {}, r[1]) ]));

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return call.status().catch(e => ({ failed: e.message }));
	},

	why(r) {
		return (WHY[r.error] || 'Pi-hole 或 CrowdSec 的回應無法辨識。') + (r.detail && r.error === 'answer' ? `（${r.detail}）` : '');
	},

	/* Runs one action with its button switched off, and shows what became of it. */
	async act(ev, run, pause) {
		const b = ev && ev.currentTarget;
		if (b) b.disabled = true;
		let good = false;
		try {
			const r = await run();
			good = rp.showErrors(this.errors, r.error ? [ this.why(r) ] : []);
			if (good && pause) await wait(pause);
			await this.refresh();
		} catch (e) {
			rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]);
		}
		if (b) b.disabled = false;
		return good;
	},

	async refresh() {
		this.show(await call.status());
	},

	async reloadRules() {
		const r = await call.domains().catch(e => ({ error: 'answer', detail: e.message }));
		this.rules.replaceChildren(r.error ? h('p', { 'class': 'rp-empty' }, this.why(r)) : r.rules.length ? h('ul', { 'class': 'rp-clients rp-rules' }, r.rules.map(d =>
			h('li', {}, h('strong', {}, d.name), h('span', {}, `${d.type === 'allow' ? '允許' : '封鎖'}${d.sub ? '，包含子網域' : d.kind === 'regex' ? '，正規表示式' : ''}${d.enabled ? '' : '，已停用'}`),
				btn('移除', async ev => {
					const b = ev.currentTarget;
					if (await rp.confirm('移除', [ `從${d.type === 'allow' ? '允許' : '封鎖'}清單移除「${d.name}」？` ], '移除', true))
						await this.act({ currentTarget: b }, () => call.remove(d.type, d.kind, d.domain)) && await this.reloadRules();
				}, 'rp-btn-small', { 'aria-label': `移除 ${d.name}` })))) : h('p', { 'class': 'rp-empty' }, '還沒有自訂的網域。'));
	},

	drawPihole(p) {
		const ready = !p.error, on = p.blocking === 'enabled', off = p.blocking === 'disabled';
		this.details.hidden = !ready;
		if (!ready) {
			this.pihole.replaceChildren(h('p', {}, rp.state(p.error === 'setup' ? 'idle' : 'fail', this.why(p))));
			return;
		}
		const left = p.timer > 0 ? p.timer >= 60 ? `${Math.ceil(p.timer / 60)} 分鐘` : `${p.timer} 秒` : null;
		const pause = (text, seconds) => btn(text, ev => this.act(ev, () => call.blocking(false, seconds)));
		this.pihole.replaceChildren(
			h('p', {}, on ? rp.state('good', '過濾中') : off ? rp.state('wait', left ? `已暫停，${left}後恢復` : '已關閉，不會自動恢復') : rp.state('fail', 'Pi-hole 沒有正常執行過濾')),
			facts([ [ '過去 24 小時查詢', `${number(p.total)} 次` ], [ '已攔截', `${number(p.blocked)} 次（${p.percent.toFixed(1)}%）` ], [ '過濾清單', `${number(p.list)} 個網域` ], [ '清單更新時間', when(p.updated) ] ]),
			p.update === 'failed' ? h('p', { 'class': 'rp-hint' }, '上次更新沒有完成，請到 Pi-hole 管理頁查看原因。') : '',
			h('div', { 'class': 'rp-inline' },
				on ? [ pause('暫停 5 分鐘', 300), pause('暫停 30 分鐘', 1800),
					btn('關閉過濾', async ev => {
						const b = ev.currentTarget;
						if (await rp.confirm('關閉過濾', [ '全家的廣告和惡意網站過濾都會停止，直到你再次開啟。' ], '關閉', true))
							return this.act({ currentTarget: b }, () => call.blocking(false, 0));
					}) ] : btn('恢復過濾', ev => this.act(ev, () => call.blocking(true, 0)), 'rp-btn-go'),
				btn(p.update === 'running' ? '清單更新中…' : '更新過濾清單', ev => this.act(ev, () => call.gravity(), 1500), '', p.update === 'running' ? { 'disabled': '' } : {}),
				h('a', { 'class': 'rp-btn', 'href': `${p.url}/admin/`, 'target': '_blank', 'rel': 'noopener noreferrer' }, '開啟 Pi-hole 管理頁')));
		this.top.replaceChildren(p.top.length ? h('ul', { 'class': 'rp-clients' }, p.top.map(d => h('li', {}, h('strong', {}, d.domain), h('span', {}, `${number(d.count)} 次`)))) : h('p', { 'class': 'rp-empty' }, '目前沒有資料。'));
	},

	drawDns(d) {
		this.dnsSection.hidden = !d;
		if (!d) return;
		this.dns.replaceChildren(!d.used ? h('p', {}, rp.state('wait', '這台路由器的 DNS 沒有使用這台 Pi-hole，所以上面的過濾不會作用在家裡的裝置。')) :
			h('p', {}, !d.answers ? rp.state('fail', d.spare.length ? 'Pi-hole 的 DNS 沒有回應，目前由備用 DNS 回答，不會過濾。' : 'Pi-hole 的 DNS 沒有回應，家裡的裝置無法查詢網址。') :
				d.spare.length && !(d.first && d.strict) ? rp.state('wait', 'Pi-hole 正常，但部分查詢可能直接送到備用 DNS，不會過濾。') : rp.state('good', 'Pi-hole 的 DNS 正常回應')),
			d.spare.length && d.used ? h('p', { 'class': 'rp-hint' }, `備用 DNS：${d.spare.join('、')}`) : '');
		this.fallbackRow.hidden = !d.used;
		el('pf-fallback').checked = d.spare.length > 0;
	},

	drawCrowdsec(c) {
		this.crowdSection.hidden = !c;
		if (!c) return;
		const server = { ok: null, down: '連不上 CrowdSec 主機，封鎖名單不會更新。', key: WHY.key }[c.server];
		this.crowd.replaceChildren(
			h('p', {}, !c.enabled ? rp.state('idle', '防護已關閉') : !c.running ? rp.state('fail', '防護沒有執行') : server !== null ? rp.state('fail', server || 'CrowdSec 主機的回應無法辨識。') :
				c.listed4 + c.listed6 ? rp.state('good', '防護中') : rp.state('wait', '正在載入封鎖名單')),
			facts([ [ '封鎖中的 IPv4', `${number(c.listed4)} 個` ], [ '封鎖中的 IPv6', `${number(c.listed6)} 個` ], [ '啟動後擋下', `${number(c.dropped)} 個封包` ] ]));
		/* Do not undo what somebody is about to save. */
		if (!this.touched)
			[ 'enabled', 'ipv4', 'ipv6', 'log' ].forEach(k => { el(`pf-cs-${k}`).checked = c[k]; });
	},

	show(s) {
		this.drawPihole(s.pihole); this.drawDns(s.dns); this.drawCrowdsec(s.crowdsec);
		if (!s.pihole.error && !this.loaded) {
			this.loaded = true;
			this.reloadRules();
		}
		this.forget.hidden = s.pihole.error === 'setup';
	},

	async connect(ev) {
		this.loaded = false;
		if (await this.act(ev, () => call.connect(el('pf-url').value.trim(), el('pf-password').value)))
			el('pf-password').value = '';
	},

	async addRule(ev, type) {
		const domain = el('pf-domain').value.trim().toLowerCase().replace(/^https?:\/\//, '').replace(/[/:?#].*$/, '');
		if (await this.act(ev, () => call.add(type, domain, el('pf-sub').checked))) {
			el('pf-domain').value = '';
			await this.reloadRules();
		}
	},

	async find(ev) {
		const b = ev.currentTarget, ip = el('pf-ip').value.trim();
		b.disabled = true;
		const r = await call.lookup(ip).catch(e => ({ error: 'answer', detail: e.message }));
		b.disabled = false;
		this.found.replaceChildren(r.error ? rp.state('fail', this.why(r)) : !r.decisions.length ? rp.state('good', `${r.ip} 沒有被封鎖`) :
			h('div', {}, rp.state('wait', `${r.ip} 已被封鎖`), h('ul', { 'class': 'rp-clients' }, r.decisions.map(d => h('li', {}, h('strong', {}, d.scenario), h('span', {}, `來源 ${d.origin}，剩餘 ${String(d.duration).replace(/\.\d+s$/, 's')}`))))));
	},

	async saveCrowdsec(ev) {
		const b = ev.currentTarget, v = k => el(`pf-cs-${k}`).checked;
		if (!v('enabled') && !await rp.confirm('關閉防護', [ '已知的惡意 IP 將不再被擋下。' ], '關閉', true))
			return;
		/* The bouncer fetches its whole list again after the restart. */
		if (await this.act({ currentTarget: b }, () => call.crowdsec(v('enabled'), v('ipv4'), v('ipv6'), v('log')), 6000)) {
			this.touched = false;
			await this.refresh();
		}
	},

	async setFallback(ev) {
		const box = ev.target, on = box.checked;
		if (!await rp.confirm(on ? '使用備用 DNS' : '只使用 Pi-hole', on ? [ 'Pi-hole 沒有回應時仍可上網，但這段時間不會過濾。' ] : [ 'Pi-hole 主機關機或故障時，全家都會無法開啟網站。', '變更時 DNS 會中斷幾秒。' ], '套用', !on)) {
			box.checked = !on;
			return;
		}
		box.disabled = true;
		await this.act(null, () => call.fallback(on), 3000);
		box.disabled = false;
	},

	render(s) {
		if (s.failed)
			return rp.page(rp.title('firewall', '安全與過濾'), h('div', { 'class': 'rp-alert', 'role': 'alert' }, h('p', {}, `無法讀取狀態：${s.failed}`)));
		const box = () => h('div', { 'aria-live': 'polite' }), touch = () => { this.touched = true; };
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.pihole = box(); this.top = h('div'); this.rules = h('div'); this.dns = box(); this.crowd = box(); this.found = box();
		this.fallbackRow = h('div', { 'class': 'rp-form' }, rp.row('備用 DNS', rp.toggle('pf-fallback', false, 'Pi-hole 沒有回應時改用公共 DNS', ev => this.setFallback(ev)), '改用公共 DNS 時可以繼續上網，但不會過濾廣告。'));
		this.dnsSection = rp.section('internet', 'DNS', null, this.dns, this.fallbackRow);
		this.forget = btn('移除連線', async ev => {
			const b = ev.currentTarget;
			if (await rp.confirm('移除連線', [ '會刪除存在路由器上的 Pi-hole 密碼。Pi-hole 本身會繼續過濾。' ], '移除', true)) {
				this.loaded = false;
				await this.act({ currentTarget: b }, () => call.forget());
			}
		}, 'rp-btn-danger');
		this.details = h('div', {},
			rp.section('status', '最常攔截', '過去 24 小時被擋下最多次的網域。', this.top),
			rp.section('adblock', '自訂網域', '網站被誤擋時加到允許清單；想擋的網站加到封鎖清單。', this.rules, h('div', { 'class': 'rp-form' },
				rp.row('網域', rp.input('pf-domain', '', { 'placeholder': 'example.com', 'spellcheck': 'false' })),
				rp.row('範圍', rp.toggle('pf-sub', true, '包含所有子網域'))),
				h('div', { 'class': 'rp-actions rp-inline' }, btn('允許', ev => this.addRule(ev, 'allow'), 'rp-btn-go'), btn('封鎖', ev => this.addRule(ev, 'deny')))));
		this.crowdSection = rp.section('firewall', 'CrowdSec', '擋下從網際網路連進來的已知惡意 IP。', this.crowd,
			h('div', { 'class': 'rp-form' },
				rp.row('防護', rp.toggle('pf-cs-enabled', false, '啟用', touch)),
				rp.row('IPv4', rp.toggle('pf-cs-ipv4', false, '封鎖', touch)), rp.row('IPv6', rp.toggle('pf-cs-ipv6', false, '封鎖', touch)),
				rp.row('紀錄', rp.toggle('pf-cs-log', false, '把擋下的連線寫入系統紀錄', touch))),
			h('div', { 'class': 'rp-actions' }, btn('套用', ev => this.saveCrowdsec(ev))),
			h('h4', {}, '查詢 IP'), h('div', { 'class': 'rp-inline' }, rp.input('pf-ip', '', { 'placeholder': '203.0.113.5', 'aria-label': '要查詢的 IP', 'spellcheck': 'false' }), btn('查詢', ev => this.find(ev))), this.found);
		const page = rp.page(rp.title('firewall', '安全與過濾'), this.errors,
			rp.section('adblock', 'Pi-hole', '過濾廣告、追蹤和惡意網站。', this.pihole), this.details, this.crowdSection, this.dnsSection,
			rp.section('key', 'Pi-hole 連線', '密碼只存在這台路由器，不會再顯示出來。', h('div', { 'class': 'rp-form' },
				rp.row('網址', rp.input('pf-url', s.pihole.url, { 'placeholder': 'http://192.168.1.2:8000', 'spellcheck': 'false' })),
				rp.row('密碼', rp.password('pf-password', ''), '建議使用應用程式密碼：在 Pi-hole 的 Settings → Web interface / API 切換到 Expert 模式後產生。網址不變時可以留空。')),
				h('div', { 'class': 'rp-actions rp-inline' }, btn('測試並儲存', ev => this.connect(ev), 'rp-btn-go'), this.forget)));
		/* The fields are looked up by id, so the page has to be in place first. */
		requestAnimationFrame(() => this.show(s));
		poll.add(() => this.refresh().catch(() => {}), 30);
		return page;
	}
});
