# AIShot 版本文档

> 最后更新：2026-11-24
> 规则：每达到一个可交付状态，就 `commit` + 打标签 + 快照成品目录。任何时刻都能退回来。

## 版本一览

| 版本 | 存档日期 | git 标签 | 分支 | 构建目录 | 可执行快照 | 说明 |
|---|---|---|---|---|---|---|
| base | 2026-10-25 | — | `aishot-base` | build-m0 | — | 上游 flameshot 原版 |
| M1 | 2026-11-05 | — | `aishot-m1` | build-m0 | — | AI 网页版问答初版 |
| M2 | 2026-11-08 | `aishot-m2-2026-11-08` | `aishot-m1` | build-m2 | — | 截图发 AI、中文界面、截图修复 |
| M3 | 2026-11-10 | `aishot-m3-2026-11-10` | `aishot-m3` | build-next | — | 浏览标签、贴图窗口控件、多显示器 |
| 改名版 | 2026-11-15 | `pre-rename-2026-11-15` | `aishot-m4` | build-next | — | 界面可见文案全部改为 AIShot |
| **M4-final** | **2026-11-24** | **`aishot-m4-2026-11-24`** | `aishot-m4` | build-next（冻结） | `版本存档/AIShot-2026-11-24-m4-final/` | 便携配置、滚动条圆角、撤销固定 100、右键取色/取消、Alt+D |
| **M4+自动发送** | 2026-11-30 | （未打标签） | **`aishot-m4-autosend`** | **build_newstage** | — | 从 M4-final 拉出。AI 设置页新增「发送」分组：随图附带的提示词 + 「截图发给 AI 后自动发送」 |
| ~~newstage~~ | 2026-11-24 | （未打标签） | `aishot-newstage` | build_newstage | — | **已弃用（2026-11-30）**。9 站点目录、设置页分组多选、上传控件兜底；多站点分支保留在 git 里，未合并进 M4 线 |

## 当前开发约定

- 开发分支：`aishot-m4-autosend`（2026-11-30 从 `aishot-m4-2026-11-24` 拉出）
- 构建目录：`build_newstage`（当前源码就是 M4 线，直接在这里编）
- 成品目录：`build_final`（日常双击的地方，改完必须同步 exe 与 `translations/*.qm`）
- `build_final_newstage`：多站点分支的成品备份，暂时留着；那条线已弃用
- `build-next` 已冻结为 M4-final 的构建目录，不再往里编译
- `aishot-newstage` 分支保留（9 站点目录、上传兜底），但不再往里开发

编译命令：

```bash
cd /path/to/aishot
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY
taskkill //F //IM AIShot.exe
"/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" \
  --build build_newstage --config Release --target flameshot
cp build_newstage/src/Release/AIShot.exe build_final/AIShot.exe
cp build_newstage/src/Release/translations/*.qm build_final/translations/
```

### 如果 build_newstage 被误删，怎么重建

依赖（QtColorWidgets / KDSingleApplication / QHotkey）已从 `build-next/_deps` 拷过来，配合 `FETCHCONTENT_FULLY_DISCONNECTED=ON` 可以完全离线 configure：

```bash
cd /path/to/aishot
mkdir -p build_newstage && cp -r build-next/_deps build_newstage/_deps
rm -rf build_newstage/_deps/*-subbuild build_newstage/_deps/*-build
"/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" \
  -S . -B build_newstage -G "Visual Studio 17 2022" -A x64 \
  -DCMAKE_PREFIX_PATH=C:/Qt/6.9.3/msvc2022_64 \
  -DBUILD_AI_SELF_TEST=ON -DUSE_MP=ON -DUSE_BUNDLED_KDSINGLEAPPLICATION=ON \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON
```

全新目录首次全量编译约 1 分 40 秒；增量编译十几秒。

## 怎么退档

### 方式 A：只想拿回能跑的旧版程序（最快，10 秒）

```bash
cd /path/to/aishot
cp -r "版本存档/AIShot-2026-11-24-m4-final/"* flameshot/build_final/
```

覆盖后直接双击 `flameshot/build_final/AIShot.exe`，就是 M4-final 的行为。

### 方式 B：代码回退到某个标签（排查/对照用）

```bash
cd /path/to/aishot
git stash                                  # 有未提交改动时先收起来
git checkout aishot-m4-2026-11-24          # 临时切到存档点
# 需要重编就用 build_newstage（编译的是当前 checkout 的源码）
git checkout aishot-newstage               # 回开发线
git stash pop                              # 取回刚才的改动
```

### 方式 C：彻底放弃 newstage 的改动，回到 M4-final

```bash
cd /path/to/aishot
git checkout aishot-newstage
git reset --hard aishot-m4-2026-11-24
```

执行前确认没有想保留的改动；`reset --hard` 不可撤销。

## 打新存档的流程

1. 编译通过、功能验证完
2. `git add -A && git commit -m "..."`（提交信息写清改了什么）
3. `git tag aishot-<阶段>-<日期>`（例：`aishot-newstage-2026-12-05`）
4. 同步 `build_final` 的 exe 与 qm
5. `cp -r build_final "版本存档/AIShot-<日期>-<阶段>-final"` 并删掉里面的 `*.bak.exe` / `aishot.ini`
6. 在本文档「版本一览」补一行

## 便携版产物

| 文件 | 日期 | 对应版本 |
|---|---|---|
| `AIShot-便携版-2026-11-15.zip` | 2026-11-15 | 改名版（M4 中途） |
| `AIShot-便携版-2026-11-18.zip` | 2026-11-18 | M4-final 行为一致（md5 `598db1a6…`） |
