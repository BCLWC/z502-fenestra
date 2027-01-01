/* Z50II Fenestra WAV Audio Studio — interactive browser UI controller.
 * Inspired by WonderLantern Z30's shutter audio workflow, tailored to Z50II's
 * 48 kHz 16-bit PCM pipeline (SHUTTR.WLM + RECBEEP.WLM, max 1.024 s / 192 KiB).
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function () {
  "use strict";

  const Studio = window.FxWavStudio;
  if (!Studio) return;

  const $ = (id) => document.getElementById(id);

  const TEXT = {
    zh: {
      panelTitle: "WAV 音频工坊",
      panelSub: "本地把 MP3 / WAV / M4A / FLAC / OGG 转成 Z50II 原生 48 kHz · 16-bit PCM · 44 字节标准 WAV，实时给出时长、静音与响度建议。",
      dropTitle: "拖入任意音频文件，或点击下方示例即刻体验",
      dropHint: "支持 WAV / MP3 / M4A / AAC / FLAC / OGG · 全程浏览器本地处理，零上传",
      pickAudio: "选择音频文件",
      presetsLabel: "内置示例",
      autoTrim: "自动裁静音",
      trimMax: "1.02s",
      normLabel: "归一化 -1 dBFS",
      fadeLabel: "防爆音淡入淡出",
      chStereo: "立体声",
      chMono: "单声道",
      gainLabel: "增益",
      gainHint: "双击归零",
      playOut: "试听成品",
      playRaw: "原声对比",
      stop: "停止",
      adviceTitle: "智能建议",
      filenameLabel: "导出路径与文件名",
      filenameFixedHint: "固定文件名（RECBEEP.WLM 自动读取）",
      filenameShutterHint: "仅英文/数字，开机自动扫描 SND/*.WAV",
      addCard: "加入 SD 卡包 (SND/)",
      downloadWav: "下载 .WAV",
      usbUpload: "WebUSB 直传相机",
      usbNeedConn: "请先在下方连接 WebUSB 相机（开发模式）",
      emptyCanvas: "拖入音频或点击上方内置示例开始制作",
      selEmpty: "未载入音频",
      sourceMeta: (name, dur, rate, ch) => `${name} · 原始 ${dur.toFixed(2)}s · ${(rate / 1000).toFixed(rate % 1000 ? 1 : 0)} kHz · ${ch === 1 ? "单声道" : "立体声"}`,
      selMeta: (s, e, d, kb) => `选区 ${s.toFixed(2)}s – ${e.toFixed(2)}s · 时长 ${d.toFixed(2)}s · 约 ${kb} KiB`,
      decodeFail: (msg) => `音频解码失败：${msg}`,
      addedCard: (name) => `已将 ${name} 加入 SD 卡包 SND/ 目录`,
      downloaded: (name) => `已导出 ${name}`,
      usbUploaded: (name, crc) => `已直传 FENESTRA/SND/${name}（CRC-32 ${crc}）`,
      bandHint: "绿区：黄金推荐时长 · 仅保留选区内音频"
    },
    en: {
      panelTitle: "WAV Audio Studio",
      panelSub: "Convert MP3 / WAV / M4A / FLAC / OGG locally into native Z50II 48 kHz 16-bit PCM canonical 44-byte WAVs with live duration, silence & loudness advice.",
      dropTitle: "Drop any audio file or click a built-in preset to try",
      dropHint: "WAV / MP3 / M4A / AAC / FLAC / OGG · 100% local in your browser, zero uploads",
      pickAudio: "Choose Audio",
      presetsLabel: "Presets",
      autoTrim: "Auto-Trim",
      trimMax: "1.02s",
      normLabel: "Normalize -1 dBFS",
      fadeLabel: "Anti-pop fade",
      chStereo: "Stereo",
      chMono: "Mono",
      gainLabel: "Gain",
      gainHint: "Double-click to reset",
      playOut: "Preview Output",
      playRaw: "Raw A/B",
      stop: "Stop",
      adviceTitle: "Smart Advisor",
      filenameLabel: "Output Path & Filename",
      filenameFixedHint: "Fixed filename (loaded automatically by RECBEEP.WLM)",
      filenameShutterHint: "ASCII only; auto-scanned from SND/*.WAV on boot",
      addCard: "Add to Card (SND/)",
      downloadWav: "Download .WAV",
      usbUpload: "Send via WebUSB",
      usbNeedConn: "Connect your Z50II in WebUSB dev mode below first",
      emptyCanvas: "Drop an audio file or pick a preset above",
      selEmpty: "No audio loaded",
      sourceMeta: (name, dur, rate, ch) => `${name} · Raw ${dur.toFixed(2)}s · ${(rate / 1000).toFixed(rate % 1000 ? 1 : 0)} kHz · ${ch === 1 ? "Mono" : "Stereo"}`,
      selMeta: (s, e, d, kb) => `Range ${s.toFixed(2)}s – ${e.toFixed(2)}s · ${d.toFixed(2)}s · ~${kb} KiB`,
      decodeFail: (msg) => `Failed to decode audio: ${msg}`,
      addedCard: (name) => `Added ${name} to SD card SND/`,
      downloaded: (name) => `Downloaded ${name}`,
      usbUploaded: (name, crc) => `Uploaded FENESTRA/SND/${name} (CRC-32 ${crc})`,
      bandHint: "Green zone: ideal duration · Only selected range is exported"
    }
  };

  const st = {
    lang: "zh",
    targetId: "shutter",
    filenameRaw: Studio.TARGETS.shutter.defaultFilename,
    sourceName: "",
    channels: null,    // Float32Array[]
    mono: null,        // Float32Array
    sampleRate: 48000,
    durationSec: 0,
    sel: { start: 0, end: 0 },
    normalize: true,
    fade: true,
    channelsOut: 2,
    gainDb: 0,
    rendered: null,
    renderSeq: 0,
    activePresetId: null,
    audioCtx: null,
    playSrc: null,
    playRaf: 0,
    playHeadSec: -1,
    drag: null         // { mode: "start"|"end"|"move", startX, origStart, origEnd }
  };

  function tr(key) {
    return TEXT[st.lang][key];
  }

  function toast(msg, kind) {
    if (window.Z502Customizer && window.Z502Customizer.showToast) {
      window.Z502Customizer.showToast(msg, kind);
    }
  }

  function getAudioCtx() {
    const Ctor = window.AudioContext || window.webkitAudioContext;
    if (!Ctor) throw new Error("Web Audio API unavailable");
    if (!st.audioCtx) st.audioCtx = new Ctor();
    if (st.audioCtx.state === "suspended") {
      st.audioCtx.resume().catch(() => {});
    }
    return st.audioCtx;
  }

  function stopPlayback() {
    if (st.playSrc) {
      try { st.playSrc.stop(); } catch (_e) {}
      st.playSrc = null;
    }
    if (st.playRaf) {
      cancelAnimationFrame(st.playRaf);
      st.playRaf = 0;
    }
    st.playHeadSec = -1;
    drawWave();
  }

  function escapeHtml(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  function getFilenameInfo() {
    return Studio.sanitizeWavFilename(st.filenameRaw, st.targetId);
  }

    let resampledCacheKey = "";
    let resampledCache = null;

  async function renderOutputAsync() {
    const seq = ++st.renderSeq;
    if (!st.channels || st.durationSec <= 0) {
      st.rendered = null;
      renderMetaAndAdvice();
      return;
    }

    const selDur = Math.min(Math.max(0, st.sel.end - st.sel.start), Studio.MAX_DURATION_SEC);
    const frameCount = Math.round(selDur * Studio.SAMPLE_RATE);
    const cacheKey = `${st.loadSeq || 0}|${st.sourceName}|${st.sampleRate}|${st.sel.start.toFixed(5)}|${st.sel.end.toFixed(5)}|${st.channelsOut}`;
    let resampledChannels = (resampledCacheKey === cacheKey) ? resampledCache : null;

    if (!resampledChannels && st.sampleRate !== Studio.SAMPLE_RATE && frameCount > 0 &&
        typeof window.OfflineAudioContext === "function") {
      try {
        const off = new window.OfflineAudioContext(st.channelsOut, frameCount, Studio.SAMPLE_RATE);
        const srcBuf = off.createBuffer(st.channels.length, st.channels[0].length, st.sampleRate);
        for (let c = 0; c < st.channels.length; c++) {
          srcBuf.copyToChannel(st.channels[c], c);
        }
        const src = off.createBufferSource();
        src.buffer = srcBuf;
        src.connect(off.destination);
        src.start(0, st.sel.start, selDur);
        const outBuf = await off.startRendering();
        if (seq !== st.renderSeq) return;
        resampledChannels = [];
        for (let c = 0; c < outBuf.numberOfChannels; c++) {
          resampledChannels.push(outBuf.getChannelData(c));
        }
        resampledCacheKey = cacheKey;
        resampledCache = resampledChannels;
      } catch (_err) {
        resampledChannels = null;
      }
    }

    if (seq !== st.renderSeq) return;
    st.rendered = Studio.processAudioToWav(st.channels, st.sampleRate, {
      startSec: st.sel.start,
      endSec: st.sel.end,
      channelsOut: st.channelsOut,
      normalize: st.normalize,
      fade: st.fade,
      gainDb: st.gainDb,
      resampledChannels: resampledChannels
    });
    renderMetaAndAdvice();
    drawWave();
  }

  function loadAudioChannels(channels, sampleRate, label, opts) {
    stopPlayback();
    st.loadSeq = (st.loadSeq || 0) + 1;
    resampledCacheKey = "";
    resampledCache = null;
    st.channels = channels;
    st.sampleRate = sampleRate;
    st.mono = Studio.mixChannelsToMono(channels);
    st.durationSec = st.mono.length / sampleRate;
    st.sourceName = label;
    st.activePresetId = (opts && opts.presetId) || null;
    if (opts && opts.targetId && Studio.TARGETS[opts.targetId]) {
      st.targetId = opts.targetId;
    }
    if (opts && opts.suggestedFilename && !Studio.getTarget(st.targetId).fixedFilename) {
      st.filenameRaw = Studio.sanitizeWavFilename(opts.suggestedFilename, st.targetId).filename;
    }
    st.sel = Studio.autoTrimSelection(st.mono, st.sampleRate, Studio.MAX_DURATION_SEC);
    renderTargetUi();
    renderPresets();
    renderOutputAsync();
    drawWave();
  }

  function loadPreset(presetId) {
    const res = Studio.synthesizePreset(presetId);
    const meta = Studio.PRESETS.find((p) => p.id === presetId);
    const label = meta ? (st.lang === "zh" ? meta.zh : meta.en) : presetId;
    const fname = res.targetId === "shutter" ? `${presetId.toUpperCase()}.WAV` : Studio.TARGETS[res.targetId].fixedFilename;
    loadAudioChannels(res.channels, res.sampleRate, label, {
      presetId: presetId,
      targetId: res.targetId,
      suggestedFilename: fname
    });
  }

  async function loadAudioFile(file) {
    try {
      const arr = await file.arrayBuffer();
      const ctx = getAudioCtx();
      const buf = await ctx.decodeAudioData(arr.slice(0));
      const ch = [];
      for (let c = 0; c < buf.numberOfChannels; c++) {
        ch.push(new Float32Array(buf.getChannelData(c)));
      }
      const baseName = file.name.replace(/\.[^.]+$/, "");
      loadAudioChannels(ch, buf.sampleRate, file.name, {
        suggestedFilename: baseName + ".WAV"
      });
    } catch (err) {
      toast(tr("decodeFail")(err && err.message ? err.message : String(err)), "err");
    }
  }

  function setTarget(targetId) {
    if (!Studio.TARGETS[targetId]) return;
    st.targetId = targetId;
    const target = Studio.getTarget(targetId);
    if (target.fixedFilename) {
      st.filenameRaw = target.fixedFilename;
    } else if (st.filenameRaw === "RECSTART.WAV" || st.filenameRaw === "RECSTOP.WAV") {
      st.filenameRaw = target.defaultFilename;
    }
    renderTargetUi();
    renderMetaAndAdvice();
    drawWave();
  }

  function applyQuickTrim(sec) {
    if (!st.mono || st.durationSec <= 0) return;
    const maxSec = Math.min(sec, Studio.MAX_DURATION_SEC);
    const start = st.sel.start;
    let end = Math.min(st.durationSec, start + maxSec);
    if (end - start < 0.02 && st.durationSec >= 0.02) {
      end = st.durationSec;
    }
    st.sel = { start: start, end: end };
    renderOutputAsync();
    drawWave();
  }

  async function playPreview(useRaw) {
    if (!st.channels || st.durationSec <= 0) return;
    stopPlayback();
    try {
      const ctx = getAudioCtx();
      let buf;
      let startOff = st.sel.start;
      let dur = Math.min(st.sel.end - st.sel.start, Studio.MAX_DURATION_SEC);
      if (useRaw) {
        buf = ctx.createBuffer(st.channels.length, st.channels[0].length, st.sampleRate);
        for (let c = 0; c < st.channels.length; c++) buf.copyToChannel(st.channels[c], c);
      } else {
        if (!st.rendered || !st.rendered.int16 || st.rendered.frameCount === 0) return;
        const r = st.rendered;
        buf = ctx.createBuffer(r.channels, r.frameCount, r.sampleRate);
        for (let c = 0; c < r.channels; c++) {
          const chData = buf.getChannelData(c);
          for (let i = 0; i < r.frameCount; i++) {
            chData[i] = r.int16[i * r.channels + c] / 32768;
          }
        }
        startOff = 0;
        dur = r.durationSec;
      }

      const src = ctx.createBufferSource();
      src.buffer = buf;
      src.connect(ctx.destination);
      const t0 = ctx.currentTime;
      st.playSrc = src;
      src.onended = () => {
        if (st.playSrc === src) {
          st.playSrc = null;
          if (st.playRaf) { cancelAnimationFrame(st.playRaf); st.playRaf = 0; }
          st.playHeadSec = -1;
          drawWave();
        }
      };
      src.start(0, startOff, dur);
      const tick = () => {
        if (st.playSrc !== src) return;
        const elapsed = ctx.currentTime - t0;
        st.playHeadSec = Math.min(st.sel.end, st.sel.start + elapsed);
        drawWave();
        st.playRaf = requestAnimationFrame(tick);
      };
      st.playRaf = requestAnimationFrame(tick);
    } catch (err) {
      toast(String(err && err.message ? err.message : err), "err");
    }
  }

  function drawWave() {
    const canvas = $("audio-wave-canvas");
    if (!canvas) return;
    const rect = canvas.getBoundingClientRect();
    const w = Math.round(rect.width || canvas.clientWidth || 0);
    const h = Math.round(rect.height || canvas.clientHeight || 0);
    if (w <= 0 || h <= 0) return;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
      canvas.width = Math.round(w * dpr);
      canvas.height = Math.round(h * dpr);
    }
    const g = canvas.getContext("2d");
    if (!g) return;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);

    // Background
    g.fillStyle = "#090b10";
    g.fillRect(0, 0, w, h);

    // Subtle horizontal grid
    g.strokeStyle = "rgba(255,255,255,0.06)";
    g.lineWidth = 1;
    g.beginPath();
    g.moveTo(0, h / 2);
    g.lineTo(w, h / 2);
    g.stroke();

    if (!st.mono || st.durationSec <= 0) {
      g.fillStyle = "rgba(148,163,184,0.68)";
      g.font = '500 13px -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif';
      g.textAlign = "center";
      g.textBaseline = "middle";
      g.fillText(tr("emptyCanvas"), w / 2, h / 2);
      return;
    }

    const dur = st.durationSec;
    const target = Studio.getTarget(st.targetId);
    const xs = (st.sel.start / dur) * w;
    const xe = (st.sel.end / dur) * w;

    // Recommended duration green band anchored at selection start
    const recMinX = ((st.sel.start + target.recMinSec) / dur) * w;
    const recMaxX = Math.min(w, ((st.sel.start + target.recMaxSec) / dur) * w);
    if (recMaxX > recMinX) {
      g.fillStyle = "rgba(52, 211, 153, 0.16)";
      g.fillRect(recMinX, 0, recMaxX - recMinX, h);
      g.fillStyle = "rgba(52, 211, 153, 0.65)";
      g.fillRect(recMinX, 0, recMaxX - recMinX, 2);
      g.strokeStyle = "rgba(52, 211, 153, 0.48)";
      g.setLineDash([3, 3]);
      g.beginPath();
      g.moveTo(recMinX, 0); g.lineTo(recMinX, h);
      g.moveTo(recMaxX, 0); g.lineTo(recMaxX, h);
      g.stroke();
      g.setLineDash([]);
    }

    // Hard 1.024s ceiling marker when source is longer than 1.024s
    if (st.sel.start + Studio.MAX_DURATION_SEC < dur - 0.002) {
      const capX = ((st.sel.start + Studio.MAX_DURATION_SEC) / dur) * w;
      g.strokeStyle = "rgba(248, 113, 113, 0.72)";
      g.setLineDash([4, 4]);
      g.beginPath();
      g.moveTo(capX, 0);
      g.lineTo(capX, h);
      g.stroke();
      g.setLineDash([]);
    }

    // Waveform bars
    const mono = st.mono;
    const step = Math.max(1, Math.floor(mono.length / w));
    const mid = h / 2;
    const amp = h * 0.42;
    const barColor = st.targetId === "shutter" ? "#f6c431" : "#38bdf8";

    for (let x = 0; x < w; x++) {
      const i0 = Math.floor((x / w) * mono.length);
      const i1 = Math.min(mono.length, i0 + step);
      let mn = 0;
      let mx = 0;
      for (let i = i0; i < i1; i++) {
        const v = mono[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
      }
      const inside = x >= xs && x <= xe;
      g.fillStyle = inside ? barColor : "rgba(148, 163, 184, 0.30)";
      const top = mid - mx * amp;
      const barH = Math.max(1.5, (mx - mn) * amp);
      g.fillRect(x, top, 1.25, barH);
    }

    // Dim outside selection
    g.fillStyle = "rgba(5, 7, 11, 0.45)";
    if (xs > 0) g.fillRect(0, 0, xs, h);
    if (xe < w) g.fillRect(xe, 0, w - xe, h);

    // Selection handles
    const handleCol = st.targetId === "shutter" ? "#f6c431" : "#38bdf8";
    g.fillStyle = handleCol;
    g.fillRect(Math.max(0, xs - 1), 0, 2, h);
    g.fillRect(Math.min(w - 2, xe - 1), 0, 2, h);
    g.beginPath();
    g.roundRect ? g.roundRect(Math.max(0, xs - 6), 4, 12, 18, 4) : g.rect(Math.max(0, xs - 6), 4, 12, 18);
    g.fill();
    g.beginPath();
    g.roundRect ? g.roundRect(Math.min(w - 12, xe - 6), h - 22, 12, 18, 4) : g.rect(Math.min(w - 12, xe - 6), h - 22, 12, 18);
    g.fill();

    // Playhead
    if (st.playHeadSec >= 0) {
      const px = (st.playHeadSec / dur) * w;
      g.fillStyle = "#ffffff";
      g.fillRect(px - 1, 0, 2, h);
    }
  }

  function renderTargetUi() {
    document.querySelectorAll("[data-audio-target]").forEach((btn) => {
      btn.classList.toggle("active", btn.getAttribute("data-audio-target") === st.targetId);
    });
    const target = Studio.getTarget(st.targetId);
    const hintEl = $("audio-target-hint");
    if (hintEl) hintEl.textContent = st.lang === "zh" ? target.hintZh : target.hintEn;

    const nameInput = $("audio-filename-input");
    const nameHint = $("audio-filename-hint");
    const lockTag = $("audio-lock-tag");
    if (nameInput) {
      nameInput.value = target.fixedFilename ? target.fixedFilename : st.filenameRaw;
      nameInput.readOnly = Boolean(target.fixedFilename);
      nameInput.classList.toggle("is-locked", Boolean(target.fixedFilename));
    }
    if (lockTag) {
      lockTag.classList.toggle("hidden", !target.fixedFilename);
      lockTag.textContent = st.lang === "zh" ? "固定" : "LOCKED";
    }
    if (nameHint) {
      nameHint.textContent = target.fixedFilename ? tr("filenameFixedHint") : tr("filenameShutterHint");
    }
  }

  function renderPresets() {
    const wrap = $("audio-presets-row");
    if (!wrap) return;
    wrap.innerHTML = "";
    for (const p of Studio.PRESETS) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "audio-preset-btn" + (st.activePresetId === p.id ? " active" : "");
      btn.setAttribute("data-preset-id", p.id);
      btn.innerHTML =
        `<span class="ap-name">${escapeHtml(st.lang === "zh" ? p.zh : p.en)}</span>` +
        `<span class="ap-sub">${escapeHtml(st.lang === "zh" ? p.subZh : p.subEn)}</span>`;
      btn.addEventListener("click", () => loadPreset(p.id));
      wrap.appendChild(btn);
    }
  }

  function renderUsbButton() {
    const btn = $("audio-usb-upload-btn");
    if (!btn) return;
    const connected = Boolean(
      window.Z502CameraUsb && window.Z502CameraUsb.canUpload && window.Z502CameraUsb.canUpload()
    );
    const canUpload = Boolean(st.rendered && st.rendered.wavBytesLen > 44 && connected);
    btn.disabled = !canUpload;
    btn.classList.toggle("is-offline", !connected);
    btn.textContent = connected
      ? tr("usbUpload")
      : (st.lang === "zh" ? "WebUSB 直传（未连接）" : "WebUSB (Not connected)");
    btn.title = canUpload ? "" : tr("usbNeedConn");
  }

  function renderMetaAndAdvice() {
    const hasAudio = Boolean(st.rendered && st.rendered.frameCount > 0);
    const srcEl = $("audio-source-meta");
    const selEl = $("audio-sel-meta");
    if (srcEl) {
      srcEl.textContent = st.durationSec > 0
        ? tr("sourceMeta")(st.sourceName, st.durationSec, st.sampleRate, st.channels.length)
        : "";
    }
    if (selEl) {
      selEl.textContent = hasAudio
        ? tr("selMeta")(st.sel.start, st.sel.end, st.rendered.durationSec, (st.rendered.pcmBytes / 1024).toFixed(1))
        : tr("selEmpty");
    }

    const leadMs = hasAudio ? Studio.measureLeadingSilenceMs(st.mono, st.sampleRate, st.sel.start, st.sel.end) : 0;
    const fnInfo = getFilenameInfo();
    const advice = Studio.evaluateAdvice({
      durationSec: hasAudio ? st.rendered.durationSec : 0,
      leadingSilenceMs: leadMs,
      clippedSamples: hasAudio ? st.rendered.clippedSamples : 0,
      peakDbfs: hasAudio ? st.rendered.peakDbfs : -96,
      pcmBytes: hasAudio ? st.rendered.pcmBytes : 0,
      wavBytesLen: hasAudio ? st.rendered.wavBytesLen : 44,
      channels: st.channelsOut,
      filenameInfo: fnInfo,
      truncated: hasAudio ? st.rendered.truncated : false
    }, st.targetId, st.lang);

    const badge = $("audio-advice-badge");
    if (badge) {
      badge.className = "badge " + (
        advice.overallLevel === "ok" ? "badge-verified"
          : advice.overallLevel === "warn" ? "badge-experimental" : "badge-cat"
      );
      badge.textContent = advice.summary;
    }

    const durPill = $("audio-dur-pill");
    if (durPill) {
      durPill.textContent = hasAudio ? `${st.rendered.durationSec.toFixed(2)} s · ${advice.durationTag}` : "--";
      durPill.className = "badge " + (
        !hasAudio ? "badge-cat" : (advice.items[0] && advice.items[0].level === "ok" ? "badge-verified" : "badge-experimental")
      );
    }

    const listEl = $("audio-advice-list");
    if (listEl) {
      listEl.innerHTML = "";
      for (const item of advice.items) {
        const div = document.createElement("div");
        div.className = `audio-advice-item is-${item.level}`;
        const icon = item.level === "ok" ? "✓" : item.level === "warn" ? "!" : "·";
        div.innerHTML =
          `<span class="aa-icon">${icon}</span>` +
          `<div class="aa-copy"><strong>${escapeHtml(item.title)}</strong><span>${escapeHtml(item.detail)}</span></div>`;
        listEl.appendChild(div);
      }
    }

    const pathPreview = $("audio-path-preview");
    if (pathPreview) {
      const target = Studio.getTarget(st.targetId);
      pathPreview.textContent = `FENESTRA/${target.dir}/${fnInfo.filename}`;
    }

    for (const id of ["audio-play-out-btn", "audio-play-raw-btn", "audio-add-card-btn", "audio-download-btn", "audio-autotrim-btn"]) {
      const el = $(id);
      if (el) el.disabled = !hasAudio;
    }
    const stopBtn = $("audio-stop-btn");
    if (stopBtn) stopBtn.disabled = !hasAudio;
    renderUsbButton();
  }

  function applyI18n() {
    const map = [
      ["audio-panel-title", "panelTitle"],
      ["audio-panel-sub", "panelSub"],
      ["audio-drop-title", "dropTitle"],
      ["audio-drop-hint", "dropHint"],
      ["audio-pick-btn", "pickAudio"],
      ["audio-presets-label", "presetsLabel"],
      ["audio-autotrim-btn", "autoTrim"],
      ["audio-norm-label", "normLabel"],
      ["audio-fade-label", "fadeLabel"],
      ["audio-ch-stereo-label", "chStereo"],
      ["audio-ch-mono-label", "chMono"],
      ["audio-gain-label", "gainLabel"],
      ["audio-play-out-btn", "playOut"],
      ["audio-play-raw-btn", "playRaw"],
      ["audio-stop-btn", "stop"],
      ["audio-advice-title", "adviceTitle"],
      ["audio-filename-label", "filenameLabel"],
      ["audio-add-card-btn", "addCard"],
      ["audio-download-btn", "downloadWav"],
      ["audio-usb-upload-btn", "usbUpload"],
      ["audio-band-hint", "bandHint"]
    ];
    for (const [id, key] of map) {
      const el = $(id);
      if (el) el.textContent = tr(key);
    }
    const gainEl = $("audio-gain");
    if (gainEl) gainEl.title = tr("gainHint");
    document.querySelectorAll("[data-audio-target]").forEach((btn) => {
      const tid = btn.getAttribute("data-audio-target");
      const target = Studio.getTarget(tid);
      btn.textContent = st.lang === "zh" ? target.zh : target.en;
    });
    renderTargetUi();
    renderPresets();
    renderMetaAndAdvice();
    drawWave();
  }

  function wireCanvasDrag() {
    const canvas = $("audio-wave-canvas");
    if (!canvas) return;

    const getSecAt = (clientX) => {
      const rect = canvas.getBoundingClientRect();
      const ratio = Math.max(0, Math.min(1, (clientX - rect.left) / Math.max(1, rect.width)));
      return ratio * st.durationSec;
    };

    canvas.addEventListener("pointerdown", (e) => {
      if (!st.mono || st.durationSec <= 0) return;
      const rect = canvas.getBoundingClientRect();
      const x = e.clientX - rect.left;
      const w = Math.max(1, rect.width);
      const xs = (st.sel.start / st.durationSec) * w;
      const xe = (st.sel.end / st.durationSec) * w;

      if (Math.abs(x - xs) <= 12) {
        st.drag = { mode: "start", origStart: st.sel.start, origEnd: st.sel.end };
      } else if (Math.abs(x - xe) <= 12) {
        st.drag = { mode: "end", origStart: st.sel.start, origEnd: st.sel.end };
      } else if (x > xs && x < xe) {
        st.drag = { mode: "move", anchorSec: getSecAt(e.clientX), origStart: st.sel.start, origEnd: st.sel.end };
      } else {
        const span = Math.min(Studio.MAX_DURATION_SEC, st.sel.end - st.sel.start);
        const center = getSecAt(e.clientX);
        const start = Math.max(0, Math.min(st.durationSec - span, center - span / 2));
        st.sel = { start: start, end: start + span };
        drawWave();
        renderOutputAsync();
        return;
      }
      canvas.setPointerCapture && canvas.setPointerCapture(e.pointerId);
    });

    let dragRaf = 0;
    canvas.addEventListener("pointermove", (e) => {
      if (!st.drag || !st.mono || st.durationSec <= 0) return;
      const t = getSecAt(e.clientX);
      if (st.drag.mode === "start") {
        let s = Math.max(0, Math.min(st.drag.origEnd - Studio.MIN_DURATION_SEC, t));
        if (st.drag.origEnd - s > Studio.MAX_DURATION_SEC) s = st.drag.origEnd - Studio.MAX_DURATION_SEC;
        st.sel = { start: s, end: st.drag.origEnd };
      } else if (st.drag.mode === "end") {
        let en = Math.min(st.durationSec, Math.max(st.drag.origStart + Studio.MIN_DURATION_SEC, t));
        if (en - st.drag.origStart > Studio.MAX_DURATION_SEC) en = st.drag.origStart + Studio.MAX_DURATION_SEC;
        st.sel = { start: st.drag.origStart, end: en };
      } else if (st.drag.mode === "move") {
        const delta = t - st.drag.anchorSec;
        const span = st.drag.origEnd - st.drag.origStart;
        const s = Math.max(0, Math.min(st.durationSec - span, st.drag.origStart + delta));
        st.sel = { start: s, end: s + span };
      }
      if (!dragRaf) {
        dragRaf = requestAnimationFrame(() => {
          dragRaf = 0;
          drawWave();
          renderMetaAndAdvice();
        });
      }
    });

    const endDrag = () => {
      if (!st.drag) return;
      st.drag = null;
      renderOutputAsync();
    };
    canvas.addEventListener("pointerup", endDrag);
    canvas.addEventListener("pointercancel", endDrag);

    if (typeof ResizeObserver === "function") {
      new ResizeObserver(() => drawWave()).observe(canvas);
    }
    window.addEventListener("resize", () => drawWave());
  }

  function wire() {
    document.querySelectorAll("[data-audio-target]").forEach((btn) => {
      btn.addEventListener("click", () => setTarget(btn.getAttribute("data-audio-target")));
    });

    const pickBtn = $("audio-pick-btn");
    const fileInput = $("audio-file-input");
    if (pickBtn && fileInput) {
      pickBtn.addEventListener("click", () => fileInput.click());
      fileInput.addEventListener("change", (e) => {
        const f = e.target.files && e.target.files[0];
        if (f) loadAudioFile(f);
        e.target.value = "";
      });
    }

    const dz = $("audio-dropzone");
    if (dz) {
      dz.addEventListener("dragover", (e) => { e.preventDefault(); dz.classList.add("dragover"); });
      dz.addEventListener("dragleave", () => dz.classList.remove("dragover"));
      dz.addEventListener("drop", (e) => {
        e.preventDefault();
        dz.classList.remove("dragover");
        const f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
        if (f) loadAudioFile(f);
      });
    }

    const autoTrimBtn = $("audio-autotrim-btn");
    if (autoTrimBtn) {
      autoTrimBtn.addEventListener("click", () => {
        if (!st.mono || st.durationSec <= 0) return;
        st.sel = Studio.autoTrimSelection(st.mono, st.sampleRate, Studio.MAX_DURATION_SEC);
        renderOutputAsync();
        drawWave();
      });
    }

    document.querySelectorAll("[data-audio-trim]").forEach((btn) => {
      btn.addEventListener("click", () => applyQuickTrim(parseFloat(btn.getAttribute("data-audio-trim"))));
    });

    const normEl = $("audio-opt-norm");
    if (normEl) normEl.addEventListener("change", () => { st.normalize = normEl.checked; renderOutputAsync(); });

    const fadeEl = $("audio-opt-fade");
    if (fadeEl) fadeEl.addEventListener("change", () => { st.fade = fadeEl.checked; renderOutputAsync(); });

    document.querySelectorAll("[data-audio-ch]").forEach((btn) => {
      btn.addEventListener("click", () => {
        st.channelsOut = parseInt(btn.getAttribute("data-audio-ch"), 10) === 1 ? 1 : 2;
        document.querySelectorAll("[data-audio-ch]").forEach((b) => b.classList.toggle("active", b === btn));
        renderOutputAsync();
      });
    });

    const gainEl = $("audio-gain");
    const gainValEl = $("audio-gain-val");
    if (gainEl) {
      const updateGain = () => {
        st.gainDb = parseFloat(gainEl.value) || 0;
        if (gainValEl) gainValEl.textContent = `${st.gainDb > 0 ? "+" : ""}${st.gainDb.toFixed(1)} dB`;
      };
      gainEl.addEventListener("input", () => { updateGain(); renderOutputAsync(); });
      gainEl.addEventListener("dblclick", () => { gainEl.value = "0"; updateGain(); renderOutputAsync(); });
      updateGain();
    }

    const nameInput = $("audio-filename-input");
    if (nameInput) {
      nameInput.addEventListener("input", () => {
        if (!Studio.getTarget(st.targetId).fixedFilename) {
          st.filenameRaw = nameInput.value;
          renderMetaAndAdvice();
        }
      });
    }

    const playOutBtn = $("audio-play-out-btn");
    const playRawBtn = $("audio-play-raw-btn");
    const stopBtn = $("audio-stop-btn");
    if (playOutBtn) playOutBtn.addEventListener("click", () => playPreview(false));
    if (playRawBtn) playRawBtn.addEventListener("click", () => playPreview(true));
    if (stopBtn) stopBtn.addEventListener("click", stopPlayback);

    const addCardBtn = $("audio-add-card-btn");
    if (addCardBtn) {
      addCardBtn.addEventListener("click", () => {
        if (!st.rendered || !st.rendered.wavBytes) return;
        const fn = getFilenameInfo().filename;
        const target = Studio.getTarget(st.targetId);
        if (window.Z502Customizer && window.Z502Customizer.addSndAsset) {
          window.Z502Customizer.addSndAsset(fn, st.rendered.wavBytes.slice(), { pluginId: target.pluginId });
          toast(tr("addedCard")(fn), "ok");
        }
      });
    }

    const dlBtn = $("audio-download-btn");
    if (dlBtn) {
      dlBtn.addEventListener("click", () => {
        if (!st.rendered || !st.rendered.wavBytes) return;
        const fn = getFilenameInfo().filename;
        const blob = new Blob([st.rendered.wavBytes], { type: "audio/wav" });
        const url = URL.createObjectURL(blob);
        const a = document.createElement("a");
        a.href = url;
        a.download = fn;
        document.body.appendChild(a);
        a.click();
        a.remove();
        setTimeout(() => URL.revokeObjectURL(url), 4000);
        toast(tr("downloaded")(fn), "ok");
      });
    }

    const usbBtn = $("audio-usb-upload-btn");
    if (usbBtn) {
      usbBtn.addEventListener("click", async () => {
        if (!st.rendered || !st.rendered.wavBytes || !window.Z502CameraUsb || !window.Z502CameraUsb.uploadNamedFile) return;
        const fn = getFilenameInfo().filename;
        usbBtn.disabled = true;
        try {
          const res = await window.Z502CameraUsb.uploadNamedFile("SND", fn, st.rendered.wavBytes.slice(), { silent: true });
          if (res && res.crc32) toast(tr("usbUploaded")(fn, res.crc32), "ok");
        } finally {
          renderUsbButton();
        }
      });
    }

    window.addEventListener("z502:usb-state", () => renderUsbButton());
    wireCanvasDrag();
  }

  function setLang(lang) {
    st.lang = lang === "en" ? "en" : "zh";
    applyI18n();
  }

  window.Z502AudioStudio = {
    setLang: setLang,
    loadPreset: loadPreset,
    setTarget: setTarget,
    onShow: function () { drawWave(); }
  };

  if (window.Z502Customizer && window.Z502Customizer.getLang) {
    st.lang = window.Z502Customizer.getLang();
  }
  wire();
  applyI18n();
})();
