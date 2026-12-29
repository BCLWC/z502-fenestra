#!/usr/bin/env python3
"""Stage the static Z50II Fenestra Web Customizer site with an optional hosted card bundle.

Copies `web/` into `--out` (default `build/web-site/`) and, when `--card-dir` or
`--card-zip` is given, populates `<out>/release/manifest.json` + binaries so visitors
on GitHub Pages / Cloudflare Pages can pick plugins and download immediately without
manually uploading a release ZIP.

Never writes binaries into the tracked `web/` source directory.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEB_SRC = ROOT / "web"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def collect_from_dir(card_dir: Path) -> dict[str, bytes]:
    fen = card_dir / "FENESTRA" if (card_dir / "FENESTRA").is_dir() else card_dir
    out: dict[str, bytes] = {}
    for p in sorted(fen.rglob("*")):
        if not p.is_file() or p.name == ".DS_Store":
            continue
        rel = p.relative_to(fen).as_posix()
        out[rel] = p.read_bytes()
    return out


def collect_from_zip(zip_path: Path) -> dict[str, bytes]:
    out: dict[str, bytes] = {}
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            parts = [p for p in info.filename.replace("\\", "/").split("/") if p]
            if not parts or parts[-1] == ".DS_Store":
                continue
            upper = [p.upper() for p in parts]
            if "FENESTRA" in upper:
                idx = upper.index("FENESTRA")
                rel = "/".join(parts[idx + 1:])
            else:
                rel = "/".join(parts)
            if rel:
                out[rel] = zf.read(info)
    return out


def normalize_loader_release(raw: object) -> dict | None:
    if isinstance(raw, list):
        rel = next((r for r in raw if isinstance(r, dict) and not r.get("draft")), None)
        if not rel:
            return None
        return normalize_loader_release(rel)
    if not isinstance(raw, dict):
        return None
    if isinstance(raw.get("assets"), list):
        tag = str(raw.get("tag_name") or "").strip()
        if not tag or raw.get("draft"):
            return None
        assets = [a for a in raw["assets"] if isinstance(a, dict)]
        z_asset = next((a for a in assets if str(a.get("name") or "").lower().endswith(".zplugin")), None)
        sha_asset = next((a for a in assets if str(a.get("name") or "").lower() == "sha256sums.txt"), None)
        return {
            "tag": tag,
            "prerelease": bool(raw.get("prerelease")),
            "html_url": str(raw.get("html_url") or ""),
            "zplugin_name": str(z_asset.get("name") or "") if z_asset else "",
            "zplugin_url": str(z_asset.get("browser_download_url") or "") if z_asset else "",
            "zplugin_size": int(z_asset.get("size") or 0) if z_asset else 0,
            "sha256_url": str(sha_asset.get("browser_download_url") or "") if sha_asset else "",
        }
    tag = str(raw.get("tag") or "").strip()
    z_url = str(raw.get("zplugin_url") or "").strip()
    if tag and z_url:
        return {
            "tag": tag,
            "prerelease": bool(raw.get("prerelease")),
            "html_url": str(raw.get("html_url") or ""),
            "zplugin_name": str(raw.get("zplugin_name") or ""),
            "zplugin_url": z_url,
            "zplugin_size": int(raw.get("zplugin_size") or 0),
            "sha256_url": str(raw.get("sha256_url") or ""),
        }
    return None


def load_loader_metadata(path: Path) -> dict | None:
    try:
        text = path.read_text(encoding="utf-8").strip()
        if not text:
            return None
        return normalize_loader_release(json.loads(text))
    except (OSError, ValueError, TypeError):
        return None


def write_release_bundle(
    files: dict[str, bytes],
    release_dir: Path,
    version: str,
    loader_meta: dict | None = None,
) -> dict:
    boot_bytes = None
    port_name = None
    port_bytes = None
    plugins: dict[str, tuple[str, bytes]] = {}

    for rel, data in sorted(files.items()):
        up = rel.upper()
        if up == "BOOT.BIN":
            boot_bytes = data
        elif up.startswith("PORTS/P_") and up.endswith(".BIN") and "/" not in up[6:]:
            port_name = rel.split("/")[-1].upper()
            port_bytes = data
        elif up.startswith("PLUGINS/") and up.endswith(".WLM") and "/" not in up[8:]:
            fname = rel.split("/")[-1]
            stem = fname[:-4].lower()
            plugins[stem] = (stem.upper() + ".WLM", data)

    if not boot_bytes or not port_bytes or not port_name:
        raise ValueError("Input bundle must contain FENESTRA/BOOT.BIN and FENESTRA/PORTS/P_*.BIN")
    if not plugins:
        raise ValueError("Input bundle contains no FENESTRA/PLUGINS/*.WLM files")

    if release_dir.exists():
        shutil.rmtree(release_dir)
    (release_dir / "ports").mkdir(parents=True, exist_ok=True)
    (release_dir / "plugins").mkdir(parents=True, exist_ok=True)

    (release_dir / "BOOT.BIN").write_bytes(boot_bytes)
    (release_dir / "ports" / port_name).write_bytes(port_bytes)

    plugin_entries = []
    for stem in sorted(plugins):
        fname, data = plugins[stem]
        (release_dir / "plugins" / fname).write_bytes(data)
        plugin_entries.append({
            "id": stem,
            "file": fname,
            "path": f"plugins/{fname}",
            "bytes": len(data),
            "sha256": sha256_bytes(data),
        })

    manifest = {
        "schema": "z502.web-release/v1",
        "version": version,
        "boot": "BOOT.BIN",
        "boot_sha256": sha256_bytes(boot_bytes),
        "port": f"ports/{port_name}",
        "port_sha256": sha256_bytes(port_bytes),
        "plugins": plugin_entries,
    }
    if loader_meta:
        manifest["loader"] = loader_meta
    (release_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    return manifest


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, default=ROOT / "build" / "web-site",
                    help="Output directory for the static web site")
    ap.add_argument("--card-dir", type=Path, default=None,
                    help="Optional staged card directory containing FENESTRA/")
    ap.add_argument("--card-zip", type=Path, default=None,
                    help="Optional release card ZIP containing FENESTRA/")
    ap.add_argument("--version", default="custom",
                    help="Version label shown in the web UI")
    ap.add_argument("--loader-json", type=Path, default=None,
                    help="Optional JSON file with latest z502-loader release metadata for fallback")
    args = ap.parse_args(argv)

    if args.card_dir and args.card_zip:
        raise SystemExit("Pass at most one of --card-dir or --card-zip")

    loader_meta = load_loader_metadata(args.loader_json.resolve()) if args.loader_json else None

    out_dir = args.out.resolve()
    if out_dir.exists():
        shutil.rmtree(out_dir)
    shutil.copytree(WEB_SRC, out_dir)

    if args.card_dir or args.card_zip:
        files = collect_from_dir(args.card_dir.resolve()) if args.card_dir else collect_from_zip(args.card_zip.resolve())
        manifest = write_release_bundle(files, out_dir / "release", args.version, loader_meta=loader_meta)
        print(
            f"Exported web customizer with hosted release [{args.version}]: "
            f"{len(manifest['plugins'])} plugins -> {out_dir}"
        )
    else:
        print(f"Exported offline-capable web customizer (no bundled binaries) -> {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
