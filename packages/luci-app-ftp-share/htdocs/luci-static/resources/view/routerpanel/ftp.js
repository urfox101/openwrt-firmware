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
const CONF = 'ftp-share', PASSWORD = '/etc/ftp-share/password';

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
		const errors = [], port = +el('ftp-port').value, password = el('ftp-password').value;
		if (!/^[A-Za-z0-9._-]{1,32}$/.test(el('ftp-user').value)) errors.push('帳號只能用英文、數字、點、底線和減號，最多 32 個字。');
		if (!Number.isInteger(port) || port < 1 || port > 65535) errors.push('連接埠要在 1 到 65535 之間。');
		if (password && !/^[\x20-\x7e]{8,128}$/.test(password)) errors.push('密碼要有 8 個以上的英文、數字或符號。');
		if (el('ftp-on').checked && !password && !rp.on(uci.get(CONF, 'main', 'password_set'))) errors.push('第一次啟用要先設定密碼。');
		return errors;
	},

	async apply(ev) {
		const b = ev.currentTarget;
		if (!rp.showErrors(this.errors, this.validate())) return;
		b.disabled = true;
		try {
			const password = el('ftp-password').value, values = {
				enabled: el('ftp-on').checked ? '1' : '0', user: el('ftp-user').value, port: el('ftp-port').value, read_only: el('ftp-ro').checked ? '1' : '0'
			};
			if (password) {
				await fs.write(`${PASSWORD}.new`, `${password}\n`, 384 /* 0600 */);
				await run('/usr/sbin/ftp-share', 'passwd', PASSWORD);
				/* Changes with every new password, so the service starts again with it. */
				values.password_set = '1';
				values.password_time = String(Date.now());
				el('ftp-password').value = '';
			}
			if (!await this.save(values)) ui.addTimeLimitedNotification(null, h('p', {}, '設定沒有變更。'), 4000, 'info');
		} catch (e) {
			rp.showErrors(this.errors, [ `沒有完成：${e.message}` ]);
		}
		b.disabled = false;
	},

	render([ mounted ]) {
		const get = k => uci.get(CONF, 'main', k);
		this.errors = h('div', { 'class': 'rp-alert', 'role': 'alert', 'hidden': '' });
		return rp.page(rp.title('forward', 'FTP'), this.errors,
			rp.section('services', 'FTP 伺服器', '讓家裡的裝置用 FTP 存取 USB 硬碟，只有區網連得到。', 
				h('p', {}, mounted.length ? rp.state('good', `已接上：${mounted.map(d => d[0]).join('、')}`) : rp.state('idle', '目前沒有接上硬碟')),
				h('div', { 'class': 'rp-form' },
					rp.row('FTP', rp.toggle('ftp-on', rp.on(get('enabled')), '啟用'), 'FTP 不加密，密碼和檔案會以明文在區網傳送，請不要使用和其他地方相同的密碼。'),
					rp.row('帳號', rp.input('ftp-user', get('user') || 'usb', { 'maxlength': 32, 'spellcheck': 'false' })),
					rp.row('密碼', rp.password('ftp-password', ''), rp.on(get('password_set')) ? '已經設定。留空就不會變更。' : '8 個以上的英文、數字或符號。'),
					rp.row('權限', rp.toggle('ftp-ro', rp.on(get('read_only')), '只能讀取')),
					rp.row('連接埠', rp.input('ftp-port', get('port') || '21', { 'inputmode': 'numeric' })))),
			h('p', { 'class': 'rp-hint' }, '連線程式要使用被動模式（PASV）。'),
			h('div', { 'class': 'rp-actions' }, btn('套用本頁面設定', ev => this.apply(ev), 'rp-btn-main')));
	}
});
