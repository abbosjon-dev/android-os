// Nur OS — brauzer: Web Audio API (JavaScript tomoni).
// Graf C'da (webaudio.c): bu yerdagi sinflar D.wa(op, …) orqali uni boshqaradi.
// tools/js2c.py bu faylni webaudio_js.c ga aylantiradi (Makefile o'zi bajaradi).
(function (D) {
'use strict';
const g = globalThis, W = D.wa;
const OP = { CTX_NEW: 1, CTX_STATE: 2, CTX_TIME: 3, NODE_NEW: 4, CONNECT: 5, DISCONNECT: 6, PSET: 7, PGET: 8, PEV: 9, PCANCEL: 10,
  START: 11, STOP: 12, SETI: 13, SETN: 14, FREE: 15, BUF_UP: 16, BUF_REL: 17, SETBUF: 18, DECODE: 19, BUF_GET: 20, ANALYSER: 21,
  WAVE: 22, RENDER: 23, EVENTS: 24, GETN: 25 };
const T = { DEST: 0, OSC: 1, GAIN: 2, BUFSRC: 3, CONST: 4, PAN: 5, BIQUAD: 6, DELAY: 7, ANALYSER: 8, COMP: 9, SHAPER: 10, MEDIA: 11, PANNER: 12 };
const captured = new WeakMap(); // <audio> → uning MediaElementAudioSourceNode'i (element yashaguncha tugun ham)
function report(e) { D.log('Xato:', e && e.stack ? String(e) + '\n' + e.stack : String(e)); }
function err(name, msg) { const e = new Error(msg); e.name = name; return e; }
function ev(type) { return typeof g.Event === 'function' ? new g.Event(type) : { type }; }
const FR = typeof FinalizationRegistry === 'function';
const nodeReg = FR ? new FinalizationRegistry(id => { try { W(OP.FREE, id); } catch (e) {} }) : null;
const bufReg = FR ? new FinalizationRegistry(h => { try { if (h.id) W(OP.BUF_REL, h.id); } catch (e) {} }) : null;
const ctxReg = FR ? new FinalizationRegistry(id => { try { W(OP.CTX_STATE, id, 3); } catch (e) {} }) : null;
const live = new Map(); // ijro etilayotgan manbalar: tugaguncha JS obyekti ham yashaydi

class ET {
  constructor() { Object.defineProperty(this, '_l', { value: {}, writable: true }); }
  addEventListener(t, f, o) {
    if (!f) return;
    const l = this._l[t] || (this._l[t] = []);
    if (!l.some(x => x.f === f)) l.push({ f, once: !!(o && typeof o === 'object' && o.once) });
  }
  removeEventListener(t, f) { if (this._l[t]) this._l[t] = this._l[t].filter(x => x.f !== f); }
  dispatchEvent(e) {
    try { if (!e.target) Object.defineProperty(e, 'target', { value: this, configurable: true }); } catch (x) {}
    try { Object.defineProperty(e, 'currentTarget', { value: this, configurable: true }); } catch (x) {}
    const h = this['on' + e.type];
    if (typeof h === 'function') try { h.call(this, e); } catch (x) { report(x); }
    for (const x of (this._l[e.type] || []).slice()) {
      if (x.once) this.removeEventListener(e.type, x.f);
      try { typeof x.f === 'function' ? x.f.call(this, e) : x.f.handleEvent(e); } catch (y) { report(y); }
    }
    return true;
  }
}

function finite(v, what) { v = +v; if (!isFinite(v)) throw new TypeError(what + ': chekli son kerak'); return v; }

class AudioParam {
  constructor(n, i, def, min, max, rate) {
    // tugun obyektiga havola saqlanmaydi (aylana bo'lmasin — tugun darhol yig'iladi)
    Object.defineProperties(this, { _n: { value: { _id: n._id, context: n.context } }, _i: { value: i } });
    this.defaultValue = def; this.minValue = min; this.maxValue = max; this.automationRate = rate || 'a-rate';
  }
  get value() { return W(OP.PGET, this._n._id, this._i); }
  set value(v) { W(OP.PSET, this._n._id, this._i, finite(v, 'AudioParam.value')); }
  _ev(type, v, t, c) { W(OP.PEV, this._n._id, this._i, type, finite(v, 'qiymat'), finite(t, 'vaqt'), c || 0); return this; }
  setValueAtTime(v, t) { return this._ev(0, v, t); }
  linearRampToValueAtTime(v, t) { return this._ev(1, v, t); }
  exponentialRampToValueAtTime(v, t) { return this._ev(2, v, t); }
  setTargetAtTime(v, t, c) { return this._ev(3, v, t, finite(c, 'timeConstant')); }
  setValueCurveAtTime(vals, t, d) {
    vals = Array.from(vals, Number); t = finite(t, 'vaqt'); d = finite(d, 'davomiylik');
    if (vals.length < 2 || !(d > 0)) throw err('InvalidStateError', 'setValueCurveAtTime: kamida 2 qiymat va musbat davomiylik');
    const n = Math.min(vals.length, 48), L = vals.length - 1;
    this.setValueAtTime(vals[0], t);
    for (let i = 1; i < n; i++) { const k = Math.round(i * L / (n - 1)); this.linearRampToValueAtTime(vals[k], t + d * k / L); }
    return this;
  }
  cancelScheduledValues(t) { W(OP.PCANCEL, this._n._id, this._i, finite(t, 'vaqt'), 0); return this; }
  cancelAndHoldAtTime(t) { W(OP.PCANCEL, this._n._id, this._i, finite(t, 'vaqt'), 1); return this; }
}

class AudioNode extends ET {
  constructor(ctx, type, nin, nout, extra) {
    super();
    if (!(ctx instanceof BaseAudioContext)) throw new TypeError('AudioNode: BaseAudioContext kerak');
    Object.defineProperty(this, 'context', { value: ctx, enumerable: true });
    this.numberOfInputs = nin; this.numberOfOutputs = nout;
    this.channelCount = 2; this.channelCountMode = 'max'; this.channelInterpretation = 'speakers';
    const id = type === T.DEST ? W(OP.CTX_TIME, ctx._id, 1) : W(OP.NODE_NEW, ctx._id, type, extra);
    Object.defineProperty(this, '_id', { value: id });
    if (type !== T.DEST && nodeReg) nodeReg.register(this, id);
  }
  connect(dst) {
    if (dst instanceof AudioParam) {
      if (dst._n.context !== this.context) throw err('InvalidAccessError', 'connect: boshqa AudioContext');
      W(OP.CONNECT, this._id, dst._n._id, dst._i); return undefined;
    }
    if (!(dst instanceof AudioNode)) throw new TypeError('connect: AudioNode yoki AudioParam kerak');
    if (dst.context !== this.context) throw err('InvalidAccessError', 'connect: boshqa AudioContext');
    if (this.numberOfOutputs === 0 || dst.numberOfInputs === 0) throw err('IndexSizeError', 'connect: chiqish yoki kirish yo‘q');
    W(OP.CONNECT, this._id, dst._id, -1);
    return dst;
  }
  disconnect(dst) {
    if (dst === undefined || typeof dst === 'number') { W(OP.DISCONNECT, this._id, 0, -1); return; }
    if (dst instanceof AudioParam) W(OP.DISCONNECT, this._id, dst._n._id, dst._i);
    else if (dst instanceof AudioNode) W(OP.DISCONNECT, this._id, dst._id, -1);
    else throw new TypeError('disconnect: AudioNode yoki AudioParam kerak');
  }
}
function applyOpts(n, o) {
  if (!o || typeof o !== 'object') return;
  for (const k of Object.keys(o)) {
    if (k === 'channelCount' || k === 'channelCountMode' || k === 'channelInterpretation') { n[k] = o[k]; continue; }
    if (n[k] instanceof AudioParam) n[k].value = o[k];
    else if (k in n && k !== 'context') n[k] = o[k];
  }
}

class AudioDestinationNode extends AudioNode {
  constructor(ctx) { super(ctx, T.DEST, 1, 0); this.maxChannelCount = 2; this.channelCountMode = 'explicit'; }
}

class AudioScheduledSourceNode extends AudioNode {
  constructor(ctx, type) { super(ctx, type, 0, 1); this.onended = null; Object.defineProperty(this, '_st', { value: 0, writable: true }); }
  start(when, offset, duration) {
    if (this._st) throw err('InvalidStateError', 'start() faqat bir marta chaqiriladi');
    when = when === undefined ? 0 : +when;
    if (!(when >= 0)) throw new RangeError('start: vaqt manfiy bo‘lmasligi kerak');
    this._st = 1;
    this._prestart && this._prestart();
    W(OP.START, this._id, when, offset === undefined ? 0 : +offset, duration === undefined ? -1 : +duration);
    live.set(this._id, this);
  }
  stop(when) {
    if (!this._st) throw err('InvalidStateError', 'stop() start()dan oldin chaqirildi');
    when = when === undefined ? 0 : +when;
    if (!(when >= 0)) throw new RangeError('stop: vaqt manfiy bo‘lmasligi kerak');
    W(OP.STOP, this._id, when);
  }
}

const WAVES = ['sine', 'square', 'sawtooth', 'triangle', 'custom'];
class PeriodicWave {
  constructor(ctx, o) {
    o = o || {};
    const re = o.real ? Float32Array.from(o.real) : null, im = o.imag ? Float32Array.from(o.imag) : null;
    if (re && im && re.length !== im.length) throw err('IndexSizeError', 'PeriodicWave: real va imag uzunligi teng bo‘lsin');
    const n = Math.min(Math.max(re ? re.length : 0, im ? im.length : 0), 1024);
    const t = new Float32Array(2048);
    for (let k = 1; k < n; k++) {
      const a = re ? re[k] : 0, b = im ? im[k] : 0;
      if (!a && !b) continue;
      for (let i = 0; i < 2048; i++) { const ph = 2 * Math.PI * k * i / 2048; t[i] += a * Math.cos(ph) + b * Math.sin(ph); }
    }
    if (!o.disableNormalization) { let m = 0; for (let i = 0; i < 2048; i++) m = Math.max(m, Math.abs(t[i])); if (m > 0) for (let i = 0; i < 2048; i++) t[i] /= m; }
    Object.defineProperty(this, '_t', { value: t });
  }
}
class OscillatorNode extends AudioScheduledSourceNode {
  constructor(ctx, o) {
    super(ctx, T.OSC);
    const ny = ctx.sampleRate / 2;
    this.frequency = new AudioParam(this, 0, 440, -ny, ny);
    this.detune = new AudioParam(this, 1, 0, -153600, 153600);
    Object.defineProperty(this, '_type', { value: 'sine', writable: true });
    if (o) {
      if (o.periodicWave) this.setPeriodicWave(o.periodicWave);
      else if (o.type) this.type = o.type;
      if (o.frequency !== undefined) this.frequency.value = o.frequency;
      if (o.detune !== undefined) this.detune.value = o.detune;
    }
  }
  get type() { return this._type; }
  set type(v) {
    const i = WAVES.indexOf(String(v));
    if (i < 0) return;
    if (i === 4) throw err('InvalidStateError', 'custom turi uchun setPeriodicWave() ishlating');
    this._type = WAVES[i]; W(OP.SETI, this._id, 1, i);
  }
  setPeriodicWave(w) {
    if (!(w instanceof PeriodicWave)) throw new TypeError('setPeriodicWave: PeriodicWave kerak');
    W(OP.WAVE, this._id, w._t); this._type = 'custom';
  }
}

class AudioBuffer {
  constructor(o) {
    o = o || {};
    const n = o.numberOfChannels === undefined ? 1 : o.numberOfChannels | 0, l = o.length | 0, r = +o.sampleRate;
    if (!(n >= 1 && n <= 32)) throw err('NotSupportedError', 'AudioBuffer: numberOfChannels 1..32');
    if (!(l > 0)) throw err('NotSupportedError', 'AudioBuffer: length musbat bo‘lsin');
    if (!(r >= 3000 && r <= 768000)) throw err('NotSupportedError', 'AudioBuffer: sampleRate 3000..768000');
    Object.defineProperties(this, {
      numberOfChannels: { value: n, enumerable: true }, length: { value: l, enumerable: true }, sampleRate: { value: r, enumerable: true },
      _ch: { value: new Array(n).fill(null) }, _h: { value: { id: 0, nch: 0 } }, _dirty: { value: true, writable: true },
    });
    if (bufReg) bufReg.register(this, this._h);
  }
  get duration() { return this.length / this.sampleRate; }
  _data(c) {
    let a = this._ch[c];
    if (!a) {
      const ab = this._h.id && c < this._h.nch ? W(OP.BUF_GET, this._h.id, c) : null;
      a = ab ? new Float32Array(ab) : new Float32Array(this.length);
      this._ch[c] = a;
    }
    return a;
  }
  getChannelData(c) {
    c = +c;
    if (!(c >= 0 && c < this.numberOfChannels)) throw err('IndexSizeError', 'getChannelData: kanal raqami noto‘g‘ri');
    this._dirty = true; // qaytarilgan massivga yozilishi mumkin
    return this._data(c | 0);
  }
  copyFromChannel(dst, c, s) {
    c = c | 0; s = s | 0;
    if (c < 0 || c >= this.numberOfChannels || s < 0 || s >= this.length) throw err('IndexSizeError', 'copyFromChannel: noto‘g‘ri kanal yoki joy');
    const d = this._data(c);
    dst.set(d.subarray(s, s + Math.min(dst.length, this.length - s)));
  }
  copyToChannel(src, c, s) {
    c = c | 0; s = s | 0;
    if (c < 0 || c >= this.numberOfChannels || s < 0 || s >= this.length) throw err('IndexSizeError', 'copyToChannel: noto‘g‘ri kanal yoki joy');
    const d = this._data(c);
    d.set(src.subarray(0, Math.min(src.length, this.length - s)), s);
    this._dirty = true;
  }
  _acquire() { // manba bufer mazmunini "oladi" (keyingi yozuvlar unga ta'sir qilmaydi)
    if (this._h.id && !this._dirty) return this._h.id;
    const c1 = this.numberOfChannels > 1 ? this._data(1) : null;
    const id = W(OP.BUF_UP, this.sampleRate, this._data(0), c1);
    if (this._h.id) W(OP.BUF_REL, this._h.id);
    this._h.id = id; this._h.nch = c1 ? 2 : 1; this._dirty = false;
    return id;
  }
  static _wrap(id, len, rate, nch) {
    const b = new AudioBuffer({ numberOfChannels: nch, length: len, sampleRate: rate });
    b._h.id = id; b._h.nch = nch; b._dirty = false;
    return b;
  }
}

class AudioBufferSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, o) {
    super(ctx, T.BUFSRC);
    this.playbackRate = new AudioParam(this, 0, 1, -3.4e38, 3.4e38, 'k-rate');
    this.detune = new AudioParam(this, 1, 0, -3.4e38, 3.4e38, 'k-rate');
    Object.defineProperties(this, { _buf: { value: null, writable: true }, _loop: { value: false, writable: true },
      _ls: { value: 0, writable: true }, _le: { value: 0, writable: true } });
    applyOpts(this, o);
  }
  get buffer() { return this._buf; }
  set buffer(b) {
    if (b !== null && !(b instanceof AudioBuffer)) throw new TypeError('buffer: AudioBuffer yoki null');
    if (this._buf && b) throw err('InvalidStateError', 'buffer faqat bir marta beriladi');
    this._buf = b; W(OP.SETBUF, this._id, b ? b._acquire() : 0);
  }
  _prestart() { if (this._buf && this._buf._dirty) W(OP.SETBUF, this._id, this._buf._acquire()); }
  get loop() { return this._loop; } set loop(v) { this._loop = !!v; W(OP.SETI, this._id, 3, this._loop ? 1 : 0); }
  get loopStart() { return this._ls; } set loopStart(v) { this._ls = finite(v, 'loopStart'); W(OP.SETN, this._id, 4, this._ls); }
  get loopEnd() { return this._le; } set loopEnd(v) { this._le = finite(v, 'loopEnd'); W(OP.SETN, this._id, 5, this._le); }
}

class ConstantSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, o) { super(ctx, T.CONST); this.offset = new AudioParam(this, 0, 1, -3.4e38, 3.4e38); applyOpts(this, o); }
}
class GainNode extends AudioNode {
  constructor(ctx, o) { super(ctx, T.GAIN, 1, 1); this.gain = new AudioParam(this, 0, 1, -3.4e38, 3.4e38); applyOpts(this, o); }
}
class StereoPannerNode extends AudioNode {
  constructor(ctx, o) { super(ctx, T.PAN, 1, 1); this.pan = new AudioParam(this, 0, 0, -1, 1); this.channelCountMode = 'clamped-max'; applyOpts(this, o); }
}
// 3D: tinglovchi (har kontekstda bitta) va PannerNode. panningModel 'HRTF' ham equalpower bilan hisoblanadi.
class AudioListener {
  constructor(ctx) {
    const h = { _id: W(OP.CTX_TIME, ctx._id, 2), context: ctx };
    const P = (i, d) => new AudioParam(h, i, d, -3.4e38, 3.4e38);
    this.positionX = P(0, 0); this.positionY = P(1, 0); this.positionZ = P(2, 0);
    this.forwardX = P(3, 0); this.forwardY = P(4, 0); this.forwardZ = P(5, -1);
    this.upX = P(6, 0); this.upY = P(7, 1); this.upZ = P(8, 0);
  }
  setPosition(x, y, z) { this.positionX.value = x; this.positionY.value = y; this.positionZ.value = z; }
  setOrientation(x, y, z, ux, uy, uz) {
    this.forwardX.value = x; this.forwardY.value = y; this.forwardZ.value = z;
    this.upX.value = ux; this.upY.value = uy; this.upZ.value = uz;
  }
}
const DMODELS = ['linear', 'inverse', 'exponential'];
class PannerNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, T.PANNER, 1, 1);
    const P = (i, d) => new AudioParam(this, i, d, -3.4e38, 3.4e38);
    this.positionX = P(0, 0); this.positionY = P(1, 0); this.positionZ = P(2, 0);
    this.orientationX = P(3, 1); this.orientationY = P(4, 0); this.orientationZ = P(5, 0);
    Object.defineProperty(this, '_v', { value: { pm: 'equalpower', dm: 'inverse', ref: 1, max: 10000, ro: 1, ci: 360, co: 360, cg: 0 } });
    this.channelCountMode = 'clamped-max';
    applyOpts(this, o);
  }
  get panningModel() { return this._v.pm; }
  set panningModel(v) { v = String(v); if (v === 'equalpower' || v === 'HRTF') this._v.pm = v; }
  get distanceModel() { return this._v.dm; }
  set distanceModel(v) { const i = DMODELS.indexOf(String(v)); if (i < 0) return; this._v.dm = DMODELS[i]; W(OP.SETI, this._id, 20, i); }
  get refDistance() { return this._v.ref; }
  set refDistance(v) { v = finite(v, 'refDistance'); if (v < 0) throw new RangeError('refDistance manfiy bo‘lmaydi'); this._v.ref = v; W(OP.SETN, this._id, 21, v); }
  get maxDistance() { return this._v.max; }
  set maxDistance(v) { v = finite(v, 'maxDistance'); if (!(v > 0)) throw new RangeError('maxDistance musbat bo‘lsin'); this._v.max = v; W(OP.SETN, this._id, 22, v); }
  get rolloffFactor() { return this._v.ro; }
  set rolloffFactor(v) { v = finite(v, 'rolloffFactor'); if (v < 0) throw new RangeError('rolloffFactor manfiy bo‘lmaydi'); this._v.ro = v; W(OP.SETN, this._id, 23, v); }
  get coneInnerAngle() { return this._v.ci; }
  set coneInnerAngle(v) { this._v.ci = finite(v, 'coneInnerAngle'); W(OP.SETN, this._id, 24, this._v.ci); }
  get coneOuterAngle() { return this._v.co; }
  set coneOuterAngle(v) { this._v.co = finite(v, 'coneOuterAngle'); W(OP.SETN, this._id, 25, this._v.co); }
  get coneOuterGain() { return this._v.cg; }
  set coneOuterGain(v) { v = finite(v, 'coneOuterGain'); if (v < 0 || v > 1) throw err('InvalidStateError', 'coneOuterGain 0..1'); this._v.cg = v; W(OP.SETN, this._id, 26, v); }
  setPosition(x, y, z) { this.positionX.value = x; this.positionY.value = y; this.positionZ.value = z; }
  setOrientation(x, y, z) { this.orientationX.value = x; this.orientationY.value = y; this.orientationZ.value = z; }
}
class DelayNode extends AudioNode {
  constructor(ctx, o) {
    const mx = o && o.maxDelayTime !== undefined ? +o.maxDelayTime : 1;
    if (!(mx > 0 && mx < 180)) throw err('NotSupportedError', 'maxDelayTime 0..180 s');
    super(ctx, T.DELAY, 1, 1, mx);
    this.delayTime = new AudioParam(this, 0, 0, 0, mx);
    if (o && o.delayTime !== undefined) this.delayTime.value = o.delayTime;
  }
}
const FTYPES = ['lowpass', 'highpass', 'bandpass', 'lowshelf', 'highshelf', 'peaking', 'notch', 'allpass'];
class BiquadFilterNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, T.BIQUAD, 1, 1);
    const ny = ctx.sampleRate / 2;
    this.frequency = new AudioParam(this, 0, 350, 0, ny, 'k-rate');
    this.Q = new AudioParam(this, 1, 1, -3.4e38, 3.4e38, 'k-rate');
    this.gain = new AudioParam(this, 2, 0, -3.4e38, 1541, 'k-rate');
    this.detune = new AudioParam(this, 3, 0, -153600, 153600, 'k-rate');
    Object.defineProperty(this, '_type', { value: 'lowpass', writable: true });
    applyOpts(this, o);
  }
  get type() { return this._type; }
  set type(v) { const i = FTYPES.indexOf(String(v)); if (i < 0) return; this._type = FTYPES[i]; W(OP.SETI, this._id, 2, i); }
  getFrequencyResponse(freqs, mag, phase) {
    if (freqs.length !== mag.length || freqs.length !== phase.length) throw err('InvalidAccessError', 'massivlar uzunligi teng bo‘lsin');
    const sr = this.context.sampleRate, ny = sr / 2;
    const f0 = this.frequency.value * Math.pow(2, this.detune.value / 1200), q = this.Q.value, G = this.gain.value;
    const w0 = 2 * Math.PI * Math.min(Math.max(f0, 0), ny) / sr, cw = Math.cos(w0), sw = Math.sin(w0), A = Math.pow(10, G / 40);
    let b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0, al;
    const t = this._type, Ql = Math.max(q, 1e-4);
    if (t === 'lowpass' || t === 'highpass') al = sw / (2 * Math.pow(10, q / 20)); else al = sw / (2 * Ql);
    if (t === 'lowpass') { b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; }
    else if (t === 'highpass') { b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; }
    else if (t === 'bandpass') { b0 = al; b1 = 0; b2 = -al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; }
    else if (t === 'notch') { b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; }
    else if (t === 'allpass') { b0 = 1 - al; b1 = -2 * cw; b2 = 1 + al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; }
    else if (t === 'peaking') { b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * cw; a2 = 1 - al / A; }
    else {
      const s = Math.sqrt(A) * sw * Math.SQRT2;
      if (t === 'lowshelf') { b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s); a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s; }
      else { b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s); a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s; }
    }
    for (let i = 0; i < freqs.length; i++) {
      const f = freqs[i];
      if (!(f >= 0 && f <= ny)) { mag[i] = NaN; phase[i] = NaN; continue; }
      const w = 2 * Math.PI * f / sr, c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
      const nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2), dr = a0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
      const dd = dr * dr + di * di, rr = (nr * dr + ni * di) / dd, ii = (ni * dr - nr * di) / dd;
      mag[i] = Math.hypot(rr, ii); phase[i] = Math.atan2(ii, rr);
    }
  }
}
class AnalyserNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, T.ANALYSER, 1, 1);
    Object.defineProperties(this, { _fft: { value: 2048, writable: true }, _min: { value: -100, writable: true },
      _max: { value: -30, writable: true }, _sm: { value: 0.8, writable: true } });
    applyOpts(this, o);
  }
  get fftSize() { return this._fft; }
  set fftSize(v) { v = v | 0; W(OP.SETN, this._id, 6, v); this._fft = v; }
  get frequencyBinCount() { return this._fft / 2; }
  get minDecibels() { return this._min; }
  set minDecibels(v) { v = finite(v, 'minDecibels'); if (v >= this._max) throw err('IndexSizeError', 'minDecibels < maxDecibels'); this._min = v; W(OP.SETN, this._id, 8, v); }
  get maxDecibels() { return this._max; }
  set maxDecibels(v) { v = finite(v, 'maxDecibels'); if (v <= this._min) throw err('IndexSizeError', 'maxDecibels > minDecibels'); this._max = v; W(OP.SETN, this._id, 9, v); }
  get smoothingTimeConstant() { return this._sm; }
  set smoothingTimeConstant(v) { v = +v; W(OP.SETN, this._id, 7, v); this._sm = v; }
  _get(kind, arr, Ctor) {
    const ab = W(OP.ANALYSER, this._id, kind);
    if (!ab) return;
    const src = new Ctor(ab);
    arr.set(src.length > arr.length ? src.subarray(0, arr.length) : src);
  }
  getFloatTimeDomainData(a) { this._get(0, a, Float32Array); }
  getByteTimeDomainData(a) { this._get(1, a, Uint8Array); }
  getFloatFrequencyData(a) { this._get(2, a, Float32Array); }
  getByteFrequencyData(a) { this._get(3, a, Uint8Array); }
}
class DynamicsCompressorNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, T.COMP, 1, 1);
    this.threshold = new AudioParam(this, 0, -24, -100, 0, 'k-rate');
    this.knee = new AudioParam(this, 1, 30, 0, 40, 'k-rate');
    this.ratio = new AudioParam(this, 2, 12, 1, 20, 'k-rate');
    this.attack = new AudioParam(this, 3, 0.003, 0, 1, 'k-rate');
    this.release = new AudioParam(this, 4, 0.25, 0, 1, 'k-rate');
    applyOpts(this, o);
  }
  get reduction() { return W(OP.GETN, this._id); }
}
class WaveShaperNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, T.SHAPER, 1, 1);
    Object.defineProperty(this, '_curve', { value: null, writable: true });
    this.oversample = 'none';
    applyOpts(this, o);
  }
  get curve() { return this._curve; }
  set curve(c) {
    if (c === null) { this._curve = null; W(OP.WAVE, this._id, new Float32Array([-1, 1])); return; }
    if (!(c instanceof Float32Array)) throw new TypeError('curve: Float32Array kerak');
    if (c.length < 2) throw err('InvalidStateError', 'curve: kamida 2 nuqta');
    this._curve = c; W(OP.WAVE, this._id, c.length > 65536 ? c.subarray(0, 65536) : c);
  }
}
class MediaElementAudioSourceNode extends AudioNode {
  constructor(ctx, o) {
    const el = o && o.mediaElement;
    if (!el || typeof el.canPlayType !== 'function') throw new TypeError('MediaElementAudioSourceNode: mediaElement — <audio> elementi kerak');
    if (ctx instanceof OfflineAudioContext) throw err('NotSupportedError', 'OfflineAudioContext bilan ishlamaydi');
    if (captured.has(el)) throw err('InvalidStateError', 'bu element allaqachon boshqa MediaElementAudioSourceNode\'ga ulangan');
    const aid = D.au(el, 9);
    if (!aid) throw err('InvalidStateError', 'elementni ulab bo\'lmadi');
    super(ctx, T.MEDIA, 0, 1, aid);
    Object.defineProperty(this, 'mediaElement', { value: el, enumerable: true });
    captured.set(el, this);
  }
}
class ChannelMergerNode extends GainNode { // soddalashtirilgan: kirishlar qo'shiladi
  constructor(ctx, o) { super(ctx); this.numberOfInputs = (o && o.numberOfInputs) || 6; }
}
class ChannelSplitterNode extends GainNode {
  constructor(ctx, o) { super(ctx); this.numberOfOutputs = (o && o.numberOfOutputs) || 6; }
}

class BaseAudioContext extends ET {
  constructor(off, rate) {
    super();
    const id = W(OP.CTX_NEW, off ? 1 : 0, rate);
    Object.defineProperties(this, { _id: { value: id }, _state: { value: off ? 'suspended' : 'running', writable: true } });
    this.sampleRate = off ? rate : 48000;
    this.onstatechange = null;
    this.destination = new AudioDestinationNode(this);
    this.listener = new AudioListener(this);
    if (ctxReg) ctxReg.register(this, id);
  }
  get currentTime() { return W(OP.CTX_TIME, this._id, 0); }
  get state() { return this._state; }
  _set(s) {
    if (this._state === s) return;
    this._state = s;
    W(OP.CTX_STATE, this._id, s === 'running' ? 1 : s === 'closed' ? 2 : 0);
    D.setTimer(() => this.dispatchEvent(ev('statechange')), 0, false);
  }
  createGain() { return new GainNode(this); }
  createOscillator() { return new OscillatorNode(this); }
  createBufferSource() { return new AudioBufferSourceNode(this); }
  createConstantSource() { return new ConstantSourceNode(this); }
  createStereoPanner() { return new StereoPannerNode(this); }
  createPanner() { return new PannerNode(this); }
  createBiquadFilter() { return new BiquadFilterNode(this); }
  createDelay(m) { return new DelayNode(this, { maxDelayTime: m === undefined ? 1 : m }); }
  createAnalyser() { return new AnalyserNode(this); }
  createDynamicsCompressor() { return new DynamicsCompressorNode(this); }
  createWaveShaper() { return new WaveShaperNode(this); }
  createChannelMerger(n) { return new ChannelMergerNode(this, { numberOfInputs: n }); }
  createChannelSplitter(n) { return new ChannelSplitterNode(this, { numberOfOutputs: n }); }
  createBuffer(n, l, r) { return new AudioBuffer({ numberOfChannels: n, length: l, sampleRate: r }); }
  createPeriodicWave(real, imag, o) { return new PeriodicWave(this, Object.assign({ real, imag }, o || {})); }
  createMediaElementSource(el) { return new MediaElementAudioSourceNode(this, { mediaElement: el }); }
  decodeAudioData(ab, ok, fail) {
    return new Promise((res, rej) => {
      let r = null, e0 = null;
      try {
        if (ab && ab.buffer instanceof ArrayBuffer && ArrayBuffer.isView(ab)) ab = ab.buffer.slice(ab.byteOffset, ab.byteOffset + ab.byteLength);
        if (!(ab instanceof ArrayBuffer)) throw new TypeError('decodeAudioData: ArrayBuffer kerak');
        r = W(OP.DECODE, ab, this.sampleRate);
      } catch (x) { e0 = x; }
      D.setTimer(() => {
        if (r) {
          const b = AudioBuffer._wrap(r[0], r[1], r[2], r[3]);
          if (typeof ok === 'function') try { ok(b); } catch (x) { report(x); }
          res(b);
        } else {
          const e = e0 || err('EncodingError', 'decodeAudioData: ovoz faylini ochib bo‘lmadi (MP3, OGG yoki WAV kerak)');
          if (typeof fail === 'function') try { fail(e); } catch (x) { report(x); }
          rej(e);
        }
      }, 0, false);
    });
  }
}
class AudioContext extends BaseAudioContext {
  constructor(o) {
    super(false, 48000);
    this.baseLatency = 128 / 48000; this.outputLatency = 0.12; this.sinkId = '';
    this.latencyHint = (o && o.latencyHint) || 'interactive';
  }
  _p(s) {
    return new Promise((res, rej) => {
      if (this._state === 'closed') { rej(err('InvalidStateError', 'AudioContext yopilgan')); return; }
      this._set(s); res();
    });
  }
  resume() { return this._p('running'); }
  suspend() { return this._p('suspended'); }
  close() { return this._p('closed'); }
  getOutputTimestamp() { return { contextTime: this.currentTime, performanceTime: D.now() }; }
}
class OfflineAudioContext extends BaseAudioContext {
  constructor(a, b, c) {
    const o = a && typeof a === 'object' ? a : { numberOfChannels: a, length: b, sampleRate: c };
    const n = o.numberOfChannels === undefined ? 1 : o.numberOfChannels | 0, l = o.length | 0, r = +o.sampleRate;
    if (!(n >= 1 && n <= 32) || !(l > 0) || !(r >= 3000 && r <= 384000)) throw err('NotSupportedError', 'OfflineAudioContext: noto‘g‘ri parametrlar');
    super(true, r);
    Object.defineProperties(this, { length: { value: l, enumerable: true }, _nch: { value: n }, _done: { value: false, writable: true } });
    this.oncomplete = null;
  }
  startRendering() {
    return new Promise((res, rej) => {
      if (this._done) { rej(err('InvalidStateError', 'startRendering faqat bir marta')); return; }
      this._done = true; this._state = 'running';
      let id = 0;
      try { id = W(OP.RENDER, this._id, this.length, this._nch); } catch (x) { rej(x); return; }
      this._state = 'closed';
      const nch = this._nch > 1 ? 2 : 1;
      const b = AudioBuffer._wrap(id, this.length, this.sampleRate, nch);
      D.setTimer(() => {
        tick();
        const e = ev('complete'); e.renderedBuffer = b;
        this.dispatchEvent(e);
        res(b);
      }, 0, false);
    });
  }
  resume() { return Promise.resolve(); }
  suspend() { return Promise.resolve(); }
}

function tick() { // tugagan manbalar: 'ended'
  const ids = W(OP.EVENTS);
  for (const id of ids) {
    const n = live.get(id);
    if (!n) continue;
    live.delete(id);
    n.dispatchEvent(ev('ended'));
  }
}
g.__waTick = tick;
Object.assign(g, { BaseAudioContext, AudioContext, OfflineAudioContext, webkitAudioContext: AudioContext, webkitOfflineAudioContext: OfflineAudioContext,
  AudioNode, AudioParam, AudioBuffer, AudioDestinationNode, AudioScheduledSourceNode, OscillatorNode, AudioBufferSourceNode, ConstantSourceNode,
  MediaElementAudioSourceNode, GainNode, StereoPannerNode, PannerNode, AudioListener, DelayNode, BiquadFilterNode, AnalyserNode, DynamicsCompressorNode, WaveShaperNode, ChannelMergerNode,
  ChannelSplitterNode, PeriodicWave });
})(globalThis.__dom);
