"""Verification tests for the Z50II Fenestra Web Customizer (BOOTPKG parity, ZIP, catalog, exporter)."""
from __future__ import annotations

import base64
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEB_DIR = ROOT / "web"
MAKE_BP_PATH = ROOT / "tools" / "make-boot-package.py"
EXPORTER_PATH = ROOT / "tools" / "export_web_release.py"


def _load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)
    return mod


def _find_js_runtime() -> tuple[str, list[str]] | None:
    node = shutil.which("node")
    if node:
        return ("node", [node])
    jsc = Path("/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc")
    if jsc.is_file():
        return ("jsc", [str(jsc)])
    return None


def _run_js(script_body: str, payload: dict) -> dict:
    rt = _find_js_runtime()
    if not rt:
        raise unittest.SkipTest("No JS runtime (node or macOS jsc) available")
    kind, cmd = rt
    with tempfile.TemporaryDirectory(prefix="fx-web-test-") as td:
        td_path = Path(td)
        in_json = td_path / "in.json"
        in_json.write_text(json.dumps(payload), encoding="utf-8")
        runner = td_path / "run.js"
        if kind == "node":
            preamble = (
                f"const fs = require('fs');\n"
                f"const BootPkg = require({json.dumps(str(WEB_DIR / 'lib' / 'bootpkg.js'))});\n"
                f"const Zip = require({json.dumps(str(WEB_DIR / 'lib' / 'zip.js'))});\n"
                f"const WebUsb = require({json.dumps(str(WEB_DIR / 'lib' / 'webusb-fdbg.js'))});\n"
                f"const WavStudio = require({json.dumps(str(WEB_DIR / 'lib' / 'wav-studio.js'))});\n"
                f"const Catalog = require({json.dumps(str(WEB_DIR / 'plugins-catalog.js'))});\n"
                f"const INPUT = JSON.parse(fs.readFileSync({json.dumps(str(in_json))}, 'utf8'));\n"
                f"const emit = (obj) => process.stdout.write(JSON.stringify(obj));\n"
            )
        else:
            preamble = (
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'bootpkg.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'zip.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'webusb-fdbg.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'wav-studio.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'plugins-catalog.js'))});\n"
                f"const BootPkg = globalThis.FxBootPkg;\n"
                f"const Zip = globalThis.FxZip;\n"
                f"const WebUsb = globalThis.FxWebUsb;\n"
                f"const WavStudio = globalThis.FxWavStudio;\n"
                f"const Catalog = globalThis.Z502PluginCatalog;\n"
                f"const INPUT = JSON.parse(readFile({json.dumps(str(in_json))}));\n"
                f"const emit = (obj) => print(JSON.stringify(obj));\n"
            )
        runner.write_text(preamble + "\n" + script_body, encoding="utf-8")
        res = subprocess.run(cmd + [str(runner)], capture_output=True, text=True, encoding="utf-8", check=True)
        lines = [ln for ln in res.stdout.splitlines() if ln.strip()]
        return json.loads(lines[-1])


class WebCustomizerTests(unittest.TestCase):
    def test_bootpkg_byte_exact_parity_with_python_builder(self) -> None:
        make_bp = _load_module("make_boot_package", MAKE_BP_PATH)
        identity = bytes(range(32))
        port_blob = b"FNP1" + b"\x00" * 12 + identity + b"\xaa" * 64
        # Deliberately varied non-4-aligned lengths + out-of-order stems
        modules = {
            "shuttr": b"FXM1" + bytes((i * 37) & 0xFF for i in range(131)),
            "precap": b"FXM1" + bytes((i * 19 + 5) & 0xFF for i in range(85)),
            "cfgmenu": b"FXM1" + bytes((i * 7 + 1) & 0xFF for i in range(64)),
            "grid": b"FXM1" + bytes((i * 53 + 9) & 0xFF for i in range(98)),
        }
        ordered = make_bp.order(list(modules.keys()), ["cfgmenu", "dbgbrdg"])
        py_bytes, py_id = make_bp.build([(n, modules[n]) for n in ordered], identity=identity)
        self.assertEqual(py_id, identity)

        payload = {
            "port_b64": base64.b64encode(port_blob).decode("ascii"),
            "modules": [
                {"stem": k, "b64": base64.b64encode(v).decode("ascii")}
                for k, v in modules.items()
            ],
        }
        js = """
        function b64dec(s) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          const lut = new Int16Array(128).fill(-1);
          for (let i = 0; i < chars.length; i++) lut[chars.charCodeAt(i)] = i;
          const out = [];
          let buf = 0, bits = 0;
          for (let i = 0; i < s.length; i++) {
            const c = s.charCodeAt(i);
            if (c === 61) break;
            const v = c < 128 ? lut[c] : -1;
            if (v < 0) continue;
            buf = (buf << 6) | v;
            bits += 6;
            if (bits >= 8) { bits -= 8; out.push((buf >> bits) & 0xff); }
          }
          return new Uint8Array(out);
        }
        function b64enc(u8) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          let out = '';
          for (let i = 0; i < u8.length; i += 3) {
            const b0 = u8[i], b1 = i + 1 < u8.length ? u8[i + 1] : 0, b2 = i + 2 < u8.length ? u8[i + 2] : 0;
            out += chars[b0 >> 2] + chars[((b0 & 3) << 4) | (b1 >> 4)] +
                   (i + 1 < u8.length ? chars[((b1 & 15) << 2) | (b2 >> 6)] : '=') +
                   (i + 2 < u8.length ? chars[b2 & 63] : '=');
          }
          return out;
        }
        const id = BootPkg.portIdentity(b64dec(INPUT.port_b64));
        const mods = INPUT.modules.map(m => ({ stem: m.stem, data: b64dec(m.b64) }));
        const built = BootPkg.buildBootPkg(mods, { identity: id });
        const parsed = BootPkg.parseBootPkg(built.bytes);
        emit({
          bytes_b64: b64enc(built.bytes),
          identity_hex: built.identityHex,
          parsed_stems: parsed.entries.map(e => e.stem),
          parsed_sizes: parsed.entries.map(e => e.data.length)
        });
        """
        out = _run_js(js, payload)
        js_bytes = base64.b64decode(out["bytes_b64"])
        self.assertEqual(js_bytes, py_bytes, "JS BOOTPKG.BIN must match tools/make-boot-package.py byte-for-byte")
        self.assertEqual(out["identity_hex"], identity.hex())
        self.assertEqual(out["parsed_stems"], ordered)
        self.assertEqual(out["parsed_sizes"], [len(modules[s]) for s in ordered])

    def test_bootpkg_v2_static_ondemand_byte_exact_parity(self) -> None:
        make_bp = _load_module("make_boot_package", MAKE_BP_PATH)
        sys.path.insert(0, str(ROOT / "host"))
        from module_header import PORTABLE_IDENTITY
        import hashlib
        import struct
        identity = bytes(range(1, 33))
        def make_wlm(seed: int, extra: int) -> bytes:
            code = (b"\x1f\x20\x03\xd5" * 16) + bytes([(i * seed + 7) & 0xFF for i in range(extra)])
            header_bytes = 128
            seg_desc = struct.pack("<6I", 0, header_bytes + 24, len(code), len(code), 5, 16)
            body = seg_desc + code
            total = header_bytes + len(body)
            hdr = bytearray(header_bytes)
            hdr[0:8] = b"FENESTRA"
            struct.pack_into("<4I", hdr, 8, 3, header_bytes, 1, 1)
            hdr[24:56] = PORTABLE_IDENTITY
            hdr[56:88] = hashlib.sha256(body).digest()
            struct.pack_into("<5IQ", hdr, 88, total, len(code), 0, 1, 0, 0x210000)
            struct.pack_into("<3I", hdr, 116, 1, 32768, 16384)
            return bytes(hdr) + body
        modules = {
            "shuttr": make_wlm(13, 35),
            "recbeep": make_wlm(29, 17),
            "grid": make_wlm(41, 24),
        }
        ordered = make_bp.order(list(modules.keys()), ["cfgmenu", "dbgbrdg"])
        py_bytes, _ = make_bp.build(
            [(n, modules[n]) for n in ordered],
            identity=identity,
            catalog=ROOT / "tools" / "z502_static_catalog.json",
            on_demand=True,
        )
        payload = {
            "id_hex": identity.hex(),
            "modules": [{"stem": k, "b64": base64.b64encode(v).decode("ascii")} for k, v in modules.items()],
        }
        js = """
        function b64dec(s) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          const lut = new Int16Array(128).fill(-1);
          for (let i = 0; i < chars.length; i++) lut[chars.charCodeAt(i)] = i;
          const out = []; let buf = 0, bits = 0;
          for (let i = 0; i < s.length; i++) {
            const c = s.charCodeAt(i); if (c === 61) break;
            const v = c < 128 ? lut[c] : -1; if (v < 0) continue;
            buf = (buf << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; out.push((buf >> bits) & 0xff); }
          }
          return new Uint8Array(out);
        }
        function b64enc(u8) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          let out = '';
          for (let i = 0; i < u8.length; i += 3) {
            const b0 = u8[i], b1 = i + 1 < u8.length ? u8[i + 1] : 0, b2 = i + 2 < u8.length ? u8[i + 2] : 0;
            out += chars[b0 >> 2] + chars[((b0 & 3) << 4) | (b1 >> 4)] +
                   (i + 1 < u8.length ? chars[((b1 & 15) << 2) | (b2 >> 6)] : '=') +
                   (i + 2 < u8.length ? chars[b2 & 63] : '=');
          }
          return out;
        }
        const mods = INPUT.modules.map(m => ({ stem: m.stem, data: b64dec(m.b64) }));
        const built = BootPkg.buildBootPkg(mods, {
          identity: INPUT.id_hex,
          staticGates: true,
          onDemand: true,
          catalog: Catalog.STATIC_MENU_CATALOG
        });
        const parsed = BootPkg.parseBootPkg(built.bytes);
        emit({
          bytes_b64: b64enc(built.bytes),
          version: built.version,
          staticGates: parsed.staticGates,
          parsed_stems: parsed.entries.map(e => e.stem)
        });
        """
        out = _run_js(js, payload)
        js_bytes = base64.b64decode(out["bytes_b64"])
        self.assertEqual(js_bytes, py_bytes, "JS FXBPKG02 must match Python make-boot-package.py --static-gates --on-demand byte-for-byte")
        self.assertEqual(out["version"], 2)
        self.assertTrue(out["staticGates"])
        self.assertEqual(out["parsed_stems"], ordered)

    def test_zip_roundtrip_with_python_zipfile(self) -> None:
        sample_bin = bytes((i * 29 + 13) & 0xFF for i in range(4096))
        sample_txt = "Z50II 定制卡包验证\nFENESTRA/BOOTPKG.BIN\n".encode("utf-8")
        # Create a STORE zip in Python to test JS parseZip, and have JS create a zip to test Python zipfile
        with tempfile.TemporaryDirectory(prefix="fx-zip-test-") as td:
            py_zip = Path(td) / "in.zip"
            with zipfile.ZipFile(py_zip, "w", compression=zipfile.ZIP_STORED) as zf:
                zf.writestr("FENESTRA/BOOT.BIN", sample_bin)
                zf.writestr("FENESTRA/README-测试.txt", sample_txt)
                zf.writestr("FENESTRA/SND/", b"")

            js = """
            function b64dec(s) {
              const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
              const lut = new Int16Array(128).fill(-1);
              for (let i = 0; i < chars.length; i++) lut[chars.charCodeAt(i)] = i;
              const out = [];
              let buf = 0, bits = 0;
              for (let i = 0; i < s.length; i++) {
                const c = s.charCodeAt(i);
                if (c === 61) break;
                const v = c < 128 ? lut[c] : -1;
                if (v < 0) continue;
                buf = (buf << 6) | v;
                bits += 6;
                if (bits >= 8) { bits -= 8; out.push((buf >> bits) & 0xff); }
              }
              return new Uint8Array(out);
            }
            function b64enc(u8) {
              const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
              let out = '';
              for (let i = 0; i < u8.length; i += 3) {
                const b0 = u8[i], b1 = i + 1 < u8.length ? u8[i + 1] : 0, b2 = i + 2 < u8.length ? u8[i + 2] : 0;
                out += chars[b0 >> 2] + chars[((b0 & 3) << 4) | (b1 >> 4)] +
                       (i + 1 < u8.length ? chars[((b1 & 15) << 2) | (b2 >> 6)] : '=') +
                       (i + 2 < u8.length ? chars[b2 & 63] : '=');
              }
              return out;
            }
            (async () => {
              const parsed = await Zip.parseZip(b64dec(INPUT.in_zip_b64));
              const entries = [];
              for (const [p, e] of parsed.entries()) {
                entries.push({ path: p, data: e.isDir ? null : e.data, isDir: e.isDir });
              }
              const rebuilt = await Zip.createZip(entries, { compress: false });
              emit({
                keys: Array.from(parsed.keys()).sort(),
                out_zip_b64: b64enc(rebuilt)
              });
            })();
            """
            # Note: jsc drains microtasks automatically when using top-level promises
            out = _run_js(js, {"in_zip_b64": base64.b64encode(py_zip.read_bytes()).decode("ascii")})
            self.assertEqual(out["keys"], ["FENESTRA/BOOT.BIN", "FENESTRA/README-测试.txt", "FENESTRA/SND/"])

            out_zip = Path(td) / "out.zip"
            out_zip.write_bytes(base64.b64decode(out["out_zip_b64"]))
            with zipfile.ZipFile(out_zip, "r") as zf:
                self.assertIsNone(zf.testzip())
                self.assertEqual(zf.read("FENESTRA/BOOT.BIN"), sample_bin)
                self.assertEqual(zf.read("FENESTRA/README-测试.txt"), sample_txt)
                self.assertIn("FENESTRA/SND/", zf.namelist())

    def test_catalog_integrity_and_presets(self) -> None:
        js = """
        const ids = Catalog.PLUGINS.map(p => p.id);
        const catIds = Catalog.CATEGORIES.map(c => c.id);
        const presetInvalid = [];
        const presetRamKb = {};
        for (const pr of Catalog.PRESETS) {
          let sum = 0;
          for (const pid of pr.plugins) {
            if (!Catalog.BY_ID[pid]) presetInvalid.push(pr.id + ':' + pid);
            else sum += Catalog.BY_ID[pid].defaultSessionKb + Catalog.BY_ID[pid].serviceRamKb;
          }
          presetRamKb[pr.id] = sum;
        }
        emit({
          count: ids.length,
          unique: new Set(ids).size,
          bad_stems: ids.filter(id => !BootPkg.isValidStem(id)),
          bad_cats: Catalog.PLUGINS.filter(p => !catIds.includes(p.category)).map(p => p.id),
          preset_invalid: presetInvalid,
          preset_ram_kb: presetRamKb,
          recommended_kb: Catalog.MEMORY_BUDGET.recommendedKb,
          caution_kb: Catalog.MEMORY_BUDGET.cautionKb
        });
        """
        out = _run_js(js, {})
        self.assertGreaterEqual(out["count"], 12)
        self.assertEqual(out["count"], out["unique"])
        self.assertEqual(out["bad_stems"], [])
        self.assertEqual(out["bad_cats"], [])
        self.assertEqual(out["preset_invalid"], [])
        self.assertLess(out["recommended_kb"], out["caution_kb"])
        for pid, kb in out["preset_ram_kb"].items():
            self.assertLessEqual(kb, out["recommended_kb"], f"preset {pid} ({kb} KiB) should fit recommended threshold")

    def test_wlm_memory_header_inspector(self) -> None:
        # Build a synthetic FENESTRA v3 header: image_bytes=24576, native_stack=32768, user_stack=16384
        hdr = bytearray(160)
        hdr[0:8] = b"FENESTRA"
        hdr[8:12] = (3).to_bytes(4, "little")
        hdr[92:96] = (24576).to_bytes(4, "little")
        hdr[120:124] = (32768).to_bytes(4, "little")
        hdr[124:128] = (16384).to_bytes(4, "little")
        js = """
        function b64dec(s) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          const lut = new Int16Array(128).fill(-1);
          for (let i = 0; i < chars.length; i++) lut[chars.charCodeAt(i)] = i;
          const out = []; let buf = 0, bits = 0;
          for (let i = 0; i < s.length; i++) {
            const c = s.charCodeAt(i); if (c === 61) break;
            const v = c < 128 ? lut[c] : -1; if (v < 0) continue;
            buf = (buf << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; out.push((buf >> bits) & 0xff); }
          }
          return new Uint8Array(out);
        }
        const info = BootPkg.inspectModuleMemory(b64dec(INPUT.hdr_b64));
        const bad = BootPkg.inspectModuleMemory(new Uint8Array(64));
        emit({ info: info, bad: bad });
        """
        out = _run_js(js, {"hdr_b64": base64.b64encode(bytes(hdr)).decode("ascii")})
        self.assertIsNone(out["bad"])
        self.assertEqual(out["info"]["imageBytes"], 24576)
        self.assertEqual(out["info"]["nativeStackBytes"], 32768)
        self.assertEqual(out["info"]["userStackBytes"], 16384)
        # 12K meta + 80K tables + 4K + 32K nat + 4K api + 4K exch + 4K + 16K usr + 4K + 4K page-up(96B) + 24K img = 188 KiB
        self.assertEqual(out["info"]["sessionBytes"], 188 * 1024)

    def test_export_web_release_script(self) -> None:
        exporter = _load_module("export_web_release", EXPORTER_PATH)
        with tempfile.TemporaryDirectory(prefix="fx-export-web-") as td:
            td_path = Path(td)
            card_zip = td_path / "sample-card.zip"
            with zipfile.ZipFile(card_zip, "w") as zf:
                zf.writestr("FENESTRA/BOOT.BIN", b"BOOT" + b"\x01" * 60)
                zf.writestr("FENESTRA/PORTS/P_824B1C.BIN", b"FNP1" + b"\x00" * 12 + bytes(range(32)) + b"\x02" * 32)
                zf.writestr("FENESTRA/PLUGINS/SHUTTR.WLM", b"FXM1" + b"\x03" * 80)
                zf.writestr("FENESTRA/PLUGINS/PRECAP.WLM", b"FXM1" + b"\x04" * 70)
            out_site = td_path / "site"
            rc = exporter.main(["--card-zip", str(card_zip), "--version", "v1.0.0-test", "--out", str(out_site)])
            self.assertEqual(rc, 0)
            self.assertTrue((out_site / "index.html").is_file())
            manifest = json.loads((out_site / "release" / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["version"], "v1.0.0-test")
            self.assertEqual([p["id"] for p in manifest["plugins"]], ["precap", "shuttr"])
            self.assertTrue((out_site / "release" / "BOOT.BIN").is_file())
            self.assertTrue((out_site / "release" / "ports" / "P_824B1C.BIN").is_file())
            self.assertTrue((out_site / "release" / "plugins" / "SHUTTR.WLM").is_file())

    def test_export_web_release_with_loader_json(self) -> None:
        exporter = _load_module("export_web_release", EXPORTER_PATH)
        with tempfile.TemporaryDirectory(prefix="fx-export-loader-") as td:
            td_path = Path(td)
            card_zip = td_path / "sample-card.zip"
            with zipfile.ZipFile(card_zip, "w") as zf:
                zf.writestr("FENESTRA/BOOT.BIN", b"BOOT" + b"\x01" * 60)
                zf.writestr("FENESTRA/PORTS/P_824B1C.BIN", b"FNP1" + b"\x00" * 12 + bytes(range(32)) + b"\x02" * 32)
                zf.writestr("FENESTRA/PLUGINS/SHUTTR.WLM", b"FXM1" + b"\x03" * 80)
            loader_json = td_path / "loader-release.json"
            loader_json.write_text(
                json.dumps([
                    {
                        "tag_name": "v0.1.7",
                        "prerelease": True,
                        "draft": False,
                        "html_url": "https://github.com/BCLWC/z502-loader/releases/tag/v0.1.7",
                        "assets": [
                            {
                                "name": "z502-c103-loader.zplugin",
                                "size": 32074,
                                "browser_download_url": "https://github.com/BCLWC/z502-loader/releases/download/v0.1.7/z502-c103-loader.zplugin",
                            },
                            {
                                "name": "SHA256SUMS.txt",
                                "size": 91,
                                "browser_download_url": "https://github.com/BCLWC/z502-loader/releases/download/v0.1.7/SHA256SUMS.txt",
                            },
                        ],
                    }
                ]),
                encoding="utf-8",
            )
            out_site = td_path / "site"
            rc = exporter.main([
                "--card-zip", str(card_zip),
                "--version", "v1.0.0-test",
                "--loader-json", str(loader_json),
                "--out", str(out_site),
            ])
            self.assertEqual(rc, 0)
            manifest = json.loads((out_site / "release" / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(
                manifest["loader"],
                {
                    "tag": "v0.1.7",
                    "prerelease": True,
                    "html_url": "https://github.com/BCLWC/z502-loader/releases/tag/v0.1.7",
                    "zplugin_name": "z502-c103-loader.zplugin",
                    "zplugin_url": "https://github.com/BCLWC/z502-loader/releases/download/v0.1.7/z502-c103-loader.zplugin",
                    "zplugin_size": 32074,
                    "sha256_url": "https://github.com/BCLWC/z502-loader/releases/download/v0.1.7/SHA256SUMS.txt",
                },
            )

    def test_zip_parse_preserves_mtime(self) -> None:
        js = """
        (async () => {
          const targetMs = new Date(2026, 11, 28, 14, 22, 10).getTime();
          const zipBytes = await Zip.createZip([
            { path: 'FENESTRA/PLUGINS/GRID.WLM', data: new Uint8Array([1, 2, 3, 4]), mtime: new Date(targetMs) }
          ], { compress: false });
          const parsed = await Zip.parseZip(zipBytes);
          const entry = parsed.get('FENESTRA/PLUGINS/GRID.WLM');
          emit({ targetMs: targetMs, gotMs: entry ? entry.mtime : null });
        })().catch((e) => { emit({ error: String(e) }); });
        """
        out = _run_js(js, {})
        self.assertNotIn("error", out)
        self.assertIsNotNone(out["gotMs"])
        self.assertLessEqual(abs(out["gotMs"] - out["targetMs"]), 2000)

    def test_export_web_release_with_plugins_repo(self) -> None:
        exporter = _load_module("export_web_release", EXPORTER_PATH)
        with tempfile.TemporaryDirectory(prefix="fx-export-plugins-") as td:
            td_path = Path(td)
            repo = td_path / "plugins-repo"
            (repo / "plugins" / "shutter").mkdir(parents=True)
            (repo / "plugins" / "grid").mkdir(parents=True)
            (repo / "common").mkdir(parents=True)
            (repo / "release.json").write_text(
                json.dumps({
                    "plugins": [
                        {"id": "shuttr", "version": "0.4.0", "menu": "wav", "source_dir": "plugins/shutter"},
                        {"id": "grid", "version": "0.1.1", "menu": "toggle", "source_dir": "plugins/grid"},
                    ]
                }),
                encoding="utf-8",
            )
            env = {
                **os.environ,
                "GIT_AUTHOR_NAME": "Test Builder",
                "GIT_AUTHOR_EMAIL": "builder@test",
                "GIT_COMMITTER_NAME": "Test Builder",
                "GIT_COMMITTER_EMAIL": "builder@test",
            }
            subprocess.run(["git", "init", "-q", str(repo)], check=True, env=env)
            (repo / "plugins" / "grid" / "module.c").write_text("int g = 1;\n", encoding="utf-8")
            (repo / "plugins" / "shutter" / "module.c").write_text("int s = 1;\n", encoding="utf-8")
            subprocess.run(["git", "-C", str(repo), "add", "."], check=True, env=env)
            subprocess.run(
                ["git", "-C", str(repo), "commit", "-q", "-m", "initial"],
                check=True,
                env={**env, "GIT_AUTHOR_DATE": "2026-12-20T08:00:00Z", "GIT_COMMITTER_DATE": "2026-12-20T08:00:00Z"},
            )
            (repo / "common" / "wav.c").write_text("int w = 2;\n", encoding="utf-8")
            subprocess.run(["git", "-C", str(repo), "add", "common/wav.c"], check=True, env=env)
            subprocess.run(
                ["git", "-C", str(repo), "commit", "-q", "-m", "update wav"],
                check=True,
                env={**env, "GIT_AUTHOR_DATE": "2026-12-29T02:58:17Z", "GIT_COMMITTER_DATE": "2026-12-29T02:58:17Z"},
            )

            card_zip = td_path / "sample-card.zip"
            with zipfile.ZipFile(card_zip, "w") as zf:
                zf.writestr("FENESTRA/BOOT.BIN", b"BOOT" + b"\x01" * 60)
                zf.writestr("FENESTRA/PORTS/P_824B1C.BIN", b"FNP1" + b"\x00" * 12 + bytes(range(32)) + b"\x02" * 32)
                for name, dt in (
                    ("SHUTTR.WLM", (2026, 12, 29, 10, 0, 0)),
                    ("GRID.WLM", (2026, 12, 29, 10, 0, 0)),
                    ("PRECAP.WLM", (2026, 12, 25, 12, 30, 0)),
                ):
                    zi = zipfile.ZipInfo(f"FENESTRA/PLUGINS/{name}", date_time=dt)
                    zf.writestr(zi, b"FXM1" + b"\x03" * 80)

            out_site = td_path / "site"
            rc = exporter.main([
                "--card-zip", str(card_zip),
                "--version", "v1.0.0-test",
                "--plugins-repo", str(repo),
                "--out", str(out_site),
            ])
            self.assertEqual(rc, 0)
            manifest = json.loads((out_site / "release" / "manifest.json").read_text(encoding="utf-8"))
            by_id = {p["id"]: p for p in manifest["plugins"]}
            self.assertEqual(by_id["shuttr"]["version"], "0.4.0")
            self.assertEqual(by_id["shuttr"]["updated_at"], "2026-12-29T02:58:17Z")
            self.assertTrue(by_id["shuttr"].get("commit"))
            self.assertEqual(by_id["grid"]["version"], "0.1.1")
            self.assertEqual(by_id["grid"]["updated_at"], "2026-12-20T08:00:00Z")
            self.assertEqual(by_id["precap"]["updated_at"], "2026-12-25T12:30:00Z")
            self.assertIn("shuttr", manifest["plugin_meta"])
            self.assertIn("grid", manifest["plugin_meta"])

    def test_install_guide_module_and_html(self) -> None:
        html = (WEB_DIR / "index.html").read_text(encoding="utf-8")
        self.assertIn("guide.js", html)
        for elem_id in ("hero-guide-link", "guide-panel", "guide-tabs", "guide-body"):
            self.assertIn(f'id="{elem_id}"', html)

        js = """
        const res = {};
        for (const tab of Guide.TABS) {
          res[tab.id] = {
            zh: Guide.renderTabHtml(tab.id, 'zh'),
            en: Guide.renderTabHtml(tab.id, 'en')
          };
        }
        emit({ tabs: Guide.TABS.map(t => t.id), res: res, tpl: Guide.RECIPES_TEMPLATE });
        """
        rt = _find_js_runtime()
        if not rt:
            raise unittest.SkipTest("No JS runtime available")
        kind, cmd = rt
        with tempfile.TemporaryDirectory(prefix="fx-guide-test-") as td:
            runner = Path(td) / "run.js"
            if kind == "node":
                runner.write_text(
                    f"const Guide = require({json.dumps(str(WEB_DIR / 'guide.js'))});\n"
                    f"const emit = (o) => process.stdout.write(JSON.stringify(o));\n{js}",
                    encoding="utf-8",
                )
            else:
                runner.write_text(
                    f"load({json.dumps(str(WEB_DIR / 'guide.js'))});\n"
                    f"const Guide = globalThis.Z502InstallGuide;\n"
                    f"const emit = (o) => print(JSON.stringify(o));\n{js}",
                    encoding="utf-8",
                )
            proc = subprocess.run(cmd + [str(runner)], capture_output=True, text=True, encoding="utf-8", check=True)
            out = json.loads([ln for ln in proc.stdout.splitlines() if ln.strip()][-1])

        self.assertEqual(out["tabs"], ["install", "layout", "audio", "lut", "models"])
        combined_zh = "\n".join(out["res"][t]["zh"] for t in out["tabs"])
        combined_en = "\n".join(out["res"][t]["en"] for t in out["tabs"])
        for needle in (
            "FENESTRA/AI_MODELS/", "Z8M1", "PCNNP",
            "FENESTRA/SND/", "FENESTRA/RECSTART.WAV", "FENESTRA/RECSTOP.WAV",
            "FENESTRA/LUTS/", "RECIPES.TXT", ".cube", "58", "32",
            "FENESTRA/THEMES/", "BLUE.FTH", "EMBER.FTH", "JADE.FTH",
            "Install", "Flash",
        ):
            self.assertIn(needle, combined_zh, f"missing {needle} in zh guide")
            self.assertIn(needle, combined_en, f"missing {needle} in en guide")
        self.assertIn("[Classic Chrome]", out["tpl"])

    def test_loader_links_and_app_js_syntax(self) -> None:
        html = (WEB_DIR / "index.html").read_text(encoding="utf-8")
        self.assertIn("https://github.com/BCLWC/z502-loader/releases", html)
        for elem_id in (
            "hero-loader-link",
            "loader-panel",
            "loader-version-badge",
            "loader-download-btn",
            "loader-releases-btn",
            "loader-sha-btn",
            "sort-toggle-btn",
            "hero-usb-link",
            "usb-panel",
            "usb-connect-btn",
            "usb-sync-dock-btn",
            "hero-audio-link",
            "audio-panel",
            "audio-wave-canvas",
            "audio-advice-box",
            "open-audio-studio-btn",
            "flow-bar",
            "view-loader",
            "view-plugins",
            "view-audio",
            "view-assets",
            "view-usb",
            "view-guide",
        ):
            self.assertIn(f'id="{elem_id}"', html)
        css = (WEB_DIR / "style.css").read_text(encoding="utf-8")
        # Only allow comments mentioning backdrop-filter, never live CSS declarations
        active_css = "\n".join(
            ln for ln in css.splitlines() if not ln.strip().startswith("*") and not ln.strip().startswith("/*")
        )
        self.assertNotIn("backdrop-filter", active_css, "avoid backdrop-filter to prevent scroll jank")
        self.assertIn("lib/webusb-fdbg.js", html)
        self.assertIn("camera-usb.js", html)
        self.assertIn("lib/wav-studio.js", html)
        self.assertIn("audio-studio.js", html)

        app_js = (WEB_DIR / "app.js").read_text(encoding="utf-8")
        self.assertIn("https://api.github.com/repos/BCLWC/z502-loader/releases?per_page=1", app_js)
        self.assertIn("updated_at", app_js)
        js_files = (
            WEB_DIR / "app.js",
            WEB_DIR / "lib" / "zip.js",
            WEB_DIR / "lib" / "webusb-fdbg.js",
            WEB_DIR / "lib" / "wav-studio.js",
            WEB_DIR / "camera-usb.js",
            WEB_DIR / "audio-studio.js",
            WEB_DIR / "guide.js",
        )
        node = shutil.which("node")
        if node:
            for js_file in js_files:
                subprocess.run([node, "--check", str(js_file)], check=True)
        else:
            jsc = Path("/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc")
            if jsc.is_file():
                for js_file in js_files:
                    subprocess.run(
                        [str(jsc), "-e", f"new Function(readFile({json.dumps(str(js_file))}));"],
                        check=True,
                    )

    def test_webusb_protocol_parity_with_python(self) -> None:
        import struct
        import zlib
        sys.path.insert(0, str(ROOT / "host"))
        import ptp_client
        import ptp_usb
        import z502_usb_fs

        session = 0x1122334455667788
        sample = bytes((i * 41 + 17) & 0xFF for i in range(137))
        py_crc = zlib.crc32(sample) & 0xFFFFFFFF
        py_fxp2_req = ptp_client.request_frame(session, 7, 10, sample, max_payload=4096)
        py_fxp2_resp_hdr = ptp_client.HEADER.pack(b"FXP2", 2, 10, session, 7, len(sample), 0x80000000, 0)
        py_fxp2_resp_raw = py_fxp2_resp_hdr + sample
        py_fxp2_resp = (
            py_fxp2_resp_raw[:28]
            + struct.pack("<I", zlib.crc32(py_fxp2_resp_raw) & 0xFFFFFFFF)
            + py_fxp2_resp_raw[32:]
        )
        py_fdbg_req = z502_usb_fs.encode_request(z502_usb_fs.OP_FS_WRITE_BEGIN, 9, len(sample), py_crc, b"PLUGINS/GRID.WLM")
        py_fdbg_reply = z502_usb_fs.FDBG_HEADER.pack(b"FDBR", 2, z502_usb_fs.OP_FS_WRITE_BEGIN, 9, 0, 4096, 0, len(sample)) + sample

        def ptp_str(s: str) -> bytes:
            enc = (s + "\x00").encode("utf-16-le")
            return bytes([len(s) + 1]) + enc

        dev_info_bytes = (
            struct.pack("<HIH", 100, 0, 100)
            + ptp_str("")
            + struct.pack("<H", 0)
            + struct.pack("<IHH", 2, 0x1001, 0x95E0)
            + struct.pack("<I", 0) * 4
            + ptp_str("Nikon Corporation")
            + ptp_str("Z50_2")
            + ptp_str("V1.03")
            + ptp_str("REDACTED_SERIAL")
        )
        py_dev_info = ptp_usb.device_info(dev_info_bytes)

        payload = {
            "sample_b64": base64.b64encode(sample).decode("ascii"),
            "session": str(session),
            "fxp2_resp_b64": base64.b64encode(py_fxp2_resp).decode("ascii"),
            "fdbg_reply_b64": base64.b64encode(py_fdbg_reply).decode("ascii"),
            "dev_info_b64": base64.b64encode(dev_info_bytes).decode("ascii"),
        }
        js = """
        function b64dec(s) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          const lut = new Int16Array(128).fill(-1);
          for (let i = 0; i < chars.length; i++) lut[chars.charCodeAt(i)] = i;
          const out = []; let buf = 0, bits = 0;
          for (let i = 0; i < s.length; i++) {
            const c = s.charCodeAt(i); if (c === 61) break;
            const v = c < 128 ? lut[c] : -1; if (v < 0) continue;
            buf = (buf << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; out.push((buf >> bits) & 0xff); }
          }
          return new Uint8Array(out);
        }
        function b64enc(u8) {
          const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
          let out = '';
          for (let i = 0; i < u8.length; i += 3) {
            const b0 = u8[i], b1 = i + 1 < u8.length ? u8[i + 1] : 0, b2 = i + 2 < u8.length ? u8[i + 2] : 0;
            out += chars[b0 >> 2] + chars[((b0 & 3) << 4) | (b1 >> 4)] +
                   (i + 1 < u8.length ? chars[((b1 & 15) << 2) | (b2 >> 6)] : '=') +
                   (i + 2 < u8.length ? chars[b2 & 63] : '=');
          }
          return out;
        }
        const sample = b64dec(INPUT.sample_b64);
        const crc = WebUsb.crc32(sample, 0);
        const req = WebUsb.encodeFxp2Request(BigInt(INPUT.session), 7, 10, sample, 4096);
        const respBody = WebUsb.parseFxp2Response(b64dec(INPUT.fxp2_resp_b64), BigInt(INPUT.session), 7, 10, 4096);
        const pathBytes = new Uint8Array('PLUGINS/GRID.WLM'.split('').map(ch => ch.charCodeAt(0)));
        const fdbgReq = WebUsb.encodeFdbgRequest(WebUsb.OP.FS_WRITE_BEGIN, 9, sample.length, crc, pathBytes);
        const fdbgReply = WebUsb.decodeFdbgReply(b64dec(INPUT.fdbg_reply_b64), WebUsb.OP.FS_WRITE_BEGIN, 9);
        const devInfo = WebUsb.parseDeviceInfo(b64dec(INPUT.dev_info_b64));
        emit({
          crc: crc,
          fxp2_req_b64: b64enc(req),
          fxp2_resp_body_b64: b64enc(respBody),
          fdbg_req_b64: b64enc(fdbgReq),
          fdbg_reply_arg0: fdbgReply.arg0,
          fdbg_reply_body_b64: b64enc(fdbgReply.data),
          dev_info: devInfo,
          has_serial: Object.prototype.hasOwnProperty.call(devInfo, 'serial')
        });
        """
        out = _run_js(js, payload)
        self.assertEqual(out["crc"], py_crc)
        self.assertEqual(base64.b64decode(out["fxp2_req_b64"]), py_fxp2_req)
        self.assertEqual(base64.b64decode(out["fxp2_resp_body_b64"]), sample)
        self.assertEqual(base64.b64decode(out["fdbg_req_b64"]), py_fdbg_req)
        self.assertEqual(out["fdbg_reply_arg0"], 4096)
        self.assertEqual(base64.b64decode(out["fdbg_reply_body_b64"]), sample)
        self.assertEqual(out["dev_info"]["manufacturer"], py_dev_info["manufacturer"])
        self.assertEqual(out["dev_info"]["model"], py_dev_info["model"])
        self.assertEqual(out["dev_info"]["version"], py_dev_info["version"])
        self.assertEqual(out["dev_info"]["operations"], list(py_dev_info["operations"]))
        self.assertFalse(out["has_serial"], "WebUSB DeviceInfo parser must not expose camera serial number")

    def test_webusb_fdbg_client_mock_session(self) -> None:
        node = shutil.which("node")
        if not node:
            self.skipTest("node required for async WebUSB mock session test")
        script = f"""
        const assert = require('assert');
        const WebUsb = require({json.dumps(str(WEB_DIR / 'lib' / 'webusb-fdbg.js'))});

        class MockTransport {{
          constructor() {{
            this.session = 0x0102030405060708n;
            this.limit = 4096;
            this.files = new Map();
            this.writeBuf = null;
            this.writeMeta = null;
            this.readMeta = null;
            this.lastReply = null;
            this.busyOnce = true;
            this.abortCount = 0;
            this.failChunkAt = -1;
            this.hotPoll = 0;
          }}
          _packFxp2(id, op, status, body) {{
            const raw = new Uint8Array(32 + body.length);
            const dv = new DataView(raw.buffer);
            raw[0]=0x46; raw[1]=0x58; raw[2]=0x50; raw[3]=0x32;
            dv.setUint16(4, 2, true);
            dv.setUint16(6, op, true);
            dv.setUint32(8, Number(this.session & 0xffffffffn), true);
            dv.setUint32(12, Number((this.session >> 32n) & 0xffffffffn), true);
            dv.setUint32(16, id, true);
            dv.setUint32(20, body.length, true);
            dv.setUint32(24, (0x80000000 | status) >>> 0, true);
            raw.set(body, 32);
            dv.setUint32(28, WebUsb.crc32(raw, 0), true);
            return raw;
          }}
          _packFdbr(op, reqId, status, arg0, arg1, payload) {{
            const data = payload || new Uint8Array(0);
            const raw = new Uint8Array(32 + data.length);
            const dv = new DataView(raw.buffer);
            raw[0]=0x46; raw[1]=0x44; raw[2]=0x42; raw[3]=0x52;
            dv.setUint32(4, 2, true);
            dv.setUint32(8, op, true);
            dv.setUint32(12, reqId, true);
            dv.setUint32(16, status, true);
            dv.setUint32(20, arg0 >>> 0, true);
            dv.setUint32(24, arg1 >>> 0, true);
            dv.setUint32(28, data.length, true);
            raw.set(data, 32);
            return raw;
          }}
          _ascii(u8) {{ return String.fromCharCode(...u8); }}
          async write(opcode, params, payload) {{
            assert.strictEqual(opcode, WebUsb.FXP2_SUBMIT);
            const dv = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
            const id = dv.getUint32(16, true);
            const op = dv.getUint16(6, true);
            const req = payload.subarray(32);
            const rdv = new DataView(req.buffer, req.byteOffset, req.byteLength);
            const fop = rdv.getUint32(8, true);
            const rid = rdv.getUint32(12, true);
            const arg0 = rdv.getUint32(16, true);
            const arg1 = rdv.getUint32(20, true);
            const plen = rdv.getUint32(24, true);
            const body = req.subarray(32, 32 + plen);
            let fdbr;
            if (fop === WebUsb.OP.STATUS) {{
              const b = new Uint8Array(32); const bdv = new DataView(b.buffer);
              bdv.setUint32(0, 2, true); bdv.setUint32(4, 3, true); bdv.setUint32(8, 256, true); bdv.setUint32(12, 65, true);
              fdbr = this._packFdbr(fop, rid, 0, 0, 0, b);
            }} else if (fop === WebUsb.OP.POOL_STAT) {{
              const b = new Uint8Array(32); const bdv = new DataView(b.buffer);
              bdv.setUint32(0, 2048*1024, true); bdv.setUint32(4, 1024*1024, true);
              bdv.setUint32(8, 3072*1024, true); bdv.setUint32(12, 2048*1024, true);
              bdv.setUint32(16, 384*1024, true); bdv.setUint32(20, 256*1024, true);
              bdv.setUint32(24, 11264*1024, true); bdv.setUint32(28, 4096*1024, true);
              fdbr = this._packFdbr(fop, rid, 0, 0, 0, b);
            }} else if (fop === WebUsb.OP.FS_WRITE_BEGIN) {{
              this.writeMeta = {{ path: this._ascii(body), total: arg0, crc: arg1 }};
              this.writeBuf = new Uint8Array(arg0);
              fdbr = this._packFdbr(fop, rid, 0, 256, 0);
            }} else if (fop === WebUsb.OP.FS_WRITE_CHUNK) {{
              if (this.failChunkAt === arg0) {{
                fdbr = this._packFdbr(fop, rid, 5, 0, 0);
              }} else {{
                this.writeBuf.set(body, arg0);
                fdbr = this._packFdbr(fop, rid, 0, body.length, 0);
              }}
            }} else if (fop === WebUsb.OP.FS_WRITE_COMMIT) {{
              const crc = WebUsb.crc32(this.writeBuf, 0);
              this.files.set(this.writeMeta.path, this.writeBuf.slice());
              fdbr = this._packFdbr(fop, rid, 0, this.writeBuf.length, crc);
            }} else if (fop === WebUsb.OP.FS_WRITE_ABORT) {{
              this.abortCount++;
              fdbr = this._packFdbr(fop, rid, 0, 0, 0);
            }} else if (fop === WebUsb.OP.FS_LIST) {{
              const recs = new Uint8Array(64); const r = new DataView(recs.buffer);
              'GRID.WLM'.split('').forEach((c, i) => recs[i] = c.charCodeAt(0));
              r.setUint32(48, 1234, true);
              fdbr = this._packFdbr(fop, rid, 0, 1, 0, recs);
            }} else if (fop === WebUsb.OP.FS_READ_BEGIN) {{
              const f = this.files.get(this._ascii(body));
              this.readMeta = {{ data: f, crc: 0 }};
              fdbr = this._packFdbr(fop, rid, 0, 256, 0);
            }} else if (fop === WebUsb.OP.FS_READ_CHUNK) {{
              const end = Math.min(this.readMeta.data.length, arg0 + arg1);
              const piece = this.readMeta.data.subarray(arg0, end);
              this.readMeta.crc = WebUsb.crc32(piece, this.readMeta.crc);
              const eof = end >= this.readMeta.data.length ? 1 : 0;
              fdbr = this._packFdbr(fop, rid, 0, eof, this.readMeta.crc, piece);
            }} else if (fop === WebUsb.OP.FS_READ_END) {{
              fdbr = this._packFdbr(fop, rid, 0, this.readMeta.data.length, this.readMeta.crc);
            }} else if (fop === WebUsb.OP.HOT_LIST) {{
              const recs = new Uint8Array(64); const r = new DataView(recs.buffer);
              'GRID.WLM'.split('').forEach((c, i) => recs[i] = c.charCodeAt(0));
              r.setUint32(48, 2, true); r.setUint32(52, 3, true); r.setUint32(56, 3, true); r.setUint32(60, 1, true);
              fdbr = this._packFdbr(fop, rid, 0, 1, 0, recs);
            }} else if (fop === WebUsb.OP.HOT_RELOAD) {{
              this.hotPoll = 0;
              fdbr = this._packFdbr(fop, rid, 0, 0, 0);
            }} else if (fop === WebUsb.OP.HOT_STATUS) {{
              this.hotPoll++;
              const b = new Uint8Array(20); const bdv = new DataView(b.buffer);
              if (this.hotPoll < 2) {{ bdv.setUint32(0, 1, true); bdv.setUint32(4, 1, true); }}
              else {{ bdv.setUint32(0, 0, true); bdv.setUint32(4, 2, true); bdv.setUint32(8, 1, true); }}
              fdbr = this._packFdbr(fop, rid, 0, 0, 0, b);
            }}
            this.lastReply = this._packFxp2(id, op, 0, fdbr);
          }}
          async read(opcode) {{
            if (opcode === WebUsb.FXP2_HELLO) {{
              const b = new Uint8Array(64); const dv = new DataView(b.buffer);
              b[0]=0x46; b[1]=0x58; b[2]=0x50; b[3]=0x32;
              dv.setUint32(4, 2, true);
              dv.setUint32(8, Number(this.session & 0xffffffffn), true);
              dv.setUint32(12, Number((this.session >> 32n) & 0xffffffffn), true);
              dv.setUint32(16, this.limit, true);
              dv.setUint32(20, (1 << (WebUsb.PTP_OP_FDBG - 1)), true);
              dv.setUint32(24, 103, true);
              dv.setUint32(28, 1, true);
              dv.setUint32(36, 4, true);
              return b;
            }}
            if (this.busyOnce) {{
              this.busyOnce = false;
              throw new WebUsb.PtpError(WebUsb.PTP_DEVICE_BUSY);
            }}
            return this.lastReply;
          }}
        }}

        (async () => {{
          const tr = new MockTransport();
          const fxp2 = new WebUsb.Fxp2Client(tr, {{ timeoutMs: 2000 }});
          const hello = await fxp2.hello();
          assert.strictEqual(hello.firmware, 'C 1.03');
          const fdbg = new WebUsb.FdbgClient(fxp2, {{ timeoutMs: 2000 }});
          const st = await fdbg.status();
          assert.strictEqual(st.devMode, true);
          assert.strictEqual(st.cardMounted, true);
          assert.strictEqual(st.maxChunk, 256);

          const pools = await fdbg.poolStat();
          assert.strictEqual(pools.heapBorrow.usedBytes, 128 * 1024);

          const blob = new Uint8Array(700);
          for (let i = 0; i < blob.length; i++) blob[i] = (i * 37 + 3) & 0xff;
          const wr = await fdbg.writeFile('PLUGINS/TEST.WLM', blob);
          assert.strictEqual(wr.bytes, 700);
          const rd = await fdbg.readFile('PLUGINS/TEST.WLM');
          assert.strictEqual(rd.crc32, wr.crc32);
          assert.deepStrictEqual(rd.data, blob);

          const entries = await fdbg.listDir('PLUGINS');
          assert.strictEqual(entries[0].name, 'GRID.WLM');

          const hot = await fdbg.hotList();
          assert.strictEqual(hot[0].phase, 'ACTIVE');
          const hr = await fdbg.hotReload('GRID.WLM', 2000);
          assert.strictEqual(hr.result, 'UPDATED');
          assert.strictEqual(hr.updated, 1);

          await assert.rejects(() => fdbg.writeFile('BOOT.BIN', new Uint8Array(4)), /protected/i);
          await assert.rejects(() => fdbg.deleteFile('PORTS/P_824B1C.BIN'), /protected/i);

          tr.failChunkAt = 256;
          await assert.rejects(() => fdbg.writeFile('PLUGINS/BAD.WLM', blob));
          assert.strictEqual(tr.abortCount, 1);
          console.log('MOCK_OK');
        }})().catch((e) => {{ console.error(e); process.exit(1); }});
        """
        proc = subprocess.run([node, "-e", script], capture_output=True, text=True, check=True)
        self.assertIn("MOCK_OK", proc.stdout)

    def test_wav_studio_dsp_and_advice(self) -> None:
        js = """
        const presetIds = WavStudio.PRESETS.map(p => p.id);
        const presetsOk = presetIds.map(id => {
          const s = WavStudio.synthesizePreset(id);
          return {
            id: id,
            rate: s.sampleRate,
            ch: s.channels.length,
            len: s.channels[0].length,
            target: s.targetId
          };
        });

        // Leading/trailing silence auto-trim test (44.1 kHz, 0.25s silence + 0.18s tone + 0.30s silence)
        const sr44 = 44100;
        const n44 = Math.round(sr44 * 0.73);
        const sig44 = new Float32Array(n44);
        for (let i = Math.round(0.25 * sr44); i < Math.round(0.43 * sr44); i++) {
          sig44[i] = 0.3 * Math.sin(2 * Math.PI * 1000 * i / sr44);
        }
        const trim = WavStudio.autoTrimSelection(sig44, sr44, WavStudio.MAX_DURATION_SEC);
        const out44 = WavStudio.processAudioToWav([sig44], sr44, {
          startSec: trim.start,
          endSec: trim.end,
          channelsOut: 2,
          normalize: true,
          fade: true,
          gainDb: 0
        });
        const info44 = WavStudio.inspectWav(out44.wavBytes);

        // 8 kHz mono long signal (> 1.024s) -> clamped to 196608 stereo PCM bytes
        const sr8 = 8000;
        const sig8 = new Float32Array(sr8 * 2);
        for (let i = 0; i < sig8.length; i++) sig8[i] = 0.5 * Math.sin(2 * Math.PI * 660 * i / sr8);
        const outLong = WavStudio.processAudioToWav([sig8], sr8, {
          startSec: 0, endSec: 2.0, channelsOut: 2, normalize: true, fade: true, gainDb: 0
        });
        const outMono = WavStudio.processAudioToWav([sig8], sr8, {
          startSec: 0, endSec: 0.25, channelsOut: 1, normalize: true, fade: true, gainDb: 0
        });
        const infoMono = WavStudio.inspectWav(outMono.wavBytes);
        const outClip = WavStudio.processAudioToWav([sig44], sr44, {
          startSec: trim.start, endSec: trim.end, channelsOut: 2, normalize: true, fade: false, gainDb: 12
        });

        const fnFixed = WavStudio.sanitizeWavFilename('中文测试.wav', 'recstart');
        const fnStop = WavStudio.sanitizeWavFilename('foo', 'recstop');
        const fnChinese = WavStudio.sanitizeWavFilename('我的快门声 Leica M11.mp3', 'shutter');
        const fnDos = WavStudio.sanitizeWavFilename('con.wav', 'shutter');
        const fnLong = WavStudio.sanitizeWavFilename('A'.repeat(70) + '.wav', 'shutter');

        const advOkShutter = WavStudio.evaluateAdvice({
          durationSec: 0.20, leadingSilenceMs: 4, clippedSamples: 0, peakDbfs: -1.0,
          pcmBytes: 38400, channels: 2, filenameInfo: { valid: true, filename: 'M11.WAV', hadNonAscii: false, reserved: false }
        }, 'shutter', 'zh');
        const advOkRec = WavStudio.evaluateAdvice({
          durationSec: 0.25, leadingSilenceMs: 3, clippedSamples: 0, peakDbfs: -1.0,
          pcmBytes: 48000, channels: 2, filenameInfo: fnFixed
        }, 'recstart', 'en');
        const advWarnLong = WavStudio.evaluateAdvice({
          durationSec: 0.85, leadingSilenceMs: 5, clippedSamples: 0, peakDbfs: -1.0,
          pcmBytes: 163200, channels: 2, filenameInfo: { valid: true, filename: 'LONG.WAV', hadNonAscii: false, reserved: false }
        }, 'shutter', 'zh');
        const advWarnLead = WavStudio.evaluateAdvice({
          durationSec: 0.25, leadingSilenceMs: 65, clippedSamples: 0, peakDbfs: -1.0,
          pcmBytes: 48000, channels: 2, filenameInfo: { valid: true, filename: 'LAG.WAV', hadNonAscii: false, reserved: false }
        }, 'shutter', 'en');
        const advWarnClip = WavStudio.evaluateAdvice({
          durationSec: 0.20, leadingSilenceMs: 2, clippedSamples: 25, peakDbfs: 0.0,
          pcmBytes: 38400, channels: 2, filenameInfo: { valid: true, filename: 'HOT.WAV', hadNonAscii: false, reserved: false }
        }, 'shutter', 'zh');

        emit({
          presetsOk: presetsOk,
          trim: trim,
          out44: { sr: out44.sampleRate, ch: out44.channels, pcmBytes: out44.pcmBytes, dur: out44.durationSec, clipped: out44.clippedSamples, truncated: out44.truncated },
          info44: info44,
          outLong: { pcmBytes: outLong.pcmBytes, dur: outLong.durationSec, truncated: outLong.truncated },
          infoMono: infoMono,
          outMonoPcmMod8: outMono.pcmBytes % 8,
          outClipCount: outClip.clippedSamples,
          fnFixed: fnFixed, fnStop: fnStop, fnChinese: fnChinese, fnDos: fnDos, fnLong: fnLong,
          advLevels: {
            okShutter: advOkShutter.overallLevel,
            okRec: advOkRec.overallLevel,
            warnLong: advWarnLong.overallLevel,
            warnLead: advWarnLead.overallLevel,
            warnClip: advWarnClip.overallLevel
          }
        });
        """
        out = _run_js(js, {})
        self.assertEqual(len(out["presetsOk"]), 4)
        for p in out["presetsOk"]:
            self.assertEqual(p["rate"], 48000)
            self.assertEqual(p["ch"], 2)
            self.assertGreater(p["len"], 4800)

        self.assertGreater(out["trim"]["start"], 0.20)
        self.assertLess(out["trim"]["end"], 0.50)
        self.assertTrue(out["info44"]["valid"])
        self.assertEqual(out["info44"]["headerBytes"], 44)
        self.assertEqual(out["info44"]["sampleRate"], 48000)
        self.assertEqual(out["info44"]["channels"], 2)
        self.assertEqual(out["info44"]["bitsPerSample"], 16)
        self.assertEqual(out["out44"]["pcmBytes"] % 8, 0)
        self.assertFalse(out["out44"]["truncated"])

        self.assertTrue(out["outLong"]["truncated"])
        self.assertLessEqual(out["outLong"]["pcmBytes"], 196608)
        self.assertEqual(out["outLong"]["pcmBytes"] % 8, 0)

        self.assertTrue(out["infoMono"]["valid"])
        self.assertEqual(out["infoMono"]["channels"], 1)
        self.assertEqual(out["infoMono"]["sampleRate"], 48000)
        self.assertEqual(out["outMonoPcmMod8"], 0)
        self.assertGreater(out["outClipCount"], 0)

        self.assertEqual(out["fnFixed"]["filename"], "RECSTART.WAV")
        self.assertEqual(out["fnStop"]["filename"], "RECSTOP.WAV")
        self.assertEqual(out["fnChinese"]["filename"], "LEICA_M11.WAV")
        self.assertTrue(out["fnChinese"]["hadNonAscii"])
        self.assertEqual(out["fnDos"]["filename"], "SND_CON.WAV")
        self.assertTrue(out["fnDos"]["reserved"])
        self.assertLessEqual(len(out["fnLong"]["filename"]), 48)

        self.assertEqual(out["advLevels"]["okShutter"], "ok")
        self.assertEqual(out["advLevels"]["okRec"], "ok")
        self.assertEqual(out["advLevels"]["warnLong"], "warn")
        self.assertEqual(out["advLevels"]["warnLead"], "warn")
        self.assertEqual(out["advLevels"]["warnClip"], "warn")

    def test_exporter_stages_webusb_assets(self) -> None:
        exp = _load_module("export_web_release", EXPORTER_PATH)
        with tempfile.TemporaryDirectory(prefix="fx-export-usb-") as td:
            out_site = Path(td) / "site"
            rc = exp.main(["--out", str(out_site)])
            self.assertEqual(rc, 0)
            self.assertTrue((out_site / "lib" / "webusb-fdbg.js").is_file())
            self.assertTrue((out_site / "camera-usb.js").is_file())
            self.assertTrue((out_site / "lib" / "wav-studio.js").is_file())
            self.assertTrue((out_site / "audio-studio.js").is_file())


if __name__ == "__main__":
    unittest.main()
