'use strict';
'require baseclass';

/* Line drawings on a 24 x 24 grid. They take the colour of the text next to them. */
const PATHS = {
	shield: 'M12 3l8 3v6c0 4.5-3.2 7.8-8 9-4.8-1.2-8-4.5-8-9V6zM8.5 12l2.5 2.5 4.5-5',
	home: 'M3 11l9-8 9 8M5.5 9v11h13V9M10 20v-6h4v6',
	pulse: 'M2 12h4l3-8 5 16 3-8h5',
	server: 'M4 4h16v6H4zM4 14h16v6H4zM8 7h.01M8 17h.01M12 7h5M12 17h5',
	star: 'M12 3l2.8 5.8 6.2.9-4.5 4.4 1.1 6.3L12 17.4l-5.6 3 1.1-6.3L3 9.7l6.2-.9z',
	tree: 'M9 3h6v5H9zM3 16h6v5H3zM15 16h6v5h-6zM12 8v4M6 16v-4h12v4',
	exit: 'M10 4H4v16h6M9 12h12M17 8l4 4-4 4',
	map: 'M12 4.5a2 2 0 100-.01M5 19.500a2 2 0 100-.01M19 19.500a2 2 0 100-.01M12 6.500v5M12 11.500L6 17M12 11.500L18 17',
	wifi: 'M2.500 9a14 14 0 0119 0M6 12.700a9 9 0 0112 0M9.300 16.200a4 4 0 015.400 0M12 19.500h.01',
	guest: 'M9 11a4 4 0 100-8 4 4 0 000 8M2 21c0-4 3-6.500 7-6.500s7 2.500 7 6.500M19 8v6M16 11h6',
	sliders: 'M4 6h9M17 6h3M15 4v4M4 12h3M11 12h9M9 10v4M4 18h9M17 18h3M15 16v4',
	mesh: 'M12 3l8 4.500v9L12 21l-8-4.500v-9zM12 12l8-4.500M12 12v9M12 12L4 7.500',
	repeat: 'M4 12a8 8 0 0114-5l2 2M20 4v5h-5M20 12a8 8 0 01-14 5l-2-2M4 20v-5h5',
	mode: 'M4 7h12l-3-3M20 17H8l3 3',
	route: 'M6 20a2 2 0 100-4 2 2 0 000 4M18 8a2 2 0 100-4 2 2 0 000 4M8 18h6a4 4 0 000-8h-4a3 3 0 010-4h6',
	ports: 'M3 5h18v14H3zM7 19v-5h10v5M10 14v-2h4v2M7 8h.01M10 8h.01M13 8h.01M16 8h.01',
	more: 'M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z',
	vpn: 'M6 11h12v9H6zM8.500 11V7.500a3.500 3.500 0 017 0V11M12 14.500v2',
	chart: 'M4 20V11M9 20V5M14 20v-8M19 20V8',
	wand: 'M4 20L15 9M17 3v4M15 5h4M20 11v3M18.500 12.500h3M9 4v3M7.500 5.500h3',
	menu: 'M4 6h16M4 12h16M4 18h16',
	sun: 'M12 16a4 4 0 100-8 4 4 0 000 8M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400',
	moon: 'M20 14.500A8.500 8.500 0 019.500 4a8.500 8.500 0 1010.500 10.500z',
	fold: 'M4 4h16v16H4zM9.500 4v16M16 9.500L13.500 12l2.500 2.500',
	down: 'M12 4v16M6 14l6 6 6-6',
	up: 'M12 20V4M6 10l6-6 6 6',
	link: 'M10 14a4 4 0 006 .400l3-3a4 4 0 00-5.700-5.700l-1.500 1.500M14 10a4 4 0 00-6-.400l-3 3a4 4 0 005.700 5.700l1.500-1.500',
	nat: 'M12 7a2.300 2.300 0 100-.01M5.500 19.500a2.300 2.300 0 100-.01M18.500 19.500a2.300 2.300 0 100-.01M11 9l-4.500 8M13 9l4.500 8M8 19.500h8',
	globe: 'M12 21a9 9 0 100-18 9 9 0 000 18M3 12h18M12 3c3 3 3.500 6 3.500 9s-.500 6-3.500 9c-3-3-3.500-6-3.500-9S9 6 12 3',
	screen: 'M3 4h18v12H3zM8 20h8M12 16v4',
	laptop: 'M5 5h14v10H5zM2 19h20',
	phone: 'M7 2.500h10v19H7zM11 18.500h2',
	tablet: 'M4.500 3h15v18h-15zM11 18h2',
	tv: 'M3 6h18v12H3zM8 21h8M8 2.500L12 6l4-3.500',
	camera: 'M12 15a5 5 0 100-10 5 5 0 000 10M12 10h.01M12 15v3M7 21h10M9 18h6v3',
	printer: 'M7 9V3h10v6M7 17H3V9h18v8h-4M7 14h10v7H7z',
	chip: 'M7 7h10v10H7zM10 3v4M14 3v4M10 17v4M14 17v4M3 10h4M3 14h4M17 10h4M17 14h4',
	router: 'M3 13h18v7H3zM7 16.500h.01M11 16.500h.01M7 13V5M17 13V5M12 13V9',
	power: 'M12 3v8M6.500 6.500a8 8 0 1011 0',
	clock: 'M12 21a9 9 0 100-18 9 9 0 000 18M12 7v5l3.500 2',
	refresh: 'M20 5v5h-5M4 19v-5h5M19 10a7.500 7.500 0 00-13-3L4 9M5 14a7.500 7.500 0 0013 3l2-2',
	pause: 'M9 5v14M15 5v14',
	play: 'M7 4l12 8-12 8z',
	close: 'M5 5l14 14M19 5L5 19',
	search: 'M10.500 17a6.500 6.500 0 100-13 6.500 6.500 0 000 13M15.500 15.500L21 21',
	list: 'M8 6h13M8 12h13M8 18h13M3.500 6h.01M3.500 12h.01M3.500 18h.01',
	right: 'M9 5l7 7-7 7',
	usb: 'M12 21V4M9 7l3-4 3 4M12 17l-5-3v-3M12 14l5-3V8M5.500 11h3M15.500 8h3',
	jack: 'M4 5h16v11h-4v3H8v-3H4zM8 9v3M11 9v3M13 9v3M16 9v3'
};

return baseclass.extend({
	/* Shapes: [ tag, attributes, children ]. Text goes in as text. */
	svg(tag, attrs, ...kids) {
		const el = document.createElementNS('http://www.w3.org/2000/svg', tag);
		Object.entries(attrs || {}).forEach(([ k, v ]) => { if (v != null) typeof v === 'function' ? el.addEventListener(k, v) : el.setAttribute(k, v); });
		el.append(...kids.flat(Infinity).filter(k => k != null && k !== false));
		return el;
	},

	get(name, cls) {
		return this.svg('svg', { 'class': `glyph ${cls || ''}`, viewBox: '0 0 24 24', width: 20, height: 20, fill: 'none', stroke: 'currentColor',
			'stroke-width': 1.8, 'stroke-linecap': 'round', 'stroke-linejoin': 'round', 'aria-hidden': 'true' },
			this.svg('path', { d: PATHS[name] || PATHS.more }));
	}
});
