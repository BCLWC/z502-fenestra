"""Z50II C 1.03 layout and table checks, with optional local image validation."""
from __future__ import annotations

import os
from pathlib import Path
import re
import sys
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))
import z502_theme_profile as profile  # noqa: E402

HEADER = ROOT / 'src/platform/z50ii_c103/theme/z502_theme_profile.h'
IMAGE = os.getenv('FENESTRA_TEST_Z50II_FW') or os.getenv('Z50II_STOCK_EG_103')


def read_header():
    text = HEADER.read_text(encoding='ascii')
    screens = [(int(p, 16), int(n)) for p, n in re.findall(r'\{0x([0-9a-f]+)u,(\d+)u\}', text)]
    places = [(int(p), int(i)) for p, i in re.findall(r'\{(\d+)u,(\d+)u\}', text)]
    return text, screens, places


class Z502ThemeHeaderTests(unittest.TestCase):
    def test_binary_search_and_index_integrity(self):
        text, screens, places = read_header()
        self.assertEqual(len(screens), 1610)
        self.assertEqual(len(places), 1728)
        self.assertEqual(sum(n for _, n in screens), 20291)
        for key, rows in [('SCREENS', screens), ('PLACES', places)]:
            self.assertIn(f'#define THEME_{key} {len(rows)}u', text)
            offsets = [p for p, _ in rows]
            self.assertEqual(offsets, sorted(set(offsets)))
        self.assertTrue(all(n and p % 4 == 0 for p, n in screens))
        self.assertTrue(all(a + (n + 1) * 68 <= b
                            for (a, n), (b, _) in zip(screens, screens[1:])))
        self.assertTrue(all(0 <= p <= 65535 for p, _ in places))
        self.assertEqual({i for _, i in places}, set(range(len(screens))))
        self.assertEqual(0x44A50000 + places[0][0] * 8, 0x44A5FD88)
        self.assertEqual(0x44A50000 + places[-1][0] * 8, 0x44A84DF0)

    def test_crc_definitions(self):
        text = HEADER.read_text(encoding='ascii')
        for name, (_, crc) in profile.EXPECTED.items():
            self.assertIn(f'#define THEME_{name.upper()}_CRC UINT32_C(0x{crc:08x})', text)

    def test_reject_non_image(self):
        with self.assertRaisesRegex(ValueError, 'unexpected image size'):
            profile.Image(HEADER)


@unittest.skipUnless(IMAGE, 'set FENESTRA_TEST_Z50II_FW or Z50II_STOCK_EG_103')
class Z502ThemeImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.im = profile.Image(Path(IMAGE))

    def test_rebuild_profile(self):
        tables, variables = profile.scan_tables(self.im)
        screens, places, layout = profile.scan_layout(self.im)
        self.assertEqual(profile.header(tables, screens, places), HEADER.read_text(encoding='ascii'))
        self.assertEqual(layout['base'], '0x44a50000')
        self.assertEqual(layout['ram_delta'], '0x9bde52000')
        self.assertEqual([g['empty'] for g in layout['groups']], [8, 2])
        self.assertEqual(variables, dict(
            icon_var='0xa03036de0', colour_type='0xa03036df0', colour_var='0xa03036df8',
            gradient_type='0xa03036e20', gradient_var='0xa03036e28',
            font_var='0xa03036e78', font_size_var='0xa03036e80', font_cache='0xa02f98248'))

    def test_crc_ranges_used_by_theme_core(self):
        for at, size, expected in (
            (0x43188E30, 6677 * 24, 0x06E7335A),
            (0x438CCEE0, 555 * 4, 0x2C74D788),
            (0x438CD78C, 48 * 4, 0x5C53BA25),
        ):
            self.assertEqual(zlib.crc32(self.im.view(at, size)), expected)
        crc = zlib.crc32(self.im.view(0x42CE0DF0, 24 * 8))
        self.assertEqual(zlib.crc32(self.im.view(0x42CE0EB0, 24 * 4), crc), 0xF22163E5)

    def test_every_place_matches_a_nonempty_screen(self):
        _, screens, places = read_header()
        for offset, index in places:
            start, n = screens[index]
            self.assertEqual(self.im.ptr(0x44A50000 + 8 * offset), start)
            self.assertTrue(all(self.im.word(start + i * 68 + 4) for i in range(n)))
            self.assertFalse(any(self.im.view(start + n * 68, 68)))

    def test_reject_bad_palette(self):
        # Substitute only what the scanner sees. No writes to the provided image.
        original = self.im.view

        def changed(at, size):
            values = original(at, size)
            if at == 0x438CCEE0:
                values = bytearray(values)
                values[0] ^= 1
            return values

        with patch.object(self.im, 'view', changed), self.assertRaisesRegex(ValueError, 'colour'):
            profile.scan_tables(self.im)

    def test_reject_bad_registration_pointer(self):
        original = self.im.ptr

        def changed(at):
            return original(at) + (16 if at == 0x44ACA228 else 0)

        with patch.object(self.im, 'ptr', changed), self.assertRaisesRegex(ValueError, 'RAM mapping'):
            profile.scan_layout(self.im)


if __name__ == '__main__':
    unittest.main()
