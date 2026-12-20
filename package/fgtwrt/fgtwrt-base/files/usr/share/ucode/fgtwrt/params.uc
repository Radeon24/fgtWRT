// SPDX-License-Identifier: GPL-2.0-only
// Driver parameters of /etc/config/fgtwrt.
//
// Each catalog of /usr/share/fgtwrt/params/<section>.json describes the
// parameters of one kernel module: type, default of the image, bounds,
// level (basic or expert) and how a value is applied:
//   live     written to /sys/module/<module>/parameters/<name> at once
//            (the driver reads it again at each use), and at load
//   load     given to the module when it is loaded: next boot
//   boot     module loaded before the configuration is mounted: not
//            settable
//   image    set by the image (/etc/modules.d): not settable
//   cmdline  driver built into the kernel, read only: kernel command
//            line only, not settable
//   devlink  a parameter or a trap policer of the devlink instance of the
//            module's device ("devlink": "param", or "policer" with its
//            "id"), set at once with the devlink tool, and again at each
//            start of the service (the driver forgets it at boot)
// The default of a parameter of a driver built into the kernel is the
// value the kernel command line gives it (<module>.<name>=), if any.
// The options of section <section> of /etc/config/fgtwrt (any section
// type) override the defaults of the image; an absent section or option
// leaves the default, nothing is written. A module that is not loaded
// (absent hardware or package) has its section ignored.
//
// Load time values go to a block of /etc/modules.conf (read by
// kmodloader before it loads a module; kept by sysupgrade as a
// configuration file of ubox). Values in /etc/modules.d come after it,
// so the options set there by the image ("image") always win.
//
// FGTWRT_SYSROOT prefixes every /proc, /sys, /etc, /var and /usr path,
// FGTWRT_DEVLINK replaces /usr/sbin/devlink (tests).

'use strict';

import { readfile, writefile, glob, stat, mkdir, rename, unlink, popen } from 'fs';

const ROOT = getenv('FGTWRT_SYSROOT') ?? '';
const CATDIR = ROOT + '/usr/share/fgtwrt/params';
const MODCONF = ROOT + '/etc/modules.conf';
const RUNDIR = ROOT + '/var/run/fgtwrt';
const BOOTBLOCK = RUNDIR + '/modules.boot';
const MANAGED = RUNDIR + '/params.managed';
const BEGIN = '# BEGIN fgtwrt: generated from /etc/config/fgtwrt, do not edit';
const END = '# END fgtwrt';
const SETTABLE = { live: true, load: true, devlink: true };
const DEVLINK = getenv('FGTWRT_DEVLINK') ?? '/usr/sbin/devlink';

// Value of a UCI option or of a sysfs file as an integer, or null.
export function parse(v, p) {
	if (v == null)
		return null;
	v = trim('' + v);
	if (p.type == 'bool') {
		if (match(v, /^(1|y|Y|yes|on|true)$/)) return 1;
		if (match(v, /^(0|n|N|no|off|false)$/)) return 0;
		return null;
	}
	let neg = false;
	if (substr(v, 0, 1) == '-' && p.type == 'int') {
		neg = true;
		v = substr(v, 1);
	}
	let n;
	if (match(v, /^0[xX][0-9a-fA-F]+$/))
		n = hex(substr(v, 2));
	else if (match(v, /^[0-9]+$/))
		n = +v;
	else
		return null;
	if (type(n) != 'int')
		return null;
	return neg ? -n : n;
}

function pow2(n) {
	return n > 0 && (n & (n - 1)) == 0;
}

// Error text for a value out of the bounds of its catalog entry, or null.
export function check(n, p) {
	if (n == null)
		return 'not a number';
	if (p.values)
		return (index(p.values, n) >= 0) ? null : 'not one of ' + join(', ', p.values);
	if (n == 0 && p.zero)
		return null;
	if (n < p.min || n > p.max)
		return sprintf('out of %d..%d%s', p.min, p.max, p.zero ? ' (or 0)' : '');
	if (p.step && n % p.step)
		return sprintf('not a multiple of %d', p.step);
	if (p.pow2 && !pow2(n))
		return 'not a power of two';
	return null;
}

// <module>.<name>=<value> of the kernel command line: { module: { name: value } }
function cmdline() {
	let res = {};
	for (let w in split(trim(readfile(ROOT + '/proc/cmdline') ?? ''), /[ \t\n]+/)) {
		let m = match(w, /^([A-Za-z0-9_-]+)\.([A-Za-z0-9_]+)=(.*)$/);
		if (!m)
			continue;
		let mod = replace(m[1], /-/g, '_');
		res[mod] ??= {};
		res[mod][m[2]] = m[3];
	}
	return res;
}

export function catalogs() {
	let res = [];
	let cl = null;
	for (let f in sort(glob(CATDIR + '/*.json') ?? [])) {
		let c;
		try { c = json(readfile(f)); } catch (e) { continue; }
		if (type(c?.params) != 'array' || !c.section || !c.module)
			continue;
		// built into the kernel: the command line sets the default
		if (c.kmod == null) {
			cl ??= cmdline();
			for (let p in c.params) {
				let v = parse(cl[c.module]?.[p.name], p);
				if (v != null && !check(v, p))
					p.default = v;
			}
		}
		push(res, c);
	}
	return res;
}

function sysdir(c) {
	return ROOT + '/sys/module/' + c.module;
}

function fmt(n, p) {
	return '' + n;
}

// devlink handle ("<bus>/<device>") of the device the module drives,
// from /sys/module/<module>/drivers/<bus>:<driver>/<device>; null if none
function dl_handle(c) {
	for (let d in sort(glob(sysdir(c) + '/drivers/*:*/*') ?? [])) {
		let m = match(d, /\/drivers\/([A-Za-z0-9_-]+):[^\/]+\/([A-Za-z0-9._:-]+)$/);
		if (m && !match(m[2], /^(bind|unbind|uevent|module|new_id|remove_id)$/))
			return m[1] + '/' + m[2];
	}
	return null;
}

function is_devlink(c) {
	for (let p in c.params)
		if (p.apply == 'devlink')
			return true;
	return false;
}

// Values read from devlink, per section (cleared by status() and apply())
let dlcache = {};

function dl_json(args) {
	let f = popen(DEVLINK + ' -j ' + args + ' 2>/dev/null', 'r');
	if (!f)
		return null;
	let t = f.read('all');
	f.close();
	try { return json(t); } catch (e) { return null; }
}

// One object, or the objects of an array, of the device h in section sec
function dl_items(d, sec, h) {
	let x = d?.[sec]?.[h];
	return (type(x) == 'array') ? x : ((type(x) == 'object') ? [ x ] : []);
}

function dl_state(c) {
	if (dlcache[c.section])
		return dlcache[c.section];
	let h = dl_handle(c);
	let st = { handle: h, param: {}, policer: {} };
	if (h) {
		for (let x in dl_items(dl_json('dev param show ' + h), 'param', h))
			for (let v in x.values ?? [])
				if (v.cmode == 'runtime')
					st.param[x.name] = v.value;
		// iproute2 refuses 'trap policer show DEV' without a policer id:
		// dump all policers, dl_items() keeps those of h.
		for (let x in dl_items(dl_json('trap policer show'), 'trap_policer', h))
			st.policer['' + x.policer] = x.rate;
	}
	dlcache[c.section] = st;
	return st;
}

function dl_write(c, p, n) {
	let h = dl_state(c).handle;
	delete dlcache[c.section];
	if (!h)
		return false;
	let cmd = (p.devlink == 'policer') ?
		[ DEVLINK, 'trap', 'policer', 'set', h, 'policer', '' + p.id, 'rate', '' + n ] :
		[ DEVLINK, 'dev', 'param', 'set', h, 'name', p.name, 'value',
		  (p.type == 'bool') ? (n ? 'true' : 'false') : '' + n, 'cmode', 'runtime' ];
	return system(cmd) == 0;
}

export function present(c) {
	if (stat(sysdir(c)) == null)
		return false;
	if (!is_devlink(c))
		return true;
	return stat(DEVLINK) != null && dl_state(c).handle != null;
}

export function current(c, p) {
	if (p.apply == 'devlink') {
		let st = dl_state(c);
		let v = (p.devlink == 'policer') ? st.policer['' + p.id] : st.param[p.name];
		return (v == null) ? null : parse((v === true) ? 1 : ((v === false) ? 0 : v), p);
	}
	let v = readfile(sysdir(c) + '/parameters/' + p.name);
	return (v == null) ? null : parse(v, p);
}

function write(c, p, n) {
	if (p.apply == 'devlink')
		return dl_write(c, p, n);
	return writefile(sysdir(c) + '/parameters/' + p.name, fmt(n, p)) != null;
}

// Wanted values of section c.section: { name: { raw, value, error } }.
function wanted(cursor, c) {
	let res = {};
	let s = cursor.get_all('fgtwrt', c.section);
	if (type(s) != 'object')
		return res;
	for (let p in c.params) {
		let raw = s[p.name];
		if (raw == null)
			continue;
		if (type(raw) == 'array')
			raw = raw[length(raw) - 1];
		let n = parse(raw, p);
		let err = SETTABLE[p.apply] ? check(n, p) :
			sprintf('not settable (%s)', p.apply);
		res[p.name] = { raw, value: err ? null : n, error: err };
	}
	return res;
}

// Options lines of /etc/modules.conf: { kmod: { name: value } }.
function parse_block(text) {
	let res = {};
	let inside = false;
	for (let l in split(text ?? '', '\n')) {
		if (l == BEGIN) { inside = true; continue; }
		if (l == END) { inside = false; continue; }
		let m = inside && match(l, /^options[ \t]+([^ \t]+)[ \t]+(.*)$/);
		if (!m)
			continue;
		res[m[1]] ??= {};
		for (let kv in split(m[2], /[ \t]+/)) {
			let a = match(kv, /^([^=]+)=(.*)$/);
			if (a)
				res[m[1]][a[1]] = a[2];
		}
	}
	return res;
}

function block_of(text) {
	let out = [];
	let inside = false;
	for (let l in split(text ?? '', '\n')) {
		if (l == BEGIN) inside = true;
		if (inside) push(out, l);
		if (l == END) inside = false;
	}
	return join('\n', out);
}

function strip_block(text) {
	let out = [];
	let inside = false;
	for (let l in split(text ?? '', '\n')) {
		if (l == BEGIN) { inside = true; continue; }
		if (l == END) { inside = false; continue; }
		if (!inside) push(out, l);
	}
	while (length(out) && out[length(out) - 1] == '')
		pop(out);
	return join('\n', out);
}

// Block that loads the modules with the wanted values, the block the
// modules of this boot were loaded with, and per parameter its state.
export function status(cursor) {
	dlcache = {};
	let boot = readfile(BOOTBLOCK);
	let loaded = parse_block(boot ?? readfile(MODCONF));
	let res = [];
	let lines = [];
	for (let c in catalogs()) {
		let w = wanted(cursor, c);
		let pres = present(c);
		let opts = [];
		let ps = {};
		for (let p in c.params) {
			let x = w[p.name];
			let cur = pres ? current(c, p) : null;
			let eff = x?.value ?? p.default;
			let st = { current: cur, set: x?.raw, error: x?.error, pending: false };
			if (pres && x?.value != null && c.kmod && p.apply != 'devlink')
				push(opts, p.name + '=' + fmt(x.value, p));
			if (pres && SETTABLE[p.apply]) {
				let atload = loaded[c.kmod]?.[p.name];
				atload = (atload != null) ? parse(atload, p) : p.default;
				if (p.apply == 'load')
					st.pending = (cur != null) ? (cur != eff) : (atload != eff);
				else
					st.pending = (cur != null && cur != eff && x?.value != null);
			}
			ps[p.name] = st;
		}
		if (length(opts))
			push(lines, sprintf('options %s %s', c.kmod, join(' ', opts)));
		push(res, { section: c.section, module: c.module, present: pres, params: ps });
	}
	let block = length(lines) ? join('\n', [ BEGIN, ...lines, END ]) : '';
	return { block, sections: res };
}

function log(msg) {
	warn('fgtwrt: ' + msg + '\n');
}

// Applies the configuration: live values written when they differ from
// the running value, a live value set before and now removed put back to
// the default of the image, block of /etc/modules.conf rewritten when it
// changes. Returns the number of errors.
export function apply(cursor) {
	let errors = 0;
	dlcache = {};
	mkdir(RUNDIR);
	if (stat(BOOTBLOCK) == null)
		writefile(BOOTBLOCK, block_of(readfile(MODCONF)));

	let managed = {};
	try { managed = json(readfile(MANAGED) ?? '{}'); } catch (e) {}
	let nmanaged = {};

	for (let c in catalogs()) {
		let w = wanted(cursor, c);
		for (let name, x in w)
			if (x.error) {
				log(sprintf('%s.%s = "%s": %s, ignored', c.section, name, x.raw, x.error));
				errors++;
			}
		if (!present(c)) {
			if (length(w))
				log((is_devlink(c) && stat(sysdir(c)) != null) ?
					sprintf('%s: no devlink instance of module %s (or no devlink tool), section ignored', c.section, c.module) :
					sprintf('%s: module %s not loaded, section ignored', c.section, c.module));
			continue;
		}
		for (let p in c.params) {
			if (p.apply != 'live' && p.apply != 'devlink')
				continue;
			let key = c.section + '.' + p.name;
			let x = w[p.name];
			let want = x?.value;
			if (want == null && x == null && managed[key])
				want = p.default;
			if (x?.value != null)
				nmanaged[key] = true;
			if (want == null)
				continue;
			let cur = current(c, p);
			if (cur == want)
				continue;
			if (!write(c, p, want)) {
				log(sprintf('%s: cannot write %s', key, fmt(want, p)));
				errors++;
				if (x?.value == null && managed[key])
					nmanaged[key] = true;
				continue;
			}
			let back = current(c, p);
			if (back != want)
				log(sprintf('%s: %s written, %s read back', key, fmt(want, p), back ?? '?'));
			else
				log(sprintf('%s = %s', key, fmt(want, p)));
		}
	}
	writefile(MANAGED, sprintf('%J', nmanaged));

	let st = status(cursor);
	let conf = readfile(MODCONF);
	if (block_of(conf) != st.block) {
		let base = strip_block(conf);
		let text = base + (length(base) ? '\n' : '') + (length(st.block) ? st.block + '\n' : '');
		let tmp = MODCONF + '.fgtwrt';
		if (writefile(tmp, text) == null || !rename(tmp, MODCONF)) {
			log('cannot rewrite /etc/modules.conf');
			unlink(tmp);
			errors++;
		}
	}
	for (let s in st.sections)
		for (let name, x in s.params)
			if (x.pending)
				log(sprintf('%s.%s: applies at the next boot', s.section, name));
	return errors;
}
