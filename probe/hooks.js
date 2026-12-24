'use strict';
let api = null;
function u(name, ret, args) {
  return new NativeFunction(Process.getModuleByName('user32.dll').getExportByName(name), ret, args);
}
function load() {
  if (api) return api;
  api = {
    rect: u('GetWindowRect', 'int', ['pointer', 'pointer']),
    lp: u('GetWindowLongPtrW', 'uint64', ['pointer', 'int']),
    zoomed: u('IsZoomed', 'int', ['pointer']),
    prop: u('GetPropW', 'pointer', ['pointer', 'pointer']),
    cls: u('GetClassNameW', 'int', ['pointer', 'pointer', 'int']),
  };
  return api;
}
const held = Memory.allocUtf16String('StealthMaximizedExStyle');
function className(h) {
  const b = Memory.alloc(256);
  return load().cls(h, b, 120) ? b.readUtf16String() : '';
}
function state(h) {
  const r = Memory.alloc(16);
  if (!load().rect(h, r)) return 'gone';
  const x = r.readS32(), y = r.add(4).readS32();
  return 'rect=(' + x + ',' + y + ') ' + (r.add(8).readS32() - x) + 'x' + (r.add(12).readS32() - y) +
    ' style=' + load().lp(h, -16).toString(16) + ' ex=' + load().lp(h, -20).toString(16) +
    ' zoomed=' + load().zoomed(h) + ' held=' + (load().prop(h, held).isNull() ? 0 : 1);
}
function stack(context) {
  return Thread.backtrace(context, Backtracer.ACCURATE).slice(0, 14).map(a => {
    const m = Process.findModuleByAddress(a);
    return m ? [m.name.toLowerCase(), a.sub(m.base).toUInt32()] : ['?', 0];
  });
}
let n = 0;
function log(text, st) { send({ n: ++n, tid: Process.getCurrentThreadId(), text: text, stack: st }); }

let defer = false;
const inside = {}, pending = {};
const calls = {
  SetWindowPos: a => 'x=' + a[2].toInt32() + ' y=' + a[3].toInt32() + ' cx=' + a[4].toInt32() + ' cy=' + a[5].toInt32() + ' flags=0x' + (a[6].toUInt32()).toString(16),
  MoveWindow: a => 'x=' + a[1].toInt32() + ' y=' + a[2].toInt32() + ' cx=' + a[3].toInt32() + ' cy=' + a[4].toInt32(),
  ShowWindow: a => 'cmd=' + a[1].toInt32(),
  ShowWindowAsync: a => 'cmd=' + a[1].toInt32(),
  SetWindowPlacement: a => 'show=' + a[1].add(8).readU32() + ' normal=(' + a[1].add(28).readS32() + ',' + a[1].add(32).readS32() + ',' + a[1].add(36).readS32() + ',' + a[1].add(40).readS32() + ')',
  SetWindowLongPtrW: a => 'index=' + a[1].toInt32() + ' value=' + a[2].toString(),
};
const user32 = Process.getModuleByName('user32.dll');
Object.keys(calls).forEach(name => {
  Interceptor.attach(user32.getExportByName(name), {
    onEnter(args) {
      this.h = args[0];
      this.on = className(this.h).indexOf('Mozilla') === 0;
      if (!this.on) return;
      if (name === 'SetWindowPos') inside[this.h] = (inside[this.h] || 0) + 1;
      if (defer && name === 'SetWindowLongPtrW' && inside[this.h] && args[1].toInt32() === -20) {
        const now = load().lp(this.h, -20).toNumber();
        if ((now & 0x80) && !(args[2].toUInt32() & 0x80)) {
          pending[this.h] = ptr(args[2].toString());
          args[2] = ptr(now);
          log('DEFER the release to the return of SetWindowPos');
        }
      }
      log('CALL ' + name + ' hwnd=' + this.h + ' ' + calls[name](args) + ' | before ' + state(this.h), stack(this.context));
    },
    onLeave(ret) {
      if (!this.on) return;
      log('RET  ' + name + ' hwnd=' + this.h + ' | ' + state(this.h));
      if (name === 'SetWindowPos' && --inside[this.h] === 0 && pending[this.h]) {
        const value = pending[this.h];
        delete pending[this.h];
        set(this.h, -20, value);
        log('DEFERRED release done | ' + state(this.h));
      }
    },
  });
});

const MESSAGES = { 0x05: 'SIZE', 0x18: 'SHOWWINDOW', 0x1a: 'SETTINGCHANGE', 0x24: 'GETMINMAXINFO', 0x46: 'POSCHANGING', 0x47: 'POSCHANGED', 0x7d: 'STYLECHANGED', 0x7e: 'DISPLAYCHANGE', 0x83: 'NCCALCSIZE' };
function pos(p) {
  return 'x=' + p.add(16).readS32() + ' y=' + p.add(20).readS32() + ' cx=' + p.add(24).readS32() + ' cy=' + p.add(28).readS32() + ' flags=0x' + p.add(32).readU32().toString(16);
}
function hookXul(base, offsets) {
  Object.keys(offsets).forEach(name => {
    const isProc = name.indexOf('WindowProc') >= 0;
    Interceptor.attach(base.add(offsets[name]), {
      onEnter(args) {
        this.on = false;
        if (!isProc) { log('ENTER ' + name); this.on = true; return; }
        const msg = args[1].toUInt32();
        if (!(msg in MESSAGES)) return;
        this.on = true; this.h = args[0]; this.msg = msg; this.lp = args[3];
        const extra = (msg === 0x46 || msg === 0x47) ? ' ' + pos(args[3]) : '';
        log('MSG ' + MESSAGES[msg] + ' hwnd=' + this.h + extra + ' | ' + state(this.h), msg === 0x46 ? stack(this.context) : undefined);
      },
      onLeave(ret) {
        if (!this.on) return;
        if (!isProc) { log('LEAVE ' + name); return; }
        const extra = (this.msg === 0x46) ? ' ' + pos(this.lp) : '';
        log('END ' + MESSAGES[this.msg] + ' hwnd=' + this.h + extra + ' | ' + state(this.h));
      },
    });
  });
}
let offsets = null, done = false;
const set = (h, i, v) => u('SetWindowLongPtrW', 'uint64', ['pointer', 'int', 'pointer'])(h, i, v);
function tryXul() {
  const m = Process.findModuleByName('xul.dll');
  if (!done && offsets && m) { done = true; hookXul(m.base, offsets); log('xul hooked in pid ' + Process.id); }
}
rpc.exports = {
  init(o, d) {
    defer = d;
    offsets = o;
    Process.attachModuleObserver({ onAdded(m) { if (m.name.toLowerCase() === 'xul.dll') tryXul(); } });
    tryXul();
  },
};
