"""Offline Windows x64 build. No tests, updates or downloads."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "stage05"
RELEASE = BUILD / "src" / "Release"
LOCK = json.loads(Path(__file__).with_name("windows-deps.lock.json").read_text("utf-8"))
QT = Path(os.getenv("QT_PREFIX", r"C:\Qt\6.9.3\msvc2022_64"))
SOURCES = ("qtcolorwidgets", "kdsingleapplication", "qhotkey")


def digest(path):
    if path.is_file():
        with path.open("rb") as f:
            return hashlib.file_digest(f, "sha256").hexdigest()
    tree = hashlib.sha256()
    entries = (p for p in path.rglob("*") if p.is_file()
               and ".git" not in p.relative_to(path).parts)
    for p in sorted(entries, key=lambda p: p.relative_to(path).as_posix()):
        tree.update(p.relative_to(path).as_posix().encode() + b"\0")
        tree.update(bytes.fromhex(digest(p)))
    return tree.hexdigest()


def locate(key, *choices):
    if os.environ.get(key):
        return Path(os.environ[key]).resolve()
    return next((p for p in choices if p.exists()), choices[0])


def dependencies(args, errors):
    deps = args.deps.resolve()
    ocr = (args.ocr or locate("AISHOT_OCR_DIR", deps / "ocr",
                              ROOT / "build/stage04/src/Release/models/ocr",
                              Path(os.environ["LOCALAPPDATA"]) / "AIShot/AIShot/models/ocr")).resolve()
    print(f"Dependencies: {deps}\nOCR: {ocr}")
    files = {}
    for item in LOCK:
        name = item["path"]
        p = ocr / Path(name).name if name.startswith("ocr/") else deps / name
        if not p.exists() and name == "ocr/cls.onnx":
            print(f"Optional orientation model absent: {p}")
            continue
        try:
            if not p.exists():
                problem = "missing"
            elif digest(p) != item["sha256"]:
                problem = "different content"
            else:
                files[name] = p
                continue
        except OSError as exc:
            problem = str(exc)
        errors.append(f"{problem}: {p} -> restore {item['source']} or select --deps / --ocr")
    print("Optional translation language packs are not required or copied.")
    return files


def toolchain(errors):
    vs_roots = [Path(os.environ[k]) / "Microsoft Visual Studio/2022"
                for k in ("ProgramFiles(x86)", "ProgramFiles")]
    vs = locate("AISHOT_VS", *(p for root in vs_roots for p in sorted(root.glob("*"))
                                if (p / "VC/Tools/MSVC").exists()), vs_roots[0] / "BuildTools")
    cmake = locate("AISHOT_CMAKE", vs / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe",
                   Path(shutil.which("cmake") or "cmake.exe"))
    print(f"VS: {vs}\nCMake: {cmake}\nQt: {QT}")
    if not list(vs.glob("VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe")):
        errors.append(f"{vs}/VC/Tools/MSVC -> install VS 2022 Desktop C++ or set AISHOT_VS")
    sdk = Path(os.environ.get("WindowsSdkDir", str(Path(os.environ["ProgramFiles(x86)"]) / "Windows Kits/10")))
    if not list(sdk.glob("Lib/*/um/x64/kernel32.lib")):
        errors.append(f"{sdk}/Lib -> install Windows 10/11 SDK or set WindowsSdkDir")
    if not cmake.is_file():
        errors.append(f"{cmake} -> set AISHOT_CMAKE to VS CMake 3.22–3.31")
    else:
        ver = subprocess.check_output([cmake, "--version"], text=True).split()[2]
        major, minor = map(int, ver.split(".")[:2])
        if major != 3 or minor < 22:
            errors.append(f"{cmake} ({ver}) -> use CMake 3.22–3.31 via AISHOT_CMAKE")
    for rel in ("lib/cmake/Qt6/Qt6Config.cmake", "bin/windeployqt.exe", "bin/lrelease.exe",
                "translations/qtbase_zh_CN.qm", "plugins/platforms/qwindows.dll"):
        if not (QT / rel).is_file():
            errors.append(f"{QT / rel} -> set QT_PREFIX to Qt 6.9.3 msvc2022_64")
    for rel in ("include/WebView2.h", "include/WebView2EnvironmentOptions.h", "x64/WebView2LoaderStatic.lib"):
        if not (ROOT / "external/WebView2" / rel).is_file():
            errors.append(f"external/WebView2/{rel} -> restore the vendored WebView2 SDK")
    return vs, cmake, sdk


def run(label, command):
    logs = BUILD / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    path = logs / f"{label}.log"
    print(f"{label} -> {path}", flush=True)
    with path.open("wb") as stream:
        result = subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        print("\n".join(path.read_text("utf-8", errors="replace").splitlines()[-18:]))
        raise SystemExit(result.returncode)


def deploy(files):
    run("deploy", [QT / "bin/windeployqt.exe", "--release", "--no-translations",
                   "--no-compiler-runtime", "--no-system-d3d-compiler", "--no-quick-import",
                   "--dir", RELEASE, RELEASE / "AIShot.exe"])
    catalogs = RELEASE / "translations"
    catalogs.mkdir(exist_ok=True)
    for qm in (BUILD / "src/translations").glob("*.qm"):
        shutil.copy2(qm, catalogs)
    shutil.copy2(QT / "translations/qtbase_zh_CN.qm", catalogs / "qt_zh_CN.qm")
    for name, src in files.items():
        if name.startswith("ocr/"):
            dest = RELEASE / "models" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dest)
    required = ["AIShot.exe", "platforms/qwindows.dll", "imageformats/qjpeg.dll",
                "iconengines/qsvgicon.dll", "translations/Internationalization_zh_CN.qm",
                "translations/qt_zh_CN.qm", "models/ocr/det.onnx", "models/ocr/rec.onnx",
                "onnxruntime.dll", "ctranslate2.dll", "libiomp5md.dll",
                *[f"Qt6{part}.dll" for part in ("Core", "Gui", "Network", "Svg", "Widgets")]]
    missing = [name for name in required if not (RELEASE / name).is_file()]
    if missing:
        raise SystemExit(f"Incomplete deployment in {RELEASE}: {missing}")
    print(f"Release: {RELEASE / 'AIShot.exe'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deps", type=Path, default=locate("AISHOT_DEPS_DIR", ROOT / "build/deps",
                                                         ROOT.parent / "AI_shot_deps"))
    parser.add_argument("--ocr", type=Path, help="Directory with det.onnx and rec.onnx")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="Only report missing requirements")
    mode.add_argument("--prepare", type=Path, help="Export pinned dependencies to a new offline cache")
    args = parser.parse_args()
    errors = []
    files = dependencies(args, errors)
    if not args.prepare:
        vs, cmake, sdk = toolchain(errors)
    if errors:
        raise SystemExit("\n".join(f"[missing or incompatible] {s}" for s in errors))
    if args.prepare:
        out = args.prepare.resolve()
        if any(src.is_dir() and out.is_relative_to(src) for src in files.values()):
            raise SystemExit("Select a new directory outside dependency sources")
        out.mkdir(parents=True, exist_ok=False)
        for name, src in files.items():
            dest = out / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            if src.is_dir():
                shutil.copytree(src, dest, ignore=shutil.ignore_patterns(".git"))
            else:
                shutil.copy2(src, dest)
        print(f"Offline cache: {out}")
        return
    if args.check:
        return
    paths = [QT / "bin"]
    for compiler in sorted(sdk.glob("bin/*/x64/dxcompiler.dll"), reverse=True):
        if compiler.with_name("dxil.dll").is_file():
            paths.append(compiler.parent)
            break
    os.environ["PATH"] = os.pathsep.join(map(str, paths)) + os.pathsep + os.environ["PATH"]
    os.environ["VCINSTALLDIR"] = str(vs / "VC") + os.sep
    defs = {"CMAKE_PREFIX_PATH": QT, "CMAKE_GENERATOR_INSTANCE": vs,
            "AISHOT_DEPS_DIR": args.deps.resolve(), "DISABLE_UPDATE_CHECKER": "ON",
            "FETCHCONTENT_FULLY_DISCONNECTED": "ON", "USE_BUNDLED_KDSINGLEAPPLICATION": "ON",
            "ENABLE_CACHE": "OFF", "USE_MP": "ON"}
    defs.update({f"FETCHCONTENT_SOURCE_DIR_{k.upper()}": files[k + "-src"] for k in SOURCES})
    run("configure", [cmake, "-S", ROOT, "-B", BUILD, "-G", "Visual Studio 17 2022", "-A", "x64",
                      *(f"-D{k}={v}" for k, v in defs.items())])
    run("build", [cmake, "--build", BUILD, "--config", "Release", "--target",
                  "flameshot", "aishot_translate_runtime", "--parallel", "6"])
    deploy(files)


if __name__ == "__main__":
    if sys.version_info < (3, 11):
        raise SystemExit("Set AISHOT_PYTHON to a Python 3.11+ executable")
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as exc:
        raise SystemExit(str(exc))
