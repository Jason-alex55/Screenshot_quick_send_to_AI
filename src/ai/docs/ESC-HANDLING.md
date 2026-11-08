# Esc 退出契约 —— 实现说明（存档）

> 状态：**已完成并通过真机诊断验证**（2026-11-08 14:39）
> 相关硬约束：[INVARIANTS.md](INVARIANTS.md) §2.3
> 涉及文件：`src/widgets/capture/capturewidget.h` / `.cpp`、`src/core/flameshot.h` / `.cpp`

---

## 一、一句话结论

**在截图界面上按一次 Esc，同时关闭截图窗口和 AI 对话窗口，回到干净桌面。**
按键的捕获**不依赖 Qt 焦点**，由 `WH_KEYBOARD_LL` 全局键盘钩子完成。

用户可见行为：

```
Alt+A 起截图 → 框选（可选）→ 按 Esc
        ↓
截图遮罩消失 + AI Chat 窗口从任务栏消失 + 页面回到桌面
（AI 窗口只是"关闭"，不是销毁；下次 Alt+A 发送截图，它连同聊天记录原样回来）
```

---

## 二、完整调用链

```
用户按 Esc（无论当前焦点在哪个窗口）
  │
  ├─ WH_KEYBOARD_LL 钩子 escapeHookProc()      ← OS 层，先于任何窗口
  │     vkCode == VK_ESCAPE && 截图可见 && 无确认弹窗
  │     → return 1（吞掉按键）
  │     → QMetaObject::invokeMethod(target, "deleteToolWidgetOrClose", QueuedConnection)
  │
  ├─ CaptureWidget::deleteToolWidgetOrClose()
  │     ├─ showQuitPrompt() 时先弹确认框（用户点"否"则中止）
  │     ├─ emit captureCancelled()              ← 必须在 close() 之前
  │     └─ close()
  │
  ├─ Flameshot 收到 captureCancelled → m_captureCancelled = true
  │
  └─ CaptureWidget::destroyed()（WA_DeleteOnClose 触发）
        ├─ m_captureCancelled == true  → AiConversationWindow::dismiss()
        │                                  = 离屏 park + ITaskbarList::DeleteTab
        └─ m_captureCancelled == false → restoreFromOffscreen(parkGen)
                                           = 正常发送截图后，窗口回到原位
```

三个兜底路径（钩子不可用时）：

1. `QShortcut(Qt::Key_Escape)` → `deleteToolWidgetOrClose()`（上游原有）
2. `CaptureWidget::keyPressEvent()` 收到 Escape → 直接调 `deleteToolWidgetOrClose()`
3. 工具栏的退出按钮 → 同样走 `deleteToolWidgetOrClose()`

---

## 三、三个必须同时存在的部件

### 3.1 全局键盘钩子（解决"按键根本送不到"）

`src/widgets/capture/capturewidget.cpp` 文件头，匿名命名空间：

```cpp
#if defined(Q_OS_WIN)
namespace {
QPointer<CaptureWidget> g_escapeTarget;
HHOOK g_escapeHook = nullptr;

LRESULT CALLBACK escapeHookProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_escapeTarget &&
        (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (info && info->vkCode == VK_ESCAPE) {
            CaptureWidget* target = g_escapeTarget.data();
            if (target && target->isVisible() &&
                !target->escapeBelongsToDialog()) {
                QMetaObject::invokeMethod(
                  target, "deleteToolWidgetOrClose", Qt::QueuedConnection);
                return 1;                      // 吞键：这次 Esc 归截图窗口
            }
        }
    }
    return CallNextHookEx(g_escapeHook, code, wParam, lParam);
}
} // namespace
#endif
```

安装 / 卸载：

| 时机 | 调用 |
|---|---|
| `CaptureWidget::showEvent()` | `installEscapeHook()`（`SetWindowsHookExW(WH_KEYBOARD_LL, ..., GetModuleHandleW(nullptr), 0)`） |
| `CaptureWidget::closeEvent()` | `removeEscapeHook()` |
| `CaptureWidget::~CaptureWidget()` | `removeEscapeHook()`（双保险，防钩子泄漏） |

**为什么必须是全局钩子**：`parkOffscreen()` 只 `move()` 窗口、保持 `WS_VISIBLE`（这是
WebView2 不被冻结的前提，见 INVARIANTS §2），代价是 Windows **不会**像 `hide()` 那样
把键盘焦点移走。AI 窗口的 WebView2 子 HWND 甚至持有 Win32 键盘焦点，此时
`QShortcut` 和 `keyPressEvent` **一条都不触发**——历史日志里连一个 `Escape` 行都没有。
`WH_KEYBOARD_LL` 在按键派发到任何窗口之前就能看到，与焦点归属无关。

**注意**：

- 钩子只在截图显示期间存在，关闭即卸；日常使用完全不受影响。
- 钩子回调里**不做重活**：不 `close()`、不跑事件循环，只投递一个排队调用。
- 必须 `CallNextHookEx` 兜底，否则会截断整条系统键盘链。
- `escapeBelongsToDialog()` 为真（"真的要退出吗"确认框可见）时放行，让弹窗自己处理 Esc。

### 3.2 `captureCancelled()` 信号（解决"AI 窗口该关还是该留"）

`src/widgets/capture/capturewidget.h`：

```cpp
signals:
    ...
    // AIShot: the user aborted with Escape. Emitted right before close() so
    // the owner can dismiss the AI chat window instead of restoring it.
    void captureCancelled();
```

`src/widgets/capture/capturewidget.cpp`：

```cpp
void CaptureWidget::deleteToolWidgetOrClose()
{
    if (m_config.showQuitPrompt() && m_quitPrompt->isHidden() && !promptQuit()) {
        return;
    }
    emit captureCancelled();   // ← 必须在 close() 之前
    close();
}
```

**顺序不能反**：`close()` 会触发 `destroyed()`（`WA_DeleteOnClose` → `deleteLater`），
而 `destroyed()` 是"恢复 AI 窗口"的入口。若信号在 `close()` 之后发，标志位来不及置位，
AI 窗口就会被 `restoreFromOffscreen()` 弹回桌面——用户看到的现象是"截图关了，AI 窗口
反而冒出来"。

### 3.3 `Flameshot` 里的分流（决定窗口去向）

`src/core/flameshot.h`：

```cpp
QPointer<CaptureWidget> m_captureWindow;
// Set when the user leaves the capture with Escape: the chat window must
// then be dismissed with it instead of being restored to the screen.
bool m_captureCancelled = false;
```

`src/core/flameshot.cpp` → `Flameshot::gui()`：

```cpp
m_captureCancelled = false;                     // ← 每次截图前复位
m_captureWindow = new CaptureWidget(request);

connect(m_captureWindow, &CaptureWidget::captureCancelled, this,
        [this]() { m_captureCancelled = true; });

connect(m_captureWindow, &QObject::destroyed, this, [this, parkGen]() {
    if (!m_aiConversationWindow) {
        return;
    }
    if (m_captureCancelled) {
        m_captureCancelled = false;
        m_aiConversationWindow->dismiss();      // Esc：一起关掉
        return;
    }
    m_aiConversationWindow->restoreFromOffscreen(parkGen);   // 正常发送：恢复
});
```

**为什么不用"Esc 时直接关窗口"**：`destroyed()` 回调是截图结束的唯一汇合点（发送、
Esc、点退出按钮、异常关闭都会经过它）。在汇合点用标志位分流，比在各出口分别处理更
不容易漏路径。

---

## 四、`dismiss()` 到底做了什么

```
AiConversationWindow::dismiss()
  ├─ m_dismissed = true
  ├─ setTaskbarEntryVisible(false)   → ITaskbarList::DeleteTab(hwnd)
  └─ parkOffscreen()                 → move() 到虚拟桌面之外，保持 WS_VISIBLE
```

**刻意不 hide**：只要宿主 HWND 变为不可见，WebView2 renderer 会永久不再响应 CDP，
再打开就是白屏（详见 INVARIANTS §1）。

于是"关闭"的观感由两件事拼出来：窗口移出屏幕（看不见）+ 任务栏条目删除（Alt+Tab 也看不到）。

恢复路径：`showForRequest()` → `m_dismissed = false` → `AddTab` → `restoreFromOffscreen()`
→ `restoreWebViewSurfaces()`。页面、Cookie、聊天记录全部保留。

---

## 五、验收

### 5.1 自动诊断（不弹全屏截图界面）

```bash
cd flameshot/build-m2/src/Release
AISHOT_ESC_DIAG=1 AISHOT_AI_DEBUG=1 ./flameshot.exe --ai-web
```

日志（`%LOCALAPPDATA%\AIShot\AIShot\logs\webview.log`，2026-11-08 14:39 实测）：

```
ESC-DIAG: foreground before park = AIShot AI Chat
released foreground activation (parked/dismissed)
ESC-DIAG: foreground after park =
ESC-DIAG: before, aiOpen=1 captureAlive=true
Escape hook: installed
Escape hook: observed VK_ESCAPE (visible=false)
ESC-DIAG: SendInput vk_escape sent=2
Escape hook: removed
Escape: leaving the capture and the AI window
taskbar entry visible=false
AiConversationWindow dismissed (taskbar entry removed)
ESC-DIAG: capture destroyed
ESC-DIAG: after 1st esc, aiOpen=0 captureAlive=false
```

判据：`aiOpen=0` **且** `captureAlive=false` —— 一次按键两个界面都关。

### 5.2 手工验证

Alt+A 起截图 → 按一次 Esc → 桌面干净（无截图遮罩、任务栏无 AI Chat）
→ 再 Alt+A 发送一张图 → AI 窗口带原对话记录回来。

---

## 六、失败方案清单（不要再试）

| 方案 | 结果 |
|---|---|
| 只删掉分层退栈、直接 `close()` | ❌ 逻辑对了但按键收不到：焦点不在截图窗口 |
| `setEscapeIntercepter()` 拦截器（先关 AI 再关截图） | ❌ 队列顺序被面板挡住；且依然受焦点限制 |
| 只让 `parkOffscreen()` 让出前台 + `SetForegroundWindow` 强制前台 | ❌ 有改善但不稳定，WebView2 子窗口仍可能持有键盘焦点 |
| 用事件过滤器 / 第二个 QShortcut | ❌ 同一困境：Qt 拿不到键盘事件 |
| 让 AI 窗口 `hide()` 以便交出焦点 | ❌ 直接毒死 WebView2 renderer，必白屏 |
| 在 `destroyed()` 里无条件 `restore` | ❌ 就是上一版"Esc 之后 AI 窗口反而弹回来"的原因 |
| 在 `close()` 之后才 emit 取消信号 | ❌ 标志位置位太晚，`destroyed()` 已按"正常发送"处理 |

---

## 七、维护检查清单

- [ ] `installEscapeHook()` / `removeEscapeHook()` 成对存在（show 装、close 与析构卸）
- [ ] 钩子回调里没有 `close()`、没有 `processEvents()`，只有 `invokeMethod(QueuedConnection)`
- [ ] 钩子回调保留 `CallNextHookEx` 兜底
- [ ] `escapeBelongsToDialog()` 例外仍然存在
- [ ] `emit captureCancelled()` 在 `close()` **之前**
- [ ] `m_captureCancelled` 每次 `gui()` 开始时复位
- [ ] `destroyed()` 回调仍然是"真 → `dismiss()` / 假 → `restoreFromOffscreen()`"分流
- [ ] 没有在别处新增第二套 Esc 处理
- [ ] 改完跑 5.1 的诊断，确认 `aiOpen=0 captureAlive=false`

---

## 八、文件与符号索引

| 文件 | 符号 | 作用 |
|---|---|---|
| `src/widgets/capture/capturewidget.h` | `void captureCancelled()` | 取消信号 |
| | `bool escapeBelongsToDialog() const` | 确认框例外 |
| | `void installEscapeHook()` / `removeEscapeHook()` | 钩子生命周期（public 仅为诊断可调） |
| | `void showEvent(QShowEvent*)` | 装钩子 + Qt 层抢焦点 |
| `src/widgets/capture/capturewidget.cpp` | `g_escapeTarget` / `g_escapeHook` / `escapeHookProc()` | `WH_KEYBOARD_LL` 实现 |
| | `deleteToolWidgetOrClose()` | 唯一的 Esc 出口 |
| `src/core/flameshot.h` | `bool m_captureCancelled` | 取消标志 |
| `src/core/flameshot.cpp` | `gui()` 内的两处 `connect` | 置标志 + `destroyed()` 分流 |
| | `runEscDiagnostic()` | 自动诊断入口 |
