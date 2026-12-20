// SPDX-License-Identifier: GPL-2.0-only
// Driver parameters of /etc/config/fgtwrt, one section per catalog of
// /usr/share/fgtwrt/params whose module is loaded. An empty field keeps
// the default of the image (the option is removed; a section left without
// option is removed too). Values the driver takes at run time apply when
// the configuration is applied (reload of the fgtwrt service); the others
// at the next boot ("restart required"). Diagnostic and test parameters
// are under "Expert". Devlink settings (host protection of the network
// processor) apply at once, and again at each boot.
'use strict';
'require view';
'require form';
'require rpc';
'require uci';

const callParams = rpc.declare({
	object: 'luci.fgtwrt',
	method: 'params'
});

const SETTABLE = { live: true, load: true, devlink: true };

const FIXED = {
	boot: _('fixed at boot (module loaded before the configuration)'),
	image: _('set by the image'),
	cmdline: _('built into the kernel: kernel command line only')
};

function parseValue(v, p) {
	if (v == null || v === '')
		return null;
	v = String(v).trim();
	if (p.type == 'bool')
		return /^(1|y|Y|yes|on|true)$/.test(v) ? 1 : (/^(0|n|N|no|off|false)$/.test(v) ? 0 : NaN);
	if (!/^-?(0[xX][0-9a-fA-F]+|[0-9]+)$/.test(v))
		return NaN;
	const neg = v[0] == '-';
	const n = Number(neg ? v.slice(1) : v);
	return neg ? -n : n;
}

// Same rules as fgtwrt-params (check() of the library).
function checkValue(n, p) {
	if (isNaN(n))
		return _('Expecting a number');
	if (p.values)
		return p.values.includes(n) ? true : _('Expecting one of %s').format(p.values.join(', '));
	if (n == 0 && p.zero)
		return true;
	if (n < p.min || n > p.max)
		return _('Expecting a value from %d to %d%s').format(p.min, p.max, p.zero ? _(' (or 0)') : '');
	if (p.step && n % p.step)
		return _('Expecting a multiple of %d').format(p.step);
	if (p.pow2 && (n & (n - 1)) != 0)
		return _('Expecting a power of two');
	return true;
}

function shown(n, p) {
	if (n == null)
		return '-';
	if (p.type == 'bool')
		return n ? _('on') : _('off');
	return String(n);
}

function badge(text, cls) {
	return '<span class="label %s">%s</span>'.format(cls, text);
}

function describe(p, st) {
	const parts = [ p.desc ];
	parts.push(_('Default: %s.').format(shown(p.default, p)));
	if (st?.current != null)
		parts.push(_('Running: %s.').format(shown(st.current, p)));
	parts.push((p.apply == 'live' || p.apply == 'devlink') ? _('Applies at once.') : _('Applies at the next boot.'));
	if (p.test)
		parts.push(badge(_('test only'), 'warning'));
	if (st?.pending)
		parts.push(badge(_('restart required'), 'notice'));
	if (st?.error)
		parts.push(badge(_('ignored: %s').format(st.error), 'danger'));
	return parts.join(' ');
}

return view.extend({
	load: function() {
		return Promise.all([ callParams(), uci.load('fgtwrt') ]);
	},

	render: function(data) {
		const res = data[0] ?? {};
		const byName = {};
		for (const s of res.sections ?? [])
			byName[s.section] = s;

		const m = new form.Map('fgtwrt', _('Driver settings'),
			_('Parameters of the drivers of this board. An empty field keeps the default of the image; nothing is written until a value is set. Values marked "applies at once" take effect when the configuration is applied, the others at the next boot.'));

		// A section of a loaded module is created in the local changes
		// only (each load, the one after a save included), so that its
		// fields show; cleanup() drops it again if it stays empty.
		const ensure = () => {
			for (const c of res.catalogs ?? [])
				if (byName[c.section]?.present && !uci.get('fgtwrt', c.section))
					uci.add('fgtwrt', 'params', c.section);
		};
		ensure();
		const loadChildren = m.loadChildren;
		m.loadChildren = function() {
			ensure();
			return loadChildren.apply(this, arguments);
		};

		for (const c of res.catalogs ?? []) {
			const st = byName[c.section];
			if (!st?.present)
				continue;

			const s = m.section(form.NamedSection, c.section, null, c.title);
			s.addremove = false;
			s.tab('basic', _('Settings'));
			s.tab('expert', _('Expert'));

			for (const p of c.params) {
				const ps = st.params?.[p.name];
				const tab = p.level == 'basic' ? 'basic' : 'expert';
				let o;

				if (!SETTABLE[p.apply]) {
					o = s.taboption('expert', form.DummyValue, '_' + p.name, p.name);
					o.cfgvalue = () => '%s (%s)'.format(shown(ps?.current ?? p.default, p), FIXED[p.apply] ?? p.apply);
					o.description = p.desc;
					continue;
				}

				if (p.type == 'bool' || p.values) {
					o = s.taboption(tab, form.ListValue, p.name, p.name);
					o.value('', _('default (%s)').format(shown(p.default, p)));
					if (p.type == 'bool') {
						o.value('1', _('on'));
						o.value('0', _('off'));
					}
					else {
						for (const v of p.values)
							o.value(String(v));
					}
				}
				else {
					o = s.taboption(tab, form.Value, p.name, p.name);
					o.placeholder = String(p.default);
					o.validate = function(section_id, value) {
						return (value === '') ? true : checkValue(parseValue(value, p), p);
					};
				}
				o.rmempty = true;
				o.description = describe(p, ps);
			}
		}

		if (!(res.catalogs ?? []).length)
			m.description = _('No driver parameter catalog on this board.');

		this.map = m;
		return m.render();
	},

	// Sections without any option go away: an untouched section is not
	// written (the defaults of the image stay, nothing in the file).
	cleanup: function() {
		for (const c of uci.sections('fgtwrt', 'params')) {
			const own = Object.keys(c).filter((k) => k[0] != '.');
			if (!own.length)
				uci.remove('fgtwrt', c['.name']);
		}
	},

	handleSave: function(ev) {
		return this.map.save(() => this.cleanup());
	}
});
