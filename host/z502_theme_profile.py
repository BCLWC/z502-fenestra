#!/usr/bin/env python3
"""Read a local Z50II C 1.03 image and regenerate only the theme metadata.

    python3 -B host/z502_theme_profile.py --write src/platform/z50ii_c103/theme/z502_theme_profile.h
    python3 -B host/z502_theme_profile.py --check src/platform/z50ii_c103/theme/z502_theme_profile.h

Set Z50II_STOCK_EG_103 or FENESTRA_TEST_Z50II_FW, or pass --image.
Only the Python standard library is needed. No image data are exported.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import zlib

BASE = 0x40160000
SIZE = 80017781
SHA256 = "824b1cfbaca58e29351bf997eb385bc04eb84da8006074968dff5764dd7ef7a8"
EXPECTED = {
    "icon": (6677, 0x06E7335A),
    "colour": (555, 0x2C74D788),
    "gradient": (48, 0x5C53BA25),
    "font": (24, 0xF22163E5),
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


class Image:
    def __init__(self, path):
        require(path.stat().st_size == SIZE, "unexpected image size")
        self.data = path.read_bytes()
        require(hashlib.sha256(self.data).hexdigest() == SHA256, "unexpected image SHA-256")

    def view(self, at, length):
        require(BASE <= at <= BASE + SIZE - length and length >= 0, "invalid ROM span")
        return memoryview(self.data)[at - BASE:at - BASE + length]

    def word(self, at):
        return struct.unpack_from("<I", self.data, at - BASE)[0]

    def ptr(self, at):
        return struct.unpack_from("<Q", self.data, at - BASE)[0]

    def call(self, at):
        """Destination of an AArch64 direct BL at a verified call site."""
        ins = self.word(at)
        require(ins >> 26 == 0b100101, "expected BL")
        disp = ins & ((1 << 26) - 1)
        return at + 4 * (disp - (1 << 26) if disp & (1 << 25) else disp)

    def address(self, at, reg, offsets=(0, 4, 8, 12)):
        """Decode a MOVZ / MOVK chain and require all four shifts in order."""
        value = 0
        for part, off in enumerate(offsets):
            ins = self.word(at + off)
            require(ins >> 23 == (0b111100101 if part else 0b110100101)
                    and (ins >> 21) & 3 == part and ins & 31 == reg,
                    "unexpected address initializer")
            value |= ((ins >> 5) & 0xffff) << (16 * part)
        return value

    def store(self, at, base, src, width):
        """Unsigned offset of a word or doubleword STR to the UI globals."""
        ins = self.word(at)
        require(ins >> 22 == (0b1111100100 if width == 8 else 0b1011100100)
                and (ins >> 5) & 31 == base and ins & 31 == src, "unexpected UI store")
        return width * ((ins >> 10) & 0xfff)


def scan_tables(im):
    def assignment(at):
        table = im.address(at, 0)
        setter = im.call(at + 16)
        return table, im.address(setter, 8) + im.store(setter + 16, 8, 0, 8)

    icon, icon_var = assignment(0x403F7460)
    font, font_var = assignment(0x403F7304)
    sizes, size_var = assignment(0x403F7318)
    colour = im.address(im.call(0x403F7434), 0)
    gradient = im.address(im.call(0x403F743C), 0)
    after = im.address(im.call(0x403F7448), 0)
    cs, gs = im.call(0x403F7438), im.call(0x403F7444)
    palette = im.address(cs, 8)
    require(palette == im.address(gs, 8, (0, 4, 8, 16)), "different UI global blocks")
    variables = {
        "icon_var": icon_var,
        "colour_type": palette + im.store(cs + 16, 8, 31, 4),
        "colour_var": palette + im.store(cs + 20, 8, 0, 8),
        "gradient_type": palette + im.store(gs + 20, 8, 9, 4),
        "gradient_var": palette + im.store(gs + 24, 8, 0, 8),
        "font_var": font_var,
        "font_size_var": size_var,
        "font_cache": im.address(0x402F63F0, 20),
    }
    require(im.address(0x406AAE14, 8) == colour, "palette getter differs")
    require(im.address(0x40337098, 9) == icon_var, "icon getter differs")
    require(im.address(0x403373CC, 8) == font_var and im.address(0x40337404, 8) == size_var,
            "font getter differs")
    count = 0
    end = None
    while True:
        at = icon + 24 * count
        flags, size, reserved, p = struct.unpack("<IIQQ", im.view(at, 24))
        if not size:
            require(p == at and reserved == 1, "missing icon sentinel")
            break
        require(not reserved and flags in (0, 256) and size >= 33, "bad icon entry")
        require(end is None or end == p, "non-contiguous PNG storage")
        require(im.view(p, 8) == b"\x89PNG\r\n\x1a\n" and im.view(p + size - 8, 4) == b"IEND",
                "incorrect PNG boundary")
        end = p + size
        count += 1
    require(0 <= icon - end < 8, "unexpected space before icon table")
    fonts, remainder = divmod(sizes - font, 8)
    require(remainder == 0, "bad font table alignment")
    for i in range(fonts):
        start, length = im.ptr(font + i * 8), im.word(sizes + i * 4)
        require(0 < length <= 4 << 20 and im.word(start) == 0x01666968, "bad font entry")
        if i + 1 < fonts:
            require(start + length == im.ptr(font + (i + 1) * 8), "non-contiguous fonts")
    require((gradient - colour) % 4 == (after - gradient) % 16 == 0, "palette alignment")
    result = {}
    for name, address, n, stride in (
        ("icon", icon, count, 24),
        ("colour", colour, (gradient - colour) // 4, 4),
        ("gradient", gradient, (after - gradient) // 4, 4),
        ("font", font, fonts, 12),  # Adjacent pointer and size arrays.
    ):
        crc = zlib.crc32(im.view(address, stride * n))
        require((n, crc) == EXPECTED[name], "unexpected " + name + " count or CRC-32")
        result[name] = {"table": hex(address), "count": n, "crc32": f"0x{crc:08x}"}
    result["font"]["sizes"] = hex(sizes)
    return result, {name: hex(addr) for name, addr in variables.items()}


def descriptors(im):
    """Find both 80-byte descriptor arrays by their screen and auxiliary pointers."""
    def matches(at):
        return (im.word(at + 4) == 0 and 0x438F0000 <= im.ptr(at + 8) < 0x43E10000
                and 0x438F0000 <= im.ptr(at + 16) < 0x43E10000
                and 0x43DBD000 <= im.ptr(at + 64) < 0x43DC0000)

    at = 0x44A00000
    arrays = []
    while at < 0x44B00000:
        if not matches(at):
            at += 8
            continue
        start = at
        while matches(at):
            at += 80
        if at - start >= 80 * 10:
            arrays.append(range(start, at, 80))
    require([len(a) for a in arrays] == [178, 1560], "unexpected descriptor clusters")
    return arrays


def scan_layout(im):
    arrays = descriptors(im)
    desc_base = arrays[0].start & ~0xffff
    deltas, screens, places, groups = set(), {}, [], []
    # These independent registration records hold RAM addresses. Order is not
    # necessarily the ROM order. The second registration list has one null.
    for records, index, total in zip(arrays, (0x44ACA228, 0x44AA5808), (178, 1561)):
        refs = sorted(filter(None, (im.ptr(index + i * 96) for i in range(total))))
        require(len(refs) == len(records), "incorrect number of RAM references")
        deltas.update(p - at for p, at in zip(refs, records))
        empty = 0
        for desc in records:
            slot = desc + 8
            start = im.ptr(slot)
            require(start % 4 == 0 and slot % 8 == 0, "unaligned screen")
            for n in range(1024):
                at = start + n * 68
                kind = im.word(at + 4)
                if kind == 0:
                    require(not any(im.view(at, 68)), "bad screen terminator")
                    break
                require(1 <= kind & ~0x40000000 <= 43, "unknown element type")
                rects = struct.unpack("<8h", im.view(at + 24, 16))
                require(all(-1024 <= x <= 2047 for x in rects), "bad rectangle")
            else:
                raise ValueError("unterminated screen")
            if not n:
                empty += 1
                continue
            require(n == screens.setdefault(start, n), "inconsistent shared screen")
            places.append(((slot - desc_base) // 8, start))
        groups.append({"descriptors": hex(records.start), "rows": len(records),
                       "references": hex(index), "reference_rows": total, "empty": empty})
    require(deltas == {0x9BDE52000}, "RAM mapping mismatch")
    require((len(screens), len(places)) == (1610, 1728), "unexpected layout counts")
    ordered = sorted(screens.items())
    require(all(p + (n + 1) * 68 <= q for (p, n), (q, _) in zip(ordered, ordered[1:])),
            "overlapping screen data")
    ids = {p: i for i, (p, _) in enumerate(ordered)}
    require(all(0 <= v < 65536 for v, _ in places) and len({v for v, _ in places}) == len(places),
            "duplicate or out-of-range place")
    meta = {"base": hex(desc_base), "ram_delta": hex(deltas.pop()), "screens": len(screens),
            "places": len(places), "elements": sum(screens.values()), "groups": groups}
    return ordered, sorted((v, ids[p]) for v, p in places), meta


def header(tables, screens, places):
    def rows(items, width, fmt):
        return ["".join(fmt.format(*it) for it in items[i:i + width])
                for i in range(0, len(items), width)]

    lines = [
        "/* Z50II C 1.03. Generated with z502_theme_profile.py. */",
        "#ifndef FENESTRA_Z502_THEME_PROFILE_H",
        "#define FENESTRA_Z502_THEME_PROFILE_H",
        "#include <stdint.h>",
        *[f"#define THEME_{key.upper()}_CRC UINT32_C({info['crc32']})"
          for key, info in tables.items()],
        f"#define THEME_SCREENS {len(screens)}u",
        f"#define THEME_PLACES {len(places)}u",
        "static const struct { uint32_t at, elements; } theme_screen[THEME_SCREENS] = {",
        *rows(screens, 6, "{{0x{:08x}u,{}u}},"),
        "};",
        "static const struct { uint16_t at, screen; } theme_place[THEME_PLACES] = {",
        *rows(places, 8, "{{{}u,{}u}},"),
        "};",
        "#endif",
    ]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=os.getenv("FENESTRA_TEST_Z50II_FW")
                        or os.getenv("Z50II_STOCK_EG_103"))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--write", type=Path, metavar="HEADER")
    mode.add_argument("--check", type=Path, metavar="HEADER")
    args = parser.parse_args()
    if not args.image:
        parser.error("set Z50II_STOCK_EG_103 or pass --image")
    image = Image(args.image)
    tables, variables = scan_tables(image)
    screens, places, layout = scan_layout(image)
    profile = header(tables, screens, places)
    if args.check:
        require(args.check.read_text(encoding="ascii") == profile, "header mismatch")
    if args.write:
        require(not (args.write.exists() and args.write.samefile(args.image))
                and args.write.suffix == ".h", "expected a separate .h output")
        args.write.write_bytes(profile.encode("ascii"))
    print(json.dumps({"target": "z50ii-c103", "image_sha256": SHA256, "tables": tables,
                      "variables": variables, "layout": layout,
                      "header_sha256": hashlib.sha256(profile.encode("ascii")).hexdigest(),
                      "header_checked": bool(args.check)}, indent=2))


if __name__ == "__main__":
    main()
