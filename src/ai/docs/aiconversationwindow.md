# AiConversationWindow — 对话小窗

**头文件**：`src/ai/aiconversationwindow.h`
**角色**：常驻最前的 AI 对话窗口，含"AI Chat"标签页 + 每个 Web 服务商（DeepSeek、豆包）一个标签页。窗口无边框，顶部是自绘标题栏 `[标题] …… [置顶][最小化][关闭]`（右下角有缩放手柄）。标签可拖动排序。每个网页标签顶部有圆角地址栏（右侧内嵌刷新按钮），地址栏回车可新开可关闭的浏览标签页。

## 职责

1. 承载 API 模式的流式回答渲染（QTextEdit）。
2. 承载每个 Web 服务商的 WebView2 控件，并提供刷新、图片注入的转发。
3. 管理窗口置顶、几何位置记忆。
4. **管理多 Web 服务商标签**：每个服务商独立标签 + 独立 WebView2 + 独立 User Data Folder。

## 数据结构：WebProvider

```cpp
struct WebProvider {
    QString id;              // 稳定键："deepseek"、"doubao"、"custom-<hex>"
    QString name;            // 标签名，如 "DeepSeek"、"豆包"、自定义名称
    QString url;             // 聊天页地址
    QString userDataFolder;  // 隔离的 WebView2 数据目录
    bool custom{false};      // 用户新增的自定义网站（可移除、使用多路注入回退）
};
```

## 对外接口

| 方法 | 说明 |
|---|---|
| `registerWebProvider(WebProvider)` | 注册一个 Web 服务商（创建其标签页，可重复调用；内置与自定义站点都走这里） |
| `webProviderIds()` / `hasWebProvider(id)` | 当前已注册服务商 tab 列表 / 判断是否存在（`AiSession::reloadProviders()` 增删对比用） |
| `updateWebProviderName(id, name)` | 更新自定义站点显示名（不重建 WebView2） |
| `removeWebProvider(id)` | 仅允许移除 `custom` 站点：摘掉标签、同步销毁 `WebView2Host`、清掉隔离 profile，不触发切标签重发 |
| `openWebProvider(providerId)` | **主链路入口**：首次创建 WebView2 并导航（先切到该标签并显示窗口，确保 host 生于可见页面；`loaded` 等 `navigationCompleted` 才置真）；已加载则只复用、绝不重新导航（保留对话历史） |
| `reopenWebProvider(providerId)` | 销毁重建并导航，**仅供用户主动点 Refresh**；自动路径禁止调用。重建后 `loaded=false`，等导航完成再注入 |
| `ensureWebProviderLoaded(providerId)` | 已加载则只切到该标签，未加载则完整打开 |
| `injectWebFile(filePath)` | 把文件注入**当前**服务商的 file input（CDP） |
| `clearDeliveries()` | 新问题开始时清除旧状态，取消仍在等待的文字写入和自动提交 |
| `prepareDelivery(providerId, question, fileReady)` | 仅为本次目标设置问题、发送策略和加载状态。临时文件写入失败时提供重试 |
| `injectWebFileTo(providerId, filePath)` | 只有本次正在等待页面的目标可以开始添加截图，后续导航不会重复添加 |
| `reloadWeb()` | 用户点击 Refresh 时重建当前服务商网页（唯一允许丢历史的入口） |
| `parkOffscreen()` / `restoreFromOffscreen(generation)` | 截图时把**仍可见**的窗口移出虚拟桌面 / 移回；**绝不调用 `hide()`**。`generation` 防止上一轮截图迟到的 `destroyed` 回调误恢复本轮 park |
| `parkGeneration()` / `isParked()` | 供 `Flameshot::gui()` 绑定恢复代次 |
| `defaultWebProviderId()` | 返回最左 Web 标签的服务商 ID（默认发送目标） |
| `setDefaultWebProvider(providerId)` | 把该服务商标签移到最左（`QTabBar::moveTab(index, 0)`），最左 = 默认发送目标；新增默认站点则由 `registerWebProvider(provider, true)` 直接 `insertTab(0)` |
| `registerWebProvider(provider, leftmost)` | `leftmost=true` 时插到标签栏最前，只影响索引不碰已有页面；默认追加到末尾 |
| `defaultTargetId()` / `isDefaultTargetChat()` | 最左标签的目标 ID / 是否为 API 模式 |
| `activateWebProvider(providerId)` | 激活指定服务商标签 |
| `showForRequest()` | 先 `restoreFromOffscreen()`，再显示/前置窗口；**必须在任何 CDP 注入之前调用**。不刷新、不唤醒。会顺带清除 `dismissed` 状态（用户主动要看，就重新打开） |
| `dismiss()` | 用户语义的"关闭"（X 按钮 / `closeEvent`）：离屏 park + 撤销任务栏条目。幂等，已关闭时返回 false |
| `isOpen()` | `m_everShown && !m_dismissed`。截图期间被 park 到屏幕外的窗口**仍算打开**（Esc 不再依赖它，但托盘/重开判断要用） |
| `captureWebPageTo(id, path)` | 诊断：把某服务商页面的 renderer 侧截图存盘 |
| `openBrowserTab(url)` | 新开一个**可关闭**的浏览标签页（地址栏回车走这里）。它独立 WebView2 profile，**永远不是截图发送目标** |
| `currentUrl()` | 当前页 URL（AI Chat 标签为空）。诊断与地址栏复位用 |
| `closeLastBrowserTab()` | 关闭最近打开的浏览标签页；固定标签（豆包/DeepSeek/AI Chat）不受影响 |
| `captureChromeTo(path)` | 诊断：把 Qt 侧窗口（标签栏 + 地址栏）存成 PNG；WebView2 是原生子窗口，不在这张图里 |
| `onProviderEvent(event)` | 槽：接收协调器 ChatEvent 并渲染 |

## 信号

| 信号 | 说明 |
|---|---|
| `followUpRequested(text)` | 用户输入追问 |
| `webNavigationCompleted(providerId, url)` | 某服务商页面导航完成 |
| `webFileInjected(providerId, resultJson)` | 附件操作结果，供会话安排临时文件清理 |
| `retryImageRequested(providerId)` | 用户明确重试尚未添加的截图。若只有问题写入失败，由该页的 `AiDeliveryBar` 单独重试文字 |
| `webProviderSwitched(providerId)` | 用户切换到某 Web 服务商标签（触发重发截图） |

## 关键实现要点

- **地址栏与标签页（2026-11-09，已真机验证）**：每个网页标签页顶部是 `QLineEdit` 圆角地址栏（QSS `border-radius: 9px`，圆角矩形而不是胶囊；13px 时刷新图标会贴住右侧弧线），刷新按钮用 `addAction(..., QLineEdit::TrailingPosition)` 内嵌在右端——不是第二个控件，所以圆角轮廓不会被切开。
  - 地址栏显示 `WebView2Host::currentUrl()`；`sourceChanged`（SPA 路由变化）与 `navigationCompleted` 都会更新，**用户正在编辑时不覆盖**；`setText` 后必须 `setCursorPosition(0)`，否则 QLineEdit 会滚到 URL 尾部（实测踩过）。
  - 回车：`http://` / `https://` 开头直接打开，其余按 Bing 搜索（`https://www.bing.com/search?q=` + 百分号编码）。**一律新开浏览标签页**，原页面（可能是正在聊的服务商页）不动。
  - 标签左侧加载指示：`navigationStarted` → 绘制 16px 旋转弧（80ms/帧，一个 `QTimer` 驱动所有标签）；`navigationCompleted` → 换成 `ICoreWebView2_15::GetFavicon` 拿到的站点图标；取不到用内置徽标（DeepSeek 蓝底 D / 豆包深底「豆」/ 浏览页标准图标）。
  - 标签关闭：`setTabsClosable(true)` 只对浏览标签保留 ×；`registerWebProvider()` / `moveChatTabToEnd()` 在 `addTab`/`insertTab` 之后调 `removeCloseButton()`（`QTabBar::setTabButton(..., nullptr)`）。关浏览标签时同步销毁 `WebView2Host` 并删其 profile 目录。
  - 发送目标：`defaultTargetId()` 只认 `m_webTabs` 里的服务商，浏览标签返回空 id 被跳过；`onTabChanged` 也不会为浏览标签发 `webProviderSwitched`，所以点浏览标签不会重发截图。
  - **页面内开新窗口也在应用内（2026-11-09 用户要求）**：`WebView2Host::newWindowRequested`（`target="_blank"`、`window.open()`、Ctrl+点击、页面自带搜索框）被接管，`put_Handled(TRUE)` 取消系统窗口，URL 延后一个事件循环调 `openBrowserTab()` 开新标签页并立即切换。`about:blank` 弹窗丢弃并记日志。
- **界面结构（2026-11-07 15:45 恢复）**：容器是标准 `QTabWidget* m_tabs`，`setMovable(true)` 支持拖动排序。曾用 `QTabBar + m_pageHost` 页面叠加结构替换，用户明确反对改动 UI，已整体撤销。**后续修 bug 不得再改标签栏结构或窗口可见行为。**
- **tab 顺序 → providerId**：用 `webProviderIdForWidget()` 遍历 `m_webTabs` 反查（`QTabWidget` 本身没有 `tabData()`，那是 `QTabBar` 的 API）。`defaultTargetId()` / `defaultWebProviderId()` / `currentProviderId()` / `tabIndexForProvider()` 都基于 widget 指针比较，用户拖动标签后顺序自动生效。
- **截图避让用 park，不用 hide**：`Flameshot::gui()` **无条件**调 `parkOffscreen()` 把窗口移到 `virtualGeometry().topLeft() - (w+200, h+200)`，仍保持 `WS_VISIBLE` 但不在任何屏幕内；`CaptureWidget::destroyed`（含 Esc 取消）与 `showForRequest()` 调 `restoreFromOffscreen()` 移回。两次移动后都调 `notifyWebViewsHostMoved()`，把"顶层窗口位置变了"告知每个 `WebView2Host`（否则 WebView2 仍按旧屏幕位置合成，恢复后空白）。`saveGeometry()` 在 parked 时跳过，避免把屏幕外坐标写进 INI。**注意**：此前带 `isVisible()` 判断，导致 15:43 真机日志里 park 根本没执行，已去掉该判断。
- **切换重发**：`QTabWidget::currentChanged` → `onTabChanged` → 发 `webProviderSwitched`，由 Flameshot 重发截图（`m_sentProviders` 去重：已收过这张图的目标只激活，不刷新、不重发）；`addTab` / `setCurrentWidget` 用 `m_programmaticSwitch` 抑制伪信号。
- **Esc 同时退出截图与 AI 窗口（2026-11-08 14:39）**：`CaptureWidget::deleteToolWidgetOrClose()` 在 `close()` 之前 `emit captureCancelled()`；`Flameshot` 置 `m_captureCancelled = true`，随后的 `CaptureWidget::destroyed` 回调据此 `dismiss()`（而不是 `restoreFromOffscreen()`）。截图正常发送时标志为假，仍走 restore。`dismiss()` / `isOpen()` 的语义不变，钩子实现见 `INVARIANTS.md` §2.3。
- **关闭窗口不 hide，改为离屏 park（2026-11-08）**：`closeEvent` 调 `event->ignore()`，然后 `saveGeometry()` → `dismiss()`（`ITaskbarList::DeleteTab` + `parkOffscreen()`）。原因：只要宿主 HWND 被隐藏（无论调不调 `put_IsVisible(FALSE)`），WebView2 的 renderer 在这版 runtime 上就永久不再响应 CDP，重新打开必白屏。窗口从"关闭"状态恢复走 `showForRequest()`：`AddTab` → `restoreFromOffscreen()` → `restoreWebViewSurfaces()`。`restoreFromOffscreen()` 在 `m_dismissed` 为 true 时**拒绝恢复位置**，否则截图结束会把用户刚关掉的窗口又弹回来。
- **不要把 tab 隐藏转发给 WebView2**：`WebView2Host::hideEvent()` 只记日志，**不调** `put_IsVisible(FALSE)`；该控制器的 `IsVisible` 从创建起恒为 TRUE。原因见 `webview2host.md`。
- **流式渲染**：`appendAssistantText` 用 QTextCursor 重写当前块。
- **置顶（2026-11-09 重做）**：窗口 `Qt::Window | Qt::FramelessWindowHint`，标题栏自绘 `[标题] …… [置顶][最小化][最大化][关闭]`（无分隔线）。置顶**不是** Qt 窗口标志，而是 `applyOnTop()` 里的 `SetWindowPos(hwnd, HWND_TOPMOST / HWND_NOTOPMOST, ...)`；`togglePin()` 只改 z-order + 图标 + `emit pinToggled`。旧实现用 `setWindowFlag(WindowStaysOnTopHint)`，Qt 会销毁重建 HWND —— 点一下置顶窗口就消失、下次 AI 搜也不回来。图标用截图工具栏同一张 `pin.svg`，**默认不置顶（文字色）**，点开才染绿 `#35C759`。点置顶按钮时 `Flameshot` 会 `close()` 当前截图浮层但**不** `dismiss()` 本窗口。
- **最小化后 AI 搜要能拉回来**：`showForRequest()` 里先 `isMinimized()` 判断，是就 `showNormal()`，否则 `show()`。`show()` 只做 `ShowWindow(SW_SHOW)`，**不会**清 `WS_MINIMIZE`，所以最小化过的窗口会一直躺在任务栏里，看起来像"AI 搜再也不会打开"。恢复位置由前一步 `restoreFromOffscreen()` 摆好，`showNormal()` 直接用当前几何。
- **任务栏按钮点击切换（2026-11-10）**：`enableTaskbarClickToggle()` 用 `SetWindowLongPtr(GWL_STYLE)` 把 `WS_MINIMIZEBOX | WS_SYSMENU` 补回去（构造函数末尾一次，之后每次 `showEvent` 幂等重设——Qt 显示原生窗口时会重刷自己的 style）。`Qt::FramelessWindowHint` 会把这两位清掉，而 Explorer 只有在 `WS_MINIMIZEBOX` 存在时才把"点击前台窗口的任务栏按钮"翻译成 `WM_SYSCOMMAND/SC_MINIMIZE`，所以之前点任务栏按钮没有任何反应。只加 style 位、不加 `WS_CAPTION`，窗口仍然无边框；副作用是任务栏右键菜单变正常（还原/最小化/关闭），Alt+F4 也会走 `closeEvent` → park。
- **Esc 与置顶**：截图取消时走 `Flameshot::dismissOrKeepAiWindow()`——`isPinned()` 为真就 `restoreFromOffscreen()`（只退截图、窗口留着），否则 `dismiss()`。详见 `INVARIANTS.md` §2.3。
- **最大化**：`toggleMaximize()` 用 `setGeometry(screen->availableGeometry())`，再点回 `m_restoreGeometry`；不能用 `showMaximized()`（无边框且无 `WS_THICKFRAME` 的窗口会被最大化到整块屏幕，盖住任务栏）。`saveGeometry()` 在最大化状态下存的是还原后的矩形，避免下次启动全屏。
- **截图期间的临时置顶**：`setCaptureActive(true)`（`gui()` 开截图时）让窗口即使 pin 关着也加入 top-most 带——全屏截图浮层本身是 top-most，否则点 AI 搜像是没反应。`setCaptureActive(false)`（`CaptureWidget::destroyed`）按 `m_pinned` 复原。`showForRequest()` 用 `applyOnTop(m_pinned || m_captureActive)`。
- **几何记忆**：`saveGeometry`/`restoreGeometry`。

## 依赖与被依赖

- **依赖**：`WebView2Host`（每个 Web 标签一个实例）、`ProviderAdapter`（ChatEvent 类型）。
- **被** `Flameshot` 依赖（`Flameshot::m_aiConversationWindow`），Flameshot 负责注册服务商、连接信号。

## 解耦要点

本窗口是"展示 + 转发"层：不关心数据从哪来，只把上层信号渲染到屏幕、把用户操作（切标签、追问）以信号发出。Web 服务商以 `WebProvider` 数据描述，新增服务商 = 调一次 `registerWebProvider`，无需改本类结构。

## 关键踩坑（必读）

- **禁止自动重建/重新导航（产品硬约束）**：用户要在同一网页对话里连续追问，历史消息必须保留。`sendImageToProvider` / `handleTargetSwitched` / `openWebMode` 一律走复用；`reopenWebProvider` 只允许被用户主动点击 Refresh 时调用。「每次销毁重建」虽能消白屏，但会清空对话记录，属错误方向，2026-11-07 已撤销。详见开发手册 §8.3.2。
- **白屏已修复（2026-11-07 16:34 + 2026-11-08 12:58 三段真机日志通过）**：分两种触发场景——
  1. *第二次截图*：根因是切标签时 `hideEvent → put_IsVisible(FALSE)`（WebView2 的显式停止渲染语义，释放合成表面 + renderer 休眠），之后 `put_IsVisible(TRUE)` 唤不回。修复：`put_IsVisible` 永不翻转 + 注入前 `Page.bringToFront` + CDP 1200ms 看门狗 + `notifyHostMoved()` + 注入延迟 120ms。
  2. *关闭窗口后再截图*：**任何形式的宿主 HWND 隐藏都是不可逆的**——实测"调 `put_IsVisible(FALSE)`"、"完全不调 API 只 hide"、"按规范顺序恢复"三种都白屏。修复：`closeEvent` 拒绝关闭，改为离屏 park + 撤销任务栏条目。
  旧的失败尝试（每次重建、严格同步 IsVisible、`Page.setWebLifecycleState`、单独 `forceRepaint`、单独调反后台化参数、hide 后再恢复）不要再重试。
- **重复上传防护**：`Flameshot::m_sentProviders` 保证每张截图每个目标只上传一次；已发送过的目标只 `activateWebProvider`，不刷新、不重发。程序主动 `setCurrentWidget` / `addTab` 用 `m_programmaticSwitch` 抑制伪 `webProviderSwitched`。
- **登录态**：每服务商独立 User Data Folder，Cookie 不互串；复用页面时登录态与对话记录都在。
- **验证方式**：`AISHOT_AI_SMOKE=1 flameshot.exe --ai-web` 会无人值守重放"首发 → park/restore → 切标签 → 再发"，并把 renderer 侧页面截图写到 `%LOCALAPPDATA%/AIShot/AIShot/logs/smoke_round{1,2}.png`。验收日志：`parkOffscreen` → `restoreFromOffscreen` → `reuse <id>` → `activatePage [id]` → `injectFile: input nodeId=...` → `capturePageTo: saved N bytes`。注意该模式会往真实账号里发测试图，仅供诊断。
