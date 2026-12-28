'use strict';
'require view';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;
const NET = '10.3.27';
const PRIVATE = [ '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '169.254.0.0/16', '100.64.0.0/10' ];
const LETTERS = 'abcdefghjkmnpqrstuvwxyz23456789';

const val = id => document.getElementById(id).value;
const checked = id => document.getElementById(id).checked;
const section = radio => `guest_${radio}`;

function randomKey() {
	return Array.from(crypto.getRandomValues(new Uint32Array(10)), n => LETTERS[n % LETTERS.length]).join('');
}

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	async load() {
		const [ tabs ] = await Promise.all([ rp.wifiTabs('guest'), ...[ 'wireless', 'network', 'dhcp', 'firewall' ].map(c => uci.load(c)) ]);
		return tabs;
	},

	validate() {
		const errors = [], ssid = val('g-ssid');
		if (!checked('g-on'))
			return errors;
		if (!ssid.trim() || new TextEncoder().encode(ssid).length > 32)
			errors.push('名稱要有 1 到 32 個位元組，一個中文字算 3 個。');
		if (uci.sections('wireless', 'wifi-iface').some(i => i['.name'] !== section(rp.first(i.device)) && i.mode === 'ap' && !rp.on(i.disabled) && i.ssid === ssid))
			errors.push('名稱不能和原本的 Wi-Fi 相同，否則裝置會分不清楚要連哪一個。');
		if (val('g-enc') !== 'none' && !/^[\x20-\x7e]{8,63}$/.test(val('g-key')))
			errors.push('密碼要有 8 到 63 個英文、數字或符號。');
		if (!this.radios.some(r => checked(`g-${r['.name']}`)))
			errors.push('請至少選一個頻段。');
		return errors;
	},

	commit() {
		const enable = checked('g-on');
		let n = 0;
		const put = (conf, sec, opt, v) => { if (rp.put(conf, sec, opt, v)) n++; };
		/* Lists are compared as a whole, rp.put() only looks at the first entry. */
		const list = (conf, sec, opt, v) => {
			if (JSON.stringify(uci.get(conf, sec, opt)) !== JSON.stringify(v)) { uci.set(conf, sec, opt, v); n++; }
		};
		const ensure = (conf, type, name) => { if (!uci.get(conf, name)) { uci.add(conf, type, name); n++; } };

		if (enable) {
			ensure('network', 'device', 'guest_dev');
			put('network', 'guest_dev', 'name', 'br-guest');
			put('network', 'guest_dev', 'type', 'bridge');
			put('network', 'guest_dev', 'bridge_empty', '1');
			ensure('network', 'interface', 'guest');
			put('network', 'guest', 'device', 'br-guest');
			put('network', 'guest', 'proto', 'static');
			put('network', 'guest', 'ipaddr', `${NET}.1`);
			put('network', 'guest', 'netmask', '255.255.255.0');
			put('network', 'guest', 'disabled', '0');

			ensure('dhcp', 'dhcp', 'guest');
			put('dhcp', 'guest', 'interface', 'guest');
			put('dhcp', 'guest', 'start', '10');
			put('dhcp', 'guest', 'limit', '200');
			put('dhcp', 'guest', 'leasetime', '2h');
			put('dhcp', 'guest', 'ignore', null);
			put('dhcp', 'guest', 'dhcpv4', 'server');
			put('dhcp', 'guest', 'dhcpv6', 'disabled');
			put('dhcp', 'guest', 'ra', 'disabled');

			ensure('firewall', 'zone', 'guest');
			put('firewall', 'guest', 'name', 'guest');
			list('firewall', 'guest', 'network', [ 'guest' ]);
			put('firewall', 'guest', 'input', 'REJECT');
			put('firewall', 'guest', 'output', 'ACCEPT');
			put('firewall', 'guest', 'forward', 'REJECT');
			/* As an access point the way out is the LAN, as a router it is the WAN. */
			[ 'lan', 'wan' ].forEach(z => {
				ensure('firewall', 'forwarding', `guest_${z}`);
				put('firewall', `guest_${z}`, 'src', 'guest');
				put('firewall', `guest_${z}`, 'dest', z);
			});
			/* The main router has no route back to the guests. */
			ensure('firewall', 'nat', 'guest_nat');
			put('firewall', 'guest_nat', 'name', 'Guest-NAT');
			put('firewall', 'guest_nat', 'family', 'ipv4');
			put('firewall', 'guest_nat', 'src', 'lan');
			put('firewall', 'guest_nat', 'src_ip', `${NET}.0/24`);
			put('firewall', 'guest_nat', 'target', 'MASQUERADE');
			list('firewall', 'guest_nat', 'proto', [ 'all' ]);

			const rule = (name, title, opts) => {
				ensure('firewall', 'rule', name);
				put('firewall', name, 'name', title);
				put('firewall', name, 'src', 'guest');
				Object.keys(opts).forEach(o => (Array.isArray(opts[o]) ? list : put)('firewall', name, o, opts[o]));
			};
			rule('guest_dhcp', 'Guest-DHCP', { family: 'ipv4', proto: [ 'udp' ], dest_port: '67', target: 'ACCEPT' });
			rule('guest_dns', 'Guest-DNS', { family: 'ipv4', proto: [ 'tcp', 'udp' ], dest_port: '53', target: 'ACCEPT' });
			rule('guest_block', 'Guest-Block-Private', { family: 'ipv4', dest: '*', proto: [ 'all' ], dest_ip: PRIVATE, target: 'REJECT' });
			rule('guest_block6', 'Guest-Block-IPv6', { family: 'ipv6', dest: '*', proto: [ 'all' ], target: 'REJECT' });
		} else {
			if (uci.get('network', 'guest')) put('network', 'guest', 'disabled', '1');
			if (uci.get('dhcp', 'guest')) put('dhcp', 'guest', 'ignore', '1');
		}

		this.radios.forEach(r => {
			const name = section(r['.name']), want = enable && checked(`g-${r['.name']}`);
			if (!want) {
				if (uci.get('wireless', name)) put('wireless', name, 'disabled', '1');
				return;
			}
			ensure('wireless', 'wifi-iface', name);
			put('wireless', name, 'device', r['.name']);
			put('wireless', name, 'mode', 'ap');
			put('wireless', name, 'network', 'guest');
			put('wireless', name, 'ssid', val('g-ssid'));
			put('wireless', name, 'encryption', val('g-enc'));
			put('wireless', name, 'key', val('g-enc') === 'none' ? null : val('g-key'));
			put('wireless', name, 'isolate', '1');
			put('wireless', name, 'bridge_isolate', '1');
			put('wireless', name, 'disabled', '0');
		});
		return n;
	},

	apply() {
		if (!rp.showErrors(this.errors, this.validate()))
			return;
		const on = checked('g-on'), open = on && val('g-enc') === 'none';
		return rp.confirm('套用客人 Wi-Fi', [
			'所有 Wi-Fi 會中斷約 10 到 30 秒，裝置要重新連線。',
			open ? '你選了「不加密」，附近的人不用密碼就能使用你的網路。' : null
		].filter(x => x), '套用', open).then(ok => {
			if (!ok)
				return;
			if (!this.commit())
				return ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
			return uci.save().then(() => ui.changes.apply(true));
		});
	},

	render(tabs) {
		this.radios = uci.sections('wireless', 'wifi-device');
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		const mine = this.radios.map(r => uci.get('wireless', section(r['.name']))).filter(x => x);
		const cur = mine.find(i => !rp.on(i.disabled)) || mine[0] || {};
		const on = mine.some(i => !rp.on(i.disabled));
		const key = rp.row('密碼', rp.password('g-key', cur.key || randomKey()), '8 到 63 個英文、數字或符號。');
		const enc = rp.select('g-enc', [ [ 'psk2', 'WPA2' ], [ 'sae-mixed', 'WPA2 / WPA3' ], [ 'none', '不加密' ] ], cur.encryption || 'psk2',
			ev => { key.hidden = ev.target.value === 'none'; });
		key.hidden = cur.encryption === 'none';

		return rp.page(rp.title('wifi', 'Wi-Fi 設定'), tabs, this.errors,
			rp.section('guest', '客人專用的 Wi-Fi', '客人可以上網，但連不到你家裡的電腦、印表機和分享器管理頁，客人之間也互相看不到。', h('div', { 'class': 'rp-form' },
				rp.row('客人 Wi-Fi', rp.toggle('g-on', on, '啟用')))),
			rp.section('key', '名稱與密碼', null, h('div', { 'class': 'rp-form' },
				rp.row('名稱（SSID）', rp.input('g-ssid', cur.ssid || 'Guest', { 'maxlength': 32 })),
				rp.row('加密方式', enc),
				key)),
			rp.section('spectrum', '頻段', null, h('div', { 'class': 'rp-form' },
				this.radios.map(r => {
					const i = uci.get('wireless', section(r['.name']));
					return rp.row(rp.bandName(r.band), rp.toggle(`g-${r['.name']}`, !on || !!(i && !rp.on(i.disabled)), '使用這個頻段'));
				}))),
			h('p', { 'class': 'rp-hint' }, `客人會拿到 ${NET}.x 的位址，和家裡的網路分開。`),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用本頁面設定')));
	}
});
