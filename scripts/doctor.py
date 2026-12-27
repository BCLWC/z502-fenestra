#!/usr/bin/env python3
"""Environment and repository health check for Nikon Z50II C1.03 Fenestra contributors."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))

import toolchain  # noqa: E402
import z50ii_service_specs as specs  # noqa: E402


def _status(tag: str, label: str, detail: str) -> None:
    print(f"[{tag:4s}] {label}: {detail}")


def _smoke_host_cc(cc: str) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="fx-doctor-") as td:
        src = Path(td) / "probe.c"
        out = Path(td) / "probe"
        src.write_text("#include <assert.h>\n#include <stdint.h>\nint main(void){assert(sizeof(uint64_t)==8);return 0;}\n", encoding="ascii")
        try:
            subprocess.run([cc, "-std=c11", str(src), "-o", str(out)],
                           env=toolchain.host_compile_env(), check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=20)
            subprocess.run([str(out)], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
            return True, "compiled and ran <assert.h> host C11 smoke test"
        except (OSError, subprocess.SubprocessError) as exc:
            err = getattr(exc, "stderr", "") or str(exc)
            return False, err.strip().splitlines()[-1] if err.strip() else str(exc)


def _smoke_cross_clang(cc: str) -> tuple[bool, str]:
    try:
        subprocess.run([cc, "--target=aarch64-none-elf", "-ffreestanding", "-fsyntax-only", "-x", "c", "-"],
                       input="typedef unsigned int u32; u32 f(u32 x){return x+1u;}\n",
                       text=True, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
        return True, "aarch64-none-elf freestanding syntax check OK"
    except (OSError, subprocess.SubprocessError) as exc:
        err = getattr(exc, "stderr", "") or str(exc)
        return False, err.strip().splitlines()[-1] if err.strip() else str(exc)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--require-cross", action="store_true",
                        help="fail if AArch64 LLVM cross-compilation tools are missing")
    parser.add_argument("--require-firmware", action="store_true",
                        help="fail if local Z50II C1.03 firmware image env var is not set")
    args = parser.parse_args(argv)

    failures = 0
    py_ok = sys.version_info >= (3, 10)
    _status("OK" if py_ok else "FAIL", "Python", f"{sys.version.split()[0]} ({sys.executable})")
    if not py_ok:
        failures += 1

    try:
        import capstone  # noqa: F401
        _status("OK", "Python capstone", "installed")
    except ImportError:
        _status("WARN", "Python capstone",
                "not installed in current interpreter (needed for Port tests/builds: pip install -r requirements-host.txt)")

    host_cc = toolchain.resolve_host_cc()
    if host_cc:
        ok, detail = _smoke_host_cc(host_cc)
        _status("OK" if ok else "FAIL", "Host C compiler", f"{host_cc} ({detail})")
        if not ok:
            failures += 1
    else:
        _status("FAIL", "Host C compiler", "not found; install Xcode CLT or gcc/clang, or set FENESTRA_HOST_CC")
        failures += 1

    cross_required = ("clang", "ld.lld", "llvm-nm", "llvm-objcopy")
    cross_missing: list[str] = []
    cross_clang = toolchain.resolve_cross_tool("clang")
    for tool in cross_required:
        found = toolchain.resolve_cross_tool(tool)
        if found:
            _status("OK", f"Cross {tool}", found)
        else:
            cross_missing.append(tool)
            tag = "FAIL" if args.require_cross else "WARN"
            _status(tag, f"Cross {tool}", "not found (set FENESTRA_LLVM_BIN or install LLVM)")
    if cross_clang:
        ok, detail = _smoke_cross_clang(cross_clang)
        _status("OK" if ok else "FAIL", "Cross target", detail)
        if not ok:
            failures += 1
    if cross_missing and args.require_cross:
        failures += 1

    fw_env = os.environ.get("FENESTRA_TEST_Z50II_FW") or os.environ.get("Z50II_STOCK_EG_103") or ""
    if fw_env and Path(fw_env).is_file():
        _status("OK", "Z50II firmware env", "configured and readable (path redacted)")
    else:
        tag = "FAIL" if args.require_firmware else "INFO"
        _status(tag, "Z50II firmware env",
                "not set (optional for SDK export & host tests; set FENESTRA_TEST_Z50II_FW for Port builds/preimage checks)")
        if args.require_firmware:
            failures += 1

    try:
        specs.check_sync(ROOT)
        reg = specs.load_z50ii_service_registry(ROOT)
        assembled = specs.load_z50ii_module_services_spec(ROOT)
        active = sum(1 for s in reg["services"] if s["status"] == "active")
        _status("OK", "Z50II service specs",
                f"{active} active / {len(reg['services'])} registered slots, {len(assembled['routes'])} routes synced")
    except (OSError, ValueError, KeyError) as exc:
        _status("FAIL", "Z50II service specs", str(exc))
        failures += 1

    if failures:
        print(f"\ndoctor found {failures} blocking issue(s).", file=sys.stderr)
        return 1
    print("\ndoctor passed: host build/test environment and Z50II service registry are healthy.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
