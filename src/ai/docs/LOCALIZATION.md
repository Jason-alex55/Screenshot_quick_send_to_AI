# 界面本地化（汉化）说明

本文件记录 AIShot 界面中文化的**已验证**实现方式、运行时加载条件、以及新增文案的正确做法。
改动任何 `tr("...")` 文案、翻译文件或语言设置前，先读这一页。

## 一、涉及的三套文案来源

| 来源 | 文件 | 覆盖范围 | 状态 |
|---|---|---|---|
| Flameshot 上游 | `data/translations/Internationalization_zh_CN.ts` | 截图、编辑工具、设置、托盘等原生界面 | 已有完整中文（本次补齐 54 条缺口） |
| AIShot 新增 | 同一个 `Internationalization_zh_CN.ts`（`AISearchTool` / `AiConfigWidget` / `AiConversationWindow` 三个新 context） | AI 搜按钮、AI 配置页、AI 对话小窗 | 本次新增 |
| Qt 自带 | 部署为 `<exe>/translations/qt_zh_CN.qm` | 标准对话框按钮（是/否/确定/取消/保存/不再询问）、QFileDialog | 本次新增 |

Qt 6.9 安装目录里的 `qt_zh_CN.qm` 只有 99 字节，是个空壳；真正的中文串在
`qtbase_zh_CN.qm`（147 KB）。所以构建时把它**改名**拷贝成 `qt_zh_CN.qm`，
`QTranslator::load("qt_zh_CN")` 才能命中。

## 二、运行时加载条件（缺一即静默回退英文）

1. **翻译文件必须在 exe 旁边**：Windows 上 `PathInfo::translationsPaths()` 只返回
   `<exe dir>/translations` 一个路径。
   `src/CMakeLists.txt` 的 POST_BUILD 负责把 `build-*/src/translations/*.qm`
   和 Qt 的中文catalogue 拷到 `$<TARGET_FILE_DIR:flameshot>/translations/`。
   缺这一步时程序能正常启动，界面全英文，且只在有控制台时打一句
   `No Flameshot translation found for ...`——GUI 子系统下看不到，容易误判"翻译没生效"。
2. **语言开关**：`%APPDATA%\AIShot\AIShot.ini` → `[General] uiLanguage=zh_CN`。
   默认值是 `auto`（跟随系统区域，中文 Windows 解析为 `zh_CN`）。
   设为 `en` 会强制英文；设为 `auto` 时若系统是中文但找不到 `zh_CN.qm`，
   会先尝试同语言前缀（`zh_*`），再回退英文。
3. **qm 必须是编译产物**：构建时 `qt6_add_translation` + `lrelease` 自动生成，
   不要手改 `.qm`。

## 三、新增／修改文案的正确做法

```bash
# 1. 源码里一律用 tr("English source")，不要硬编码中文
# 2. 重新提取（会标记新条目为 unfinished）
"C:/Qt/6.9.3/msvc2022_64/bin/lupdate.exe" src -ts data/translations/Internationalization_zh_CN.ts
# 3. 在 ts 里补 <translation>，去掉 type="unfinished"
# 4. 正常构建，lrelease 会打印 "Generated N translation(s) (N finished and 0 unfinished)"
```

核对 qm 是否真的带上了中文（不依赖界面）：

```bash
"C:/Qt/6.9.3/msvc2022_64/bin/lconvert.exe" \
  -i build_newstage/src/Release/translations/Internationalization_zh_CN.qm -o /tmp/verify.ts
grep -c "AI 对话" /tmp/verify.ts     # 期望 > 0
```

## 四、已验证 / 未覆盖

已验证（2026-11-08）：

- `lrelease` 统计：526 finished / 0 unfinished（原 472 + 新增 54）。
- `lconvert` 反编译 `build_newstage/src/Release/translations/Internationalization_zh_CN.qm`，
  能读到 `AIShot AI Chat → AIShot AI 对话` 等新条目。
- 真机启动 `flameshot.exe full -p <png>`，控制台输出「捕获已保存为 ...」；
  屏幕上的截图冲突提示框为中文，按钮为「是(Y) / 否(N) / 不再询问」——
  说明 Flameshot catalogue 与 Qt 标准按钮 catalogue 都生效。
- AI 对话小窗的文案（标题、发送、置顶、刷新、出错/已取消）只做了 qm 内容核对，
  未逐一截图确认（窗口需拉起 WebView2）。

未覆盖：

- `zh_HK` / `zh_TW` 及其余 46 种语言没有补充 AIShot 新增的 54 条，会回退英文。
  需要时把本次新增条目复制进对应 ts 并翻译即可。
- `openaiadapter.cpp` 里的错误串仍是硬编码英文（`No image to send.` /
  `Invalid API key (401).` 等）。API 模式当前关闭（`aiChatEnabled=false`），
  重新启用 API 通道时需一并 `tr()` 化。
- 托盘提示、`flameshotdaemon.h` 里 `QStringLiteral("AIShot Info")` 这类
  非 `tr()` 包裹的常量仍为英文（产品名本身不译）。
