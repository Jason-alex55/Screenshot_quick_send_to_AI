#!/usr/bin/env python3
"""Build the portable zip that can be handed to other people.

Run from anywhere:  python tools/make-portable.py

The package contains only runtime files: the executable, the deployed Qt
plugins/DLLs, the MSVC runtime, the licence and a short readme. No user
configuration (aishot.ini), no source tree and no build leftovers are copied.
"""

import os
import shutil
import tempfile
import zipfile
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent          # flameshot/
BUILD = ROOT / "build_final"
OUT_DIR = ROOT.parent                                  # one level above the repo
TAG = date.today().isoformat()
NAME = f"AIShot-便携版-{TAG}"

SKIP_NAMES = {"aishot.ini", "portable.flag"}
SKIP_SUFFIXES = {".bak", ".pdb", ".ini", ".log"}

README = """AIShot 便携版 {tag}

【怎么用】
1. 解压到任意文件夹（不要放在 C:\\Program Files 这类需要管理员权限的位置）。
2. 双击 AIShot.exe 运行，首次启动会弹出使用引导。
3. 配置写在 exe 旁边的 aishot.ini，删掉它就恢复默认设置（便携模式，不会动系统里的其他东西）。

【第一次用】
· 按 Alt+S 截图，框选后点工具栏上的「AI 搜索」把图发给网页版 AI。
· 托盘图标左键 = 直接截图，右键 = 菜单（设置、打开启动器、退出）。
· 托盘右键「打开启动器」可以设秒数，时间一到自动截全屏并保存。

【注意】
· AI 网页功能需要系统里有 WebView2 运行时。Windows 10/11 一般自带；如果打开
  AI 窗口提示缺少运行时，装一下微软官方的 WebView2 Runtime 即可。
· 首次打开 AI 网页需要在该网页里自己登录账号，登录状态保存在本机。
· 本软件基于 Flameshot 修改，遵循 GPL-3.0-or-later，许可证全文见 LICENSE.txt。
""".format(tag=TAG)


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


def crt_dlls():
    """Pick the Visual C++ runtime that matches the machine.

    System32 normally holds the redistributable the machine already runs, which
    is newer than the copy shipped with the build tools. Preferring the build
    tools copy means the exe folder shadows the system one with an older
    runtime, and Qt plugins can then fail to load (blank icons).
    """
    roots = [Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"]
    program_files = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    base = Path(program_files) / "Microsoft Visual Studio/2022/BuildTools/VC/Redist/MSVC"
    if base.is_dir():
        roots.extend(sorted(base.glob("*/x64/Microsoft.VC143.CRT"), reverse=True))
    found = []
    for name in CRT_NAMES:
        for root in roots:
            candidate = root / name
            if candidate.is_file():
                found.append(candidate)
                break
    return found


def copy_tree(src: Path, dst: Path):
    for item in src.iterdir():
        if item.name in SKIP_NAMES or item.suffix.lower() in SKIP_SUFFIXES:
            continue
        if item.name.startswith("flameshot-") and item.name.endswith(".exe"):
            continue
        target = dst / item.name
        if item.is_dir():
            shutil.copytree(item, target)
        else:
            shutil.copy2(item, target)


def main():
    if not (BUILD / "AIShot.exe").is_file():
        raise SystemExit(f"missing executable: {BUILD / 'AIShot.exe'}")

    staging = Path(tempfile.mkdtemp(prefix="aishot-pkg-"))
    payload = staging / NAME
    payload.mkdir()

    copy_tree(BUILD, payload)

    crt = crt_dlls()
    if not crt:
        raise SystemExit("Visual C++ runtime DLLs not found")
    for dll in crt:
        shutil.copy2(dll, payload / dll.name)

    (payload / "portable.flag").write_bytes(b"")
    shutil.copy2(ROOT / "packaging/win-installer/LICENSE/GPL-3.0.txt",
                 payload / "LICENSE.txt")
    (payload / "使用说明.txt").write_text(README, encoding="utf-8-sig")

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    zip_path = OUT_DIR / f"{NAME}.zip"
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for path in sorted(payload.rglob("*")):
            if path.is_file():
                zf.write(path, Path(NAME) / path.relative_to(payload))

    shutil.rmtree(staging, ignore_errors=True)
    size_mb = zip_path.stat().st_size / (1024 * 1024)
    print(f"{zip_path}  ({size_mb:.1f} MB)")


if __name__ == "__main__":
    main()
