/* ucode -L common/usr/share/ucode tests/wifi_test.uc */
'use strict';
import { convert } from 'wifi_convert';

let bad = 0, all = 0;
function ok(name, got, want) {
	all++;
	if (sprintf('%J', got) != sprintf('%J', want)) {
		bad++;
		print(`FAIL ${name}: ${sprintf('%J', got)} instead of ${sprintf('%J', want)}\n`);
	}
}

const now = {
	radio0: { '.type': 'wifi-device', '.name': 'radio0', type: 'mac80211', path: 'soc/2', band: '2g', channel: '1', htmode: 'HE20', disabled: '1' },
	default_radio0: { '.type': 'wifi-iface', device: 'radio0', network: 'lan', mode: 'ap', ssid: 'OpenWrt', encryption: 'none' },
	radio1: { '.type': 'wifi-device', '.name': 'radio1', type: 'mac80211', path: 'soc/5', band: '5g', channel: '36', htmode: 'HE80', disabled: '1' }
};
const ap = (device, more) => ({ '.type': 'wifi-iface', device, network: 'lan', mode: 'ap', ssid: 'Home', encryption: 'psk2', key: 'secret123', disabled: '0', ...(more ?? {}) });
const old = {
	MT7986_1_1: { '.type': 'wifi-device', type: 'mtwifi', phy: 'ra0', band: '2g', channel: '6', txpower: '100', htmode: 'HE40', country: 'TW', serialize: '1' },
	MT7986_1_2: { '.type': 'wifi-device', type: 'mtwifi', phy: 'rax0', band: '5g', channel: '36', htmode: 'HE160', country: 'TW', disabled: '1' },
	default_MT7986_1_1: ap('MT7986_1_1', { ieee80211k: '1', kicklow: '-75' }),
	default_MT7986_1_2: ap('MT7986_1_2'),
	pvlan20_MT7986_1_1: ap('MT7986_1_1', { network: 'vlan20', ssid: 'Home-IoT' }),
	meshd_MT7986_1_2_1: ap('MT7986_1_2', { multi_ap: '1', hidden: '1' }),
	uplink: ap('MT7986_1_2', { mode: 'sta' })
};
const r = convert(old, now);
ok('sections', sort(keys(r)), [ 'default_radio0', 'default_radio1', 'pvlan20_radio0', 'radio0', 'radio1' ]);
ok('radio', [ r.radio0.type, r.radio0.path, r.radio0.channel, r.radio0.htmode, r.radio0.country, r.radio0.txpower, r.radio0.phy ], [ 'mac80211', 'soc/2', '6', 'HE40', 'TW', null, null ]);
ok('radio is on', r.radio0.disabled, null);
ok('a radio somebody switched off stays off', r.radio1.disabled, '1');
ok('access point', r.default_radio0, { '.type': 'wifi-iface', device: 'radio0', mode: 'ap', network: 'lan', ssid: 'Home', encryption: 'psk2', key: 'secret123', disabled: '0', ieee80211k: '1', bss_transition: '1' });
ok('other network', [ r.pvlan20_radio0.network, r.pvlan20_radio0.ssid ], [ 'vlan20', 'Home-IoT' ]);
ok('nothing to match', convert(old, {}), {});

/* And back. The defaults of the driver are there already, as after "wifi config". */
const mtk = {
	MT7986_1_1: { '.type': 'wifi-device', type: 'mtwifi', phy: 'ra0', band: '2g', channel: 'auto', txpower: '100', htmode: 'HE40' },
	default_MT7986_1_1: ap('MT7986_1_1', { ssid: 'ImmortalWrt' }),
	MT7986_1_2: { '.type': 'wifi-device', type: 'mtwifi', phy: 'rax0', band: '5g', channel: 'auto', txpower: '100', htmode: 'HE160' }
};
const b = convert({ ...r, mesh: ap('radio1', { mode: 'mesh', mesh_id: 'x' }) }, mtk);
ok('back: sections', sort(keys(b)), [ 'MT7986_1_1', 'MT7986_1_2', 'default_MT7986_1_1', 'default_MT7986_1_2', 'pvlan20_MT7986_1_1' ]);
ok('back: radio', [ b.MT7986_1_1.type, b.MT7986_1_1.phy, b.MT7986_1_1.path, b.MT7986_1_1.channel, b.MT7986_1_1.txpower ], [ 'mtwifi', 'ra0', null, '6', '100' ]);
ok('back: access point', b.default_MT7986_1_1, { '.type': 'wifi-iface', device: 'MT7986_1_1', mode: 'ap', network: 'lan', ssid: 'Home', encryption: 'psk2', key: 'secret123', disabled: '0', ieee80211k: '1' });

print(`${all - bad} of ${all} passed\n`);
exit(bad ? 1 : 0);
