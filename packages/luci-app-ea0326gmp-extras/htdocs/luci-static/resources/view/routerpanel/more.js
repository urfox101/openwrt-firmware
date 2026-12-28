'use strict';
'require view';
'require uci';
'require ui';
'require routerpanel.common as rp';

const h = rp.h;

/* Icon, title, entries [ menu path, icon, title, note, note with the mt_wifi driver ], only as a router. */
const GROUPS = [
	[ 'router', '路由功能', [
		[ 'admin/panel-family', 'guest', '家長控制', '每個人的上網時間表、每日時數和內容過濾。' ],
		[ 'admin/panel-router/adblock', 'adblock', '廣告阻擋', '家裡所有裝置都不用再安裝擋廣告程式。' ],
		[ 'admin/panel-vpn', 'vpn', 'VPN', '用 Tailscale 或 WireGuard 從外面連回家，或讓指定的裝置走 VPN 出去。' ],
		[ 'admin/panel-router/protect', 'firewall', '網路防護', '擋掃描和惡意 IP，查看對外開放的服務。' ],
		[ 'admin/network/firewall', 'forward', '防火牆與連接埠', '禁止裝置上網，或讓外面連進家裡的設備。' ],
		[ 'admin/services/eqos', 'speed', 'EQoS 限速', '限制個別裝置的上傳和下載速度。' ],
		[ 'admin/services/ddns', 'tag', '動態 DNS', 'IP 會變動時，用固定的網域名稱連回家。' ],
		[ 'admin/network/routes', 'route', '靜態路由', '指定某個網段要走哪個閘道。' ]
	], true ],
	[ 'diagnose', '診斷', [
		[ 'admin/status/channel_analysis', 'spectrum', '頻道分析', '看附近有哪些 Wi-Fi，挑比較空的頻道。' ],
		[ 'admin/status/channels', 'spectrum', '頻道分析', '看附近有哪些 Wi-Fi，挑比較空的頻道。' ],
		[ 'admin/status/realtime', 'realtime', '即時流量', '看目前的網路流量和系統負載。' ],
		[ 'admin/network/diagnostics', 'diagnose', '連線測試', 'Ping、路徑追蹤和 DNS 查詢。' ],
		[ 'admin/status/logs', 'logs', '系統紀錄', '找出斷線或錯誤的原因。' ]
	] ],
	[ 'system', '系統', [
		[ 'admin/network/wireless', 'antenna', '無線進階設定', '新增其他 Wi-Fi 名稱。', '新增其他 Wi-Fi 名稱。請不要按「掃描」，這個驅動會出錯。' ],
		[ 'admin/system/admin/dropbear', 'terminal', 'SSH', '用指令管理這台，也可以執行 tcpdump 擷取封包。' ],
		[ 'admin/system/package-manager', 'package', '安裝軟體', '從官方套件庫安裝其他功能。', '名稱以 kmod- 開頭的套件通常裝不上，因為核心是自行編譯的。' ]
	] ]
];

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ ui.menu.load(), uci.load([ 'wireless', 'network' ]), L.resolveDefault(uci.load('routermode'), null) ]);
	},

	render(data) {
		const hasMode = rp.available(data[0], 'admin/panel-mode');
		const router = hasMode ? uci.get('routermode', 'main', 'mode') === 'router' : !!uci.get('network', 'wan', 'proto');
		const mt = uci.sections('wireless', 'wifi-device').some(r => r.type === 'mtwifi');
		return rp.page(rp.title('more', '更多功能'), GROUPS.map(g => {
			if (g[3] && !router && hasMode)
				return rp.section(g[0], g[1], '家長控制、廣告阻擋、WireGuard 和防護功能只在路由器模式提供，目前由主路由器負責。', h('div', { 'class': 'rp-actions' }, h('a', { 'class': 'rp-btn', 'href': L.url('admin/panel-mode') }, '切換運作模式')));
			const items = g[2].filter(i => rp.available(data[0], i[0]));
			return items.length ? rp.section(g[0], g[1], null, h('div', { 'class': 'rp-tiles' }, items.map(i =>
				h('a', { 'class': 'rp-tile', 'href': L.url(i[0]) }, rp.icon(i[1]),
					h('div', {}, h('strong', {}, i[2]), h('span', {}, mt && i[4] || i[3])))))) : null;
		}));
	}
});
