import { clamp } from "./movement.js";

export class ManifestAudioSynth {
  constructor() {
    this.ctx = null;
    this.cueMap = new Map();
    this.hashToKey = new Map();
  }

  configure(audioCuesObj) {
    this.cueMap.clear();
    this.hashToKey.clear();
    if (!audioCuesObj || typeof audioCuesObj !== "object") return;
    for (const [k, v] of Object.entries(audioCuesObj)) {
      this.cueMap.set(k, v);
      this.hashToKey.set(fnv1a32(k), k);
    }
  }

  ensureCtx() {
    if (!this.ctx && typeof window !== "undefined") {
      const AC = window.AudioContext || window.webkitAudioContext;
      if (AC) this.ctx = new AC();
    }
    if (this.ctx && this.ctx.state === "suspended") {
      this.ctx.resume().catch(() => {});
    }
    return this.ctx;
  }

  playCueByNameOrHash(nameOrHash, gainScale = 1.0, onFinished = null) {
    const key = typeof nameOrHash === "string" ? nameOrHash : this.hashToKey.get(nameOrHash >>> 0);
    const spec = key ? this.cueMap.get(key) : null;
    const freq = Number(spec?.freq_hz ?? 320);
    const durMs = Math.max(20, Math.min(800, Number(spec?.duration_ms ?? 90)));
    const wave = spec?.waveform || "sine";

    const ctx = this.ensureCtx();
    if (!ctx) {
      if (onFinished) onFinished();
      return;
    }
    try {
      const osc = ctx.createOscillator();
      const gain = ctx.createGain();
      osc.type = wave;
      osc.frequency.value = clamp(freq, 40, 2400);
      const now = ctx.currentTime;
      const vol = clamp(0.11 * gainScale, 0.01, 0.2);
      gain.gain.setValueAtTime(vol, now);
      gain.gain.exponentialRampToValueAtTime(0.001, now + durMs / 1000);
      osc.connect(gain);
      gain.connect(ctx.destination);
      osc.onended = () => {
        if (onFinished) onFinished();
      };
      osc.start(now);
      osc.stop(now + durMs / 1000 + 0.01);
    } catch {
      if (onFinished) onFinished();
    }
  }
}

function fnv1a32(str) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < str.length; i++) {
    h ^= str.charCodeAt(i) & 0xff;
    h = Math.imul(h, 16777619) >>> 0;
  }
  return h >>> 0;
}
