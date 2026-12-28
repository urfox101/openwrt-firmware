'use strict';
'require view';
'require rpc';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const callState = rpc.declare({ object: 'luci.adblock-fast', method: 'getInitStatus', params: [ 'name' ], expect: { 'adblock-fast': {} } });
const callServices = rpc.declare({ object: 'luci.routermode', method: 'services', params: [ 'names' ], expect: { '': {} } });

/* Names of the lists as adblock-fast ships them. */
const LEVELS = [
	[ 'light', '輕量：擋最常見的廣告，幾乎不會誤擋', [ 'AdAway - Hosts' ] ],
	[ 'normal', '標準：廣告和追蹤器（建議）', [ 'AdAway - Hosts', '1Hosts - Lite', 'Yoyo.org - Hosts', 'AdguardTeam - CNAME Ads' ] ],
	[ 'strong', '嚴格：擋得最多，少數網站可能不正常', [ 'Hagezi - Pro' ] ]
];
const EXTRA = [ [ 'ad-danger', 'CERT Polska - Dangerous Websites', '詐騙與釣魚網站', '波蘭 CERT 的清單，以歐洲的網站為主。' ], [ 'ad-coin', 'Hoshsadiq - NoCoin Adblock List', '挖礦網頁', '擋掉偷用你電腦挖礦的網頁。' ] ];
const DOH = [ [ 'https://cloudflare-dns.com/dns-query', 'Cloudflare', '1.1.1.1,1.0.0.1' ], [ 'https://dns.google/dns-query', 'Google', '8.8.8.8,8.8.4.4' ], [ 'https://dns.quad9.net/dns-query', 'Quad9（另外擋惡意網站）', '9.9.9.9,149.112.112.112' ] ];
const domains = text => Array.from(new Set(text.toLowerCase().split(/[\s,]+/).filter(x => x).map(x => x.replace(/^https?:\/\//, '').replace(/[/:].*$/, ''))));
const good = x => /^([a-z0-9_]([a-z0-9_-]{0,61}[a-z0-9_])?\.)+[a-z][a-z0-9-]{0,61}[a-z0-9]$/.test(x);

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ L.resolveDefault(callState('adblock-fast'), {}), uci.load([ 'adblock-fast', 'routermode' ]), L.resolveDefault(uci.load('https-dns-proxy'), null) ]);
	},

	lists() {
		return uci.sections('adblock-fast', 'file_url');
	},

	commit() {
		let adChanged = false, dohChanged = false;
		const main = 'config', set = (c, s, o, v) => {
			const old = uci.get(c, s, o), next = Array.isArray(v) ? (v.length ? v : null) : v;
			if (JSON.stringify(Array.isArray(next) ? L.toArray(old) : old ?? null) === JSON.stringify(next)) return false;
			next == null ? uci.unset(c, s, o) : uci.set(c, s, o, next);
			return true;
		};
		const on = el('ad-on').checked, level = LEVELS.find(l => l[0] === el('ad-level').value);
		if (set('adblock-fast', main, 'enabled', on ? '1' : '0')) adChanged = true;
		if (level)
			this.lists().forEach(s => {
				const extra = EXTRA.find(x => x[1] === s.name);
				/* Lists somebody added on the full page are left alone. */
				if (extra) { if (set('adblock-fast', s['.name'], 'enabled', el(extra[0]).checked ? '1' : '0')) adChanged = true; }
				else if (LEVELS.some(l => l[2].includes(s.name))) { if (set('adblock-fast', s['.name'], 'enabled', level[2].includes(s.name) ? '1' : '0')) adChanged = true; }
			});
		if (set('adblock-fast', main, 'allowed_domain', domains(el('ad-allow').value))) adChanged = true;
		if (set('adblock-fast', main, 'blocked_domain', domains(el('ad-block').value))) adChanged = true;

		if (el('ad-doh')) {
			const doh = el('ad-doh').checked, p = DOH.find(d => d[0] === el('ad-resolver').value), all = uci.sections('https-dns-proxy', 'https-dns-proxy');
			dohChanged = set('routermode', 'main', 'doh', doh ? '1' : '0');
			if (doh && p && all.length) {
				/* One process is enough, and each takes about 7 MB. */
				all.slice(1).forEach(s => { uci.remove('https-dns-proxy', s['.name']); dohChanged = true; });
				if (set('https-dns-proxy', all[0]['.name'], 'resolver_url', p[0])) dohChanged = true;
				if (set('https-dns-proxy', all[0]['.name'], 'bootstrap_dns', p[2])) dohChanged = true;
				if (set('https-dns-proxy', 'config', 'dnsmasq_config_update', '*')) dohChanged = true;
			}
		}
		const targets = [];
		if (adChanged) targets.push('adblock-fast');
		if (dohChanged) targets.push('https-dns-proxy');
		return targets;
	},

	apply() {
		const e = [], odd = domains(el('ad-allow').value).concat(domains(el('ad-block').value)).filter(x => !good(x));
		if (odd.length) e.push(`看不懂這些網址：${odd.join('、')}`);
		if (!rp.showErrors(this.errors, e)) return;
		const targets = this.commit();
		return uci.save().then(() => uci.changes()).then(c => {
			if (!Object.keys(c || {}).length)
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			const onApplied = targets.length ? () => callServices(targets) : null;
			if (onApplied) document.addEventListener('uci-applied', onApplied, { once: true });
			/* LuCI's apply() returns nothing; the event tells when it is done. */
			ui.changes.apply(true);
		});
	},

	present(s) {
		if (!rp.on(uci.get('adblock-fast', 'config', 'enabled')))
			return h('p', {}, rp.state('idle', '沒有啟用。'));
		if (s.entries > 0)
			return h('p', {}, rp.state('good', `使用中，正在擋 ${Number(s.entries).toLocaleString('zh-TW')} 個廣告網域。`));
		if (/^status(Download|Processing|Starting|Restarting|ForceReloading|Reloading)/i.test(s.status || ''))
			return h('p', {}, rp.state('wait', '正在下載清單，約 1 分鐘。'));
		return [ h('p', {}, rp.state('wait', '還沒有載入清單。')), h('p', { 'class': 'rp-hint' }, '剛套用時需要約 1 分鐘下載。一直沒有完成的話，請確認能上網，再套用一次。') ];
	},

	render(data) {
		const enabled = this.lists().filter(s => rp.on(s.enabled ?? '1')).map(s => s.name);
		const level = LEVELS.slice().reverse().find(l => l[2].every(n => enabled.includes(n)));
		const own = !level && enabled.length > 0;
		const all = uci.sections('https-dns-proxy', 'https-dns-proxy'), doh = rp.on(uci.get('routermode', 'main', 'doh'));
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		const resolver = rp.row('服務商', rp.select('ad-resolver', DOH.map(d => [ d[0], d[1] ]), (all[0] || {}).resolver_url || DOH[0][0]));
		resolver.hidden = !doh;
		return rp.page(rp.title('adblock', '廣告阻擋'), this.errors,
			rp.section('status', '目前狀態', null, h('div', { 'aria-live': 'polite' }, this.present(data[0]))),
			rp.section('adblock', '擋廣告', '家裡所有裝置都會生效，不用安裝任何 App。', h('div', { 'class': 'rp-form' },
				rp.row('廣告阻擋', rp.toggle('ad-on', rp.on(uci.get('adblock-fast', 'config', 'enabled')), '啟用')),
				rp.row('強度', rp.select('ad-level', (own ? [ [ 'own', '自訂（在進階頁選的清單）' ] ] : []).concat(LEVELS.map(l => [ l[0], l[1] ])), own ? 'own' : level ? level[0] : 'normal')),
				EXTRA.map(x => rp.row(x[2], rp.toggle(x[0], enabled.includes(x[1]), '一起擋'), x[3]))),
				h('p', { 'class': 'rp-hint' }, 'YouTube 和部分 App 的廣告跟影片來自同一個網址，用這種方式擋不掉。')),
			rp.section('tag', '例外', null, h('div', { 'class': 'rp-form' },
				rp.row('一律允許', rp.input('ad-allow', L.toArray(uci.get('adblock-fast', 'config', 'allowed_domain')).join(' ')), '網站打不開或功能不正常時，把它的網址加到這裡。多個請用空格分開。'),
				rp.row('一律阻擋', rp.input('ad-block', L.toArray(uci.get('adblock-fast', 'config', 'blocked_domain')).join(' '))))),
			all.length ? rp.section('key', '加密 DNS', '電信業者看不到你查詢了哪些網址。設了成人內容過濾的裝置不適用。', h('div', { 'class': 'rp-form' },
				rp.row('加密 DNS', rp.toggle('ad-doh', doh, '啟用', ev => { resolver.hidden = !ev.target.checked; })), resolver)) : null,
			h('p', { 'class': 'rp-hint' }, [ '要自己選清單，請到', h('a', { 'href': L.url('admin/services/adblock-fast') }, '進階設定'), '。' ]),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));
	}
});
