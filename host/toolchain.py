"""Separate host C compiler resolution from AArch64 LLVM cross-toolchain lookup.

On macOS, prepending Homebrew LLVM to PATH shadows Apple /usr/bin/clang and
breaks host C compilation (<assert.h> / macOS SDK sysroot not found). This
module keeps host C compilation and AArch64 cross-compilation cleanly
separated without mutating PATH.
"""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import sys

CROSS_TOOL_ENV = {
    "clang": ("FENESTRA_CLANG",),
    "ld.lld": ("FENESTRA_LLD",),
    "llvm-nm": ("FENESTRA_LLVM_NM",),
    "llvm-objcopy": ("FENESTRA_LLVM_OBJCOPY",),
    "llvm-readelf": ("FENESTRA_LLVM_READELF",),
}

CROSS_SEARCH_DIRS = (
    Path("/opt/homebrew/opt/llvm/bin"),
    Path("/opt/homebrew/bin"),
    Path("/usr/local/opt/llvm/bin"),
    Path("/usr/local/bin"),
)


def _exe_names(name: str) -> tuple[str, ...]:
    if os.name == "nt" and not name.lower().endswith(".exe"):
        return (name, f"{name}.exe")
    return (name,)


def _check_executable(candidate: str | Path) -> str | None:
    p = Path(candidate)
    if p.is_file():
        return str(p.resolve())
    hit = shutil.which(str(candidate))
    return str(Path(hit).resolve()) if hit else None


def resolve_cross_tool(name: str, *, env: dict[str, str] | None = None) -> str | None:
    """Resolve an LLVM cross-compilation binary without requiring it first on PATH."""
    source = os.environ if env is None else env
    for var in CROSS_TOOL_ENV.get(name, ()):
        val = source.get(var, "").strip()
        if val:
            found = _check_executable(val)
            if found:
                return found

    llvm_bin = source.get("FENESTRA_LLVM_BIN", "").strip()
    search_dirs: list[Path] = []
    if llvm_bin:
        search_dirs.append(Path(llvm_bin))
    search_dirs.extend(CROSS_SEARCH_DIRS)

    for directory in search_dirs:
        for exe in _exe_names(name):
            cand = directory / exe
            if cand.is_file():
                return str(cand.resolve())

    hit = shutil.which(name, path=source.get("PATH"))
    return str(Path(hit).resolve()) if hit else None


def resolve_host_cc(*, env: dict[str, str] | None = None) -> str | None:
    """Resolve the native host C compiler for unit-test fixtures.

    Prefers FENESTRA_HOST_CC -> CC -> /usr/bin/clang on macOS -> PATH clang/cc/gcc.
    """
    source = os.environ if env is None else env
    for var in ("FENESTRA_HOST_CC", "CC"):
        val = source.get(var, "").strip()
        if val:
            found = _check_executable(val)
            if found:
                return found

    if sys.platform == "darwin":
        apple_clang = Path("/usr/bin/clang")
        if apple_clang.is_file():
            return str(apple_clang)

    for cand in ("clang", "cc", "gcc"):
        hit = shutil.which(cand, path=source.get("PATH"))
        if hit:
            return str(Path(hit).resolve())
    return None


def host_compile_env(base: dict[str, str] | None = None) -> dict[str, str]:
    """Return a clean environment for compiling host C fixtures."""
    env = dict(os.environ if base is None else base)
    for key in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH"):
        env.pop(key, None)
    return env
