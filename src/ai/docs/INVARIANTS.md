# WebView2 不可破坏契约（INVARIANTS）

> **这份文件是硬约束清单，不是设计说明。**
> 任何涉及 `src/ai/webview2host.*`、`src/ai/aiconversationwindow.*`、
> `Flameshot::gui()`、`AiSession::sendImageToProvider()` 的改动，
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
| `injectFile()` | ① `activatePage()` ② 若距上次 restoreSurface < 400ms 则等剩余时间 ③ `beginImageInjection()`（内置站点先走 CDP 文件输入；自定义站点失败后依次 JS 文件输入 / 合成粘贴拖放 / 剪贴板图片 Ctrl+V / 上传按钮拦截文件选择框） | 去掉 `activatePage()`、去掉 400ms 等待；在回退链里 `hide()` / `Navigate` / `Reload` | 后台标签注入挂起 / 刚重开时注入丢失 / 白屏或清空对话 |
| `startCdpInputLookup()` | 每次尝试 `++m_injectTicket` + 1200ms 看门狗；回调校验 ticket；耗尽后进回退链 | 去掉看门狗、去掉 ticket 校验 | 失败时静默无日志；旧回调污染新状态 |
| `runImageStep()` / 回退链 | 每次 `injectFile` 递增 `m_injectRun`，所有异步步骤校验 run + 单次完成锁；任一步成功即停，不重复上传 | 去掉 run 校验/完成锁、或成功后继续尝试下一步 | 旧截图回调注入新页面 / 同一张图上传两次 |
| `sendSetFileInputFiles()` | 3s 超时或 CDP 错误 → 告警并进入下一步；**不重试同一次 setFileInputFiles** | 对同一次 `DOM.setFileInputFiles` 自动重试 | 豆包上传**两张**重复图 |
| `sendSetFileInputFiles()` | **不手动 dispatch change**（JS 文件输入回退才派发一次 change） | 在 CDP 路径加 `dispatchEvent(new Event('change'))` | 同上，重复上传 |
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
> `release: done`，进程在 1 秒内消失（`AISHOT_AI_WEB_DIAG=1 AISHOT_QUIT_AFTER=16 flameshot.exe --ai-web`
> 是最贴近真实场景的复现：页面已加载、WebView2 渲染进程在跑）。

### 2.3 Esc 契约（**一次按键 = 同时退出截图 + AI 对话窗口**；置顶时只退截图）
> 实现细节、代码片段、验收日志、失败方案清单见 **[ESC-HANDLING.md](ESC-HANDLING.md)**（存档）。

截图窗口里的 Escape **只有一个含义：退出，回到桌面**——截图窗口关掉，AI 对话窗口也关掉，
与当前处于什么状态无关（有无活动工具、面板是否可见、toolWidget / 取色器是否打开、
AI 窗口是否开过）。

**两个例外**（其余情况一律"两个一起关"）：

1. AI 窗口处于**置顶**状态（`isPinned()`）时，Esc 只关掉截图浮层，AI 窗口回到原来的位置继续留着；取消置顶后恢复"一起关"（2026-11-10 用户要求）。
2. 设置里的「截图时隐藏 AI 搜界面」（`General/hideAiOnCapture`，**默认不勾**）没勾时，窗口在截图期间根本没被移走；Esc 再把它关掉就成了"截个图把窗口弄没了"。所以 `!hideAiOnCapture()` 同样只退截图。

```
Escape → (WH_KEYBOARD_LL 钩子 / QShortcut / keyPressEvent 三者任一)
       → emit CaptureWidget::captureCancelled   （置 m_captureCancelled = true）
       → CaptureWidget::close() → destroyed()
       → m_captureCancelled ? Flameshot::dismissOrKeepAiWindow(parkGen)
                            : AiConversationWindow::restoreFromOffscreen(parkGen)

dismissOrKeepAiWindow:  isPinned() || !hideAiOnCapture()
                          ? restoreFromOffscreen(parkGen)   ← 只退截图
                          : dismiss()                       ← 否则：两个一起关
```

关键点：

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `CaptureWidget::showEvent()` | 显示时 `installEscapeHook()`（`WH_KEYBOARD_LL`），`closeEvent` / 析构 `removeEscapeHook()` | 删掉钩子、或改成只在 `keyPressEvent` 里处理 | **Esc 完全没反应**：截图窗口以外的窗口（park 在屏幕外的 AI 窗口 + 内嵌 WebView2 子 HWND）持有键盘焦点，Qt 收不到任何按键 |
| `escapeHookProc()` | 见到 `VK_ESCAPE` 且截图可见 → 投递 `deleteToolWidgetOrClose` 并 `return 1` 吞掉按键（早先还有个"退出确认弹窗自己吃 Esc"的例外，随 `showQuitPrompt` 一起删了） | 改成同步直接 `close()`（在钩子里做重活）、或忘记 `CallNextHookEx` | 前者在输入钩子里重入 Qt 事件循环；后者把系统所有按键链断掉 |
| `CaptureWidget::deleteToolWidgetOrClose()` | `emit captureCancelled()` 后 **直接** `close()`（没有任何确认弹窗，`showQuitPrompt` 已于 2026-11-15 删除） | 加回"活动工具 / 图层 / 面板 / toolWidget / 取色器"的分层退栈 | 第一次按下只是关了用户看不见的东西（面板默认可见），要按好几次 |
| `CaptureWidget::captureCancelled()` 信号 | 在 `close()` **之前**发出 | 改到 `close()` 之后 / 删掉 | `destroyed()` 回调先把 AI 窗口 restore 回来，AI 窗口反而弹到桌面上 |
| `Flameshot` 的 `destroyed()` 回调 | 看 `m_captureCancelled`：真 → `dismissOrKeepAiWindow(parkGen)`（置顶或开了多实例开关 → restore，否则 dismiss），假 → `restoreFromOffscreen(parkGen)` | 一律 restore / 一律 dismiss | 前者 Esc 之后窗口又弹回来；后者置顶时把用户特意留下的窗口也关掉 |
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
| `gui()` 截图前 | `hideAiOnCapture()` 为真时 `parkOffscreen()`，然后 `processEvents(ExcludeUserInputEvents)` | 改回 `hide()`、或加 `isVisible()` 之类的第二个条件 | 白屏 / park 根本没执行（2026-11-07 15:43 事故）。**唯一的条件分支就是这一项设置**，它对应"用户想截 AI 页面"，此时窗口留在桌面上是刻意的；`WS_VISIBLE` 依旧不动 |
| `gui()` | `CaptureWidget::destroyed` → 按 `m_captureCancelled` 分流：`dismiss()` 或 `restoreFromOffscreen(parkGen)` | 删掉（Esc 取消路径会永久停在屏幕外）、或一律 restore（Esc 后 AI 窗口又弹回来） | 窗口消失 / 关不掉 |
| `AiSession::sendImageToProvider()` | 先 `showForRequest()`，已加载则 `activateWebProvider` + `singleShot(120)` 后注入 | 改回 `singleShot(0)`、先注入后 show | 注入打进未 ready 的窗口，静默挂起 |
| `AiSession::sendToTarget()` | `m_sentProviders` 保证每张图每个目标只发一次 | 去掉去重 | DeepSeek 里堆重复图 |
| `AiSession::release()` | `aboutToQuit` → `releaseAi()` → 销毁窗口与临时文件 | 删掉（静态单例析构晚于 QApplication） | User Data Folder 锁残留，下次启动 `ENV CREATE FAILED` |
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
| `registerWebProvider()` | `addTab` 之后立刻 `removeCloseButton(index)`（`QTabBar::setTabButton(..., nullptr)`） | 只依赖 `setTabsClosable(true)`、或删掉这两处调用 | 豆包 / DeepSeek 上出现 ×，用户能把对话页关掉（产品禁止） |
| `createBrowserTab()` | 先 `addTab` + `setCurrentIndex`，**再** `rebuildWebView()` 建 host | 先建 host 再加标签（宿主在隐藏页里出生） | 新标签页首帧空白，需 `Page.bringToFront` 才可能恢复 |
| 浏览标签的 User Data Folder | 每标签一个独立目录 `webview/tabs/<pid>-<id>`，关闭时删除，`AiSession::init()` 启动时整目录清理 | 复用 provider 目录 / 多个 host 共用同一目录 | `ENV CREATE FAILED`（一个目录只允许一个 environment）或 Cookie 串号；不清理则无限占盘 |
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
| 标题栏拖动 | `TitleBar` 里 `windowHandle()->startSystemMove()`（**上边 4 px 除外**，那段归边框缩放，见下一行） | 自己 `move()` 跟随鼠标 | 没有系统贴边/多屏手感，拖动中 WebView2 合成错位 |
| 缩放手柄 | 无 `QSizeGrip`：四条边（含角）都可拖拽缩放。左右 = `kContentInset`(12)、下 = `kContentInsetBottom`(14)、上 = `kWindowMargin`(5) + `TitleBar` 让出的 `kTopResizeBand`(4)。统一走 `beginResize() / dragResizeTo() / endResize()` | 重新放回 `QSizeGrip` 占一整行 / 浮在 WebView2 上方；或只让 `AiConversationWindow` 自己判边（上边会被标题栏吃掉，永远拖不到） | 前者让下边距比左右高一倍（33 px vs 16 px，用户点名的 bug）；后者上边框完全没反应（2026-12-09 用户要求补上） |
| 最大化 | `toggleMaximize()` 手动 `setGeometry(screen->availableGeometry())` + 记住 `m_restoreGeometry` | `showMaximized()` / `setWindowState(Qt::WindowMaximized)` | 无边框且没有 `WS_THICKFRAME` 的窗口会被 Windows 最大化到**整块屏幕（压住任务栏）** |
| `showForRequest()` 的显示调用 | 先判 `isMinimized()`：是就 `showNormal()`，否则 `show()` | 一律 `show()` | 最小化过的窗口点 AI 搜**毫无反应**（`ShowWindow(SW_SHOW)` 不会清 `WS_MINIMIZE`，窗口留在任务栏里），2026-11-10 用户反馈的 bug |
| 任务栏按钮点击切换 | `enableTaskbarClickToggle()` 用 `SetWindowLongPtr(GWL_STYLE)` 补回 `WS_MINIMIZEBOX \| WS_SYSMENU`（构造函数末尾 + 每次 `showEvent` 幂等重设） | 依赖 Qt 的 `Qt::WindowMinimizeButtonHint`、或以为"窗口在任务栏里"就自动能切换 | `Qt::FramelessWindowHint` 会清掉 `WS_MINIMIZEBOX`，Explorer 只对带这个位的窗口把点击翻译成 `SC_MINIMIZE`——结果点任务栏按钮毫无反应（2026-11-10 用户反馈）。注意只能改 style 位，**不要**为它 `setWindowFlags` |
| `setCaptureActive()` | `gui()` 开截图时置 true，`CaptureWidget::destroyed`（token 匹配后）置 false | 用 `m_parked` 推断 / 忘记在结束处置 false | 截图浮层是 top-most，取消置顶后 AI 窗口会被它整个盖住（点 AI 搜像没反应）；反过来忘记回退，则"取消置顶"后窗口永远压在最前，按钮图标在撒谎 |

#### 窗口视觉样式：1 px 浅灰描边 + 16 px 圆角 + 5 px 弱阴影（2026-11-14 用户定为长期基线）

用户明确要求的效果，**不要**再"优化"成方角或加深阴影：

| 参数 | 值 | 说明 |
|---|---|---|
| `kWindowMargin` | 5 | 阴影带宽度，同时是根布局边距（`updateCardMargins()`；最大化时归 0） |
| `kCornerRadius` | 16 | 卡片圆角半径 |
| `kCardBorder` | `QColor(0xD9,0xD9,0xD9)` | 1 px 描边，顺 `cardRect.adjusted(0.5,…)` 对齐设备像素 |
| 阴影 | 单像素环平铺，`alpha = 6 + (kWindowMargin - i) * 4`，i=1..5 → 22…6 | 越靠卡片越深 |

实现要点：`paintEvent()` 里先 `fillRect`（`m_maximized || m_opaqueFrame` 时直接直角填充并 return），
再画 5 圈阴影，最后画描边圆角矩形；窗口需 `WA_TranslucentBackground`。

| 不能改成 | 破坏后症状 |
|---|---|
| `setMask()` 裁圆角 | 阴影被一起切掉；且 WebView2 原生子窗口不跟随 `SetWindowRgn`，四个角会露出页面矩形 |
| `QGraphicsDropShadowEffect` | 需要额外 FBO 离屏渲染，且对原生子窗口无效，阴影不会出现在页面周围 |
| `DwmSetWindowAttribute(DWMWA_WINDOW_CORNER_PREFERENCE)` | Windows 10 19045 不支持（该属性 Windows 11 才有） |
| 删掉 `m_maximized` 分支 | 最大化时留下 5 px 透明边 + 圆角，屏幕边缘出现缝隙、任务栏上方露底 |
| 内容内缩 / 热区宽度脱钩 | 内容内缩统一用 `kContentInset`（左右 12 px）+ `kContentInsetBottom`（下 14 px），2026-11-15 用户定稿：`contentRow` 的 `setContentsMargins` 与 `resizeEdgesAt()` 热区都读这两个常量。历史：10 px 时直角顶点压在圆角弧上（粘连）；21 px（`kWindowMargin + kCornerRadius`）用户嫌太宽 |

> **性能误判记录（别再重走）**：2026-11-14 用户报告"哪哪都卡"，怀疑是 `WA_TranslucentBackground`
> 让窗口变成 `WS_EX_LAYERED`、每次重绘都走 DWM 合成。为此整体回退成方角版并单独出包对比，
> 结果用户实测**两版都不卡**——当时的卡顿是用户在后台下载大体积游戏占用磁盘/网络所致，与分层窗口无关。
> 补齐的量化数据（圆角版）：页面翻转 180 fps、滚动帧间隔中位 5.6 ms / p95 11.0（方角版 5.6 / 11.2）、
> 键盘回显 17 ms、拖动滞后 1 px、空闲 CPU 0.00 s/5 s、DWM 0.30 s/5 s、无 GPU 回退。
> 也就是说：**分层窗口在这套用法下没有可观测代价**，不要拿"分层窗口一定卡"当理由再回退。

> 语义（用户 2026-11-09 决定）：**置顶 = 常驻最前**。点置顶时如果正有一个截图浮层，浮层立刻关闭、
> AI 窗口留在原地；之后的截图仍会把它 park 到屏幕外（不拍进截图），点 AI 搜再回到原位。
> **Esc 与置顶**（2026-11-10 用户要求，见 §2.3）：置顶状态下 Esc **只关截图**，AI 窗口回到原位继续留着；
> 非置顶状态下 Esc 仍然是"两个一起关"。
>
> 截图期间（`m_captureActive`）窗口**临时**加入 top-most 带，与 pin 状态无关；截图结束
> `setCaptureActive(false)` 后按 `m_pinned` 复原。这是为了不被 top-most 的全屏截图浮层盖住。

---

### 2.8 多显示器截图契约（2026-11-13 定稿：单屏 + 空闲跟随）

**没有任何"选哪块屏"的 UI**：托盘「选择屏幕」子菜单、启动器里的显示器下拉、
设置里的「捕获活动显示器」复选框全部删除。`General/captureActiveMonitor` 这个 ini 键**保留在
`recognizedGeneralOptions` 里**只为兼容旧配置（`checkUnrecognizedSettings` 会把未知键报成配置错误），
代码不再读它的值。

**一块浮层只铺一块屏，永远是原生像素。** 一块屏的浮层只有一个 DPR，所以"整桌面一张图"在
各屏缩放不一致时必然要重采样其中一块（2026-11-13 实现过又撤回）；"每屏一个浮层"（微信做法）
才能两边都原生且可跨屏，工作量太大，不做。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| `ScreenGrabber::grabEntireDesktop()`（Windows） | `windowsScreenshot()` 抓完 → `cropToMonitor(光标所在屏)`，`m_selectedMonitor = 光标屏`；日志 `Capturing the monitor under the cursor (<name>, DPR <n>)` | 返回整桌面图（不论 DPR 是否一致）；调 `selectMonitorAndCrop()` | 前者在混合缩放下必有一块屏被拉伸；后者重新冒出「Monitor 1/2 … 点击选择」预览窗 |
| `CaptureWidget::m_screenFollowTimer` | 100–120ms 轮询 `QGuiAppCurrentScreen().currentScreen()`；目标屏 ≠ `m_selectedScreen` 且**尚未开始框选**（`m_context.selection` 为空、无 `m_activeTool`）时 `emit restartCaptureOnScreen(target)` | 在 `mousePressEvent` 之后继续轮询；在 `mouseMoveEvent` 里换屏；**在浮层仍覆盖屏幕时重新抓屏** | 抓到的画面里含浮层自己的暗色遮罩，每抓一次叠一层 → 截图期间整屏发黑（2026-11-13 实测） |
| 换屏 = 重新唤起一次截图 | `Flameshot` 收到 `restartCaptureOnScreen` → `gui(m_activeCaptureRequest)`；替换路径里 `reuseScreen != 当前光标屏` → 丢弃旧快照、**立即 `close()` 旧浮层**（两屏不重叠，没有接缝要盖），新浮层在新屏重新抓图 | 把现有浮层 `move()+resize()` 到另一块屏后原地换图；复用旧屏快照 | 浮层移过去了但图是从"带遮罩的屏幕"抓的，越换越黑；复用旧快照则图与屏不符 |
| `m_selectedScreen` 的赋值 | Windows 分支构造末尾必须 `m_selectedScreen = selectedScreen`（`grabber.getSelectedScreen()` 给的就是光标屏） | 只在换屏时赋值 | 首次 tick 被判成"换屏"，白抓一次（那次抓的就是自己，画面变暗） |
| 跟随的停止点 | `mousePressEvent` 第一行 `stopCursorScreenFollow()`；`closeEvent` 兜底停止；`markReplaced()` 也停；`--screen N` 或**单屏**压根不创建定时器 | 只在 `mouseRelease` 停止 | 按下后拖到另一块屏，浮层当场重建、选区丢失 |
| Alt+A 复用快照的 `reuseScreen` | `isFullDesktopCapture() ? nullptr : screen()`；**若与当前光标屏不同则丢弃快照重抓**（`gui: cursor moved to another monitor, re-grabbing there`） | 一律复用旧屏快照 | 新浮层被拖回旧屏，用户以为没切换 |
| CLI `--screen N` | `preSelectedMonitor >= 0` 仍走 `cropToMonitor`，且不启用跟随 | 删掉这条分支 / 也跟随光标 | `flameshot gui --screen 1` 失效，或被鼠标抢走 |

> macOS / Linux 分支不受本契约影响（`m_screenFollowTimer` 只在 `Q_OS_WIN` 创建）。

### 2.9 AI 网页预热契约（2026-11-13）

**豆包和 DeepSeek 两个页面在软件启动后就加载好，第一次「AI 搜」只负责把窗口搬回屏幕。**
冷启动一次要付：WebView2 环境创建 + 渲染进程 + 首页（本机实测 1.5–6 s）。
代价是两块页面常驻：本机实测豆包 7 进程 / 私有内存 ~540 MB，DeepSeek 7 进程 / ~240 MB。
`General/preloadAiWeb`（默认 true，设置页「启动时预加载 AI 网页」）可以整块关掉。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| 触发点 | `Flameshot::initAi()` 末尾 `QTimer::singleShot(900, ...)`；另在 `gui()` 建好浮层后 150 ms 兜底一次（与框选并行） | 在构造里同步调用（启动卡住）；在 `gui()` 里同步调用（浮层要等 WebView2 才出现） | 启动变慢 / Alt+S 不出浮层 |
| 预热几个 | 遍历所有 web tab，**发送目标排第一**，其余随后，同一轮循环里全部 `navigate()`（不做错峰）；已存在 `webView` 的跳过 | 每次都重建；或把顺序写死成豆包优先 | 刷新掉对话 / 用户换了默认却预热错的页 |
| 默认是哪个先预热 | `defaultWebProviderId()`：读当前 tab 顺序的**最左** web provider（没有 override；选默认/新增默认会把该标签插/移到最左，拖动标签也会写回配置） | 用固定索引；或保留一个「默认 override 但标签不排第一」的分叉状态 | 默认 AI 不是第一个标签（用户新建的默认 AI 跑到最右） |
| 非当前标签 | 页面 widget 被 QTabWidget 隐藏、controller 保持 visible（`WebView2Host::hideEvent` 明确不翻转 IsVisible），等价于"用户切走的后台标签" | 为了"预热"给隐藏标签 `put_IsVisible(FALSE)` | 渲染进程被杀 → 切过去永久白屏 |
| 预热时窗口状态 | `parkOffscreen()` → `show()`（`WA_ShowWithoutActivating` 只在这一次 show 期间置位）→ `setTaskbarEntryVisible(false)` | 只 `new WebView2Host` 不 show；或 `hide()` 后再 show | 宿主 HWND 从未可见 → 白屏 / 渲染进程不启动 |
| 预热后的语义 | `m_dismissed = true`：等同于"用户还没打开过这个窗口" | 不设（保持 false） | 任何一次普通截图结束，`restoreFromOffscreen()` 都会把 AI 窗口弹到屏幕上 |
| `WebTab::loaded` | 只在 `navigationCompleted` 回调里置 true | 在 `navigate()` 之后立刻置 true（`openWebProvider()` 的老写法保留原样，仅预热路径不抢跑） | 预热还没加载完就发送 → 走 reuse 分支 → CDP `querySelector` 打到空文档，注入失败 |
| 幂等性 | `tab->webView != nullptr` 或窗口在前台（`isVisible() && !m_parked`）→ 直接 return，**绝不 navigate** | 每次截图都重新 `rebuildWebView` / `navigate` | 把用户的对话页刷掉（对话是产品核心） |
| 关闭预热 | `General/preloadAiWeb=false` → `preloadWebProviders()` 首行 return，日志 `preload: disabled by config` | 只在调用点判断（漏一处就会偷偷预热） | 用户关了还在后台吃内存 |
| 不活跃页降内存 | `applyMemoryTargets()`：可见且是当前标签 → `NORMAL`，其余（含窗口被 dismiss 后的全部）→ `LOW`（`ICoreWebView2_19::put_MemoryUsageTargetLevel`）。调用点：`showForRequest` / `dismiss` / `switchToProvider` / `onTabChanged` / `navigationCompleted` | 用 `TrySuspend` 省内存——文档要求 `IsVisible=false`，否则 `ERROR_INVALID_STATE`，而 IsVisible 翻转在本项目必白屏；或对可见页设 LOW | 白屏 / 当前页卡顿 |
| 降内存的 kill switch | `General/trimInactiveWebMemory=false` → `applyMemoryTargets()` 首行 return，页面完全回到"没有这个功能"的行为 | 只删代码不留开关 | 出问题只能重编译才能回退 |

**错峰预热试过，已按用户要求撤回（2026-11-14）。** 串行 + 3 s 间隔能保证发送目标先就绪，但实测峰值不降反升：

| 配置 | 启动后每秒 CPU（16 逻辑核 i5-13490F，% = 一个核） |
|---|---|
| 同时预热（当前） | 116 / 122 / 256 / 97 / 114，第 6 秒起空闲 |
| 错峰 3 s（已撤回） | 79 / 242 / 303 / 125 / 82 / 13 / 37 / 16，第 9 秒起空闲 |

原因是峰值本来就是「豆包首页自己解析」的重量：`doubao/renderer` 214% + `browser` 45% + `utility` 25%，
DeepSeek 只贡献 14%~60%。16 核机器上两个页面不抢核，排队只是把同样的活儿摊长。
真要在少核机器上省，只能减少预热页数（只预热发送目标），不是排顺序。

验证（`AISHOT_AI_SMOKE=1 --ai-web`，把预热延时临时改 150 ms 让它先于 `openWebMode()`）：

```
23:45:15 preload: doubao starts loading offscreen
23:45:15 taskbar entry visible=false
23:45:15 tab loading: www.doubao.com
23:45:16 openWebProvider: doubao, webView=exists, loaded=false   ← 只 show，不重新导航
23:45:18 navigationCompleted: www.doubao.com
23:45:24 AIShot inject: reuse doubao        → injectFile: input nodeId=42
```

两个 provider 一起预热（正式 900 ms 延时）：

```
23:56:11 preload: doubao starts loading offscreen
23:56:11 preload: deepseek starts loading offscreen
23:56:13 navigationCompleted: chat.deepseek.com
23:56:16 navigationCompleted: www.doubao.com
```

`smoke_round1/2/3.png` 都是真实渲染的豆包首页（输入框里有测试图缩略图），不是白屏；
`preloadAiWeb=false` 的启动日志是 `preload: disabled by config`，全程没有任何 `msedgewebview2.exe`。

降内存开关实测（同一台机、页面加载后静置 ~2.5 min，两套进程树合计）：

| 状态 | 豆包 working set / private | DeepSeek working set / private |
|---|---|---|
| `trimInactiveWebMemory=false` | 722 MB / 527 MB | 426 MB / 230 MB |
| `trimInactiveWebMemory=true` | 253 MB / 526 MB | 127 MB / 226 MB |

working set 掉 3 倍，**private commit 几乎不变**（527→526、230→226）：LOW 主要是让 Chromium 把已映射、
可丢弃的页交还给系统（工作集 / standby），不是把私有内存搬到页面文件重算一遍。任务管理器里看到的
"内存"就是 working set，所以用户可见的数字会明显下降；但"提交大小"不会。

白屏回归（LOW→NORMAL→显示→注入，`AISHOT_AI_SMOKE=1 --ai-web`，预热延时临时 150 ms）：

```
memory level LOW [doubao] → memory level NORMAL [doubao] → restoreSurface [doubao]
→ AIShot inject: reuse doubao → injectFile: input nodeId=94   (round 2)
round 3: close（双双 LOW）→ re-open（NORMAL）→ restoreSurface ×2 → injectFile nodeId=142
```

`smoke_round1/2/3.png` 都是完整渲染的豆包页（输入框里有三张测试图缩略图），无白屏。

---

### 2.10 图绳契约（2026-11-14，照搬 PicRope 的交互参数）

模块：`src/rope/`（`ropestore` 数据层 / `ropewindow` 绳条 / `ropeflight` 飞行动画 / `ropedragghost` 拖动预览）。放大视图**复用 `PinWidget`**（置顶窗口），不另做窗口、不另画按钮。
默认**开启**（`General/ropeEnabled=true`，2026-11-15 起），设置页「图绳 (Rope)」里可关。

**四条必须守住的点**

1. **绳条窗口永不 hide**：和 AI 窗口同一个道理，收起靠把窗口移到屏幕上方（`geometry 0,-220 1920x220`），HWND 保持 `WS_VISIBLE`。整条 220px 高度里只有卡片本身接收鼠标，其余靠 `WS_EX_TRANSPARENT`（`applyClickThrough`）穿透，30ms 轮询按光标是否落在卡片上切换。
2. **拦截设置键不能带组前缀**：`ConfigHandler` 的 `assertKeyRecognized()` 按裸键匹配，写成 `"General/ropeEnabled"` 会把整份配置判成错误（当天就是这么踩的）。同理 `ropeSavePath` 用 `String` 而不是 `ExistingDir`——后者的 `fallback()` 返回「图片」根目录，会让图片落到 `Pictures\` 而不是 `Pictures\AIShot\`。
3. **编辑视图必须用整屏画布**：`CaptureWidget` 的工具栏按「屏幕区域」定位，传一张和图片等大的截图会让工具栏落到窗口外（按钮画不出来、点不到）。做法是把图片居中画进一张屏幕大小的深色画布，选区 = 图片本身。另外编辑后写回的是选区，所以**不能缩放**，只在超出屏幕时才缩小。
4. **编辑视图必须抢前台**：`gui()` 里那套 `firstFramePainted` + `SetForegroundWindow` + `SetFocus` 不能省，否则 `paintEvent` 判定「失焦」把工具栏整个隐藏。

**交互参数**（来自 PicRope `ShelfWindow.cs` / `ShotFlight.cs`，已实机验证）

| 项 | 值 |
|---|---|
| 绳条高度 / 绳线 y | 220 px / 18 px |
| 下垂 | `18 + min(7, 张数) * 1.2` |
| 卡片间距 / 缩略图上限 | 172 px / 142×98，外加 8 px 白边 |
| 顶部停留展开 / 离开收起 | 320 ms / 1200 ms |
| 卡片倾斜 | 每张随机 ±3.5° |
| 飞行动画 | 0.32 s smootherstep，向上 30 px 抛物线，旋转到卡片倾斜角，白边和阴影 30% 后淡入。系统关闭动画时直接落位 |
| 最大保留 | 50 张（超出只出清单，不删文件） |

**上绳手势（2026-11-15 00:45 用户最终确认的三条路径）**

三件事彼此独立，不要合并：

1. **✓ 接受 = 只复制**，和绳子无关。`handleToolSignal(REQ_CLOSE_GUI)` 里没有任何绳子代码。
2. **「上绳」按钮**　`REQ_HANG_ON_ROPE` 先检查图绳开关。关闭时保留浮层并提示开启。开启时由 `CaptureWidget::hangSelectionOnRope()` 固定当前图像和选区全局矩形，等待后台写入期间防止重复提交。保存失败保留选区供重试。成功后依次执行 `emit captureCancelled()`、`close()` 和 `landNewShot(id, 选区全局矩形, image)`，避免浮层盖住飞行窗口首帧。
3. **贴图（Pin）= 只置顶**。`FlameshotDaemon::attachPin()` 只建 `PinWidget`，不入绳（2026-11-14 的「贴图即上绳」已作废）。
4. **把置顶窗口拖到屏幕顶部**　`PinWidget` 自己处理拖动，使用 `startSystemMove()` 会被原生移动循环占用窗口几何。进顶部带后用 `setWindowOpacity(0.0)` 保留鼠标抓取，`RopeDragGhost` 显示缩小卡片。松手后 `holdForSave()` 保留最后一帧。成功时 `landNewShot(id, ghostRect, image, pin)` 使用内存中的图像，失败时恢复贴图透明度。`finishSave()` 只收起本次拖动的预览并释放图像。

**保存和缩略图**　`RopeStore::addImageAsync` 将 PNG 编码和写入放在单独的串行工作线程。主线程用 `QSaveFile` 提交清单后才公布卡片，失败时移除本次新增的 PNG。退出时等待已提交的写入并处理待入库结果，跳过界面回调。窗口通过 `QPointer` 检查存活状态。每个图片 ID 只缓存一个尺寸的缩略图，默认边界为 142 × 98。换图更新缓存，移除或淘汰清掉对应项，重载清空缓存。

**拖动时的数值与顺序（2026-11-15 01:30 按用户第三轮反馈定稿，别改错）**

- **纯跟手，不吸附**：卡片位置 = 光标 - 抓取偏移×scale，纵向只夹到 `kMinTop = 0`（不许出屏），**不要**再把位置插值到屏幕顶边——用户明确说"顶部吸附"不要。
- **只在贴顶时缩**：`kShrinkRange = 70`，卡片顶边进入屏幕顶端 70px 内才开始缩，之前保持原尺寸（220px 时用户说"还没怎么往上拖就变小了"）。
- **只有缩到最小才能挂**：`RopeDragGhost::canDrop()` 为 `depth >= 1.0`，`PinWidget::finishDrag()` 用它判断。中途松手一律不挂、窗口恢复原状（之前只要在带内松手就挂，用户不接受）。提示胶囊也只在这个状态画，等于"现在松手就行"。
- **抓取偏移必须在 press 时记**：`m_dragGrab = cursor - frameGeometry().topLeft()`，再传给 `RopeDragGhost::begin()`。拖动中途（ghost 激活时）才测量会差出光标已经移动的距离，缩小比例永远到不了最小值。
- **挂上时不能恢复窗口不透明**：`finishDrag()` 的挂上分支**不要**调 `setWindowOpacity(m_opacity)`，否则原尺寸会闪一帧再缩小。`RopeFlight::start()` 先 `repaint()` 画出与缩小卡片一致的首帧，再 `hide()` 被替换的窗口，最后由 `PinWidget` 收 ghost，接缝不可见。
- **飞行窗口只盖住飞行路径**：`m_bounds = from.united(to).adjusted(-56,-56,56,56)`，`paintEvent` 用窗口坐标。之前是全屏 1920×1080 的透明窗每帧整屏重绘，DWM 每次重排整个桌面，用户反馈动画卡顿。改成 678×268 这类小窗后绘制量降了约八成。`paintEvent` 必须先用 `CompositionMode_Source` 填透明再画（`WA_NoSystemBackground` 不擦背景）。
- `RopeFlight` 的上抛 30px 按 `target.top()` 夹住，卡片从 y=0 起飞时不会飞出屏幕。

**其余动作**：单击卡片 → 用 `PinWidget` 打开原图（`fromRope = true`，拖到顶部不再二次入绳）；双击 → 复制到剪贴板；从卡片拖出 → 同时给 `uri-list` 和 `image/png`。

**右键删除（2026-11-15 11:45）**

右键卡片 → 卡片正下方 10px 弹出红色「删除」胶囊（62×26，圆角 13）。按钮**轴对齐、画在所有卡片之后**：卡片本身带倾斜和摇摆，跟着转的按钮既难点也容易被旁边的卡片压住。位置由 `deleteButtonRect()` 从 `cardRect()` 实时算，横向夹在窗口内、纵向夹到 `height()-30`，保证不掉出 220px 条带（`cardRect().intersects(rect())` 为假时干脆不画）。左键点中 → `emit shotDeleteRequested(id, true)` → `RopeStore::remove()`；左键点别处、右键别的卡片、绳子收起（`tick()` 的 `!m_revealed` 分支）都会收起按钮。

`RopeStore::remove(id, true)` 走 `QFile::moveToTrash()`，失败才 `QFile::remove()`：卡片是一次点击就消失的东西，文件必须还能从回收站捞回来。

**⚠️ 在 `paintEvent` 里画叠加层，必须显式 `painter.setOpacity(1.0)`**

`drawCard()` 里有 `setOpacity(card.opacity)`，虽然配了 `restore()`，但实测在 `drawDeleteButton()` 里不加这一行时，**同样一份绘制代码完全不显示**：日志证明 `drawRoundedRect()` 执行了、rect 也非空（`240,163 62x26`），屏幕上就是没有。加回 `setOpacity(1.0)` 立刻可见（唯一变量，两版都实机截图比对过）。

比这更坑的是**卡片看起来一切正常**——`WA_NoSystemBackground` 不清背景，屏幕上留着上一帧的像素，于是"卡片在、按钮不在"，很容易误判成坐标算错。以后再往 `paintEvent` 里加任何新元素，先写 `setOpacity(1.0)`。

**验证手法（不要再靠人眼盯屏幕）**

- `PostMessage(WM_RBUTTONDOWN)` **不能替代真实鼠标**：窗口此时若还是 `WS_EX_TRANSPARENT`，消息会被桌面接走（表现为弹出桌面右键菜单）。用 `user32.mouse_event(MOUSEEVENTF_RIGHTDOWN)` 注入真实输入，并且先 `SetCursorPos()` 到卡片中心，让 30ms 轮询先解除穿透。
- 点击坐标按 `cardRect()` 实际中心计算。绳尾给「＋」预留了 64 个逻辑像素，宽屏居中时第一张卡片会相应左移。窄屏还要扣除当前滚动偏移。
- 截图用 GDI `BitBlt` + `GetDIBits` 存 32bpp BMP。**BMP 是 BGRA**，某些查看器会按 RGBA 解码，红色按钮会显示成青色——判断颜色请直接看原始字节（`B=77 G=72 R=229` 才是 `QColor(0xE5,0x48,0x4D)`）。

**新按钮登记清单（加一个工具类型必须全改，漏一个就有一个界面看不到）**：`capturetool.h` 枚举 + `toolfactory.cpp` + `tools/CMakeLists.txt` + `confighandler.cpp` 的 `SHORTCUT`（否则配置被判为错误）+ `CaptureToolButton::iterableButtonTypes`（设置页「按钮选择」）+ `buttonTypeOrder`。图标用 `move_up.svg`（黑白都在 qrc 里）。

**不要做的事**：不要给放大视图另画功能按钮（复用置顶窗口即可）；`RopeDragGhost` 的卡片不能用 `setMask`（阴影会被切掉），也不要让它的顶边越过屏幕顶部（飞行起点会跑到桌面外）。

**已知限制**：飞行窗口是 `WA_TranslucentBackground` 的分层窗口，靠 BitBlt 抓屏可以正常拍到（已验证）；不要给它加 `setMask`（会连阴影一起切掉）。拖拽过程中图片保持原尺寸，缩小发生在松手后的飞行里。

**图绳备忘录（2026-12-27）**

- `RopeStore` 在配置目录分别读取 `rope.json`（截图）和 `rope-notes.json`（版本 1 的纯文本记录）。旧版会丢弃没有图片路径的条目，因此两份清单独立保存。缺图检查、缩略图缓存和 50 张上限仅用于截图。图绳是否为空要同时检查两份清单。
- `RopeWindow` 按创建时间合并显示。文字卡片沿用夹子、倾角、滚动与悬挂动画。行末「＋」和撤销按钮也需要解除鼠标穿透。不要让绳条抢键盘焦点，输入由可聚焦的 `RopeNoteEditor` 处理。
- 文字单击等待系统双击间隔再打开编辑器，双击只请求复制全文。图片保留原有触发时间和拖出行为。标题和正文分别截取并缓存预览，完整文本保留在数据层。
- 输入停顿 500 毫秒或点击「完成」后通过 `QSaveFile` 写入，提交成功才更新图绳。取消或 Esc 撤回自本次打开以来的修改，包括已经自动保存的内容。写入失败时编辑器保留草稿并提示重试。空白新卡不保留。
- 删除文字只更新文字清单，8 秒内可按最近删除的顺序逐条撤销。恢复时使用原 ID、时间和倾角。图片删除仍走原有回收站路径。
- 回归时用隔离配置验证旧清单、丢失图片、第 51 张截图、写入被拒、连续撤销和重启恢复。记录测试数据和数量即可，不要把用户正文写进日志。

### 2.11 逐显示器 DPI 契约（2026-12-09）

**进程级：`main()` 第一行调 `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`（运行时 `GetProcAddress`，
失败即忽略）。** Qt 6 自己也会设，但两个窗口的跨屏重绘全靠它，不能依赖 Qt 默认值。

| 位置 | 现状 | 不能改成 | 破坏后症状 |
|---|---|---|---|
| 归属屏判定 | **原生窗口自己的屏**：`windowHandle()->screen()`，取不到才退回 `screenAt(中心)`；AI 窗口同理 | 用窗口中心 / 光标位置 / 窗口矩形是否相交（2026-12-11 之前用的中心，已废） | 中心点随窗口尺寸变化，尺寸又被归属屏的 DPR 决定，两者互相喂养：跨屏拖动时尺寸来回跳、骑在交界上直接卡死 |
| `PinWidget` 渲染 | 保留**原图** `m_source`（DPR 归 1）；`renderContent()` 按 `m_contentSize × 当前屏 DPR` 重采样并 `setDevicePixelRatio()`，逻辑尺寸不变 | 把已经缩过的 pixmap 再缩放（`m_pixmap` 只用于保存/复制/入绳） | 跨屏后图变糊、越缩越糊 |
| `PinWidget` 尺寸 | 布局全部由 `uiUnit()` 派生（内容短边的 4.4%，夹在 18–30 逻辑像素），图标按 2× 渲染 + DPR 2 | 固定像素的边距/按钮（22px 时代） | 大图钉的按钮过小、小图钉被按钮盖满 |
| `PinWidget` 尺寸权威（2026-12-11） | `m_intendedContent` 是唯一权威。`resizeEvent` 用 **`event->size()`**（不是 `geometry()`，Qt 送 resize 事件时 `geometry()` 可能还是旧值）与 `intendedWindowSize()` 比较，任何平台 resize（**包括拖动过程中的**）立刻 `applyIntendedSize(event->size())` 断言回来 | 手势中拒绝修正（旧行为）；用 `size()`/`width()` 判断 | 平台把 WM_DPICHANGED 的建议矩形（物理像素）当成逻辑尺寸：200%→100% 时窗口一下子变成两倍逻辑大小、图在中间缩成一小块，松手后再也不会回来（只能靠下一次拖动"恢复"） |
| `PinWidget` 松手采纳显示器 | `finishDrag()` **两条路径**都 `trackScreen()`：挂绳分支和"纯移动"分支（`!ghost->isActive()`）都要 | 纯移动分支 early-return（旧行为） | 拖动中 `applyScreenMetrics()` 按设计让位，松手又不补，`m_dpr` 永远停在上一个屏：图按旧密度栅格化、尺寸停留在平台给的错值 |
| `PinWidget` 渲染密度 | `m_dpr` 必须等于当前屏 `devicePixelRatio()`；label 持有的 pixmap `devicePixelRatio()` 必须等于 `m_dpr`（自检直接断言 `pmDpr == dpr`） | 用 `m_pixmap` 自己的 DPR / 只改窗口不改图 | 跨屏后图变成 2× 或 ½ 尺寸（QLabel 按 pixmap 的 `deviceIndependentSize()` 画，比例一错就是"只看得到左上角"或"图缩小了"） |
| `PinWidget` 最大化还原 | 还原分支里 `updateLayoutMetrics()` 必须在 `setGeometry(m_restoreGeometry)` **之前**（内边距由内容盒派生，最大化时是另一套值） | 先 `setGeometry` 再算布局（旧顺序） | 每往返一次宽高各长 4 逻辑像素，反复最大化/还原尺寸越来越大 |
| `PinWidget` 修正预算 | `m_sizeCorrections` 按 **250ms 突发窗口**计数（超过 8 次放弃），平静后自动清零 | 全生命周期计数器 | 几次跨屏之后引脚"放弃防守"，某一趟的错尺寸就留下来了 |
| `PinWidget` 绘制缓冲（2026-12-11） | 纯 DPR 变化后必须让**逻辑尺寸**变一次再回来（`+QSize(1,1)` → 原尺寸，同一次调用栈内，`m_fixingSize` 包住），逼 Qt 重建绘制缓冲 | 认为"比例变了 Qt 自己会重建" | Qt 只在逻辑尺寸变化时 resize backing store：2 倍屏上缓冲还是 918×618 像素却标着 2.0，图只画进窗口左上角一象限（实测 ghost 拖拽路径 12/25 失败，加了这一步 0 失败） |
| `PinWidget` DPI 询问 | `nativeEvent` 里截 `WM_GETDPISCALEDSIZE`（按目标 DPI 回答用户逻辑尺寸的物理像素）与 `WM_DPICHANGED`（保留 Windows 给的位置，只改尺寸） | 让 Windows 用"保留旧物理尺寸"的建议矩形，事后再 setGeometry 改回来 | 后者会在 DPI 变更处理中途重入改尺寸，Qt 把新尺寸配旧密度应用，缓冲尺寸与窗口尺寸脱节 |
| `PinWidget` 尺寸修正时机 | `resizeEvent` 里**只排队**（`m_sizeFixQueued` + `Qt::QueuedConnection`）调 `applyIntendedSize()` | 在 resizeEvent 里直接 `setGeometry()` | 同上：重入改尺寸，缓冲不重建 |
| `PinWidget` 落屏顺序 | ghost 分支：`ghost->end()` → `move(目标)` → **`trackScreen()`** → `setWindowOpacity(m_opacity)` | 先恢复不透明度再 trackScreen | 旧缓冲乘新密度会被合成一帧，松手瞬间闪一下缩小的图 |
| `PinWidget` 诊断通道 | `AISHOT_PIN_TRACE=1` → `%TEMP%\aishot-pin-trace.txt`（每次 resize/move/DPR/render/paint 一行：hwnd、屏 DPR、Qt DPR、`GetDpiForWindow`、geom/contents、box/intended/picture/inset、label 几何与 pixmap DPR/sizeHint、`m_dpr`、最后一个尺寸写入者）；`AIShot.exe --pin-dpi-test` 驱动真实 20 次往返 + 滚轮 + 拖边 + 骑边界，并用 GDI 抓屏比对四个红色角标的位置/覆盖率 | 只在肉眼确认"看起来正常"；用 `grab()` 代替抓屏（`grab()` 不过合成器、也不含阴影层） | 之前正因为只比窗口几何，所以 `24/24 通过` 而用户看到的是错的图 |
| `PinWidget` 初始位置 | 传入的 `geometry` 是**设备像素**（截图选区同时是裁图矩形），按光标所在屏的原点换算成逻辑坐标：`(x-origin)/dpr+origin` | 直接当逻辑坐标用（2026-12-09 一度改错，150% 屏上整体偏移） | 钉出来的窗口不在选区上 |
| `PinWidget` 四边缩放 | 内边距带（`qBound(4, m_inset, 8)` px）命中边或角即 `beginResize()`：**只动被拖的那条边**（拖右/左只改宽，拖上/下只改高），对面那条边不动 | 比例锁定式缩放（拖一边另一条跟着变，2026-12-09 第一版，用户否掉）；自由拉伸图片；`startSystemResize()` | 比例锁定很怪（只想要宽变化，高却变了）；拉伸把截图拉变形；原生循环独占几何，中途无法重排图片 |
| `PinWidget` 内缩留白 | `renderContent()` 用 `KeepAspectRatio` 把图装进内容盒，图与盒等比不一致时留白（`paintEvent` 填白 + 黑细线画在**图片**矩形上，不是盒子矩形） | 让图填满盒子（`IgnoreAspectRatio`）；留白不画（窗口是半透明的，会透出桌面） | 前者把截图拉变形；后者留白处是"洞"，看见壁纸 |
| `PinWidget` 缩放中的绘制 | `renderContent(true)` 走 `FastTransformation`，松手后按 `antialiasingPinZoom` 重画一次 | 拖动中每帧 `SmoothTransformation` | 4K 图每次鼠标移动重采样几十毫秒，边框明显跟不上光标 |
| `PinWidget` 缩放后的滚轮基准 | `finishResize()` 用「当前图片宽度 / 原图宽度」回写 `m_scaleFactor` | 保持旧系数 | 手动拉过之后滚一下滚轮，窗口立刻跳回拉大前的大小 |
| `PinWidget` 鼠标事件 | `m_label` 设 `WA_TransparentForMouseEvents` + 窗口 `setMouseTracking(true)` | 让 QLabel 自己收事件 | 光标从边框移进图片后形状卡在缩放箭头，图片区域也判不到边 |
| `PinWidget` 滚轮缩放基准 | `applyZoom()` 以**当前内容盒** `m_contentSize × 增量` 计算目标尺寸，`setGeometry()` 保持左上角（**不要 `adjustSize()`**：它按 pixmap sizeHint 收敛，等于强制回图片比例）；`m_currentStepScaleFactor` 用完即复位 1.0，每次滚轮是一步相对增量 | 用 `base(原图) × m_scaleFactor` 算目标 + `adjustSize()`（旧实现） | 用户手拉成宽盒（带白边）后滚一下滚轮，窗口立刻被拽回图片原比例，白边消失；滚动累积值还会被重复应用 |
| `PinWidget` 滚轮优先级 | `event()` 的 Wheel 分支：`m_maximized \|\| m_dragging \|\| m_resizing` 时直接吞掉；`applyZoom()` 里也再挡一次 | 拖动中还响应滚轮 | 拖动中一次滚动就把窗口 `adjustSize` 成图片大小，刚拉出来的白边当场消失（2026-12-09 用户反馈） |
| `PinWidget` 拖动时的窗口位置 | 走 `RopeDragGhost` 期间**不 `move()` 本体**，只把目标位置存进 `m_dragTargetTopLeft`，松手（未挂绳）时移动一次；夹取前先判 `minX <= maxX`（放大到超过屏幕时 `std::clamp` 是 UB） | 每次鼠标移动都 `move()` 那个透明度为 0 的半透明顶层窗口 | 指针频率地重定位一个半透明顶层窗口，屏幕上其它地方会时不时闪一下 |
| `RopeDragGhost` 窗口尺寸 | `footprintFor(card)`：窗口贴着卡片走（卡片 + 阴影边距 + 底部提示高度），每帧 `setGeometry` 并整窗重绘 | 窗口铺满整块屏（`setGeometry(screen->geometry())`）再按 dirty 区局部重绘 | 屏幕大小的半透明分层窗按指针频率更新，合成器每帧重合成整屏，桌面其它区域闪（滚轮放大后卡片变大更明显） |
| `RopeDragGhost` 卡片绘制 | 预缩一份 `m_thumb`（`fitted × DPR`，`setDevicePixelRatio`）；尺寸或 DPR 变了才重采样，平时 `drawPixmap`；图用 `KeepAspectRatio` 内缩居中 | 每帧从 `m_image`（原图/4K）`drawImage` 缩放；或把图拉满 `inner`（`drawImage(inner, m_image)`） | 前者每次鼠标移动都对 4K 图重采样，拖动卡顿、底板跟着抖；后者一开始拖动图就被拉伸填满卡片，白边消失、比例变形 |
| `PinWidget` 拖动/缩放期间的阴影 | `setShadowEnabled(false)`（真正产生位移后）→ 结束恢复。`QGraphicsDropShadowEffect` 每次重绘都要把整个窗口渲到离屏纹理再模糊 | 拖动/缩放中保持阴影 | 大图钉拖动时每帧做一次全窗离屏渲染 + 模糊，掉帧、别处闪烁 |
| `RopeDragGhost` 卡片绘制 | `drawImage` 用 `KeepAspectRatio` 内缩居中（`m_image.size().scaled(inner)`)，见上面两条（缓存 + 足迹） | 直接把图拉满 `inner`（`drawImage(inner, m_image)`） | 一开始拖动，钉着的图就被拉伸填满卡片，白边消失、比例变形 |
| `WebView2Host::applyDpiChange()` | `ICoreWebView2Controller3`：`put_ShouldDetectMonitorScaleChanges(FALSE)` + `put_RasterizationScale(dpr)`，再 `resizeController()` + `NotifyParentWindowPositionChanged()` + `forceRepaint()` | 只 `resizeController()`（纯 DPI 变化不会触发 Qt resize，边界根本不会重算） | 网页按旧屏密度栅格化：跨屏后模糊或排版被挤成一条 |
| 触发点 | `AiConversationWindow::event()` 的 `Move` / `ScreenChangeInternal` / `DevicePixelRatioChange` + `showEvent`；`PinWidget` 另连当前屏的 `logicalDotsPerInchChanged` | 只在构造时读一次 DPR | 拖到另一块屏不重绘 |
| AI 窗口定位锚点 | `m_besideAnchor` 是**一次性**的：`placeBeside()` 用掉即清空，且只由 `AiSession::submitScreenshot()`（新截图）设置 | 在 `sendImageToProvider()` 里每发一次就设一次 | 用户点 DeepSeek 标签（重发同一张图）窗口自己跳回旧选区旁边 |

### 2.12 滚动长截图契约（2026-12-11）

功能说明、用法与限制见 `src/scroll/README.md`。这里只记**不能改错的地方**，
以及每一条都是怎么被测出来的。

| 约束 | 正确做法 | 曾经/容易犯的错 | 后果 |
|---|---|---|---|
| 选区尺度 | `scroll::resolveRegion()` 一次定死 `region.physical`（该屏物理原点 + 逻辑偏移 × 该屏 DPR），整场只用它 | 每帧各自换算、或用逻辑尺寸直接喂 BitBlt | 混 DPI 下抓到的像素尺度不一致，拼接要缩放，文字必糊 |
| 选区范围 | 必须完整落在一块屏内，跨屏**拒绝并说明** | 允许跨屏、按"两屏各算各的" | 一张图两套像素密度，无法无损拼 |
| 追加范围 | `[H - bar - dy, H - bar)`，正好 `dy` 行 | 把 `bar` 从**长度**里扣（`H - dy` 到 `H - bar`） | 每个接缝少追加一个栏高；实测每步丢 84 行，成图上每隔一段就断一次 |
| 固定栏采纳时机 | 第一步**先**采纳 `FixedBands`，**再**追加 | 先追加再采纳 | 第一段把栏一起拼进去，长图中间多一条栏（实测 1220..1311 处重复） |
| 固定栏来源 | 随匹配结果一起返回（`MatchResult::fixedBands`，由胜出 offset 的**边缘不一致段**算出） | 事后再拿"当前帧 vs 当前帧"去比 | 自己和自己比，每一行都"没动"，永远检测不出栏；更早的版本还会把大片同色区域误判成栏，一次吞掉 238 行内容 |
| 固定栏判定门槛 | 必须成段 + 被一行"动过的"行分界 + ≤ 帧高 1/8 + 下栏 ≤ 一步的一半 | 只要"同一屏位置相同"就认 | 大片空白（页首留白、短列表的空白底）被判成栏，每步吃内容 |
| 单帧接受 | `residual ≤ 34` 且 `confidence ≥ 1.22` 且 (`逐行一致率 ≥ 0.85` 或 `仅边缘不一致且内容区残差 ≤ 8`) | 只看平均残差 | 重复版面/拼接错位能被"平均"糊过去，拼出顺序错的图 |
| 基准帧 | `Matched` 与 `NoChange` 都要把 `m_lastCompared = frame` | 只在其中一条路径更新 | 同一帧被反复判定"又滚了一步"，长图无限重复同一块，直到撞内存上限（实测 70374 行） |
| 到底判定（自动模式） | 每步之后看**画布长没长**；连续 3 步没长：全程没长过 → "没收到输入"切手动；长过又停 → "可能到底"暂停 | 用"两帧一样"来判到底 | 没有新内容就不会有匹配任务，`NoChange` 永远不来，自动模式会一直发滚轮不发停（实测定时 150 秒不停） |
| 模式告知顺序 | 先 `setMode(Manual)` 再 `setNotice(原因)` | 反过来 | `setMode` 的通用文案把"为什么退回手动"盖掉，用户只看到"已切到手动" |
| 遮罩退出 | `startScrollCapture()`：先 `resolveRegion` 校验 → `captureCancelled()` → `close()` → 120ms 后才抓第一帧 | 先关遮罩再校验；关完立刻抓 | 校验失败时用户的选区白丢了；立刻抓会把遮罩拍进图 |
| 窗口不入镜 | 控制条/蓝框 `WDA_EXCLUDEFROMCAPTURE`，蓝框 `setMask` 挖空 + `WindowTransparentForInput`，控制条 `WS_EX_NOACTIVATE` | 靠"放在选区外面"来保证 | 屏幕小或选区大时必然压上去，工具栏就进了成图；抢焦点会让目标窗口失焦停滚 |
| 新工具登记 | 枚举 + factory + `tools/CMakeLists.txt` + **`confighandler.cpp` 的 `SHORTCUT`** + `iterableButtonTypes` + `buttonTypeOrder` + 两套图标 + qrc | 漏 `SHORTCUT` | **整份配置被判为错误**（`assertKeyRecognized`），截图遮罩和配置界面都会挂错误提示 |
| 老配置兼容 | `scroll::ensureToolbarEntry()` 把按钮插到"上绳"后面，**不写回配置** | 只加枚举和默认列表 | 老用户的按钮列表是存下来的，新按钮永远不出现 |
| 内存上限 | 画布按预算预分配 + 倍增，达到上限保留已有内容并完成 | 每帧复制整张累计图 | 长图越长越卡，最后 OOM |

**验证（每条都是实测跑出来的，不是推理）**：

```bat
AIShot.exe --scroll-test        :: 19 项，纯图像：已知位移、重复纹理、无变化、反向、重叠不足、固定栏、空白区
AIShot.exe --scroll-ui-test     :: 7 项：枚举登记、默认列表、老配置插入规则、图标真的画出来了、工具可创建
AIShot.exe --scroll-e2e-test    :: 26 项，真窗口 + 真 BitBlt 抓屏 + 真滚轮
```

端到端的关键在于**页面每一行的序号编码在颜色里**（红通道是亮度水印，绿蓝是序号），
于是"有没有重复/丢行"是数出来的：相邻序号必须 +1、除首尾每条色带高度必须是
`6 × DPR`、覆盖必须连续、宽度必须等于 `region.physical.width()`。
200% 与 100% 两块屏各 26/26 通过；`AISHOT_SCROLL_E2E_SCREEN=0/1` 切换。

**这台机器上验证不了、必须人来的**：真人滚动手感、真实网页（无限滚动、懒加载、
粘性导航）、绳条 ghost 与长截图同时用、以及"控制条压在选区上时目标还能不能滚"
（靠 `WDA_EXCLUDEFROMCAPTURE` + 命中测试穿透，逻辑上成立，观感要人看）。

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
| 2026-11-13 23:47 | **AI 网页预热**（用户反馈"打开 AI 搜总要加载界面"）：启动后 900 ms 在屏幕外建好默认 provider 的 WebView2 并导航，`m_dismissed` 置 true 防止普通截图把它弹上屏；`loaded` 改为导航完成才置位；截屏时再兜底预热一次与框选并行 | `preload: doubao starts loading offscreen` → `tab loading` → `navigationCompleted`；冒烟三轮 `AIShot inject: reuse doubao` + `smoke_round1/2/3.png` 非白屏 |
| 2026-11-14 22:10 | **图绳（照搬 PicRope）**：新增 `src/rope/`，截图接受后图片从选区飞出、缩小，挂到屏幕顶部绳子上；单击放大出六个功能按钮，双击复制，拖出即复制到任意窗口，编辑复用截图工具栏并覆盖原文件 | 日志 `rope: enabled, 3 cards` → `revealing after dwell` → `opening preview` → `rope: editing ...`；编辑接受后文件 mtime 由 21:49:41 变为 22:09:42，清单从 3 张增长到 5 张后回退 |
| 2026-11-15 11:45 | **图绳右键删除**（用户要求）：右键卡片，正下方弹出红色「删除」胶囊，点击移除卡片并把图片移进回收站；`leaveEvent` 不再清按钮（它会在鼠标"假装"离开时误触发） | 日志 `rope: delete pill shown for <id>`；GDI 截图确认胶囊 62×26 画在卡片下方居中，原始像素 `B=77 G=72 R=229`；同一段绘制不加 `setOpacity(1.0)` 时不可见，加上即出现 |
| 2026-11-15 12:15 | **新设置项「截图时隐藏 AI 搜界面」**（用户要求，替代原先借用多实例开关的做法）：`General/hideAiOnCapture`，默认不勾。不勾 → 截图时窗口留在桌面上、可以被截进去，Esc 也不关它；勾上 → 回到历史上的干净截图（`parkOffscreen()` 把窗口移出桌面）。复选框放在「启动时预加载 AI 网页」下面（列表尾部要滚动才看得到） | 配置诊断 `hasError=false unrecognized(0)`；勾选时 `gui: request` → `released foreground activation (parked/dismissed)` → `capture session`；不勾时 `gui: request` 直接接 `capture session: active=true`，无 park；设置页截图确认复选框在第 4 项、默认空框 |
