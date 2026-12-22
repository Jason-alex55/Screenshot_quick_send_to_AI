# AIShot 版本文档

> 最后更新：2026-12-09
> 规则：每达到一个可交付状态，就 `commit` + 打 `aishot-<YYYY-MM-DD>` 标签。快照不再保留，退档靠标签 + 重编。

## 仓库

- 远端：`origin` = https://github.com/Jason-alex55/Screenshot_quick_send_to_AI （主分支 `main`）
- `upstream` = https://github.com/flameshot-org/flameshot （只用于对照，不要往那边推）

## 当前版本

| 项 | 值 |
|---|---|
| 版本 | **`aishot-2026-11-30`**（标签，就是本文件所在的提交） |
| 内容 | M4 + 自动发送 / 提示词 / 12 组预设配色 / 主色-对比色互用 / 默认 `#B3D7ED` + `#643521` |
| 开发分支 | `main` |
| 构建目录 | `build_newstage` |
| 成品目录 | `build_final`（日常双击这里，`AIShot.exe` md5 `ff7f16fb…`） |
| 日期 | 2026-11-30 |

标签是**冻结点**：后面继续提交只动 `main`，标签始终指向 2026-11-30 这一版。
要回到这一版：`git checkout aishot-2026-11-30`（或从标签拉新分支），重编即可，约 2 分钟。

**2026-11-30 按要求清理过：** `版本存档/`、`releases/`、两个 `AIShot-便携版-*.zip` 及其解包目录、
`build-next`、`build-m2`、`build-m0`、`build_final_newstage` 全部删除（约 1.05 GB）；
旧分支（`aishot-base` / `aishot-m1` / `aishot-m3` / `aishot-m4` / `aishot-newstage`）与旧标签
（`aishot-m2-2026-11-08` / `aishot-m3-2026-11-10` / `aishot-m4-2026-11-24` / `pre-rename-2026-11-15`）
也一并删除。代码历史仍在 git 对象里（当前分支的祖先链），但已经没有标签可以用。

## 编译

```bash
cd <仓库根目录>
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY
taskkill //F //IM AIShot.exe
"<Visual Studio 安装目录>/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" \
  --build build_newstage --config Release --target flameshot
cp build_newstage/src/Release/AIShot.exe build_final/AIShot.exe
cp build_newstage/src/Release/translations/*.qm build_final/translations/
```

改完必须同步 **exe 和 qm**：只换 exe 的话，新加的界面文案会显示英文。

### 如果 build_newstage 被误删，怎么重建

第三方依赖（QtColorWidgets / KDSingleApplication / QHotkey）现在只存在于
`build_newstage/_deps` 里（旧的 `build-next` 已删除）。重建时从它自举：

```bash
cd <仓库根目录>
cp -r build_newstage/_deps /tmp/aishot_deps
rm -rf build_newstage
mkdir -p build_newstage && cp -r /tmp/aishot_deps build_newstage/_deps
rm -rf build_newstage/_deps/*-subbuild build_newstage/_deps/*-build
"<Visual Studio 安装目录>/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" \
  -S . -B build_newstage -G "Visual Studio 17 2022" -A x64 \
  -DCMAKE_PREFIX_PATH=C:/Qt/6.9.3/msvc2022_64 \
  -DUSE_MP=ON -DUSE_BUNDLED_KDSINGLEAPPLICATION=ON \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON
```

全新目录首次全量编译约 1 分 40 秒；增量编译十几秒。

## 怎么退档

只有 `aishot-2026-11-30` 一个标签，成品快照没有（目录已清空），所以退档 = 切标签 + 重编：

```bash
cd <仓库根目录>
git checkout aishot-2026-11-30        # 回到 2026-11-30 这一版（detached HEAD）
# 用 build_newstage 重编，产物就是那一版的行为
git checkout main    # 回到开发线
```

想保住当前工作再退档，就先 `git stash` 或开个临时分支，别在 detached HEAD 上改代码。

`build_newstage` 的缓存是按当前源码树配置的；切到结构差很远的旧提交时，建议照上面「重建」
一节重新 configure 一次，免得残留的源码列表和 CMakeLists 对不上。

## 打新存档的流程

1. 编译通过、功能验证完
2. `git add -A && git commit -m "..."`（提交信息写清改了什么）
3. `git tag -a aishot-<YYYY-MM-DD> -m "<一句话说明>"`（日期后缀，不带阶段前缀）
4. 同步 `build_final` 的 exe 与 qm
5. 需要给别人时再打便携包（见下）

## 便携版产物

2026-11-30 清理后**当前没有任何打包产物**。需要时按老流程现打：

- 绿色包：`build_final` 去 `*bak*` + VC143.CRT x64 release 的 `msvcp140*/vcruntime140*` + GPL LICENSE
  + 使用说明 + **`portable.flag`**（缺了会读写 `%APPDATA%` 配置、新文件夹不弹使用引导）
- WebView2Loader 是静态链接，不随包；目标机需要 WebView2 运行时
- 打 zip 用 Python zipfile，中文文件名带 UTF-8 标志
- 安装包（NSIS 3.x）：
  1. `python packaging/win-installer/stage_payload.py` —— 从 `build/src/Release` 生成
     `build/installer-payload`：只含程序、Qt、`onnxruntime.dll`、MSVC 运行库、许可证和
     内置 OCR 模型 `models/ocr/{det,rec}.onnx`（可选 `cls.onnx`）；**不含**
     `ctranslate2.dll` / `libiomp5md.dll`（本地翻译组件由程序设置页按需下载），也
     不会带入 `aishot.ini` / `portable.flag` / 开发库文件。
  2. `makensis /DVERSION=15.0.0 packaging/win-installer/aishot.nsi` —— 默认读取
     `build/installer-payload`，输出 `build/AIShot-Setup-<version>.exe`；脚本会拒绝
     打包误入的 `ctranslate2.dll`、`libiomp5md.dll`、`aishot.ini` 或缺少 OCR 模型的
     payload。升级安装时会清掉旧版本遗留在安装目录里的翻译运行时 DLL。
     向导流程：欢迎 → 许可 → 安装位置（同一页选择文件夹和是否创建桌面快捷方式）
     → 安装 → 完成；没有单独的组件选择页，翻译组件不进安装包、仍由应用内按需下载。
- 新用户默认配置（不含 API Key）直接写在 `src/utils/confighandler.cpp` 的 OPTION
  默认值里（中文界面、工具栏、配色、JPEG 质量等）和
  `src/ai/aiconversationwindow.cpp` 的 AI 窗口默认大小 404x626；DeepSeek API Key
  默认始终为空，安装包也不携带任何用户配置文件。
