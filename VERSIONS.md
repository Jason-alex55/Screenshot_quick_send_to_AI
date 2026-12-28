# AIShot 构建、发布和回退

更新于 2026-12-28。阶段 05 为本地开发版本，当前版本号 15.0.1（快捷提问记忆选择、ChatGPT 默认等小改动后由 15.0.0 升位）。

## 离线构建

- Windows x64、VS 2022 C++ 桌面工具、Windows 10 或 11 SDK、CMake 3.22 至 3.31、Qt 6.9.3 MSVC 2022 x64 和 Python 3.11 以上。应用使用系统的 WebView2 运行时。
- `build-windows.bat` 调用 `scripts/build_windows.py`。可通过 `AISHOT_PYTHON`、`AISHOT_VS`、`AISHOT_CMAKE` 和 `QT_PREFIX` 指定解释器、VS 安装目录、CMake 可执行文件和 Qt 前缀。默认优先使用 VS 自带 CMake。
- [依赖清单](scripts/windows-deps.lock.json) 记录了阶段 04 本地快照的来源说明、相对路径和 SHA-256。源目录按相对路径排序，依次计入 UTF-8 路径、零字节、文件内容摘要，忽略 `.git`。QHotkey 按本机快照固定。构建使用 CMake 的本地源码覆盖和完全离线模式。
- 依赖查找顺序为 `--deps`、`AISHOT_DEPS_DIR`、`build/deps` 和同级目录 `../AI_shot_deps`。OCR 依次查找 `--ocr`、`AISHOT_OCR_DIR`、依赖目录的 `ocr`、阶段 04 的 `models/ocr` 及本机 `%LOCALAPPDATA%/AIShot/AIShot/models/ocr`。命中目录后逐项报告缺件和内容差异，避免混合多个版本。det 和 rec 必需，cls 可选。翻译语言模型独立于翻译运行库，构建时不下载或复制语言模型。
- 新环境需要从已准备好的机器复制离线依赖目录。清单只保存文件摘要，未将第三方二进制提交到仓库。手工准备机器学习库的目录说明见 [翻译模块文档](src/translate/README.md)。自行重编的库可能字节不同，升级依赖时应审查来源、版本及变动，随代码一起更新清单。

以下示例在仓库根目录使用 PowerShell 执行。第一条将现有依赖导出至一个新目录，保留源文件。已有离线目录时可省略导出。阶段 05 的本机缓存位于 `build/stage05/offline-deps`，清空 build 前请在外部保留缓存。

```powershell
.\build-windows.bat --prepare ..\AIShot-offline
.\build-windows.bat --deps ..\AIShot-offline --check
.\build-windows.bat --deps ..\AIShot-offline
```

正式程序和运行库在 `build/stage05/src/Release/`。构建日志在 `build/stage05/logs/`。编译阶段不会启动应用或执行测试。已有程序使用相同单实例标识，手动切换版本时先正常退出托盘中的旧版。不要单独替换 exe。

## 独立回归入口

当前协作约定为停止测试。以下命令仅供获得后续运行指示时使用。发送回归链接 Qt Widgets 和 Qt Test，使用进程内页面替身，无网址、监听端口或浏览器。它覆盖状态栏交互，无法验证具体网站或 WebView2 的渲染和登录行为。

```powershell
python -B scripts/run_offline.py --compile-only
python -B scripts/run_offline.py
```

第一条只编译。第二条还会执行发送状态、长截图 UI、拼接和 OCR 检查。独立目录下生成空配置和合成样本，预热关闭。默认不运行旧版翻译自检。仅在允许本机回环时可加 `--with-translation`，它使用旧自检自带的本机模拟服务。无语言模型时跳过 12 项引擎检查。入口不调用真实站点或组件下载测试。

每次运行在 `build/stage05/reports/<时间>/` 新建报告和 `summary.json`，按组记录进程返回码、通过、失败、跳过、排除组和报告路径。启动错误记 126，超时记 124。未生成新报告、通过项数不足或返回非零均使汇总失败。若已有 AIShot 实例，内置自检可能返回 0 但没有报告。

## 打包和发布

版本来源是根目录 `CMakeLists.txt` 的 `FLAMESHOT_VERSION`。修改版本后先重新编译，核对 exe 文件版本、发布说明与下载文件名。以下三条命令分别生成便携包、只整理安装文件、整理后调用 NSIS 3 编译安装程序。按需要选择。打包不会清空已有目录或覆盖同名发布文件。

```powershell
python -B tools/make-portable.py
python -B packaging/win-installer/stage_payload.py
python -B packaging/win-installer/stage_payload.py --installer --out build/stage05/setup-input
```

- 输出位于 `build/stage05/`。两个分发格式复用同一份运行文件清单，只收集主程序、指定 Qt DLL 与插件、项目语言包、MSVC 运行库、ONNX Runtime、OCR 模型和 GPL 许可证。清单在安装文件目录外的同名 `.files.txt` 中。
- 安装程序名为 `AIShot-Setup-<版本>.exe`。安装文件不包含个人设置、图绳、日志、浏览器数据、测试程序、`portable.flag` 或本地翻译组件。便携包额外写入新建的空 `portable.flag` 和使用说明。两种分发格式均按原安装版规则在应用内按需获取本地翻译组件。直接构建的 Release 目录已带翻译运行库。
- 交付前记录构建来源、回归范围和未验证项，保留上一版完整产物。确认交付后再根据发布安排提交、打标签和发布。历史标签可用 `git tag --list` 核对。

## 回退

保留使用中的配置和图片。退出当前程序后，打开上一版完整目录中的程序。阶段 04 位于 `build/stage04/src/Release/`。便携版应保留其原目录和配置。需要重编历史提交时使用独立工作目录，按该版本自带说明与对应依赖重新构建。不要在有未提交改动的工作区强行切换历史提交。

## 历史记录

旧版基线标签为 `aishot-2026-11-30`，当时使用 `build_newstage` 和 `build_final`。远端 `origin` 指向本项目，`upstream` 指向 `flameshot-org/flameshot`，仅供对照。

**2026-11-30 按要求清理过：** `版本存档/`、`releases/`、两个 `AIShot-便携版-*.zip` 及其解包目录、
`build-next`、`build-m2`、`build-m0`、`build_final_newstage` 全部删除（约 1.05 GB）；
旧分支（`aishot-base` / `aishot-m1` / `aishot-m3` / `aishot-m4` / `aishot-newstage`）与旧标签
（`aishot-m2-2026-11-08` / `aishot-m3-2026-11-10` / `aishot-m4-2026-11-24` / `pre-rename-2026-11-15`）
也一并删除。代码历史仍在 git 对象里（当前分支的祖先链），但已经没有标签可以用。
