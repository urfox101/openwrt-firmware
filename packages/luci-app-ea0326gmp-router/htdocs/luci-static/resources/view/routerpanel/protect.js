'use strict';
'require view';
'require rpc';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const callGuard = rpc.declare({ object: 'netguard', method: 'status', expect: { '': {} } });
const callServices = rpc.declare({ object: 'luci.routermode', method: 'services', params: [ 'names' ], expect: { '': {} } });

/* Small lists only: the unit has 256 MB of memory. */
const FEEDS = [ 'dshield', 'feodo', 'spamhaus' ];
const GUARD = [
	[ 'pr-scan', 'scan_ban', '擋下掃描', '一分鐘內試探太多次的來源會被封鎖 1 小時。' ],
	[ 'pr-smtp', 'block_smtp', '擋垃圾信', '不讓家裡中毒的裝置直接寄信（TCP 25）。Gmail、Outlook 等信箱不受影響。' ],
	[ 'pr-smb', 'block_smb', '擋網路芳鄰外流', '檔案分享只留在家裡，不會連到網際網路。' ]
];
const COUNTRIES = [ [ 'cn', '中國' ], [ 'ru', '俄羅斯' ], [ 'kp', '北韓' ], [ 'ir', '伊朗' ], [ 'vn', '越南' ], [ 'in', '印度' ], [ 'br', '巴西' ] ];

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ L.resolveDefault(callGuard().then(s => s.working ? s : Promise.reject()).catch(() => new Promise(r => setTimeout(r, 2500)).then(() => callGuard())), null), uci.load([ 'netguard', 'firewall' ]), L.resolveDefault(uci.load('banip'), null), L.resolveDefault(uci.load('upnpd'), null) ]);
	},

	/* Everything that lets somebody outside start a connection. */
	open() {
		const on = s => rp.on(s.enabled ?? '1'), usual = [ 'Allow-DHCP-Renew', 'Allow-Ping', 'Allow-IGMP', 'Allow-DHCPv6', 'Allow-MLD', 'Allow-ICMPv6-Input', 'Allow-ICMPv6-Forward', 'Allow-IPSec-ESP', 'Allow-ISAKMP' ];
		return uci.sections('firewall', 'redirect').filter(s => on(s) && s.src === 'wan' && s.target !== 'SNAT').map(s => [ s.name || '連接埠轉發', `連接埠 ${s.src_dport || '全部'} 轉到 ${s.dest_ip || '這台'}` ])
			.concat(uci.sections('firewall', 'rule').filter(s => on(s) && s.src === 'wan' && s.target === 'ACCEPT' && !usual.includes(s.name)).map(s => [ s.name || '規則', s.dest_port ? `連接埠 ${s.dest_port}` : '沒有限定連接埠' ]));
	},

	apply() {
		let banChanged = false;
		const set = (c, s, o, v) => { if (JSON.stringify(uci.get(c, s, o) ?? null) !== JSON.stringify(v)) { v == null ? uci.unset(c, s, o) : uci.set(c, s, o, v); return true; } return false; };
		GUARD.forEach(g => set('netguard', 'main', g[1], el(g[0]).checked ? '1' : '0'));
		if (el('pr-ban')) {
			const on = el('pr-ban').checked, land = Array.from(document.querySelectorAll('.pr-land:checked'), x => x.value).sort();
			const oldLand = this.land.slice().sort();
			if (on !== this.banOn || land.join() !== oldLand.join()) {
				const other = L.toArray(uci.get('banip', 'global', 'ban_feed')).filter(f => !FEEDS.includes(f) && f !== 'country');
				set('banip', 'global', 'ban_enabled', on ? '1' : '0');
				set('banip', 'global', 'ban_feed', FEEDS.concat(land.length ? 'country' : [], other));
				set('banip', 'global', 'ban_country', land.length ? land : null);
				banChanged = true;
			}
		}
		if (el('pr-upnp')) set('upnpd', 'config', 'enabled', el('pr-upnp').checked ? '1' : '0');
		return uci.save().then(() => uci.changes()).then(c => {
			if (!Object.keys(c || {}).length)
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			const onApplied = banChanged ? () => callServices([ 'banip' ]) : null;
			if (onApplied) document.addEventListener('uci-applied', onApplied, { once: true });
			/* LuCI's apply() returns nothing; the event tells when it is done. */
			ui.changes.apply(true);
		});
	},

	render(data) {
		const live = !!(data[0] && data[0].working), b = live && data[0].blocked, open = this.open();
		const wan = uci.sections('firewall', 'zone').find(z => z.name === 'wan') || {}, safe = [ 'REJECT', 'DROP' ].includes(wan.input) && [ 'REJECT', 'DROP' ].includes(wan.forward);
		const ban = uci.get('banip', 'global'), upnp = uci.get('upnpd', 'config');
		this.banOn = !!ban && rp.on(ban.ban_enabled);
		this.land = ban ? L.toArray(ban.ban_country) : [];
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		return rp.page(rp.title('firewall', '網路防護'), this.errors,
			rp.section('status', '目前狀態', null,
				h('p', {}, !safe ? rp.state('fail', '外面的連線沒有被擋下。請到「防火牆」的「一般設定」把 wan 的傳入和轉送改成「拒絕」。') : live ? rp.state('good', '保護中。外面的人無法主動連進家裡。') : rp.state('wait', '基本防火牆正常，但進階防護沒有執行。')),
				b ? h('p', { 'class': 'rp-hint' }, `這次啟動後已擋下：掃描 ${b.banned} 次、垃圾信 ${b.smtp} 次、網路芳鄰外流 ${b.smb} 次。`) : null),
			rp.section('forward', '對外開放的服務', '外面的人可以主動連進來的項目，越少越安全。', open.length ? h('ul', { 'class': 'rp-clients rp-rules' }, open.map(o => h('li', {}, h('strong', {}, o[0]), h('span', {}, o[1])))) : h('p', { 'class': 'rp-empty' }, '沒有開放任何服務。'),
				upnp && rp.on(upnp.enabled) ? h('p', { 'class': 'rp-hint' }, [ 'UPnP 已開啟，裝置可能另外開放了連接埠，請看', h('a', { 'href': L.url('admin/services/upnp') }, 'UPnP 清單'), '。' ]) : null,
				h('div', { 'class': 'rp-actions' }, h('a', { 'class': 'rp-btn', 'href': L.url('admin/network/firewall') }, '到防火牆修改'))),
			rp.section('firewall', '進階防護', null, h('div', { 'class': 'rp-form' }, GUARD.map(g => rp.row(g[2], rp.toggle(g[0], rp.on(uci.get('netguard', 'main', g[1])), '啟用'), g[3])))),
			ban ? rp.section('internet', '惡意 IP 名單', '每天清晨自動更新，擋掉已知的駭客、殭屍網路和垃圾信來源。', h('div', { 'class': 'rp-form' },
				rp.row('惡意 IP', rp.toggle('pr-ban', this.banOn, '啟用'), [ '名單來自 DShield、Spamhaus 和 abuse.ch。詳細設定在', h('a', { 'href': L.url('admin/services/banip') }, 'banIP'), '。' ]),
				rp.row('擋國家', h('div', { 'class': 'rp-checks' }, COUNTRIES.map(c => h('label', { 'class': 'rp-check' }, Object.assign(E('input', { 'type': 'checkbox', 'class': 'pr-land', 'value': c[0] }), { checked: this.land.includes(c[0]) }), h('span', {}, c[1])))),
					'只擋從那裡主動連進來的，你仍然可以瀏覽那些國家的網站。需要先啟用惡意 IP。'))) : null,
			upnp ? rp.section('services', '遊戲主機與點對點程式', null, h('div', { 'class': 'rp-form' }, rp.row('UPnP', rp.toggle('pr-upnp', rp.on(upnp.enabled), '讓裝置自己開放連接埠'), 'PlayStation、Switch 連線類型不佳時可以開啟。家裡任何裝置都能自行開洞，不需要時請關閉。'))) : null,
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));
	}
});
