"""Build the Fenestra boot package: all .wlm files concatenated into one read.

The package is only a cache. Each entry is the byte-exact source .wlm, so the
camera-side loader verifies the same embedded body SHA-256 it checks when it
loads a single file, and falls back to per-file loading whenever the package
does not match what is on the card.

Usage: python -B tools/make-boot-package.py --dir <FENESTRA dir> [--first a,b]
       [--identity <64-hex> | --port <P_*.BIN>]
"""
import argparse
import hashlib
import json
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))

MAGIC = b"FXBPKG01"
MAGIC_V2 = b"FXBPKG02"
MENU_MAGIC = b"FXMC01\x00\x00"
MENU_MAGIC_V2 = b"FXMC02\x00\x00"
MENU_VERSION = 1
MENU_HEADER = 24
MENU_ENTRY = 384
HEADER = 128
ENTRY = 128
NAME = 32
FLAG_MTIME = 1
FLAG_MENU_CACHE = 4
MENU_FLAG_HAS_MENU = 1
MENU_FLAG_ALWAYS_KEEP = 2
MTIME_NONE = 0
MTIME_UNIX_S = 1
MTIME_FAT_DOS = 2
TRIGGER_BOOT = 0
TRIGGER_ON_DEMAND = 1
NAME_OK = set("abcdefghijklmnopqrstuvwxyz0123456789_-.")

PLACE_MAP = {
    "cat_photo": 1, "photo": 1,
    "cat_video": 2, "video": 2,
    "cat_focus": 3, "focus": 3,
    "cat_system": 4, "system": 4,
    "own_page": 5,
    "native_setup": 6, "setup": 6,
    "native_video_nraw": 7,
    "native_video_extra": 8,
    "native_video_file": 9,
    "native_video_tone": 10,
    "native_monitor_assist": 11,
    "native_sound_row": 13,
    "cat_assist": 18, "assist": 18,
    "cat_debug": 19, "debug": 19,
}
STATIC_PLACES = {1, 2, 3, 4, 18, 19}
DEFAULT_CATALOG = Path(__file__).resolve().with_name("z502_static_catalog.json")


def _enc_ascii(text, size):
    raw = (text or "").encode("ascii", errors="strict")
    if len(raw) >= size:
        raise ValueError(f"ascii field too long ({len(raw)} >= {size}): {text!r}")
    return raw.ljust(size, b"\x00")


def _enc_u16(text, units):
    raw = (text or "").encode("utf-16-le")
    max_bytes = (units - 1) * 2
    if len(raw) > max_bytes:
        raw = raw[:max_bytes]
    return raw.ljust(units * 2, b"\x00")


def build_menu_cache(entries, *, static_gates=False):
    """Encode list of manifest dicts into an FXMC01 (or FXMC02 when static_gates) blob.

    Each entry dict: {mod_id, feature_id, always_keep?, trigger?, menu?: {id, place, order,
    title_zh, title_en, help_zh?, help_en?}}.
    """
    if len(entries) > 64:
        raise ValueError("too many menu cache entries (limit 64)")
    body = bytearray()
    for e in entries:
        mod_id = str(e["mod_id"]).lower()
        feature_id = str(e.get("feature_id") or "")
        menu = e.get("menu")
        flags = MENU_FLAG_ALWAYS_KEEP if e.get("always_keep") else 0
        row_id = ""
        place = 0
        order = 0
        title_zh = title_en = help_zh = help_en = ""
        if isinstance(menu, dict) and menu.get("id") and menu.get("place"):
            raw_place = menu["place"]
            if isinstance(raw_place, int):
                place = raw_place
            else:
                place = PLACE_MAP.get(str(raw_place).lower(), 0)
            if place:
                flags |= MENU_FLAG_HAS_MENU
                row_id = str(menu["id"])
                order = int(menu.get("order", 0))
                title_zh = str(menu.get("title_zh") or "")
                title_en = str(menu.get("title_en") or title_zh)
                help_zh = str(menu.get("help_zh") or "")
                help_en = str(menu.get("help_en") or "")
        rec = bytearray(MENU_ENTRY)
        rec[0:16] = _enc_ascii(mod_id, 16)
        rec[16:48] = _enc_ascii(feature_id, 32)
        rec[48:80] = _enc_ascii(row_id, 32)
        struct.pack_into("<IiI", rec, 80, place, order, flags)
        rec[92:140] = _enc_u16(title_zh, 24)
        rec[140:188] = _enc_u16(title_en, 24)
        rec[188:284] = _enc_u16(help_zh, 48)
        rec[284:380] = _enc_u16(help_en, 48)
        if static_gates:
            struct.pack_into("<I", rec, 380, int(e.get("trigger", 0)))
        body += rec
    crc = zlib.crc32(body) & 0xFFFFFFFF
    magic, version = (MENU_MAGIC_V2, 2) if static_gates else (MENU_MAGIC, MENU_VERSION)
    hdr = magic + struct.pack("<IIII", version, len(entries), 0, crc)
    return hdr + bytes(body)


def collect_menu_entries(directory, wlm_names):
    """Read *.manifest.json matching on-card .wlm files (even if excluded from payload)."""
    out = []
    for name in sorted(wlm_names):
        manifest_path = directory / f"{name}.manifest.json"
        if not manifest_path.is_file():
            continue
        try:
            doc = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError):
            continue
        fid = doc.get("feature_id") or ""
        always_keep = bool(doc.get("always_keep", False))
        menu = doc.get("menu")
        if not fid and not menu and not always_keep:
            continue
        out.append({
            "mod_id": name,
            "feature_id": fid,
            "always_keep": always_keep,
            "menu": menu,
        })
    return out


def _validate_static_row(stem, feature_id, row_id, place, order, title_zh, title_en, help_zh, help_en, *,
                         always_keep=False, trigger=0):
    if not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,7}", stem):
        raise ValueError(f"invalid FAT32 stem: {stem!r}")
    if not isinstance(feature_id, str) or not re.fullmatch(r"[a-z0-9][a-z0-9._-]{0,30}", feature_id):
        raise ValueError(f"{stem}: invalid feature_id {feature_id!r}")
    if not isinstance(row_id, str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,30}", row_id):
        raise ValueError(f"{stem}: invalid menu row id {row_id!r}")
    if isinstance(place, str):
        place = PLACE_MAP.get(place.lower())
    if type(place) is not int or place not in STATIC_PLACES:
        raise ValueError(f"{stem}: invalid static category place {place!r}")
    if type(order) is not int or not -(1 << 31) <= order < (1 << 31):
        raise ValueError(f"{stem}: invalid menu order {order!r}")
    for key, text, units, req in (
        ("title_zh", title_zh, 23, True),
        ("title_en", title_en, 23, True),
        ("help_zh", help_zh or "", 47, False),
        ("help_en", help_en or "", 47, False),
    ):
        if (not isinstance(text, str) or (req and not text.strip()) or re.search(r"[\x00-\x1f]", text)
                or len(text.encode("utf-16-le")) > 2 * units):
            raise ValueError(f"{stem}: invalid {key} {text!r}")
    return {
        "mod_id": stem,
        "feature_id": feature_id,
        "always_keep": bool(always_keep),
        "trigger": int(trigger),
        "menu": {
            "id": row_id,
            "place": place,
            "order": order,
            "title_zh": title_zh,
            "title_en": title_en,
            "help_zh": help_zh or "",
            "help_en": help_en or "",
        },
    }


def _static_entry_from_manifest(stem, doc, data, *, on_demand=False):
    from module_header import PORTABLE_IDENTITY, validate_package
    from module_manifest import validate_manifest

    meta = validate_manifest(doc)
    if (meta["target"] != "portable" or doc.get("portable") is not True or doc.get("entry_abi") != 1):
        raise ValueError("expected a portable EL0 module")
    if meta["bytes"] != len(data) or meta["sha256"] != hashlib.sha256(data).hexdigest():
        raise ValueError("WLM size or SHA-256 mismatch")
    header = validate_package(data, PORTABLE_IDENTITY)
    if (header["required"], header["optional"]) != (meta["required_capabilities"], meta["optional_capabilities"]):
        raise ValueError("WLM capability mismatch")
    menu = doc.get("menu")
    if not isinstance(menu, dict):
        raise ValueError("missing menu block")
    switch = doc.get("switch") if isinstance(doc.get("switch"), dict) else {}
    ext = (doc.get("menus") or {}).get("extensions_switch") if isinstance(doc.get("menus"), dict) else {}
    row_id = switch.get("id") or menu.get("id")
    place = (ext.get("place") if isinstance(ext, dict) else None) or menu.get("place")
    order = menu.get("order", 0)
    title_zh = menu.get("title_zh") or doc.get("name_zh")
    title_en = menu.get("title_en") or doc.get("name_en") or title_zh
    help_zh = menu.get("help_zh") or ""
    help_en = menu.get("help_en") or ""
    trig = TRIGGER_ON_DEMAND if on_demand else TRIGGER_BOOT
    return _validate_static_row(stem, meta["feature_id"], row_id, place, order,
                                title_zh, title_en, help_zh, help_en,
                                always_keep=doc.get("always_keep", False), trigger=trig)


def build_static_directory(directory, files, *, catalog=None, on_demand=False):
    from module_header import PORTABLE_IDENTITY, validate_package

    cat_map = {}
    if catalog is not None:
        raw_cat = json.loads(Path(catalog).read_text(encoding="utf-8-sig"))
        cat_map = raw_cat.get("plugins", raw_cat)
    entries = []
    seen = set()
    for stem, data in files:
        mpath = directory / f"{stem}.manifest.json" if directory is not None else None
        if mpath is not None and mpath.is_file():
            doc = json.loads(mpath.read_text(encoding="utf-8-sig"))
            entry = _static_entry_from_manifest(stem, doc, data, on_demand=on_demand)
        elif stem in cat_map:
            validate_package(data, PORTABLE_IDENTITY)
            c = cat_map[stem]
            trig = TRIGGER_ON_DEMAND if on_demand else TRIGGER_BOOT
            entry = _validate_static_row(
                stem, c["feature_id"], c["id"], c["place"], c.get("order", 0),
                c["title_zh"], c.get("title_en") or c["title_zh"],
                c.get("help_zh", ""), c.get("help_en", ""),
                always_keep=c.get("always_keep", False), trigger=trig,
            )
        else:
            raise ValueError(f"{stem}: missing {stem}.manifest.json and not found in catalog")
        for field, value in (("feature_id", entry["feature_id"]), ("menu.id", entry["menu"]["id"])):
            if (field, value) in seen:
                raise ValueError(f"{stem}: duplicate {field} {value!r}")
            seen.add((field, value))
        entries.append(entry)
    return build_menu_cache(entries, static_gates=True)


def identity_of(wlm):
    """Fallback target identity from a .wlm header (bytes 24..56)."""
    if len(wlm) < 56:
        raise ValueError("module smaller than header")
    return wlm[24:56]


def port_identity(port_path):
    """Read target application identity (bytes 16..48) from an FNP1 port binary."""
    data = Path(port_path).read_bytes()
    if len(data) < 48 or data[:4] != b"FNP1":
        raise ValueError(f"not a valid card port image: {port_path}")
    return data[16:48]


def build(files, identity=None, mtimes=None, mtime_kind=MTIME_NONE, menu_blob=None, *,
          static_dir=None, catalog=None, on_demand=False):
    """Return (bytes, identity). files: ordered [(name, data)].

    identity: 32-byte target firmware identity expected by the runtime platform
    (for portable modules this differs from wlm[24:56]). When omitted, requires
    all modules to share the same wlm[24:56].
    mtimes: optional dict {name: int} used only when mtime_kind != MTIME_NONE.
    menu_blob: optional FXMC01 bytes appended after payloads and covered by digest.
    static_dir / catalog: opt in to FXBPKG02 with front FXMC02 static menu directory.
    """
    if not files:
        raise ValueError("no modules")
    if len(files) > 64:
        raise ValueError("too many modules (limit 64)")
    if mtime_kind not in (MTIME_NONE, MTIME_UNIX_S, MTIME_FAT_DOS):
        raise ValueError(f"unsupported mtime_kind: {mtime_kind}")
    static = static_dir is not None or catalog is not None
    if on_demand and not static:
        raise ValueError("--on-demand requires --static-gates")
    if static:
        from module_header import PORTABLE_IDENTITY
        if identity is None or identity == PORTABLE_IDENTITY:
            raise ValueError("--static-gates needs an application identity via --port or --identity")
        if menu_blob is not None or mtimes is not None or mtime_kind != MTIME_NONE:
            raise ValueError("static gates cannot use a legacy menu or mtimes")
        menu_blob = build_static_directory(static_dir, files, catalog=catalog, on_demand=on_demand)
    if identity is None:
        identities = {identity_of(data) for _, data in files}
        if len(identities) != 1:
            raise ValueError("modules target different firmware identities")
        identity = identities.pop()
    else:
        identity = bytes(identity)
        if len(identity) != 32:
            raise ValueError("identity must be 32 bytes")
    table = b""
    payload = b""
    offset = HEADER + ENTRY * len(files)
    if static:
        offset += len(menu_blob)
    names = set()
    for name, data in files:
        if not name or len(name) >= NAME or not set(name) <= NAME_OK:
            raise ValueError(f"unsupported module name: {name!r}")
        if name in names:
            raise ValueError(f"duplicate module name: {name}")
        names.add(name)
        if not data:
            raise ValueError(f"empty module: {name}")
        flags = 0
        kind = MTIME_NONE
        mtime = 0
        if mtime_kind != MTIME_NONE and mtimes and name in mtimes and mtimes[name] > 0:
            flags = FLAG_MTIME
            kind = mtime_kind
            mtime = int(mtimes[name]) & 0xFFFFFFFFFFFFFFFF
        entry = name.encode("ascii").ljust(NAME, b"\0")
        entry += struct.pack("<IIIIQ", offset, len(data), flags, kind, mtime)
        entry += b"\0" * 8
        entry += hashlib.sha256(data).digest()
        entry = entry.ljust(ENTRY, b"\0")
        table += entry
        padded = data + b"\0" * (-len(data) % 4)
        payload += padded
        offset += len(padded)
    flags_hdr = 0
    menu_offset = 0
    menu_bytes = 0
    if menu_blob:
        if len(menu_blob) < MENU_HEADER:
            raise ValueError("menu_blob too short")
        flags_hdr |= FLAG_MENU_CACHE
        menu_bytes = len(menu_blob)
    if static:
        magic, version = MAGIC_V2, 2
        menu_offset = HEADER + len(table)
        covered = table + menu_blob
        body = covered + payload
        if HEADER + len(body) > 4 * 1024 * 1024:
            raise ValueError("static package exceeds Port limit (4 MiB)")
    else:
        magic, version = MAGIC, 1
        menu_offset = HEADER + len(table) + len(payload) if menu_blob else 0
        covered = body = table + payload + (menu_blob or b"")
    header = magic
    header += struct.pack("<IIIIIIII", version, HEADER, len(files), ENTRY, len(table),
                          HEADER + len(body), flags_hdr, 0)
    header += identity + hashlib.sha256(covered).digest()
    header += struct.pack("<QIII", 0, 0, menu_offset, menu_bytes)
    header = header.ljust(HEADER, b"\0")
    return header + body, identity


def order(names, first):
    """Deterministic order: `first` names lead, the rest sort by name."""
    lead = []
    for n in first:
        n = n.strip().lower()
        if n and n in names and n not in lead:
            lead.append(n)
    return lead + sorted(n for n in names if n not in lead)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", required=True, type=Path, help="FENESTRA directory holding .wlm files")
    parser.add_argument("--first", default="cfgmenu,dbgbrdg",
                        help="comma-separated module names loaded first")
    parser.add_argument("--identity", help="32-byte target firmware identity as 64 hex chars")
    parser.add_argument("--port", type=Path, help="card port binary (PORTS/P_*.BIN) supplying target identity")
    parser.add_argument("--mtime-kind", choices=("none", "unix"), default="none",
                        help="optional mtime encoding (default none until target dirent encoding is confirmed)")
    parser.add_argument("--out", type=Path, help="output file (default <dir>/BOOTPKG.BIN)")
    parser.add_argument("--exclude", default="",
                        help="comma-separated module names omitted from payload (kept in menu cache)")
    parser.add_argument("--no-menu-cache", action="store_true",
                        help="omit FXMC01 menu declaration cache section")
    parser.add_argument("--static-gates", action="store_true",
                        help="build FXBPKG02 with front FXMC02 static menu catalog for selective loading")
    parser.add_argument("--on-demand", action="store_true",
                        help="mark static entries as on-demand (requires --static-gates)")
    parser.add_argument("--catalog", type=Path,
                        help="optional static menu catalog JSON (default tools/z502_static_catalog.json)")
    args = parser.parse_args()
    if args.on_demand and not args.static_gates:
        parser.error("--on-demand requires --static-gates")
    if args.static_gates and (args.exclude or args.no_menu_cache or args.mtime_kind != "none"):
        parser.error("--static-gates forbids --exclude, --no-menu-cache and --mtime-kind")
    directory = args.dir.resolve()
    paths = sorted(p for p in directory.iterdir() if p.is_file() and p.suffix.lower() == ".wlm")
    if not paths:
        raise SystemExit(f"no .wlm files under {directory}")
    identity = None
    if args.identity:
        identity = bytes.fromhex(args.identity)
    elif args.port:
        identity = port_identity(args.port)
    else:
        ports_dir = directory / "PORTS"
        if ports_dir.is_dir():
            candidates = sorted(ports_dir.glob("P_*.BIN"))
            if len(candidates) == 1:
                identity = port_identity(candidates[0])
    by_name = {p.stem.lower(): p for p in paths}
    excluded = {n.strip().lower() for n in args.exclude.split(",") if n.strip()}
    included = [n for n in by_name if n not in excluded]
    ordered = order(included, args.first.split(","))
    files = [(n, by_name[n].read_bytes()) for n in ordered]
    mtimes = None
    kind = MTIME_NONE
    if args.mtime_kind == "unix":
        kind = MTIME_UNIX_S
        mtimes = {n: int(by_name[n].stat().st_mtime) for n in ordered}
    menu_blob = None
    menu_count = 0
    catalog_path = None
    if args.static_gates:
        menu_count = len(files)
        catalog_path = args.catalog if args.catalog else (DEFAULT_CATALOG if DEFAULT_CATALOG.is_file() else None)
    elif not args.no_menu_cache:
        mentries = collect_menu_entries(directory, list(by_name))
        if mentries:
            menu_blob = build_menu_cache(mentries)
            menu_count = len(mentries)
    image, used_id = build(files, identity=identity, mtimes=mtimes, mtime_kind=kind,
                           menu_blob=menu_blob,
                           static_dir=directory if args.static_gates else None,
                           catalog=catalog_path, on_demand=args.on_demand)
    out = args.out or directory / "BOOTPKG.BIN"
    tmp = out.with_suffix(".TMP")
    tmp.write_bytes(image)
    tmp.replace(out)
    ver = "FXBPKG02" if args.static_gates else "FXBPKG01"
    print(f"boot package ({ver}): {len(files)} modules, {menu_count} menu-cache, {len(image)} bytes, id={used_id.hex()[:16]} -> {out.name}")


if __name__ == "__main__":
    main()
