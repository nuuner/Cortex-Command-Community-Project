// Plays what fmod_web.cpp asks for. Only called from the browser's main thread.
addToLibrary({
  $WebAudio__postset: 'WebAudio.init();',
  $WebAudio__deps: ['$UTF8ToString'],
  $WebAudio: {
    unlocked: false,
    voices: new Map(),
    buffers: new Map(),
    bufferBytes: 0,

    init() {
      if (typeof AudioContext === 'undefined' || typeof document === 'undefined') return; // Pthread workers load this file too.
      WebAudio.createMixer();
      // The gesture also unlocks a replacement context if the browser blocked automatic recovery.
      const activate = () => {
        if (document.hidden) return;
        WebAudio.resume();
        for (const voice of WebAudio.voices.values()) {
          if (voice.element?.paused && !voice.element.ended) voice.play();
        }
      };
      for (const event of ['pointerdown', 'pointerup', 'keydown']) addEventListener(event, activate, true);
      document.addEventListener('visibilitychange', () => {
        if (document.hidden) {
          WebAudio.ctx.suspend().catch(() => {});
          for (const { element } of WebAudio.voices.values()) element?.pause();
        } else if (WebAudio.unlocked) {
          WebAudio.lastProgress = performance.now();
          activate();
        }
      });
    },

    createMixer() {
      const ctx = WebAudio.ctx = new AudioContext();
      WebAudio.lastTime = 0;
      WebAudio.lastProgress = performance.now();
      WebAudio.retryAt = 0;
      WebAudio.restarting = false;
      WebAudio.unlocked = false;
      const compressor = (threshold, ratio, attack, release) => new DynamicsCompressorNode(ctx, { threshold, ratio, attack, release, knee: 0 });
      const gain = to => { const node = new GainNode(ctx); node.connect(to); return node; };
      // The same chain AudioMan sets up in FMOD: compressed effects, plain UI, music behind a lowpass, and a limiter on it all.
      // Browsers add about 4 dB of make-up gain to the effects compressor by themselves, close to the 5 dB the game asks for.
      const limiter = compressor(-1, 20, 0.001, 0.05);
      limiter.connect(ctx.destination);
      const master = gain(limiter), sfx = gain(master), ui = gain(master), music = gain(master);
      const squash = compressor(-10, 3, 0.18, 0.25);
      squash.connect(sfx);
      const lowpass = new BiquadFilterNode(ctx, { type: 'lowpass', frequency: 22000 });
      lowpass.connect(music);
      WebAudio.buses = [{ gain: master, input: master }, { gain: sfx, input: squash }, { gain: ui, input: ui }, { gain: music, input: lowpass, lowpass }];
    },

    resume() {
      const { ctx } = WebAudio;
      if (!document.hidden && ctx.state !== 'running' && ctx.state !== 'closed') {
        ctx.resume().catch(() => {}); // The next gesture can retry if autoplay is blocked.
      }
    },

    // Called by the mixer every game update, even while the player holds both thumbs down.
    playing() {
      const { ctx } = WebAudio;
      if (!ctx || document.hidden) return false;
      const now = performance.now(), time = ctx.currentTime;
      if (ctx.state === 'running' && time !== WebAudio.lastTime) {
        WebAudio.lastTime = time;
        WebAudio.lastProgress = now;
        WebAudio.unlocked = true;
        WebAudio.restarting = false;
        return true;
      }
      if (!WebAudio.unlocked) return false;

      // WebKit can report "running" while the audio clock is frozen. Try restarting the
      // output first. Only replace a stuck mixer once, until we see its clock advance.
      const stalled = now - WebAudio.lastProgress;
      if (ctx.state === 'running' && stalled < 1200 && !WebAudio.restarting) return true;
      if (ctx.state === 'closed' || (WebAudio.restarting && stalled >= 3500 && ctx.state !== 'interrupted')) {
        if (ctx.state === 'closed' && now < WebAudio.retryAt) return false;
        if (ctx.state !== 'closed') ctx.close().catch(() => {});
        try {
          WebAudio.createMixer();
          WebAudio.resume();
        } catch (error) {
          // A temporary device failure must not stop the game loop.
          WebAudio.retryAt = now + 3000;
          console.warn('Audio mixer unavailable:', error.message);
        }
      } else if (ctx.state === 'running' && !WebAudio.restarting) {
        WebAudio.restarting = true;
        ctx.suspend().then(() => { if (ctx === WebAudio.ctx) WebAudio.resume(); }).catch(() => {});
      } else if (ctx.state !== 'running' && now >= WebAudio.retryAt) {
        WebAudio.retryAt = now + 1000;
        if (ctx.state === 'suspended') WebAudio.restarting = true;
        WebAudio.resume();
      }
      return false;
    },

    load(url) {
      let entry = WebAudio.buffers.get(url);
      if (entry) {
        WebAudio.buffers.delete(url); // Back in below as the most recently used.
      } else {
        entry = { bytes: 0 };
        entry.buffer = fetch(url).then(response => {
          if (!response.ok) throw new Error(response.status + ' for ' + url);
          return response.arrayBuffer();
        }).then(data => WebAudio.ctx.decodeAudioData(data)).then(buffer => {
          entry.bytes = buffer.length * buffer.numberOfChannels * 4;
          WebAudio.bufferBytes += entry.bytes;
          for (const [old, { bytes }] of WebAudio.buffers) {
            if (WebAudio.bufferBytes < 256 << 20) break;
            if (old === url) continue;
            WebAudio.buffers.delete(old);
            WebAudio.bufferBytes -= bytes;
          }
          return buffer;
        }).catch(error => {
          if (WebAudio.buffers.get(url) === entry) WebAudio.buffers.delete(url);
          throw error;
        });
      }
      WebAudio.buffers.set(url, entry);
      return entry.buffer;
    },

    finish(id, voice) {
      // The game can reuse this ID before an old decode, fade or play promise finishes.
      if (WebAudio.voices.get(id) !== voice) return;
      WebAudio.voices.delete(id);
      voice.element?.pause();
      voice.gain.disconnect();
    },
  },

  webAudioReady__deps: ['$WebAudio'],
  webAudioReady: () => {
    if (WebAudio.playing()) return 1;
    // Discard pending sounds. The game will restart still-active channels at their current position.
    for (const [id, voice] of WebAudio.voices) {
      voice.source?.stop();
      WebAudio.finish(id, voice);
    }
    return 0;
  },

  webAudioStart__deps: ['$WebAudio'],
  webAudioStart: (id, path, bus, loop, rate, gain, pan, cutoff, offset, length) => {
    const { ctx } = WebAudio;
    const url = UTF8ToString(path).split('/').map(encodeURIComponent).join('/');
    const voice = { loop: !!loop, rate, begun: ctx.currentTime };
    voice.lowpass = new BiquadFilterNode(ctx, { type: 'lowpass', frequency: cutoff });
    voice.pan = new StereoPannerNode(ctx, { pan });
    voice.gain = new GainNode(ctx, { gain });
    voice.lowpass.connect(voice.pan).connect(voice.gain).connect(WebAudio.buses[bus].input);
    WebAudio.voices.set(id, voice);
    const failed = error => { console.warn('Sound failed:', url, error.message); WebAudio.finish(id, voice); };

    if (length > 20) {
      // Decoding whole music tracks takes hundreds of megabytes, so stream those.
      const element = voice.element = new Audio(url);
      element.loop = voice.loop;
      element.preservesPitch = false;
      element.playbackRate = Math.min(Math.max(rate, 0.0625), 16);
      if (offset > 1) element.currentTime = offset;
      element.onended = () => WebAudio.finish(id, voice);
      ctx.createMediaElementSource(element).connect(voice.lowpass);
      voice.play = () => element.play().catch(error => {
        if (WebAudio.voices.get(id) !== voice || error.name === 'AbortError' || error.name === 'NotAllowedError') return;
        failed(error);
      });
      voice.play();
      return;
    }
    WebAudio.load(url).then(buffer => {
      if (WebAudio.voices.get(id) !== voice) return;
      // Start late sounds from the top unless they would be clearly out of step with the game.
      const late = ctx.currentTime - voice.begun;
      let from = offset + (late > 0.25 ? late * voice.rate : 0);
      if (voice.loop) from %= buffer.duration;
      else if (from >= buffer.duration) return WebAudio.finish(id, voice);
      const source = voice.source = new AudioBufferSourceNode(ctx, { buffer, loop: voice.loop, playbackRate: voice.rate });
      source.connect(voice.lowpass);
      source.onended = () => WebAudio.finish(id, voice);
      source.start(0, from);
    }).catch(failed);
  },

  webAudioSet__deps: ['$WebAudio'],
  webAudioSet: (id, loop, rate, gain, pan, cutoff) => {
    const voice = WebAudio.voices.get(id);
    if (!voice) return;
    const now = WebAudio.ctx.currentTime;
    voice.loop = !!loop;
    voice.rate = rate;
    if (voice.source) {
      voice.source.loop = voice.loop;
      voice.source.playbackRate.value = rate;
    } else if (voice.element) {
      voice.element.loop = voice.loop;
      voice.element.playbackRate = Math.min(Math.max(rate, 0.0625), 16);
    }
    // Ease the changes, since jumps click.
    voice.gain.gain.setTargetAtTime(gain, now, 0.01);
    voice.pan.pan.setTargetAtTime(pan, now, 0.01);
    voice.lowpass.frequency.setTargetAtTime(cutoff, now, 0.01);
  },

  webAudioStop__deps: ['$WebAudio'],
  webAudioStop: id => {
    const voice = WebAudio.voices.get(id);
    if (!voice) return;
    if (voice.source) {
      voice.gain.gain.setTargetAtTime(0, WebAudio.ctx.currentTime, 0.005);
      voice.source.stop(WebAudio.ctx.currentTime + 0.03);
      return;
    }
    WebAudio.finish(id, voice);
  },

  webAudioBus__deps: ['$WebAudio'],
  webAudioBus: (bus, gain, cutoff) => {
    const now = WebAudio.ctx.currentTime;
    WebAudio.buses[bus].gain.gain.setTargetAtTime(gain, now, 0.01);
    WebAudio.buses[bus].lowpass?.frequency.setTargetAtTime(cutoff, now, 0.03);
  },
});
