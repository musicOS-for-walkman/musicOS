// audio.js - main-thread half of wasm/out_web.c (pre-js, runs before the
// module).  The writer thread calls in via MAIN_THREAD_EM_ASM, so everything
// here may assume it is on the main thread and that the wasm heap is a
// SharedArrayBuffer.
(function () {
  var A = Module.musicosAudio = {
    ctx: null,
    node: null,
    rate: 0,
    ch: 0,
    offset: 0,
    cap: 0,
    pending: false,
    gen: 0,
  };

  function makeContext(rate) {
    var Ctor = window.AudioContext || window.webkitAudioContext;
    if (!Ctor) return null;
    var opts = { latencyHint: 'interactive' };
    if (rate > 0) opts.sampleRate = rate;
    try {
      return new Ctor(opts);
    } catch (e) {
      console.warn('[web-audio] sampleRate ' + rate + ' rejected, using default', e);
      return new Ctor({ latencyHint: 'interactive' });
    }
  }

  function attach(ptr, cap, ch) {
    var ctx = A.ctx;
    if (!ctx) return;
    var node = new AudioWorkletNode(ctx, 'musicos-ring', {
      numberOfInputs: 0,
      numberOfOutputs: 1,
      outputChannelCount: [ch],
      processorOptions: {
        sab: Module.HEAPU8.buffer,
        offset: ptr,
        cap: cap,
        ch: ch,
        rate: A.rate,
      },
    });
    node.port.onmessage = function (ev) {
      if (ev.data && ev.data.underruns !== undefined) {
        A.underruns = ev.data.underruns;
      }
    };
    if (A.node) {
      try { A.node.disconnect(); } catch (e) {}
    }
    A.node = node;
    node.connect(ctx.destination);
    if (ctx.state === 'suspended') ctx.resume();
  }

  // Called from the writer thread.  Returns 1 when a context exists; the
  // worklet node is wired asynchronously (the ring buffers ~0.75 s meanwhile).
  Module.musicosAudioOpen = function (ptr, cap, ch, rate) {
    A.offset = ptr;
    A.cap = cap;
    A.ch = ch;
    A.rate = rate;
    // A new sample rate needs a new context: an AudioContext cannot change it.
    if (!A.ctx || (rate > 0 && A.ctx.sampleRate !== rate)) {
      A.gen++;
      if (A.ctx) {
        try { A.ctx.close(); } catch (e) {}
      }
      A.ctx = makeContext(rate);
      A.node = null;
      A.pending = false;
      if (!A.ctx) return 0;
    }
    var ctx = A.ctx;
    var gen = A.gen;
    if (!A.pending) {
      A.pending = true;
      ctx.audioWorklet
        .addModule('wasm-audio-worklet.js')
        .then(function () {
          if (gen !== A.gen || !A.ctx) return;
          A.pending = false;
          attach(A.offset, A.cap, A.ch);
        })
        .catch(function (e) {
          if (gen === A.gen) A.pending = false;
          console.error('[web-audio] addModule failed', e);
        });
    }
    // If a load is already in flight, its .then() attaches the latest
    // offset/cap/ch after it resolves.  Do not create a second module.
    return 1;
  };

  Module.musicosAudioClose = function () {
    // Invalidate any in-flight addModule().then(); it must not attach a node
    // to the next context with the old parameters.
    A.gen++;
    A.pending = false;
    if (A.node) {
      try { A.node.disconnect(); } catch (e) {}
      A.node = null;
    }
    if (A.ctx) {
      try { A.ctx.close(); } catch (e) {}
      A.ctx = null;
    }
  };

  Module.musicosAudioResume = function (on) {
    if (!A.ctx) return;
    if (on) {
      if (A.ctx.state === 'suspended') A.ctx.resume();
    } else if (A.ctx.state === 'running') {
      A.ctx.suspend();
    }
  };

  Module.musicosAudioStats = function () {
    return {
      state: A.ctx ? A.ctx.state : 'none',
      rate: A.ctx ? A.ctx.sampleRate : 0,
      underruns: A.underruns | 0,
      delayFrames: A.ctx && A.ctx.baseLatency ? A.ctx.baseLatency : 0,
    };
  };
})();
