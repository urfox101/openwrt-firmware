'use strict';
'require baseclass';
'require ui';
'require routerpanel.glyphs as glyphs';

const GLYPHS = {
	'panel-start': 'wand', 'panel-home': 'home', 'panel-map': 'map', 'panel-wifi': 'wifi', 'panel-setup': 'sliders', 'panel-easymesh': 'mesh',
	'panel-mode': 'mode', 'panel-switch': 'ports', 'panel-family': 'guest', 'panel-filter': 'shield', 'panel-vpn': 'vpn', 'panel-more': 'more',
	status: 'pulse', system: 'server', services: 'star', network: 'tree', nas: 'server', vpn: 'vpn', statistics: 'chart', logout: 'exit'
};
const $ = id => document.getElementById(id);

return baseclass.extend({
	__init__() {
		const root = document.documentElement, menu = $('rd-menu');
		const keep = (key, value) => { try { localStorage.setItem(key, value); } catch (e) {} };
		const face = () => $('rd-dark').replaceChildren(glyphs.get(root.dataset.darkmode === 'true' ? 'sun' : 'moon'));
		face();
		new MutationObserver(face).observe(root, { attributeFilter: [ 'data-darkmode' ] });
		$('rd-fold').replaceChildren(glyphs.get('fold'));
		$('rd-open').replaceChildren(glyphs.get('menu'));
		$('rd-dark').addEventListener('click', () => { root.dataset.darkmode = String(root.dataset.darkmode !== 'true'); keep('routerdawn.dark', root.dataset.darkmode); });
		$('rd-fold').addEventListener('click', () => { root.dataset.fold = String(root.dataset.fold !== 'true'); keep('routerdawn.fold', root.dataset.fold); });

		/* On a phone the menu slides in over the page. */
		const drawer = open => { document.body.classList.toggle('rd-opened', open); $('rd-open').setAttribute('aria-expanded', open); };
		$('rd-open').addEventListener('click', () => { drawer(true); menu.querySelector('a,button')?.focus(); });
		$('rd-shade').addEventListener('click', () => drawer(false));
		document.addEventListener('keydown', ev => { if (ev.key === 'Escape' && document.body.classList.contains('rd-opened')) { drawer(false); $('rd-open').focus(); } });

		menu.addEventListener('click', ev => {
			const button = ev.target.closest('button');
			if (!button)
				return;
			const open = button.getAttribute('aria-expanded') !== 'true';
			menu.querySelectorAll('button').forEach(b => b.setAttribute('aria-expanded', b === button && open));
		});
		/* Beside the narrow menu the pages of a group open next to it. */
		menu.addEventListener('pointerover', ev => this.place(ev.target.closest('.rd-group')));
		menu.addEventListener('focusin', ev => this.place(ev.target.closest('.rd-group')));

		ui.menu.load().then(tree => this.render(tree));
	},

	place(group) {
		const list = group?.querySelector('ul');
		if (list && document.documentElement.dataset.fold === 'true')
			list.style.setProperty('--top', `${Math.max(Math.min(group.getBoundingClientRect().top, innerHeight - list.scrollHeight - 12), 8)}px`);
	},

	render(tree) {
		const modes = ui.menu.getChildren(tree), path = L.env.dispatchpath;
		const mode = modes.find(m => m.name === (L.env.requestpath[0] || modes[0]?.name)) || modes[0];
		if (modes.length > 1) {
			$('modemenu').append(...modes.map(m => E('li', { 'class': m === mode ? 'active' : '' }, [ E('a', { 'href': L.url(m.name) }, [ _(m.title) ]) ])));
			$('modemenu').style.display = '';
		}
		if (mode)
			this.renderMenu(mode);
		if (path.length >= 3) {
			let node = tree;
			for (let i = 0; i < 3 && node; i++)
				node = node.children?.[path[i]];
			if (node)
				this.renderTabs(node, path.slice(0, 3).join('/'), 3);
		}
	},

	renderMenu(mode) {
		const path = L.env.dispatchpath, menu = $('rd-menu'), top = menu.scrollTop;
		const link = (node, url, active, ...content) => E('a', { 'href': L.url(url, node.name), ...(active ? { 'aria-current': 'page' } : {}) }, content);
		const items = ui.menu.getChildren(mode).map(node => {
			const active = path[1] === node.name, pages = ui.menu.getChildren(node), icon = glyphs.get(GLYPHS[node.name] || 'more'), title = E('span', {}, [ _(node.title) ]);
			if (!pages.length)
				return E('li', { 'class': `rd-item${node.name.startsWith('panel-') ? ' rd-panel' : ''}` }, [ link(node, mode.name, active, icon, title) ]);
			return E('li', { 'class': `rd-group${active ? ' is-active' : ''}` }, [
				E('button', { 'type': 'button', 'aria-expanded': active ? 'true' : 'false' }, [ icon, title, glyphs.get('right', 'rd-arrow') ]),
				E('ul', {}, [ E('li', { 'class': 'rd-name', 'aria-hidden': 'true' }, [ _(node.title) ]), ...pages.map(page => E('li', {}, [ link(page, `${mode.name}/${node.name}`, active && path[2] === page.name, _(page.title)) ])) ])
			]);
		});
		menu.replaceChildren(E('ul', {}, items));
		menu.scrollTop = top;
		const here = menu.querySelector('[aria-current]');
		if (here && !top && here.getBoundingClientRect().bottom > menu.getBoundingClientRect().bottom)
			here.scrollIntoView({ block: 'center' });
		try { sessionStorage.setItem('routerdawn.menu', menu.innerHTML); } catch (e) {}
	},

	renderTabs(node, url, level) {
		const tabs = ui.menu.getChildren(node);
		if (!tabs.length)
			return;
		const active = tabs.find(t => t.name === L.env.dispatchpath[level]);
		$('tabmenu').appendChild(E('ul', { 'class': 'tabs' }, tabs.map(t => E('li', { 'class': `tabmenu-item-${t.name}${t === active ? ' active' : ''}` }, [ E('a', { 'href': L.url(url, t.name) }, [ _(t.title) ]) ]))));
		$('tabmenu').style.display = '';
		if (active)
			this.renderTabs(active, `${url}/${active.name}`, level + 1);
	}
});
