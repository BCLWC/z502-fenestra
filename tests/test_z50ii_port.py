"""Clean-room Nikon Z50II C1.03 port contract and firmware inspector tests."""
from __future__ import annotations

import json
import os
from pathlib import Path
import struct
import sys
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


def _z50ii_fw_path() -> Path | None:
    env = os.environ.get('FENESTRA_TEST_Z50II_FW') or os.environ.get('Z50II_STOCK_EG_103')
    if not env:
        return None
    p = Path(env)
    return p if p.is_file() else None


class Z50IIPortContractTests(unittest.TestCase):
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
            'CARD_UNLINK': 0x402e2fbc,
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
        self.assertEqual(len(files), 9)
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
        self.assertCountEqual([int(row['site'], 0) for row in spec['routes']], expected.keys())
        gates = (ROOT / 'src/platform/z50ii_c103/z50ii_ms_gates.S').read_text(encoding='utf-8')
        for row in spec['routes']:
            site = int(row['site'], 0)
            self.assertEqual(row['symbol'], expected[site])
            self.assertIn(f"{row['symbol']}:", gates)
            self.assertFalse(row['link'])

    def test_module_service_routes_match_stock_firmware(self) -> None:
        fw_path = _z50ii_fw_path()
        if fw_path is None:
            self.skipTest('Nikon Z50II C1.03 firmware image not available locally')
        _, data = load('z50ii-c103', fw_path)
        routes = bcf._load_module_service_routes('z50ii-c103', data)
        self.assertEqual(len(routes), 3)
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


if __name__ == '__main__':
    unittest.main()
