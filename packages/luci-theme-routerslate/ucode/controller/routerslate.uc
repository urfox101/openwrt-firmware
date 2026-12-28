// The translations of LuCI as a script that the browser may keep.
// LuCI's own admin/translations takes a router about 0.2 s, is not cached and
// holds up every page. The theme asks for this one with a version in the URL,
// see header.ut, which changes with the firmware and the installed catalogs.

import { load_catalog, change_catalog, get_translations } from 'luci.core';

const CATALOGS = '/usr/lib/lua/luci/i18n';

return {
	action_translations: function(lang) {
		if (type(lang) != 'string' || !match(lang, /^[a-z]{2,3}(-[a-z0-9]{2,8})*$/)) {
			http.status(404, 'Not Found');
			return;
		}

		if (lang != dispatcher.lang) {
			load_catalog(lang, CATALOGS);
			change_catalog(lang);
		}

		const entries = [];
		get_translations((key, val) => push(entries, sprintf('"%08x":%J', key, val)));

		http.header('Cache-Control', 'public, max-age=31536000, immutable');
		http.prepare_content('application/javascript; charset=UTF-8');
		http.write(`window.TR={${join(',', entries)}};`);
	}
};
