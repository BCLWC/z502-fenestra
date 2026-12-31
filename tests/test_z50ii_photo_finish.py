"""Slot 11 adapter, dispatch and lease tests with simulated firmware data only."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))
import toolchain
from z50ii_service_specs import load_z50ii_module_services_spec
from z50ii_photo_finish import photo_finish_defines

MS = ROOT / 'src/platform/z63_c201/module_services'
Z50 = ROOT / 'src/platform/z50ii_c103'

DEFINES = photo_finish_defines(load_z50ii_module_services_spec(ROOT))


class PhotoFinishTests(unittest.TestCase):
    def test_adapter_and_leases(self):
        self._run()

    def test_second_core_late_with_the_tables_of_a_module(self):
        self._run('-DZ502_LUT_PAIR=1')

    def _run(self, *flags):
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest('C compiler required')
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / ('photo_finish.exe' if os.name == 'nt' else 'photo_finish')
            cmd = [cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                   '-Iinclude', '-Isrc', '-I', MS, '-I', MS / 'core', '-I', MS / 'port_abi',
                   *('-D' + flag for flag in DEFINES), *flags,
                   ROOT / 'tests/z50ii_photo_finish_host.c', Z50 / 'z50ii_photo_finish.c',
                   Z50 / 'z50ii_ms_stubs.c', MS / 'core/photo_finish.c', MS / 'core/photo_fx_accel.c', 'src/memory.c',
                   '-o', exe]
            subprocess.run(cmd, cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=90)
            subprocess.run([exe], check=True, timeout=45)


if __name__ == '__main__':
    unittest.main()
