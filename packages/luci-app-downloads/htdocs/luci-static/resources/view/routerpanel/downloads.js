'use strict';
'require view';
'require fs';
'require uci';
'require ui';
'require poll';
'require routerpanel.common as rp';

const h = rp.h;
const el = id => document.getElementById(id);
const btn = (text, fn, extra, attrs) => h('button', Object.assign({ 'type': 'button', 'class': `rp-btn ${extra || ''}`, 'click': fn }, attrs || {}), text);
/* Programs answer with an exit code and say on stderr what is wrong. */
const run = (path, ...args) => fs.exec(path, args).then(r => {
	if (r.code) throw new Error((r.stderr || `exit ${r.code}`).trim());
	return r.stdout || '';
});
/* What usb-disk has mounted: [ name, file system, writable ] */
const disks = () => fs.read('/proc/mounts').catch(() => '').then(t => t.split('\n').map(l => l.split(' ')).filter(f => /^\/mnt\/usb\/[a-z0-9]+$/.test(f[1] || ''))
	.map(f => [ f[1].slice(9), f[2], /^rw(,|$)/.test(f[3]) ]));
const CONF = 'downloads', UPLOAD = '/tmp/downloads-upload.torrent';
const ctl = (...args) => run('/usr/sbin/downloads', ...args);
const size = n => n >= 1e9 ? `${(n / 1e9).toFixed(2)} GB` : n >= 1e6 ? `${(n / 1e6).toFixed(1)} MB` : `${Math.ceil(n / 1e3)} KB`;
const WHY = {
	'not an address': '網址格式不正確。', 'not a magnet link': '磁力連結格式不正確。', 'not a torrent file': '這不是有效的種子檔。', 'the list is full': '清單已滿，請先移除一些項目。',
	'the service does not run': '下載服務沒有執行。', 'there is no such download': '這個項目已經不在清單裡。',
	'No tracker is named, so nobody can be found.': '這個連結沒有附上 tracker，無法找到其他人。請改用種子檔或有 tracker 的連結。',
	'A file is too large for this disk: FAT32 ends at 4 GB.': '檔案超過 4 GB，FAT32 硬碟存不下。', 'No space left on device': '硬碟空間不足。'
};
const why = text => WHY[String(text).replace(/^downloads: /, '')] || String(text);

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ disks(), this.fetch(), uci.load(CONF) ]);
	},

	fetch() {
		return ctl('list').then(JSON.parse).catch(() => null);
	},

	/* Returns false when nothing has to be changed. */
	async save(values) {
		const changed = Object.entries(values).filter(([ k, v ]) => rp.put(CONF, 'main', k, v)).length;
		if (!changed) return false;
		await uci.save();
		await ui.changes.apply(true);
		return true;
	},

	async act(ev, work) {
		const b = ev.currentTarget;
		b.disabled = true;
		let good = true;
		try {
			await work();
			rp.showErrors(this.errors, []);
		} catch (e) {
			good = false;
			rp.showErrors(this.errors, [ `沒有完成：${why(e.message)}` ]);
		}
		this.show(await this.fetch());
		b.disabled = false;
		return good;
	},

	describe(t) {
		const part = t.size ? `${size(t.done)} / ${size(t.size)}（${Math.floor(t.done / t.size * 100)}%）` : t.done ? size(t.done) : '';
		const left = t.speed > 0 && t.size > t.done ? `，剩下約 ${rp.duration((t.size - t.done) / t.speed)}` : '';
		switch (t.state) {
		case 'queued': return rp.state('idle', '等待中');
		case 'paused': return rp.state('wait', '已暫停');
		case 'done': return rp.state('good', `完成${t.size ? `，${size(t.size)}` : ''}`);
		case 'failed': return rp.state('fail', `失敗：${why(t.error)}`);
		}
		if (t.phase === 'metadata') return rp.state('wait', `正在取得種子內容，已連上 ${t.peers} 人`);
		if (t.phase === 'checking') return rp.state('wait', '正在檢查已有的檔案');
		return rp.state('good', `${part || '連線中'}${t.speed > 0 ? `，每秒 ${size(t.speed)}` : ''}${left}${t.kind === 'url' ? '' : `，已連上 ${t.peers} 人`}`);
	},

	show(s) {
		this.adding.hidden = !s;
		if (!s) {
			this.list.replaceChildren(h('p', {}, rp.state('idle', rp.on(uci.get(CONF, 'main', 'enabled')) ? '服務沒有執行，請確認已選擇硬碟。' : '沒有啟用，請在下面的設定開啟。')));
			return;
		}
		const small = (text, t, fn) => btn(text, fn, 'rp-btn-small', { 'aria-label': `${text} ${t.name}` });
		this.list.replaceChildren(
			h('p', {}, s.problem ? rp.state('fail', s.problem === 'no disk' ? '硬碟沒有接上，接上後會自動繼續。' : `無法寫入硬碟：${s.problem}`) :
				rp.state('good', `存到 ${s.directory}${s.free != null ? `，剩餘 ${size(s.free)}` : ''}`)),
			s.tasks.length ? h('ul', { 'class': 'rp-clients rp-rules' }, s.tasks.map(t => h('li', {}, h('strong', {}, t.name), h('span', {}, this.describe(t)), h('div', { 'class': 'rp-inline' },
				t.state === 'active' || t.state === 'queued' ? small('暫停', t, ev => this.act(ev, () => ctl('pause', String(t.id)))) : null,
				t.state === 'paused' || t.state === 'failed' ? small(t.state === 'failed' ? '重試' : '繼續', t, ev => this.act(ev, () => ctl('resume', String(t.id)))) : null,
				small('移除', t, async ev => {
					const b = ev.currentTarget;
					if (t.state === 'done' || await rp.confirm('移除下載', [ `停止並移除「${t.name}」？`, t.kind === 'url' ? '沒有下載完的檔案會一起刪除。' : '已經下載的部分會留在硬碟上。' ], '移除', true))
						await this.act({ currentTarget: b }, () => ctl('remove', String(t.id)));
				}))))) : h('p', { 'class': 'rp-empty' }, '目前沒有下載。'));
	},

	async add(ev) {
		const text = el('dl-url').value.trim();
		if (!/^(https?:\/\/|ftps?:\/\/|magnet:\?)\S+$/.test(text)) return rp.showErrors(this.errors, [ '請貼上 http、https、ftp 網址或磁力連結。' ]);
		if (await this.act(ev, () => ctl('add', text))) el('dl-url').value = '';
	},

	upload(ev) {
		return this.act(ev, async () => {
			await ui.uploadFile(UPLOAD);
			try { await ctl('add-file', UPLOAD); }
			finally { await fs.remove(UPLOAD).catch(() => {}); }
		});
	},

	async apply(ev) {
		const b = ev.currentTarget, number = (id, most) => /^\d{1,7}$/.test(el(id).value) && +el(id).value <= most, errors = [];
		if (el('dl-on').checked && !el('dl-disk').value) errors.push('請選擇要存放檔案的硬碟。');
		if (!number('dl-down', 4000000) || !number('dl-up', 4000000)) errors.push('速度上限要填數字，0 表示不限制。');
		if (!rp.showErrors(this.errors, errors)) return;
		b.disabled = true;
		try {
			if (!await this.save({ enabled: el('dl-on').checked ? '1' : '0', disk: el('dl-disk').value, active: el('dl-active').value, down_kb: el('dl-down').value, up_kb: el('dl-up').value }))
				ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
		} catch (e) {
			rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]);
		}
		b.disabled = false;
	},

	render([ mounted, state ]) {
		const get = k => uci.get(CONF, 'main', k), usable = mounted.filter(d => d[2]).map(d => [ d[0], `${d[0]}（${d[1]}）` ]);
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		this.list = h('div', { 'aria-live': 'polite' });
		this.adding = rp.section('internet', '新增下載', '支援 HTTP、HTTPS、FTP 網址、磁力連結和種子檔。', h('div', { 'class': 'rp-inline' },
			rp.input('dl-url', '', { 'placeholder': 'https:// 或 magnet:', 'aria-label': '網址或磁力連結', 'spellcheck': 'false', 'maxlength': 8000 }),
			btn('下載', ev => this.add(ev), 'rp-btn-go'), btn('選擇種子檔', ev => this.upload(ev))),
			h('p', { 'class': 'rp-hint' }, 'BT 下載時也會把已有的部分上傳給別人，完成後就停止。請只下載你有權取得的內容。'));
		this.show(state);
		poll.add(() => this.fetch().then(s => this.show(s)), 5);
		return rp.page(rp.title('package', '下載'), this.errors,
			rp.section('status', '下載清單', '關掉這個網頁或電腦後會繼續下載。', this.list), this.adding,
			rp.section('tools', '設定', null, h('div', { 'class': 'rp-form' },
				rp.row('下載服務', rp.toggle('dl-on', rp.on(get('enabled')), '啟用')),
				rp.row('硬碟', rp.select('dl-disk', [ [ '', '請選擇' ], ...usable ], get('disk') || ''), '檔案會放在硬碟的 Downloads 目錄。'),
				rp.row('同時下載', rp.select('dl-active', [ 1, 2, 3, 4, 5 ].map(n => [ String(n), `${n} 個` ]), get('active') || '2')),
				rp.row('下載上限（KB/秒）', rp.input('dl-down', get('down_kb') || '0', { 'inputmode': 'numeric' }), '每個下載各自計算，0 表示不限制。'),
				rp.row('上傳上限（KB/秒）', rp.input('dl-up', get('up_kb') || '100', { 'inputmode': 'numeric' }), '只用於 BT，每個下載各自計算，0 表示不限制。')),
				h('div', { 'class': 'rp-actions' }, btn('套用設定', ev => this.apply(ev), 'rp-btn-main'))));
	}
});
