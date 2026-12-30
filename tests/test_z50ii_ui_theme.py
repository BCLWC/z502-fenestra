"""Slot 9. Service-only tests need no firmware. Adapter tests use a local, verified C 1.03 image."""
import copy
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))
import build_card_fenestra as bcf
import toolchain
from z50ii_service_specs import load_z50ii_module_services_spec
from z50ii_ui_theme import ADDRESSES, BASE, SITES
from platform_profiles import load

IMAGE = os.getenv('FENESTRA_TEST_Z50II_FW') or os.getenv('Z50II_STOCK_EG_103')
MS = ROOT / 'src/platform/z63_c201/module_services'
Z50 = ROOT / 'src/platform/z50ii_c103'


class ThemeTests(unittest.TestCase):
    def setUp(self):
        self.spec = load_z50ii_module_services_spec(ROOT)

    def test_drawing_contract(self):
        defs = dict(d.split('=', 1) for d in bcf._z50ii_ui_theme_defines(self.spec))
        self.assertEqual(len(SITES), 6)
        self.assertFalse(any(int(r['site'], 0) == 0x406aae2c for r in self.spec['routes']))
        for name, (at, word, link) in SITES.items():
            prefix = 'Z502_THEME_' + name.upper()
            self.assertEqual(int(defs[prefix + '_SITE'], 0), at)
            self.assertEqual(int(defs[prefix + '_STOCK'], 0), word)
            if link:
                self.assertEqual(at + (word & 0x3ffffff) * 4, ADDRESSES['colour_fn'])
            elif name != 'colour':
                self.assertEqual(int(defs[prefix + '_RESUME'], 0), at + 4)
        for i, r in enumerate(self.spec['routes']):
            if not r['symbol'].startswith('fx_z502_theme_'):
                continue
            for change in ('remove', 'duplicate', 'link', 'before', 'symbol', 'site'):
                bad = copy.deepcopy(self.spec)
                rows = bad['routes']
                if change == 'remove':
                    rows.pop(i)
                elif change == 'duplicate':
                    rows.append(rows[i])
                elif change == 'link':
                    rows[i]['link'] = not rows[i]['link']
                else:
                    rows[i][change] += '0'
                with self.subTest(row=i, change=change), self.assertRaises(ValueError):
                    bcf._z50ii_ui_theme_defines(bad)
        for field in ADDRESSES:
            bad = copy.deepcopy(self.spec)
            bad['ui_theme'][field] = '0x0'
            with self.subTest(field=field), self.assertRaises(ValueError):
                bcf._z50ii_ui_theme_defines(bad)

    def run_fixture(self, name, *args, adapter=False, defines=()):
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest('C compiler required')
        extra = ['-D' + flag for flag in defines]
        if adapter:
            extra.extend('-D' + flag for flag in bcf._z50ii_ui_theme_defines(self.spec))
            extra.extend((Z50 / 'theme/ui_theme_z50ii.c', Z50 / 'theme/ui_theme_repaint.c', Z50 / 'z50ii_ms_stubs.c'))
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / (name + ('.exe' if os.name == 'nt' else ''))
            cmd = [cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                   '-Iinclude', '-Isrc', '-I', MS, '-I', MS / 'core', '-I', MS / 'port_abi',
                   ROOT / f'tests/z50ii_ui_theme_{name}.c', MS / 'core/ui_theme.c',
                   MS / 'core/ui_theme_assets.c', 'src/memory.c', *extra, '-o', exe]
            subprocess.run(cmd, cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=90)
            subprocess.run([exe, *args], check=True, timeout=45)

    def test_transactions(self):
        self.run_fixture('host')

    def test_z502_transactions(self):
        self.run_fixture('host', defines=('FX_Z502_UI_THEME=1',))

    @unittest.skipUnless(IMAGE, 'set Z50II_STOCK_EG_103 to a local stock image')
    def test_stock_and_dispatch(self):
        path = Path(IMAGE).resolve()
        _, data = load('z50ii-c103', path)
        bcf._z50ii_ui_theme_defines(self.spec, data)
        changed = bytearray(data)
        for site, _, _ in SITES.values():
            changed[site - BASE] ^= 1
            with self.subTest(site=site), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                bcf._z50ii_ui_theme_defines(self.spec, changed)
            changed[site - BASE] ^= 1
        for key in ('icon_table', 'colour_table', 'gradient_table', 'font_table', 'font_sizes'):
            idx = ADDRESSES[key] - BASE
            changed[idx] ^= 1
            with self.subTest(table=key), self.assertRaisesRegex(ValueError, 'CRC mismatch'):
                bcf._z50ii_ui_theme_defines(self.spec, changed)
            changed[idx] ^= 1
        self.run_fixture('dispatch', path, adapter=True)


if __name__ == '__main__':
    unittest.main()
