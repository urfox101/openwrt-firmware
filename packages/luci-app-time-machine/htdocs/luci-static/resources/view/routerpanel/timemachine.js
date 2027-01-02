'use strict';
'require view';
'require fs';
'require uci';
'require ui';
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
const CONF = 'time-machine', PASSWORD = '/etc/time-machine/password.new';

return view.extend({
	handleSave: null, handleSaveApply: null, handleReset: null,

	load() {
		return Promise.all([ disks(), uci.load(CONF) ]);
	},

	/* Returns false when nothing has to be changed. */
	async save(values) {
		const changed = Object.entries(values).filter(([ k, v ]) => rp.put(CONF, 'main', k, v)).length;
		if (!changed) return false;
		await uci.save();
		await ui.changes.apply(true);
		return true;
	},

	validate() {
		const errors = [], size = +el('tm-size').value, password = el('tm-password').value, on = el('tm-on').checked;
		if (on && !el('tm-disk').value) errors.push('請選擇要存放備份的硬碟。');
		if (!Number.isInteger(size) || size < 20 || size > 100000) errors.push('容量上限要在 20 到 100000 GB 之間。');
		if (password && !/^[\x20-\x7e]{8,128}$/.test(password)) errors.push('密碼要有 8 個以上的英文、數字或符號。');
		return errors;
	},

	async apply(ev) {
		const b = ev.currentTarget;
		if (!rp.showErrors(this.errors, this.validate())) return;
		b.disabled = true;
		try {
			const password = el('tm-password').value;
			if (password) {
				await fs.write(PASSWORD, `${password}\n`, 384 /* 0600 */);
				await run('/usr/sbin/time-machine', 'password', 'usb', PASSWORD);
				el('tm-password').value = '';
			}
			if (!await this.save({ enabled: el('tm-on').checked ? '1' : '0', disk: el('tm-disk').value, size_gb: el('tm-size').value }))
				ui.addTimeLimitedNotification(null, h('p', {}, password ? '密碼已變更。' : '設定沒有變更。'), 4000, 'info');
		} catch (e) {
			rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]);
		}
		b.disabled = false;
	},

	render([ mounted ]) {
		const get = k => uci.get(CONF, 'main', k), disk = get('disk') || '', on = rp.on(get('enabled'));
		const usable = mounted.filter(d => d[1] === 'ext4' && d[2]).map(d => d[0]), ready = usable.includes(disk);
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		return rp.page(rp.title('status', 'Time Machine'), this.errors,
			rp.section('services', 'Mac 備份', 'Mac 會自動找到這台，在「系統設定」的 Time Machine 加入名為 TimeMachine 的備份磁碟。',
				h('p', {}, !on ? rp.state('idle', '沒有啟用') : ready ? rp.state('good', '可以備份') : rp.state('wait', `等待硬碟 ${disk} 接上`)),
				mounted.length && !usable.length ? h('p', { 'class': 'rp-hint' }, '接上的硬碟不是 ext4 或只能讀取。備份需要 ext4，改格式會清除硬碟上的所有資料，請先備份。') : null,
				h('div', { 'class': 'rp-form' },
					rp.row('備份', rp.toggle('tm-on', on, '啟用')),
					rp.row('硬碟', rp.select('tm-disk', [ [ '', '請選擇' ], ...usable.map(d => [ d, d ]) ], disk), '只列出 ext4 格式的硬碟。'),
					rp.row('容量上限（GB）', rp.input('tm-size', get('size_gb') || '500', { 'inputmode': 'numeric' }), '用滿後 Mac 會自動刪除最舊的備份。建議是 Mac 硬碟的兩倍。'),
					rp.row('帳號', h('span', {}, 'usb')),
					rp.row('密碼', rp.password('tm-password', ''), '留空就不會變更。這也是 USB 網路分享的密碼，變更後電腦要重新登入。'))),
			h('div', { 'class': 'rp-actions' }, btn('套用本頁面設定', ev => this.apply(ev), 'rp-btn-main')));
	}
});
