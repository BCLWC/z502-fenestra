/* Minimal zero-dependency ZIP reader & writer (STORE + DEFLATE via Web Streams).
 * Supports UTF-8 filenames, empty directory entries, and CRC-32 verification.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function (root) {
  "use strict";

  const CRC_TABLE = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let b = 0; b < 8; b++) {
      c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    CRC_TABLE[i] = c >>> 0;
  }

  function crc32(bytes) {
    let c = 0xffffffff;
    for (let i = 0; i < bytes.length; i++) {
      c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
    }
    return (c ^ 0xffffffff) >>> 0;
  }

  function encodeUtf8(str) {
    if (typeof TextEncoder !== "undefined") {
      return new TextEncoder().encode(str);
    }
    const out = [];
    for (let i = 0; i < str.length; i++) {
      let cp = str.charCodeAt(i);
      if (cp < 0x80) out.push(cp);
      else if (cp < 0x800) {
        out.push(0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
      } else if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < str.length) {
        const lo = str.charCodeAt(++i);
        cp = 0x10000 + (((cp - 0xd800) << 10) | (lo - 0xdc00));
        out.push(
          0xf0 | (cp >> 18),
          0x80 | ((cp >> 12) & 0x3f),
          0x80 | ((cp >> 6) & 0x3f),
          0x80 | (cp & 0x3f)
        );
      } else {
        out.push(0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
      }
    }
    return new Uint8Array(out);
  }

  function decodeUtf8(bytes) {
    if (typeof TextDecoder !== "undefined") {
      return new TextDecoder("utf-8").decode(bytes);
    }
    let out = "";
    for (let i = 0; i < bytes.length;) {
      const b0 = bytes[i++];
      if (b0 < 0x80) out += String.fromCharCode(b0);
      else if ((b0 & 0xe0) === 0xc0) {
        out += String.fromCharCode(((b0 & 0x1f) << 6) | (bytes[i++] & 0x3f));
      } else if ((b0 & 0xf0) === 0xe0) {
        out += String.fromCharCode(((b0 & 0x0f) << 12) | ((bytes[i++] & 0x3f) << 6) | (bytes[i++] & 0x3f));
      } else {
        const cp = (((b0 & 0x07) << 18) | ((bytes[i++] & 0x3f) << 12) |
                    ((bytes[i++] & 0x3f) << 6) | (bytes[i++] & 0x3f)) - 0x10000;
        out += String.fromCharCode(0xd800 + (cp >> 10), 0xdc00 + (cp & 0x3ff));
      }
    }
    return out;
  }

  function dosDateTime(date) {
    const d = date instanceof Date ? date : new Date();
    const year = Math.max(1980, Math.min(2107, d.getFullYear()));
    const dosTime = ((d.getHours() & 0x1f) << 11) |
                    ((d.getMinutes() & 0x3f) << 5) |
                    ((d.getSeconds() >> 1) & 0x1f);
    const dosDate = (((year - 1980) & 0x7f) << 9) |
                    (((d.getMonth() + 1) & 0x0f) << 5) |
                    (d.getDate() & 0x1f);
    return { dosTime: dosTime, dosDate: dosDate };
  }

  function fromDosDateTime(dosTime, dosDate) {
    if (!dosDate) return null;
    const year = ((dosDate >> 9) & 0x7f) + 1980;
    const month = (dosDate >> 5) & 0x0f;
    const day = dosDate & 0x1f;
    if (month < 1 || month > 12 || day < 1 || day > 31) return null;
    const hour = (dosTime >> 11) & 0x1f;
    const minute = (dosTime >> 5) & 0x3f;
    const second = (dosTime & 0x1f) * 2;
    return new Date(year, month - 1, day, hour, minute, second).getTime();
  }

  async function deflateRaw(bytes) {
    if (typeof CompressionStream === "undefined") return null;
    try {
      const cs = new CompressionStream("deflate-raw");
      const writer = cs.writable.getWriter();
      const writePromise = writer.write(bytes).then(() => writer.close());
      const chunks = [];
      const reader = cs.readable.getReader();
      let total = 0;
      while (true) {
        const res = await reader.read();
        if (res.done) break;
        chunks.push(res.value);
        total += res.value.length;
      }
      await writePromise;
      const out = new Uint8Array(total);
      let off = 0;
      for (const ch of chunks) {
        out.set(ch, off);
        off += ch.length;
      }
      return out;
    } catch (_err) {
      return null;
    }
  }

  async function inflateRaw(bytes) {
    if (typeof DecompressionStream === "undefined") {
      throw new Error("Current browser lacks DecompressionStream('deflate-raw'). Please use Chrome 80+, Edge 80+, Firefox 113+, or Safari 16.4+.");
    }
    const ds = new DecompressionStream("deflate-raw");
    const writer = ds.writable.getWriter();
    const writePromise = writer.write(bytes).then(() => writer.close());
    const chunks = [];
    const reader = ds.readable.getReader();
    let total = 0;
    while (true) {
      const res = await reader.read();
      if (res.done) break;
      chunks.push(res.value);
      total += res.value.length;
    }
    await writePromise;
    const out = new Uint8Array(total);
    let off = 0;
    for (const ch of chunks) {
      out.set(ch, off);
      off += ch.length;
    }
    return out;
  }

  /**
   * Create a standard ZIP archive (returns Uint8Array).
   * @param {Array<{path: string, data?: Uint8Array|null, isDir?: boolean, mtime?: Date}>} entries
   * @param {{compress?: boolean}} [opts]
   */
  async function createZip(entries, opts) {
    const compress = !opts || opts.compress !== false;
    const localParts = [];
    const centralParts = [];
    let offset = 0;
    const now = new Date();

    for (const entry of entries) {
      const isDir = !!entry.isDir || entry.path.endsWith("/");
      const normPath = entry.path.replace(/\\/g, "/").replace(/^\/+/, "");
      const zipPath = isDir ? (normPath.endsWith("/") ? normPath : normPath + "/") : normPath;
      const nameBytes = encodeUtf8(zipPath);
      const rawData = isDir ? new Uint8Array(0) :
        (entry.data instanceof Uint8Array ? entry.data : new Uint8Array(entry.data || 0));
      const crc = crc32(rawData);
      const { dosTime, dosDate } = dosDateTime(entry.mtime || now);

      let method = 0;
      let payload = rawData;
      if (!isDir && compress && rawData.length >= 64) {
        const deflated = await deflateRaw(rawData);
        if (deflated && deflated.length < rawData.length) {
          method = 8;
          payload = deflated;
        }
      }

      const lfh = new Uint8Array(30 + nameBytes.length);
      const ldv = new DataView(lfh.buffer);
      ldv.setUint32(0, 0x04034b50, true);
      ldv.setUint16(4, 20, true);                // version needed
      ldv.setUint16(6, 0x0800, true);            // UTF-8 flag
      ldv.setUint16(8, method, true);
      ldv.setUint16(10, dosTime, true);
      ldv.setUint16(12, dosDate, true);
      ldv.setUint32(14, crc, true);
      ldv.setUint32(18, payload.length, true);
      ldv.setUint32(22, rawData.length, true);
      ldv.setUint16(26, nameBytes.length, true);
      ldv.setUint16(28, 0, true);
      lfh.set(nameBytes, 30);

      localParts.push(lfh, payload);

      const cdh = new Uint8Array(46 + nameBytes.length);
      const cdv = new DataView(cdh.buffer);
      cdv.setUint32(0, 0x02014b50, true);
      cdv.setUint16(4, 0x0314, true);            // Unix, ZIP 2.0
      cdv.setUint16(6, 20, true);
      cdv.setUint16(8, 0x0800, true);
      cdv.setUint16(10, method, true);
      cdv.setUint16(12, dosTime, true);
      cdv.setUint16(14, dosDate, true);
      cdv.setUint32(16, crc, true);
      cdv.setUint32(20, payload.length, true);
      cdv.setUint32(24, rawData.length, true);
      cdv.setUint16(28, nameBytes.length, true);
      cdv.setUint16(30, 0, true);
      cdv.setUint16(32, 0, true);
      cdv.setUint16(34, 0, true);
      cdv.setUint16(36, 0, true);
      cdv.setUint32(38, isDir ? (0x41ed << 16) | 0x10 : (0x81a4 << 16), true);
      cdv.setUint32(42, offset, true);
      cdh.set(nameBytes, 46);
      centralParts.push(cdh);

      offset += lfh.length + payload.length;
    }

    let cdSize = 0;
    for (const c of centralParts) cdSize += c.length;

    const eocd = new Uint8Array(22);
    const edv = new DataView(eocd.buffer);
    edv.setUint32(0, 0x06054b50, true);
    edv.setUint16(4, 0, true);
    edv.setUint16(6, 0, true);
    edv.setUint16(8, entries.length, true);
    edv.setUint16(10, entries.length, true);
    edv.setUint32(12, cdSize, true);
    edv.setUint32(16, offset, true);
    edv.setUint16(20, 0, true);

    const out = new Uint8Array(offset + cdSize + 22);
    let pos = 0;
    for (const p of localParts) { out.set(p, pos); pos += p.length; }
    for (const p of centralParts) { out.set(p, pos); pos += p.length; }
    out.set(eocd, pos);
    return out;
  }

  /**
   * Parse a ZIP archive and return Map<string, {path, isDir, data: Uint8Array}>.
   */
  async function parseZip(raw) {
    const data = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    if (data.length < 22) throw new Error("Not a valid ZIP archive (too short)");
    const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);

    let eocdOff = -1;
    const minOff = Math.max(0, data.length - 22 - 65535);
    for (let i = data.length - 22; i >= minOff; i--) {
      if (dv.getUint32(i, true) === 0x06054b50) {
        const commentLen = dv.getUint16(i + 20, true);
        if (i + 22 + commentLen === data.length) {
          eocdOff = i;
          break;
        }
      }
    }
    if (eocdOff < 0) throw new Error("ZIP End of Central Directory not found");

    const entryCount = dv.getUint16(eocdOff + 10, true);
    const cdSize = dv.getUint32(eocdOff + 12, true);
    const cdOff = dv.getUint32(eocdOff + 16, true);
    if (cdOff + cdSize > data.length) throw new Error("ZIP Central Directory out of bounds");

    const result = new Map();
    let ptr = cdOff;
    for (let i = 0; i < entryCount; i++) {
      if (ptr + 46 > data.length || dv.getUint32(ptr, true) !== 0x02014b50) {
        throw new Error("Corrupt ZIP Central Directory entry");
      }
      const method = dv.getUint16(ptr + 10, true);
      const dosTime = dv.getUint16(ptr + 12, true);
      const dosDate = dv.getUint16(ptr + 14, true);
      const mtime = fromDosDateTime(dosTime, dosDate);
      const expectedCrc = dv.getUint32(ptr + 16, true);
      const compSize = dv.getUint32(ptr + 20, true);
      const uncompSize = dv.getUint32(ptr + 24, true);
      const nameLen = dv.getUint16(ptr + 28, true);
      const extraLen = dv.getUint16(ptr + 30, true);
      const commentLen = dv.getUint16(ptr + 32, true);
      const localOff = dv.getUint32(ptr + 42, true);

      const path = decodeUtf8(data.subarray(ptr + 46, ptr + 46 + nameLen)).replace(/\\/g, "/");
      ptr += 46 + nameLen + extraLen + commentLen;

      if (path.endsWith("/")) {
        result.set(path, { path: path, isDir: true, data: new Uint8Array(0) });
        continue;
      }

      if (localOff + 30 > data.length || dv.getUint32(localOff, true) !== 0x04034b50) {
        throw new Error("Corrupt ZIP Local File Header for " + path);
      }
      const lNameLen = dv.getUint16(localOff + 26, true);
      const lExtraLen = dv.getUint16(localOff + 28, true);
      const dataStart = localOff + 30 + lNameLen + lExtraLen;
      if (dataStart + compSize > data.length) {
        throw new Error("ZIP entry payload out of bounds: " + path);
      }
      const compSlice = data.subarray(dataStart, dataStart + compSize);
      let fileBytes;
      if (method === 0) {
        fileBytes = compSlice.slice();
      } else if (method === 8) {
        fileBytes = await inflateRaw(compSlice);
      } else {
        throw new Error("Unsupported ZIP compression method " + method + " for " + path);
      }
      if (fileBytes.length !== uncompSize) {
        throw new Error("ZIP size mismatch for " + path);
      }
      if (crc32(fileBytes) !== expectedCrc) {
        throw new Error("ZIP CRC-32 mismatch for " + path);
      }
      result.set(path, { path: path, isDir: false, data: fileBytes, mtime: mtime });
    }
    return result;
  }

  const api = {
    crc32: crc32,
    encodeUtf8: encodeUtf8,
    decodeUtf8: decodeUtf8,
    createZip: createZip,
    parseZip: parseZip
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.FxZip = api;
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
