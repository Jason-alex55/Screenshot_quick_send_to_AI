#!/usr/bin/env python3
"""Stage the payload directory that packaging/win-installer/aishot.nsi packages.

Run from anywhere:

    python packaging/win-installer/stage_payload.py
    python packaging/win-installer/stage_payload.py --out build/installer-payload

What ends up in the payload:

  AIShot.exe, Qt runtime/plugins/translations, onnxruntime.dll, WebView2
  loader dependencies, MSVC runtime, LICENSE.txt and models/ocr/*.onnx
  (the OCR models used by the built-in OCR / translation feature).

What is deliberately left out:

  ctranslate2.dll and libiomp5md.dll - local translation runtime is now a
  downloadable component managed by AIShot (设置 -> 翻译 -> 本地翻译组件),
  NOT part of the basic installer.
  AIShot.lib / *.exp / *.pdb, portable.flag and aishot.ini (no developer or
  personal configuration files may ever reach the installer).
"""

from __future__ import annotations

import argparse
import os
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_RELEASE = ROOT / "build" / "src" / "Release"
DEFAULT_OUT = ROOT / "build" / "installer-payload"

# Files that must never be copied into the installer payload.
EXCLUDE_NAMES = {
    "ctranslate2.dll",
    "libiomp5md.dll",
    "portable.flag",
    "aishot.ini",
}
EXCLUDE_SUFFIXES = {".lib", ".exp", ".pdb", ".log", ".bak"}

# OCR model files installed under <INSTDIR>/models/ocr. det + rec are required;
# cls.onnx is optional and kept when present.
OCR_REQUIRED = ("det.onnx", "rec.onnx")
OCR_OPTIONAL = ("cls.onnx",)

CRT_NAMES = (
    "concrt140.dll",
    "msvcp140.dll",
    "msvcp140_1.dll",
    "msvcp140_2.dll",
    "msvcp140_atomic_wait.dll",
    "msvcp140_codecvt_ids.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "vcruntime140_threads.dll",
)


def default_ocr_dir() -> Path:
    local = os.environ.get("LOCALAPPDATA")
    base = Path(local) if local else Path.home() / "AppData" / "Local"
    return base / "AIShot" / "AIShot" / "models" / "ocr"


def crt_dlls() -> list[Path]:
    """Pick the Visual C++ runtime DLLs, preferring System32 (same policy as
    tools/make-portable.py)."""
    roots = [Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"]
    program_files = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    base = Path(program_files) / "Microsoft Visual Studio/2022/BuildTools/VC/Redist/MSVC"
    if base.is_dir():
        roots.extend(sorted(base.glob("*/x64/Microsoft.VC143.CRT"), reverse=True))
    found: list[Path] = []
    for name in CRT_NAMES:
        for root in roots:
            candidate = root / name
            if candidate.is_file():
                found.append(candidate)
                break
    return found


def should_skip(path: Path) -> bool:
    name_lower = path.name.lower()
    if name_lower in {n.lower() for n in EXCLUDE_NAMES}:
        return True
    if path.suffix.lower() in EXCLUDE_SUFFIXES:
        return True
    if name_lower.startswith("flameshot-") and name_lower.endswith(".exe"):
        return True
    return False


def copy_runtime(src: Path, dst: Path) -> int:
    copied = 0
    for item in sorted(src.iterdir()):
        if should_skip(item):
            continue
        target = dst / item.name
        if item.is_dir():
            for sub in sorted(item.rglob("*")):
                if sub.is_dir() or should_skip(sub):
                    continue
                target_sub = target / sub.relative_to(item)
                target_sub.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(sub, target_sub)
                copied += 1
        elif item.is_file():
            shutil.copy2(item, target)
            copied += 1
    return copied


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-dir", type=Path, default=DEFAULT_RELEASE,
                        help="windeployqt output folder (build/src/Release)")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT,
                        help="staging folder consumed by aishot.nsi")
    parser.add_argument("--ocr-dir", type=Path, default=default_ocr_dir(),
                        help="folder holding det.onnx / rec.onnx (and optional cls.onnx)")
    args = parser.parse_args()

    src: Path = args.release_dir.resolve()
    out: Path = args.out.resolve()
    ocr_dir: Path = args.ocr_dir

    if not (src / "AIShot.exe").is_file():
        raise SystemExit(f"missing executable: {src / 'AIShot.exe'}")
    if not (src / "onnxruntime.dll").is_file():
        raise SystemExit(f"missing onnxruntime.dll in {src}")
    for required in OCR_REQUIRED:
        if not (ocr_dir / required).is_file():
            raise SystemExit(f"missing OCR model: {ocr_dir / required}")

    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    copied = copy_runtime(src, out)

    # MSVC runtime so a clean Windows install can start without the redist.
    crt = crt_dlls()
    if not crt:
        raise SystemExit("Visual C++ runtime DLLs not found (System32 / VS redist)")
    for dll in crt:
        shutil.copy2(dll, out / dll.name)

    # Built-in OCR models (part of the basic package).
    ocr_out = out / "models" / "ocr"
    ocr_out.mkdir(parents=True, exist_ok=True)
    for name in OCR_REQUIRED + OCR_OPTIONAL:
        ocr_src = ocr_dir / name
        if ocr_src.is_file():
            shutil.copy2(ocr_src, ocr_out / name)

    # GPL licence text installed next to the executable.
    licence = ROOT / "packaging" / "win-installer" / "LICENSE" / "GPL-3.0.txt"
    if not licence.is_file():
        raise SystemExit(f"missing licence text: {licence}")
    shutil.copy2(licence, out / "LICENSE.txt")

    # Sanity checks: required files exist, forbidden files never do.
    for required in (
        "AIShot.exe",
        "onnxruntime.dll",
        "models/ocr/det.onnx",
        "models/ocr/rec.onnx",
        "LICENSE.txt",
    ):
        if not (out / required).is_file():
            raise SystemExit(f"staged payload is missing {required}")
    forbidden = [
        "ctranslate2.dll",
        "libiomp5md.dll",
        "aishot.ini",
        "portable.flag",
    ]
    for name in forbidden:
        if (out / name).exists():
            raise SystemExit(f"forbidden file leaked into payload: {name}")
    leaked_private = [p for p in out.rglob("*") if should_skip(p)]
    if leaked_private:
        raise SystemExit("forbidden build file in payload: " + str(leaked_private[0]))

    files = [p for p in out.rglob("*") if p.is_file()]
    total = sum(p.stat().st_size for p in files)
    print(f"payload: {out}")
    print(f"files:   {len(files)} (+{len(crt)} CRT DLLs copied), total {total / 1e6:.1f} MB")
    print("OCR:     " + ", ".join(
        p.name for p in sorted(ocr_out.iterdir()) if p.is_file()))
    print("excluded: ctranslate2.dll, libiomp5md.dll (download on demand)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
