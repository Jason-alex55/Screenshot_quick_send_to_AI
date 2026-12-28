# 本地 OCR 与原位翻译（`src/translate/`）

截图文字识别在本机完成。默认本地翻译也在本机运行。手动选择 DeepSeek API 后，待译文本会发给配置的接口，截图仍留在本机。译文绘制在当前选区，原图始终保留。

- **OCR**：PP-OCRv5 mobile 检测 + 识别模型，经 ONNX Runtime C++ API 推理（`ocrengine.cpp`）。
- **翻译**：默认用 Marian OPUS-MT 四方向本地模型，转成 CTranslate2 INT8 后加载（`mtengine.cpp`）：`zh-en`、`en-zh`、`zh-ja`、`ja-zh`。也可在设置里选 DeepSeek API（`deepseekengine.cpp`）：OCR 仍在本机完成，只把识别出的文字发给接口，任何失败都会自动回退本地模型。
- **段落级翻译**：同一段落里折行的多行先拼成完整句子再送翻译，保留跨行语义；译完按原各行宽度比例拆回对应行。
- **译文排版**按原字迹估计字号、字重、字色和对齐。邻近留白只作有限扩展，完整译文排不下时保留该段原文。
- **背景修复**按周围颜色选用纯色、渐变或局部笔画修复。边缘连续线条会尽量保留，复杂纹理无法保证还原。

## 代码结构

| 文件 | 作用 |
| --- | --- |
| `ocrpreprocess.*` | 识别前预处理：小图平滑放大、低对比度拉伸、轻量锐化（均分多线程） |
| `ocrengine.*` | 检测 + 识别推理、CTC 贪心解码、坐标回写原始截图坐标 |
| `textanalysis.*` | 语言判定、方向推断、阅读顺序（行 / 块 / 段落）；`planTranslation` 按段落合并折行并拼接原文 |
| `translationpolicy.*` | 判断界面、招聘、结账等语境，处理短标签术语、代码和路径保护 |
| `mtengine.*` | SentencePiece 编码后检查长度，长句按标点、空格或中段拆开，再分批送入本地模型 |
| `deepseekengine.*` | 可选 DeepSeek Chat Completions 后端：按段落 id 组 JSON 请求、解析 id→译文、超时/HTTP/格式错误信息 |
| `backgroundfill.*` | 文字周围环带采样、Lab 中位数纯色 / 线性渐变判断、文字颜色估计 |
| `translationlayout.*` | 以 Unicode 断行位置分配各段文字，按原图像素缓存字形位置，预览和导出共用 |
| `inlinetranslator.*` | 覆盖层内翻译控制器：发起 OCR → 段落规划 → 翻译 → 生成分层模型；提供 `paintOverlay` 给覆盖层直接绘制，维护状态、耗时与错误 |
| `ocrtextpanel.*` | 文字识别侧边面板：只读文本框 + 「复制全部」，优先贴在选区右侧，空间不足时放左侧，不越出覆盖层 |
| `translateservice.*` | 单例调度：后台线程串行使用各引擎，内存翻译缓存（2048 条），预加载 |
| `translateconfigwidget.*` | 设置 → 翻译：本地/DeepSeek 翻译引擎选择与 API 配置、OCR/翻译说明、自动翻译、工具栏按钮、预加载、默认方向、模型目录 |
| `translatetest.*` | `--ocr-test`、`--translate-test` 自检 |
| `translateflowtest.*` | `--translate-ui-test`、`--translate-e2e-test` 端到端自检 |
| `componentstore.*`、`componentdownloadtest.*` | 本地翻译组件清单解析、按需下载/校验/续传/删除与 `--translate-download-test` 自检 |
| `modelruntime.*`、`ct2delayload.cpp` | 模型根目录/运行时路径解析、`ctranslate2.dll` 延迟加载钩子 |
| `../tools/translate/` | 工具栏 `TranslateTool` 与老配置按钮列表兼容（`ensureTranslationToolbarEntry`） |
| `../tools/ocr/` | 工具栏「文字识别」`OcrTool`（`TYPE_TEXT_OCR` / `REQ_TEXT_OCR`）与老配置补插（`ensureOcrToolbarEntry`） |

`translationwindow.*`、`translateview.*`（旧的独立结果窗口）已删除；`flameshot.cpp` 里“导出后弹出结果窗”的钩子也已移除，自动翻译改由覆盖层在选区稳定后直接触发。

## 覆盖层内交互

- 译文用约 165 毫秒淡入，遵循系统动画偏好。鼠标在译文上移动或停留均不显示提示。

- 框选后点击「翻译」，后台依次识别、翻译文字。操作持续超过 140 毫秒时，截图工具栏底部显示主题色进度环和当前步骤，开始翻译后显示实际段数。成功时直接收起，切换原图和译文时不再弹出状态框。错误或无需翻译的说明在工具栏内保留 4.2 秒。
- 完成后译文直接覆盖在选区上；再点一次「翻译」在译文 / 原图之间切换（不会重新 OCR）。改动或重画选区会让旧译文失效并清除。
- 显示译文时按 Enter / 点复制 / 保存 / 贴图 / 送 AI 等导出路径都会带上译文：`CaptureWidget::translatedSelectionImage()` 在带标注的选区底图上重绘译文层；隐藏译文切换为原图时导出原图（逐像素一致）。
- 设置项 `translateAutoAfterCapture` 打开时：选区拖放结束约 0.28 秒后自动开始识别与翻译并原地显示，用户直接按 Enter 复制译文即可。
- 翻译方向取设置里的 `translateTargetDirection`（`auto` 或四方向之一）；同一选区下改了方向再点「翻译」会复用 OCR 结果只重跑翻译。
- 点击「文字识别」只运行本地 OCR。等待时在截图工具栏显示识别进度，结束后在选区旁显示跟随主题的只读面板。标题显示行数，支持拖选、Ctrl+C 和「复制全部」，复制反馈在按钮内显示。无文字或失败时在面板内显示原因。再次点击「文字识别」可收起面板或忽略仍在处理的结果。改变选区、开始翻译或关闭面板都会丢弃旧结果。
- 设置 → 翻译 中的 `translateAutoAfterCapture` 开关文案为「截图后自动翻译（框选完成后直接在原图位置显示译文）」，开启后选区拖放完成约 0.28 秒自动执行识别 + 翻译。说明文字为「使用本地OCR与本地翻译模型，截图和文字不会上传到网络。」选 DeepSeek API 后说明改为「使用本地OCR与 DeepSeek API 翻译，截图不会上传，但识别出的文字会发送到 DeepSeek 服务器。」
- 设置 → 翻译 → 翻译引擎：`本地模型（默认，离线可用）` / `DeepSeek API（失败时自动回退本地模型）`。选 DeepSeek 后启用下面的 API Key（密码框）、接口地址（默认 `https://api.deepseek.com`）、模型（默认 `deepseek-chat`），修改后自动保存；未选时这些字段禁用。请求用 `response_format=json_object`，把段落组作为 `{id: 原文}` JSON 发给模型并要求按相同 key 返回 JSON；缺失的 id 继续交给本地模型补齐。翻译控制器保留引擎与耗时详情，截图工具栏不显示技术统计。API 缓存按接口、模型、方向、选区内的待译段落和段落编号区分。本地回退独立缓存。
- 设置窗口的设置项正文（开关、标签、输入框、下拉框、按钮等）统一调大为 11 pt（原来跟随系统默认 9 pt），标题与侧栏保持原字号。
- 工具栏上的「滚动长截图」「翻译」「文字识别」都受 **设置 → 自定义界面 → 工具栏按钮** 控制：取消勾选后不会再被强制加回。老配置第一次启动时由 `toolbarToolsMigrated` 一次性补入新工具并写回按钮列表，之后以用户保存的列表为准；设置 → 翻译 的「在截图工具栏显示「翻译」按钮」开关与该按钮列表双向同步。

## 段落合并与行宽布局

1. **结果归属**　文字识别和翻译共用进程内递增的请求编号。新截图窗口不重用旧窗口的编号。收到响应还需匹配当前请求，译文另核对方向。
2. **段落边界**　同一行先按字高、间距、垂直重叠和语言衔接拼合英文片段，再区分栏与单元格。跨行合并检查左侧对齐、置信度及续句特征，包括复合形容词后紧接小写名词的情况。菜单与正文的区分仍依赖启发式规则。
3. **语境与翻译**　仅在选区存在明确且无冲突的领域词时采用相应术语表。DeepSeek 提示词约束每个条目只翻译自身内容。本地引擎按句处理，超长句继续拆分，避免整段超过模型输入限制。本地英译中会在普通文本中展开部分年代缩写和车辆变速箱用语，受保护的代码与路径不参与改写。
4. **排版与回退**　`splitTranslationAcrossLines` 按字形宽度和 Unicode 断行位置分配译文。连续正文沿原行左缘绘制，尽量统一字号，只有独立区域允许额外换行。若任一行在可读字号下无法完整绘制，该段保留原文。其余段落正常显示。全部无法排下时在已有工具栏内说明原因。
5. **合成**　清除原字与绘制译文分别使用背景修复区和排版区。完整译文占用行数减少时才清除空余原行。显示与导出使用相同的文字位置和字号。

## 构建依赖

依赖不随仓库提交（DLL 约 90 MB）。构建时按以下顺序查找 `AISHOT_DEPS_DIR`：

1. CMake 缓存 / `-DAISHOT_DEPS_DIR=...`
2. 环境变量 `AISHOT_DEPS_DIR`
3. 默认 `<仓库上级目录>/AI_shot_deps`（即 `../AI_shot_deps`）

缺少任一库或头文件会在 CMake 配置阶段直接报错并指出缺的文件。目录布局：

```
AI_shot_deps/
  ort-headed/
    include/onnxruntime_cxx_api.h ...       # ONNX Runtime 1.32.0 头文件（session/*.h 也平铺在 include 根）
    onnxruntime.lib
    onnxruntime/capi/onnxruntime.dll        # 22.6 MB
  ct2-src/include/ctranslate2/...           # CTranslate2 4.9.3 头文件（含 third_party/spdlog/include）
  ct2-import/ctranslate2.lib                # 由 ctranslate2.dll 的导出表生成的导入库
  ct2/ctranslate2/ctranslate2.dll           # wheel 内的预编译 DLL
  ct2/ctranslate2/libiomp5md.dll
  sp199/sentencepiece/src/...               # SentencePiece 0.1.99 源码头（自带 protobuf-lite）
  sp-build/src/Release/sentencepiece.lib    # 同源码静态编译（SPM_ENABLE_SHARED=OFF）
```

要点（踩过的坑）：

- **CTranslate2** 直接用 PyPI wheel 里的 `ctranslate2.dll`：`dumpbin /exports` 导出符号 → 生成 `.def` → `lib.exe -machine:x64 -def:... -out:ctranslate2.lib`，避免在无子模块 / 无 Intel OpenMP 的环境里从头编译。运行时必须同时带上 `libiomp5md.dll`。
- **SentencePiece** 用 PyPI sdist 0.1.99（内置 protobuf-lite 与 absl），`-DSPM_ENABLE_SHARED=OFF -DSPM_BUILD_TEST=OFF -DSPM_ENABLE_TCMALLOC=OFF` 编出静态库；0.2.x 的 sdist 不自带 protobuf，需另配依赖。
- 构建后自定义目标 `aishot_translate_runtime` 仍把 `onnxruntime.dll`、`ctranslate2.dll`、`libiomp5md.dll` 复制到 `AIShot.exe` 同目录，方便开发和测试直接运行。正式分发的“基本安装包”只需要内置 `onnxruntime.dll`（以及 OCR 模型）；`ctranslate2.dll` + `libiomp5md.dll` 已改为 `/DELAYLOAD:ctranslate2.dll` 延迟加载，作为可下载的「本地翻译基础组件」由用户在 设置 → 翻译 → 本地翻译组件 里按需安装。`ct2delayload.cpp` 在第一次真正用到 CTranslate2 时从 `<modelsRoot>/runtime/` 显式先加载 `libiomp5md.dll`、再加载 `ctranslate2.dll`（`LOAD_WITH_ALTERED_SEARCH_PATH`）；若那里没有 DLL 则回退到 exe 同目录（开发/测试用），都没有时 `MtEngine` 在触碰任何 CTranslate2 符号前就返回“未安装本地翻译基础组件”的中文提示，DeepSeek API 模式完全不受影响。

## 模型文件与安装

模型与程序分离，可单独替换 / 升级。模型根目录解析顺序：

1. 环境变量 `AISHOT_MODELS_DIR`
2. 设置项 `translateModelsDir`（设置 → 翻译 → 模型文件 → 修改模型目录）
3. 默认 `%LOCALAPPDATA%/AIShot/AIShot/models`（`QStandardPaths::AppLocalDataLocation`）

```
models/
  ocr/
    det.onnx            4.8 MB   PP-OCRv5 mobile det（输入动态尺寸，输出概率图）
    rec.onnx           16.6 MB   PP-OCRv5 mobile rec（元数据 character 自带 18383 字符，含 180 个假名）
  translation/
    zh-en/  en-zh/  zh-ja/  ja-zh/
      model.bin                CTranslate2 INT8 权重（每方向 79~81 MB）
      config.json
      shared_vocabulary.json
      source.spm
      target.spm
```

- 用 PP-OCRv5 而不是 v3/v4：v3/v4 中文字典只有个位数假名，日文「設定を開く」会被认成「設定左開<」。v5 字典同时覆盖中日文，一个识别模型即可处理中英日混排。
- 翻译模型来源：`Helsinki-NLP/opus-mt-zh-en`、`Helsinki-NLP/opus-mt-en-zh`、`shun89/opus-mt-zh-ja`、`shun89/opus-mt-ja-zh`（从 hf-mirror 取原始 Marian 权重），再用 CTranslate2 的 `TransformersConverter` 转 INT8。需要 `transformers 4.57.1 + torch(cpu)`；4.46.3 会因 `dtype` 关键字报错，5.x 缺 torch 绑定。
- **中↔日微调模型的两个坑**：
  1. SentencePiece raw encode 不加 EOS，CTranslate2 必须在源 token 末尾手动追加 `"</s>"`，否则解码器会复读（「Hello hello, world world!」）。
  2. 这两个微调模型依赖解码器起始位置的 `<pad>` 嵌入，而 CTranslate2 的零起始嵌入会让输出只剩「。」。转换时需要把 `shared.weight[pad_id] * sqrt(d_model)` 加到 `decoder.position_encodings.encodings[0]` 再保存（当时的 `ZeroStartConverter`）。
- 缺少模型时保留原图，并在工具栏中简要提示。某个方向加载失败不会卸载已常驻的另一个方向。

## 本地翻译组件按需下载

本地翻译模型（以及 CTranslate2 运行时）不再要求随安装包分发，而是按组件下载：

| 组件 id | 内容 | 下载大小（`.qz`） | 安装后大小 | 安装位置（相对模型根目录） |
| --- | --- | --- | --- | --- |
| `mt-runtime` | `ctranslate2.dll`、`libiomp5md.dll` | 22.6 MB | 67.1 MB | `runtime/` |
| `zh-en` / `en-zh` | `model.bin`、`config.json`、`source.spm`、`target.spm`、`shared_vocabulary.json` | 约 70.7–71.1 MB | 82.5 MB | `translation/<id>/` |
| `zh-ja` / `ja-zh` | 同上 | 约 70.9 / 67.4 MB | 84.7 MB | `translation/<id>/` |

- **清单 `manifest.json`**：`{ version: 1, components: [{ id, name, description, requires: [...], files: [{ path, url, size, sha256, encoding, installedSize, installedSha256 }] }] }`。`path` 是相对模型根目录的安装路径，`url` 相对下载源根地址（也可写绝对 URL），`requires` 声明依赖（四个语言方向都依赖 `mt-runtime`）。`size` / `sha256` 针对下载到的压缩文件；`encoding: "qcompress"` 表示文件是 Qt `qCompress` 兼容格式（4 字节大端原始长度 + zlib 流），下载后由 `qUncompress` 解压，校验 `installedSize` 与 `installedSha256` 再把解压结果改名到最终路径。不带 `encoding` 时按原样落盘。`packaging/model-packages/build.py` 从本机模型和构建输出生成可直接上传的目录：`manifest.json` + `packages/<组件>/<文件>.qz`。
- **下载实现 `componentstore.*`**：`ComponentStore` 单例负责拉取清单、维护队列、逐文件下载。点任一语言方向时先把未安装的依赖（`mt-runtime`）排到前面，基础组件下载好后再下语言文件；已存在且大小一致的文件直接跳过。下载使用临时 `.part` 文件 + HTTP `Range` 断点续传（服务器忽略 Range 返回 200 时自动清空重下），完成后校验字节数和 SHA-256，通过才 rename 到最终位置；失败保留明确错误，可点重试；`取消` 会中止当前请求但保留 `.part` 以便续传。`删除` 只删清单列出的文件并清理空目录，不会递归删其他内容。
- **路径与配置**：下载源地址解析顺序为环境变量 `AISHOT_TRANSLATE_PACKAGES_URL` → 配置项 `translatePackagesUrl`（默认 `https://www.modelscope.cn/models/Jasonazur/aishot-models/resolve/master/`；显式留空则设置页显示明确提示）。模型根目录沿用上面的 `AISHOT_MODELS_DIR` → `translateModelsDir` → 默认目录。下载源指向 ModelScope（魔搭社区）公开仓库 `Jasonazur/aishot-models` 的 `resolve/master/` 路径，仓库根目录有 `README.md` 说明清单格式、许可与隐私说明，上传脚本 `packaging/model-packages/upload_modelscope.py` 可以重复运行（更新已上传文件）。
- **设置界面**（设置 → 翻译 → 本地翻译组件）：按清单动态列出每个组件的名称、说明、大小与状态（未安装 / 排队 / 下载中带进度条与百分比 / SHA-256 校验中 / 已安装 / 失败原因），按钮按状态切换为 下载 / 重试 / 取消 / 删除（删除会二次确认）。底部显示当前下载源、清单加载状态、已安装数量与「刷新列表」。首次显示该页时才拉取清单（测试环境未显示页面或未配置地址时不发网络请求）。下载完成后「模型文件」状态会同步刷新。
- **打包脚本**：`python packaging/model-packages/build.py [--models-dir ...] [--runtime-dir ...] [--out build/model-packages] [--clean]`。默认读取 `%LOCALAPPDATA%/AIShot/AIShot/models/translation/*` 与 `build/src/Release/{ctranslate2,libiomp5md}.dll`，生成可直接整目录上传到 ModelScope 的 `build/model-packages/`（当前下载总大小约 302.8 MB，原始解压后约 401.6 MB，含 5 个组件 22 个 `.qz` 文件；目录里另有 `README.md` 模型说明，上传前不要放任何本机文件或个人信息）。上传后仓库地址见 `https://www.modelscope.cn/models/Jasonazur/aishot-models`。
- **自检**：`AISHOT_TRANSLATE_PACKAGES_URL=<下载源> AIShot.exe --translate-download-test` → `%TEMP%/aishot-translate-download-test.txt`。用临时 `AISHOT_MODELS_DIR` 清空环境，验证清单 5 组件、`zh-en` 依赖 `mt-runtime` 且先下载运行时、文件落盘、字节数、删除组件（语言包删除保留共享运行时、运行时删除 DLL 文件）；若可执行文件旁没有开发用 DLL，还验证缺运行时给出中文提示而不是崩溃。

## 处理流水线

1. 点击翻译或自动触发后，后台预处理图片并检测文字。小选区的预处理和检测共用总放大上限，默认最多放大两倍。识别从预处理图裁剪，解码后将位置映射回选区，再整理阅读顺序。
2. 仅在内存保留上一份成功的 OCR 结果和图像摘要，识别参数、模型目录及像素一致时可直接复用。小字或低置信度的短行每图最多重识别两次，每行最多一次。双栏正文按栏阅读，短表格按行保留独立单元格。
3. `planTranslation` 合并同段折行。按语境匹配短标签，其余交给所选引擎。快捷键、代码等由规则识别，本地翻译跳过这些片段，API 路径先替换为占位符，返回后还原。缺失或重复的占位符触发该段本地回退。本地缓存按模型根目录、方向、语境和原文区分。
4. `applyGroupTranslations` 按原行可用宽度分配译文。`InlineTranslator::paintOverlay` 在截图与标注上先画背景修复层，再按缓存位置画矢量文字。
5. 导出（Enter / 复制 / 保存 / 贴图 / AI）走 `CaptureWidget::pixmap()`：译文显示中会先取当前选区底图（含用户标注），再用同一个 `paintOverlay` 以 1:1 像素叠一层。`composite(false)` / 隐藏译文时逐像素等于原图。

## 配置项（`confighandler.cpp`）

| 键 | 默认 | 说明 |
| --- | --- | --- |
| `translateShowButton` | `true` | 工具栏显示「翻译」按钮。关闭后仍可通过自动触发使用 |
| `translateAutoAfterCapture` | `false` | 框选完成后约 0.28 s 自动识别并原地显示译文 |
| `translateTargetDirection` | `"auto"` | `auto` / `zh-en` / `en-zh` / `zh-ja` / `ja-zh` |
| `translatePreloadOcr` | `true` | 启动约 0.9 s 后在后台加载 OCR（约 22 MB 模型，实测加载 0.7~0.8 s） |
| `translatePreloadModels` | `false` | 启动约 1.2 s 后在后台预加载默认方向的翻译模型（约 80 MB 模型、常驻约 250 MB 内存，实测加载 0.65~0.75 s） |
| `translateModelsDir` | `""` | 留空用默认模型根目录；填了优先于默认路径（环境变量 `AISHOT_MODELS_DIR` 优先级最高） |
| `translateBackend` | `"local"` | `local`（默认，只用本地模型）或 `deepseek`（DeepSeek API，未填 Key/网络失败/返回异常时自动回退本地） |
| `translateDeepSeekApiKey` | `""` | DeepSeek API Key；以明文保存在本机 ini 配置里 |
| `translateDeepSeekBaseUrl` | `"https://api.deepseek.com"` | 接口根地址，自动补 `/chat/completions`（也接受已带 `/v1` 或完整路径） |
| `translateDeepSeekModel` | `"deepseek-chat"` | 请求使用的模型名 |

## 自检与实测

```
AIShot.exe --ocr-test            -> %TEMP%/aishot-ocr-test.txt
AIShot.exe --translate-test      -> %TEMP%/aishot-translate-test.txt
AIShot.exe --translate-ui-test   -> %TEMP%/aishot-translate-ui-test.txt
AISHOT_TRANSLATE_PACKAGES_URL=<源> AIShot.exe --translate-download-test
                                 -> %TEMP%/aishot-translate-download-test.txt
AIShot.exe --translate-e2e-test  -> %TEMP%/aishot-translate-e2e-test.txt
```

端到端场景过滤：`AISHOT_TRANSLATE_E2E_ONLY=zh-first,en-preload,ja-auto,zh-ja,dark,short,mixed-zh-en,mixed-zh-ja,paragraph,sentences,long,gradient,complex,lowconf,perf,dpi`。
DPI 场景用 `QT_SCALE_FACTOR=1.25` / `1.5` 配 `AISHOT_TRANSLATE_E2E_SCREEN=1`、`AISHOT_EXPECT_DPR=1.25` 运行（Qt 6 对主屏保持自己的 DPR，缩放因子体现在次屏上）。失败返回码 2；每个场景的 `composed-*`（扁平结果）和 `overlay-*`（在源图上直接叠画层的输出）存到 `%TEMP%/aishot-translate-*.png`。

在参考机（**AMD Ryzen 5 3550H，4 核 8 线程，2019 年低功耗移动 CPU，Windows，Qt 6.9.3 Release**）上：

| 测试 | 结果 |
| --- | --- |
| `--ocr-test` | 16/16 |
| `--translate-test` | 60/60（新增 DeepSeek 地址拼接、JSON 解析/残缺 key/非 JSON 拒绝、本地 mock 服务请求头与结果、HTTP 401 错误、缺 Key 拒绝） |
| `--translate-ui-test` | 62/62（新增自定义工具栏取消勾选/一次性迁移/翻译总开关同步断言） |
| `--translate-e2e-test` | 124/124（含 `paragraph` 段落场景、`sentences` 多句段落场景与英文独立控件不合并断言） |
| `--translate-download-test`（本地 HTTP 服务器，带 Range） | 18/18（清单解析、依赖排序、下载/解压/校验/落盘、删除；移走 exe 旁 DLL 时多 1 项，验证缺运行时中文提示且程序可正常启动） |
| DPI 125% / 150%（screen 1） | 各 8/8 |
| 旧功能 `--scroll-test` / `--scroll-ui-test` / `--scroll-e2e-test` / `--pin-dpi-test` | 全部返回 0 |

1080p 性能场景（1920×1080 白底页面、5 行、101 个汉字，模型均已加载；现在一次点击同时做 OCR + 翻译）：

| 指标 | 规格目标 | 实测 |
| --- | --- | --- |
| OCR 总计 | 150~600 ms | **~0.9~1.1 s**（预处理 ~40 / 检测 ~350 / 识别 ~560~650） |
| 本地翻译（5 段批量） | 50~500 ms | **~0.39~0.48 s** |
| 点击翻译到原地显示（含 OCR） | ≤ 2000 ms | **~1.4~1.7 s** |

**关于 OCR 超出 600 ms**：检测已从原生 1920×1088（约 1.3 s）降到 1024×576（约 0.31 s），预处理从 162 ms 降到约 31 ms；剩下是 PP-OCRv5 mobile rec 的 fp32 卷积本体，在这颗 4 核低功耗 CPU 上仅 5 行识别就要 0.55 s 左右（QDQ / 校准静态 int8 只快约 10% 且丢字，未采用）。所以 `--translate-e2e-test` 的 OCR 断言在本机放宽为 2 倍预算（≤1200 ms）并打印分项；翻译与点击到显示严格按规格断言。

其他优化与取舍：

- 翻译用贪心解码（`beam_size=1`）+ `repetition_penalty=1.05`。去掉重复惩罚会出现「保存保存」「取消取消」，必须保留。
- 英→中模型（Helsinki `opus-mt-en-zh`）是多目标语言模型，必须在源 token 最前面加 `>>cmn_Hans<<` 目标语言标记（加载时按模型的 `shared_vocabulary.json` 自动检测）。不加标记时单个英文单词会反复循环（`Settings`→「设置设置设置…」）且词义漂移（`Open`→「开放」）；加上后实测 `Settings/Open/Help/Cancel/Save/Search` → 设置/打开/帮助/取消/保存/搜索。中→英、中→日、日→中模型词表没有该标记，不受影响。
- 段落合并改用 `InlineTranslator` 传入的渲染模型墨迹框，避免把间距较大的独立控件并成一句（例如「Open Settings」与「Save as...」曾被合成「打开设置另存为。」）。
- 自动判定为日文方向（整图含假名）时，纯汉字标签（「設定」「検索」等无法与中文区分）也按日文参与翻译；用户显式指定方向时混合中文行仍保持原样。
- CTranslate2 线程数取物理核数（逻辑核数一半），延迟稳定在 384~460 ms。
- ONNX Runtime 关闭空闲自旋（`session.*.allow_spinning=0`），避免界面线程在回包绘制时被饿住。
- 预处理按行并行；共享图像先 `scanLine(0)` 触发 detach 再交给工作线程。

## 已知限制

- 极长译文落在**单行**短原文上时，字号会缩得很小（最小 4 px）并触及字距上限；这是“行宽不变、单行显示”的必然结果。多行段落会按行宽比例拆分，表现好得多。
- 段落合并依赖墨迹框间距（≤ 1.1×墨迹行高）；行距非常紧的列表项仍可能与上一行合并，行尾标点/极短尾行靠相邻行墨迹间距判断。
- 多句段落按句分别翻译后拼接，个别英文句末缺标点时中文句间可能少一个标点（如「我是说,你知道的只要我得到某个地方。」），属于模型输出本身；模型在单句较长时偶尔出现措辞生硬也属模型上限。
- 中→日与日→中使用的是社区微调模型（`shun89/opus-mt-zh-ja`、`opus-mt-ja-zh`），单词级翻译质量受模型本身限制（用 transformers 跑原始 HF 模型结果相同，例如「截图」→「概略」），属于模型能力上限而非转换或解码问题。
- 英文墨迹框与中文检测框留白差异较大；若 OCR 换成别的检测模型，段落合并阈值需要重新确认。
- 渐变背景按主轴线性近似；复杂纹理 / 照片背景会回退为纯色补丁。
- 同时只常驻一个翻译方向；切换方向需要重新加载约 0.7 s。
- 全屏检测分辨率上限为长边约 1024 px；4K 截图上物理字号极小的文字可能漏检。
- 选择 DeepSeek API 时依赖网络：识别出的文字（不含截图图片）会发送到所填接口地址；延迟取决于网络和模型（通常 1~3 秒，不保证 2 秒内），断网或失败会自动回退本地模型。API Key 以明文存在本机配置文件中，不要用于共享电脑；使用 API 会产生 DeepSeek 账户费用。
- 低置信度行只做提示与标记，不会自动改用其他模型重识别。
- 端到端测试使用合成图（白底 / 深色 / 渐变 / 复杂背景 / 按钮页 / 模糊小字 / 段落页 / 1080p 性能页），未包含真实网页截图的回归样本。
- 覆盖层内译文固定按截图原始像素 1:1 显示，没有旧结果窗的缩放 / 平移控件；多显示器场景不再有窗口摆放问题（`multimonitor` 场景仅保留一条说明）。
- 目前构建强依赖 `AI_shot_deps`（见上），没有无翻译功能的降级构建开关。
