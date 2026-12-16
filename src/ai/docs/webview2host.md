# WebView2Host — WebView2 控件封装

**头文件**：`src/ai/webview2host.h`
**角色**：把 WebView2（Chromium 内核）封装成一个 Qt Widget，向调用方隐藏所有 COM/异步细节。这是 Web 模式的底层能力单元。

## 职责

1. 创建 WebView2 环境 + 控制器，绑定到原生 HWND。
2. 提供导航、执行 JS、通过 CDP 注入文件等高层方法。
3. 管理窗口尺寸/DPI 同步、渲染进程生命周期。

## 构造函数

```cpp
WebView2Host(const QString& userDataFolder,   // 隔离的 User Data Folder（保存 Cookie）
             QWidget* parent = nullptr);
```

## 对外接口

| 方法 | 说明 |
|---|---|
| `navigate(const QString& url)` | 导航到 URL；控制器未就绪时缓存，就绪后自动导航（pendingUrl 机制） |
| `reload()` | 重载当前页（恢复空白/失效页面） |
| `executeScript(const QString& script)` | 在页面执行 JS；视图未就绪则忽略 |
| `injectFile(const QString& filePath, bool custom = false)` | 把本地文件注入页面。先走可信 CDP `DOM.setFileInputFiles`；`custom=true`（自定义 AI 网站）重试窗口更短，失败后依次回退：JS 文件输入（Shadow DOM / 同源 iframe 深度查找）→ 合成 `paste`/`drop` 图片 File → 系统剪贴板图片 + 真实 Ctrl+V → 点击上传按钮并拦截文件选择框。任意一种成功即 emit `fileInjected({...})`；全部失败 emit `fileInjected({"error":"inject failed: ..."})`。注入前先 `activatePage()` |
| `insertPrompt(const QString& text)` | 向编辑器写入提示词并校验。依次尝试：CDP `Input.insertText` → JS `execCommand('insertText')` → 原生 value setter/文本节点 + `input` 事件 → 合成文本 `paste` → 系统剪贴板文本 + 真实 Ctrl+V；完成（无论成功失败）emit `promptInserted(ok)` |
| `activatePage()` | 发 CDP `Page.bringToFront`，把页面标记为前台标签（浏览器 tab 激活语义）。**不导航、不重载、不清 DOM** |
| `notifyHostMoved()` | 顶层窗口被移动（bounds 不变）后调用 `NotifyParentWindowPositionChanged()`。截图 park/restore 时必须调用 |
| `restoreSurface()` | 窗口从离屏 / 最小化回来后重新武装控件：`NotifyParentWindowPositionChanged` → `put_Bounds(真实尺寸)` → `activatePage` → `forceRepaint`。**没有对应的 hide 方法** |
| `forceRepaint()` | 可选的手动强制重合成（一次 bounds 抖动）；`restoreSurface()` 内部会调用 |
| `capturePageTo(const QString& path)` | 诊断用：CDP `Page.captureScreenshot` 把 renderer 侧 PNG 落盘，用于证明页面真的画出来了 |
| `currentUrl() const` | 当前文档 URL（`get_Source`）。地址栏用它显示，未导航时为空 |

## 信号

| 信号 | 说明 |
|---|---|
| `ready()` | 控制器创建完成，可接受导航 |
| `navigationStarted(const QString& url)` | 导航开始（`NavigationStarting`）。标签页据此显示旋转加载圈；SPA 的 pushState 也会触发 |
| `navigationCompleted(const QString& url)` | 页面导航完成（`get_Source` 取 URL） |
| `sourceChanged(const QString& url)` | 文档 URL 变化（`SourceChanged`），含 SPA 路由切换。地址栏刷新用 |
| `faviconChanged(const QPixmap&)` | 站点图标（`ICoreWebView2_15::add_FaviconChanged` + `GetFavicon(PNG)`）。旧 runtime 没有 `_15` 时不会触发，调用方必须保留内置兜底 |
| `newWindowRequested(const QString& url)` | 页面请求新窗口（`target="_blank"`、`window.open()`、Ctrl+点击、页面内搜索提交）。回调里**先 `put_Handled(TRUE)` 取消系统窗口**再发此信号；`url` 为空表示 `about:blank` 脚本弹窗（已被丢弃，不发信号） |
| `fileInjected(const QString& resultJson)` | `injectFile` 完成：成功为 CDP 结果或 `{"method":"js-file-input" \| "synthetic-paste" \| "clipboard-paste" \| "file-chooser-input" \| "click-upload-js-input"}`；失败为 `{"error":"..."}` |
| `promptInserted(bool ok)` | `insertPrompt` 的所有尝试结束后触发一次：`true` 表示页面编辑器里已校验到提示词文本 |

## 内部实现要点

- **异步创建**：环境/控制器经 WRL Callback 异步创建，`navigate` 在就绪前调用会被缓存（`m_pendingUrl`），就绪后真正导航。
- **HWND 宿主**：用 `Qt::WA_NativeWindow` 强制原生窗口，直接以 `winId()` 作控制器宿主。
- **CDP 注入（主路径，内置站点保持不变）**：`DOM.getDocument(pierce:true)` → `DOM.querySelector(pierce:true, "input[type=file]")` → `DOM.setFileInputFiles`。豆包把 file input 藏在 Shadow DOM，必须 `pierce`；SPA 渲染慢，找不到 input 时 500ms 重试最多 10 次（自定义站点只快试 2 次，然后进回退链）。**不要手动 dispatch change**——`setFileInputFiles` 自身会触发 change，手动派发会让豆包上传两张图。
- **自定义站点多路注入（`injectFile(path, custom=true)`）**：
  1. **CDP 文件输入（先选对框）**：JS 深度遍历 open Shadow DOM + 同源 iframe，给所有 `input[type=file]` 打分（`accept` 是否收图片、id/name/aria-label 像不像聊天附件、是否靠近编辑器、排除头像/封面、header/nav 扣分），只对最佳输入框打 `data-aishot-file-pick="1"` 并交给 CDP `setFileInputFiles`，避免把截图塞进头像上传框。Shadow DOM 里 CDP 查不到时自动落到下一步。
  2. **JS 文件输入**：用 `DataTransfer` 把图片 File 赋给最佳 `input[type=file].files` 并派发 `input`/`change`（无需临时文件路径依赖，Shadow DOM/iframe 可用）。
  3. **合成粘贴/拖放**：构造图片 `File` + `DataTransfer`，在最佳编辑器上派发 `ClipboardEvent('paste')`（若页面未 `preventDefault` 再试 `dragenter/dragover/drop`）；`preventDefault` 视为站点接受。
  4. **系统剪贴板图片 + 真实 Ctrl+V**：`QClipboard::setImage` 后 CDP `Input.dispatchKeyEvent` 发 Ctrl+V（有 userGesture 语义）；前后用 `MutationObserver` + 编辑器/附件变化判断页面是否真的变了，没变继续下一步；剪贴板稍后恢复原内容（且只在仍由本应用占用时恢复）。
  5. **上传按钮 + 文件选择框拦截**：先 CDP `Page.enable` + `Page.setInterceptFileChooserDialog(true)`（注册 `Page.fileChooserOpened` 事件接收器），再找带 upload/attach/图片/附件等文案的可见按钮并真实点击（`Runtime.evaluate` 带 `userGesture:true`）；事件带回 `backendNodeId` 后直接 `DOM.setFileInputFiles({backendNodeId, files})`，不弹系统文件框。若点击只创建了 input/菜单：等 1.5s 后关闭拦截、发 Esc 关菜单、再试一次 JS 文件输入。
  - 每一步都带 run 令牌（`m_injectRun`）和超时/单次完成锁；旧步骤的回调不会污染新一次注入，也不会重复上传。结果/方法写日志 `injectFile: succeeded via ...`。
- **提示词多路写入与校验（`insertPrompt`）**：先 JS 深度查找最佳编辑器（contenteditable/textarea/textbox，跨 Shadow DOM/同源 iframe，按面积、提示词类 class/id、位置靠下、排除搜索/登录框打分），聚焦并把光标放到末尾；依次尝试 ① CDP `Input.insertText` ② `execCommand('insertText')` ③ 原生 value setter（textarea/input）或文本节点插入（contenteditable）+ `InputEvent` ④ 合成文本 `ClipboardEvent('paste')` ⑤ 系统剪贴板文本 + Ctrl+V，每次 130–280ms 后用 `innerText/value` 校验提示词是否出现（规范化空白、允许开头片段匹配），成功即停。全部失败 emit `promptInserted(false)`；`AiConversationWindow` 等 `promptInserted`（或 3s 兜底）后再触发自动发送，确保提示词先于点击 Send。
- **宿主校验放宽到同站家族**：`isAllowedInjectionTarget()` 使用 `get_Source()` 的 host 与 `navigate()` 记录的 host 比较，允许 `example.com ↔ www.example.com ↔ *.example.com` 这种自定义站点常见跳转别名；仍拒绝外部第三方域名。
- **环境参数（辅助，非白屏解法）**：`createController()` 通过 SDK 本地 `ICoreWebView2EnvironmentOptions::put_AdditionalBrowserArguments` 传 `--disable-backgrounding-occluded-windows`、`--disable-renderer-backgrounding`、`--disable-background-timer-throttling`、`--disable-features=CalculateNativeWinOcclusion`。窗口 park 到屏幕外时可能被判 occluded，这些参数防止 Chromium 降频。**绝不传 `--disable-gpu*`**（软件合成会让 hide/show 后无法恢复画面）。
  - ⚠️ **不要用 `CoCreateInstance` + 硬编码 CLSID 创建 options**：本机实测 `REGDB_E_CLASSNOTREG (0x80040154)`，**参数全部静默失效**（历史上 `--disable-gpu` 其实从未生效过）。必须用 SDK 头文件 `WebView2EnvironmentOptions.h` 的本地类 `Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>()`。
  - ⚠️ 该头用了 Clang 专属 `__attribute__((annotate(...)))`，MSVC 下 include 前后用 `#define __attribute__(x)` / `#undef` 中和。生效确认日志：`anti-backgrounding browser args enabled`（info）。
- **可见性：全程恒 TRUE（白屏根治点）**：`put_IsVisible(TRUE)` 只在控制器创建时设一次，此后**永不翻转**。`hideEvent()` 只记日志、**不**调 `put_IsVisible(FALSE)`；`showEvent()` 也不再补 `put_IsVisible(TRUE)`，只做 `NotifyParentWindowPositionChanged()` + 尺寸同步。
  - 原因：`QTabWidget` 会 hide 非当前页，若把它转发给 WebView2，`put_IsVisible(FALSE)` 就是**显式"停止渲染"指令**——它会释放合成器表面并把 renderer 推进休眠生命周期。之后再 `put_IsVisible(TRUE)` 并不能可靠唤醒：renderer 继续丢弃 CDP 命令，于是出现「窗口已显示 → 日志有 `reuse` → 之后再无任何 `injectFile` 行」的第二次白屏。真实浏览器的 tab 切换走的是 `WebContents::WasHidden/WasShown`，只暂停绘制，切回立即整页重绘——WebView2 不会替你做这一步，所以别把 tab 隐藏映射到 IsVisible。
  - 代价：后台标签页继续渲染（少量 CPU）。这是刻意换取"页面永不冻结"。
- **`Page.bringToFront` 是缺的那一步**：`injectFile()` 在查 DOM 前先发一次，等价于"用户选中了这个 tab"，把页面从后台生命周期切回前台（触发整页重绘 + renderer 解冻）。它不改 DOM、不导航，所以聊天记录不受影响。
- **CDP 看门狗**：renderer 休眠时 `CallDevToolsProtocolMethod` 的完成回调**永远不会被调用**，整次发送会静默消失。现在每次尝试都带 1200ms deadline，超时则重新 `activatePage()` + 重新发起（`m_injectTicket` 令牌作废旧回调）。`DOM.setFileInputFiles` 单独给 3s 超时，**只告警不重试**——重复调用会让豆包上传两张图。
- **窗口移动通知**：`parkOffscreen()` / `restoreFromOffscreen()` 改的是顶层窗口位置，控制器 bounds 没变，必须调 `notifyHostMoved()`，否则 WebView2 仍按旧屏幕位置合成，恢复后是一片空白。
- **注入诊断日志**：`injectFile` 无 webView、`retry exhausted`（10 次 nodeId=0）、`setWebLifecycleState(active) failed` 均为 warn 级，Release 也落盘——白屏时靠这几行区分 CDP 是否挂起。
- **进程监控**：监听 `ProcessFailed` 事件记录渲染进程崩溃。
- **注入目标校验**：`navigate()` 记下 `m_expectedHost`；`injectFile()` 先经 `isAllowedInjectionTarget()` 用 `get_Source()` 比对 host（允许同站 www/子域别名），不匹配则拒绝注入并 `emit fileInjected({"error":"blocked host"})`。禁止把截图注入到外链/重定向后的第三方页面。
- **诊断**：`--ai-web` + `AISHOT_AI_INJECT_DIAG=1` 会向默认站点发送一张测试图（加 `AISHOT_INJECT_DIAG_QUIT=1` 约 12s 后自动退出），用于搭配本地测试页验证各回退方式；日志按方法打印 `injectFile: step N -> next (...)` / `succeeded via ...` / `insertPrompt: succeeded via ...`。
- **重绘合并**：`forceRepaint()` 仍用 `m_repaintPending` 合并同轮请求，但正常流程已无调用点；`resizeController` 仍拒绝 `isVisible()==false` 与退化尺寸（<200×100）。
- **日志**：统一走 `ai/ailogging.h` 的 `AiLog`（分级、轮转、脱敏），本类不再自带 `logLine`。
- **非 Windows 兜底**：`#ifdef Q_OS_WIN` 之外提供空实现，保证跨平台编译。

## 依赖与被依赖

- **依赖**：WebView2 SDK（`external/WebView2/`，静态库 `WebView2LoaderStatic.lib`）。
- **被** `AiConversationWindow` 依赖（通过 `navigate/executeScript/injectFile` 等高层方法交互）。

## 解耦要点

WebView2 的所有 COM、异步、CDP、平台差异都被封装在此类内。调用方**不接触**任何 WebView2 类型，只调用 Qt 风格的字符串/文件接口。这是 Web 模式最关键的隔离层。

## 关键踩坑（必读）

1. **宿主窗口一旦被隐藏，renderer 永久死亡（2026-11-08 实测，最重要）**：
   - **两种隐藏必须分开**：
     - *tab 级隐藏*（`QTabWidget` 切到别的页）= "这个标签在后台"，**不要**碰 `put_IsVisible`，renderer 必须继续跑。
     - *窗口级隐藏*（用户关闭对话窗口、最小化）= 宿主 HWND 真的不可见。**不要试图恢复，直接别让它发生**。
   - **实测结论**（三条独立验证，同一台机器、同一 runtime）：
     1. `put_IsVisible(FALSE)` 关闭窗口 → 重新打开后白屏，CDP 回调全超时；
     2. 关闭时**完全不调任何 API**、只让 Qt hide 窗口 → 同样白屏；
     3. 按"规范顺序"恢复（`NotifyParentWindowPositionChanged` → `put_Bounds` → `put_IsVisible(TRUE)` → `Page.bringToFront` → `forceRepaint`）→ **依然白屏**。
   - 所以问题不在调用顺序，而在"隐藏宿主 HWND"这个动作本身：在这版 WebView2 runtime 上它不可逆地冻结 renderer。**任何形式的 hide/close 都是禁区。**
   - 因此 `AiConversationWindow::closeEvent` **`event->ignore()`**，改为 `parkOffscreen()`（保持 `WS_VISIBLE` 移出虚拟桌面）+ `ITaskbarList::DeleteTab` 撤销任务栏/Alt+Tab 条目；重新打开时 `AddTab` + `restoreFromOffscreen()` + `restoreSurface()`。
   - 本类**不提供** hide/suspend 方法，只有 `restoreSurface()`，就是为了从 API 层面堵住这条路。
1. **复用白屏与对话上下文（2026-11-07 16:34 真机通过，2026-11-08 补上"关闭窗口"分支）**：**绝对不能用「每次销毁重建本对象」解决白屏**——会清空网页对话记录，违反产品硬约束。
   - **根因**：`hideEvent()` 曾把 `QTabWidget` 切标签的隐藏转发成 `put_IsVisible(FALSE)`，这是 WebView2 的显式停止渲染语义（释放合成表面 + renderer 休眠），不是浏览器 tab 的 `WasHidden`。
   - **修复**：① `put_IsVisible` 在控制器生命周期内**从不翻转**；② 注入前发 `Page.bringToFront` 做 tab 激活；③ CDP 1200ms 看门狗；④ 窗口 park/restore 后 `notifyHostMoved()`；⑤ 复用路径注入延迟 120ms；⑥ **关闭窗口不再 hide，改为离屏 park**（见上一条）。
   - **验证证据**（`AISHOT_AI_SMOKE=1` 自动重放三轮，日志 `%LOCALAPPDATA%/AIShot/AIShot/logs/webview.log`）：
     ```
     SMOKE: round 3 - close, re-open, resend
     taskbar entry visible=false
     AiConversationWindow close: parked offscreen
     taskbar entry visible=true
     restoreSurface [deepseek]
     SMOKE: round 3 -> deepseek
     injectFile: input nodeId=94          ← 修复前此处是十次 CDP timeout 后 retry exhausted
     capturePageTo: saved 23448 bytes
     ```
     `smoke_round3.png` 里三张测试图（青/紫/金）都在输入框里，DOM 未被重置。
   - 旧的失败清单（**别再单独重试**）：每次销毁重建、只处理标签层 Z 序、严格同步 IsVisible + CDP active + resume、4 个反后台化参数单独使用、单独 forceRepaint、`--disable-gpu*`、Reload、pendingUrl 强制 navigate、先注入后 show、`m_skipInjection`、QTabBar + 页面常驻叠加、**关闭窗口时 put_IsVisible(FALSE) 或 hide() 后再恢复**。
   - 重建（`reopenWebProvider`）只允许用户主动点 Refresh。
2. **导航时序**：环境/控制器异步创建，`navigate` 必须用 pendingUrl 缓存。
3. **`NavigationCompletedEventArgs` 无 `get_Uri`**：取 URL 须用 `ICoreWebView2::get_Source()`。
4. **CDP 路径反斜杠**：`DOM.setFileInputFiles` 的路径须 `\` 分隔。
5. **`CallDevToolsProtocolMethod`** 在 `ICoreWebView2` 基础接口，签名 `(LPCWSTR method, LPCWSTR paramsJson, handler)`。
