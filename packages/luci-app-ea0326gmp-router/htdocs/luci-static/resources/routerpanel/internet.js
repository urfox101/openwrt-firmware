'use strict';
'require baseclass';
'require fs';
'require routerpanel.common as rp';

/* The internet settings of router mode, for the mode page and the setup guide. */
const h = rp.h;
const field = id => document.getElementById(id);
const val = id => field(id).value.trim();

const JACK = { eth1: 'WAN 孔', lan1: 'LAN 1 孔', lan2: 'LAN 2 孔', lan3: 'LAN 3 孔' };
const PROTO = { dhcp: '自動取得 IP', pppoe: 'PPPoE 撥號', static: '固定 IP' };

return baseclass.extend({
	JACK: JACK,
	PROTO: PROTO,
	WRONG: {
		lan: '這台的 IP 不能使用。請填內部 IP，例如 192.168.10.1；10.3.26、10.3.27、10.3.28 開頭的由系統保留。',
		account: 'PPPoE 需要填帳號和密碼。',
		address: '固定 IP 需要填正確的 IP 位址、子網路遮罩，以及同一個網段的預設閘道。',
		dns: 'DNS 伺服器要填 IP 位址，多個請用空格分開。',
		overlap: '這台的 IP 和上游在同一個網段，請把這台的 IP 改成別的網段，例如 192.168.20.1。',
		uplink: '主路由器的線現在插在別的孔。請在「網路孔」選那個孔，或先拔掉那條線再切換；否則兩台會搶著發 IP。',
		port: '請選擇網路線插在哪個孔。',
		proto: '請選擇連線類型。',
		mode: '請選擇模式。'
	},

	/* Which jack has the internet cable? */
	detect(button) {
		button.disabled = true;
		this.found.replaceChildren(h('p', { 'class': 'spinning' }, '正在測試每個網路孔，約 5 到 10 秒。'));
		const probe = () => fs.exec('/usr/sbin/wan-detect', [ 'probe' ]).then(r => {
			if (r.code) throw new Error(r.stderr || `exit ${r.code}`);
			return JSON.parse(r.stdout);
		});
		/* Some DHCP servers take a few seconds for their first answer: ask twice before giving up. */
		return probe().then(d => !d.wan && d.ports.some(p => p.carrier) ? probe() : d).then(d => {
			const hit = d.ports.find(p => p.name === d.wan);
			if (!hit) {
				const linked = d.ports.filter(p => p.carrier).map(p => JACK[p.name]);
				this.found.replaceChildren(h('p', {}, rp.state('wait', linked.length ? '有接網路線，但沒有收到回應。' : '沒有偵測到網路線。')),
					h('p', { 'class': 'rp-hint' }, linked.length ? `已接線的孔：${linked.join('、')}。確認數據機已開機；若是固定 IP 的線路，請自己選網路孔。` : '請把數據機或主路由器的網路線插到任何一個孔，再偵測一次。'));
				return;
			}
			field('md-port').value = d.wan;
			field('md-proto').value = d.type;
			this.sync();
			this.found.replaceChildren(h('p', {}, rp.state(d.certain ? 'good' : 'wait', `網際網路在 ${JACK[d.wan]}，${d.type === 'pppoe' ? '需要 PPPoE 帳號' : '可以自動取得 IP'}。`)),
				d.certain ? '' : h('p', { 'class': 'rp-hint' }, '有不只一個孔回應，請確認選到的是通往數據機的那一條。'));
		}).catch(e => this.found.replaceChildren(h('p', {}, rp.state('fail', `偵測失敗：${e.message}`))))
			.finally(() => { button.disabled = false; });
	},

	sync() {
		const p = val('md-proto');
		this.ppp.hidden = p !== 'pppoe';
		this.fixed.hidden = p !== 'static';
	},

	/* s: the answer of luci.routermode getStatus. Once on a page. */
	form(s) {
		const r = s.router || {}, linked = s.jacks.filter(j => j.carrier);
		const port = s.mode === 'router' ? s.wan && s.wan.port : JACK[s.uplink] ? s.uplink : linked.length === 1 && !s.direct ? linked[0].name : 'eth1';
		this.status = s;
		this.found = h('div', { 'aria-live': 'polite' });
		this.ppp = h('div', {}, rp.row('帳號', rp.input('md-user', r.username)), rp.row('密碼', rp.password('md-pass', r.password), '電信業者給的撥號帳號和密碼。'));
		this.fixed = h('div', {}, rp.row('IP 位址', rp.input('md-wip', r.ipaddr)), rp.row('子網路遮罩', rp.input('md-wmask', r.netmask || '255.255.255.0')),
			rp.row('預設閘道', rp.input('md-wgw', r.gateway)), rp.row('DNS 伺服器', rp.input('md-wdns', r.dns || '1.1.1.1 8.8.8.8')));
		this.ppp.hidden = r.proto !== 'pppoe';
		this.fixed.hidden = r.proto !== 'static';
		return [
			rp.section('internet', '網際網路', '數據機或主路由器的網路線可以插在任何一個孔。', h('div', { 'class': 'rp-form' },
				s.detect ? rp.row('自動偵測', h('div', {}, h('button', { 'type': 'button', 'class': 'rp-btn', 'click': ev => this.detect(ev.currentTarget) }, '偵測網路孔'), this.found)) : null,
				rp.row('網路孔', rp.select('md-port', s.jacks.map(j => [ j.name, JACK[j.name] + (j.carrier ? '（已接線）' : '') ]), port)),
				rp.row('連線類型', rp.select('md-proto', Object.entries(PROTO), r.proto || 'dhcp', () => this.sync())), this.ppp, this.fixed,
				s.detect ? rp.row('換孔', rp.toggle('md-auto', s.auto_wan, '線改插別的孔時自動跟著換'), '連不上網際網路時才會重新尋找，正常使用時不會變動。')
					: h('input', { 'type': 'checkbox', 'id': 'md-auto', 'hidden': '' }))),
			rp.section('lan', '家裡的網路', null, h('div', { 'class': 'rp-form' },
				rp.row('這台的 IP', rp.input('md-ip', r.lan_ip, { 'inputmode': 'decimal' }), '不能和上游的網段相同。家裡的裝置會拿到同一個網段的 IP。')))
		];
	},

	values() {
		return {
			lan_ip: val('md-ip'), lan_mask: this.status.router.lan_mask || '255.255.255.0', port: val('md-port'), proto: val('md-proto'),
			username: val('md-user'), password: field('md-pass').value,
			ipaddr: val('md-wip'), netmask: val('md-wmask'), gateway: val('md-wgw'), dns: val('md-wdns')
		};
	},

	autoWan() {
		return field('md-auto').checked;
	}
});
