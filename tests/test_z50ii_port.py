"""Clean-room Nikon Z50II C1.03 port contract and firmware inspector tests."""
from __future__ import annotations

import copy
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))
sys.path.insert(0, str(ROOT / 'emulation'))

import build_card_fenestra as bcf  # noqa: E402
import inspect_card_format as icf  # noqa: E402
import inspect_nor_access as ina  # noqa: E402
import inspect_nor_cpu as inc  # noqa: E402
import inspect_nor_resource as inr  # noqa: E402
import inspect_nvm_guard as ing  # noqa: E402
import native_font_sites as nfs  # noqa: E402
import native_ui_dispatch_sites as uid  # noqa: E402
from platform_profiles import BASE, PROFILES, firmware_tag, load, validate_target_descriptors  # noqa: E402
import toolchain  # noqa: E402
import z50ii_service_specs as z502_specs  # noqa: E402


def _z50ii_fw_path() -> Path | None:
    env = os.environ.get('FENESTRA_TEST_Z50II_FW') or os.environ.get('Z50II_STOCK_EG_103')
    if not env:
        return None
    p = Path(env)
    return p if p.is_file() else None


class Z50IIPortContractTests(unittest.TestCase):
    def test_font_engine_is_the_library_not_the_layout_beside_it(self) -> None:
        """`open_font` calls the function in the first word of the engine. With the layout object, which the firmware
        makes right after the library, that word is a pointer to data: the camera stopped, now and then, when a menu
        with a text of Fenestra was drawn."""
        engine = int(PROFILES['z50ii-c103']['port']['FONT_ENGINE_PTR'])
        self.assertEqual(engine, 0xa02f98230)
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        fw = fw_path.read_bytes()

        def words(va: int, n: int) -> tuple[int, ...]:
            return struct.unpack_from(f'<{n}I', fw, va - BASE)

        # 0x402f6014: return *engine; the firmware's own getter of the library
        getter = words(0x402f6014, 6)
        address = 0
        for word in getter[:4]:
            address |= ((word >> 5) & 0xffff) << (16 * ((word >> 21) & 3))
        self.assertEqual(address, engine)
        self.assertEqual(getter[4:], (0xf9400100, 0xd65f03c0))      # ldr x0, [x8]; ret

    def test_profile_metadata_and_direct_prfile2_contract(self) -> None:
        validate_target_descriptors()
        p = PROFILES['z50ii-c103']
        self.assertEqual(p['model'], 'Nikon Z50II')
        self.assertEqual(p['version'], 'C 1.03')
        self.assertEqual(firmware_tag(p['sha256']), '824B1C')
        self.assertEqual(p['ddr_range'], (0xa00000000, 0xa40000000))
        self.assertEqual(p['port']['EVT_SHUTDOWN'], 8)
        self.assertEqual(p['port']['EVT_SHUTDOWN_CANCEL'], 9)
        self.assertEqual(p['port']['SETUP_PAGE_ID'], 663)
        self.assertEqual(p['build']['record_identity'], 502103)
        expected_card = {
            'CARD_OPEN': 0x402e2c60,
            'CARD_CLOSE': 0x402e2cc0,
            'CARD_READ': 0x402e2d60,
            'CARD_WRITE': 0x402e2dcc,
            'CARD_UNLINK': 0x402e5d2c,
            'CARD_DIR_OPEN': 0x402e5f4c,
            'CARD_DIR_NEXT': 0x402e5ffc,
            'CARD_DIR_CLOSE': 0x402e604c,
        }
        for key, addr in expected_card.items():
            self.assertEqual(p['port'][key], addr, key)
        self.assertEqual(p['functions']['camera.card.seek64'], 0x402e2ea8)
        self.assertEqual(icf.SPECS['z50ii-c103']['format_mbr_site'], 0x402eaf6c)
        self.assertEqual(inc.PROFILES['z50ii-c103']['worker'], 0x40ca8e34)
        self.assertEqual(inc.PROFILES['z50ii-c103']['irq_disable'], 0x40c0a49c)
        self.assertEqual(len(inr.PROFILES['z50ii-c103']['latched']), 3)

    def test_z50ii_port_sources_clean_and_thin(self) -> None:
        z50_dir = ROOT / 'src' / 'platform' / 'z50ii_c103'
        files = sorted(p for p in z50_dir.iterdir() if p.is_file())
        self.assertEqual(len(files), 26)
        banned = ('FZ9W', 'FZ9S', 'C 5.32', 'C5.32', 'C 2.01', 'C2.01', '0x880000000')
        for p in files:
            text = p.read_text(encoding='utf-8')
            for token in banned:
                self.assertNotIn(token, text, f'{token} found in {p.name}')
        hal = (z50_dir / 'hal_profile.c').read_text(encoding='utf-8')
        self.assertIn('.nav_compact_prefix = 14u', hal)
        self.assertIn('.nav_compact_terminal_index = 54u', hal)

    def test_module_service_route_contract(self) -> None:
        spec = json.loads((ROOT / 'targets' / 'z50ii-c103-module-services.json').read_text(encoding='utf-8'))
        self.assertEqual(spec['schema'], 'fenestra.module-services-routes/v1')
        self.assertEqual(spec['target'], 'z50ii-c103')
        expected = {
            0x405af65c: 'fx_z502_lang_menu_gate',
            0x410b621c: 'fx_z502_lang_allow_gate',
            0x410b6bec: 'fx_z502_lang_init_gate',
        }
        grid = [r for r in spec['routes'] if r['symbol'].startswith('fx_z63_grid_')]
        self.assertEqual(len(grid), 19)
        self.assertEqual(len(spec['routes']), len(expected) + len(grid) + 8 + 5 + 2 + 3 + 1 + 13 + 8 + 2 + 3 + 6 + 6 + 4 + 1 + 1 + 1 + 17)
        self.assertEqual(len({r['site'] for r in spec['routes']}), 103)
        bcf._z50ii_grid_defines(spec)
        self.assertEqual(int(spec['grid']['mode_addr'], 0), 0xa03413bd8)
        for change in ('missing', 'link', 'target'):
            bad = copy.deepcopy(spec)
            grid_idx = next(i for i, r in enumerate(bad['routes']) if r['symbol'].startswith('fx_z63_grid_'))
            if change == 'missing':
                bad['routes'].pop(grid_idx)
            elif change == 'link':
                bad['routes'][grid_idx]['link'] = not bad['routes'][grid_idx]['link']
            else:
                bad['grid']['stock_property'] = bad['grid']['stock_write']
            with self.subTest(change=change), self.assertRaises(ValueError):
                bcf._z50ii_grid_defines(bad)
        gates = (ROOT / 'src/platform/z50ii_c103/z50ii_ms_gates.S').read_text(encoding='utf-8')
        for row in spec['routes']:
            if row['symbol'].startswith(('fx_z63_grid_', 'fx_z63_orientation_', 'fx_z63_highlight_',
                                         'fx_z63_layer_switch_', 'fx_z502_color_lut_', 'fx_z502_lut_grade_',
                                         'fx_z502_rec_beep_', 'fx_z502_h265_', 'fx_z502_precapture_', 'fx_z502_imenu_',
                                         'fx_z502_batt_', 'fx_z502_theme_', 'fx_z502_gyro_', 'fx_z502_photo_',
                                         'fx_z502_iso_double_', 'fx_z502_face_dpad_', 'fx_z502_spaf_')):
                continue
            site = int(row['site'], 0)
            self.assertEqual(row['symbol'], expected[site])
            self.assertIn(f"{row['symbol']}:", gates)
            self.assertFalse(row['link'])

    def test_orientation_route_contract(self) -> None:
        spec = json.loads((ROOT / 'targets/z50ii-c103-module-services.json').read_text())
        defs = dict(d.split('=', 1) for d in bcf._z50ii_orientation_defines(spec))
        expected = dict(SAMPLE_SITE=0x40ce6514, SAMPLE_STOCK=0xb9455e88, SAMPLE_RESUME=0x40ce6518,
                        COPY_SITE=0x40cf1e7c, COPY_STOCK=0x97ffd0df, STOCK_COPY=0x40ce61f8,
                        CLOSE_SITE=0x40cf10f8, CLOSE_STOCK=0x94000d69, STOCK_CLOSE=0x40cf469c,
                        POSTURE_VALID=0xa02f5fdc8, POSTURE_WORD=0xa02f5fe70)
        for key, value in expected.items():
            self.assertEqual(int(defs['Z63_ORIENT_' + key], 0), value)
        for i, row in enumerate(spec['routes']):
            if not row['symbol'].startswith('fx_z63_orientation_'):
                continue
            for change in ('missing', 'duplicate', 'link', 'word', 'symbol', 'gate'):
                bad = copy.deepcopy(spec)
                routes = bad['routes']
                if change == 'missing':
                    routes.pop(i)
                elif change == 'duplicate':
                    routes.append(row)
                elif change == 'link':
                    routes[i]['link'] = not row['link']
                elif change == 'word':
                    routes[i]['before'] = hex(int(row['before'], 0) ^ 1)
                elif change == 'symbol':
                    routes[i]['symbol'] += '_bad'
                else:
                    routes[i]['call_gate'] = True
                with self.subTest(site=row['site'], change=change), self.assertRaises(ValueError):
                    bcf._z50ii_orientation_defines(bad)
        for key in ('stock_copy', 'stock_close', 'posture_valid', 'posture_word'):
            bad = copy.deepcopy(spec)
            bad['orientation'][key] = '0x40000000'
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_orientation_defines(bad)

    def test_highlight_route_contract(self) -> None:
        spec = json.loads((ROOT / 'targets/z50ii-c103-module-services.json').read_text())
        defs = dict(item.split('=', 1) for item in bcf._z50ii_highlight_defines(spec))
        self.assertEqual(defs['Z63_HL_PROG_BASE'], 'x23')
        self.assertEqual(int(defs['Z63_HL_METER_OFFSET'], 0), 0x1bf0)
        for i, row in enumerate(spec['routes']):
            if not row['symbol'].startswith('fx_z63_highlight_'):
                continue
            for change in ('missing', 'duplicate', 'link', 'symbol', 'path', 'before', 'call_gate'):
                bad = copy.deepcopy(spec)
                routes = bad['routes']
                if change == 'missing':
                    routes.pop(i)
                elif change == 'duplicate':
                    routes.append(row)
                else:
                    routes[i][change] = dict(link=False, symbol='fx_z63_highlight_wrong', path='none',
                                             before=hex(int(row['before'], 0) ^ 1), call_gate=True)[change]
                with self.subTest(site=row['site'], change=change), self.assertRaises(ValueError):
                    bcf._z50ii_highlight_defines(bad)
        for key, val in [('program_register', 'x24'), ('metering_offset', '0x1c10'),
                         ('stock_rescale', hex(int(spec['highlight']['stock_rescale'], 0) + 4))]:
            bad = copy.deepcopy(spec)
            bad['highlight'][key] = val
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_highlight_defines(bad)

    def test_highlight_dispatch_and_rollback(self) -> None:
        self._run_service('highlight', bcf._z50ii_highlight_defines,
                          ['highlight_metering.c', 'core/highlight_metering.c'])

    def test_color_lut_route_contract(self) -> None:
        spec = json.loads((ROOT / 'targets/z50ii-c103-module-services.json').read_text())
        defs = dict(item.split('=', 1) for item in bcf._z50ii_color_lut_defines(spec))
        self.assertEqual(int(defs['Z502_LUT_STOCK_ENCODE'], 0), 0x40e4b7b8)
        self.assertEqual(defs['Z502_LUT_PLACES'].count('{'), 5)
        self.assertEqual(int(defs['Z502_LUT_STOCK_SHOW'], 0), 0x402bf29c)
        self.assertEqual(defs['Z502_LUT_LIVE_PLACES'], '{0x40cda72c,0x97d792dc},{0x40cda7b8,0x97d792b9}')
        self.assertEqual(defs['Z502_GRADE_PLACES'].count('{'), 8)
        self.assertEqual(int(defs['Z502_GRADE_PHOTO_1'], 0), 0x41025920)
        self.assertEqual(int(defs['Z502_GRADE_MOVIE'], 0), int(spec['grid']['mode_addr'], 0))
        self.assertEqual(int(defs['Z502_GRADE_BASE'], 0), 0x4102712c)
        self.assertEqual(defs['Z502_GRADE_BASE_PLACES'], '{0x41025310,0x94000787},{0x41026ac0,0x9400019b}')
        self.assertEqual(int(defs['Z502_GRADE_NEUTRAL'], 0), 0x43f9de10)
        # The preview inside a raw file and the smallest thumbnail stay as they are.
        self.assertFalse({0x40e7a7e8, 0x40e7b570} & {int(r['site'], 0) for r in spec['routes']})
        for i, row in enumerate(spec['routes']):
            if not row['symbol'].startswith(('fx_z502_color_lut_', 'fx_z502_lut_grade_')):
                continue
            for change in ('missing', 'duplicate', 'link', 'symbol', 'path', 'before', 'call_gate'):
                bad = copy.deepcopy(spec)
                routes = bad['routes']
                if change == 'missing':
                    routes.pop(i)
                elif change == 'duplicate':
                    routes.append(row)
                else:
                    routes[i][change] = dict(link=False, symbol='fx_wrong', path='none',
                                             before=hex(int(row['before'], 0) ^ 1), call_gate=True)[change]
                with self.subTest(site=row['site'], change=change), self.assertRaises(ValueError):
                    bcf._z50ii_color_lut_defines(bad)
        for key, value in (('stock_encode', '0x40e4b7bc'), ('stock_show', '0x402bf2a0'),
                           ('grade_photo_2', '0x41025bd8'), ('base', '0x41027130'), ('neutral', '0x43f9de12'), ('movie_mode', '0xa03413bdc')):
            bad = copy.deepcopy(spec)
            bad['color_lut'][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_color_lut_defines(bad)

    COLOR_LUT_SOURCES = ['core/color_lut.c', 'core/lut_table.c', 'core/lut_live.c', 'core/lut_preview.c',
                         'core/lut_grade.c', 'core/lut_log.c', '../../z50ii_c103/z50ii_color_lut.c',
                         '../../z50ii_c103/z50ii_lut_grade.c']

    def test_color_lut_routes_match_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        self.assertEqual(bcf._z50ii_color_lut_defines(spec, data), bcf._z50ii_color_lut_defines(spec))
        # a route, the number and a value of the Neutral Picture Control
        for at, value in ((0x40e736c4, 1), (0x43f9de10, 1), (0x43f9de2d, 1)):
            broken = bytearray(data)
            broken[at - BASE] ^= value
            with self.subTest(at=hex(at)), self.assertRaises(ValueError):
                bcf._z50ii_color_lut_defines(spec, broken)

    def test_color_lut_pictures_and_rollback(self) -> None:
        self._run_service('color_lut', bcf._z50ii_color_lut_defines, self.COLOR_LUT_SOURCES)

    @unittest.skipIf(sys.platform == 'win32', 'POSIX threads required')
    def test_color_lut_concurrent_pictures_and_requests(self) -> None:
        self._run_service('color_lut', bcf._z50ii_color_lut_defines, self.COLOR_LUT_SOURCES,
                          flags=['-DLUT_THREADS', '-pthread'])

    TASKS_DEFINES = ('Z502_TASKS_BLOCKS=UINT64_C(0xa04b44a68)', 'Z502_TASKS_MARK=UINT64_C(0xa04b418e8)')

    def test_color_lut_with_probe(self) -> None:
        """The same pictures while the probe measures them: the results have to be the same."""
        self._run_service('color_lut', bcf._z50ii_color_lut_defines, [*self.COLOR_LUT_SOURCES, 'lut_probe.c'],
                          flags=['-DZ502_LUT_PROBE=1', *['-D' + item for item in self.TASKS_DEFINES]])

    def test_lut_probe(self) -> None:
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest("C compiler required")
        ms = ROOT / 'src/platform/z63_c201/module_services'
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'lut_probe-test'
            subprocess.run([
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-DZ502_LUT_PROBE=1',
                *['-D' + item for item in self.TASKS_DEFINES], '-Iinclude', '-Isrc', '-I', ms,
                'tests/z50ii_lut_probe_host.c', ms / 'lut_probe.c', 'src/memory.c', '-o', exe,
            ], cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=60)
            subprocess.run([exe], check=True, timeout=60)

    def test_color_lut_photos_come_sooner_with_two_cores(self) -> None:
        self._run_service('color_lut', bcf._z50ii_color_lut_defines, self.COLOR_LUT_SOURCES,
                          flags=['-DLUT_PAIR_STUB', '-DZ502_LUT_PAIR=1'])

    PAIR_SOURCES = ('core/lut_pair.c', '../../z50ii_c103/z50ii_lut_pair.c', '../../z50ii_c103/z50ii_power_log.c')
    PAIR_DEFINES = (*TASKS_DEFINES, 'Z502_BATT_MV_ADDR=UINT64_C(0xa03caf3ec)')

    def _run_lut_pair(self, *flags) -> None:
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest("C compiler required")
        ms = ROOT / 'src/platform/z63_c201/module_services'
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'lut_pair-test'
            subprocess.run([
                cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DZ502_LUT_PAIR=1', *flags,
                *['-D' + item for item in self.PAIR_DEFINES], '-Iinclude', '-Isrc', '-I', ms, '-I', ms / 'core', '-I', ms / 'port_abi',
                'tests/z50ii_lut_pair_host.c', ms / 'core/lut_table.c', 'src/platform/z50ii_c103/z50ii_lut_pair.c',
                'src/platform/z50ii_c103/z50ii_power_log.c',
                'src/memory.c', '-o', exe,
            ], cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=60)
            subprocess.run([exe], check=True, timeout=60)

    def test_lut_pair(self) -> None:
        """A second core for one picture: every byte as with one core."""
        self._run_lut_pair()

    @unittest.skipIf(sys.platform == 'win32', 'POSIX threads required')
    def test_lut_pair_helper_late_stuck_or_wrong(self) -> None:
        self._run_lut_pair('-DLUT_THREADS', '-pthread')

    @unittest.skipIf(sys.platform == 'win32', 'POSIX threads required')
    def test_color_lut_concurrent_with_second_core(self) -> None:
        """The recipe changes while the second core has a piece of a picture, or hangs with it."""
        self._run_service('color_lut', bcf._z50ii_color_lut_defines, [*self.COLOR_LUT_SOURCES, *self.PAIR_SOURCES],
                          flags=['-DLUT_THREADS', '-pthread', '-DZ502_LUT_PAIR=1', '-DLUT_PAIR_PIXELS=1u',
                                 *['-D' + item for item in self.PAIR_DEFINES]])

    def test_lut_pair_rows_use_only_latin_letters(self) -> None:
        """The camera's font has no sign for "core" and others: a box is shown instead."""
        for name in ('z50ii_lut_pair.c', 'z50ii_power_log.c'):
            (ROOT / 'src/platform/z50ii_c103' / name).read_text(encoding='ascii')

    def _run_photo_fx_accel(self, *flags) -> None:
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest("C compiler required")
        ms = ROOT / 'src/platform/z63_c201/module_services'
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'photo_fx_accel-test'
            subprocess.run([
                cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DZ502_LUT_PAIR=1', *flags,
                '-Iinclude', '-Isrc', '-I', ms, '-I', ms / 'core', '-I', ms / 'port_abi',
                'tests/z50ii_photo_fx_accel_host.c', ms / 'core/photo_fx_accel.c',
                ms / 'core/lut_pair.c', ms / 'core/lut_table.c', 'src/memory.c', '-o', exe,
            ], cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=60)
            subprocess.run([exe], check=True, timeout=60)

    def test_photo_fx_accel_swar_and_dual_core(self) -> None:
        self._run_photo_fx_accel()

    @unittest.skipIf(sys.platform == 'win32', 'POSIX threads required')
    def test_photo_fx_accel_threaded(self) -> None:
        self._run_photo_fx_accel('-DLUT_THREADS', '-pthread')

    def test_wav_shutter_route_contract(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_wav_shutter_defines(spec))
        self.assertEqual(int(defs['Z502_WAV_SLOT_BASE'], 0), 0xa03a20360)
        self.assertEqual(int(defs['Z502_WAV_VOLUME_ADDR'], 0), 0xa03a20254)
        self.assertEqual(int(defs['Z502_WAV_PLAY_FN'], 0), 0x40e2c538)
        for role, setting in (('enable', 0xa03e7cd88), ('type', 0xa03e70d28), ('silent', 0xa03e70d08)):
            self.assertEqual(int(spec['wav_shutter'][role]['setting'], 0), setting)
            self.assertEqual(int(defs['Z502_WAV_' + role.upper() + '_SETTING'], 0), setting)
        self.assertEqual(int(defs['Z502_WAV_MAX_PCM'], 0), 196608)
        self.assertEqual(int(defs['Z502_WAV_DMA_ALIGN'], 0), 192)
        wav = spec['wav_shutter']
        for key, val in [('slot_count', 7), ('slot_stride', 8), ('max_pcm_bytes', 2048), ('dma_align', 64),
                         ('slot_base', hex(int(wav['slot_base'], 0) + 4)),
                         ('volume', hex(int(wav['volume'], 0) + 2)),
                         ('slot_accessor', hex(int(wav['slot_accessor'], 0) + 2)),
                         ('volume_accessor', '0x40000000'), ('play_fn', '0x40000000')]:
            bad = copy.deepcopy(spec)
            bad['wav_shutter'][key] = val
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_wav_shutter_defines(bad)
        for role in ('enable', 'type', 'silent'):
            for key, val in (('property', '0x0'), ('setting', hex(int(wav[role]['setting'], 0) + 2))):
                bad = copy.deepcopy(spec)
                bad['wav_shutter'][role][key] = val
                with self.subTest(role=role, key=key), self.assertRaises(ValueError):
                    bcf._z50ii_wav_shutter_defines(bad)

    def test_wav_shutter_dispatch_and_rollback(self) -> None:
        self._run_service('wav_shutter', bcf._z50ii_wav_shutter_defines, ['wav_shutter.c'])

    def test_fdbg_card_fs_protocol_and_safety(self) -> None:
        cc = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            self.skipTest('host C compiler required')
        with tempfile.TemporaryDirectory(prefix='fx-z502-fdbg-') as td:
            bin_path = Path(td) / 'z50ii_fdbg_host'
            cmd = [cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DFX_Z502_FDBG_HOST_ONLY',
                   '-I', str(ROOT / 'include'),
                   str(ROOT / 'tests' / 'z50ii_fdbg_host.c'),
                   str(ROOT / 'src' / 'platform' / 'z50ii_c103' / 'z502_fdbg.c'),
                   '-o', str(bin_path)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(bin_path)], capture_output=True, text=True, check=True)
            self.assertIn('z50ii_fdbg_host PASS', res.stdout)

    def test_hot_reload_state_machine(self) -> None:
        cc = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            self.skipTest('host C compiler required')
        with tempfile.TemporaryDirectory(prefix='fx-z502-hot-') as td:
            bin_path = Path(td) / 'z50ii_hot_reload_host'
            cmd = [cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DFX_Z502_HOT_HOST_ONLY',
                   '-I', str(ROOT / 'include'),
                   str(ROOT / 'tests' / 'z50ii_hot_reload_host.c'),
                   str(ROOT / 'src' / 'platform' / 'z50ii_c103' / 'z502_hot_reload.c'),
                   '-o', str(bin_path)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(bin_path)], capture_output=True, text=True, check=True)
            self.assertIn('z50ii_hot_reload_host PASS', res.stdout)

    def test_battery_hud_routes_match_firmware(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(d.split('=', 1) for d in bcf._z50ii_battery_hud_defines(spec))
        self.assertIn('0x40337070', defs['Z502_BATT_ICON_LOOKUP_FN'])
        self.assertIn('0x4041f6c4', defs['Z502_BATT_HUD_DRAW_FN'])
        self.assertIn('0xa03caf3ec', defs['Z502_BATT_MV_ADDR'])
        for key in spec['battery_hud']:
            bad = copy.deepcopy(spec)
            bad['battery_hud'][key] = '0x0'
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_battery_hud_defines(bad)
        batt_idx = next(i for i, r in enumerate(spec['routes']) if r['symbol'].startswith('fx_z502_batt_'))
        for change in ('missing', 'link', 'before', 'symbol'):
            bad = copy.deepcopy(spec)
            if change == 'missing':
                bad['routes'].pop(batt_idx)
            elif change == 'link':
                bad['routes'][batt_idx]['link'] = False
            elif change == 'before':
                bad['routes'][batt_idx]['before'] = hex(int(bad['routes'][batt_idx]['before'], 0) ^ 1)
            else:
                bad['routes'][batt_idx]['symbol'] = 'fx_z502_batt_wrong'
            with self.subTest(change=change), self.assertRaises(ValueError):
                bcf._z50ii_battery_hud_defines(bad)
        fw_path = _z50ii_fw_path()
        if fw_path is not None:
            _, data = load('z50ii-c103', fw_path)
            bcf._z50ii_battery_hud_defines(spec, data)

    def test_battery_hud_curve_and_rendering(self) -> None:
        import struct, zlib
        cc = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            self.skipTest('host C compiler required')
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        ms_dir = ROOT / 'src' / 'platform' / 'z63_c201' / 'module_services'
        defs = [f'-D{d}' for d in bcf._z50ii_battery_hud_defines(spec)]
        with tempfile.TemporaryDirectory(prefix='fx-z502-batt-') as td:
            bin_path = Path(td) / 'z50ii_battery_hud_host'
            fg_path, bg_path, ext_path = Path(td) / 'fg.png', Path(td) / 'bg.png', Path(td) / 'ext.png'
            cmd = [cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                   '-DFX_Z502_ENGLISH_FALLBACK=1', *defs,
                   '-I', str(ROOT / 'include'),
                   '-I', str(ms_dir),
                   '-I', str(ms_dir / 'core'),
                   '-I', str(ms_dir / 'port_abi'),
                   '-I', str(ROOT / 'src' / 'platform' / 'z50ii_c103'),
                   str(ROOT / 'tests' / 'z50ii_battery_hud_host.c'),
                   str(ms_dir / 'power_status.c'),
                   str(ms_dir / 'core' / 'power_status.c'),
                   str(ROOT / 'src' / 'platform' / 'z50ii_c103' / 'z50ii_battery_hud.c'),
                   '-o', str(bin_path)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(bin_path), str(fg_path), str(bg_path), str(ext_path)],
                                 capture_output=True, text=True, check=True)
            self.assertIn('z50ii_battery_hud_host PASS', res.stdout)
            for label, path in (('fg', fg_path), ('bg', bg_path), ('ext', ext_path)):
                raw = path.read_bytes()
                self.assertEqual(raw[:8], b'\x89PNG\r\n\x1a\n', label)
                pos, idat, ihdr = 8, bytearray(), None
                while pos < len(raw):
                    ln, ctype = struct.unpack_from('>I4s', raw, pos)
                    body = raw[pos + 8:pos + 8 + ln]
                    stored_crc, = struct.unpack_from('>I', raw, pos + 8 + ln)
                    calc_crc = zlib.crc32(ctype + body) & 0xffffffff
                    self.assertEqual(calc_crc, stored_crc, f'{label} chunk {ctype} CRC mismatch')
                    if ctype == b'IHDR':
                        ihdr = struct.unpack('>IIBBBBB', body)
                    elif ctype == b'IDAT':
                        idat.extend(body)
                    pos += 12 + ln
                self.assertEqual(pos, len(raw))
                self.assertEqual(ihdr, (60, 32, 8, 0, 0, 0, 0))
                pixels = zlib.decompress(bytes(idat))
                self.assertEqual(len(pixels), 32 * 61)
                # Ensure border, left nub, and interior content are non-empty.
                row15 = pixels[15 * 61 + 1:16 * 61]
                self.assertGreater(row15[3], 0)  # left nub
                self.assertGreater(max(row15[10:50]), 0)  # glyph or pill fill

    def test_gyro_route_contract(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_gyro_defines(spec))
        self.assertIn('0x40c8b450', defs['Z502_GYRO_IMU_SITE'])
        self.assertIn('0x402e2ca8', defs['Z502_GYRO_OPEN_SITE'])
        self.assertIn('0x402e2f58', defs['Z502_GYRO_CREAT_SITE'])
        self.assertIn('0x40cf1060', defs['Z502_GYRO_STOP_SITE'])
        self.assertIn('0xa02f5fd70', defs['Z502_GYRO_IMU_I2C_HANDLE'])
        self.assertIn('0xa02f5fd74', defs['Z502_GYRO_IMU_IS_ICM'])
        idx = next(i for i, r in enumerate(spec['routes']) if r['symbol'] == 'fx_z502_gyro_imu_poll')
        for change in ('missing', 'duplicate', 'link', 'before', 'call_gate'):
            bad = copy.deepcopy(spec)
            if change == 'missing':
                bad['routes'].pop(idx)
            elif change == 'duplicate':
                bad['routes'].append(spec['routes'][idx])
            elif change == 'link':
                bad['routes'][idx]['link'] = False
            elif change == 'before':
                bad['routes'][idx]['before'] = '0xd503201f'
            else:
                bad['routes'][idx]['call_gate'] = True
            with self.subTest(change=change), self.assertRaises(ValueError):
                bcf._z50ii_gyro_defines(bad)

    def test_rec_beep_route_contract(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_rec_beep_defines(spec))
        self.assertEqual(int(defs['Z502_RECBEEP_START_SITE'], 0), 0x4072a67c)
        self.assertEqual(int(defs['Z502_RECBEEP_START_STOCK'], 0), 0x9415e37e)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_PTR_SITE'], 0), 0x40e2f7f8)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_PTR_STOCK'], 0), 0x9400021b)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_LEN_OPEN_SITE'], 0), 0x40e2f73c)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_LEN_OPEN_STOCK'], 0), 0x9400028d)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_LEN_DMA_SITE'], 0), 0x40e2f80c)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_LEN_DMA_STOCK'], 0), 0x94000259)
        self.assertEqual(int(defs['Z502_RECBEEP_MOVIE_CMD'], 0), 0x40ca3474)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_PTR_FN'], 0), 0x40e30064)
        self.assertEqual(int(defs['Z502_RECBEEP_SLOT_LEN_FN'], 0), 0x40e30170)
        self.assertEqual(int(defs['Z502_RECBEEP_MOVIE_STATE'], 0), 0xa047746b4)
        self.assertEqual(int(defs['Z502_RECBEEP_AUDIO_REC_STATE'], 0), 0xa03a20ed8)
        self.assertEqual(int(defs['Z502_RECBEEP_AUDIO_BUSY_STATE'], 0), 0xa03a20324)
        self.assertEqual(int(defs['Z502_RECBEEP_VOLUME_ADDR'], 0), 0xa03a20254)
        self.assertEqual(int(defs['Z502_RECBEEP_PLAY_FN'], 0), 0x40e2c538)
        self.assertEqual(int(defs['Z502_RECBEEP_TASK_DELAY'], 0), 0x40187b18)
        self.assertEqual(int(defs['Z502_RECBEEP_CODEC_STATE'], 0), 0xa02e56908)
        self.assertEqual(int(defs['Z502_RECBEEP_LV_AUDIO_STATE'], 0), 0xa03a2047c)
        self.assertEqual(int(defs['Z502_RECBEEP_LV_AUDIO_REC'], 0), 0xa03a20480)
        self.assertEqual(int(defs['Z502_RECBEEP_LV_STOP_FN'], 0), 0x40e31874)
        self.assertEqual(int(defs['Z502_RECBEEP_LV_START_FN'], 0), 0x40e31764)
        self.assertEqual(int(defs['Z502_RECBEEP_MAX_PCM'], 0), 196608)
        self.assertEqual(int(defs['Z502_RECBEEP_DMA_ALIGN'], 0), 192)
        idx = next(i for i, r in enumerate(spec['routes']) if r['symbol'] == 'fx_z502_rec_beep_start_cmd')
        for change in ('missing', 'duplicate', 'link', 'before', 'call_gate'):
            bad = copy.deepcopy(spec)
            if change == 'missing':
                bad['routes'].pop(idx)
            elif change == 'duplicate':
                bad['routes'].append(spec['routes'][idx])
            elif change == 'link':
                bad['routes'][idx]['link'] = False
            elif change == 'before':
                bad['routes'][idx]['before'] = hex(int(spec['routes'][idx]['before'], 0) ^ 1)
            else:
                bad['routes'][idx]['call_gate'] = True
            with self.subTest(change=change), self.assertRaises(ValueError):
                bcf._z50ii_rec_beep_defines(bad)
        for key, val in [('movie_cmd_fn', '0x40ca3478'), ('slot_ptr_fn', '0x40e30068'),
                         ('slot_len_fn', '0x40e30174'), ('movie_rec_state', '0xa047746b6'),
                         ('audio_rec_state', '0x40000000'), ('wav_volume', '0x40000000'),
                         ('play_fn', '0x40000000'), ('task_delay_fn', '0x40187b1c'),
                         ('codec_state', '0x40000000'), ('lv_audio_state', '0xa03a2047e'),
                         ('lv_audio_rec_state', '0xa03a20484'),
                         ('lv_audio_stop_fn', '0x40000000'), ('lv_audio_start_fn', '0x40e31766'),
                         ('max_pcm_bytes', 1024)]:
            bad = copy.deepcopy(spec)
            bad['rec_beep'][key] = val
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_rec_beep_defines(bad)

    def test_rec_beep_dispatch_and_rollback(self) -> None:
        self._run_service('rec_beep', bcf._z50ii_rec_beep_defines, ['rec_beep.c', 'rec_beep_pcm.c'])

    def test_h265_quality_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_h265_quality_defines(spec))
        self.assertEqual(int(defs['Z502_H265_RATE_TABLE'], 0), 0x428c0358)
        self.assertEqual(int(defs['Z502_H265_RATE_ROWS'], 0), 61)
        self.assertEqual(int(defs['Z502_H265_ENCODER_RET'], 0), 0x402fc4dc)
        self.assertEqual(int(defs['Z502_H265_BUFFER_RET'], 0), 0x402fbd30)
        self.assertEqual(int(defs['Z502_H265_GETBPS_RET'], 0), 0x402feae0)
        self.assertEqual(defs['Z502_H265_MAX_TABLE_BPS'], '480000000u')
        for key, val in [('max_table_bps', 500000000), ('rate_rows', 60), ('enc_state', '0x40000000')]:
            bad = copy.deepcopy(spec)
            bad['h265_quality'][key] = val
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_h265_quality_defines(bad)
        self._run_service(
            'h265_quality', bcf._z50ii_h265_quality_defines,
            ['rewrite/h265_quality/src/z502_quality.c'],
            flags=['-I' + str(ROOT / 'src/platform/z63_c201/module_services/rewrite/h265_quality/src')],
        )

    def test_raw_precapture_route_contract(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_raw_precapture_defines(spec))
        self.assertEqual(defs['FX_Z502_RAW_PRECAPTURE'], '1')
        self.assertEqual(int(defs['Z502_PC_MODE_ADDR'], 0), 0xa03ce7a48)
        self.assertEqual((int(defs['Z502_PC_MODE_C15'], 0), int(defs['Z502_PC_MODE_C30'], 0)), (6, 3))
        self.assertEqual(int(defs['Z502_PC_LEDGER'], 0), 256)
        raw_rows = [r for r in spec['routes'] if r['symbol'].startswith('fx_z502_precapture_')]
        self.assertEqual(len(raw_rows), 13)
        for i, row in enumerate(spec['routes']):
            if not row['symbol'].startswith('fx_z502_precapture_'):
                continue
            for change in ('missing', 'duplicate', 'link', 'symbol', 'before', 'call_gate'):
                bad = copy.deepcopy(spec)
                routes = bad['routes']
                if change == 'missing':
                    routes.pop(i)
                elif change == 'duplicate':
                    routes.append(row)
                else:
                    routes[i][change] = dict(link=False, symbol='fx_z502_precapture_wrong',
                                             before=hex(int(row['before'], 0) ^ 1), call_gate=True)[change]
                with self.subTest(site=row['site'], change=change), self.assertRaises(ValueError):
                    bcf._z50ii_raw_precapture_defines(bad)
        addrs = (ROOT / 'src/platform/z63_c201/module_services/ms_addrs.h').read_text(encoding='utf-8')
        self.assertIn('#define FX_Z502_MS_RAW_PRECAPTURE 18u', addrs)
        fallback = {name: a or b or c for name, a, b, c in re.findall(
            r'^#define\s+(Z502_PC_\w+)\s+(?:MS_U64\(([^)]+)\)|MS_U32\(([^)]+)\)|(\S+))', addrs, re.M)}
        for name, value in defs.items():
            if name == 'FX_Z502_RAW_PRECAPTURE':
                continue
            self.assertIn(name, fallback)
            self.assertEqual(int(fallback[name], 0), int(value, 0), name)

    def test_raw_precapture_dispatch_and_rollback(self) -> None:
        self._run_service('raw_precapture', bcf._z50ii_raw_precapture_defines,
                          ['raw_precapture.c', 'core/raw_precapture.c'])

    def test_raw_precapture_ledger_lock_masks_interrupts(self) -> None:
        # The capture tasks outrank the loader task that runs the tick. If the holder could be preempted, a
        # capture task on the same core would spin on the ledger lock forever.
        cc = toolchain.resolve_cross_tool('clang')
        if not cc:
            self.skipTest('AArch64 clang required')
        ms = ROOT / 'src/platform/z63_c201/module_services'
        res = subprocess.run([
            cc, '--target=aarch64-none-elf', '-std=c11', '-O2', '-ffreestanding', '-fno-builtin',
            '-mgeneral-regs-only', '-DFX_FREESTANDING=1', '-Iinclude', '-Isrc', '-I', ms, '-I', ms / 'port_abi',
            '-I', ms / 'core', '-S', '-o', '-', ms / 'core/raw_precapture.c',
        ], cwd=ROOT, capture_output=True, text=True, timeout=60)
        self.assertEqual(res.returncode, 0, res.stderr)
        locked = 0
        for body in re.split(r'^\w+:', res.stdout, flags=re.M)[1:]:
            body = body.lower()
            take = re.search(r'\bldaxr\b', body)
            if not take:
                continue
            locked += 1
            mask = body.find('daifset, #3')
            self.assertNotEqual(mask, -1, body)
            self.assertLess(mask, take.start())
            self.assertGreater(body.rfind('msr\tdaif, x'), body.rfind('stlr'))
        self.assertGreaterEqual(locked, 1)

    def test_raw_precapture_routes_match_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_raw_precapture_defines(spec, data))
        sites = [int(defs[f'Z502_PC_MARK_SITE_{i}'], 0) for i in range(7)]
        keep, rest = int(defs['Z502_PC_KEEP_SITE'], 0), int(defs['Z502_PC_RESTORE_SITE'], 0)
        fills = sorted((int(defs['Z502_PC_FILL_SITE_0'], 0), int(defs['Z502_PC_FILL_SITE_1'], 0)))
        pre_counts = sorted((int(defs['Z502_PC_PRE_COUNT_SITE_0'], 0), int(defs['Z502_PC_PRE_COUNT_SITE_1'], 0)))
        changed = bytearray(data)
        for addr in (*sites, keep, rest, *fills, *pre_counts):
            with self.subTest(context=hex(addr)):
                changed[addr - BASE] ^= 1
                with self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._z50ii_raw_precapture_defines(spec, bytes(changed))
                changed[addr - BASE] ^= 1

    def test_photo_finish_is_primary_only(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        slots = {r['slot']: r for r in z502_specs.load_z50ii_service_registry(ROOT)['services']}
        self.assertEqual(slots[11]['status'], 'active')
        self.assertEqual(slots[12]['status'], 'reserved')
        self.assertIn('FX_Z502_PHOTO_FINISH=1', bcf._z50ii_photo_finish_defines(spec))
        for field in ('site', 'symbol', 'before', 'link', 'duplicate', 'drive'):
            bad = copy.deepcopy(spec)
            item = next(r for r in bad['routes'] if r['symbol'] == 'fx_z502_photo_finish_gate')
            if field == 'duplicate':
                bad['routes'].append(dict(item, symbol='other'))
            elif field == 'drive':
                bad['photo_finish']['drive'] = '0x1000'
            else:
                item[field] = False if field == 'link' else '0x1000'
            with self.subTest(field=field), self.assertRaises(ValueError):
                bcf._z50ii_photo_finish_defines(bad)
        if _z50ii_fw_path() is None:
            return
        from z50ii_photo_finish import CONTEXT
        _, data = load('z50ii-c103', _z50ii_fw_path())
        bcf._z50ii_photo_finish_defines(spec, data)
        changed = bytearray(data)
        for start, _, _ in CONTEXT:
            changed[start - BASE] ^= 1
            with self.subTest(site=hex(start)), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                bcf._z50ii_photo_finish_defines(spec, changed)
            changed[start - BASE] ^= 1

    def test_module_service_routes_match_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        routes = bcf._load_module_service_routes('z50ii-c103', data)
        self.assertEqual(len(routes), 103)
        changed = bytearray(data)
        for route in routes:
            site = route['site']
            with self.subTest(site=hex(site)):
                offset = site - BASE
                self.assertEqual(data[offset:offset + 4].hex(), route['before'])
                changed[offset] ^= 1
                with self.assertRaisesRegex(ValueError, f'preimage mismatch at {site:#x}'):
                    bcf._load_module_service_routes('z50ii-c103', changed)
                changed[offset] ^= 1

        # Wrong writer registers, matrix size/dimensions or posture getter must fail too.
        for site in (0x40ce64e8, 0x40ce651c, 0x40ce6524, 0x40cf1dc4, 0x40cf1dcc,
                     0x40cf1e70, 0x40cf1e74,
                     0x40cf1e78, 0x40cf1e80, 0x40cf1e8c, 0x40cf10f4, *range(0x40c8bc4c, 0x40c8bc7c, 4)):
            with self.subTest(context=hex(site)):
                changed[site - BASE] ^= 1
                with self.assertRaisesRegex(ValueError, f'preimage mismatch at {site:#x}'):
                    bcf._load_module_service_routes('z50ii-c103', changed)
                changed[site - BASE] ^= 1
        spec = json.loads((ROOT / 'targets/z50ii-c103-module-services.json').read_text())
        for key in ('posture_valid', 'posture_word'):
            bad = copy.deepcopy(spec)
            bad['orientation'][key] = hex(int(spec['orientation'][key], 0) + 4)
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                bcf._z50ii_orientation_defines(bad, data)

        hl = spec['highlight']
        sites = {r['path']: int(r['site'], 0) for r in spec['routes'] if 'path' in r}
        scaler = int(hl['stock_rescale'], 0)
        words = list(range(scaler, scaler + 88, 4))
        for role, size in (('prog', 108), ('live', 20), ('shot', 24)):
            words.extend(range(sites[role] - size, sites[role], 4))
        for role in ('photo', 'video'):
            prop = hl[role]
            pid = int(prop['property'], 0)
            group = int(hl['property_groups'], 0) + ((pid >> 8) & 255) * 48
            first = struct.unpack_from('<H', data, group + 24 - BASE)[0]
            entry = int(hl['property_entries'], 0) + (first + (pid & 255)) * 24
            words.extend((int(hl['dsid_names'], 0) + prop['index'] * 8,
                          int(hl['dsid_properties'], 0) + prop['index'] * 4, group + 24,
                          entry, entry + 4, entry + 8, entry + 12))
            for key in ('index', 'property', 'setting'):
                bad = copy.deepcopy(spec)
                bad['highlight'][role][key] = hl['video' if role == 'photo' else 'photo'][key]
                with self.subTest(role=role, key=key), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._z50ii_highlight_defines(bad, data)
        for addr in words:
            with self.subTest(highlight=hex(addr)):
                changed[addr - BASE] ^= 1
                with self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._load_module_service_routes('z50ii-c103', changed)
                changed[addr - BASE] ^= 1

        wav = spec['wav_shutter']
        wav_words = []
        for role in ('enable', 'type', 'silent'):
            pid = int(wav[role]['property'], 0)
            group = int(wav['property_groups'], 0) + ((pid >> 8) & 255) * 48
            first = struct.unpack_from('<H', data, group + 24 - BASE)[0]
            entry = int(wav['property_entries'], 0) + (first + (pid & 255)) * 24
            wav_words.extend((group + 24, entry, entry + 4, entry + 8, entry + 12))
        acc, vacc, play = (int(wav[k], 0) for k in ('slot_accessor', 'volume_accessor', 'play_fn'))
        wav_words.extend(range(acc, acc + 0xd0, 4))
        wav_words.extend(range(vacc, vacc + 24, 4))
        wav_words.extend(range(play, play + 22 * 4, 4))
        for role in ('enable', 'type', 'silent'):
            for key in ('property', 'setting'):
                bad = copy.deepcopy(spec)
                bad['wav_shutter'][role][key] = wav['type' if role == 'enable' else 'enable'][key]
                with self.subTest(role=role, key=key), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._z50ii_wav_shutter_defines(bad, data)
        for key, delta in (('slot_base', 0x20), ('volume', 4), ('slot_accessor', 4),
                           ('volume_accessor', 4), ('play_fn', 4)):
            bad = copy.deepcopy(spec)
            bad['wav_shutter'][key] = hex(int(wav[key], 0) + delta)
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                bcf._z50ii_wav_shutter_defines(bad, data)
        for addr in wav_words:
            with self.subTest(wav_shutter=hex(addr)):
                changed[addr - BASE] ^= 1
                with self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._load_module_service_routes('z50ii-c103', changed)
                changed[addr - BASE] ^= 1

        rb = spec['rec_beep']
        rb_words = [
            *range(0x4072a67c - 0x34, 0x4072a67c + 4, 4),
            0x40e2f73c, 0x40e2f7f8, 0x40e2f80c,
            *range(int(rb['movie_rec_accessor'], 0), int(rb['movie_rec_accessor'], 0) + 6 * 4, 4),
            *range(int(rb['movie_cmd_fn'], 0), int(rb['movie_cmd_fn'], 0) + 9 * 4, 4),
            *range(int(rb['audio_rec_accessor'], 0), int(rb['audio_rec_accessor'], 0) + 6 * 4, 4),
            *range(int(rb['wav_volume_accessor'], 0), int(rb['wav_volume_accessor'], 0) + 6 * 4, 4),
            *range(int(rb['audio_busy_check'], 0), int(rb['audio_busy_check'], 0) + 10 * 4, 4),
            *range(int(rb['play_fn'], 0), int(rb['play_fn'], 0) + 22 * 4, 4),
            *range(int(rb['codec_state_accessor'], 0), int(rb['codec_state_accessor'], 0) + 6 * 4, 4),
            *range(int(rb['lv_audio_stop_fn'], 0), int(rb['lv_audio_stop_fn'], 0) + 7 * 4, 4),
            *range(int(rb['lv_audio_start_fn'], 0), int(rb['lv_audio_start_fn'], 0) + 11 * 4, 4),
            *range(int(rb['lv_audio_stop_impl'], 0), int(rb['lv_audio_stop_impl'], 0) + 10 * 4, 4),
        ]
        for addr in rb_words:
            with self.subTest(rec_beep=hex(addr)):
                changed[addr - BASE] ^= 1
                with self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                    bcf._load_module_service_routes('z50ii-c103', changed)
                changed[addr - BASE] ^= 1

    def test_scene_profile_and_route(self):
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(item.split('=', 1) for item in bcf._z50ii_display_scene_defines(spec))
        self.assertEqual(int(defs['Z63_LAYER_SWITCH_RESUME'], 0), 0x402b5b08)
        self.assertEqual(int(defs['Z63_DS_HEIGHT'], 0), 768)
        for key in spec['display_scene']:
            bad = copy.deepcopy(spec)
            bad['display_scene'][key] = 0
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_display_scene_defines(bad)
        for field, value in (('link', True), ('call_gate', True), ('site', '0x402b5b08'),
                             ('before', '0x0'), ('symbol', 'wrong')):
            bad = copy.deepcopy(spec)
            next(r for r in bad['routes'] if r['symbol'] == 'fx_z63_layer_switch_gate')[field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                bcf._z50ii_display_scene_defines(bad)

    def test_scene_preimages(self):
        fw = _z50ii_fw_path()
        if not fw:
            self.skipTest('Z50II stock EG required')
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        data = bytearray(load('z50ii-c103', fw)[1])
        bcf._z50ii_display_scene_defines(spec, data)
        for at in (0x402b5b04, 0x402b5b08, 0x402b5b40, 0x402cb96c, 0x402d9b8c, 0x402b36a8,
                   0x41150614, 0x4115062c, 0x402b56bc, 0x402b56f8, 0x402b5710, 0x402b571c,
                   0x402b5c38, 0x402b5c40, 0x402b29e0, 0x449b6440, 0x449b6478, 0x40cc11ec, 0x403f9d40, 0x403fc7d4,
                   0x40385778, 0x40385ae0, 0x41151f00, *range(0x448c24d8, 0x448c2550, 4)):
            data[at - BASE] ^= 1
            with self.subTest(at=hex(at)), self.assertRaisesRegex(ValueError, 'preimage mismatch'):
                bcf._z50ii_display_scene_defines(spec, data)
            data[at - BASE] ^= 1

    def test_scene_dispatch(self):
        self._run_service('display_scene', bcf._z50ii_display_scene_defines, ['core/display_scene.c'])

    def test_grid_session_dispatch_and_rollback(self) -> None:
        self._run_service('grid', bcf._z50ii_grid_defines, ['core/grid.c'])

    def test_orientation_dispatch_matrices_and_rollback(self) -> None:
        self._run_service('orientation', bcf._z50ii_orientation_defines,
                          ['orientation.c', 'core/video_orientation.c'])

    def test_service_registry_and_modular_specs_sync(self) -> None:
        z502_specs.check_sync(ROOT)
        reg = z502_specs.load_z50ii_service_registry(ROOT)
        self.assertEqual(reg['max_slots'], 32)
        slots = {entry['slot']: entry for entry in reg['services']}
        self.assertEqual(slots[1]['binding'], 'camera.system.language')
        self.assertEqual(slots[2]['binding'], 'camera.display.grid')
        self.assertEqual(slots[3]['binding'], 'camera.photo.wav_shutter')
        self.assertEqual(slots[3]['status'], 'active')
        self.assertEqual(slots[4]['binding'], 'camera.video.orientation')
        self.assertEqual(slots[6]['binding'], 'camera.exposure.highlight')
        self.assertEqual(slots[16]['binding'], 'module.memory')
        self.assertEqual(slots[17]['binding'], 'camera.display.scene')
        self.assertEqual(slots[17]['status'], 'active')
        self.assertEqual(slots[17]['spec'], 'targets/z50ii_c103/services/display_scene.json')
        self.assertEqual(slots[20]['binding'], 'camera.color.lut')
        self.assertEqual(slots[20]['status'], 'in_progress')
        self.assertEqual(slots[14]['binding'], 'camera.video.quality')
        self.assertEqual(slots[14]['status'], 'active')
        self.assertEqual(slots[18]['binding'], 'camera.photo.raw_precapture')
        self.assertEqual(slots[18]['status'], 'active')
        self.assertEqual(slots[19]['binding'], 'camera.af.models')
        self.assertEqual(slots[19]['version'], 2)
        self.assertEqual(slots[19]['status'], 'active')
        self.assertEqual(slots[21]['binding'], 'camera.video.rec_beep')
        self.assertEqual(slots[21]['status'], 'active')
        self.assertEqual(slots[22]['binding'], 'camera.imenu.row')
        self.assertEqual(slots[23]['binding'], 'camera.motion.gyro')
        self.assertEqual(slots[24]['binding'], 'camera.system.shutter_count')
        self.assertEqual(slots[24]['status'], 'active')
        self.assertEqual(slots[25]['binding'], 'camera.exposure.iso_double')
        self.assertEqual(slots[25]['status'], 'active')
        self.assertEqual(slots[26]['binding'], 'camera.af.face_dpad')
        self.assertEqual(slots[26]['status'], 'active')
        self.assertEqual(slots[27]['binding'], 'camera.af.spaf')
        self.assertEqual(slots[27]['status'], 'active')
        assembled = z502_specs.load_z50ii_module_services_spec(ROOT)
        self.assertEqual(len(assembled['routes']), 103)

        # Negative test: conflicting route site across fragments must fail.
        with tempfile.TemporaryDirectory() as td:
            tmp_root = Path(td)
            shutil.copytree(ROOT / 'targets', tmp_root / 'targets')
            dup = tmp_root / 'targets/z50ii_c103/services/conflict.json'
            dup.write_text(json.dumps({
                'schema': z502_specs.FRAGMENT_SCHEMA,
                'target': 'z50ii-c103',
                'service': 'conflict',
                'routes': [{'site': '0x405af65c', 'before': '0x340000a0', 'link': False, 'symbol': 'fx_dup'}],
            }), encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'route site conflict'):
                z502_specs.load_z50ii_module_services_spec(tmp_root)

    def test_toolchain_host_vs_cross_separation(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            fake_bin = Path(td) / 'llvm-bin'
            fake_bin.mkdir()
            for tool in ('clang', 'ld.lld', 'llvm-nm'):
                p = fake_bin / tool
                p.write_text('#!/bin/sh\nexit 0\n', encoding='ascii')
                p.chmod(0o755)
            fake_host = Path(td) / 'host-cc'
            fake_host.write_text('#!/bin/sh\nexit 0\n', encoding='ascii')
            fake_host.chmod(0o755)
            env = {'FENESTRA_LLVM_BIN': str(fake_bin), 'FENESTRA_HOST_CC': str(fake_host), 'PATH': ''}
            self.assertEqual(toolchain.resolve_cross_tool('ld.lld', env=env), os.path.abspath(fake_bin / 'ld.lld'))
            self.assertEqual(toolchain.resolve_cross_tool('llvm-nm', env=env), os.path.abspath(fake_bin / 'llvm-nm'))
            self.assertEqual(toolchain.resolve_host_cc(env=env), str(fake_host.resolve()))

    def test_imenu_row_routes_match_firmware(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defs = dict(d.split('=', 1) for d in bcf._z50ii_imenu_row_defines(spec))
        self.assertEqual(int(defs['Z502_IMENU_KEY_STOCK'], 0), 0x94000c27)
        self.assertEqual(int(defs['Z502_IMENU_DRAW_STOCK'], 0), 0x9400006a)
        self.assertEqual(int(defs['Z502_IMENU_EVENT_STOCK'], 0), 0x97ff6735)
        for key in spec['imenu_row']:
            bad = copy.deepcopy(spec)
            bad['imenu_row'][key] = 0 if key != 'state' else 4
            with self.subTest(key=key), self.assertRaises(ValueError):
                bcf._z50ii_imenu_row_defines(bad)
        for symbol in ('fx_z502_imenu_key', 'fx_z502_imenu_draw', 'fx_z502_imenu_event'):
            for field, value in (('site', '0x40457f44'), ('before', '0x94000000'), ('link', False), ('symbol', 'fx_z502_imenu_x')):
                bad = copy.deepcopy(spec)
                next(r for r in bad['routes'] if r['symbol'] == symbol)[field] = value
                with self.subTest(symbol=symbol, field=field), self.assertRaises(ValueError):
                    bcf._z50ii_imenu_row_defines(bad)
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        bcf._z50ii_imenu_row_defines(spec, data)
        for at in (0x40457f40, 0x4045afdc, 0x43956e70, 0x404d6160, 0x404d9ce4, 0x404e2d18, 0x4032f214, 0x404fa9f8, 0x429cae8c, 0x429cb27c,
                   0x4040bee0, 0x403e5bf4, 0x40d29428, 0x40d29824, 0x4046ce4c):
            changed = bytearray(data)
            changed[at - BASE] ^= 1
            with self.subTest(at=hex(at)), self.assertRaisesRegex(ValueError, 'i menu row preimage'):
                bcf._z50ii_imenu_row_defines(spec, bytes(changed))

    @unittest.skipIf(sys.platform == 'win32', 'POSIX threads required')
    def test_imenu_row_keys_picture_and_service(self) -> None:
        def defines(spec):
            return bcf._z50ii_display_scene_defines(spec) + bcf._z50ii_imenu_row_defines(spec)
        self._run_service('imenu_row', defines, ['../../z50ii_c103/z50ii_imenu_draw.c'])

    def _run_service(self, name, defines, sources, flags=()) -> None:
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest("C compiler required")
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        ms = ROOT / 'src/platform/z63_c201/module_services'
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / (name + '-test')
            subprocess.run([
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', *flags,
                '-Iinclude', '-Isrc', '-I', ms, '-I', ms / 'core', '-I', ms / 'port_abi',
                *['-D' + item for item in defines(spec)],
                *([] if name in ('display_scene', 'imenu_row') else ['tests/z50ii_scene_stub.c']),
                f'tests/z50ii_{name}_host.c', 'src/platform/z50ii_c103/z50ii_ms_stubs.c',
                *(ms / f for f in sources), 'src/memory.c', '-o', exe,
            ], cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=60)
            subprocess.run([exe], check=True, timeout=60)

    def test_grid_mode_and_menu_tables_match_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = json.loads((ROOT / 'targets/z50ii-c103-module-services.json').read_text())
        grid = spec['grid']

        def word(va):
            return struct.unpack_from('<I', data, va - BASE)[0]

        def ptr(va):
            return struct.unpack_from('<Q', data, va - BASE)[0]

        # Both display callers construct a 64-bit base and load the same byte.
        for start, step, load_at in [(0x404778b0, 8, 0x404778e0), (0x40477dac, 4, 0x40477dc4)]:
            insns = [word(start + i * step) for i in range(4)]
            self.assertEqual([w >> 21 for w in insns], [0x694, 0x795, 0x796, 0x797])
            reg = insns[0] & 31
            self.assertTrue(all(w & 31 == reg for w in insns))
            load_byte = word(load_at)
            self.assertEqual(load_byte >> 22, 0xe5)
            self.assertEqual((load_byte >> 5) & 31, reg)
            base = sum(((w >> 5) & 0xffff) << (i * 16) for i, w in enumerate(insns))
            self.assertEqual(base + ((load_byte >> 10) & 0xfff), int(grid['mode_addr'], 0))

        for mode, table, enums, ram in (
                ('photo', 0x429d51a0, [0, 1, 4, 6, 7], 0xa03e6ca9c),
                ('video', 0x429d5af0, [0, 1, 2, 3, 5, 6, 8], 0xa03e6cc38)):
            pid = int(grid['prop_' + mode], 0)
            group = 0x43ecd518 + ((pid >> 8) & 255) * 0x30
            index = (word(group + 0x18) & 0xffff) + (pid & 255)
            self.assertEqual(ptr(0x43eb1180 + index * 0x18 + 8), ram)
            rows, events = (int(grid[mode + key], 0) for key in ('_rows', '_events'))
            self.assertEqual(grid[mode + '_stock_count'], len(enums))
            for i, value in enumerate(enums):
                widget = word(rows + i * 44 + 24)
                self.assertEqual((word(table + i * 8), word(table + i * 8 + 4)), (widget, value))
                if value != 8:  # The last video row owns a dynamic label.
                    self.assertEqual(word(rows + i * 44), int(grid['title_res'][value], 0))
                actions = ptr(events + i * 8)
                self.assertIn(int(grid[mode + '_select'], 0),
                              [ptr(actions + j * 32 + 8) for j in range(16)])

    def test_port_lifecycle_menu_attach_retry_contract(self) -> None:
        src = (ROOT / 'src/platform/common/port_lifecycle.c').read_text(encoding='utf-8')
        # 1) Early attach before wait_boot_ready() and post-settle retry after it.
        attach_pos = src.index('FxResult fx_port_card_port_attach(void)')
        attach_body = src[attach_pos:src.index('#endif', attach_pos)]
        first_try = attach_body.index('try_install_menu_if_alive();')
        wait_pos = attach_body.index('wait_boot_ready();')
        second_try = attach_body.index('try_install_menu_if_alive();', wait_pos)
        self.assertLess(first_try, wait_pos)
        self.assertGreater(second_try, wait_pos)
        # 2) Periodic retry in loader() while menu_attached == 0, strictly inside !shutting_down guard.
        loader_pos = src.index('static void loader(void *context)')
        loader_end = src.index('void fx_port_ensure_loader_started(', loader_pos)
        loader_body = src[loader_pos:loader_end]
        sd_guard = loader_body.index('if (!fx_startup_service_shutting_down(startup))')
        retry_pos = loader_body.index('try_install_menu_if_alive();', sd_guard)
        self.assertIn('menu_attached', loader_body[sd_guard:retry_pos])
        # 3) try_install_menu_if_alive() remains gated by !fx_card_port_boot_aborted().
        self.assertIn('if (!fx_card_port_boot_aborted()) fx_port_try_install_menu();', src)

    def test_inspectors_pass_and_reject_corrupted_z50ii_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        cf = icf.inspect_card_format('z50ii-c103', data)
        self.assertEqual(cf['format_site'], 0x402e617c)
        self.assertEqual(cf['format_mbr_site'], 0x402eaf6c)
        ng = ing.inspect_nvm_guard('z50ii-c103', data)
        self.assertEqual(len(ng['block_ids']), 10)
        nr = inr.verify_nor_resource('z50ii-c103', data)
        self.assertEqual(len(nr['latched_slots']), 3)
        nc = inc.verify_nor_cpu('z50ii-c103', data)
        self.assertGreaterEqual(len(nc['protected_ranges']), 1)
        na = ina.verify_nor_access('z50ii-c103', data)
        self.assertEqual(na['request_mutex'], hex(0xa0302bd68))
        uid.verify_original('z50ii-c103', data)
        nfs.verify_original('z50ii-c103', data)

        # Negative case: removing 0x80005010 load in format_mbr_site must fail.
        bad_mbr = bytearray(data)
        off_5010 = 0x402eaf6c + 0x1c - BASE
        struct.pack_into('<I', bad_mbr, off_5010, 0xd503201f)  # nop
        with self.assertRaises(ValueError):
            icf.inspect_card_format('z50ii-c103', bytes(bad_mbr))

    def test_af_models_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_af_models_defines(spec)
        self.assertIn('FX_Z502_AF_MODELS=1', defines)
        cc = shutil.which('cc') or shutil.which('clang')
        if not cc:
            self.skipTest('No host C compiler available')
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_af_models_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                *(f'-D{d}' for d in defines),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/core'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/af_models_z50ii.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/af_models.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/af_models_service.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/af_models_verify.c'),
                str(ROOT / 'tests/z50ii_af_models_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_af_models_host PASS', run.stdout)

    def test_af_models_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_af_models_defines(spec, data)
        self.assertIn('FX_Z502_AF_MODELS=1', defines)
        # Negative case: flipping 1 byte inside stock Bird ROM payload must fail.
        bad = bytearray(data)
        bird = spec['af_models']['stock'][0]
        off = int(bird['rom_va'], 0) + int(bird['hoff'], 0) + 64 - BASE
        bad[off] ^= 0x01
        with self.assertRaisesRegex(ValueError, 'stock ROM payload mismatch'):
            bcf._z50ii_af_models_defines(spec, bytes(bad))

    def test_font_engine_ptr_matches_firmware(self) -> None:
        cfg = json.loads((ROOT / 'targets/z50ii-c103.json').read_text(encoding='utf-8'))
        ptr = int(cfg['port']['FONT_ENGINE_PTR'], 0)
        # 0xa02f98708 is the layout object (0x408985fc); true font engine (0x4088d348) is 0xa02f98230.
        self.assertEqual(ptr, 0xa02f98230)
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            return
        _, data = load('z50ii-c103', fw_path)
        # At 0x402f6100..0x402f6118: bl 0x4088d348; mov x20, #0x8230; movk x20, #0x2f9, lsl #16; movk x20, #0xa, lsl #32
        w0, w1, w2, w3 = struct.unpack_from('<4I', data, 0x402f6100 - BASE)
        self.assertEqual(w0, 0x94165c92)  # bl #0x4088d348
        self.assertEqual((w1 >> 5) & 0xffff, ptr & 0xffff)
        self.assertEqual((w2 >> 5) & 0xffff, (ptr >> 16) & 0xffff)
        self.assertEqual((w3 >> 5) & 0xffff, (ptr >> 32) & 0xffff)

    def test_boot_report_defaults_off(self) -> None:
        import inspect
        sig = inspect.signature(bcf.build_port)
        self.assertIn('boot_report', sig.parameters)
        self.assertIs(sig.parameters['boot_report'].default, False)

    def test_lens_info_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_lens_info_defines(spec)
        self.assertIn('Z502_LENS_FOCAL_ADDR=UINT64_C(0xa03e7cee8)', defines)
        self.assertIn('Z502_LENS_EXACT_FOCAL_ADDR=UINT64_C(0xa03cd9f00)', defines)
        self.assertIn('Z502_LENS_MF_BAR_ADDR=UINT64_C(0xa03cc3da8)', defines)
        self.assertIn('Z502_LENS_DIST_MM_ADDR=UINT64_C(0xa03cc3dd0)', defines)
        self.assertIn('Z502_LENS_DIST_MFT_ADDR=UINT64_C(0xa03cc3dd4)', defines)
        self.assertIn('Z502_LENS_DIST_VALID_ADDR=UINT64_C(0xa03cc3dd8)', defines)
        bad = copy.deepcopy(spec)
        bad['lens_info']['dist_mft_ram_addr'] = '0xa03cc3de0'
        with self.assertRaisesRegex(ValueError, 'adjacency'):
            bcf._z50ii_lens_info_defines(bad)
        imenu_defines = bcf._z50ii_imenu_row_defines(spec)
        ds_defines = bcf._z50ii_display_scene_defines(spec)
        cc = toolchain.resolve_host_cc()
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_lens_info_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_HOST_FW_VIEW=1',
                *(f'-D{d}' for d in (*defines, *imenu_defines, *ds_defines)),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/z50ii_c103'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/lens_info.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_imenu_draw.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_lens_info.c'),
                str(ROOT / 'tests/z50ii_lens_info_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_lens_info_host PASS', run.stdout)

    def test_z50ii_reversible_standby_lifecycle(self) -> None:
        cc = toolchain.resolve_host_cc()
        src_text = (ROOT / 'src/platform/common/port_lifecycle.c').read_text(encoding='utf-8')
        # Replace the 4 AArch64 inline asm lines in a temporary copy for native host execution.
        host_src = (
            src_text
            .replace('__asm__ volatile("dmb ish" ::: "memory");', 'atomic_thread_fence(memory_order_seq_cst);')
            .replace('__asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0" : "=r"(n_cnt), "=r"(hz_cnt));',
                     'n_cnt = 0u; hz_cnt = 1000u;')
            .replace('__asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0" : "=r"(start), "=r"(hz));',
                     'start = 0u; hz = 1000u;')
            .replace('__asm__ volatile("mrs %0,cntpct_el0" : "=r"(cur));', 'cur = 0u;')
        )
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / 'platform_port_profile.h').write_text(
                '#ifndef HOST_PLATFORM_PORT_PROFILE_H\n'
                '#define HOST_PLATFORM_PORT_PROFILE_H\n'
                '#define FX_PORT_EVT_CREATE_2ND 1u\n'
                '#define FX_PORT_EVT_INIT_2ND 6u\n'
                '#define FX_PORT_EVT_SHUTDOWN 8u\n'
                '#define FX_PORT_EVT_SHUTDOWN_CANCEL 9u\n'
                '#define FX_PORT_EVT_ALL_APP_READY 18u\n'
                '#define FX_PORT_EVT_APP_READY_SYNC 19u\n'
                '#define FX_PORT_EVT_APP_READY 20u\n'
                '#define FX_PORT_EVT_CARD_MOUNT 25u\n'
                '#define FX_PORT_SETUP_PAGE_ID 0u\n'
                '#define FX_PORT_SETUP_STOCK_ROW_COUNT 16u\n'
                '#define FX_PORT_SETUP_DESCRIPTOR 0u\n'
                '#define FX_PORT_FONT_MAP_ROOT 0u\n'
                '#define FX_PORT_TEXT_ATTR_ROOT 0u\n'
                '#endif\n',
                encoding='utf-8',
            )
            pl_c = Path(td) / 'port_lifecycle_host.c'
            pl_c.write_text(host_src, encoding='utf-8')
            exe = Path(td) / 'z50ii_standby_resume_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_CARD_PORT_INPUTS=1',
                '-DFX_Z63_SHUTDOWN_CLEANUP=1',
                '-DFX_Z502_REVERSIBLE_STANDBY=1',
                '-I', str(td),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/common'),
                str(ROOT / 'src/memory.c'),
                str(pl_c),
                str(ROOT / 'tests/z50ii_standby_resume_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_standby_resume_host PASS', run.stdout)

    def test_lens_info_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_lens_info_defines(spec, data)
        self.assertEqual(len(defines), 6)
        cfg = spec['lens_info']
        for key, err_re in (
            ('group_table_entry', 'DataService group 0x24 mismatch'),
            ('focal_item_entry', 'focal item mismatch'),
            ('prop_store_site', 'prop_store preimage mismatch'),
            ('dist_publish_site', 'dist_publish preimage mismatch'),
            ('live_dist_copy_site', 'live_dist_copy preimage mismatch'),
            ('live_focal_copy_site', 'live_focal_copy preimage mismatch'),
        ):
            bad = bytearray(data)
            off = int(cfg[key], 0) - BASE
            bad[off] ^= 0xff
            with self.assertRaisesRegex(ValueError, err_re):
                bcf._z50ii_lens_info_defines(spec, bytes(bad))

    def test_shutter_count_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_shutter_count_defines(spec)
        self.assertIn('Z502_SHUTTER_MECH_ADDR=UINT64_C(0xa03e79484)', defines)
        self.assertIn('Z502_SHUTTER_TOTAL_ADDR=UINT64_C(0xa03e79488)', defines)
        # Negative contract check: non-adjacent RAM addresses must fail.
        bad = copy.deepcopy(spec)
        bad['shutter_count']['total_ram_addr'] = '0xa03e79490'
        with self.assertRaisesRegex(ValueError, 'invalid shutter_count RAM addresses'):
            bcf._z50ii_shutter_count_defines(bad)
        cc = toolchain.resolve_host_cc()
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_shutter_count_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_HOST_FW_VIEW=1',
                *(f'-D{d}' for d in defines),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/shutter_count.c'),
                str(ROOT / 'tests/z50ii_shutter_count_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_shutter_count_host PASS', run.stdout)

    def test_shutter_count_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_shutter_count_defines(spec, data)
        self.assertEqual(len(defines), 2)
        # Negative tests: flipping bytes in DataService group/item or capture incrementer must fail.
        cfg = spec['shutter_count']
        for key, err_re in (
            ('group_table_entry', 'DataService group 0x49 mismatch'),
            ('mech_item_entry', 'mech item mismatch'),
            ('total_item_entry', 'total item mismatch'),
            ('get_info_site', 'get_info preimage mismatch'),
            ('capture_inc_site', 'capture_inc preimage mismatch'),
        ):
            bad = bytearray(data)
            off = int(cfg[key], 0) - BASE
            bad[off] ^= 0x01
            with self.subTest(corrupt=key), self.assertRaisesRegex(ValueError, err_re):
                bcf._z50ii_shutter_count_defines(spec, bytes(bad))

    def test_iso_double_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_iso_double_defines(spec)
        self.assertIn('Z502_ISO_DBL_SITE=UINT64_C(0x40d33d30)', defines)
        self.assertIn('Z502_ISO_DBL_OPTIONS_TBL=UINT64_C(0xa02825124)', defines)
        bad = copy.deepcopy(spec)
        bad['iso_double']['dequeue_before'] = '0xdeadbeef'
        with self.assertRaisesRegex(ValueError, 'dequeue_before mismatch'):
            bcf._z50ii_iso_double_defines(bad)
        cc = toolchain.resolve_host_cc()
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_iso_double_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_HOST_FW_VIEW=1',
                *(f'-D{d}' for d in defines),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/iso_double.c'),
                str(ROOT / 'tests/z50ii_iso_double_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_iso_double_host PASS', run.stdout)

    def test_iso_double_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_iso_double_defines(spec, data)
        self.assertEqual(len(defines), 8)
        cfg = spec['iso_double']
        for key in ('dequeue_site', 'stock_dequeue', 'stock_get', 'stock_write', 'stock_iso_allowed', 'options_fn'):
            bad = bytearray(data)
            off = int(cfg[key], 0) - BASE
            bad[off] ^= 0x01
            with self.subTest(corrupt=key), self.assertRaisesRegex(ValueError, f'{key} preimage mismatch'):
                bcf._z50ii_iso_double_defines(spec, bytes(bad))

    def test_face_dpad_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_face_dpad_defines(spec)
        self.assertIn('Z502_FACE_DPAD_SITE=UINT64_C(0x410c05c4)', defines)
        self.assertIn('Z502_FACE_DPAD_PARTS_ADDR=UINT64_C(0xa049d0ac8)', defines)
        bad = copy.deepcopy(spec)
        bad['face_dpad']['parts_addr'] = '0xa049d0ad0'
        with self.assertRaisesRegex(ValueError, 'invalid face_dpad parts_addr'):
            bcf._z50ii_face_dpad_defines(bad)
        cc = toolchain.resolve_host_cc()
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_face_dpad_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_HOST_FW_VIEW=1',
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/core'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/face_dpad.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/face_dpad.c'),
                str(ROOT / 'tests/z50ii_face_dpad_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_face_dpad_host PASS', run.stdout)

    def test_face_dpad_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_face_dpad_defines(spec, data)
        self.assertEqual(len(defines), 8)
        cfg = spec['face_dpad']
        for key in ('site', 'stock_take', 'stock_take_body', 'check_site', 'tables_load_site'):
            bad = bytearray(data)
            off = int(cfg[key], 0) - BASE
            bad[off] ^= 0x01
            with self.subTest(corrupt=key), self.assertRaisesRegex(ValueError, f'{key} preimage mismatch'):
                bcf._z50ii_face_dpad_defines(spec, bytes(bad))

    def test_spaf_route_contract_and_host(self) -> None:
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_spaf_defines(spec)
        self.assertIn('Z502_SPAF_STOCK_S1=UINT64_C(0x40e256e8)', defines)
        self.assertIn('Z502_SPAF_S2_RESUME=0x40389350', defines)
        self.assertIn('Z502_SPAF_FLAGS_MERGE_TAKEN=0x40ef7db0', defines)
        self.assertIn('Z502_SPAF_NATURALIZE_TAKEN=0x40e2b038', defines)
        self.assertIn('Z502_SPAF_NATURALIZE_RESUME=0x40e2b118', defines)
        spaf_routes = [r for r in spec['routes'] if r['symbol'].startswith('fx_z502_spaf_')]
        self.assertEqual(len(spaf_routes), 17)
        gates = (ROOT / 'src/platform/z50ii_c103/z50ii_ms_gates.S').read_text(encoding='utf-8')
        for r in spaf_routes:
            if r['link']:
                self.assertEqual(r['symbol'], 'fx_z502_spaf_s1_producer')
            else:
                self.assertIn(r['symbol'], gates)
        bad = copy.deepcopy(spec)
        bad['spaf']['s1_state_addr'] = '0x40160000'
        with self.assertRaisesRegex(ValueError, 'invalid spaf s1_state_addr'):
            bcf._z50ii_spaf_defines(bad)
        bad = copy.deepcopy(spec)
        bad['spaf']['s2_resume'] = '0x40389354'
        with self.assertRaisesRegex(ValueError, 'invalid spaf resume/taken'):
            bcf._z50ii_spaf_defines(bad)
        cc = toolchain.resolve_host_cc()
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'z50ii_spaf_host'
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-DFX_HOST_FW_VIEW=1',
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/core'),
                '-I', str(ROOT / 'src/platform/z63_c201/module_services/port_abi'),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z50ii_c103/z50ii_ms_stubs.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/spaf.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/spaf.c'),
                str(ROOT / 'tests/z50ii_spaf_host.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_spaf_host PASS', run.stdout)

    def test_spaf_matches_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        spec = z502_specs.load_z50ii_module_services_spec(ROOT)
        defines = bcf._z50ii_spaf_defines(spec, data)
        self.assertEqual(len(defines), 14)
        for r in spec['routes']:
            if r['symbol'].startswith('fx_z502_spaf_'):
                site = int(r['site'], 0)
                want = int(r['before'], 0).to_bytes(4, 'little')
                self.assertEqual(data[site - BASE:site - BASE + 4], want, r['symbol'])
        cfg = spec['spaf']
        for key in ('s1_site', 'stock_s1', 'grid_to_px', 'subject_filter',
                    'subject_mode_check', 'target_commit', 'arb_eval',
                    'arb_notify', 'arb_commit', 'flags_merge_site',
                    'flags_merge_taken', 's2_site', 's2_resume',
                    'naturalize_site', 'naturalize_taken', 'naturalize_resume'):
            bad = bytearray(data)
            off = int(cfg[key], 0) - BASE
            bad[off] ^= 0x01
            with self.subTest(corrupt=key), self.assertRaisesRegex(ValueError, f'{key} preimage mismatch'):
                bcf._z50ii_spaf_defines(spec, bytes(bad))

    def test_zh_strings_covered_by_stock_fid2_font(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        font_table = 0x42ce0df0
        fid2_va = struct.unpack_from('<Q', data, font_table - BASE + 16)[0]
        off = fid2_va - BASE
        self.assertEqual(data[off:off + 4], b'hif\x01')
        flags = struct.unpack_from('<H', data, off + 6)[0]
        cmap_off = struct.unpack_from('<I', data, off + 0x28)[0]
        hdr = off + cmap_off + (0x10 if (flags & 6) else 0)
        count = struct.unpack_from('<H', data, hdr)[0]
        cmap = set()
        for i in range(count):
            cp, _gid, span = struct.unpack_from('<HHH', data, hdr + 2 + i * 6)
            if cp == 0 and span == 0:
                continue
            cmap.update(range(cp, cp + span))
        self.assertGreater(len(cmap), 1000)

        def check_text(label: str, text: str, errors: list[str]) -> None:
            missing = sorted({ch for ch in text if ord(ch) > 127 and ord(ch) not in cmap})
            if missing:
                errors.append(f'{label}: missing {"".join(missing)!r} in {text!r}')

        errors: list[str] = []
        cat = json.loads((ROOT / 'tools/z502_static_catalog.json').read_text(encoding='utf-8'))
        for pid, entry in cat['plugins'].items():
            for field in ('title_zh', 'help_zh'):
                check_text(f'catalog.{pid}.{field}', entry.get(field, ''), errors)
        menu_txt = (ROOT / 'src/platform/z63_c201/z63_menu_text.c').read_text(encoding='utf-8')
        m_busy = re.search(r'FX_Z502_HOT_RES_BUSY_STATE.*?:\s*u"([^"]+)"\s*\)', menu_txt, re.S)
        self.assertIsNotNone(m_busy)
        check_text('z63_menu_text.c:HOT_RES_BUSY_STATE', m_busy.group(1), errors)

        plug_root = ROOT.parent / 'z502-plugins'
        if plug_root.is_dir():
            paths = sorted(list((plug_root / 'plugins').glob('*/module.c')) +
                           list((plug_root / 'common').glob('*.c')))
            for p in paths:
                src = p.read_text(encoding='utf-8')
                for line_no, line in enumerate(src.splitlines(), 1):
                    if line.lstrip().startswith(('*', '//', '/*')):
                        continue
                    for m in re.finditer(r'u"((?:[^"\\]|\\.)*)"', line):
                        val = re.sub(r'\\u([0-9a-fA-F]{4})', lambda x: chr(int(x.group(1), 16)), m.group(1))
                        check_text(f'{p.relative_to(plug_root)}:{line_no}', val, errors)
        self.assertEqual(errors, [], '\n'.join(errors))

    def test_safe_format_direct_prfile2_and_sync_unmount_contract(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is not None:
            _, data = load('z50ii-c103', fw_path)
            cf = icf.inspect_card_format('z50ii-c103', data)
            self.assertEqual(cf['unlink'], 0x402e5d2c)
            self.assertEqual(cf['sync'], 0x402e58c0)
            self.assertEqual(cf['unmount'], 0x402e5788)
            # Verify unlink/sync/unmount lock direct PrFILE2 mutex (0x40d30cdc) and NEVER call IPC 0x402e2aa0.
            for key in ('unlink', 'sync', 'unmount'):
                va = cf[key]
                self.assertTrue(icf._calls_target(data, va, 0x40d30cdc, window=0x40), key)
                self.assertFalse(icf._calls_target(data, va, 0x402e2aa0, window=0x48), key)
            # Negative check: corrupting unlink preimage must fail.
            bad = bytearray(data)
            bad[cf['unlink'] - BASE] ^= 0x01
            with self.assertRaises(ValueError):
                icf.inspect_card_format('z50ii-c103', bytes(bad))

        cc = shutil.which('cc') or shutil.which('clang')
        if not cc:
            self.skipTest('No host C compiler available')
        # Verify exFAT LFN-first preference over synthetic truncated 8.3 SFN,
        # and FAT32 CJK LFN fallback to ~1 SFN.
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_unlinked[4][256];
static int g_unlink_n = 0;
static int g_dir_idx = 0;

static void *t_alloc(uint32_t n, uint32_t f) { (void)f; return malloc(n); }
static void t_free(void *p) { free(p); }
static uint32_t t_dir_open(const char *p, int32_t *fd) {
    if (strcmp(p, "A:\\FENESTRA") == 0) { *fd = 1; return 0u; }
    if (strcmp(p, "A:\\DCIM") == 0) { *fd = 2; g_dir_idx = 0; return 0u; }
    return 0x80000010u;
}
static uint32_t t_dir_next(int32_t fd, void *e) {
    uint8_t *raw = (uint8_t *)e;
    memset(raw, 0, 0x220u);
    if (fd != 2 || g_unlink_n >= 2) return 0x80000030u;
    if (g_dir_idx == 0) {
        /* exFAT >=13-char entry: fake truncated SFN "DSC_0001.GCS" + real LFN "DSC_0001.GCSV" */
        memcpy(raw, "DSC_0001.GCS", 12u);
        const char *lfn = "DSC_0001.GCSV";
        for (size_t i = 0; lfn[i]; ++i) raw[14u + i * 2u] = (uint8_t)lfn[i];
        raw[0x20e] = 0x20u;
        ++g_dir_idx;
        return 0u;
    }
    if (g_dir_idx == 1) {
        /* FAT32 CJK LFN (>0xFF) + real ASCII ~1 SFN: must fall back to SFN */
        memcpy(raw, "TEST~1.JPG", 10u);
        raw[14u] = 0x2du; raw[15u] = 0x4eu; /* U+4E2D */
        raw[0x20e] = 0x20u;
        ++g_dir_idx;
        return 0u;
    }
    return 0x80000030u;
}
static uint32_t t_dir_close(int32_t fd) { (void)fd; return 0u; }
static uint32_t t_unlink(const char *p) {
    if (g_unlink_n < 4) strncpy(g_unlinked[g_unlink_n], p, 255u);
    ++g_unlink_n;
    return 0u;
}
static uint32_t t_rmdir(const char *p) { (void)p; return 0u; }
static uint32_t t_mkdir(const char *p) { (void)p; return 0u; }
static uint32_t t_setattr(const char *p, uint32_t a) { (void)p; (void)a; return 0u; }
int fx_port_safe_format_enabled(void) { return 1; }
char fx_port_active_drive(void) { return 'A'; }

#include "port_safe_format_glue.c"

int main(void) {
    uint32_t st = 0xdeadbeefu;
    assert(fx_card_port_safe_format("A:", &st) == 1);
    assert(st == 0u);
    assert(g_unlink_n == 2);
    assert(strcmp(g_unlinked[0], "A:\\DCIM\\DSC_0001.GCSV") == 0);
    assert(strcmp(g_unlinked[1], "A:\\DCIM\\TEST~1.JPG") == 0);
    printf("z50ii_safe_format_exfat_lfn PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            (td_path / 'card_port_generated_data.h').write_text(
                '#define FX_PORT_SF_ALLOC t_alloc\n'
                '#define FX_PORT_SF_RELEASE t_free\n'
                '#define FX_PORT_SF_DIR_OPEN t_dir_open\n'
                '#define FX_PORT_SF_DIR_NEXT t_dir_next\n'
                '#define FX_PORT_SF_DIR_CLOSE t_dir_close\n'
                '#define FX_PORT_SF_UNLINK t_unlink\n'
                '#define FX_PORT_SF_RMDIR t_rmdir\n'
                '#define FX_PORT_SF_MKDIR t_mkdir\n'
                '#define FX_PORT_SF_SETATTR t_setattr\n'
                '#define FX_PORT_SF_MEDIA_DIRS { "A:\\\\DCIM", "A:\\\\MISC" }\n'
                "#define FX_PORT_SF_BOOT_DRIVE 'A'\n",
                encoding='ascii',
            )
            (td_path / 'fenestra_port_card_shim.h').write_text(
                'extern char fx_port_active_drive(void);\n',
                encoding='ascii',
            )
            src = td_path / 'sf_test.c'
            exe = td_path / 'sf_test'
            src.write_text(harness, encoding='utf-8')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                '-I', str(td_path),
                '-I', str(ROOT / 'include'),
                '-I', str(ROOT / 'src/platform/common'),
                str(ROOT / 'src/card_safe_format.c'),
                str(ROOT / 'src/memory.c'),
                str(src), '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn('z50ii_safe_format_exfat_lfn PASS', run.stdout)


if __name__ == '__main__':
    unittest.main()
