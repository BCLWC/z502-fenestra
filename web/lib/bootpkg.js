/* Pure-JS FXBPKG01 (BOOTPKG.BIN) encoder, decoder, and SHA-256 helper.
 * Byte-for-byte compatible with tools/make-boot-package.py and src/platform/common/port_bootpkg.c.
 * Works in browsers (HTTPS or file://), Node.js, and JavaScriptCore with zero dependencies.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function (root) {
  "use strict";

  const HEADER_BYTES = 128;
  const ENTRY_BYTES = 128;
  const NAME_BYTES = 32;
  const MAX_ENTRIES = 64;
  const MAX_BYTES = 4 * 1024 * 1024;
  const DEFAULT_FIRST = ["cfgmenu", "dbgbrdg"];
  const MAGIC = [0x46, 0x58, 0x42, 0x50, 0x4b, 0x47, 0x30, 0x31]; // "FXBPKG01"
  const FNP1_MAGIC = [0x46, 0x4e, 0x50, 0x31]; // "FNP1"

  // ---- Pure-JS SHA-256 (FIPS 180-4) ----
  const SHA256_K = new Uint32Array([
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
  ]);

  function sha256(input) {
    const data = input instanceof Uint8Array ? input : new Uint8Array(input);
    const len = data.length;
    const bitLenHi = Math.floor(len / 0x20000000);
    const bitLenLo = (len << 3) >>> 0;
    const paddedLen = ((len + 9 + 63) & ~63);
    const buf = new Uint8Array(paddedLen);
    buf.set(data, 0);
    buf[len] = 0x80;
    const dv = new DataView(buf.buffer);
    dv.setUint32(paddedLen - 8, bitLenHi, false);
    dv.setUint32(paddedLen - 4, bitLenLo, false);

    let h0 = 0x6a09e667, h1 = 0xbb67ae85, h2 = 0x3c6ef372, h3 = 0xa54ff53a;
    let h4 = 0x510e527f, h5 = 0x9b05688c, h6 = 0x1f83d9ab, h7 = 0x5be0cd19;
    const w = new Uint32Array(64);

    for (let off = 0; off < paddedLen; off += 64) {
      for (let i = 0; i < 16; i++) {
        w[i] = dv.getUint32(off + i * 4, false);
      }
      for (let i = 16; i < 64; i++) {
        const s0 = ((w[i - 15] >>> 7) | (w[i - 15] << 25)) ^
                   ((w[i - 15] >>> 18) | (w[i - 15] << 14)) ^
                   (w[i - 15] >>> 3);
        const s1 = ((w[i - 2] >>> 17) | (w[i - 2] << 15)) ^
                   ((w[i - 2] >>> 19) | (w[i - 2] << 13)) ^
                   (w[i - 2] >>> 10);
        w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
      }
      let a = h0, b = h1, c = h2, d = h3, e = h4, f = h5, g = h6, h = h7;
      for (let i = 0; i < 64; i++) {
        const S1 = ((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7));
        const ch = (e & f) ^ (~e & g);
        const temp1 = (h + S1 + ch + SHA256_K[i] + w[i]) >>> 0;
        const S0 = ((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10));
        const maj = (a & b) ^ (a & c) ^ (b & c);
        const temp2 = (S0 + maj) >>> 0;
        h = g; g = f; f = e; e = (d + temp1) >>> 0;
        d = c; c = b; b = a; a = (temp1 + temp2) >>> 0;
      }
      h0 = (h0 + a) >>> 0; h1 = (h1 + b) >>> 0; h2 = (h2 + c) >>> 0; h3 = (h3 + d) >>> 0;
      h4 = (h4 + e) >>> 0; h5 = (h5 + f) >>> 0; h6 = (h6 + g) >>> 0; h7 = (h7 + h) >>> 0;
    }

    const out = new Uint8Array(32);
    const odv = new DataView(out.buffer);
    odv.setUint32(0, h0, false); odv.setUint32(4, h1, false);
    odv.setUint32(8, h2, false); odv.setUint32(12, h3, false);
    odv.setUint32(16, h4, false); odv.setUint32(20, h5, false);
    odv.setUint32(24, h6, false); odv.setUint32(28, h7, false);
    return out;
  }

  function toHex(bytes) {
    let s = "";
    for (let i = 0; i < bytes.length; i++) {
      s += bytes[i].toString(16).padStart(2, "0");
    }
    return s;
  }

  function fromHex(hex) {
    const clean = String(hex || "").trim().toLowerCase();
    if (!/^[0-9a-f]+$/.test(clean) || (clean.length & 1) !== 0) {
      throw new Error("Invalid hex string");
    }
    const out = new Uint8Array(clean.length / 2);
    for (let i = 0; i < out.length; i++) {
      out[i] = parseInt(clean.slice(i * 2, i * 2 + 2), 16);
    }
    return out;
  }

  function bytesEqual(a, b) {
    if (!a || !b || a.length !== b.length) return false;
    for (let i = 0; i < a.length; i++) {
      if (a[i] !== b[i]) return false;
    }
    return true;
  }

  function isValidStem(name) {
    if (typeof name !== "string" || !name.length || name.length >= NAME_BYTES) return false;
    for (let i = 0; i < name.length; i++) {
      const c = name.charCodeAt(i);
      const ok = (c >= 0x61 && c <= 0x7a) || (c >= 0x30 && c <= 0x39) ||
                 c === 0x5f || c === 0x2d || c === 0x2e;
      if (!ok) return false;
    }
    return true;
  }

  function portIdentity(portBytes) {
    const data = portBytes instanceof Uint8Array ? portBytes : new Uint8Array(portBytes);
    if (data.length < 48) throw new Error("Port image too small (< 48 bytes)");
    for (let i = 0; i < 4; i++) {
      if (data[i] !== FNP1_MAGIC[i]) {
        throw new Error("Not a valid FNP1 card port binary");
      }
    }
    return data.slice(16, 48);
  }

  function moduleIdentity(wlmBytes) {
    const data = wlmBytes instanceof Uint8Array ? wlmBytes : new Uint8Array(wlmBytes);
    if (data.length < 56) throw new Error("Module smaller than header (< 56 bytes)");
    return data.slice(24, 56);
  }

  function orderNames(names, firstList) {
    const first = Array.isArray(firstList) ? firstList : DEFAULT_FIRST;
    const set = new Set(names);
    const lead = [];
    for (const raw of first) {
      const n = String(raw || "").trim().toLowerCase();
      if (n && set.has(n) && !lead.includes(n)) lead.push(n);
    }
    const rest = Array.from(set)
      .filter((n) => !lead.includes(n))
      .sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
    return lead.concat(rest);
  }

  /**
   * Build an FXBPKG01 BOOTPKG.BIN binary.
   * @param {Array<{stem: string, data: Uint8Array}>} modules
   * @param {{identity?: Uint8Array|string, first?: string[], order?: boolean}} [opts]
   * @returns {{bytes: Uint8Array, identity: Uint8Array, identityHex: string, sha256Hex: string, count: number}}
   */
  function buildBootPkg(modules, opts) {
    const options = opts || {};
    if (!Array.isArray(modules) || modules.length === 0) {
      throw new Error("No modules selected for BOOTPKG.BIN");
    }
    if (modules.length > MAX_ENTRIES) {
      throw new Error("Too many modules (max " + MAX_ENTRIES + ")");
    }

    const byStem = new Map();
    for (const m of modules) {
      const stem = String(m.stem || "").trim().toLowerCase().replace(/\.wlm$/i, "");
      if (!isValidStem(stem)) throw new Error("Unsupported module stem: " + stem);
      if (byStem.has(stem)) throw new Error("Duplicate module stem: " + stem);
      const data = m.data instanceof Uint8Array ? m.data : new Uint8Array(m.data);
      if (!data.length) throw new Error("Empty module: " + stem);
      byStem.set(stem, data);
    }

    const orderedStems = options.order === false
      ? Array.from(byStem.keys())
      : orderNames(Array.from(byStem.keys()), options.first);

    let identity;
    if (options.identity) {
      identity = typeof options.identity === "string"
        ? fromHex(options.identity)
        : new Uint8Array(options.identity);
      if (identity.length !== 32) throw new Error("Identity must be 32 bytes");
    } else {
      for (const stem of orderedStems) {
        const id = moduleIdentity(byStem.get(stem));
        if (!identity) identity = id;
        else if (!bytesEqual(identity, id)) {
          throw new Error("Modules target different firmware identities and no Port identity was supplied");
        }
      }
    }

    const count = orderedStems.length;
    const tableBytes = count * ENTRY_BYTES;
    let payloadBytes = 0;
    for (const stem of orderedStems) {
      const len = byStem.get(stem).length;
      payloadBytes += len + ((4 - (len & 3)) & 3);
    }
    const totalBytes = HEADER_BYTES + tableBytes + payloadBytes;
    if (totalBytes > MAX_BYTES) {
      throw new Error("BOOTPKG.BIN exceeds 4 MiB limit (" + totalBytes + " bytes)");
    }

    const out = new Uint8Array(totalBytes);
    const dv = new DataView(out.buffer);

    let dataOffset = HEADER_BYTES + tableBytes;
    for (let i = 0; i < count; i++) {
      const stem = orderedStems[i];
      const data = byStem.get(stem);
      const recOff = HEADER_BYTES + i * ENTRY_BYTES;

      for (let c = 0; c < stem.length; c++) {
        out[recOff + c] = stem.charCodeAt(c);
      }
      dv.setUint32(recOff + 32, dataOffset, true);
      dv.setUint32(recOff + 36, data.length, true);
      // flags=0, kind=0, mtime=0, reserved=0 already zeroed
      const modDigest = sha256(data);
      out.set(modDigest, recOff + 64);

      out.set(data, dataOffset);
      dataOffset += data.length + ((4 - (data.length & 3)) & 3);
    }

    const body = out.subarray(HEADER_BYTES);
    const bodyDigest = sha256(body);

    for (let i = 0; i < MAGIC.length; i++) out[i] = MAGIC[i];
    dv.setUint32(8, 1, true);               // version
    dv.setUint32(12, HEADER_BYTES, true);   // header bytes
    dv.setUint32(16, count, true);          // count
    dv.setUint32(20, ENTRY_BYTES, true);    // entry bytes
    dv.setUint32(24, tableBytes, true);     // table bytes
    dv.setUint32(28, totalBytes, true);     // total bytes
    dv.setUint32(32, 0, true);              // flags_hdr
    dv.setUint32(36, 0, true);              // reserved
    out.set(identity, 40);                  // identity [40..72)
    out.set(bodyDigest, 72);                // body sha256 [72..104)
    // [104..128) zeroed (no menu cache)

    return {
      bytes: out,
      identity: identity,
      identityHex: toHex(identity),
      sha256Hex: toHex(sha256(out)),
      count: count
    };
  }

  /**
   * Parse and verify an existing FXBPKG01 BOOTPKG.BIN binary.
   */
  function parseBootPkg(raw) {
    const data = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    if (data.length < HEADER_BYTES) throw new Error("BOOTPKG.BIN too small");
    for (let i = 0; i < MAGIC.length; i++) {
      if (data[i] !== MAGIC[i]) throw new Error("Invalid BOOTPKG.BIN magic");
    }
    const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
    const ver = dv.getUint32(8, true);
    const hbytes = dv.getUint32(12, true);
    const count = dv.getUint32(16, true);
    const ebytes = dv.getUint32(20, true);
    const tbytes = dv.getUint32(24, true);
    const total = dv.getUint32(28, true);
    if (ver !== 1 || hbytes !== HEADER_BYTES || ebytes !== ENTRY_BYTES ||
        count < 1 || count > MAX_ENTRIES || tbytes !== count * ENTRY_BYTES ||
        total < hbytes + tbytes || total > data.length) {
      throw new Error("Corrupt BOOTPKG.BIN header");
    }
    const identity = data.slice(40, 72);
    const expectedDigest = data.slice(72, 104);
    const actualDigest = sha256(data.subarray(HEADER_BYTES, total));
    if (!bytesEqual(expectedDigest, actualDigest)) {
      throw new Error("BOOTPKG.BIN body SHA-256 mismatch");
    }
    const dataStart = HEADER_BYTES + tbytes;
    const entries = [];
    for (let i = 0; i < count; i++) {
      const recOff = HEADER_BYTES + i * ENTRY_BYTES;
      let stem = "";
      for (let c = 0; c < NAME_BYTES; c++) {
        const b = data[recOff + c];
        if (b === 0) break;
        stem += String.fromCharCode(b);
      }
      if (!isValidStem(stem)) throw new Error("Invalid entry stem in BOOTPKG.BIN");
      const offset = dv.getUint32(recOff + 32, true);
      const size = dv.getUint32(recOff + 36, true);
      if (offset < dataStart || offset > total || size > total - offset) {
        throw new Error("Entry out of bounds in BOOTPKG.BIN: " + stem);
      }
      const modBytes = data.slice(offset, offset + size);
      const wantSha = data.slice(recOff + 64, recOff + 96);
      const gotSha = sha256(modBytes);
      if (!bytesEqual(wantSha, gotSha)) {
        throw new Error("Entry SHA-256 mismatch in BOOTPKG.BIN: " + stem);
      }
      entries.push({
        stem: stem,
        file: stem.toUpperCase() + ".WLM",
        data: modBytes,
        sha256Hex: toHex(gotSha)
      });
    }
    return {
      identity: identity,
      identityHex: toHex(identity),
      totalBytes: total,
      entries: entries
    };
  }

  const MODULE_MAGIC = [0x46, 0x45, 0x4e, 0x45, 0x53, 0x54, 0x52, 0x41]; // "FENESTRA"
  const DEFAULT_STACK_BYTES = 65536;

  function pageUp(bytes) {
    return (bytes + 4095) & ~4095;
  }

  /**
   * Inspect a .WLM ("FENESTRA") header and compute its Z50II EL0 session RAM
   * inside the 11 MiB General Pool (matches src/exec.c + port_module_session.c).
   * Returns null if bytes do not start with a valid FENESTRA header.
   */
  function inspectModuleMemory(raw) {
    const data = raw instanceof Uint8Array ? raw : new Uint8Array(raw || 0);
    if (data.length < 128) return null;
    for (let i = 0; i < MODULE_MAGIC.length; i++) {
      if (data[i] !== MODULE_MAGIC[i]) return null;
    }
    const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
    const version = dv.getUint32(8, true);
    const imageBytes = dv.getUint32(92, true);
    if (!imageBytes || imageBytes > 16 * 1024 * 1024) return null;

    let nativeStack = DEFAULT_STACK_BYTES;
    let userStack = DEFAULT_STACK_BYTES;
    if (version >= 3) {
      const ns = dv.getUint32(120, true);
      const us = dv.getUint32(124, true);
      if (ns >= 4096 && ns <= 8 * 1024 * 1024) nativeStack = ns;
      if (us >= 4096 && us <= 8 * 1024 * 1024) userStack = us;
    }

    // Z50II FX_PORT_SESSION_POOL (11 MiB General Pool) layout:
    // metadata (12 KiB) + 2x shrunk page tables (~10 pages each = 80 KiB)
    // + guards/api/exchange (24 KiB) + nativeStack + userStack + PTE scratch + pageUp(image)
    const imgPaged = pageUp(imageBytes);
    const tables = 10;
    let at = 12288 + tables * 4096 * 2 + 4096 + nativeStack + 4096 + 4096 + 4096 + userStack + 4096;
    at += (imgPaged >>> 12) * 16;
    const sessionBytes = pageUp(at) + imgPaged;
    return {
      version: version,
      fileBytes: data.length,
      imageBytes: imageBytes,
      nativeStackBytes: nativeStack,
      userStackBytes: userStack,
      sessionBytes: sessionBytes
    };
  }

  const api = {
    HEADER_BYTES: HEADER_BYTES,
    ENTRY_BYTES: ENTRY_BYTES,
    MAX_ENTRIES: MAX_ENTRIES,
    MAX_BYTES: MAX_BYTES,
    sha256: sha256,
    toHex: toHex,
    fromHex: fromHex,
    portIdentity: portIdentity,
    moduleIdentity: moduleIdentity,
    inspectModuleMemory: inspectModuleMemory,
    orderNames: orderNames,
    isValidStem: isValidStem,
    buildBootPkg: buildBootPkg,
    parseBootPkg: parseBootPkg
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.FxBootPkg = api;
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
