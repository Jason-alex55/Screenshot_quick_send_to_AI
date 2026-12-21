# AIShot 本地翻译模型组件

本仓库是 **AIShot**（Windows 截图、OCR 与翻译工具）的**本地翻译组件下载源**，供 AIShot 客户端按需下载离线翻译所需的运行库与模型权重。

- 仓库内容只有：`manifest.json`、`packages/` 下经过压缩的组件文件、以及本说明。
- **不含任何个人信息**：没有账号、邮箱、设备标识、使用记录、本机路径或用户数据。
- 本仓库不是新训练的模型；模型权重来自公开的 OPUS-MT（Marian）模型，转换为 CTranslate2 INT8 格式后随运行库一起分发。
- 本地翻译完全离线运行，不会上传截图或待翻译文本。

## 目录结构

```
manifest.json                    清单：组件、文件相对路径、大小、SHA-256
README.md                        本说明
packages/
  mt-runtime/
    ctranslate2.dll.qz           CTranslate2 推理运行库（Windows x64）
    libiomp5md.dll.qz            Intel OpenMP 运行库（CTranslate2 依赖）
  zh-en/   中文 → 英文 模型（model.bin / config.json / source.spm / target.spm / shared_vocabulary.json）
  en-zh/   英文 → 中文 模型
  zh-ja/   中文 → 日文 模型
  ja-zh/   日文 → 中文 模型
```

每个 `.qz` 文件是对应文件的压缩形式，解压后即为出现在 `manifest.json` 中 `path` 字段的原始文件。

## 组件清单

| 组件 ID | 说明 | 依赖 | 下载大小（约） | 解压后（约） |
|---|---|---|---:|---:|
| `mt-runtime` | 本地翻译基础组件（`ctranslate2.dll`、`libiomp5md.dll`） | — | 22.6 MB | 67.1 MB |
| `zh-en` | 中文 → 英文（OPUS-MT INT8） | `mt-runtime` | 70.7 MB | 82.5 MB |
| `en-zh` | 英文 → 中文（OPUS-MT INT8） | `mt-runtime` | 71.1 MB | 82.5 MB |
| `zh-ja` | 中文 → 日文（社区 OPUS-MT 微调版 INT8） | `mt-runtime` | 70.9 MB | 84.7 MB |
| `ja-zh` | 日文 → 中文（社区 OPUS-MT 微调版 INT8） | `mt-runtime` | 67.4 MB | 84.7 MB |

全部 5 个组件合计约 **302.8 MB**（解压后约 401.6 MB）。任意语言模型都依赖 `mt-runtime`，客户端在首次下载语言模型时会自动先安装基础组件。

## `manifest.json` 说明

```json
{
  "version": 1,
  "components": [
    {
      "id": "zh-en",
      "name": "中文 → 英文",
      "description": "OPUS-MT 中→英 INT8 模型，离线翻译使用",
      "requires": ["mt-runtime"],
      "files": [
        {
          "path": "translation/zh-en/model.bin",
          "url": "packages/zh-en/model.bin.qz",
          "size": 69513789,
          "sha256": "…",
          "encoding": "qcompress",
          "installedSize": 79567635,
          "installedSha256": "…"
        }
      ]
    }
  ]
}
```

字段含义：

- `requires`：依赖的组件 ID，必须先行安装；循环依赖不会出现。
- `path`：文件安装到本机后的相对路径（相对于 AIShot 的模型目录，Windows 默认位于 `%LOCALAPPDATA%\AIShot\AIShot\models\`）。
- `url`：相对仓库根目录（或 `baseUrl`）的下载地址。
- `size` / `sha256`：下载文件（`.qz`）的字节数与摘要，用于断点续传后的完整性校验。
- `encoding`：`qcompress`，表示 Qt `qCompress()` 兼容格式，见下一节。
- `installedSize` / `installedSha256`：解压后原始文件的字节数与摘要，移动到位前会再次校验。

### `.qz` 压缩格式（`encoding: "qcompress"`）

与 Qt 的 `QByteArray::qCompress()` 输出一致：

1. 前 4 字节：大端序的 **未压缩原始长度**（`uint32`）；
2. 之后：标准 **zlib 流**（含 zlib 头与 Adler-32 校验）。

Python 解包示例：

```python
import struct, zlib

raw = open("packages/zh-en/model.bin.qz", "rb").read()
expected_len = struct.unpack(">I", raw[:4])[0]
data = zlib.decompress(raw[4:])
assert len(data) == expected_len
assert __import__("hashlib").sha256(data).hexdigest() == installed_sha256
```

### 客户端如何使用

1. AIShot 从下载源地址读取 `manifest.json`（可在客户端设置里配置下载源；源码中对应 `translatePackagesUrl`）。
2. 用户在「设置 → 翻译 → 本地翻译组件」选择要下载的语言，客户端先安装 `mt-runtime`，再安装所选语言模型。
3. 下载支持 HTTP Range 断点续传（临时文件 `.part`）、取消；下载完成后校验 `sha256`，解压后校验 `installedSize` 与 `installedSha256`，再原子替换到目标路径。
4. 已下载组件可随时在设置中删除。`ctranslate2.dll` 为延迟加载，只在真正使用本地翻译时才载入；即使没有安装基础组件，OCR 与其他功能也能正常使用。

## 系统要求

- Windows 10/11 x64（组件内含 Windows 动态链接库，不适用于其他平台）。
- 模型由 CTranslate2 转换、以 CPU 运行，不依赖显卡或 CUDA。

## 模型来源与许可

本仓库仅对以下公开组件进行格式转换（转为 CTranslate2 INT8）与压缩打包，**各组件仍适用其原始许可**，使用时请遵守相应条款：

| 组件 | 原始来源 | 原始许可 |
|---|---|---|
| `zh-en` 模型 | Helsinki-NLP/opus-mt-zh-en | CC-BY-4.0 |
| `en-zh` 模型 | Helsinki-NLP/opus-mt-en-zh | Apache-2.0 |
| `zh-ja` 模型 | shun89/opus-mt-zh-ja（社区微调，原页面未声明许可证） | 未声明，请以原模型页为准 |
| `ja-zh` 模型 | shun89/opus-mt-ja-zh（社区微调） | Apache-2.0 |
| `ctranslate2.dll` | CTranslate2 | MIT |
| `libiomp5md.dll` | Intel(R) OpenMP Runtime Library | Intel 版权，按随发行版附带的 Intel 许可条款分发 |

说明：

- OPUS-MT 是 Marian NMT 系列模型，上述 Helsinki-NLP 模型通常要求在使用或再分发时保留署名（CC-BY-4.0）。
- `shun89/opus-mt-zh-ja` 在原模型页未给出许可证声明，因此本仓库不对该模型授予任何额外许可；若您计划二次分发或用于商业产品，请自行向原作者确认。
- 本仓库的打包方式与 `manifest.json` 属于 AIShot 的组件管理格式，不改变原模型的版权与许可。

## 已知限制

- 仅支持 **中 ↔ 英、中 ↔ 日** 四个方向；其他语言请在 AIShot 中改用受支持的在线 AI/API 翻译。
- 模型为 INT8 量化版本，体积更小、CPU 速度更快，但译文质量可能略低于原始 FP32 模型。
- `zh-ja`、`ja-zh` 为社区微调模型，短词或专业术语的翻译可能出现偏差（属于原模型能力上限）。
- 本组件面向截图文字、界面文案、短句翻译等场景，**不能替代人工翻译**；请勿用于法律、医疗、安全等对准确性有严格要求的正式用途。
- 本地翻译质量与速度受 CPU 性能影响；低功耗设备上的首次加载和长文本翻译可能稍慢。

## 更新与反馈

- 所有组件的路径、大小与校验值都写在 `manifest.json` 中，客户端始终按清单校验，任何文件更新都会同步发布新的清单。
- 本仓库只承载 AIShot 客户端所需的下载文件；使用问题与反馈请通过 AIShot 项目渠道提交。
