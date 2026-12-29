"""Checked C 1.03 drawing contract. Reject substitutions, including a second palette getter."""
from struct import unpack_from
from zlib import crc32

from z502_theme_profile import BASE, EXPECTED

# A site, the entry instruction and whether this is a call or an entry replacement.
# This firmware has a palette *initializer* at COLOUR+24. Leave it untouched.
SITES = {
    'draw':   (0x402f8d28, 0xd106c3ff, False),
    'colour': (0x406aae14, 0xd299dc08, False),
    'box':    (0x4032e368, 0xd10103ff, False),
    'erase':  (0x40333a44, 0xa9437bf3, False),
    'tile0':  (0x40329d40, 0x94003539, True),
    'tile1':  (0x40329d90, 0x94003525, True),
}
ADDRESSES = {
    'icon_var': 0xa03036de0, 'icon_table': 0x43188e30,
    'colour_type': 0xa03036df0, 'colour_var': 0xa03036df8, 'colour_table': 0x438ccee0,
    'gradient_type': 0xa03036e20, 'gradient_var': 0xa03036e28, 'gradient_table': 0x438cd78c,
    'font_var': 0xa03036e78, 'font_size_var': 0xa03036e80, 'font_table': 0x42ce0df0,
    'font_sizes': 0x42ce0eb0, 'font_cache': 0xa02f98248, 'icon_lock': 0xa02f98730,
    'descriptors': 0x44a50000, 'descriptors_ram': 0x9bde52000,
    'lock': 0x40d30cdc, 'unlock': 0x40d30c88, 'flush': 0x402fa288,
    'draw_icon': 0x402f8d28, 'colour_fn': 0x40337224,
}


def ui_theme_defines(spec, original=None):
    if spec.get('ui_theme') != {k: hex(v) for k, v in ADDRESSES.items()}:
        raise ValueError('invalid Z50II UI theme addresses')
    routes = [row for row in spec['routes'] if row['symbol'].startswith('fx_z502_theme_')]
    if len(routes) != len(SITES):
        raise ValueError('unexpected UI theme route count')
    values = dict(ADDRESSES)
    for name, (site, word, link) in SITES.items():
        symbol = 'fx_z502_theme_' + ('tile' if link else name) + '_gate'
        expected = {'site': hex(site), 'before': hex(word), 'symbol': symbol, 'link': link}
        if routes.count(expected) != 1:
            raise ValueError('invalid UI theme route ' + name)
        if original is not None and (site + 4 - BASE > len(original) or
                                    unpack_from('<I', original, site - BASE)[0] != word):
            raise ValueError(f'UI theme preimage mismatch at {site:#x}')
        values[name + '_site'] = site
        values[name + '_stock'] = word
        if name in ('draw', 'box', 'erase'):
            values[name + '_resume'] = site + 4
    for key, stride in (('icon', 24), ('colour', 4), ('gradient', 4), ('font', 8)):
        count, expected_crc = EXPECTED[key]
        values[key + '_count'] = count
        if original is not None:
            start = ADDRESSES[key + '_table'] - BASE
            actual = crc32(original[start:start + stride * count])
            if key == 'font':
                start = ADDRESSES['font_sizes'] - BASE
                actual = crc32(original[start:start + 4 * count], actual)
            if actual != expected_crc:
                raise ValueError('UI theme table CRC mismatch for ' + key)
    return ['FX_Z502_UI_THEME=1'] + ['Z502_THEME_' + k.upper() + '=' + hex(v) for k, v in values.items()]
