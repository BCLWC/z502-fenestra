"""Allow one primary photo call on Z50II C1.03. Keep previews and retries out."""
from zlib import crc32

BASE = 0x40160000
SITE, BEFORE, STOCK = 0x40e79e2c, 0x94000055, 0x40e79f80
GATE = 'fx_z502_photo_finish_gate'
FIELDS = dict(stock=STOCK, drive=0xa03ce79fc, mode=0xa03ce7a48,
              valid=0xa02f5fdc8, posture=0xa02f5fe70, alias=0x400000000,
              ext=0x840000000, ext_end=0x900000000, buffer=0xa07400000, buffer_end=0xa40000000,
              rtc_tz=0xa03035e74, rtc_dst=0xa03035e76, rtc_active=0xa03035e78, rtc_sec=0xa03035e80)
# Context of the call, its destination, drive state, release mapping, posture, buffer windows, and RTC getter.
CONTEXT = (
    (0x40e79d34, 0x40e79e7c, 0x3d72e44b),
    (0x40e79f80, 0x40e7a020, 0x276f0d03),
    (0x40f6241c, 0x40f62c28, 0xc0dcd53e),
    (0x43fb5650, 0x43fb5750, 0x27c778bd),
    (0x40c8bc4c, 0x40c8bc80, 0x66d216c4),
    (0x44d5ef30, 0x44d5f1c8, 0xad19e535),
    (0x40cc9cec, 0x40cc9e3c, 0xa4bce81d),
)


def photo_finish_defines(spec, original=None):
    if spec.get('photo_finish') != {k: hex(v) for k, v in FIELDS.items()}:
        raise ValueError('invalid Z50II photo finish settings')
    routes = [r for r in spec['routes'] if r['symbol'].startswith('fx_z502_photo_') or int(r['site'], 0) == SITE]
    if routes != [dict(site=hex(SITE), before=hex(BEFORE), link=True, symbol=GATE)]:
        raise ValueError('invalid Z50II photo finish route')
    if original is not None:
        for start, end, check in CONTEXT:
            if end - BASE > len(original) or crc32(original[start - BASE:end - BASE]) != check:
                raise ValueError(f'photo finish preimage mismatch near {start:#x}')
    values = dict(FIELDS, site=SITE, before=BEFORE)
    return ['FX_Z502_PHOTO_FINISH=1'] + [f'Z502_PHOTO_{k.upper()}={v:#x}' for k, v in values.items()]
