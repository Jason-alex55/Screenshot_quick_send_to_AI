#!/usr/bin/env python3
"""Build a portable ZIP from the same runtime list as the Windows installer."""
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "packaging/win-installer"))
from stage_payload import BUILD, DEFAULT_RELEASE, VERSION, stage

NAME = f"AIShot-便携版-{VERSION}"
README = """AIShot 便携版 {tag}

【怎么用】
1. 解压到任意文件夹（不要放在 C:\\Program Files 这类需要管理员权限的位置）。
2. 双击 AIShot.exe 运行，首次启动会弹出使用引导。
3. 配置写在 exe 旁边的 aishot.ini，删掉它就恢复默认设置。网页登录数据仍由 WebView2 在本机管理。

【第一次用】
· 按 Alt+S 截图，框选后点工具栏上的「AI 搜索」把图发给网页版 AI。
· 托盘图标左键 = 直接截图，右键 = 菜单（设置、打开启动器、退出）。
· 托盘右键「打开启动器」可以设秒数，时间一到自动截全屏并保存。

【注意】
· AI 网页功能需要系统里有 WebView2 运行时。Windows 10/11 一般自带；如果打开
  AI 窗口提示缺少运行时，装一下微软官方的 WebView2 Runtime 即可。
· 首次打开 AI 网页需要在该网页里自己登录账号，登录状态保存在本机。
· 本软件基于 Flameshot 修改，遵循 GPL-3.0-or-later，许可证全文见 LICENSE.txt。
""".format(tag=VERSION)


def main():
    archive = BUILD / f"{NAME}.zip"
    if archive.exists():
        raise SystemExit(f"Archive already exists, retained: {archive}")
    with tempfile.TemporaryDirectory(dir=BUILD, prefix="portable-") as staging:
        payload = Path(staging) / NAME
        files = stage(DEFAULT_RELEASE, payload)
        # The portable marker is always freshly generated, never user supplied.
        temp_zip = Path(staging) / archive.name
        with zipfile.ZipFile(temp_zip, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as package:
            for name in files:
                package.write(payload / name, f"{NAME}/{name}")
            package.writestr(f"{NAME}/portable.flag", b"")
            package.writestr(f"{NAME}/使用说明.txt", README.encode("utf-8-sig"))
        temp_zip.rename(archive)
    print(archive)


if __name__ == "__main__":
    main()
