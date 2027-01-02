/* Z50II Fenestra WebUSB PTP + FXP2 + FDBG v2 client (zero dependencies, browser + Node/JSC).
 * Wire-compatible with host/ptp_usb.py, host/ptp_client.py, and host/z502_usb_fs.py.
 * Safety: only talks to Nikon VID 0x04B0 Still Image/PTP interface (6/1/1) using
 * GetDeviceInfo/OpenSession/CloseSession and Fenestra FXP2 (0x95e0..0x95e3).
 * Never touches NVM/firmware flash, never displays camera serial numbers, and
 * refuses to overwrite or delete BOOT.BIN over FDBG. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) {
    module.exports = api;
  }
  if (root) {
    root.FxWebUsb = api;
  }
})(typeof globalThis !== "undefined" ? globalThis : this, function () {
  "use strict";

  const NIKON_VID = 0x04b0;
  const PTP_GET_DEVICE_INFO = 0x1001;
  const PTP_OPEN_SESSION = 0x1002;
  const PTP_CLOSE_SESSION = 0x1003;
  const PTP_OK = 0x2001;
  const PTP_DEVICE_BUSY = 0x2019;
  const PTP_SESSION_ALREADY_OPEN = 0x201e;

  const FXP2_HELLO = 0x95e0;
  const FXP2_SUBMIT = 0x95e1;
  const FXP2_FETCH = 0x95e2;
  const FXP2_CONTROL = 0x95e3;
  const FXP2_HEADER_BYTES = 32;
  const FXP2_MAX_PAYLOAD_UPPER = 262144;

  const PTP_OP_FDBG = 10;
  const FDBG_VERSION = 2;
  const FDBG_HEADER_BYTES = 32;
  const FDBG_STATUS_BYTES = 32;
  const FDBG_DIR_RECORD_BYTES = 64;
  const HOT_PLUGIN_RECORD_BYTES = 64;
  const HOT_STATUS_BYTES = 20;

  const OP = Object.freeze({
    STATUS: 1,
    POOL_STAT: 2,
    CAVE_PROBE: 3,
    CAVE_STAT: 4,
    FS_LIST: 20,
    FS_READ_BEGIN: 21,
    FS_READ_CHUNK: 22,
    FS_READ_END: 23,
    FS_WRITE_BEGIN: 24,
    FS_WRITE_CHUNK: 25,
    FS_WRITE_COMMIT: 26,
    FS_WRITE_ABORT: 27,
    FS_DELETE: 28,
    HOT_RELOAD: 30,
    HOT_STATUS: 31,
    HOT_LIST: 32,
    HOT_UNLOAD: 33
  });

  const HOT_STATE_NAMES = Object.freeze({ 0: "IDLE", 1: "SCAN", 2: "STOPPING", 3: "WAIT_READY" });
  const HOT_RESULT_NAMES = Object.freeze({
    0: "NONE", 1: "RUNNING", 2: "UPDATED", 3: "NO_CHANGE",
    4: "BUSY_STATE", 5: "BUSY_MENU", 6: "FAILED", 7: "NEED_REBOOT", 8: "NOT_FOUND"
  });
  const WORKER_PHASE_NAMES = Object.freeze({
    0: "EMPTY", 1: "LOADING", 2: "ACTIVE", 3: "STOPPING",
    4: "QUIESCED", 5: "FAULT", 6: "FINISHED"
  });
  const ERR_NAMES = Object.freeze({
    0: "OK",
    1: "DENIED (enable Developer Mode on camera; protected file refused)",
    2: "ARGUMENT",
    3: "PATH (not allowed under FENESTRA/)",
    4: "STATE (card unmounted or busy transaction)",
    5: "IO",
    6: "CRC mismatch",
    7: "LIMIT (file exceeds 16 MiB)",
    8: "NOT_FOUND",
    9: "UNSUPPORTED"
  });

  // ---- CRC-32 (IEEE 802.3, matching Python zlib.crc32) ----
  const CRC_TABLE = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    CRC_TABLE[i] = c >>> 0;
  }

  function crc32(bytes, seed) {
    let c = ((seed >>> 0) ^ 0xffffffff) >>> 0;
    for (let i = 0; i < bytes.length; i++) {
      c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
    }
    return (c ^ 0xffffffff) >>> 0;
  }

  function encodeAscii(str) {
    const s = String(str || "");
    const out = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) {
      const code = s.charCodeAt(i);
      if (code > 0x7f) throw new Error("FDBG path must be ASCII");
      out[i] = code;
    }
    return out;
  }

  function decodeAsciiZ(bytes, offset, maxLen) {
    let end = offset;
    const limit = Math.min(bytes.length, offset + maxLen);
    while (end < limit && bytes[end] !== 0) end++;
    let out = "";
    for (let i = offset; i < end; i++) {
      const b = bytes[i];
      out += (b >= 32 && b < 127) ? String.fromCharCode(b) : "?";
    }
    return out;
  }

  function toHex32(n) {
    return (n >>> 0).toString(16).padStart(8, "0");
  }

  function concatU8(a, b) {
    if (!a.length) return b;
    if (!b.length) return a;
    const out = new Uint8Array(a.length + b.length);
    out.set(a, 0);
    out.set(b, a.length);
    return out;
  }

  function sleepMs(ms) {
    return new Promise((resolve) => setTimeout(resolve, ms));
  }

  // ---- Error classes ----
  class PtpError extends Error {
    constructor(code) {
      super(`PTP response 0x${(code >>> 0).toString(16).padStart(4, "0")}`);
      this.name = "PtpError";
      this.code = code >>> 0;
    }
  }

  class BackendError extends Error {
    constructor(code) {
      super(`FXP2 backend result ${code}`);
      this.name = "BackendError";
      this.code = code >>> 0;
    }
  }

  class FdbgError extends Error {
    constructor(code, op) {
      const label = ERR_NAMES[code] || `CODE_${code}`;
      super(`FDBG op=${op || 0} error=${code}: ${label}`);
      this.name = "FdbgError";
      this.code = code >>> 0;
      this.op = op >>> 0;
    }
  }

  // ---- Bounded PTP DeviceInfo parser (mirrors host/ptp_usb.py:device_info) ----
  function parseDeviceInfo(raw) {
    const u8 = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    let offset = 0;

    function take(n) {
      if (n < 0 || n > u8.length - offset) throw new Error("truncated DeviceInfo");
      const start = offset;
      offset += n;
      return start;
    }

    function readPtpString() {
      const n = u8[take(1)];
      if (!n) return "";
      const pos = take(n * 2);
      if (u8[pos + n * 2 - 2] !== 0 || u8[pos + n * 2 - 1] !== 0) {
        throw new Error("DeviceInfo string terminator");
      }
      let s = "";
      for (let i = 0; i < n - 1; i++) {
        s += String.fromCharCode(dv.getUint16(pos + i * 2, true));
      }
      return s;
    }

    take(8); // StandardVersion, VendorExtensionID, VendorExtensionVersion
    readPtpString(); // VendorExtensionDesc
    take(2); // FunctionalMode

    const arrays = [];
    for (let a = 0; a < 5; a++) {
      const n = dv.getUint32(take(4), true);
      if (n > 4096) throw new Error("oversized DeviceInfo array");
      const pos = take(n * 2);
      const arr = [];
      for (let i = 0; i < n; i++) arr.push(dv.getUint16(pos + i * 2, true));
      arrays.push(arr);
    }

    const manufacturer = readPtpString();
    const model = readPtpString();
    const version = readPtpString();
    readPtpString(); // Serial number intentionally discarded (privacy policy)
    if (offset !== u8.length) throw new Error("DeviceInfo trailing bytes");
    return { manufacturer, model, version, operations: arrays[0] };
  }

  // ---- FXP2 framing (mirrors host/ptp_client.py) ----
  function encodeFxp2Request(session, requestId, operation, data, maxPayload) {
    const limit = maxPayload || 1024;
    const payload = data ? (data instanceof Uint8Array ? data : new Uint8Array(data)) : new Uint8Array(0);
    const sid = typeof session === "bigint" ? session : BigInt(session);
    if (sid <= 0n || requestId <= 0 || requestId > 0xffffffff || operation < 0 || operation > 0xffff || payload.length > limit) {
      throw new Error("invalid FXP2 request");
    }
    const raw = new Uint8Array(FXP2_HEADER_BYTES + payload.length);
    const dv = new DataView(raw.buffer);
    raw[0] = 0x46; raw[1] = 0x58; raw[2] = 0x50; raw[3] = 0x32; // 'FXP2'
    dv.setUint16(4, 2, true);
    dv.setUint16(6, operation, true);
    dv.setUint32(8, Number(sid & 0xffffffffn), true);
    dv.setUint32(12, Number((sid >> 32n) & 0xffffffffn), true);
    dv.setUint32(16, requestId >>> 0, true);
    dv.setUint32(20, payload.length >>> 0, true);
    dv.setUint32(24, 0, true);
    dv.setUint32(28, 0, true);
    raw.set(payload, FXP2_HEADER_BYTES);
    dv.setUint32(28, crc32(raw, 0), true);
    return raw;
  }

  function parseFxp2Response(raw, session, requestId, operation, maxPayload) {
    const u8 = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    const limit = maxPayload || 1024;
    if (u8.length < FXP2_HEADER_BYTES || u8.length > limit + FXP2_HEADER_BYTES) {
      throw new Error("FXP2 response length");
    }
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    if (u8[0] !== 0x46 || u8[1] !== 0x58 || u8[2] !== 0x50 || u8[3] !== 0x32) {
      throw new Error("FXP2 response magic differs");
    }
    const ver = dv.getUint16(4, true);
    const op = dv.getUint16(6, true);
    const tokLo = BigInt(dv.getUint32(8, true));
    const tokHi = BigInt(dv.getUint32(12, true));
    const token = (tokHi << 32n) | tokLo;
    const id = dv.getUint32(16, true);
    const n = dv.getUint32(20, true);
    const status = dv.getUint32(24, true);
    const expectedCrc = dv.getUint32(28, true);
    const sid = typeof session === "bigint" ? session : BigInt(session);

    if (ver !== 2 || op !== operation || token !== sid || id !== (requestId >>> 0) || n !== u8.length - FXP2_HEADER_BYTES) {
      throw new Error("FXP2 response identity/length differs");
    }
    if (!(status & 0x80000000) || (status & 0x7fffffff) > 6) {
      throw new Error("FXP2 response status");
    }
    const check = new Uint8Array(u8);
    check[28] = 0; check[29] = 0; check[30] = 0; check[31] = 0;
    if (crc32(check, 0) !== expectedCrc) {
      throw new Error("FXP2 response CRC");
    }
    if (status !== 0x80000000) {
      throw new BackendError(status & 0x7fffffff);
    }
    return u8.subarray(FXP2_HEADER_BYTES);
  }

  // ---- FDBG v2 framing (mirrors host/z502_usb_fs.py) ----
  function encodeFdbgRequest(op, reqId, arg0, arg1, payload) {
    const data = payload ? (payload instanceof Uint8Array ? payload : new Uint8Array(payload)) : new Uint8Array(0);
    const raw = new Uint8Array(FDBG_HEADER_BYTES + data.length);
    const dv = new DataView(raw.buffer);
    raw[0] = 0x46; raw[1] = 0x44; raw[2] = 0x42; raw[3] = 0x47; // 'FDBG'
    dv.setUint32(4, FDBG_VERSION, true);
    dv.setUint32(8, op >>> 0, true);
    dv.setUint32(12, reqId >>> 0, true);
    dv.setUint32(16, (arg0 || 0) >>> 0, true);
    dv.setUint32(20, (arg1 || 0) >>> 0, true);
    dv.setUint32(24, data.length >>> 0, true);
    dv.setUint32(28, 0, true);
    raw.set(data, FDBG_HEADER_BYTES);
    return raw;
  }

  function decodeFdbgReply(raw, expectedOp, expectedId) {
    const u8 = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    if (u8.length < FDBG_HEADER_BYTES) throw new Error("truncated FDBR header");
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    if (u8[0] !== 0x46 || u8[1] !== 0x44 || u8[2] !== 0x42 || u8[3] !== 0x52) {
      throw new Error("invalid FDBR magic");
    }
    const ver = dv.getUint32(4, true);
    const op = dv.getUint32(8, true);
    const reqId = dv.getUint32(12, true);
    const status = dv.getUint32(16, true);
    const arg0 = dv.getUint32(20, true);
    const arg1 = dv.getUint32(24, true);
    const plen = dv.getUint32(28, true);
    if (ver !== FDBG_VERSION) throw new Error(`invalid FDBR version ${ver}`);
    if (op !== (expectedOp >>> 0) || reqId !== (expectedId >>> 0)) {
      throw new Error(`FDBR mismatch: got op=${op} id=${reqId}, expected op=${expectedOp} id=${expectedId}`);
    }
    if (plen !== u8.length - FDBG_HEADER_BYTES) throw new Error("FDBR payload length mismatch");
    if (status !== 0) throw new FdbgError(status, op);
    return { arg0, arg1, data: u8.subarray(FDBG_HEADER_BYTES) };
  }

  // ---- WebUSB PTP Bulk Transport ----
  class WebUsbPtpTransport {
    constructor(device, opts) {
      const o = opts || {};
      this.device = device;
      this.timeoutMs = o.timeoutMs || 15000;
      this.readChunk = o.readChunk || 16384;
      this.reclaimSession = o.reclaimSession !== false;
      this.interfaceNumber = null;
      this.epIn = null;
      this.epOut = null;
      this.inPacket = 512;
      this.outPacket = 512;
      this.opened = false;
      this.tainted = false;
      this.tid = 0;
      this.buffer = new Uint8Array(0);
      this.identity = null;
    }

    async open() {
      await this.device.open();
      if (this.device.configuration === null) {
        await this.device.selectConfiguration(1);
      }
      const cfg = this.device.configuration;
      let ptpIface = null;
      let ptpAlt = null;
      for (const iface of cfg.interfaces) {
        for (const alt of iface.alternates) {
          if (alt.alternateSetting === 0 && alt.interfaceClass === 6 && alt.interfaceSubclass === 1 && alt.interfaceProtocol === 1) {
            ptpIface = iface;
            ptpAlt = alt;
            break;
          }
        }
        if (ptpIface) break;
      }
      if (!ptpIface || !ptpAlt) {
        throw new Error("No Nikon Still Image / PTP interface (class 6/1/1) found");
      }
      const bulkIn = ptpAlt.endpoints.filter((e) => e.type === "bulk" && e.direction === "in");
      const bulkOut = ptpAlt.endpoints.filter((e) => e.type === "bulk" && e.direction === "out");
      if (bulkIn.length !== 1 || bulkOut.length !== 1) {
        throw new Error("Unexpected PTP bulk endpoint topology");
      }
      this.epIn = bulkIn[0].endpointNumber;
      this.epOut = bulkOut[0].endpointNumber;
      this.inPacket = bulkIn[0].packetSize || 512;
      this.outPacket = bulkOut[0].packetSize || 512;

      await this.device.claimInterface(ptpIface.interfaceNumber);
      this.interfaceNumber = ptpIface.interfaceNumber;

      try {
        const infoRaw = await this._exchange(PTP_GET_DEVICE_INFO, [], null, 65536, 0);
        const info = parseDeviceInfo(infoRaw);
        const mfg = info.manufacturer.trim().toLowerCase();
        if (mfg !== "nikon" && mfg !== "nikon corporation") {
          throw new Error(`Expected Nikon camera, got ${info.manufacturer || "unknown"}`);
        }
        this.identity = info;

        const sessionId = ((Math.floor(Math.random() * 0xfffffffe) + 1) >>> 0);
        try {
          await this._exchange(PTP_OPEN_SESSION, [sessionId], null, 0, 0);
        } catch (err) {
          if (!this.reclaimSession || !(err instanceof PtpError) || err.code !== PTP_SESSION_ALREADY_OPEN) {
            throw err;
          }
          await this._exchange(PTP_CLOSE_SESSION, [], null, 0, 0);
          await this._exchange(PTP_OPEN_SESSION, [sessionId], null, 0, 0);
        }
        this.opened = true;
        return info;
      } catch (err) {
        await this.close().catch(() => {});
        throw err;
      }
    }

    async _withTimeout(promise, label) {
      let timer = null;
      const timeout = new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error(`${label} timed out (${this.timeoutMs} ms)`)), this.timeoutMs);
      });
      try {
        return await Promise.race([promise, timeout]);
      } finally {
        clearTimeout(timer);
      }
    }

    async _send(kind, code, tid, payload) {
      const body = payload || new Uint8Array(0);
      const raw = new Uint8Array(12 + body.length);
      const dv = new DataView(raw.buffer);
      dv.setUint32(0, raw.length, true);
      dv.setUint16(4, kind, true);
      dv.setUint16(6, code, true);
      dv.setUint32(8, tid >>> 0, true);
      raw.set(body, 12);
      const res = await this._withTimeout(this.device.transferOut(this.epOut, raw), "USB write");
      if (res.status !== "ok" || res.bytesWritten !== raw.length) {
        throw new Error(`USB write failed (status=${res.status}, written=${res.bytesWritten}/${raw.length})`);
      }
      if (kind === 2 && raw.length % this.outPacket === 0) {
        const zlp = await this._withTimeout(this.device.transferOut(this.epOut, new Uint8Array(0)), "USB ZLP");
        if (zlp.status !== "ok") throw new Error("USB data-phase ZLP failed");
      }
    }

    async _fill(need) {
      while (this.buffer.length < need) {
        const res = await this._withTimeout(this.device.transferIn(this.epIn, this.readChunk), "USB read");
        if (res.status !== "ok") throw new Error(`USB read failed (status=${res.status})`);
        if (!res.data || res.data.byteLength === 0) continue; // skip ZLP
        const part = new Uint8Array(res.data.buffer, res.data.byteOffset, res.data.byteLength);
        this.buffer = concatU8(this.buffer, part);
      }
    }

    async _container(tid, maximum) {
      await this._fill(12);
      const dv = new DataView(this.buffer.buffer, this.buffer.byteOffset, 12);
      const length = dv.getUint32(0, true);
      const kind = dv.getUint16(4, true);
      const code = dv.getUint16(6, true);
      const transaction = dv.getUint32(8, true);
      const limit = kind === 2 ? maximum + 12 : 32;
      if (length < 12 || length > limit || (kind !== 2 && kind !== 3) || transaction !== (tid >>> 0)) {
        throw new Error(`PTP container mismatch (len=${length}, kind=${kind}, tid=${transaction}/${tid})`);
      }
      await this._fill(length);
      const payload = this.buffer.slice(12, length);
      this.buffer = this.buffer.slice(length);
      if (kind === 3 && (payload.length % 4) !== 0) {
        throw new Error("PTP response parameter alignment");
      }
      return { kind, code, payload };
    }

    async _exchange(opcode, params, payload, maximum, tid) {
      if (!this.device || this.tainted) throw new Error("USB transport closed or tainted");
      const pBytes = new Uint8Array(params.length * 4);
      const pdv = new DataView(pBytes.buffer);
      for (let i = 0; i < params.length; i++) pdv.setUint32(i * 4, params[i] >>> 0, true);
      try {
        await this._send(1, opcode, tid, pBytes);
        if (payload !== null) {
          await this._send(2, opcode, tid, payload);
        }
        let { kind, code, payload: data } = await this._container(tid, maximum);
        if (kind === 2) {
          if (payload !== null || !maximum || code !== opcode) {
            throw new Error("unexpected PTP data phase");
          }
          const resp = await this._container(tid, 0);
          if (resp.kind !== 3) throw new Error("PTP response missing");
          code = resp.code;
        } else {
          data = null;
        }
        if (this.buffer.length) throw new Error("unsolicited bulk container after response");
        if (code !== PTP_OK) throw new PtpError(code);
        if (maximum && data === null) throw new Error("PTP successful read missing data");
        return data || new Uint8Array(0);
      } catch (err) {
        if (err instanceof PtpError) throw err;
        this.tainted = true;
        throw err;
      }
    }

    async read(opcode, params, maximum) {
      if (!this.opened) throw new Error("PTP session not open");
      if (opcode !== FXP2_HELLO && opcode !== FXP2_FETCH && opcode !== FXP2_CONTROL) {
        throw new Error("disallowed PTP read opcode");
      }
      if (this.tid >= 0xfffffffe) throw new Error("PTP transaction IDs exhausted");
      this.tid = (this.tid + 1) >>> 0;
      return await this._exchange(opcode, params || [], null, maximum, this.tid);
    }

    async write(opcode, params, payload) {
      if (!this.opened) throw new Error("PTP session not open");
      if (opcode !== FXP2_SUBMIT) throw new Error("disallowed PTP write opcode");
      if (this.tid >= 0xfffffffe) throw new Error("PTP transaction IDs exhausted");
      this.tid = (this.tid + 1) >>> 0;
      await this._exchange(opcode, params || [], payload, 0, this.tid);
    }

    async close() {
      try {
        if (this.opened && !this.tainted) {
          this.tid = (this.tid + 1) >>> 0;
          await this._exchange(PTP_CLOSE_SESSION, [], null, 0, this.tid).catch(() => {});
        }
      } finally {
        this.opened = false;
        if (this.device) {
          if (this.interfaceNumber !== null) {
            await this.device.releaseInterface(this.interfaceNumber).catch(() => {});
            this.interfaceNumber = null;
          }
          await this.device.close().catch(() => {});
        }
      }
    }
  }

  // ---- Fenestra FXP2 Client ----
  class Fxp2Client {
    constructor(transport, opts) {
      const o = opts || {};
      this.transport = transport;
      this.defaultTimeoutMs = o.timeoutMs || 15000;
      this.session = 0n;
      this.lastId = 0;
      this.capabilities = 0;
      this.payloadLimit = 1024;
      this.controlAvailable = false;
      this.pending = null;
    }

    async hello() {
      if (this.pending) throw new Error("pending job must finish before handshake");
      this.session = 0n;
      this.lastId = 0;
      this.capabilities = 0;
      this.payloadLimit = 1024;
      this.controlAvailable = false;
      const raw = await this.transport.read(FXP2_HELLO, [], 64);
      if (raw.length !== 64 || raw[0] !== 0x46 || raw[1] !== 0x58 || raw[2] !== 0x50 || raw[3] !== 0x32) {
        throw new Error("Not a Fenestra FXP2 camera endpoint (is Fenestra booted on camera?)");
      }
      const dv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
      if (dv.getUint32(4, true) !== 2) throw new Error("Unsupported FXP2 version");
      const tokLo = BigInt(dv.getUint32(8, true));
      const tokHi = BigInt(dv.getUint32(12, true));
      const token = (tokHi << 32n) | tokLo;
      const limit = dv.getUint32(16, true);
      const caps = dv.getUint32(20, true);
      const firmware = dv.getUint32(24, true);
      const retained = dv.getUint32(28, true);
      const flags = dv.getUint32(36, true);
      if (token === 0n || limit < 1024 || limit > FXP2_MAX_PAYLOAD_UPPER || (limit % 64) !== 0 || !firmware || retained !== 1) {
        throw new Error("FXP2 endpoint contract differs");
      }
      this.session = token;
      this.capabilities = caps;
      this.payloadLimit = limit;
      this.controlAvailable = Boolean(flags & 4);
      return {
        protocol: 2,
        firmware: `C ${Math.floor(firmware / 100)}.${String(firmware % 100).padStart(2, "0")}`,
        firmwareCode: firmware,
        payloadLimit: limit,
        capabilities: caps,
        jobControl: this.controlAvailable
      };
    }

    async query(operation, data, timeoutMs) {
      if (!this.session || this.pending) throw new Error("FXP2 handshake required or busy");
      if (operation < 1 || operation > 32 || !((this.capabilities >>> (operation - 1)) & 1)) {
        throw new Error(`FXP2 operation ${operation} not advertised by this camera firmware`);
      }
      const id = (this.lastId + 1) >>> 0;
      const frame = encodeFxp2Request(this.session, id, operation, data, this.payloadLimit);
      this.pending = { id, operation };
      this.lastId = id;
      try {
        await this.transport.write(FXP2_SUBMIT, [], frame);
        const deadline = Date.now() + (timeoutMs || this.defaultTimeoutMs);
        const frameLimit = this.payloadLimit + FXP2_HEADER_BYTES;
        const params = [
          Number(this.session & 0xffffffffn),
          Number((this.session >> 32n) & 0xffffffffn),
          id,
          0,
          frameLimit
        ];
        let delay = 2;
        while (true) {
          try {
            const raw = await this.transport.read(FXP2_FETCH, params, frameLimit);
            const out = parseFxp2Response(raw, this.session, id, operation, this.payloadLimit);
            this.pending = null;
            return out;
          } catch (err) {
            if (err instanceof PtpError && err.code === PTP_DEVICE_BUSY) {
              if (Date.now() >= deadline) {
                throw new Error(`FXP2 job ${id} timed out waiting for camera`);
              }
              await sleepMs(delay);
              delay = Math.min(25, Math.ceil(delay * 1.5));
              continue;
            }
            if (err instanceof BackendError) this.pending = null;
            throw err;
          }
        }
      } catch (err) {
        if (err instanceof BackendError) this.pending = null;
        throw err;
      }
    }
  }

  // ---- Z50II FDBG v2 Card-FS, Pool Stat & Hot-Reload Client ----
  class FdbgClient {
    constructor(fxp2, opts) {
      const o = opts || {};
      this.fxp2 = fxp2;
      this.timeoutMs = o.timeoutMs || 15000;
      this._reqId = 0;
      this.maxChunk = Math.max(128, Math.min(12288, fxp2.payloadLimit - FDBG_HEADER_BYTES));
      this._queue = Promise.resolve();
    }

    _enqueue(fn) {
      const run = this._queue.then(fn, fn);
      this._queue = run.catch(() => {});
      return run;
    }

    async _call(op, arg0, arg1, payload) {
      this._reqId = (this._reqId + 1) >>> 0;
      const reqId = this._reqId;
      const frame = encodeFdbgRequest(op, reqId, arg0 || 0, arg1 || 0, payload);
      const raw = await this.fxp2.query(PTP_OP_FDBG, frame, this.timeoutMs);
      return decodeFdbgReply(raw, op, reqId);
    }

    status() {
      return this._enqueue(async () => {
        const { data } = await this._call(OP.STATUS, 0, 0);
        if (data.length !== FDBG_STATUS_BYTES) throw new Error("unexpected FDBG status length");
        const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
        const ver = dv.getUint32(0, true);
        const flags = dv.getUint32(4, true);
        const maxChunk = dv.getUint32(8, true);
        const driveCode = dv.getUint32(12, true);
        const opsOk = dv.getUint32(16, true);
        const opsDenied = dv.getUint32(20, true);
        const bytesRead = dv.getUint32(24, true);
        const bytesWritten = dv.getUint32(28, true);
        if (maxChunk >= 64) {
          this.maxChunk = Math.min(maxChunk, Math.max(64, this.fxp2.payloadLimit - FDBG_HEADER_BYTES));
        }
        return {
          version: ver,
          devMode: Boolean(flags & 1),
          cardMounted: Boolean(flags & 2),
          extBuffers: Boolean(flags & 4),
          readActive: Boolean(flags & 8),
          writeActive: Boolean(flags & 16),
          maxChunk,
          drive: (driveCode >= 32 && driveCode < 127) ? String.fromCharCode(driveCode) : "?",
          opsOk,
          opsDenied,
          bytesRead,
          bytesWritten
        };
      });
    }

    poolStat() {
      return this._enqueue(async () => {
        const { data } = await this._call(OP.POOL_STAT, 0, 0);
        if (data.length !== FDBG_STATUS_BYTES) throw new Error("unexpected FDBG pool_stat length");
        const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
        const p0Free = dv.getUint32(0, true);
        const p0Lrg = dv.getUint32(4, true);
        const p1Free = dv.getUint32(8, true);
        const p1Lrg = dv.getUint32(12, true);
        const hBud = dv.getUint32(16, true);
        const hLeft = dv.getUint32(20, true);
        const p0Tot = dv.getUint32(24, true);
        const p1Tot = dv.getUint32(28, true);
        return {
          pool0: { totalBytes: p0Tot, freeBytes: p0Free, largestBytes: p0Lrg },
          pool1: { totalBytes: p1Tot, freeBytes: p1Free, largestBytes: p1Lrg },
          heapBorrow: {
            budgetBytes: hBud,
            usedBytes: hBud >= hLeft ? (hBud - hLeft) : 0,
            leftBytes: hLeft
          }
        };
      });
    }

    caveStat() {
      return this._enqueue(async () => {
        const { data } = await this._call(OP.CAVE_STAT, 0, 0);
        if (data.length !== FDBG_STATUS_BYTES) throw new Error("unexpected FDBG cave_stat length");
        const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
        return {
          ready: Boolean(dv.getUint32(0, true)),
          totalBytes: dv.getUint32(4, true),
          freeBytes: dv.getUint32(8, true),
          largestBytes: dv.getUint32(12, true),
          usedBytes: dv.getUint32(16, true),
          peakUsedBytes: dv.getUint32(20, true),
          activeBlocks: dv.getUint32(24, true),
          allocTotal: dv.getUint32(28, true)
        };
      });
    }

    listDir(subdir) {
      return this._enqueue(async () => {
        const entries = [];
        let offset = 0;
        const encoded = encodeAscii(subdir || "");
        while (true) {
          const { arg0: count, arg1: hasMore, data } = await this._call(OP.FS_LIST, offset, 0, encoded);
          if (data.length !== count * FDBG_DIR_RECORD_BYTES) {
            throw new Error("unexpected FS_LIST payload size");
          }
          const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
          for (let i = 0; i < count; i++) {
            const base = i * FDBG_DIR_RECORD_BYTES;
            const name = decodeAsciiZ(data, base, 48);
            const szLo = dv.getUint32(base + 48, true);
            const szHi = dv.getUint32(base + 52, true);
            const size = szLo + szHi * 4294967296;
            const attr = dv.getUint32(base + 56, true);
            entries.push({ name, size, isDir: Boolean(attr & 0x10) });
          }
          if (!hasMore || count === 0) break;
          offset += count;
        }
        return entries;
      });
    }

    readFile(remote, onProgress) {
      return this._enqueue(async () => {
        const { arg0: maxChunk } = await this._call(OP.FS_READ_BEGIN, 0, 0, encodeAscii(remote));
        const chunkSize = Math.max(64, Math.min(maxChunk || this.maxChunk, this.maxChunk));
        const parts = [];
        let totalRead = 0;
        let running = 0;
        try {
          while (true) {
            const { arg0: eof, arg1: camCrc, data } = await this._call(OP.FS_READ_CHUNK, totalRead, chunkSize);
            if (data.length) {
              const copy = data.slice();
              parts.push(copy);
              totalRead += copy.length;
              running = crc32(copy, running);
              if (onProgress) onProgress(totalRead);
            }
            if ((camCrc >>> 0) !== (running >>> 0)) throw new FdbgError(6, OP.FS_READ_CHUNK);
            if (eof) break;
          }
        } catch (err) {
          await this._call(OP.FS_READ_END, 0, 0).catch(() => {});
          throw err;
        }
        const { arg0: finalTotal, arg1: finalCrc } = await this._call(OP.FS_READ_END, 0, 0);
        if (finalTotal !== totalRead || (finalCrc >>> 0) !== (running >>> 0)) {
          throw new FdbgError(6, OP.FS_READ_END);
        }
        const out = new Uint8Array(totalRead);
        let pos = 0;
        for (const p of parts) { out.set(p, pos); pos += p.length; }
        return { data: out, crc32: toHex32(running) };
      });
    }

    writeFile(remote, blob, onProgress) {
      return this._enqueue(async () => {
        const norm = String(remote || "").replace(/\\/g, "/").replace(/^\/+/, "");
        const segs = norm.split("/");
        if (!norm || segs.some((s) => !s || s === "." || s === "..")) {
          throw new Error(`Invalid path: ${remote}`);
        }
        if (norm.toUpperCase() === "BOOT.BIN") {
          throw new Error("BOOT.BIN is protected by FDBG and cannot be overwritten over USB");
        }
        const bytes = blob instanceof Uint8Array ? blob : new Uint8Array(blob);
        const expectedCrc = crc32(bytes, 0);
        const { arg0: maxChunk } = await this._call(OP.FS_WRITE_BEGIN, bytes.length, expectedCrc, encodeAscii(norm));
        const chunkSize = Math.max(64, Math.min(maxChunk || this.maxChunk, this.maxChunk));
        let written = 0;
        let committedCrc = 0;
        try {
          let offset = 0;
          while (offset < bytes.length) {
            const end = Math.min(bytes.length, offset + chunkSize);
            await this._call(OP.FS_WRITE_CHUNK, offset, 0, bytes.subarray(offset, end));
            offset = end;
            if (onProgress) onProgress(offset, bytes.length);
          }
          const commit = await this._call(OP.FS_WRITE_COMMIT, expectedCrc, 0);
          written = commit.arg0;
          committedCrc = commit.arg1 >>> 0;
        } catch (err) {
          await this._call(OP.FS_WRITE_ABORT, 0, 0).catch(() => {});
          throw err;
        }
        if (written !== bytes.length || committedCrc !== expectedCrc) {
          throw new FdbgError(6, OP.FS_WRITE_COMMIT);
        }
        return { remote: norm, bytes: written, crc32: toHex32(committedCrc) };
      });
    }

    deleteFile(remote) {
      return this._enqueue(async () => {
        const norm = String(remote || "").replace(/\\/g, "/").replace(/^\/+/, "");
        const segs = norm.split("/");
        if (!norm || segs.some((s) => !s || s === "." || s === "..")) {
          throw new Error(`Invalid path: ${remote}`);
        }
        const upper = norm.toUpperCase();
        if (upper === "BOOT.BIN" || upper.startsWith("PORTS/")) {
          throw new Error(`Protected file ${norm} cannot be deleted over WebUSB`);
        }
        await this._call(OP.FS_DELETE, 0, 0, encodeAscii(norm));
        return { deleted: norm };
      });
    }

    hotList() {
      return this._enqueue(async () => {
        const plugins = [];
        let offset = 0;
        while (true) {
          const { arg0: count, arg1: hasMore, data } = await this._call(OP.HOT_LIST, offset, 0);
          if (data.length !== count * HOT_PLUGIN_RECORD_BYTES) {
            throw new Error("unexpected HOT_LIST payload size");
          }
          const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
          for (let i = 0; i < count; i++) {
            const base = i * HOT_PLUGIN_RECORD_BYTES;
            const file = decodeAsciiZ(data, base, 48);
            const phaseCode = dv.getUint32(base + 48, true);
            const generation = dv.getUint32(base + 52, true);
            const flags = dv.getUint32(base + 56, true);
            const slot = dv.getUint32(base + 60, true);
            plugins.push({
              slot,
              file,
              phase: WORKER_PHASE_NAMES[phaseCode] || `PHASE_${phaseCode}`,
              phaseCode,
              generation,
              responded: Boolean(flags & 1),
              resident: Boolean(flags & 2)
            });
          }
          if (!hasMore || count === 0) break;
          offset += count;
        }
        return plugins;
      });
    }

    hotStatus() {
      return this._enqueue(async () => {
        const { data } = await this._call(OP.HOT_STATUS, 0, 0);
        if (data.length !== HOT_STATUS_BYTES) throw new Error("unexpected HOT_STATUS payload size");
        const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
        const stateCode = dv.getUint32(0, true);
        const resultCode = dv.getUint32(4, true);
        return {
          state: HOT_STATE_NAMES[stateCode] || `STATE_${stateCode}`,
          stateCode,
          result: HOT_RESULT_NAMES[resultCode] || `RESULT_${resultCode}`,
          resultCode,
          updated: dv.getUint32(8, true),
          failed: dv.getUint32(12, true),
          skipped: dv.getUint32(16, true)
        };
      });
    }

    async _waitHotIdle(timeoutMs) {
      const deadline = Date.now() + (timeoutMs || 20000);
      while (true) {
        const st = await this.hotStatus();
        if (st.stateCode === 0 && st.resultCode !== 1) return st;
        if (Date.now() >= deadline) throw new Error(`Hot-reload timed out (${st.state}/${st.result})`);
        await sleepMs(80);
      }
    }

    async hotReload(target, timeoutMs) {
      await this._enqueue(() => this._call(OP.HOT_RELOAD, 0, 0, encodeAscii(target || "")));
      return await this._waitHotIdle(timeoutMs);
    }

    async hotUnload(target, timeoutMs) {
      await this._enqueue(() => this._call(OP.HOT_UNLOAD, 0, 0, encodeAscii(target || "")));
      return await this._waitHotIdle(timeoutMs);
    }
  }

  function isWebUsbSupported() {
    return typeof navigator !== "undefined" && Boolean(navigator.usb && typeof navigator.usb.requestDevice === "function");
  }

  async function requestAndConnect(opts) {
    if (!isWebUsbSupported()) {
      throw new Error("WebUSB is not supported in this browser (use Chrome or Edge)");
    }
    const device = await navigator.usb.requestDevice({ filters: [{ vendorId: NIKON_VID }] });
    const transport = new WebUsbPtpTransport(device, opts);
    try {
      const deviceInfo = await transport.open();
      const fxp2 = new Fxp2Client(transport, opts);
      const hello = await fxp2.hello();
      const fdbg = new FdbgClient(fxp2, opts);
      const status = await fdbg.status();
      return { device, transport, fxp2, fdbg, deviceInfo, hello, status };
    } catch (err) {
      await transport.close().catch(() => {});
      throw err;
    }
  }

  return {
    NIKON_VID,
    PTP_OK,
    PTP_DEVICE_BUSY,
    PTP_SESSION_ALREADY_OPEN,
    FXP2_HELLO,
    FXP2_SUBMIT,
    FXP2_FETCH,
    FXP2_CONTROL,
    PTP_OP_FDBG,
    FDBG_VERSION,
    OP,
    ERR_NAMES,
    HOT_STATE_NAMES,
    HOT_RESULT_NAMES,
    WORKER_PHASE_NAMES,
    crc32,
    parseDeviceInfo,
    encodeFxp2Request,
    parseFxp2Response,
    encodeFdbgRequest,
    decodeFdbgReply,
    PtpError,
    BackendError,
    FdbgError,
    WebUsbPtpTransport,
    Fxp2Client,
    FdbgClient,
    isWebUsbSupported,
    requestAndConnect
  };
});
