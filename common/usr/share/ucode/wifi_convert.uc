/*
 * Translates /etc/config/wireless between mt_wifi and mac80211, both ways.
 *
 * Copyright (C) 2026 stevenke1981
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

const RADIO = [ 'channel', 'htmode', 'country', 'disabled' ];
const AP = [ 'network', 'ssid', 'encryption', 'key', 'hidden', 'isolate', 'disabled', 'macfilter', 'maclist' ];

function pick(from, options, into) {
	for (let o in options)
		if (from[o] != null)
			into[o] = from[o];
	return into;
}

/* old and now as from get_all(). Returns the sections to write. */
export function convert(old, now) {
	const out = {}, radio = {};
	for (let name, s in now) {
		if (s['.type'] != 'wifi-device')
			continue;
		for (let k, o in old)
			if (o['.type'] == 'wifi-device' && o.band == s.band)
				radio[k] = name;
	}
	for (let k, name in radio) {
		out[name] = pick(old[k], RADIO, { ...now[name] });
		/* "wifi config" leaves the radios off until somebody sets them up. */
		if (old[k].disabled == null)
			delete out[name].disabled;
	}
	for (let k, s in old) {
		const to = radio[type(s.device) == 'array' ? s.device[0] : s.device];
		/* The hidden links between mesh units go, and so do uplinks and 802.11s: those need a page of the new driver. */
		if (s['.type'] != 'wifi-iface' || !to || (s.mode ?? 'ap') != 'ap' || index(k, 'meshd_') == 0)
			continue;
		const name = replace(k, s.device, to);
		out[name] = pick(s, AP, { '.type': 'wifi-iface', device: to, mode: 'ap' });
		/* mt_wifi has 802.11k and v in one option, mac80211 in two. */
		if (s.ieee80211k == '1') {
			out[name].ieee80211k = '1';
			if (now[to].type == 'mac80211')
				out[name].bss_transition = '1';
		}
	}
	return out;
};
