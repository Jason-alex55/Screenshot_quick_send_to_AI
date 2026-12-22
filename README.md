<div align="center">

<img src="data/img/app/flameshot.svg" width="96" alt="AIShot" />

# AIShot

**截图，然后直接问 AI。**

基于 [Flameshot](https://github.com/flameshot-org/flameshot) 改造的 Windows 截图工具：
截完图不用另存、不用切换浏览器，图直接进网页版 AI 的对话框。

</div>

## 下载

Windows 10 / 11 x64 安装包：

- **[下载 AIShot 15.0.0 安装包](https://github.com/Jason-alex55/Screenshot_quick_send_to_AI/releases/download/v15.0.0/AIShot-Setup-15.0.0.exe)**（约 47 MB）
- 其他版本与更新说明见 [Releases](https://github.com/Jason-alex55/Screenshot_quick_send_to_AI/releases)。

安装包内置 OCR 模型与运行库；本地翻译模型（中英日四向）在 设置 → 翻译 → 本地翻译组件 里按需下载。

## 它解决什么问题

平时截图问 AI 的流程是：截图 → 存文件 → 打开浏览器 → 找对话框 → 上传图片 → 输入问题。
AIShot 把中间五步并成一步：截完图点「AI 搜索」，图已经在那家网页版 AI 的输入框里了。

配套的功能都是围绕这条链路做的：

- **截图即发送**：截图完成后自动把图注入当前 AI 站点（内置豆包 / DeepSeek，也可在设置里添加任意自定义 AI 网站），
  可选用「自动发送」，省掉再点一次发送按钮。截图默认发给 AI 窗口最左边的 AI；在窗口里左右拖动标签页即可切换默认 AI，
  新添加或设为默认的网站会自动排到最左。自定义站点会依次尝试多种注入方式：
  CDP 文件输入 → JS 文件输入 → 合成粘贴/拖放 → 剪贴板 Ctrl+V → 点击上传按钮拦截文件选择框。
- **随图提示词**：设置里填一句固定提示词（比如「找出这张图的报错原因」），每次发送时自动带上；
  自定义站点上提示词也会多路尝试并校验确实写入编辑框。
- **图绳**：截图不是非得立刻处理。点「上绳」把它挂到屏幕顶部的绳条上，需要时再拿下来。
- **贴图**：把截图钉在桌面上（可置顶、可四边拉伸、可缩放），对着文档抄的时候很好用。
- **多显示器**：截图浮层铺满所有屏幕；贴图与 AI 窗口在跨屏拖动时按当前屏幕的 DPI 重新渲染，
  文字和图标不会糊。
- **配色**：主色 + 对比色可自定义，内置 12 组预设，工具栏按钮、设置界面、托盘菜单都跟着走。

## 功能一览

| 分类 | 内容 |
|---|---|
| 截图 | 区域 / 全屏 / 延时截图、多屏一次覆盖、工具栏 10 个默认按钮（箭头、撤销、贴图、上绳、退出、接受、滚动长截图、翻译、文字识别、AI 搜索） |
| 标注 | 矩形、椭圆、画笔、直线、箭头、文字、序号、高亮、模糊、像素化、取色器、裁剪、旋转、反色等 |
| AI | 内置豆包、DeepSeek，可在设置里添加/移除自定义 AI 网站并设为默认目标，标签式切换；登录状态保存在本机，不上传任何凭据 |
| 桌面 | 图绳（挂起/取回/删除）、贴图窗口（置顶、最大化、四边缩放）、滚动长截图（手动/自动滚动拼接，见 `src/scroll/README.md`）、托盘菜单、启动器（延时全屏截图） |
| 系统 | 全局快捷键（默认 `Alt+S` 截图，`Alt+A` 留给微信）、可注册为 Windows 自带截屏（`Ctrl+Shift+S` / `PrintScreen`）、开机自启 |

## 系统要求

- Windows 10 / 11，x64
- **WebView2 运行时**（Win11 自带；Win10 通常随 Edge 一起装好，缺失时到 [微软官网](https://developer.microsoft.com/microsoft-edge/webview2/) 下载常青版）
- 自行编译还需要：Visual Studio 2022（含 C++ 桌面开发）、Qt 6.9.3 `msvc2022_64`、CMake 3.21+

## 编译（Windows）

```bash
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 \
  -DCMAKE_PREFIX_PATH=C:/Qt/6.9.3/msvc2022_64 \
  -DDISABLE_UPDATE_CHECKER=ON -DUSE_MP=ON -DUSE_BUNDLED_KDSINGLEAPPLICATION=ON
cmake --build build --config Release --target flameshot
```

产物在 `build/src/Release/AIShot.exe`。首次 configure 会通过 CMake 拉取
Qt-Color-Widgets、KDSingleApplication、QHotkey 三个依赖，需要网络；
离线环境与更详细的构建、打包、退档流程见 [VERSIONS.md](VERSIONS.md)。

打 Windows 安装包（NSIS 3.x）：

```bash
python packaging/win-installer/stage_payload.py
makensis /DVERSION=15.0.0 packaging/win-installer/aishot.nsi
```

`stage_payload.py` 会从 `build/src/Release` 收集运行库、加入 MSVC 运行库与内置
OCR 模型（`models/ocr/*.onnx`），并刻意排除 `ctranslate2.dll` /
`libiomp5md.dll`（本地翻译运行时改由客户端在 设置 → 翻译 里按需下载）以及一切
本机配置文件。产物为 `build/AIShot-Setup-<版本>.exe`。

> 程序名是 AIShot，但 CMake 目标名沿用上游的 `flameshot`，这样上游的打包脚本和文档不用跟着改。

## 目录结构

```
src/            程序源码
  ai/           AI 会话流水线（aisession）、对话窗口、WebView2 宿主与注入
  tools/        工具栏里的各种标注/操作工具
  rope/         图绳：绳条、卡片、飞行与拖动预览
  scroll/       滚动长截图：抓取、匹配拼接、会话、控制条与预览（README.md 在里面）
  widgets/      截图窗口、贴图窗口、托盘、启动器
data/           图标、Qt 样式表（settings.qss）、翻译
src/ai/docs/    实现约束与踩坑记录（INVARIANTS.md 是改代码前必读）
VERSIONS.md     版本策略、构建、打包、退档流程
UPSTREAM.md     上游基线（基于哪个 Flameshot 提交）
```

## 许可证

GPL-3.0-or-later，见 [LICENSE](LICENSE)。

本项目是 [Flameshot](https://github.com/flameshot-org/flameshot) 的修改版本，
上游版权归 Flameshot 贡献者所有。AIShot 与 Flameshot 官方项目无关联，
不是官方发行版。修改内容与上游基线的对应关系见 [UPSTREAM.md](UPSTREAM.md)。

## 已知限制

- 只在 Windows 上开发和验证过，Linux / macOS 分支保留但未维护。
- 滚动长截图只做纵向、只做单屏内的选区；匹配用灰度签名，整屏纯色或只靠色相
  区分的页面会被判为"无法可靠匹配"并停止追加（宁可少拼，不拼错）。详见
  `src/scroll/README.md` §八。
- AI 站点是网页版，页面结构由各家决定。注入用的是通用的 `input[type=file]`
  选择器（`src/ai/webview2host.cpp`），站点改版导致上传口不再是文件输入框时，
  需要更新那里的查找逻辑。
