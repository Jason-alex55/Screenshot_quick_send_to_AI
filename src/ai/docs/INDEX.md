# AIShot AI 模块接口文档 — 总索引

本目录是 AIShot 的 AI 功能模块（`src/ai/` + 少量集成点）的**接口文档**。
给 AI 阅读用：只读本目录，即可完全理解每个接口的职责、依赖、数据流与解耦边界。

> ## ⛔ 动手前必读：[INVARIANTS.md](INVARIANTS.md)
> 涉及 `webview2host.*` / `aiconversationwindow.*` / `aisession.*` /
> `Flameshot::gui()` 的任何改动，先过一遍那份硬约束清单。
> 里面记录了两轮白屏的实测根因（宿主窗口不可隐藏、渲染进程必须始终认为在前台）、
> 逐条"不能改成什么"、改动前检查清单、以及一条冒烟验证命令。
> **违反任何一条都会复现已修复两次的白屏 bug。**

## 阶段 05 发送反馈

`AiDeliveryBar::bind` 按页面信号接收导航、附件、问题和提交结果。重绑先解除与旧页面的连接。只有已准备好的请求可进入添加附件状态。文字超时后只允许重填文字，导航会取消延时提交。应用在构造状态栏后调用 `applyTheme()`，实现位于 `aideliverystyle.cpp`。独立的 `tests/offline/delivery.cpp` 使用相同状态栏和内存页面替身，未加载用户主题或浏览器。

`AiLog::failure` 使用固定的 `delivery.storage`、`delivery.navigation`、`delivery.load_timeout`、`delivery.attachment`、`delivery.prompt`、`delivery.submission`。诊断只保留阶段、计数、耗时等必要信息。不要把页面响应、输入内容、凭据或截图写入日志。历史日志不会随更新自动清除。

## 一、模块定位

AIShot 只有**一种** AI 传输方式：**Web 模式**。截图通过 CDP 注入服务商官方
网页版（DeepSeek、豆包），用户在网页里登录并对话，AIShot **不抓取、不渲染**
回答 —— 页面自己渲染。多服务商：每个站点一个标签，可拖动排序，最前面的为
默认发送目标；切到别的标签会把当前这张截图补发给它。

历史上还有一条"API 模式"（截图转 base64 调 OpenAI 兼容接口、在小窗里流式渲染
回答）。它**已整体移除**：标签有、传输层写完了、但从未接线，而且设置界面里
根本没有 API Key 的输入入口，`isConfigured()` 永远为 false。详见 §七。

## 二、目录与文件映射

| 文档 | 对应文件 | 职责一句话 |
|---|---|---|
| [INVARIANTS.md](INVARIANTS.md) | —（跨文件硬约束） | **不可破坏契约**：白屏根因、逐条禁令、改动前检查清单、冒烟验证 |
| [ESC-HANDLING.md](ESC-HANDLING.md) | `src/widgets/capture/capturewidget.h` | **Esc 退出契约实现说明**（全局钩子 + 取消信号 + 分流） |
| [LOCALIZATION.md](LOCALIZATION.md) | —（跨目录约定） | **界面汉化说明**：三套文案来源、运行时加载条件、新增 `tr()` 文案的流程 |
| [aisession.md](aisession.md) | `src/ai/aisession.h`、`src/ai/aiproviders.h` | 截图→发送的流水线 + 内置/自定义站点注册与配置解析 |
| [webview2host.md](webview2host.md) | `src/ai/webview2host.h` | WebView2 控件封装（含 CDP 注入） |
| [aiconversationwindow.md](aiconversationwindow.md) | `src/ai/aiconversationwindow.h` | 对话窗（每站点一标签 + 浏览标签 + 贴顶/缩放/离屏驻留） |
| [aisearchtool.md](aisearchtool.md) | `src/tools/aisearch/aisearchtool.h` | 截图工具栏"AI 搜"按钮 |
| [flameshot-ai-integration.md](flameshot-ai-integration.md) | `src/core/flameshot.h` | Flameshot 单例中的 AI 集成点 |

`src/ai/ailogging.h` 是统一日志（`AiLog::debug/info/warn`），没有单独文档，用途见 §六。

## 三、整体数据流（截图 → AI 页面）

```
用户启动截图
  └─> Flameshot::gui() 创建 CaptureWidget
        └─> 用户框选后单击 AI 主按钮，或在 QuickAskBar 确认问题
              └─> CaptureWidget::aiSearchRequested(image, anchor, question)
                    └─> Flameshot 转交本次提问
                          └─> AiSession::submitScreenshot(image, anchor, question)
                                ├─ resolveQuestion 解析文字、目标和发送方式
                                └─> sendToTarget(本次指定站点或最左 AI 标签)
                                      └─> sendImageToProvider(id) 保存 JPEG，准备状态条
                                            ├─ 已加载（常态）：activateWebProvider
                                            │     + 120ms 后 injectWebFileTo
                                            │     └─> 复用原页面，对话历史原样保留（CDP）
                                            └─ 首次：openWebProvider → WebView2Host
                                                  创建 + 导航
                                                  └─> webNavigationCompleted
                                                        └─> AiSession::onProviderLoaded
                                                              └─> injectWebFileTo (CDP)

[用户点别的标签] AiConversationWindow::webProviderSwitched(id)
      └─> AiSession::onProviderSwitched(id)
            └─ m_sentProviders 去重：已收过只激活，不刷新
```

## 四、核心解耦边界

1. **AiSession 拥有窗口与流水线**：`Flameshot` 不再持有"待发图 / 待发路径 /
   去重集合 / 临时文件集合"。它只保留窗口指针用于 UI 操作（park / restore /
   dismiss / 托盘 / 诊断）。改发送行为只需动 `aisession.cpp`。
2. **WebView2Host 独立**：WebView2 的 COM 细节封装在 `webview2host.{h,cpp}` 内，
   上层只通过 `navigate / executeScript / injectFile / autoSend / insertPrompt`
   等高层方法交互，且非 Windows 平台有空实现兜底。
3. **发送反馈**　`AiSession` 处理导航、附件结果、切站和手动重试图片。
   各 AI 标签的 `AiDeliveryBar` 负责问题写入、重试文字和提交反馈。
   `pinToggled` 仍由 `Flameshot` 处理。
4. **配置走 ConfigHandler**：AI 相关键是 `General/defaultAiProvider`、
   `General/customAiProviders`（JSON 数组：`[{id,name,url}]`，由设置页增删）、
   `General/aiScreenshotPrompt`、`General/autoSendAiScreenshot`、
   `General/aiQuickInput`（默认开启）和 `General/aiQuickCommands`（JSON 数组，未设置时提供五条默认指令，`[]` 表示用户已清空）、
   `General/preloadAiWeb`、`General/trimInactiveWebMemory`。
   站点描述/URL 校验与自定义 JSON 解析在 `src/ai/aiproviders.{h,cpp}`；
   设置页 `AiConfigWidget` 负责增删自定义网站并调用
   `Flameshot::reloadAiProviders()` / `setDefaultAiProvider()` 热更新窗口。

## 五、关键约定（跨接口）

- **站点注册与顺序**：在 `AiSession::init()` 里。每个站点一个标签 + 独立 WebView2
  User Data Folder（Cookie 不互串）。**最左标签就是默认发送目标**：
  startup 先注册默认站点；运行时新增默认站点用 `insertTab(0)` 插到最前（只挪索引，
  不碰已有页面）；把已有站点设为默认走 `QTabBar::moveTab(index, 0)`（与用户拖动
  标签同一路径，实测活着的 WebView2 仍可 CDP 注入）；用户拖动标签后 `tabMoved`
  把新的最左站点写回 `General/defaultAiProvider`，重启后仍排第一。
- **操作去重**：`m_sentProviders` 记录"本张截图已发给哪些站点"，新截图时清空。
- **临时文件**：`%LOCALAPPDATA%\AIShot\AIShot\temp\<uuid>.jpg`。注入后延迟 30s
  删除；启动时清 1 小时前的残留；`release()` 强删本次全部（截图属敏感数据）。
- **对话上下文铁律（最高优先级）**：Web 模式必须**保留网页里上一次的对话记录**。
  第二次、第三次截图要发给同一个已加载的页面，历史消息与已上传图片不能被冲掉。
  因此**禁止**在截图发送、切标签、托盘打开、窗口重新显示等自动路径里
  `Navigate()` / `Reload()` / 销毁重建 `WebView2Host`；只有用户主动点 Refresh
  才允许重建。`sendImageToProvider` 已加载时只做 `activateWebProvider` +
  `injectWebFileTo`。详见开发手册 §8.3.2。
- **白屏问题（2026-11-08 已根治；两个触发场景都已验证）**：
  - *场景 A：第二次截图*。根因是切标签时 `WebView2Host::hideEvent → put_IsVisible(FALSE)`。
    这是 WebView2 的"显式停止渲染"语义（释放合成表面 + renderer 休眠），不是
    浏览器的 tab 隐藏；之后 `put_IsVisible(TRUE)` 唤不回来，renderer 继续吞 CDP
    命令，所以 `reuse` 之后一行 `injectFile` 都没有。浏览器切 tab 走
    `WebContents::WasHidden/WasShown`，只暂停绘制、切回立即重绘，WebView2 不替你
    补这一步。
  - *场景 B：关闭窗口后再截图*。**宿主 HWND 一旦被隐藏就不可逆**：实测
    ①`put_IsVisible(FALSE)`、②完全不调 API 只 `hide()`、③按规范顺序恢复
    （`NotifyParentWindowPositionChanged` → `put_Bounds` → `IsVisible(TRUE)` →
    `Page.bringToFront` → `forceRepaint`）三种全部白屏。所以关闭对话窗口时
    **根本不能 hide**：`closeEvent` 改为 `event->ignore()` + `parkOffscreen()`
    （保持 `WS_VISIBLE` 移出虚拟桌面）+ `ITaskbarList::DeleteTab` 撤销任务栏/
    Alt+Tab 条目。
  修复五件套：① `put_IsVisible` 创建时设一次 TRUE，此后**永不翻转**
  （`hideEvent` 只记日志）；② `injectFile()` 前发 CDP `Page.bringToFront` 做 tab
  激活（不改 DOM、不导航）；③ 每次 CDP 尝试带 1200ms 看门狗，超时重新激活并重发
  （`m_injectTicket` 令牌作废旧回调），`DOM.setFileInputFiles` 单独 3s 超时只告警
  不重试（重试会让豆包传两张图）；④ `parkOffscreen()` / `restoreFromOffscreen()`
  后对所有宿主调 `notifyHostMoved()`；⑤ 复用路径注入延迟 `singleShot(0)` →
  `120ms`。另加 `restoreSurface()` 在窗口从离屏/最小化回来时重新武装控件
  （位置→真实 bounds→前台标签→重绘）。
  验收（`AISHOT_AI_SMOKE=1 AIShot.exe --ai-web`，三轮）：`parkOffscreen` →
  `restoreFromOffscreen` → `reuse <id>` → `activatePage [id]` →
  `injectFile: input nodeId=...` → `capturePageTo: saved N bytes`；round3 日志含
  `close: parked offscreen` / `taskbar entry visible=false` / `restoreSurface`。
  `smoke_round3.png` 里三张测试图都在。**「每次销毁重建」虽能消白屏但清空对话
  记录，仍然禁止。**
  **不要再单独重试的失败方案**：每次销毁重建、只处理标签层 Z 序、严格同步
  IsVisible + `Page.setWebLifecycleState(active)` + resume、单独靠 4 个反后台化
  参数、单独 `forceRepaint`、`--disable-gpu*`、`Reload`、pendingUrl 强制 navigate、
  先注入后 show、`QTabBar + 页面常驻叠加`、**hide 宿主窗口后再恢复**。
- **UI 硬约束（用户明确要求）**：`AiConversationWindow` 保持标准 `QTabWidget`
  （`setMovable(true)` 可拖动）、Refresh / Pin 按钮与原有布局。为修白屏曾改成
  `QTabBar + m_pageHost` 页面叠加并把窗口移出屏幕，用户明确否决，
  **2026-11-07 15:45 已整体撤销**。后续不得再以修 bug 为名改动界面结构或窗口
  可见行为。详见开发手册 §8.3.2。

## 六、安全与运维约定（2026-11-07 代码审查加固）

1. **统一日志**：所有 AI/WebView2 模块用 `src/ai/ailogging.h` 的
   `AiLog::debug/info/warn`，禁止再各写一份 `logLine`。`Debug` 默认不落盘
   （`AISHOT_AI_DEBUG=1` 才全量），`Info`/`Warn` 始终记录；512KB 轮转保留一份
   `.1`；路径/URL 必须经 `safePath()` / `safeUrl()` 脱敏。
2. **注入白名单**：`WebView2Host::navigate()` 记录 `m_expectedHost`，
   `injectFile()` 前用 `get_Source()` 校验 host 一致；不一致则拒绝注入并上报
   `blocked host`。禁止把截图注入到第三方页面。
3. **退出时序**：`Flameshot` 通过 `QCoreApplication::aboutToQuit` →
   `releaseAi()`（幂等）在 `QApplication` 存活时释放窗口/WebView2，保证
   `controller->Close()` 执行，避免 User Data Folder 锁残留。
4. **诊断开关**：`--ai-web` 需同时设 `AISHOT_AI_WEB_DIAG=1` 才自动打开网页；
   `AISHOT_AI_SMOKE=1`（同样配 `--ai-web`）会无人值守重放"首发 → park/restore →
   切标签 → 再发"，并把 renderer 侧页面截图写到
   `%LOCALAPPDATA%/AIShot/AIShot/logs/smoke_round{1,2,3}.png`。后者会往真实账号
   发测试图，仅供诊断。
5. **性能约定**：`WebView2Host::forceRepaint()`（手动 API，正常流程无调用点）用
   `m_repaintPending` 合并同轮重复请求；图片编码长边限 1600px。
6. **禁止**：不要用 `hide()` 做截图避让（用 `parkOffscreen()`）；**不要 hide /
   close 承载 WebView2 的顶层窗口**（`closeEvent` 必须 `ignore()` 后离屏 park）；
   不要在自动路径里重建/重新导航 WebView2 页面；**不要在任何路径里把
   `put_IsVisible` 设回 FALSE**；不要在移动顶层窗口后漏掉 `notifyHostMoved()`。

## 七、2026-12-10 架构收敛记录

本轮删掉了两条**从未接线**的路径，理由都是"代码在、入口不存在"：

| 删除物 | 体量 | 为什么删 |
|---|---|---|
| `provideradapter` / `openaiadapter` / `webprovideradapter` / `captureaicoordinator` / `mockprovideradapter` | 约 1100 行 + 1 个自测 | API 模式半成品：`ProviderAdapter::send()` 在 `src/` 里零调用；`Flameshot::m_webProvider` 恒为 `nullptr`；`AiConversationWindow::followUpRequested` 发出后无人接收；设置界面**没有 API Key 输入框**，`isConfigured()` 永远 false |
| `aisettings` | 85 行 | 只服务于上面那条死路径（apiKey / model / baseUrl / aiChatEnabled） |
| `historyrepository` | 212 行 | SQLite 库每天被创建、清理一次，但 `createConversation` / `addMessage` / `addThumbnail` / `clearAll` **零调用点**。顺带移除了 `Qt::Sql` 链接依赖 |

同时把 `Flameshot` 里的发送流水线抽成 `AiSession`（见 [aisession.md](aisession.md)），
`flameshot.cpp` 减少约 340 行，7 个 AI 状态成员归零。

**注意**：`tests/ai_coordinator_selftest.cpp` 随协调器一起移除，当前**没有自动化
测试**。补测试最合适的对象是 `RopeStore` 的清单不变量，但它现在通过
`ConfigHandler` 间接依赖 `widgets/capture/capturetoolbutton.h`，需要先把存储目录
改成构造注入才能独立测试。
