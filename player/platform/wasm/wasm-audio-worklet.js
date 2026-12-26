// audio-worklet.js - the consumer side of the wasm player's PCM ring.
//
// The wasm heap (a SharedArrayBuffer in a -pthread build) holds the ring:
//   int32 interleaved samples [cap * ch], then two uint32 control words:
//     [cap*ch + 0] frames written by the writer thread
//     [cap*ch + 1] frames consumed here
// All access is atomic so the writer never blocks the audio thread.
class MusicOSRing extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const o = options.processorOptions || {};
    this.sab = o.sab;
    this.cap = o.cap | 0;
    this.ch = o.ch | 0;
    this.data = new Int32Array(this.sab, o.offset, this.cap * this.ch);
    /* wr, rd, generation.  Generation invalidates a worklet store that raced
     * with ring_clear() on the writer thread. */
    this.ctl = new Int32Array(this.sab,
      o.offset + this.cap * this.ch * 4, 3);
    this.gen = 0;
    /* WebAudio may reject the requested sampleRate (Safari/Bluetooth).  Keep
     * the source rate and linearly resample into the context rate instead of
     * playing at the wrong speed. */
    this.inRate = o.rate > 0 ? o.rate : sampleRate;
    this.step = this.inRate / sampleRate;
    this.pos = 0;
    this.lastUnderruns = 0;
  }

  process(inputs, outputs) {
    const out = outputs[0];
    if (!out || out.length === 0) return true;
    const frames = out[0].length;
    const ch = this.ch;
    const gen = Atomics.load(this.ctl, 2);
    if (gen !== this.gen) {
      this.gen = gen;
      this.pos = 0;
    }
    /* The control words are uint32 counters, but Int32Array loads sign-extend
     * them after 2^31 frames (~13.5 h at 44.1 kHz).  Compare/index in unsigned
     * space so wrap does not produce a negative index. */
    let rd = Atomics.load(this.ctl, 1) >>> 0;
    const wr = Atomics.load(this.ctl, 0) >>> 0;
    let avail = (wr - rd) >>> 0;
    if (avail > this.cap) avail = 0;

    const need = Math.ceil(this.pos + frames * this.step);
    for (let i = 0; i < frames; i++) {
      const sp = this.pos + i * this.step;
      const idx = Math.floor(sp);
      const frac = sp - idx;
      if (idx < avail) {
        const base = (((rd + idx) >>> 0) % this.cap) * ch;
        const next = idx + 1 < avail
          ? ((((rd + idx + 1) >>> 0) % this.cap) * ch) : base;
        for (let c = 0; c < ch; c++) {
          const a = this.data[base + c];
          const b = frac > 0 ? this.data[next + c] : a;
          out[c][i] = (a + (b - a) * frac) / 2147483648;
        }
      } else {
        for (let c = 0; c < ch; c++) out[c][i] = 0;
      }
    }
    let consumed = Math.floor(this.pos + frames * this.step);
    if (consumed > avail) consumed = avail;
    this.pos += frames * this.step - consumed;
    if (avail === 0) this.pos = 0; /* underrun: restart at the new head */

    if (avail < need) {
      this.lastUnderruns += need - avail;
      if ((this.lastUnderruns % 4096) < (need - avail)) {
        this.port.postMessage({ underruns: this.lastUnderruns });
      }
    }
    /* Only commit the read position if ring_clear() did not bump the
     * generation while this block was being rendered.  Otherwise the store
     * could undo the clear and leave wr/rd permanently inverted. */
    if (Atomics.load(this.ctl, 2) === gen) {
      Atomics.store(this.ctl, 1, (rd + consumed) >>> 0);
    } else {
      this.gen = Atomics.load(this.ctl, 2);
      this.pos = 0;
    }
    return true;
  }
}

registerProcessor('musicos-ring', MusicOSRing);
