'use strict';
'require view';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const SECURITY = [ [ 'sae-mixed', 'WPA2 / WPA3' ], [ 'psk2', 'WPA2' ], [ 'sae', 'WPA3' ], [ 'none', '不加密' ] ];
const WIDTHS = { '2g': [ 'HE20', 'HE40' ], '5g': [ 'HE20', 'HE40', 'HE80', 'HE160' ], '6g': [ 'HE20', 'HE40', 'HE80', 'HE160' ] };
const CHANNELS = { '2g': [ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 ], '5g': [ 36, 40, 44, 48, 149, 153, 157, 161 ], '6g': [] };

/* The controller of the mesh moves devices from -72 dBm on, so this has to stay well below.
 * On 2.4 GHz there are devices that are always weak and have nowhere else to go. */
const kickLevels = band => {
	const best = band === '2g' ? '0' : '-82';
	return [ [ '0', '關閉' ], [ '-85', '-85 dBm' ], [ '-82', '-82 dBm' ], [ '-80', '-80 dBm' ], [ '-75', '-75 dBm（容易斷線）' ], [ '-70', '-70 dBm（很容易斷線）' ] ]
		.map(([ v, text ]) => [ v, v === best ? `${text}（建議）` : text ]);
};

const bytes = s => new TextEncoder().encode(s).length;
const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const merged = () => (document.getElementById('bands') || {}).value === 'same';

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	async load() {
		const [ wireless, tabs ] = await Promise.all([
			rp.callWireless(), rp.wifiTabs('main'), uci.load('wireless'), L.resolveDefault(uci.load('usteer')), L.resolveDefault(uci.load('meshd'))
		]);
		this.tabs = tabs;
		return Promise.all(rp.radios(wireless).map(async r => {
			const freqs = await L.resolveDefault(rp.callFreq(r.ifname || r.name), []);
			const live = freqs.filter(c => !c.restricted && c.band === { '2g': 2, '5g': 5, '6g': 6 }[r.band]).map(c => c.channel);
			r.channels = live.length ? live : CHANNELS[r.band] || [];
			return r;
		}));
	},

	widths(r) {
		const modes = r.info.htmodes || [];
		const family = [ 'EHT', 'HE', 'VHT', 'HT' ].find(p => modes.some(m => m.startsWith(p) && /^\D+\d+$/.test(m)));
		const list = family ? modes.filter(m => m.replace(/\d+$/, '') === family) : WIDTHS[r.band];
		return list.map(m => [ m, `${/\d+$/.exec(m)[0]} MHz` ]);
	},

	powers(r) {
		return r.mtwifi ? [ [ '100', '最大' ], [ '75', '75%' ], [ '50', '50%' ], [ '25', '25%' ] ]
			: [ [ '', '最大' ], [ '20', '20 dBm' ], [ '17', '17 dBm' ], [ '14', '14 dBm' ], [ '10', '10 dBm' ] ];
	},

	credentials(key, ap) {
		const enc = ap.encryption || 'none';
		const secret = rp.password(`key-${key}`, ap.key);
		const secretRow = rp.row('密碼', secret, '8 到 63 個英文、數字或符號。');
		const sync = () => { secretRow.hidden = val(`enc-${key}`) === 'none' || /^wpa/.test(val(`enc-${key}`)); };
		const enc_ = rp.select(`enc-${key}`, SECURITY, enc, sync);
		secretRow.hidden = enc === 'none' || /^wpa/.test(enc);
		return [
			rp.row('名稱（SSID）', rp.input(`ssid-${key}`, ap.ssid, { 'maxlength': 32 })),
			rp.row('加密方式', enc_, 'WPA2 / WPA3 適合大多數裝置。舊裝置連不上時改用 WPA2。'),
			secretRow
		];
	},

	drawCredentials() {
		const shared = merged();
		const radios = this.radios;
		/* Two bands with one name are merged again, so splitting them starts with a second name. */
		const names = radios.map(r => (r.ap || {}).ssid);
		const start = (r, i) => {
			const ap = r.ap || {}, name = `${ap.ssid}_${r.band.toUpperCase()}`;
			return i && ap.ssid && names.indexOf(ap.ssid) < i && bytes(name) <= 32 ? Object.assign({}, ap, { ssid: name }) : ap;
		};
		this.credBox.replaceChildren(...(shared
			? [ h('div', { 'class': 'rp-form' }, this.credentials('all', (radios.find(r => r.enabled) || radios[0]).ap || {})) ]
			: radios.map((r, i) => h('div', {}, h('h4', {}, rp.bandName(r.band)), h('div', { 'class': 'rp-form' }, this.credentials(r.name, start(r, i)))))));
	},

	validate() {
		const errors = [], shared = merged();
		this.radios.filter(r => checked(`on-${r.name}`) || (!shared && r.ap)).forEach((r, i) => {
			const key = shared ? 'all' : r.name, band = shared ? '' : rp.bandName(r.band) + ' ';
			if (!shared || !i) {
				const ssid = val(`ssid-${key}`), enc = val(`enc-${key}`), pass = val(`key-${key}`);
				if (!ssid.trim() || bytes(ssid) > 32)
					errors.push(`${band}名稱要有 1 到 32 個位元組，一個中文字算 3 個。`);
				if (enc !== 'none' && !/^wpa/.test(enc) && !/^[\x20-\x7e]{8,63}$/.test(pass) && !(enc !== 'sae' && /^[0-9a-fA-F]{64}$/.test(pass)))
					errors.push(`${band}密碼要有 8 到 63 個英文、數字或符號。`);
			}
			const ch = val(`ch-${r.name}`), width = +(/\d+$/.exec(val(`bw-${r.name}`)) || [ 20 ])[0];
			if (r.band === '5g' && ch !== 'auto') {
				if (width === 160 && !((+ch >= 36 && +ch <= 64) || (+ch >= 100 && +ch <= 128)))
					errors.push(`5 GHz 的頻道 ${ch} 不能用 160 MHz。請改用頻道 36 到 64，或把頻寬改成 80 MHz。`);
				if (width > 20 && +ch === 165)
					errors.push('5 GHz 的頻道 165 只能用 20 MHz。');
			}
		});
		if (!this.roam.mt && checked('roam-fast') && !/^[0-9a-f]{4}$/i.test(val('roam-domain')))
			errors.push('漫遊群組代碼要有 4 個字，只能用 0 到 9 和 a 到 f。');
		return errors;
	},

	/* hostapd radios roam with 802.11k/v/r and usteer; mt_wifi only offers
	 * 802.11k and its own signal threshold. */
	roaming() {
		const aps = this.radios.map(r => r.ap).filter(a => a);
		const mt = this.radios.every(r => r.mtwifi), steer = uci.sections('usteer', 'usteer')[0];
		const all = opt => aps.length > 0 && aps.every(a => rp.on(a[opt]));
		return {
			aps: aps, mt: mt, steer: steer,
			kv: all('ieee80211k') && (mt || all('bss_transition')),
			fast: all('ieee80211r'),
			domain: (aps.find(a => a.mobility_domain) || {}).mobility_domain || 'a326',
			kicks: mt ? this.radios.filter(r => r.ap).map(r => ({ id: `roam-kick-${r.name}`, band: r.band, ap: r.ap['.name'], now: String(r.ap.kicklow || '0') })) : [],
			kick: String(steer && steer.min_snr || '0')
		};
	},

	roamingSection() {
		const m = this.roam = this.roaming();
		const kickHint = '訊號低於這個值就中斷連線，讓裝置改連別台。附近沒有別台時會斷線，請改用較低的值。';
		const domain = rp.row('漫遊群組代碼', rp.input('roam-domain', m.domain, { 'maxlength': 4 }), '4 個 0-9、a-f 的字。每台分享器要填一樣的代碼。');
		domain.hidden = !m.fast;
		return rp.section('route', '漫遊', '走動時讓裝置換到訊號較好的分享器。每台分享器的 Wi-Fi 名稱、密碼和加密方式都要相同。', h('div', { 'class': 'rp-form' },
			rp.row('漫遊協助', rp.toggle('roam-kv', m.kv, m.mt ? '啟用 802.11k' : '啟用 802.11k / 802.11v'), '告訴裝置附近有哪些分享器可以換。'),
			m.mt ? null : rp.row('快速漫遊', rp.toggle('roam-fast', m.fast, '啟用 802.11r', ev => { domain.hidden = !ev.target.checked; }), '切換時少斷線。少數舊裝置會連不上，遇到時請關閉。'),
			m.mt ? null : domain,
			m.kicks.map(k => rp.row(`剔除弱訊號裝置（${rp.bandName(k.band)}）`, rp.select(k.id, kickLevels(k.band), k.now),
				k.band === '2g' ? '離得遠的裝置常常只有 2.4 GHz 可用，建議關閉。' : kickHint)),
			!m.mt && m.steer ? rp.row('剔除弱訊號裝置', rp.select('roam-kick', kickLevels('5g'), m.kick), kickHint) : null));
	},

	/* mt_wifi only. OFDMA and MU-MIMO belong to each network, beamforming to the radio. */
	busy() {
		const mt = this.radios.filter(r => r.mtwifi);
		const nets = uci.sections('wireless', 'wifi-iface').filter(i => (i.mode || 'ap') === 'ap' && !i['.name'].startsWith('meshd_') &&
			mt.some(r => r.name === (Array.isArray(i.device) ? i.device[0] : i.device)));
		const all = (list, opt, def) => list.length > 0 && list.every(x => rp.on(x[opt] ?? def));
		return {
			mt: mt, nets: nets,
			ofdma: all(nets, 'ofdma_dl', '1') && all(nets, 'ofdma_ul', '1'),
			mimo: all(nets, 'mumimo_dl', '0'),
			beam: all(mt.map(r => r.dev), 'mu_beamformer', '0')
		};
	},

	busySection() {
		const b = this.multi = this.busy();
		if (!b.mt.length)
			return null;
		return rp.section('antenna', '多人連線與訊號', '裝置也要支援才有效。', h('div', { 'class': 'rp-form' },
			rp.row('OFDMA', rp.toggle('busy-ofdma', b.ofdma, '啟用'), '一次傳送給多台 Wi-Fi 6 裝置，減少排隊。建議開啟。'),
			rp.row('波束成形', rp.toggle('busy-beam', b.beam, '啟用（Beamforming）', ev => { if (!ev.target.checked) document.getElementById('busy-mimo').checked = false; }), '把訊號集中到裝置的方向，離得較遠時比較穩。建議開啟。'),
			rp.row('MU-MIMO', rp.toggle('busy-mimo', b.mimo, '啟用', ev => { if (ev.target.checked) document.getElementById('busy-beam').checked = true; }),
				'同時傳送給不同位置的裝置，需要波束成形。天線少的機種（每個頻段 2 條）多半沒有明顯幫助，變慢時請關閉。')));
	},

	commitBusy(put) {
		const b = this.multi, set = (list, opt, was, id) => {
			if (checked(id) !== was)
				list.forEach(x => put(x['.name'], opt, checked(id) ? '1' : '0'));
		};
		if (!b.mt.length)
			return;
		set(b.nets, 'ofdma_dl', b.ofdma, 'busy-ofdma');
		set(b.nets, 'ofdma_ul', b.ofdma, 'busy-ofdma');
		set(b.nets, 'mumimo_dl', b.mimo, 'busy-mimo');
		set(b.mt.map(r => r.dev), 'mu_beamformer', b.beam, 'busy-beam');
	},

	commitRoaming(put) {
		const m = this.roam, kv = checked('roam-kv');
		const flag = (a, opt, want) => { if (rp.on(a[opt]) !== want) put(a['.name'], opt, want ? '1' : '0'); };
		m.aps.forEach(a => {
			/* 802.11k and 802.11v always follow one switch, on every band. */
			flag(a, 'ieee80211k', kv);
			if (!m.mt) {
				flag(a, 'bss_transition', kv);
				[ 'rrm_neighbor_report', 'rrm_beacon_report' ].forEach(o => { if (a[o] != null) flag(a, o, kv); });
			}
			if (!m.mt) {
				const fast = checked('roam-fast');
				if (fast !== m.fast)
					flag(a, 'ieee80211r', fast);
				if (fast) {
					put(a['.name'], 'mobility_domain', val('roam-domain').toLowerCase());
					put(a['.name'], 'ft_over_ds', '0');
					put(a['.name'], 'ft_psk_generate_local', '1');
				}
			}
		});
		m.kicks.forEach(k => { if (val(k.id) !== k.now) put(k.ap, 'kicklow', val(k.id)); });
		return !m.mt && m.steer && val('roam-kick') !== m.kick &&
			rp.put('usteer', m.steer['.name'], 'min_snr', val('roam-kick') === '0' ? null : val('roam-kick')) ? 1 : 0;
	},

	commit() {
		const shared = merged();
		let n = 0;
		const put = (sec, opt, v) => { if (rp.put('wireless', sec, opt, v)) n++; };
		this.radios.forEach(r => {
			const enable = checked(`on-${r.name}`), key = shared ? 'all' : r.name;
			let sec = r.ap && r.ap['.name'];
			if (!sec) {
				if (!enable)
					return;
				sec = uci.add('wireless', 'wifi-iface', `ap_${r.name}`);
				uci.set('wireless', sec, 'device', r.name);
				uci.set('wireless', sec, 'mode', 'ap');
				uci.set('wireless', sec, 'network', 'lan');
				n++;
			}
			if (enable) {
				if (rp.on(r.dev.disabled)) put(r.name, 'disabled', '0');
				if (!r.ap || rp.on(r.ap.disabled)) put(sec, 'disabled', '0');
			} else if (!rp.on(r.ap.disabled)) {
				put(sec, 'disabled', '1');
			}
			/* A radio that stays off keeps its own saved name and password. */
			if (enable || !shared) {
				const enc = val(`enc-${key}`);
				put(sec, 'ssid', val(`ssid-${key}`));
				put(sec, 'encryption', enc);
				if (enc === 'none')
					put(sec, 'key', null);
				else if (!/^wpa/.test(enc))
					put(sec, 'key', val(`key-${key}`));
			}
			if (checked(`hide-${r.name}`) !== rp.on(r.ap && r.ap.hidden))
				put(sec, 'hidden', checked(`hide-${r.name}`) ? '1' : null);
			put(r.name, 'channel', val(`ch-${r.name}`));
			put(r.name, 'htmode', val(`bw-${r.name}`));
			if (val(`pw-${r.name}`) !== String(r.dev.txpower ?? (r.mtwifi ? '100' : '')))
				put(r.name, 'txpower', val(`pw-${r.name}`));
			if (r.mesh.length) {
				const want = checked(`mesh-${r.name}`);
				r.mesh.forEach(m => { if (want === rp.on(m.disabled)) put(m['.name'], 'disabled', want ? '0' : '1'); });
			}
		});
		this.commitBusy(put);
		const steer = this.commitRoaming(put);
		return n + steer;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		const shared = merged();
		const open = this.radios.filter(r => checked(`on-${r.name}`)).some(r => val(`enc-${shared ? 'all' : r.name}`) === 'none');
		const none = !this.radios.some(r => checked(`on-${r.name}`));
		return rp.confirm('套用 Wi-Fi 設定', [
			'Wi-Fi 會中斷幾秒，所有裝置都要重新連線。',
			'如果你現在用 Wi-Fi 連線，請在 90 秒內用新的名稱和密碼連回來，否則設定會自動還原。',
			open ? '有頻段選了「不加密」，附近的人不用密碼就能連進你的網路。' : null,
			none ? '所有頻段都會關閉，只能用網路線連線。' : null
		].filter(x => x), '套用', open || none).then(ok => {
			if (!ok)
				return;
			if (!this.commit())
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return uci.save().then(() => ui.changes.apply(true));
		});
	},

	bandTable() {
		const line = (label, cell) => h('tr', {}, h('th', { 'scope': 'row' }, label), this.radios.map(r => h('td', {}, cell(r))));
		const labelled = (el, r, name) => { el.setAttribute('aria-label', `${rp.bandName(r.band)} ${name}`); return el; };
		return h('div', { 'class': 'rp-scroll' }, h('table', { 'class': 'rp-bands' },
			h('thead', {}, h('tr', {}, h('td', {}), this.radios.map(r => h('th', { 'scope': 'col' }, rp.bandName(r.band))))),
			h('tbody', {},
				line('Wi-Fi', r => rp.toggle(`on-${r.name}`, r.enabled, '啟用')),
				line('頻道', r => labelled(rp.select(`ch-${r.name}`, [ [ 'auto', '自動' ] ].concat(r.channels.map(c =>
					[ String(c), r.band === '5g' && c >= 52 && c <= 144 ? `${c}（DFS）` : String(c) ])), String(r.dev.channel || 'auto')), r, '頻道')),
				line('頻寬', r => labelled(rp.select(`bw-${r.name}`, this.widths(r), r.dev.htmode), r, '頻寬')),
				line('發射功率', r => labelled(rp.select(`pw-${r.name}`, this.powers(r), String(r.dev.txpower ?? (r.mtwifi ? '100' : ''))), r, '發射功率')),
				line('隱藏名稱', r => rp.toggle(`hide-${r.name}`, r.ap && rp.on(r.ap.hidden), '隱藏')),
				this.radios.some(r => r.mesh.length) ? line('無線 Mesh', r => r.mesh.length
					? rp.toggle(`mesh-${r.name}`, r.mesh.some(m => !rp.on(m.disabled)), '啟用') : '沒有設定') : null)));
	},

	render(radios) {
		this.radios = radios;
		if (!radios.length)
			return rp.page(rp.title('wifi', 'Wi-Fi 設定'), h('p', { 'class': 'rp-empty' }, '找不到無線網卡。請確認無線驅動已經安裝。'));

		const aps = radios.map(r => r.ap).filter(a => a);
		const same = radios.length > 1 && aps.length === radios.length &&
			aps.every(a => a.ssid === aps[0].ssid && a.key === aps[0].key && a.encryption === aps[0].encryption);
		const managed = rp.on(uci.get('meshd', 'main', 'enabled')) && uci.get('meshd', 'main', 'role') === 'agent';
		const extra = radios.reduce((n, r) => n + r.extra, 0);
		this.credBox = h('div', {});
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });

		const page = rp.page(rp.title('wifi', 'Wi-Fi 設定'), this.tabs, this.errors,
			rp.section('key', '名稱與密碼', null,
				managed ? h('p', { 'class': 'rp-note' }, '這台是 EasyMesh 節點，名稱、密碼和加密方式由主控決定。請到主控的「Wi-Fi 設定」修改，在這裡改會被換回去。') : null,
				radios.length > 1 ? h('div', { 'class': 'rp-form rp-lead' }, rp.row(`${radios.map(r => rp.bandName(r.band)).join(' / ')}`,
					rp.select('bands', [ [ 'same', '合併成一個 Wi-Fi' ], [ 'split', '分開，各用自己的名稱' ] ], same ? 'same' : 'split', () => this.drawCredentials()),
					'合併後只會看到一個名稱，裝置會自己選頻段。' + (radios.some(r => r.mtwifi) ? '想由分享器依訊號引導，請到主控的 EasyMesh 頁開啟「頻段引導」。' : ''))) : null,
				this.credBox),
			rp.section('spectrum', '頻段', '頻寬越大速度越快，但越容易受附近的 Wi-Fi 干擾。DFS 頻道啟用前要先偵測雷達，可能要等 1 分鐘以上。',
				this.bandTable(),
				radios.some(r => r.mesh.length) ? h('p', { 'class': 'rp-hint' }, '已經接網路線到主路由器時，請關閉無線 Mesh，避免流量繞路。') : null),
			this.busySection(),
			this.roamingSection(),
			extra ? h('p', { 'class': 'rp-note' }, `另外還有 ${extra} 個 Wi-Fi 網路，請到「網路」裡的「無線」修改。`) : null,
			h('div', { 'class': 'rp-actions rp-actions-inline' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));

		/* drawCredentials() looks fields up by id, so wait until the page is attached. */
		requestAnimationFrame(() => this.drawCredentials());
		return page;
	}
});
