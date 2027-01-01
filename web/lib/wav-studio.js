/* Z50II Fenestra WAV Audio Studio — pure-JS DSP, canonical 44-byte WAV encoder,
 * filename sanitizer, and smart recommendation engine.
 * Zero DOM dependencies (runs in browsers, Node.js, and macOS jsc).
 *
 * Verified against Z50II C 1.03 hardware specs:
 *   - port_wav_shutter.h: FX_Z502_WAV_MAX_PCM_BYTES = 196608 (1.024 s @ 48 kHz stereo 16-bit LE)
 *   - port_rec_beep.h:    FX_Z502_REC_BEEP_MAX_PCM_BYTES = 196608, pcm_bytes % 8 == 0
 *   - common/wav.c:       ASCII filenames <= 48 chars, no DOS reserved names, SND/*.WAV auto-scan
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function (root, factory) {
  if (typeof module === "object" && module.exports) {
    module.exports = factory();
  } else {
    root.FxWavStudio = factory();
  }
})(typeof globalThis !== "undefined" ? globalThis : this, function () {
  "use strict";

  const SAMPLE_RATE = 48000;
  const MAX_PCM_BYTES = 196608;
  const MAX_FRAMES = 49152; // 196608 / 4 bytes per stereo 16-bit frame
  const MAX_DURATION_SEC = 1.024;
  const MIN_DURATION_SEC = 0.02;
  const NORMALIZE_TARGET = 0.8912509; // -1.0 dBFS

  const DOS_RESERVED = new Set([
    "con", "prn", "aux", "nul",
    "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
    "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
  ]);

  const TARGETS = {
    shutter: {
      id: "shutter",
      dir: "SND",
      fixedFilename: null,
      defaultFilename: "SHUTTER_CUSTOM.WAV",
      pluginId: "shuttr",
      recMinSec: 0.10,
      recMaxSec: 0.35,
      warnMaxSec: 0.70,
      hardMaxSec: MAX_DURATION_SEC,
      minOkSec: 0.04,
      zh: "自定义快门声",
      en: "Shutter Sound",
      hintZh: "推荐 0.10 – 0.35 s · 英文命名 · 放入 SND/",
      hintEn: "Ideal 0.10 – 0.35 s · ASCII name · SND/"
    },
    recstart: {
      id: "recstart",
      dir: "SND",
      fixedFilename: "RECSTART.WAV",
      defaultFilename: "RECSTART.WAV",
      pluginId: "recbeep",
      recMinSec: 0.12,
      recMaxSec: 0.45,
      warnMaxSec: 0.75,
      hardMaxSec: MAX_DURATION_SEC,
      minOkSec: 0.05,
      zh: "录像开始音",
      en: "Rec Start Beep",
      hintZh: "推荐 0.12 – 0.45 s · 固定命名 RECSTART.WAV",
      hintEn: "Ideal 0.12 – 0.45 s · Fixed RECSTART.WAV"
    },
    recstop: {
      id: "recstop",
      dir: "SND",
      fixedFilename: "RECSTOP.WAV",
      defaultFilename: "RECSTOP.WAV",
      pluginId: "recbeep",
      recMinSec: 0.12,
      recMaxSec: 0.45,
      warnMaxSec: 0.75,
      hardMaxSec: MAX_DURATION_SEC,
      minOkSec: 0.05,
      zh: "录像停止音",
      en: "Rec Stop Beep",
      hintZh: "推荐 0.12 – 0.45 s · 固定命名 RECSTOP.WAV",
      hintEn: "Ideal 0.12 – 0.45 s · Fixed RECSTOP.WAV"
    }
  };

  const PRESETS = [
    {
      id: "mech_crisp",
      targetId: "shutter",
      durationSec: 0.16,
      zh: "经典机械快门",
      en: "Crisp Mechanical",
      subZh: "0.16s · 利落单响",
      subEn: "0.16s · Crisp click"
    },
    {
      id: "rangefinder_soft",
      targetId: "shutter",
      durationSec: 0.24,
      zh: "旁轴轻柔双响",
      en: "Soft Rangefinder",
      subZh: "0.24s · 前后帘",
      subEn: "0.24s · Dual curtain"
    },
    {
      id: "rec_start",
      targetId: "recstart",
      durationSec: 0.18,
      zh: "录像开始清脆音",
      en: "Rec Start Chime",
      subZh: "0.18s · 1980 Hz",
      subEn: "0.18s · 1980 Hz"
    },
    {
      id: "rec_stop",
      targetId: "recstop",
      durationSec: 0.28,
      zh: "录像停止双降音",
      en: "Rec Stop Double",
      subZh: "0.28s · 降调双音",
      subEn: "0.28s · Descending"
    }
  ];

  function getTarget(targetId) {
    return TARGETS[targetId] || TARGETS.shutter;
  }

  function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }

  function sanitizeWavFilename(rawName, targetId) {
    const target = getTarget(targetId);
    const input = String(rawName == null ? "" : rawName).trim();
    if (target.fixedFilename) {
      return {
        valid: true,
        filename: target.fixedFilename,
        changed: input.toUpperCase() !== target.fixedFilename,
        reason: "fixed",
        hadNonAscii: /[^\x20-\x7e]/.test(input),
        truncated: false,
        reserved: false
      };
    }

    let base = input.replace(/^.*[\\/]/, "");
    base = base.replace(/\.(wav|mp3|m4a|aac|flac|ogg|webm|aiff?)$/i, "");
    const hadNonAscii = /[^\x20-\x7e]/.test(base);
    let cleaned = "";
    for (let i = 0; i < base.length; i++) {
      const code = base.charCodeAt(i);
      const ch = base[i];
      if (code < 0x20 || code > 0x7e) continue;
      if ("/\\:*?\"<>|".indexOf(ch) >= 0) continue;
      if (ch === " " || ch === "\t") {
        if (cleaned.length > 0 && cleaned[cleaned.length - 1] !== "_") cleaned += "_";
        continue;
      }
      cleaned += ch;
    }

    cleaned = cleaned.replace(/^\.+/, "").replace(/[\s._]+$/, "");
    let reserved = false;
    if (cleaned && DOS_RESERVED.has(cleaned.split(".")[0].trim().toLowerCase())) {
      cleaned = "SND_" + cleaned;
      reserved = true;
    }
    let truncated = false;
    if (cleaned.length > 44) {
      cleaned = cleaned.slice(0, 44).replace(/[\s._]+$/, "");
      truncated = true;
    }
    if (!cleaned) {
      cleaned = "SHUTTER";
    }
    const filename = cleaned.toUpperCase() + ".WAV";
    return {
      valid: filename.length >= 5 && filename.length <= 48,
      filename: filename,
      changed: filename !== input,
      reason: reserved ? "reserved" : hadNonAscii ? "non_ascii" : truncated ? "truncated" : "ok",
      hadNonAscii: hadNonAscii,
      truncated: truncated,
      reserved: reserved
    };
  }

  function mixChannelsToMono(channels) {
    if (!Array.isArray(channels) || channels.length === 0) {
      return new Float32Array(0);
    }
    const len = channels[0].length;
    const chCount = channels.length;
    const mono = new Float32Array(len);
    const inv = 1 / chCount;
    for (let c = 0; c < chCount; c++) {
      const data = channels[c];
      for (let i = 0; i < len; i++) {
        mono[i] += data[i] * inv;
      }
    }
    return mono;
  }

  function autoTrimSelection(mono, sampleRate, maxSec) {
    const rate = sampleRate > 0 ? sampleRate : SAMPLE_RATE;
    const capSec = maxSec > 0 ? Math.min(maxSec, MAX_DURATION_SEC) : MAX_DURATION_SEC;
    const dur = mono.length / rate;
    if (mono.length === 0 || dur <= 0) {
      return { start: 0, end: 0 };
    }
    let peak = 0;
    for (let i = 0; i < mono.length; i++) {
      const a = Math.abs(mono[i]);
      if (a > peak) peak = a;
    }
    if (peak < 1e-6) {
      return { start: 0, end: Math.min(dur, capSec) };
    }
    const thr = peak * 0.025;
    let first = 0;
    let last = mono.length - 1;
    while (first < mono.length && Math.abs(mono[first]) < thr) first++;
    while (last > first && Math.abs(mono[last]) < thr) last--;

    const start = Math.max(0, first / rate - 0.004);
    let end = Math.min(dur, last / rate + 0.025);
    if (end - start > capSec) {
      end = start + capSec;
    }
    if (end - start < 0.05) {
      end = Math.min(dur, start + 0.05);
    }
    if (end > dur) end = dur;
    return { start: start, end: end };
  }

  function measureLeadingSilenceMs(mono, sampleRate, startSec, endSec) {
    const rate = sampleRate > 0 ? sampleRate : SAMPLE_RATE;
    if (!mono || mono.length === 0) return 0;
    const i0 = clamp(Math.floor((startSec || 0) * rate), 0, mono.length);
    const i1 = clamp(Math.ceil((endSec == null ? mono.length / rate : endSec) * rate), i0, mono.length);
    if (i1 <= i0) return 0;
    let peak = 0;
    for (let i = i0; i < i1; i++) {
      const a = Math.abs(mono[i]);
      if (a > peak) peak = a;
    }
    if (peak < 1e-6) return ((i1 - i0) / rate) * 1000;
    const thr = peak * 0.03;
    let first = i0;
    while (first < i1 && Math.abs(mono[first]) < thr) first++;
    return ((first - i0) / rate) * 1000;
  }

  function resampleWindowedSinc(samples, fromRate, toRate, startSec, targetLen) {
    const from = fromRate > 0 ? fromRate : toRate;
    const start = Math.max(0, startSec || 0);
    const outLen = Math.max(1, targetLen || Math.round((samples.length / from - start) * toRate));
    const out = new Float32Array(outLen);
    if (samples.length === 0) return out;

    const ratio = from / toRate;
    const cutoff = Math.min(0.45, 0.45 / Math.max(1, ratio));
    const half = ratio > 1 ? Math.min(32, Math.ceil(8 * ratio)) : 8;

    for (let i = 0; i < outLen; i++) {
      const center = (start + i / toRate) * from;
      const cInt = Math.floor(center);
      let acc = 0;
      let wsum = 0;
      for (let k = -half; k <= half; k++) {
        const idx = cInt + k;
        if (idx < 0 || idx >= samples.length) continue;
        const x = idx - center;
        const win = 0.54 + 0.46 * Math.cos((Math.PI * x) / (half + 1));
        const sinc = x === 0 ? 2 * cutoff : Math.sin(2 * Math.PI * cutoff * x) / (Math.PI * x);
        const c = win * sinc;
        acc += samples[idx] * c;
        wsum += c;
      }
      out[i] = Math.abs(wsum) > 1e-8 ? acc / wsum : 0;
    }
    return out;
  }

  function encodeWav44(int16Interleaved, sampleRate, channels) {
    const sr = sampleRate || SAMPLE_RATE;
    const ch = channels === 1 ? 1 : 2;
    const dataBytes = int16Interleaved.length * 2;
    const bytes = new Uint8Array(44 + dataBytes);
    const dv = new DataView(bytes.buffer);
    const byteRate = sr * ch * 2;
    const blockAlign = ch * 2;

    // "RIFF"
    bytes[0] = 0x52; bytes[1] = 0x49; bytes[2] = 0x46; bytes[3] = 0x46;
    dv.setUint32(4, 36 + dataBytes, true);
    // "WAVE"
    bytes[8] = 0x57; bytes[9] = 0x41; bytes[10] = 0x56; bytes[11] = 0x45;
    // "fmt "
    bytes[12] = 0x66; bytes[13] = 0x6d; bytes[14] = 0x74; bytes[15] = 0x20;
    dv.setUint32(16, 16, true);          // PCM fmt chunk size
    dv.setUint16(20, 1, true);           // audio format = 1 (PCM)
    dv.setUint16(22, ch, true);          // channels
    dv.setUint32(24, sr, true);          // sample rate
    dv.setUint32(28, byteRate, true);    // byte rate
    dv.setUint16(32, blockAlign, true);  // block align
    dv.setUint16(34, 16, true);          // bits per sample
    // "data"
    bytes[36] = 0x64; bytes[37] = 0x61; bytes[38] = 0x74; bytes[39] = 0x61;
    dv.setUint32(40, dataBytes, true);

    for (let i = 0; i < int16Interleaved.length; i++) {
      dv.setInt16(44 + i * 2, int16Interleaved[i], true);
    }
    return bytes;
  }

  function inspectWav(bytes) {
    if (!bytes || bytes.length < 44) return { valid: false, reason: "too_short" };
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const riff = String.fromCharCode(bytes[0], bytes[1], bytes[2], bytes[3]);
    const wave = String.fromCharCode(bytes[8], bytes[9], bytes[10], bytes[11]);
    if (riff !== "RIFF" || wave !== "WAVE") return { valid: false, reason: "not_riff_wave" };

    let off = 12;
    let fmt = null;
    let dataBytes = 0;
    let dataOff = 0;
    let chunkCount = 0;
    while (off + 8 <= bytes.length) {
      const id = String.fromCharCode(bytes[off], bytes[off + 1], bytes[off + 2], bytes[off + 3]);
      const sz = dv.getUint32(off + 4, true);
      const body = off + 8;
      if (body + sz > bytes.length) return { valid: false, reason: "truncated_chunk" };
      chunkCount++;
      if (id === "fmt " && sz >= 16) {
        fmt = {
          audioFormat: dv.getUint16(body, true),
          channels: dv.getUint16(body + 2, true),
          sampleRate: dv.getUint32(body + 4, true),
          bitsPerSample: dv.getUint16(body + 14, true)
        };
      } else if (id === "data") {
        dataOff = body;
        dataBytes = sz;
      }
      off = body + sz + (sz & 1);
    }
    if (!fmt || fmt.audioFormat !== 1 || dataOff === 0) {
      return { valid: false, reason: "missing_pcm_or_data" };
    }
    const blockAlign = fmt.channels * (fmt.bitsPerSample / 8);
    if (blockAlign <= 0) return { valid: false, reason: "bad_block_align" };
    const frameCount = Math.floor(dataBytes / blockAlign);
    return {
      valid: true,
      sampleRate: fmt.sampleRate,
      channels: fmt.channels,
      bitsPerSample: fmt.bitsPerSample,
      dataBytes: dataBytes,
      frameCount: frameCount,
      durationSec: fmt.sampleRate > 0 ? frameCount / fmt.sampleRate : 0,
      headerBytes: dataOff,
      chunkCount: chunkCount
    };
  }

  function processAudioToWav(channels, srcRate, opts) {
    const options = opts || {};
    const inCh = Array.isArray(channels) && channels.length > 0 ? channels : [new Float32Array(0)];
    const rate = srcRate > 0 ? srcRate : SAMPLE_RATE;
    const totalSrcDur = inCh[0].length / rate;
    const channelsOut = options.channelsOut === 1 ? 1 : 2;
    const normalize = options.normalize !== false;
    const fade = options.fade !== false;
    const gainDb = clamp(Number(options.gainDb) || 0, -12, 12);

    const startSec = clamp(Number(options.startSec) || 0, 0, totalSrcDur);
    let rawEnd = options.endSec == null ? totalSrcDur : Number(options.endSec);
    rawEnd = clamp(rawEnd, startSec, totalSrcDur);

    const requestedDur = rawEnd - startSec;
    const truncated = requestedDur > MAX_DURATION_SEC + 1e-6;
    const clampedDur = Math.min(requestedDur, MAX_DURATION_SEC);

    let frameCount = Math.round(clampedDur * SAMPLE_RATE);
    if (frameCount > MAX_FRAMES) frameCount = MAX_FRAMES;
    if (frameCount < 4 && totalSrcDur > 0) frameCount = Math.min(MAX_FRAMES, Math.max(2, Math.round(totalSrcDur * SAMPLE_RATE)));
    // Keep Z50II 48 kHz stereo PCM bytes a clean multiple of 8 (required by RECBEEP ABI)
    const alignStep = channelsOut === 2 ? 2 : 4;
    frameCount = Math.floor(frameCount / alignStep) * alignStep;
    if (frameCount <= 0) {
      return {
        wavBytes: encodeWav44(new Int16Array(0), SAMPLE_RATE, channelsOut),
        int16: new Int16Array(0),
        sampleRate: SAMPLE_RATE,
        channels: channelsOut,
        frameCount: 0,
        durationSec: 0,
        pcmBytes: 0,
        wavBytesLen: 44,
        clippedSamples: 0,
        peakDbfs: -96,
        rmsDbfs: -96,
        truncated: false
      };
    }

    let procL;
    let procR;
    if (Array.isArray(options.resampledChannels) && options.resampledChannels.length > 0 &&
        options.resampledChannels[0].length >= frameCount) {
      procL = new Float32Array(options.resampledChannels[0].subarray(0, frameCount));
      procR = channelsOut === 2
        ? new Float32Array((options.resampledChannels[1] || options.resampledChannels[0]).subarray(0, frameCount))
        : null;
    } else if (channelsOut === 1) {
      const mono = mixChannelsToMono(inCh);
      procL = rate === SAMPLE_RATE
        ? sliceFloat(mono, Math.round(startSec * rate), frameCount)
        : resampleWindowedSinc(mono, rate, SAMPLE_RATE, startSec, frameCount);
      procR = null;
    } else {
      const srcL = inCh[0];
      const srcR = inCh.length >= 2 ? inCh[1] : inCh[0];
      if (rate === SAMPLE_RATE) {
        const i0 = Math.round(startSec * rate);
        procL = sliceFloat(srcL, i0, frameCount);
        procR = sliceFloat(srcR, i0, frameCount);
      } else {
        procL = resampleWindowedSinc(srcL, rate, SAMPLE_RATE, startSec, frameCount);
        procR = inCh.length >= 2
          ? resampleWindowedSinc(srcR, rate, SAMPLE_RATE, startSec, frameCount)
          : new Float32Array(procL);
      }
    }

    // Peak normalization (-1.0 dBFS)
    let peak = 0;
    for (let i = 0; i < frameCount; i++) {
      const al = Math.abs(procL[i]);
      if (al > peak) peak = al;
      if (procR) {
        const ar = Math.abs(procR[i]);
        if (ar > peak) peak = ar;
      }
    }
    if (normalize && peak > 1e-6) {
      const k = NORMALIZE_TARGET / peak;
      for (let i = 0; i < frameCount; i++) {
        procL[i] *= k;
        if (procR) procR[i] *= k;
      }
    }

    // Linear dB gain
    if (gainDb !== 0) {
      const g = Math.pow(10, gainDb / 20);
      for (let i = 0; i < frameCount; i++) {
        procL[i] *= g;
        if (procR) procR[i] *= g;
      }
    }

    // Anti-pop fade-in (2 ms) & fade-out (6 ms)
    if (fade && frameCount > 8) {
      const fi = Math.min(96, Math.floor(frameCount / 4));
      const fo = Math.min(288, Math.floor(frameCount / 4));
      for (let i = 0; i < fi; i++) {
        const s = i / fi;
        procL[i] *= s;
        if (procR) procR[i] *= s;
      }
      for (let i = 0; i < fo; i++) {
        const s = i / fo;
        const idx = frameCount - 1 - i;
        procL[idx] *= s;
        if (procR) procR[idx] *= s;
      }
    }

    const int16 = new Int16Array(frameCount * channelsOut);
    let clippedSamples = 0;
    let outPeak = 0;
    let sumSq = 0;
    const totalSamples = int16.length;

    for (let i = 0; i < frameCount; i++) {
      let vl = procL[i];
      if (vl > 1 || vl < -1) {
        clippedSamples++;
        vl = clamp(vl, -1, 1);
      }
      if (Math.abs(vl) > outPeak) outPeak = Math.abs(vl);
      sumSq += vl * vl;
      int16[channelsOut === 2 ? i * 2 : i] = clamp(Math.round(vl * 32767), -32768, 32767);

      if (procR) {
        let vr = procR[i];
        if (vr > 1 || vr < -1) {
          clippedSamples++;
          vr = clamp(vr, -1, 1);
        }
        if (Math.abs(vr) > outPeak) outPeak = Math.abs(vr);
        sumSq += vr * vr;
        int16[i * 2 + 1] = clamp(Math.round(vr * 32767), -32768, 32767);
      }
    }

    const rms = totalSamples > 0 ? Math.sqrt(sumSq / totalSamples) : 0;
    const peakDbfs = outPeak > 1e-6 ? 20 * Math.log10(outPeak) : -96;
    const rmsDbfs = rms > 1e-6 ? 20 * Math.log10(rms) : -96;
    const wavBytes = encodeWav44(int16, SAMPLE_RATE, channelsOut);
    // Camera buffer is always normalized internally to 48 kHz stereo 16-bit (4 B/frame)
    const cameraPcmBytes = frameCount * 4;

    return {
      wavBytes: wavBytes,
      int16: int16,
      sampleRate: SAMPLE_RATE,
      channels: channelsOut,
      frameCount: frameCount,
      durationSec: frameCount / SAMPLE_RATE,
      pcmBytes: cameraPcmBytes,
      wavBytesLen: wavBytes.length,
      clippedSamples: clippedSamples,
      peakDbfs: peakDbfs,
      rmsDbfs: rmsDbfs,
      truncated: truncated
    };
  }

  function sliceFloat(src, startIdx, len) {
    const out = new Float32Array(len);
    const i0 = Math.max(0, startIdx);
    const avail = Math.min(len, Math.max(0, src.length - i0));
    if (avail > 0) out.set(src.subarray(i0, i0 + avail), 0);
    return out;
  }

  function evaluateAdvice(metrics, targetId, lang) {
    const isEn = lang === "en";
    const t = getTarget(targetId);
    const m = metrics || {};
    const dur = Number(m.durationSec) || 0;
    const leadMs = Number(m.leadingSilenceMs) || 0;
    const clipped = Number(m.clippedSamples) || 0;
    const peak = typeof m.peakDbfs === "number" ? m.peakDbfs : -96;
    const pcmBytes = Number(m.pcmBytes) || 0;
    const ch = m.channels === 1 ? 1 : 2;
    const fn = m.filenameInfo || sanitizeWavFilename(t.defaultFilename, t.id);

    const items = [];
    let overall = "ok";
    const bump = (lvl) => {
      if (lvl === "err") overall = "err";
      else if (lvl === "warn" && overall === "ok") overall = "warn";
    };

    // 1. Duration
    let durationTag = "";
    if (dur <= 0.001) {
      bump("err");
      durationTag = isEn ? "Empty" : "无有效音频";
      items.push({
        id: "duration",
        level: "err",
        title: isEn ? "No audio selected" : "尚未载入有效音频",
        detail: isEn ? "Drop a file or pick a built-in preset to begin." : "请拖入音频文件或点击内置示例快速试听。"
      });
    } else if (dur < t.minOkSec) {
      bump("warn");
      durationTag = isEn ? "Too short" : "偏短";
      items.push({
        id: "duration",
        level: "warn",
        title: isEn ? `Short duration (${dur.toFixed(2)} s)` : `时长偏短（${dur.toFixed(2)} 秒）`,
        detail: isEn
          ? `Below ${t.minOkSec.toFixed(2)} s may sound clipped on the small camera speaker. Recommended: ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} s.`
          : `低于 ${t.minOkSec.toFixed(2)} 秒在小扬声器上容易显得单薄发脆，推荐控制在 ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} 秒。`
      });
    } else if (dur <= t.recMaxSec + 0.005) {
      durationTag = isEn ? "Ideal" : "黄金时长";
      items.push({
        id: "duration",
        level: "ok",
        title: isEn ? `Ideal duration (${dur.toFixed(2)} s)` : `黄金时长（${dur.toFixed(2)} 秒）`,
        detail: isEn
          ? t.id === "shutter"
            ? `Fits the crisp ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} s window — snappy in continuous shooting.`
            : `Fits the clean ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} s window — clear without delaying workflow.`
          : t.id === "shutter"
            ? `处于 ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} 秒黄金区间，单拍跟手、连拍不拖沓。`
            : `处于 ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} 秒黄金区间，清晰提示不拖泥带水。`
      });
    } else if (dur <= t.warnMaxSec + 0.005) {
      durationTag = isEn ? "Good" : "略偏长";
      items.push({
        id: "duration",
        level: "ok",
        title: isEn ? `Usable length (${dur.toFixed(2)} s)` : `可用但略偏长（${dur.toFixed(2)} 秒）`,
        detail: isEn
          ? `Works reliably under the 1.024 s limit. Trimming closer to ${t.recMaxSec.toFixed(2)} s feels snappier.`
          : `低于 1.024 秒上限可正常运行；如需连拍更利落，建议裁至 ${t.recMaxSec.toFixed(2)} 秒以内。`
      });
    } else if (!m.truncated) {
      bump("warn");
      durationTag = isEn ? "Near cap" : "接近上限";
      items.push({
        id: "duration",
        level: "warn",
        title: isEn ? `Near 1.024 s limit (${dur.toFixed(2)} s)` : `接近 1.024 秒硬上限（${dur.toFixed(2)} 秒）`,
        detail: isEn
          ? `Z50II caps DMA buffers at 1.024 s (192 KiB). Consider trimming to ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} s to avoid trailing overlap.`
          : `Z50II 硬件缓冲上限为 1.024 秒（192 KiB）。建议精简至 ${t.recMinSec.toFixed(2)}–${t.recMaxSec.toFixed(2)} 秒以免连拍重叠。`
      });
    } else {
      bump("warn");
      durationTag = isEn ? "Clamped 1.024 s" : "已截断 1.024 s";
      items.push({
        id: "duration",
        level: "warn",
        title: isEn ? "Truncated to 1.024 s" : "已自动截断至 1.024 秒",
        detail: isEn
          ? "Selection exceeded the Z50II 192 KiB hardware cap; drag the selection handles to pick the sharpest highlight."
          : "原选区超过 Z50II 192 KiB 硬件上限，请拖动黄线截取最清脆的瞬态片段。"
      });
    }

    // 2. Leading silence
    if (leadMs > 25) {
      bump("warn");
      items.push({
        id: "silence",
        level: "warn",
        title: isEn ? `Leading silence: ${Math.round(leadMs)} ms` : `开头留有 ${Math.round(leadMs)} ms 静音`,
        detail: isEn
          ? "You will feel a slight delay after pressing the button. Click Auto-Trim or drag the left handle to the wave attack."
          : "按下按键时会感觉慢半拍才响。建议点「自动裁静音」或把左侧黄线拖到波形起跳处。"
      });
    } else if (dur > 0.001) {
      items.push({
        id: "silence",
        level: "ok",
        title: isEn ? `Tight trigger (${Math.round(leadMs)} ms lead)` : `起音干脆（前导 ${Math.round(leadMs)} ms）`,
        detail: isEn ? "Instant tactile response with no noticeable shutter lag." : "几乎无前置空白，按键触发跟手。"
      });
    }

    // 3. Loudness & Clipping
    if (clipped > 0) {
      bump("warn");
      items.push({
        id: "loudness",
        level: "warn",
        title: isEn ? `Clipping detected (${clipped} samples)` : `检测到削波（${clipped} 个采样）`,
        detail: isEn
          ? "Lower the gain slider slightly (towards 0 dB or negative) to prevent distortion on the camera speaker."
          : "峰值超过 0 dBFS 可能出现破音，请将增益滑块向左调低。"
      });
    } else if (dur > 0.001 && peak < -18) {
      bump("warn");
      items.push({
        id: "loudness",
        level: "warn",
        title: isEn ? `Quiet output (${peak.toFixed(1)} dBFS)` : `音量偏小（峰值 ${peak.toFixed(1)} dBFS）`,
        detail: isEn
          ? "Enable Normalize (-1 dBFS) or raise gain so the sound stays audible outdoors."
          : "建议开启「归一化 -1 dBFS」或适度提升增益，避免户外环境听不清。"
      });
    } else if (dur > 0.001) {
      items.push({
        id: "loudness",
        level: "ok",
        title: isEn ? `Clean headroom (${peak.toFixed(1)} dBFS)` : `响度均衡（峰值 ${peak.toFixed(1)} dBFS）`,
        detail: isEn ? "No clipping; balanced for the Z50II built-in speaker." : "无削波失真，适合 Z50II 机身扬声器。"
      });
    }

    // 4. Format & filename
    const kb = (pcmBytes / 1024).toFixed(1);
    const chLabel = ch === 1 ? (isEn ? "Mono" : "单声道") : (isEn ? "Stereo" : "立体声");
    if (fn.hadNonAscii && !t.fixedFilename) {
      bump("warn");
      items.push({
        id: "format",
        level: "warn",
        title: isEn ? `Filename sanitized -> ${fn.filename}` : `文件名已自动净化为 ${fn.filename}`,
        detail: isEn
          ? "Camera filesystem API accepts ASCII filenames only (max 48 chars). 48 kHz 16-bit PCM WAV verified."
          : "机身窄字符文件系统不支持中文/特殊字符，已转为合规英文名。格式为原生 48 kHz 16-bit PCM。"
      });
    } else if (fn.reserved && !t.fixedFilename) {
      bump("warn");
      items.push({
        id: "format",
        level: "warn",
        title: isEn ? `DOS reserved name renamed -> ${fn.filename}` : `避开系统保留名，已改为 ${fn.filename}`,
        detail: isEn ? "48 kHz 16-bit PCM WAV, 44-byte clean header." : "标准 44 字节头，48 kHz 16-bit PCM 原生免重采样。"
      });
    } else {
      items.push({
        id: "format",
        level: "ok",
        title: isEn
          ? `Native 48 kHz · 16-bit ${chLabel} (${kb} / 192 KiB)`
          : `原生 48 kHz · 16-bit ${chLabel}（${kb} / 192 KiB）`,
        detail: isEn
          ? `Canonical 44-byte header · Zero metadata · Target: FENESTRA/${t.dir}/${fn.filename}`
          : `标准 44 字节头 · 无冗余元数据 · 路径：FENESTRA/${t.dir}/${fn.filename}`
      });
    }

    const summary = overall === "ok"
      ? (isEn ? "Ready for Z50II" : "完美适配 Z50II")
      : overall === "warn"
        ? (isEn ? "Usable · Tips below" : "可用 · 建议优化")
        : (isEn ? "Action needed" : "需先载入音频");

    return { overallLevel: overall, summary: summary, durationTag: durationTag, items: items };
  }

  // Deterministic PRNG for clean, repeatable shutter sound synthesis
  function makeRng(seed) {
    let s = seed >>> 0;
    return function () {
      s = (s * 1664525 + 1013904223) >>> 0;
      return (s / 0x100000000) * 2 - 1;
    };
  }

  function addClickBurst(out, t0Sec, rng, amp, hpDecay, bodyFreq, bodyAmp) {
    const start = Math.floor(t0Sec * SAMPLE_RATE);
    const len = Math.floor(0.09 * SAMPLE_RATE);
    let prev = 0;
    for (let i = 0; i < len && start + i < out.length; i++) {
      const t = i / SAMPLE_RATE;
      const noise = rng();
      const hp = noise - prev * 0.65;
      prev = noise;
      const env = Math.exp(-t * hpDecay);
      const body = Math.sin(2 * Math.PI * bodyFreq * t) * Math.exp(-t * 95) * bodyAmp;
      const ring = Math.sin(2 * Math.PI * (bodyFreq * 3.1) * t) * Math.exp(-t * 180) * (bodyAmp * 0.45);
      out[start + i] += hp * env * amp + body + ring;
    }
  }

  function synthesizePreset(presetId) {
    const sr = SAMPLE_RATE;
    const rng = makeRng(0x502f3e71);
    if (presetId === "rangefinder_soft") {
      const n = Math.floor(0.24 * sr);
      const l = new Float32Array(n);
      const r = new Float32Array(n);
      addClickBurst(l, 0.005, rng, 0.48, 220, 420, 0.30);
      addClickBurst(l, 0.068, rng, 0.38, 190, 340, 0.25);
      for (let i = 0; i < n; i++) {
        r[i] = l[i] * 0.96;
        l[i] *= 1.0;
      }
      return { channels: [l, r], sampleRate: sr, targetId: "shutter" };
    }
    if (presetId === "rec_start") {
      const n = Math.floor(0.18 * sr);
      const l = new Float32Array(n);
      const r = new Float32Array(n);
      for (let i = 0; i < n; i++) {
        const t = i / sr;
        const atk = Math.min(1, t / 0.005);
        const env = atk * Math.exp(-t * 21);
        const sig = (Math.sin(2 * Math.PI * 1980 * t) * 0.72 + Math.sin(2 * Math.PI * 3960 * t) * 0.16) * env;
        l[i] = sig;
        r[i] = sig;
      }
      return { channels: [l, r], sampleRate: sr, targetId: "recstart" };
    }
    if (presetId === "rec_stop") {
      const n = Math.floor(0.28 * sr);
      const l = new Float32Array(n);
      const r = new Float32Array(n);
      for (let i = 0; i < n; i++) {
        const t = i / sr;
        let sig = 0;
        if (t < 0.115) {
          const env = Math.min(1, t / 0.004) * Math.exp(-t * 26);
          sig += Math.sin(2 * Math.PI * 1760 * t) * 0.68 * env;
        }
        if (t >= 0.095) {
          const t2 = t - 0.095;
          const env = Math.min(1, t2 / 0.004) * Math.exp(-t2 * 22);
          sig += Math.sin(2 * Math.PI * 1320 * t2) * 0.72 * env;
        }
        l[i] = sig;
        r[i] = sig;
      }
      return { channels: [l, r], sampleRate: sr, targetId: "recstop" };
    }
    // Default: mech_crisp
    const n = Math.floor(0.16 * sr);
    const l = new Float32Array(n);
    const r = new Float32Array(n);
    addClickBurst(l, 0.004, rng, 0.78, 175, 290, 0.42);
    addClickBurst(l, 0.052, rng, 0.48, 165, 240, 0.32);
    for (let i = 0; i < n; i++) {
      r[i] = l[i] * 0.98;
    }
    return { channels: [l, r], sampleRate: sr, targetId: "shutter" };
  }

  return {
    SAMPLE_RATE: SAMPLE_RATE,
    MAX_PCM_BYTES: MAX_PCM_BYTES,
    MAX_FRAMES: MAX_FRAMES,
    MAX_DURATION_SEC: MAX_DURATION_SEC,
    MIN_DURATION_SEC: MIN_DURATION_SEC,
    TARGETS: TARGETS,
    PRESETS: PRESETS,
    getTarget: getTarget,
    sanitizeWavFilename: sanitizeWavFilename,
    mixChannelsToMono: mixChannelsToMono,
    autoTrimSelection: autoTrimSelection,
    measureLeadingSilenceMs: measureLeadingSilenceMs,
    resampleWindowedSinc: resampleWindowedSinc,
    encodeWav44: encodeWav44,
    inspectWav: inspectWav,
    processAudioToWav: processAudioToWav,
    evaluateAdvice: evaluateAdvice,
    synthesizePreset: synthesizePreset
  };
});
