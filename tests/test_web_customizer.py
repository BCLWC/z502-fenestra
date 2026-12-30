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
                f"const Catalog = require({json.dumps(str(WEB_DIR / 'plugins-catalog.js'))});\n"
                f"const INPUT = JSON.parse(fs.readFileSync({json.dumps(str(in_json))}, 'utf8'));\n"
                f"const emit = (obj) => process.stdout.write(JSON.stringify(obj));\n"
            )
        else:
            preamble = (
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'bootpkg.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'lib' / 'zip.js'))});\n"
                f"load({json.dumps(str(WEB_DIR / 'plugins-catalog.js'))});\n"
                f"const BootPkg = globalThis.FxBootPkg;\n"
                f"const Zip = globalThis.FxZip;\n"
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
        ):
            self.assertIn(f'id="{elem_id}"', html)

        app_js = (WEB_DIR / "app.js").read_text(encoding="utf-8")
        self.assertIn("https://api.github.com/repos/BCLWC/z502-loader/releases?per_page=1", app_js)
        self.assertIn("updated_at", app_js)
        node = shutil.which("node")
        if node:
            subprocess.run([node, "--check", str(WEB_DIR / "app.js")], check=True)
            subprocess.run([node, "--check", str(WEB_DIR / "lib" / "zip.js")], check=True)
            subprocess.run([node, "--check", str(WEB_DIR / "guide.js")], check=True)
        else:
            jsc = Path("/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc")
            if jsc.is_file():
                for js_file in (WEB_DIR / "app.js", WEB_DIR / "lib" / "zip.js", WEB_DIR / "guide.js"):
                    subprocess.run(
                        [str(jsc), "-e", f"new Function(readFile({json.dumps(str(js_file))}));"],
                        check=True,
                    )


if __name__ == "__main__":
    unittest.main()
