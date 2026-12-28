'use strict';
'require view';
'require rpc';
'require ui';
'require routerpanel.common as rp';
'require routerpanel.internet as net';

const h = rp.h;
const callStatus = rpc.declare({ object: 'luci.routermode', method: 'getStatus', expect: { '': {} } });
const callSet = rpc.declare({ object: 'luci.routermode', method: 'setMode', params: [ 'mode', 'repeater', 'auto_wan', 'router' ], expect: { '': {} } });

const JACK = net.JACK;
const MODES = [
	[ 'router', 'router', '路由器', '這台負責連上網際網路，替家裡的裝置發 IP。家長控制、廣告阻擋、WireGuard 和防護功能只在這個模式提供。' ],
	[ 'ap', 'ap', 'AP', '家裡已經有主路由器，這台用網路線接過去，只負責 Wi-Fi。EasyMesh 的成員也用這個模式。' ],
	[ 'repeater', 'repeater', '中繼', '沒有網路線可以接，這台用 Wi-Fi 連到主路由器，再把訊號延伸出去。' ]
];
const WRONG = net.WRONG;

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ callStatus(), rp.modeTabs('main') ]);
	},

	choose(mode, button) {
		this.mode = mode;
		this.tiles.querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', b === button ? 'true' : 'false'));
		this.router.hidden = mode !== 'router';
		this.wired.hidden = mode !== 'ap';
		this.wireless.hidden = mode !== 'repeater';
	},

	apply() {
		const s = this.status, mode = this.mode, now = s.mode === 'router' ? 'router' : s.repeater ? 'repeater' : 'ap';
		if (mode === 'repeater' && !s.repeater_known) {
			/* The upstream network has to be chosen first, and that page exists only outside of router mode. */
			if (now !== 'router') {
				location.href = L.url('admin/panel-mode/repeater');
				return;
			}
		}
		if (mode === now && mode !== 'router')
			return ui.addTimeLimitedNotification(null, h('p', {}, '已經是這個模式了。'), 4000, 'info');
		const o = mode === 'router' ? net.values() : {};
		const lines = mode === 'router' ? [
			`網際網路的線要插在 ${JACK[o.port]}，其他孔接家裡的裝置。`,
			`切換後請開 ${location.protocol}//openwrt.lan/ 或 ${location.protocol}//${o.lan_ip}/。`,
			'家裡如果還有另一台路由器在用，不要把它接在這台的 LAN 孔，兩台會搶著發 IP。',
			s.empty_password ? '警告：這台目前沒有設定管理密碼！切換成路由器後，請立即到「分享器設定」設定密碼。' : null,
			s.mesh.enabled && s.mesh.role === 'agent' ? '這台目前是 EasyMesh 成員，切換後會離開 Mesh。之後切回 AP 會自動恢復。' : null
		] : [
			'家長控制、廣告阻擋、WireGuard 和防護功能都會停止，設定會保留，切回路由器時自動恢復。',
			mode === 'ap' ? '四個網路孔都變成一般網路孔，任何一個都可以接主路由器。' : null,
			`IP 會改由主路由器分配，名稱會自動編號，可以用 ${location.protocol}//ap1.lan/、${location.protocol}//ap2.lan/ 這樣的網址開啟。`,
			`連到這台的 Wi-Fi 後，可以用 ${location.protocol}//10.3.26.1/ 開啟管理頁。`,
			mode === 'repeater' && !s.repeater_known ? '切換後，請到這一頁的「中繼設定」選擇上游 Wi-Fi。' : null
		];
		return rp.confirm(`切換成${MODES.find(m => m[0] === mode)[2]}模式`, [ '網路會中斷約 20 秒。', ...lines ].filter(x => x), '切換', true).then(ok => {
			if (!ok)
				return;
			return callSet(mode === 'router' ? 'router' : 'ap', mode === 'repeater', net.autoWan(), o).then(r => {
				if (!rp.showErrors(this.errors, (r.errors || []).map(e => WRONG[e] || e)))
					return;
				this.wait(mode, r.address);
			});
		}).catch(e => rp.showErrors(this.errors, [ `沒有切換：${e.message}` ]));
	},

	wait(mode, address) {
		const proto = location.protocol;
		const link = a => h('a', { 'href': `${proto}//${a}/` }, `${proto}//${a}/`);
		const text = h('p', { 'class': 'spinning' }, '正在切換，約 20 秒。');
		ui.showModal('切換模式', [ text ]);
		setTimeout(() => {
			ui.showModal('切換模式', [
				h('p', {}, '應該已經切換完成。裝置若沒有自動換到新的 IP，請重新連線 Wi-Fi 或重插網路線。'),
				h('p', {}, address ? [ '管理頁：', link('openwrt.lan'), ' 或 ', link(address) ] : [ '管理頁：', link(`ap${this.status.number || 1}.lan`), '。編號已經有人用時會往後加一。' ]),
				h('div', { 'class': 'right' }, h('button', { 'class': 'btn cbi-button', 'click': () => location.reload() }, '重新整理'))
			]);
		}, 25000);
	},

	present(s) {
		if (s.mode === 'router') {
			const w = s.wan || {}, bad = !w.up;
			return [
				h('p', {}, bad ? rp.state('fail', w.carrier ? '路由器模式，還沒連上網際網路。' : `路由器模式，${JACK[w.port] || '網路孔'}沒有接線。`) : rp.state('good', '路由器模式，已連上網際網路。')),
				w.up ? h('p', { 'class': 'rp-hint' }, `線插在 ${JACK[w.port] || w.port}，IP 是 ${w.address || '尚未取得'}。`) : (w.errors || []).includes('AUTH_FAILED') ? h('p', { 'class': 'rp-hint' }, 'PPPoE 帳號或密碼不正確。') : null,
				w.overlap ? h('p', {}, rp.state('fail', '上游和家裡用了同一個網段，會無法上網。請在下面把這台的 IP 改成別的網段。')) : null,
				w.up && w.private ? h('p', { 'class': 'rp-hint' }, '拿到的是內部 IP，表示前面還有一台路由器，或電信業者沒有給公開 IP。上網正常，但從外面連不進來（VPN 伺服器、連接埠轉發）。') : null
			];
		}
		return [
			h('p', {}, s.repeater ? rp.state('good', '中繼模式，用 Wi-Fi 連到主路由器。') : rp.state('good', 'AP 模式，由主路由器負責上網。')),
			s.uplink && JACK[s.uplink] ? h('p', { 'class': 'rp-hint' }, `主路由器的網路線插在 ${JACK[s.uplink]}。`) : null,
			s.mesh.enabled ? h('p', { 'class': 'rp-hint' }, s.mesh.role === 'agent' ? '這台是 EasyMesh 的成員。' : 'EasyMesh 已啟用。') : null
		];
	},

	render([ s, tabs ]) {
		this.status = s;
		const now = s.mode === 'router' ? 'router' : s.repeater ? 'repeater' : 'ap';
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.tiles = h('div', { 'class': 'rp-tiles rp-choices', 'role': 'group', 'aria-label': '模式' }, MODES.map(m =>
			h('button', { 'type': 'button', 'class': 'rp-tile', 'aria-pressed': m[0] === now ? 'true' : 'false', 'click': ev => this.choose(m[0], ev.currentTarget) },
				rp.icon(m[1]), h('div', {}, h('strong', {}, m[2] + (m[0] === now ? '（使用中）' : '')), h('span', {}, m[3])))));

		this.router = h('div', { 'hidden': now === 'router' ? null : '' }, net.form(s));
		this.wired = h('div', { 'hidden': '' }, rp.section('ap', '接線', null, h('p', {}, '用網路線把主路由器的 LAN 孔接到這台的任何一個孔，不需要其他設定。')));
		this.wireless = h('div', { 'hidden': '' }, rp.section('repeater', '上游 Wi-Fi', null, h('p', {}, s.repeater_known ? '會使用上次選擇的上游 Wi-Fi，要更換請到「中繼設定」。' : '接著要到「中繼設定」選擇上游 Wi-Fi。')));
		this.mode = now;

		return rp.page(rp.title('route', '運作模式'), tabs, this.errors,
			rp.section('status', '目前狀態', null, h('div', { 'aria-live': 'polite' }, this.present(s))),
			rp.section('map', '選擇模式', '網路孔、IP、防火牆和背景服務都會自動設定。每個模式的設定會分開記住。', this.tiles),
			this.router, this.wired, this.wireless,
			h('p', { 'class': 'rp-note' }, '想從頭一步一步設定，可以重新開啟', h('a', { 'href': L.url('admin/panel-wizard') }, '設定導覽'), '。'),
			h('div', { 'class': 'rp-actions' }, h('button', { 'type': 'button', 'class': 'rp-btn rp-btn-main', 'click': () => this.apply() }, '套用')));
	}
});
