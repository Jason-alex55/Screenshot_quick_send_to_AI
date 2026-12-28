#!/usr/bin/env python3
"""Stage AIShot from the local Release directory. Never traverses user folders."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/stage05"
DEFAULT_RELEASE = BUILD / "src/Release"
DEFAULT_OUT = BUILD / "installer-payload"
VERSION = re.search(r"set\(FLAMESHOT_VERSION\s+(\d+\.\d+\.\d+)\)",
                    (ROOT / "CMakeLists.txt").read_text("utf-8")).group(1)

# Each path is relative to a clean Release. No recursive copy from Release.
REQUIRED = (
    "AIShot.exe", "onnxruntime.dll", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Network.dll",
    "Qt6Widgets.dll", "Qt6Svg.dll", "platforms/qwindows.dll", "iconengines/qsvgicon.dll",
    "imageformats/qjpeg.dll", "imageformats/qsvg.dll", "tls/qschannelbackend.dll",
    "translations/Internationalization_zh_CN.qm", "translations/qt_zh_CN.qm",
)
OPTIONAL = (
    "dxcompiler.dll", "dxil.dll", "opengl32sw.dll", "generic/qtuiotouchplugin.dll",
    "networkinformation/qnetworklistmanager.dll", "styles/qmodernwindowsstyle.dll",
    "tls/qcertonlybackend.dll",
    *(f"imageformats/q{fmt}.dll" for fmt in ("gif", "icns", "ico", "tga", "tiff", "wbmp", "webp")),
)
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


def stage(src: Path, out: Path, ocr: Path | None = None) -> list[str]:
    ocr = ocr or src / "models/ocr"
    files = {name: src / name for name in REQUIRED}
    for name in OPTIONAL:
        if (src / name).is_file():
            files[name] = src / name
    for ts in (ROOT / "data/translations").glob("Internationalization_*.ts"):
        name = f"translations/{ts.stem}.qm"
        if (src / name).is_file():
            files[name] = src / name
    for model in ("det.onnx", "rec.onnx", "cls.onnx"):
        if model != "cls.onnx" or (ocr / model).is_file():
            files["models/ocr/" + model] = ocr / model
    files["LICENSE.txt"] = Path(__file__).resolve().parent / "LICENSE/GPL-3.0.txt"
    files.update({dll.name: dll for dll in crt_dlls()})
    missing = [str(p) for p in files.values() if not p.is_file()]
    missing += sorted({"msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"} - files.keys())
    if missing:
        raise SystemExit("Required runtime files missing:\n" + "\n".join(missing))
    # Never remove a directory supplied by a caller, or merge with old contents.
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        raise SystemExit(f"Choose an empty --out directory. Existing files retained: {out}")
    out.mkdir(parents=True, exist_ok=True)
    for name, source in files.items():
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    staged = {f.relative_to(out).as_posix() for f in out.rglob("*") if f.is_file()}
    if staged != files.keys():
        raise SystemExit("Payload does not match the runtime file list")
    return sorted(staged)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-dir", type=Path, default=DEFAULT_RELEASE)
    parser.add_argument("--ocr-dir", type=Path)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--installer", action="store_true", help="Compile the staged files with NSIS 3")
    args = parser.parse_args()
    out = args.out.resolve()
    setup = BUILD / f"AIShot-Setup-{VERSION}.exe"
    if args.installer:
        compiler = shutil.which("makensis") or str(
            Path(os.environ["ProgramFiles(x86)"]) / "NSIS/makensis.exe")
        if not Path(compiler).is_file():
            raise SystemExit("NSIS 3 is missing. Install it locally or add makensis to PATH.")
        if setup.exists():
            raise SystemExit(f"Keep or move the existing installer first: {setup}")
    names = stage(args.release_dir.resolve(), out, args.ocr_dir)
    print(f"AIShot {VERSION}: {len(names)} files in {out}")
    # Keep the inventory next to the package so it never becomes an installed file.
    manifest = out.with_name(out.name + ".files.txt")
    manifest.write_text("\n".join(names) + "\n", encoding="utf-8")
    if args.installer:
        subprocess.run([compiler, f"/DVERSION={VERSION}", f"/DPAYLOAD={out}",
                        f"/DOUTFILE={setup}", Path(__file__).with_name("aishot.nsi").resolve()],
                       check=True)


if __name__ == "__main__":
    main()
