# WebView2 不可破坏契约（INVARIANTS）

> **这份文件是硬约束清单，不是设计说明。**
> 任何涉及 `src/ai/webview2host.*`、`src/ai/aiconversationwindow.*`、
> `Flameshot::gui()`、`Flameshot::sendImageToProvider()` 的改动，
> **动手前必须逐条核对本文末尾的检查清单，改完必须跑冒烟验证。**
> 违反其中任何一条，都会复现已修复两次的白屏 bug。

最近一次全量验证：**2026-11-08 12:58，三轮冒烟全绿**。

---

## 0. 一句话铁律

> **WebView2 的渲染进程必须永远认为"宿主窗口在屏幕上、页面是前台标签"。
> 一旦这个信念被打破，就再也修不回来。**

这不是保守，是实测结论：在这版 WebView2 Runtime 上，
宿主 HWND 被隐藏后该 renderer **永久**不再响应 CDP，与调用顺序无关。

---

## 1. 为什么（三组对照实验，2026-11-08）

用户在 **关闭对话窗口后再次截图** 时白屏。三组实验，同一台机器、同一 runtime：

| 关闭窗口时做的事 | 重新打开后 |
|---|---|
| `put_IsVisible(FALSE)`；打开时 `put_IsVisible(TRUE)` + 规范顺序恢复 | ❌ 白屏，CDP 十次超时 → `retry exhausted` |
| 完全不调任何 API，只让 Qt `hide()` 窗口 | ❌ 同样白屏 |
| 只 hide；打开时 `NotifyParentWindowPositionChanged` → `put_Bounds` → `put_IsVisible(TRUE)` → `Page.bringToFront` → `forceRepaint` | ❌ 依然白屏 |

**推论**：问题不在"恢复得对不对"，而在"隐藏"这个动作本身。
所以正确做法不是"正确地隐藏再正确地恢复"，而是 **根本不要隐藏**。

### 另一半：为什么切标签也不能转发隐藏

`QTabWidget` 会隐藏非当前页。把这个隐藏转发给 WebView2（`put_IsVisible(FALSE)`）
不是浏览器 tab 的 `WasHidden`，而是**显式"停止渲染"指令**：释放合成表面 + renderer 休眠。
随后 `put_IsVisible(TRUE)` 唤不回，CDP DOM 命令被吞，页面停在白屏。

浏览器切 tab 走 `WebContents::WasHidden()` / `WasShown()`——**只暂停绘制，切回立即重绘**。
WebView2 不会替你补 `WasShown` 这一步，必须自己发 CDP `Page.bringToFront`。

这正是"网页版豆包/DeepSeek 能一直保留对话、嵌进去的不行"的全部差别。

---

## 2. 当前实现：这些点不能改

路径相对 `flameshot/src/ai/`。每一条都标注了**破坏后的症状**。

### 2.1 `webview2host.cpp`

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `createController()` | `put_IsVisible(TRUE)` 全文件**只出现这一次** | 任何地方再调 `put_IsVisible(...)` | 白屏，CDP 永久无响应 |
| `hideEvent()` | **只写日志**，不碰 controller | 加 `put_IsVisible(FALSE)` | 切一次标签就白屏 |
| `showEvent()` | 只 `NotifyParentWindowPositionChanged()` + `resizeController()` | 加 `put_IsVisible(TRUE)`（无意义且危险）、加 `Reload`/`Navigate` | 白屏 / 对话被清空 |
| `injectFile()` | ① `activatePage()` ② 若距上次 restoreSurface < 400ms 则等剩余时间 ③ `findAndInject()` | 去掉 `activatePage()`、去掉 400ms 等待 | 后台标签注入挂起 / 刚重开时注入丢失 |
| `findAndInject()` | 每次尝试 `++m_injectTicket` + 1200ms 看门狗；回调校验 ticket | 去掉看门狗、去掉 ticket 校验 | 失败时静默无日志；旧回调污染新状态 |
| `setFileInputFiles()` | 3s 超时**只告警 + emit error**，不重试 | 加自动重试 | 豆包上传**两张**重复图 |
| `setFileInputFiles()` | **不手动 dispatch change** | 加 `dispatchEvent(new Event('change'))` | 同上，重复上传 |
| `restoreSurface()` | 顺序固定：`NotifyParentWindowPositionChanged` → `resizeController` → `activatePage` → `forceRepaint` | 调换顺序（尤其先 visible 后 bounds） | 恢复后白屏 |
| `notifyHostMoved()` | `NotifyParentWindowPositionChanged()` | 删掉或忘记调用 | 移到屏幕外再回来，surface 位置错，白屏 |
| — | **本类没有 hide / suspend / resume 方法** | 新增这类方法 | 迟早被误用，重回白屏 |

### 2.2 `aiconversationwindow.cpp`

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `closeEvent()` | ① `m_quitRequested` 为真 → **`event->accept()`**；② 否则 `saveGeometry()` → `setTaskbarEntryVisible(false)` → `parkOffscreen()` → **`event->ignore()`** | 去掉 ① 或让 ① 也 ignore；② 改成放行 / 调 `hide()` | 去掉 ① → **托盘「退出」关不掉进程**（见下方退出契约）；② 被隐藏 → 关窗后再截图必白屏 |
| `setQuitRequested(bool)` | 由 `Flameshot::prepareForQuit()` 在 `quit()` 之前置真 | 改成依赖 `aboutToQuit` 自动置真 | `aboutToQuit` 根本发不出来（循环被窗口的 ignore 卡住），永远等不到 |
| `setTaskbarEntryVisible()` | `ITaskbarList::DeleteTab` / `AddTab`，`m_taskbarHidden` 缓存 | 删掉（窗口"关闭"后仍占任务栏和 Alt+Tab） | 用户看到关不掉的窗口 |
| `showForRequest()` | `setTaskbarEntryVisible(true)` → `restoreFromOffscreen()` → `show/raise/activate` → 若来自 park 则 `restoreWebViewSurfaces()` | 去掉 AddTab / 去掉 restoreSurfaces | 任务栏图标回不来 / 长时间离屏后注入失败 |
| `parkOffscreen()` / `restoreFromOffscreen()` | 末尾都调 `notifyWebViewsHostMoved()` | 删掉 | WebView2 按旧屏幕位置合成 |
| `showEvent()` | `singleShot(0)` 延后一帧再 `restoreWebViewSurfaces()` | 改成立即同步调用 | 窗口尚未 map，surface 尺寸为空 |
| `openWebProvider()` | **已加载就绝不 Navigate/Reload/重建** | 加自动重建"修复白屏" | 清空对话记录（产品硬约束） |
| `reopenWebProvider()` | 只有用户点 Refresh 才能调 | 在自动路径调用 | 清空对话记录 |
| `switchToProvider()` / `addTab` | 用 `m_programmaticSwitch` 抑制伪信号 | 去掉 | 程序切标签触发伪 `webProviderSwitched` → 重复发图 |

> **退出契约（2026-11-08 实测）**：`closeEvent` 的 `event->ignore()` 不只让用户"关不掉窗口"，
> 它还**吞掉了整个退出请求**。点托盘「退出」→ `quit()` → Qt 让窗口关闭 → `ignore()` →
> 事件循环不收敛 → 进程常驻、`aboutToQuit` 永远不触发。
> 因此所有退出入口都必须**先** `Flameshot::prepareForQuit()`（把 `m_quitRequested` 置真）
> **再** `QCoreApplication::quit()`。当前入口：托盘 Quit、`AISHOT_QUIT_AFTER` 定时退出。
> 验收日志应出现：`quit requested` → `closing for shutdown` → `quit: aboutToQuit` →
> `releaseAi: done`，进程在 1 秒内消失（`AISHOT_AI_WEB_DIAG=1 AISHOT_QUIT_AFTER=16 flameshot.exe --ai-web`
> 是最贴近真实场景的复现：页面已加载、WebView2 渲染进程在跑）。

### 2.3 Esc 契约（**一次按键 = 同时退出截图 + AI 对话窗口**；置顶时只退截图）
> 实现细节、代码片段、验收日志、失败方案清单见 **[ESC-HANDLING.md](ESC-HANDLING.md)**（存档）。

截图窗口里的 Escape **只有一个含义：退出，回到桌面**——截图窗口关掉，AI 对话窗口也关掉，
与当前处于什么状态无关（有无活动工具、面板是否可见、toolWidget / 取色器是否打开、
AI 窗口是否开过）。

**唯一例外（2026-11-10 用户要求）**：AI 窗口处于**置顶**状态时，Esc 只关掉截图浮层，
AI 窗口回到原来的位置继续留着；取消置顶后恢复"一起关"。

```
Escape → (WH_KEYBOARD_LL 钩子 / QShortcut / keyPressEvent 三者任一)
       → emit CaptureWidget::captureCancelled   （置 m_captureCancelled = true）
       → CaptureWidget::close() → destroyed()
       → m_captureCancelled ? Flameshot::dismissOrKeepAiWindow(parkGen)
                            : AiConversationWindow::restoreFromOffscreen(parkGen)

dismissOrKeepAiWindow:  isPinned() ? restoreFromOffscreen(parkGen)  ← 置顶：只退截图
                                  : dismiss()                       ← 否则：两个一起关
```

关键点：

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `CaptureWidget::showEvent()` | 显示时 `installEscapeHook()`（`WH_KEYBOARD_LL`），`closeEvent` / 析构 `removeEscapeHook()` | 删掉钩子、或改成只在 `keyPressEvent` 里处理 | **Esc 完全没反应**：截图窗口以外的窗口（park 在屏幕外的 AI 窗口 + 内嵌 WebView2 子 HWND）持有键盘焦点，Qt 收不到任何按键 |
| `escapeHookProc()` | 见到 `VK_ESCAPE` 且截图可见 → 投递 `deleteToolWidgetOrClose` 并 `return 1` 吞掉按键 | 改成同步直接 `close()`（在钩子里做重活）、或忘记 `CallNextHookEx` | 前者在输入钩子里重入 Qt 事件循环；后者把系统所有按键链断掉 |
| `escapeHookProc()` 的对话框例外 | `escapeBelongsToDialog()` 为真时不拦截、放行 | 一并拦截 | "真的要退出吗"弹窗里的 Esc 失效 |
| `CaptureWidget::deleteToolWidgetOrClose()` | `emit captureCancelled()` 后 **直接** `close()`（仅保留 `showQuitPrompt()` 确认弹窗） | 加回"活动工具 / 图层 / 面板 / toolWidget / 取色器"的分层退栈 | 第一次按下只是关了用户看不见的东西（面板默认可见），要按好几次 |
| `CaptureWidget::captureCancelled()` 信号 | 在 `close()` **之前**发出 | 改到 `close()` 之后 / 删掉 | `destroyed()` 回调先把 AI 窗口 restore 回来，AI 窗口反而弹到桌面上 |
| `Flameshot` 的 `destroyed()` 回调 | 看 `m_captureCancelled`：真 → `dismissOrKeepAiWindow(parkGen)`（置顶 → restore，否则 dismiss），假 → `restoreFromOffscreen(parkGen)` | 一律 restore / 一律 dismiss | 前者 Esc 之后窗口又弹回来；后者置顶时把用户特意留下的窗口也关掉 |
| `CaptureWidget::keyPressEvent()` | Escape 走 QShortcut 未触发时**兜底**调 `deleteToolWidgetOrClose()` | 删掉兜底、或改成只打日志 | 钩子安装失败时 Esc 变成空操作 |
| `Flameshot::gui()` | 每次截图前 `m_captureCancelled = false` | 忘记复位 | 上一次 Esc 的状态泄漏到下一次，发送截图后 AI 窗口不显示 |
| `Flameshot::gui()` 遇到残留的截图窗口 | `++m_captureToken` → `close()` 旧窗口 → 继续新建一个（Alt+A 语义永远是"开一张新的"） | 改成 `emit captureFailed()` 或直接 `return` | 截图浮层还在屏幕上时再按 Alt+A **完全没反应**（`captureFailed` 在托盘/热键路径没有监听者；CLI 路径反而会 `qApp->exit()` 退出程序） |
| `destroyed()` 回调的 `captureToken` 校验 | token 与当前值不一致 → 直接 `return`（这是被新截图替换掉的旧窗口） | 去掉校验、一律 `restoreFromOffscreen()` | 按 Alt+A 重开截图时，旧窗口的 `destroyed` 把 AI 窗口 restore 到新浮层上面（`parkGeneration` 挡不住：替换时没有新的 park，代次没变） |
| `AiConversationWindow::parkOffscreen()` | **开头**先 `releaseForegroundActivation()`，再判断 `m_parked` | 去掉、或只在"首次 park"时调用 | AI 窗口移出屏幕但仍占前台，焦点全在它身上（钩子能兜住 Esc，但打字/快捷键仍然错位） |
| `Flameshot::gui()` 显示截图窗口后 | `raise/activateWindow/setFocus` + Win32 `SetForegroundWindow` + `SetFocus` | 只留 Qt 层调用 | Qt 抢不到前台，用户以为截图"没激活" |

**为什么必须有全局钩子（2026-11-08 14:35 实测）**：`parkOffscreen()` 只 move、保持
`WS_VISIBLE`，Windows 不会像 `hide()` 那样把键盘焦点移走。窗口移到屏幕外之后仍然是前台
窗口，它的 WebView2 子 HWND 甚至持有 Win32 键盘焦点——此时 Qt 的 QShortcut 和
`keyPressEvent` **一条都不会触发**，日志里连一个 Escape 行都没有。这就是"按 Esc 毫无反应"
的真正原因。`WH_KEYBOARD_LL` 不看焦点归属，在按键派发到任何窗口之前就能看到：

```
ESC-DIAG: foreground before park = AIShot AI Chat   ← 截图前 AI 窗口占着前台
released foreground activation (parked/dismissed)
ESC-DIAG: foreground after park =                   ← 已释放
Escape hook: installed
Escape hook: observed VK_ESCAPE (visible=...)       ← 钩子确实看到了真实按键
```

Qt 层那两道保险（让出前台 + 强制前台）仍然保留：它们决定输入焦点落在哪，钩子只是兜底。

**Esc 之后 AI 窗口怎么办**：**一起关掉**（`dismiss()`：离屏 park + 撤任务栏条目），
让用户回到干净桌面。区分靠 `m_captureCancelled`：Esc 取消 → dismiss；截图正常发送 →
`restoreFromOffscreen(parkGen)` 恢复。窗口只是"关闭"状态，WebView2 页面与对话记录都还在，
下次 Alt+A 发送一次 `showForRequest()` 就会原样回来。

验证：`AISHOT_ESC_DIAG=1 AISHOT_AI_DEBUG=1 flameshot.exe --ai-web`（不显示截图窗口，
只注入一次真实 Esc 验证钩子，不干扰桌面）。期望日志（2026-11-08 14:39 实测）：

```
Escape hook: installed
Escape hook: observed VK_ESCAPE (visible=false)
ESC-DIAG: SendInput vk_escape sent=2
Escape hook: removed
Escape: leaving the capture and the AI window
taskbar entry visible=false
AiConversationWindow dismissed (taskbar entry removed)
ESC-DIAG: capture destroyed
ESC-DIAG: after 1st esc, aiOpen=0 captureAlive=false   ← 一次按键，两个界面都关
```


### 2.4 `flameshot.cpp`

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `gui()` 截图前 | **无条件** `parkOffscreen()`，然后 `processEvents(ExcludeUserInputEvents)` | 改回 `hide()`、或加 `isVisible()` 判断 | 白屏 / park 根本没执行（2026-11-07 15:43 事故） |
| `gui()` | `CaptureWidget::destroyed` → 按 `m_captureCancelled` 分流：`dismiss()` 或 `restoreFromOffscreen(parkGen)` | 删掉（Esc 取消路径会永久停在屏幕外）、或一律 restore（Esc 后 AI 窗口又弹回来） | 窗口消失 / 关不掉 |
| `sendImageToProvider()` | 先 `showForRequest()`，已加载则 `activateWebProvider` + `singleShot(120)` 后注入 | 改回 `singleShot(0)`、先注入后 show | 注入打进未 ready 的窗口，静默挂起 |
| `sendToTarget()` | `m_sentProviders` 保证每张图每个目标只发一次 | 去掉去重 | DeepSeek 里堆重复图 |
| `releaseAi()` | `aboutToQuit` 里 delete 窗口 | 删掉（静态单例析构晚于 QApplication） | User Data Folder 锁残留，下次启动 `ENV CREATE FAILED` |
| `gui()` 遇到残留截图窗口 | `++m_captureToken` → `close()` 旧窗口 → 落下继续新建 | `emit captureFailed()` / 直接 `return` | 浮层还在时再按 Alt+A **没反应**（见 §2.5） |
| `refreshScreenshotHotkey()` | 绑定没变且 `isRegistered()` 为真时**不动**注册；否则重建并记日志 | 每次 `ConfigHandler::fileChanged` 都 delete+new | 配置在每次截图后重写，注册被反复销毁重建，可能留下"系统认为占用、实际无人处理"的孤儿注册 |

### 2.5 Alt+A 契约（**按一次就该出一张新截图，次数无限，且不能闪**，2026-11-08）

用户可见行为：任何时刻按 Alt+A 都必须出现一张全新的截图浮层；已有浮层就换一张新的，
而不是"什么都不发生"，也**不能出现桌面闪一下**。

实现要点：

1. `Flameshot::gui()` 里 `m_captureWindow != nullptr` 时：`++m_captureToken` → 取旧浮层的
   `originalScreenshot()` 和 `screen()` → **不关旧浮层**，直接拿这份图建新浮层 → 新浮层 show
   之后（Windows 在 `singleShot(0)` 里、`raise`/`SetForegroundWindow` 之后）才 `close()` 旧的。
2. **替换时绝不能重新抓屏**：旧浮层此刻盖着整个屏幕，`grabEntireDesktop()` 会把旧浮层本身
   拍进去。这也是闪屏的根源——"关旧浮层 → 桌面露出 → 抓屏（几十毫秒）→ 新浮层出现"，
   中间那段就是用户看到的闪。现在旧浮层一直盖着，新浮层用同一张图，画面连续。
   `CaptureWidget` 的 `reuseSnapshot` / `reuseScreen` 参数就是为此存在；为 null 才是正常抓屏。
3. **换窗口那几毫秒也不能露底**（2026-11-08 18:30 实测）：`show()` 到首帧绘制稳定要
   **4~7 ms**（本机 8 次：4/5/5/5/6/6/6/7）。不到半帧，正是"有时候闪有时候不闪"的原因——
   取决于这 6 ms 里有没有赶上一次屏幕合成。所以顺序必须是：
   `show()` → 立刻 `previous->raise()` 把旧浮层顶回最前（同一张图，看不出变化）→
   首帧 `paintEvent` 里 `emit firstFramePainted()`（接收方抢前台并 `raise()` 新浮层）→
   再 `close()` 旧浮层。
   `activateWindow()` / `SetForegroundWindow` **必须延后到首帧**，否则抢前台会把还没画的
   空窗口顶到最上面，前面做的全白费。被替换的旧浮层要 `markReplaced()`，
   `paintEvent` 里跳过"失去焦点"提示，否则它重绘时会闪出那行字。
   顺带实测：`show()` 后立刻 `repaint()` **无效**，首帧依旧 5~7 ms，别指望它。
3. `CaptureWidget::destroyed` 回调带 `captureToken`，与 `m_captureToken` 不一致就 `return`：
   被替换掉的旧窗口不得 `restoreFromOffscreen()`，否则 AI 窗口会盖在新浮层上
   （`parkGeneration` 挡不住这种情况——替换时没有新的 park，代次没变）。
4. **Escape 钩子归属**：`installEscapeHook()` 每次都把 `g_escapeTarget` 指向自己；
   `removeEscapeHook()` 只在 `g_escapeTarget == this` 时才 unhook。因为替换流程里新旧浮层会
   短暂共存，若旧浮层关闭时无条件 unhook，会把新浮层的钩子一起卸掉 → Esc 直接失效。
5. 拍照结束（`destroyed`）后 `ensureScreenshotHotkey()` 自查一次注册；丢了就重建，
   最多重试 3 次并写日志 `hotkey: not registered after the capture, re-registering`。
6. "AI 搜"按钮（`REQ_AI_SEARCH`）只 `emit aiSearchRequested(...)`，**不要 `close()` 浮层**：
   浮层留在原地，AI 窗口（always-on-top）显示在它旁边，用户还要回头看选区。也不要设
   `m_captureDone`（析构里会顺手 `exportCapture()` 再存一份盘）。
   "浮层残留"不再是问题 —— 下次 Alt+A 会把它换掉（第 1 条）。

验收日志（都是 INF，不需要 `AISHOT_AI_DEBUG`）：

```
hotkey: Alt+A registered
hotkey: activated
gui: request (capture window none)
Escape hook: installed
hotkey: activated                                   ← 第二次按 Alt+A
gui: request (capture window open)
gui: replacing a leftover capture window (visible=true)
capture: reusing the previous grab (1920x1080), no re-grab   ← 关键：没有重新抓屏
capture: first frame painted 28 ms after creation (6 ms after show), closing the replaced overlay
capture destroyed: superseded by a newer capture             ← 必须出现，且不能跟 restoreFromOffscreen
```

中间**不能**出现 `Escape hook: removed` —— 出现说明旧浮层把新浮层的钩子卸了（第 4 条）。

---

### 2.6 浏览器地址栏 / 标签页契约（2026-11-09）

窗口顶部仍是标准 `QTabWidget`，但标签分两类：**固定标签**（AI Chat / DeepSeek / 豆包，不可关闭）与
**浏览标签**（地址栏回车新开，带 ×，可关闭）。每个网页标签顶部是一条圆角地址栏，刷新按钮内嵌在其右端。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `registerWebProvider()` / `moveChatTabToEnd()` | `addTab` / `insertTab` 之后立刻 `removeCloseButton(index)`（`QTabBar::setTabButton(..., nullptr)`） | 只依赖 `setTabsClosable(true)`、或删掉这两处调用 | 豆包 / DeepSeek 上出现 ×，用户能把对话页关掉（产品禁止） |
| `createBrowserTab()` | 先 `addTab` + `setCurrentIndex`，**再** `rebuildWebView()` 建 host | 先建 host 再加标签（宿主在隐藏页里出生） | 新标签页首帧空白，需 `Page.bringToFront` 才可能恢复 |
| 浏览标签的 User Data Folder | 每标签一个独立目录 `webview/tabs/<pid>-<id>`，关闭时删除，`initAi()` 启动时整目录清理 | 复用 provider 目录 / 多个 host 共用同一目录 | `ENV CREATE FAILED`（一个目录只允许一个 environment）或 Cookie 串号；不清理则无限占盘 |
| `defaultTargetId()` | `defaultWebProviderId()` 只遍历 `m_webTabs`，浏览标签返回空 id 被跳过 | 直接返回 `widget(0)` 的 id | 截图发到浏览页 / 目标为空导致完全不发送 |
| `onTabChanged()` | 只有 provider 才 `emit webProviderSwitched` | 给浏览标签也发 | 点一下 Bing 标签就把截图重发一遍 |
| 地址栏回车 `navigateFromAddressBar()` | **一律新开浏览标签**；provider 页只读取 URL 显示 | 在当前 provider 里 `Navigate()` | 清空该页对话记录（违反最高优先级的产品约束） |
| 地址栏刷新 `reloadWebTab()` | provider → `reopenWebProvider()`（重建，用户选定）；浏览标签 → 重建并回到同一 URL | 在 provider 上改成原地 Reload；或在自动路径重建 | 与用户约定不符 / 自动路径清空历史 |
| `WebView2Host::navigationStarted/sourceChanged/faviconChanged` | 只更新标签图标和地址栏文本 | 在这些回调里 Navigate / Reload / 改可见性 | 打开页面就触发导航风暴 / 白屏 |
| `updateTabIcon()` | 加载中画 16px 旋转弧，完成用页面 favicon，取不到用内置徽标 | 依赖 `QMovie` 或额外顶层窗口 | 图标不刷新 / 拖影；本项目已实测顶层 QLabel 在 Windows 上可能完全不合成 |
| `WebView2Host::newWindowRequested` | 先 `put_Handled(TRUE)` 取消系统窗口，再把 URL 延后一个事件循环交给 `openBrowserTab()` 开应用内标签页 | 不处理该事件 / 忘记 `put_Handled(TRUE)` / 在 COM 回调里同步建 WebView2Host | **系统浏览器弹出独立 Edge/Bing 窗口**（2026-11-09 用户反馈：搜索、豆包/DeepSeek 里的链接都会弹）；同步重建则可能重入死锁 |

> 加载指示器与 favicon 走 `ICoreWebView2NavigationStarting` / `SourceChanged` /
> `ICoreWebView2_15::GetFavicon`。`_15` 在旧 runtime 上可能不存在，必须保留内置兜底
> （DeepSeek 蓝底 D、豆包深底「豆」、浏览页用标准图标），不能让标签空着。
>
> **新窗口一律进应用内标签页**（用户 2026-11-09 明确要求）：`target="_blank"`、`window.open()`、
> Ctrl+点击、页面自带搜索框提交都会触发 `NewWindowRequested`。不接管时 WebView2 把 URL 交给
> 系统默认浏览器，桌面上会冒出独立的 Edge/Bing 窗口。地址为 `about:blank` 的脚本弹窗（常见于
> 第三方登录）直接丢弃并记日志——这种弹窗需要 `window.opener`，应用内标签页给不了。

### 2.7 AI 窗口置顶 / 自绘标题栏契约（2026-11-09）

窗口是 `Qt::Window | Qt::FramelessWindowHint`，标题栏自绘：`[标题] …… [置顶][最小化][最大化][关闭]`。
置顶按钮紧挨最小化左边，图标就是截图工具栏那张 `pin.svg`（`PathInfo::whiteIconPath()`），
**默认不置顶**（图标是标题文字色），点开才整枚染绿 `#35C759`。标题栏与标签栏之间没有分隔线。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `applyOnTop()` | `SetWindowPos(hwnd, HWND_TOPMOST / HWND_NOTOPMOST, SWP_NOMOVE\|SWP_NOSIZE\|SWP_NOACTIVATE)` | `setWindowFlag(Qt::WindowStaysOnTopHint, ...)` | Qt **销毁并重建 HWND**：窗口当场消失，下次截图点 AI 搜也不回来（2026-11-09 用户反馈的原始 bug） |
| 窗口创建 | 构造函数末尾 `applyOnTop(m_pinned)`，提前建好原生窗口 | 把 `WindowStaysOnTopHint` 写回 `setWindowFlags` | 取消置顶后 `show()` 会重新套上置顶，按钮图标与实际 z-order 不符 |
| `togglePin()` | 只改 z-order、换图标、`emit pinToggled` | 在这里 `hide()` / `close()` / 重建窗口 | 宿主 HWND 一旦不可见，WebView2 renderer 永久白屏 |
| `initAi()` 里的 `pinToggled` | 只做 `m_captureWindow->close()`（普通关闭） | `deleteToolWidgetOrClose()` / `emit captureCancelled()` | cancel 会让 `dismiss()` 关掉 AI 窗口，与"点置顶后窗口留着"完全相反 |
| 最小化 / 关闭按钮 | `showMinimized()` / `QWidget::close()`（close 仍走 `closeEvent` → `dismiss()` + park） | 直接 `hide()` | 白屏；或进程无法退出（closeEvent 的 ignore 被绕开） |
| 标题栏拖动 | `TitleBar` 里 `windowHandle()->startSystemMove()` | 自己 `move()` 跟随鼠标 | 没有系统贴边/多屏手感，拖动中 WebView2 合成错位 |
| 缩放手柄 | `QSizeGrip` 放在底部一行（布局内） | 浮在 WebView2 上方的子控件 | 原生子窗口会盖住它，看不见也点不到 |
| 最大化 | `toggleMaximize()` 手动 `setGeometry(screen->availableGeometry())` + 记住 `m_restoreGeometry` | `showMaximized()` / `setWindowState(Qt::WindowMaximized)` | 无边框且没有 `WS_THICKFRAME` 的窗口会被 Windows 最大化到**整块屏幕（压住任务栏）** |
| `showForRequest()` 的显示调用 | 先判 `isMinimized()`：是就 `showNormal()`，否则 `show()` | 一律 `show()` | 最小化过的窗口点 AI 搜**毫无反应**（`ShowWindow(SW_SHOW)` 不会清 `WS_MINIMIZE`，窗口留在任务栏里），2026-11-10 用户反馈的 bug |
| 任务栏按钮点击切换 | `enableTaskbarClickToggle()` 用 `SetWindowLongPtr(GWL_STYLE)` 补回 `WS_MINIMIZEBOX \| WS_SYSMENU`（构造函数末尾 + 每次 `showEvent` 幂等重设） | 依赖 Qt 的 `Qt::WindowMinimizeButtonHint`、或以为"窗口在任务栏里"就自动能切换 | `Qt::FramelessWindowHint` 会清掉 `WS_MINIMIZEBOX`，Explorer 只对带这个位的窗口把点击翻译成 `SC_MINIMIZE`——结果点任务栏按钮毫无反应（2026-11-10 用户反馈）。注意只能改 style 位，**不要**为它 `setWindowFlags` |
| `setCaptureActive()` | `gui()` 开截图时置 true，`CaptureWidget::destroyed`（token 匹配后）置 false | 用 `m_parked` 推断 / 忘记在结束处置 false | 截图浮层是 top-most，取消置顶后 AI 窗口会被它整个盖住（点 AI 搜像没反应）；反过来忘记回退，则"取消置顶"后窗口永远压在最前，按钮图标在撒谎 |

> 语义（用户 2026-11-09 决定）：**置顶 = 常驻最前**。点置顶时如果正有一个截图浮层，浮层立刻关闭、
> AI 窗口留在原地；之后的截图仍会把它 park 到屏幕外（不拍进截图），点 AI 搜再回到原位。
> **Esc 与置顶**（2026-11-10 用户要求，见 §2.3）：置顶状态下 Esc **只关截图**，AI 窗口回到原位继续留着；
> 非置顶状态下 Esc 仍然是"两个一起关"。
>
> 截图期间（`m_captureActive`）窗口**临时**加入 top-most 带，与 pin 状态无关；截图结束
> `setCaptureActive(false)` 后按 `m_pinned` 复原。这是为了不被 top-most 的全屏截图浮层盖住。

---

### 2.8 多显示器截图契约（2026-11-10）

**没有任何"选哪块屏"的 UI**：托盘「选择屏幕」子菜单、启动器里的显示器下拉、
设置里的「捕获活动显示器」复选框全部删除。`General/captureActiveMonitor` 这个 ini 键**保留在
`recognizedGeneralOptions` 里**只为兼容旧配置（`checkUnrecognizedSettings` 会把未知键报成配置错误），
代码不再读它的值。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `ScreenGrabber::grabEntireDesktop()` | Windows 分支：`windowsScreenshot()` 本身就是整块虚拟桌面的物理像素合成图，统一 DPR 时直接 `setDevicePixelRatio(dpr)` 返回，`m_selectedMonitor = -1` | 调 `selectMonitorAndCrop()`；或返回 DPR=1.0 的图 | 重新冒出「Monitor 1/2 … 点击选择」预览窗；缩放屏上浮层被放大、截图错位 |
| 混合缩放（各屏 DPR 不同） | 退回 `cropToMonitor(光标所在屏)`，仍然**不弹窗** | 把混合 DPR 的合成图塞进一个 DPR | 只能按某一档缩放绘制，跨屏区域错位、出现黑边 |
| `CaptureWidget` 全屏分支 | `selectedScreen == nullptr` → `move(虚拟桌面左上角)` + `resize(抓图尺寸 / DPR)`，这就是整桌面浮层 | 传一个具体 `QScreen` | 浮层只铺一块屏，另一块屏点不到 |
| `CaptureWidget::m_fullDesktop` | `selectedScreen == nullptr` 时置 true；`ButtonHandler` 的可用区域用 `rect()` | 仍用单屏矩形 | 按钮只能摆在左上角那块屏内，跨屏框选时工具栏跑到别处 |
| Alt+A 复用快照的 `reuseScreen` | `previousCapture->isFullDesktopCapture() ? nullptr : previousCapture->screen()` | 一律传 `previousCapture->screen()` | 替换浮层被挪到那块屏，而图是整桌面的 → 位置和内容全错 |
| CLI `--screen N` | `preSelectedMonitor >= 0` 仍走 `cropToMonitor` | 删掉这条分支 | `flameshot gui --screen 1` 失效 |

---

## 3. 改动前检查清单（逐条打勾）
- [ ] 我这次改动，有没有让宿主 HWND 在任何时刻变成"不可见"？→ 有就停手
- [ ] 我有没有新增 `put_IsVisible(...)` 调用？→ 有就停手（创建时那次除外）
- [ ] 我有没有在 `hideEvent` 里碰 controller？→ 有就停手
- [ ] 我有没有在自动路径（发送/切标签/托盘/重现）里 Navigate / Reload / 重建 WebView2Host？→ 有就停手
- [ ] 移动顶层窗口后，我调 `notifyHostMoved()` 了吗？
- [ ] 我是不是新增了第二套 Esc 处理（事件过滤器 / 另一个 QShortcut）？→ 只保留 `deleteToolWidgetOrClose()` 这一条路径
- [ ] 我动了 Esc 相关代码吗？→ 必须确认 `installEscapeHook()` / `removeEscapeHook()` 成对存在（截图显示时装、关闭/析构时卸），否则要么 Esc 无效，要么钩子泄漏影响全局按键
- [ ] 新增的异步 CDP 调用，有 ticket 校验和超时兜底吗？
- [ ] 我改的是 UI 结构吗？→ **是就别改**（用户明确否决过，2026-11-07 15:45）

## 4. 改完必须跑（一条命令）

```bash
cd flameshot/build-m2/src/Release
AISHOT_AI_SMOKE=1 ./flameshot.exe --ai-web
```

重放三轮：①首发 ②park/restore + 切标签 + 再发 ③**关闭窗口 → 重新打开 → 再发**。
日志：`%LOCALAPPDATA%\AIShot\AIShot\logs\webview.log`
renderer 侧页面图：`%LOCALAPPDATA%\AIShot\AIShot\logs\smoke_round{1,2,3}.png`

**必须看到的日志形态**（三轮各一次 `injectFile`）：

```
round 1 -> <id>   /  injectFile: input nodeId=NN   /  capturePageTo: saved N bytes
round 2 -> <id>   /  injectFile: input nodeId=NN   /  capturePageTo: saved N bytes
round 3 - close, re-open, resend
taskbar entry visible=false
AiConversationWindow close: parked offscreen
taskbar entry visible=true
restoreSurface [<id>]
round 3 -> <id>   /  injectFile: input nodeId=NN   /  capturePageTo: saved N bytes
```

**必须不出现的日志**：
- `reopenWebProvider`（除非手动点了 Refresh）
- `put_IsVisible` 相关失败
- `injectFile: CDP timed out` 连续刷屏 / `retry exhausted`

`smoke_round3.png` 里应当能看到**三张**测试图（青 / 紫 / 金）叠在输入框里——这证明 DOM 没被重置。

> ⚠️ 冒烟会往真实 DeepSeek 账号发测试图，只在诊断时跑。

---

## 5. 历史失败清单（别再试，已逐条实测否决）

| 尝试 | 结果 |
|---|---|
| 每次销毁重建 `WebView2Host` | ⚠️ 能消白屏，但**清空对话记录**，违反产品硬约束，禁止 |
| 关闭窗口 `put_IsVisible(FALSE)`，打开 `TRUE` | ❌ 白屏 |
| 关闭只 hide、不调 API | ❌ 白屏 |
| 按规范顺序恢复（bounds → visible → bringToFront → repaint） | ❌ 白屏 |
| `hideEvent` 设 `put_IsVisible(FALSE)` 同步真实 HWND | ❌ 切标签即白屏 |
| `Page.setWebLifecycleState("active")` / `resume()` | ❌ 不会把隐藏页面变前台 |
| 单独依赖 4 个反后台化浏览器参数 | ❌ 参数确实生效，仍白屏（现仅作 park 的辅助） |
| 单独 `forceRepaint()` bounds 抖动 | ❌ 无效（现在是 `restoreSurface()` 的一步，不是解法本身） |
| `--disable-gpu` / `--disable-gpu-compositing` | ❌ 无效，软件合成反而更难恢复，已移除 |
| `QTabBar + m_pageHost` 页面常驻叠加 | ❌ 没解决白屏，还擅自改了用户 UI，已撤销 |
| `m_skipInjection` / `reopenProviderPage` | ❌ 随重建方案一起删除 |

---

## 6. 已知遗留

- **最小化**：仍会隐藏宿主 HWND，理论上同样会毒死 renderer。目前只在恢复时 `restoreSurface()` 兜底，**未做拦截**。若用户反馈"最小化后截图白屏"，正确做法是让最小化也走"离屏 park + 保留任务栏"。
- **关闭状态下窗口仍占内存并持续渲染**：这是换取"页面永不冻结"的代价，属刻意取舍，不要"优化"掉。

---

## 7. 变更记录

| 日期 | 内容 | 验证 |
|---|---|---|
| 2026-11-07 16:34 | 场景 A（第二次截图）修复：IsVisible 永不翻转 + `Page.bringToFront` + CDP 看门狗 + `notifyHostMoved` + 注入延迟 120ms | 两轮冒烟通过 |
| 2026-11-08 12:58 | 场景 B（关闭窗口后再截图）修复：`closeEvent` 拒绝关闭 → 离屏 park + 撤销任务栏；新增 `restoreSurface()`；`restoreFromOffscreen` 返回 bool | 三轮冒烟通过 |
| 2026-11-08 14:13 | Esc 退栈契约：AI 窗口作为最外层，`deleteToolWidgetOrClose()` 首行拦截，一次一层 | `AISHOT_ESC_DIAG` 诊断通过 |
| 2026-11-08 14:26 | **Esc 简化**（用户要求）：删除 `m_escapeIntercepter` 与整个分层退栈，Esc 一次按键直接退出截图，与任何状态无关；`keyPressEvent` 增加兜底 | `AISHOT_ESC_DIAG` 确认单次按键 `captureAlive=false` |
| 2026-11-08 14:35 | **Esc 收不到按键的根治**：新增 `WH_KEYBOARD_LL` 全局钩子（截图显示期间安装，关闭即卸载），不再依赖 Qt 焦点；钩子拦截 `VK_ESCAPE` → 投递关闭；"确认退出"对话框例外放行 | 诊断日志 `observed VK_ESCAPE` + `captureAlive=false` |
| 2026-11-08 14:39 | **Esc 语义修正**（用户要求）：一次 Esc 同时关闭截图与 AI 对话窗口。新增 `CaptureWidget::captureCancelled()`（`close()` 之前发出）+ `m_captureCancelled` 分流，`destroyed()` 回调改为 `dismiss()` | 诊断日志 `aiOpen=0 captureAlive=false` |
| 2026-11-08 14:20 | **焦点修复**（Esc 完全失效的根因）：park 时主动让出前台 + 截图窗口 Win32 强制前台 | 前台观测日志确认 |
| 2026-11-08 16:45 | **Alt+A 只能截一次**（用户反馈）：根因是 `gui()` 遇到已有窗口就 `emit captureFailed()`（托盘路径无监听者 → 无反应）。修复：`gui()` 改为替换旧浮层；新增 `captureToken` 防止旧窗口的 `destroyed` 把 AI 窗口 restore 到新浮层上；热键注册改为幂等 + 截图后自查重注册 | 窗口消息重放三轮：`hotkey: activated` → `gui: request` → `replacing a leftover capture window` → `capture destroyed: superseded by a newer capture` → 再次 `Escape hook: installed` |
| 2026-11-08 17:00 | **回退「AI 搜后关闭浮层」**（用户明确反对，非需求）：只保留 Alt+A 可替换浮层这一条，"AI 搜"之后浮层必须留在原地，AI 窗口显示在它旁边 | 代码恢复 `REQ_AI_SEARCH` 仅 emit；Alt+A 替换逻辑不受影响 |
| 2026-11-08 17:10 | **替换时闪屏**（用户反馈"屏幕会闪，因为会恢复到原本的界面再跳出截图界面"）：改为复用旧浮层的截图建新浮层（不重新抓屏）、旧浮层等新浮层上屏后再关；顺带把 Escape 钩子改成"归属制"，避免旧浮层关闭时卸掉新浮层的钩子 | 日志 `capture: reusing the previous grab (1920x1080), no re-grab` → `capture: closing the replaced overlay`，中间无 `Escape hook: removed` |
| 2026-11-08 18:35 | **有时仍会闪**（用户反馈"连续按有时候闪有时候不会"）：实测 `show()`→首帧 4~7 ms，不到半帧，是否可见取决于有没有赶上一次合成。修复：这 6 ms 里让旧浮层保持最前（`markReplaced()` + `raise()`），首帧后再抢前台并关旧的；`activateWindow`/`SetForegroundWindow` 一并延后到 `firstFramePainted()`。实测 `repaint()` 无用，已删 | 日志 `capture: first frame painted N ms after creation (X ms after show)` |
