"""Exercise the exported service wire headers without platform include paths."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))
import export_sdk
import toolchain


class StandalonePortTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.sdk = self.path / 'sdk'
        export_sdk.export(self.sdk)
        self.env = {k: v for k, v in os.environ.items()
                    if k not in ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH')}

    def test_inventory_and_private_boundary(self):
        inventory = json.loads((self.sdk / 'SDK-INVENTORY.json').read_text())
        files = {row['path']: row for row in inventory['files']}
        readme = (self.sdk / 'README.md').read_text()
        self.assertIn('`port_orientation.h`', readme)
        self.assertIn('`camera.video.orientation` v1', readme)
        headers = set(export_sdk.PUBLIC_PORT_HEADERS)
        self.assertTrue({'port_grid.h', 'port_language.h', 'port_menu.h',
                         'port_orientation.h', 'port_power_status.h', 'port_module_memory.h'} <= headers)
        self.assertEqual({f.name for f in (self.sdk / 'include').iterdir()},
                         headers | {Path(h).name for h in export_sdk.PUBLIC_SDK_HEADERS})
        for name in headers:
            dest = 'include/' + name
            data = (self.sdk / dest).read_bytes()
            self.assertEqual(data, (export_sdk.PORT_ABI_DIR / name).read_bytes())
            self.assertEqual(files[dest]['sha256'], hashlib.sha256(data).hexdigest())
            self.assertEqual(files[dest]['bytes'], len(data))
        self.assertFalse((self.sdk / 'src/platform').exists())
        self.assertFalse(any('addrs.h' in f or 'z63_ext_abi.h' in f for f in files))

    @unittest.skipUnless(toolchain.resolve_cross_tool('clang'), 'LLVM clang required')
    def test_c_and_cpp_service_headers(self):
        clang = toolchain.resolve_cross_tool('clang')
        includes = ''.join(f'#include "{name}"\n' for name in export_sdk.PUBLIC_PORT_HEADERS)
        for lang, standard in (('c', 'c11'), ('c++', 'c++17')):
            with self.subTest(lang=lang):
                subprocess.run([clang, '--target=aarch64-none-elf', '-ffreestanding',
                                '-Wall', '-Wextra', '-Werror', '-fsyntax-only', '-x', lang,
                                '-std=' + standard, '-I', str(self.sdk / 'include'), '-'],
                               input=includes, text=True, cwd=self.path, env=self.env, check=True)

    @unittest.skipUnless(toolchain.resolve_cross_tool('clang') and toolchain.resolve_cross_tool('ld.lld'), 'LLVM required')
    def test_external_grid_build(self):
        source = self.path / 'module.c'
        shutil.copyfile(ROOT / 'tests/z50ii_grid_smoke.c', source)
        subprocess.run([sys.executable, '-B', str(self.sdk / 'build_module.py'),
                        str(source), '--id', 'gridtest', '--portable', '--output-dir', 'out'],
                       cwd=self.path, env=self.env, stdout=subprocess.PIPE, check=True, timeout=60)
        report = json.loads((self.path / 'out/module.json').read_text())
        self.assertIn('include/port_grid.h', report['sources'])
        self.assertEqual(report['preflight_targets']['z50ii-c103']['entry_abi'], 1)
