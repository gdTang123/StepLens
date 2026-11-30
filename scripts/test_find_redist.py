#!/usr/bin/env python3
"""find_redist / copy_vc_runtime 正反例。不调用真 dumpbin，不改 --global。"""

from __future__ import annotations

import importlib.util
import os
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("steplens_package_find_redist", ROOT / "scripts" / "package.py")
pkg = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(pkg)

_ORIGINAL_VCTOOLS_REDIST = os.environ.get("VCToolsRedistDir")


def fail(message: str) -> None:
    raise SystemExit(message)


def restore_env() -> None:
    if _ORIGINAL_VCTOOLS_REDIST is None:
        os.environ.pop("VCToolsRedistDir", None)
    else:
        os.environ["VCToolsRedistDir"] = _ORIGINAL_VCTOOLS_REDIST


def make_dumpbin(vs_root: Path, toolset: str = "14.44.35207") -> Path:
    dumpbin = vs_root / "VC" / "Tools" / "MSVC" / toolset / "bin" / "Hostx64" / "x64" / "dumpbin.exe"
    dumpbin.parent.mkdir(parents=True, exist_ok=True)
    dumpbin.write_bytes(b"MZ")
    return dumpbin


def write_named_redist(path: Path, names: list[str]) -> None:
    path.write_text("\n".join(names) + "\n", encoding="utf-8")


def write_short_pointer(path: Path) -> None:
    path.write_text(
        "The Visual C++ Redistributable packages are available from https://aka.ms/vs/18/redistribution\n",
        encoding="utf-8",
    )


def make_crt(version_dir: Path, dlls: list[str], folder: str = "Microsoft.VC143.CRT") -> Path:
    crt = version_dir / "x64" / folder
    crt.mkdir(parents=True, exist_ok=True)
    for name in dlls:
        (crt / name).write_bytes(b"MZ")
    return crt


with tempfile.TemporaryDirectory() as raw:
    root = Path(raw)
    vs = root / "VS"
    dumpbin = make_dumpbin(vs)
    redist = vs / "VC" / "Redist" / "MSVC" / "14.44.35112"
    needed = ["vcruntime140.dll", "msvcp140.dll"]
    make_crt(redist, needed)
    write_named_redist(redist / "Redist.txt", needed)
    pkg.vs_install_path = lambda: vs
    os.environ["VCToolsRedistDir"] = str(redist)
    located = pkg.find_redist(None, dumpbin)
    if located is None:
        fail("A: find_redist should succeed with VCToolsRedistDir patch mismatch")
    crt, redist_txt, label, tool = located
    if tool != "14.44.35207" or label != "14.44.35112":
        fail(f"A: unexpected labels tool={tool!r} label={label!r}")
    if not crt.is_dir() or redist_txt.name != "Redist.txt":
        fail("A: bad crt/redist paths")
    app = root / "appA"
    app.mkdir()
    if not pkg.copy_vc_runtime(app, set(needed), None, dumpbin):
        fail("A: copy_vc_runtime should succeed")
    for name in needed:
        if not (app / name).is_file():
            fail(f"A: missing copied {name}")
    if not (app / "licenses" / "MSVC-Redist.txt").is_file():
        fail("A: missing packed Redist.txt")

with tempfile.TemporaryDirectory() as raw:
    root = Path(raw)
    vs = root / "VS"
    dumpbin = make_dumpbin(vs)
    redist = vs / "VC" / "Redist" / "MSVC" / "14.44.35112"
    make_crt(redist, ["vcruntime140.dll"])
    # 故意不写任何官方 Redist.txt
    pkg.vs_install_path = lambda: vs
    os.environ["VCToolsRedistDir"] = str(redist)
    located = pkg.find_redist(None, dumpbin)
    if located is not None:
        fail("B: missing Redist.txt must fail")

with tempfile.TemporaryDirectory() as raw:
    root = Path(raw)
    vs = root / "VS"
    dumpbin = make_dumpbin(vs)
    redist = vs / "VC" / "Redist" / "MSVC" / "14.44.35112"
    needed = ["vcruntime140.dll", "msvcp140.dll"]
    crt = make_crt(redist, needed)
    licenses = vs / "Licenses" / "2052"
    licenses.mkdir(parents=True)
    write_short_pointer(licenses / "Redist.txt")
    pkg.vs_install_path = lambda: vs
    os.environ["VCToolsRedistDir"] = str(redist)
    located = pkg.find_redist(None, dumpbin)
    if located is None:
        fail("C: short-pointer Redist.txt in install tree should succeed")
    found_crt, found_txt, _label, _tool = located
    if found_crt.resolve() != crt.resolve():
        fail("C: must use official CRT only")
    if not pkg.is_short_pointer_redist(found_txt):
        fail("C: expected short-pointer Redist.txt")
    app = root / "appC"
    app.mkdir()
    rogue = root / "System32" / "vcruntime140.dll"
    rogue.parent.mkdir(parents=True)
    rogue.write_bytes(b"BAD")
    if not pkg.copy_vc_runtime(app, set(needed), None, dumpbin):
        fail("C: copy_vc_runtime should succeed for short pointer")
    for name in needed:
        data = (app / name).read_bytes()
        if data != b"MZ":
            fail(f"C: {name} must come from official CRT, not System32")
    note = (app / "licenses" / "MSVC-Redist-来源.txt").read_text(encoding="utf-8")
    if "短指针" not in note:
        fail("C: source note should mention short pointer")

with tempfile.TemporaryDirectory() as raw:
    root = Path(raw)
    vs = root / "VS"
    dumpbin = make_dumpbin(vs)
    pkg.vs_install_path = lambda: vs
    system32 = root / "Windows" / "System32"
    system32.mkdir(parents=True)
    (system32 / "vcruntime140.dll").write_bytes(b"SYS")
    os.environ["VCToolsRedistDir"] = str(system32)
    if pkg.find_redist(None, dumpbin) is not None:
        fail("D: System32 must not be accepted as VCToolsRedistDir")
    debug_dir = vs / "VC" / "Redist" / "MSVC" / "14.44.35112" / "debug_nonredist" / "x64" / "Microsoft.VC143.CRT"
    debug_dir.mkdir(parents=True)
    (debug_dir / "vcruntime140.dll").write_bytes(b"DBG")
    write_named_redist(debug_dir.parents[2] / "Redist.txt", ["vcruntime140.dll"])
    os.environ["VCToolsRedistDir"] = str(debug_dir.parents[2])
    # CRT only under debug_nonredist → find_crt_subdir skips it
    if pkg.find_crt_subdir(debug_dir.parents[2]) is not None:
        fail("D: debug_nonredist CRT must be rejected")
    if pkg.find_redist(None, dumpbin) is not None:
        fail("D: debug_nonredist redist dir must fail")
    if pkg.find_redist(debug_dir, dumpbin) is not None:
        fail("D: explicit debug_nonredist path must fail")

restore_env()
print("test_find_redist: ok")
