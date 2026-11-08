# AIShot AI 模块接口文档 — 总索引

本目录是 AIShot 的 AI 功能模块（`src/ai/` + 少量集成点）的**接口文档**。
给 AI 阅读用：只读本目录，即可完全理解每个接口的职责、依赖、数据流与解耦边界。

> ## ⛔ 动手前必读：[INVARIANTS.md](INVARIANTS.md)
> 涉及 `webview2host.*` / `aiconversationwindow.*` / `Flameshot::gui()` /
> `Flameshot::sendImageToProvider()` 的任何改动，先过一遍那份硬约束清单。
> 里面记录了两轮白屏的实测根因（宿主窗口不可隐藏、渲染进程必须始终认为在前台）、
> 逐条"不能改成什么"、改动前检查清单、以及一条冒烟验证命令。
> **违反任何一条都会复现已修复两次的白屏 bug。**

## 一、模块定位

AIShot 在 Flameshot 基础上新增"截图 → AI 视觉问答"能力。支持两种传输方式：

1. **API 模式**：截图转 base64，直接调用 DeepSeek/豆包的 OpenAI 兼容 Chat Completions 接口，答案在对话小窗内流式渲染。
2. **Web 模式**（当前默认）：截图通过 CDP 注入服务商官方网页版，用户在网页里登录并对话，AIShot 不抓取回答。**支持多服务商**：DeepSeek、豆包各一个标签页，可拖动排序，最前面的为默认发送目标，切到别的标签会重新发送截图。

## 二、目录与文件映射

| 文档 | 对应头文件 | 职责一句话 |
|---|---|---|
| [INVARIANTS.md](INVARIANTS.md) | —（跨文件硬约束） | **不可破坏契约**：白屏根因、逐条禁令、改动前检查清单、冒烟验证 |
| [ESC-HANDLING.md](ESC-HANDLING.md) | `src/widgets/capture/capturewidget.h` | **Esc 退出契约实现说明**（全局钩子 + 取消信号 + 分流），已通过诊断验证 |
| [LOCALIZATION.md](LOCALIZATION.md) | —（跨文件约定） | **界面汉化说明**：三套文案来源、运行时加载条件、新增 `tr()` 文案的流程 |
| [provideradapter.md](provideradapter.md) | `src/ai/provideradapter.h` | Provider 抽象接口 + 数据契约（ChatRequest/ChatEvent） |
| [captureaicoordinator.md](captureaicoordinator.md) | `src/ai/captureaicoordinator.h` | 截图→发送的协调状态机、去重 |
| [openaiadapter.md](openaiadapter.md) | `src/ai/openaiadapter.h` | OpenAI 兼容 API 流式适配器 |
| [webprovideradapter.md](webprovideradapter.md) | `src/ai/webprovideradapter.h` | Web 模式适配器（网页自渲染） |
| [webview2host.md](webview2host.md) | `src/ai/webview2host.h` | WebView2 控件封装（含 CDP 注入） |
| [aiconversationwindow.md](aiconversationwindow.md) | `src/ai/aiconversationwindow.h` | 对话小窗（AI Chat + Web 双标签） |
| [aisettings.md](aisettings.md) | `src/ai/aisettings.h` | 本地配置（API Key/模型/URL） |
| [historyrepository.md](historyrepository.md) | `src/ai/historyrepository.h` | SQLite 历史存储 |
| [aisearchtool.md](aisearchtool.md) | `src/tools/aisearch/aisearchtool.h` | 截图工具栏"AI 搜"按钮 |
| [flameshot-ai-integration.md](flameshot-ai-integration.md) | `src/core/flameshot.h` | Flameshot 单例中的 AI 集成点 |

## 三、整体数据流（截图 → AI 回答）

```
用户按 Alt+A
  └─> Flameshot::gui() 创建 CaptureWidget
        └─> 用户框选 + 点"AI 搜"按钮 (AISearchTool)
              └─> CaptureWidget::aiSearchRequested(editedSelectionImage)
                    └─> Flameshot::handleAiSearch(image)
                          ├─ saveScreenshot: RGB888 → JPEG 临时文件 + m_pendingWebImage
                          └─> sendToTarget(defaultTargetId=最左标签)
                                └─> sendImageToProvider(id)
                                      ├─ 已加载（常态）：activateWebProvider + injectWebFileTo
                                      │      └─> 复用原页面，对话历史原样保留（CDP 注入）
                                      └─ 首次：openWebProvider → WebView2Host 创建 + 导航
                                            └─> navigationCompleted
                                                  └─> injectImageIntoWebView (CDP)
                          [用户点别的标签] webProviderSwitched(id)
                                └─> handleTargetSwitched → sendToTarget(id)
                                      └─ m_sentProviders 去重：已收过只激活，不刷新
                          └─ [API 模式] CaptureAiCoordinator::onManualSearch(image)
                                 └─> ProviderAdapter::send (OpenAiCompatAdapter)
                                       └─> ChatEvent 流式返回
                                             └─> AiConversationWindow::onProviderEvent
```

## 四、核心解耦边界

1. **ProviderAdapter 抽象**：`CaptureAiCoordinator` 只依赖抽象 `ProviderAdapter`，不关心具体是 API 还是 Web。切换传输方式 = 换一个 `setProvider` 的实现。
2. **WebView2Host 独立**：WebView2 的 COM 细节被封装在 `webview2host.{h,cpp}` 内，`AiConversationWindow` 只通过 `navigate/executeScript/injectFile` 等高层方法交互，且非 Windows 平台有空实现兜底。
3. **AiSettings 独立单例**：配置读写与业务逻辑分离，任何模块需要配置时调 `AiSettings::instance()`。
4. **HistoryRepository 独立**：历史持久化独立，只存文本和缩略图路径，不存原始截图。

## 五、关键约定（跨接口）

- **请求句柄**：`RequestHandle = quint64`，由各 Adapter 自增分配，用于关联请求与事件。
- **操作去重**：一次截图选区对应一个 `QUuid operationId`，协调器用它防止重复发送。
- **Web 模式默认**：`Flameshot::initAi()` 里 `m_webModeActive = true`。
- **临时文件**：截图临时存 `%LOCALAPPDATA%\AIShot\AIShot\temp\<uuid>.jpg`；`Flameshot::m_tempFiles` 追踪，注入后延迟 30s 删除，启动时清理 1 小时前的历史残留，退出时由 `releaseAi()` 强制删除（截图属敏感数据）。
- **登录态隔离**：每个服务商独立 WebView2 User Data Folder，Cookie 不互串。
- **对话上下文铁律（最高优先级）**：Web 模式必须**保留网页里上一次的对话记录**。第二次、第三次截图要发给同一个已加载的页面，历史消息与已上传图片不能被冲掉。因此**禁止**在截图发送、切标签、托盘打开、窗口重新显示等自动路径里 `Navigate()` / `Reload()` / 销毁重建 `WebView2Host`；只有用户主动点 Refresh 才允许重建。`sendImageToProvider` 已加载时只做 `activateWebProvider` + `injectWebFileTo`。详见开发手册 §8.3.2。
- **白屏问题（2026-11-08 已根治；两个触发场景都已验证）**：
  - *场景 A：第二次截图*。根因是切标签时 `WebView2Host::hideEvent → put_IsVisible(FALSE)`。这是 WebView2 的"显式停止渲染"语义（释放合成表面 + renderer 休眠），不是浏览器的 tab 隐藏；之后 `put_IsVisible(TRUE)` 唤不回来，renderer 继续吞 CDP 命令，所以 `reuse` 之后一行 `injectFile` 都没有。浏览器切 tab 走 `WebContents::WasHidden/WasShown`，只暂停绘制、切回立即重绘，WebView2 不替你补这一步。
  - *场景 B：关闭窗口后再截图*。**宿主 HWND 一旦被隐藏就不可逆**：实测 ①`put_IsVisible(FALSE)`、②完全不调 API 只 `hide()`、③按规范顺序恢复（`NotifyParentWindowPositionChanged` → `put_Bounds` → `IsVisible(TRUE)` → `Page.bringToFront` → `forceRepaint`）三种全部白屏。所以关闭对话窗口时**根本不能 hide**：`closeEvent` 改为 `event->ignore()` + `parkOffscreen()`（保持 `WS_VISIBLE` 移出虚拟桌面）+ `ITaskbarList::DeleteTab` 撤销任务栏/Alt+Tab 条目。
  修复五件套：① `put_IsVisible` 创建时设一次 TRUE，此后**永不翻转**（`hideEvent` 只记日志）；② `injectFile()` 前发 CDP `Page.bringToFront` 做 tab 激活（不改 DOM、不导航）；③ 每次 CDP 尝试带 1200ms 看门狗，超时重新激活并重发（`m_injectTicket` 令牌作废旧回调），`DOM.setFileInputFiles` 单独 3s 超时只告警不重试（重试会让豆包传两张图）；④ `parkOffscreen()` / `restoreFromOffscreen()` 后对所有宿主调 `notifyHostMoved()`；⑤ 复用路径注入延迟 `singleShot(0)` → `120ms`。另加 `restoreSurface()` 在窗口从离屏/最小化回来时重新武装控件（位置→真实 bounds→前台标签→重绘）。
  验收（`AISHOT_AI_SMOKE=1 flameshot.exe --ai-web`，三轮）：`parkOffscreen` → `restoreFromOffscreen` → `reuse <id>` → `activatePage [id]` → `injectFile: input nodeId=...` → `capturePageTo: saved N bytes`；round3 日志含 `close: parked offscreen` / `taskbar entry visible=false` / `restoreSurface`。`smoke_round3.png` 里三张测试图都在。**「每次销毁重建」虽能消白屏但清空对话记录，仍然禁止。**
  **不要再单独重试的失败方案**：每次销毁重建、只处理标签层 Z 序、严格同步 IsVisible + `Page.setWebLifecycleState(active)` + resume、单独靠 4 个反后台化参数、单独 `forceRepaint`、`--disable-gpu*`、`Reload`、pendingUrl 强制 navigate、先注入后 show、`QTabBar + 页面常驻叠加`、**hide 宿主窗口后再恢复**。
- **UI 硬约束（用户明确要求）**：`AiConversationWindow` 保持标准 `QTabWidget` 三标签（`setMovable(true)` 可拖动）、Refresh / Pin 按钮与原有布局。为修白屏曾改成 `QTabBar + m_pageHost` 页面叠加并把窗口移出屏幕，用户明确否决，**2026-11-07 15:45 已整体撤销**。后续不得再以修 bug 为名改动界面结构或窗口可见行为。详见开发手册 §8.3.2。

## 六、安全与运维约定（2026-11-07 代码审查加固）

1. **统一日志**：所有 AI/WebView2 模块用 `src/ai/ailogging.h` 的 `AiLog::debug/info/warn`，禁止再各写一份 `logLine`。`Debug` 默认不落盘（`AISHOT_AI_DEBUG=1` 才全量），`Info`/`Warn` 始终记录；512KB 轮转保留一份 `.1`；路径/URL 必须经 `safePath()` / `safeUrl()` 脱敏。
2. **注入白名单**：`WebView2Host::navigate()` 记录 `m_expectedHost`，`injectFile()` 前用 `get_Source()` 校验 host 一致；不一致则拒绝注入并上报 `blocked host`。禁止把截图注入到第三方页面。
3. **凭据传输**：Base URL 在 `AiConfigWidget` 与 `OpenAiCompatAdapter::send()` 双重校验（https + 无 userinfo + 无 query）。API Key 明文存本地 INI 是**既定产品决策**，未改加密；如需 DPAPI 加密须单独确认。
4. **退出时序**：`Flameshot` 通过 `QCoreApplication::aboutToQuit` → `releaseAi()`（幂等）在 `QApplication` 存活时释放窗口/WebView2/SQLite，保证 `controller->Close()` 执行，避免 User Data Folder 锁残留。
5. **历史库**：Qt SQLite 每次 `exec()` 只能一条语句；`ensureSchema`/`clearAll` 已拆单条 + 事务，`addThumbnail` 用标量子查询，`purgeOlderThan` 先删 messages 再删 conversations（外键默认关闭），已补索引；`open()` 返回值必须检查。
6. **诊断开关**：`--ai-web` 需同时设 `AISHOT_AI_WEB_DIAG=1` 才自动打开网页；`AISHOT_AI_SMOKE=1`（同样配 `--ai-web`）会无人值守重放"首发 → park/restore → 切标签 → 再发"，并把 renderer 侧页面截图写到 `%LOCALAPPDATA%/AIShot/AIShot/logs/smoke_round{1,2}.png`。后者会往真实账号发测试图，仅供诊断。
7. **性能约定**：`WebView2Host::forceRepaint()`（手动 API，正常流程无调用点）用 `m_repaintPending` 合并同轮重复请求；SSE 缓冲改偏移索引 + 1MB 上限；图片编码长边限 1600px。
8. **禁止**：不要用 `hide()` 做截图避让（用 `parkOffscreen()`）；**不要 hide / close 承载 WebView2 的顶层窗口**（`closeEvent` 必须 `ignore()` 后离屏 park）；不要改 `AiConversationWindow` 的标签栏结构；不要在自动路径里重建/重新导航 WebView2 页面；**不要在任何路径里把 `put_IsVisible` 设回 FALSE**；不要在移动顶层窗口后漏掉 `notifyHostMoved()`。

完整说明见开发手册 §8.5。
