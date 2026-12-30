"""Load, validate, and sync modular Z50II C1.03 service specs and slot registry."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
FRAGMENT_SCHEMA = "fenestra.module-service-fragment/v1"
COMBINED_SCHEMA = "fenestra.module-services-routes/v1"
REGISTRY_SCHEMA = "fenestra.service-registry/v1"
TARGET = "z50ii-c103"
VALID_STATUSES = frozenset({"active", "in_progress", "reserved", "not_applicable"})


def load_z50ii_service_registry(root: Path = ROOT) -> dict:
    """Validate and return targets/z50ii-c103-service-registry.json."""
    path = root / "targets" / "z50ii-c103-service-registry.json"
    reg = json.loads(path.read_text(encoding="utf-8"))
    if reg.get("schema") != REGISTRY_SCHEMA or reg.get("target") != TARGET:
        raise ValueError(f"invalid Z50II service registry metadata in {path}")
    max_slots = int(reg.get("max_slots", 0))
    if max_slots < 17 or max_slots > 64:
        raise ValueError(f"invalid max_slots={max_slots} in {path}")
    seen_slots: set[int] = set()
    seen_bindings: set[str] = set()
    for entry in reg.get("services", []):
        slot = int(entry["slot"])
        binding = str(entry["binding"]).strip()
        status = str(entry["status"])
        if not (1 <= slot <= max_slots):
            raise ValueError(f"service slot {slot} out of range 1..{max_slots}")
        if slot in seen_slots:
            raise ValueError(f"duplicate service slot {slot} in registry")
        if not binding or binding in seen_bindings:
            raise ValueError(f"missing or duplicate binding {binding!r} in registry")
        if status not in VALID_STATUSES:
            raise ValueError(f"unknown status {status!r} for slot {slot}")
        if "spec" in entry and entry["spec"]:
            spec_path = root / entry["spec"]
            if not spec_path.is_file():
                raise ValueError(f"missing fragment spec {entry['spec']} for slot {slot}")
        seen_slots.add(slot)
        seen_bindings.add(binding)
    return reg


def load_z50ii_module_services_spec(root: Path = ROOT) -> dict:
    """Assemble the unified Z50II module-services spec from per-service fragments.

    Falls back to targets/z50ii-c103-module-services.json only if the modular
    directory targets/z50ii_c103/services/ does not exist.
    """
    frag_dir = root / "targets" / "z50ii_c103" / "services"
    if not frag_dir.is_dir():
        return json.loads((root / "targets" / "z50ii-c103-module-services.json").read_text(encoding="utf-8"))

    frag_paths = sorted(frag_dir.glob("*.json"))
    if not frag_paths:
        raise ValueError(f"no service fragments found in {frag_dir}")

    # Deterministic order: follow registry order first, then remaining fragments alphabetically.
    registry_order: list[Path] = []
    registry_path = root / "targets" / "z50ii-c103-service-registry.json"
    if registry_path.is_file():
        reg = load_z50ii_service_registry(root)
        for entry in reg.get("services", []):
            spec_rel = entry.get("spec")
            if spec_rel:
                p = (root / spec_rel).resolve()
                if p not in registry_order:
                    registry_order.append(p)
    ordered = list(registry_order)
    for p in frag_paths:
        rp = p.resolve()
        if rp not in ordered:
            ordered.append(rp)

    routes: list[dict] = []
    seen_sites: dict[int, str] = {}
    sections: dict[str, object] = {}
    seen_services: set[str] = set()

    for path in ordered:
        frag = json.loads(path.read_text(encoding="utf-8"))
        if frag.get("schema") != FRAGMENT_SCHEMA or frag.get("target") != TARGET:
            raise ValueError(f"invalid fragment header in {path.name}")
        svc_name = str(frag.get("service", "")).strip()
        if not svc_name or svc_name in seen_services:
            raise ValueError(f"missing or duplicate service name in {path.name}")
        seen_services.add(svc_name)

        for row in frag.get("routes", []):
            site = int(row["site"], 0)
            if site in seen_sites:
                raise ValueError(
                    f"route site conflict at {site:#x}: {seen_sites[site]} vs {svc_name}"
                )
            seen_sites[site] = svc_name
            routes.append(dict(row))

        for key, value in frag.get("section", {}).items():
            if key in ("schema", "target", "routes"):
                raise ValueError(f"reserved section key {key!r} in {path.name}")
            if key in sections:
                raise ValueError(f"duplicate section key {key!r} in {path.name}")
            sections[key] = value

    combined: dict[str, object] = {
        "schema": COMBINED_SCHEMA,
        "target": TARGET,
        "routes": routes,
    }
    combined.update(sections)
    return combined


def _canonical_routes_key(spec: dict) -> dict:
    """Normalize route ordering by site address for semantic equivalence checks."""
    out = dict(spec)
    out["routes"] = sorted(spec.get("routes", []), key=lambda r: int(r["site"], 0))
    return out


def check_sync(root: Path = ROOT) -> None:
    """Verify modular fragments match targets/z50ii-c103-module-services.json."""
    load_z50ii_service_registry(root)
    assembled = load_z50ii_module_services_spec(root)
    mono_path = root / "targets" / "z50ii-c103-module-services.json"
    mono = json.loads(mono_path.read_text(encoding="utf-8"))
    if _canonical_routes_key(assembled) != _canonical_routes_key(mono):
        raise ValueError(
            "targets/z50ii-c103-module-services.json is out of sync with "
            "targets/z50ii_c103/services/*.json; run: python3 -B host/z50ii_service_specs.py --sync"
        )


def sync_monolithic(root: Path = ROOT) -> Path:
    """Regenerate targets/z50ii-c103-module-services.json from modular fragments."""
    load_z50ii_service_registry(root)
    assembled = load_z50ii_module_services_spec(root)
    mono_path = root / "targets" / "z50ii-c103-module-services.json"
    with mono_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(assembled, indent=2) + "\n")
    return mono_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify registry and fragment sync")
    parser.add_argument("--sync", action="store_true", help="regenerate combined JSON from fragments")
    args = parser.parse_args(argv)
    if args.sync:
        out = sync_monolithic(ROOT)
        print(f"synced {out.relative_to(ROOT)}")
        return 0
    check_sync(ROOT)
    reg = load_z50ii_service_registry(ROOT)
    spec = load_z50ii_module_services_spec(ROOT)
    active = sum(1 for s in reg["services"] if s["status"] == "active")
    print(
        f"z50ii service specs OK: {active} active / {len(reg['services'])} registered slots "
        f"(max {reg['max_slots']}), {len(spec['routes'])} routes"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
