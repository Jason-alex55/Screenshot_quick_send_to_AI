# Flameshot AI 集成点

**头文件**：`src/core/flameshot.h`（`Flameshot` 单例）
**角色**：AI 模块与 Flameshot 主程序的粘合层。所有 AI 子模块在这里被实例化、连接、调度。

## 职责

`Flameshot` 是全局单例，负责：实例化各 AI 子模块、注入依赖、连接信号、提供"打开 Web"和"处理 AI 搜索"的统一入口。

## AI 相关成员

| 成员 | 类型 | 说明 |
|---|---|---|
| `m_aiCoordinator` | `CaptureAiCoordinator` | 协调器（值成员） |
| `m_aiProvider` | `OpenAiCompatAdapter*` | API 适配器 |
| `m_webProvider` | `WebProviderAdapter*` | Web 适配器 |
| `m_aiConversationWindow` | `AiConversationWindow*` | 对话小窗 |
| `m_historyRepository` | `HistoryRepository*` | 历史存储 |
| `m_webModeActive` | `bool` | 是否 Web 模式（默认 true） |
| `m_pendingWebFilePath` | `QString` | 待注入的临时图片路径 |
| `m_sentProviders` | `QSet<QString>` | 当前截图已发送过的服务商（去重：已收过的目标只激活，不刷新） |
| `m_pendingWebImage` | `QImage` | 内存中的当前截图，供切换标签时重发/临时文件失效后重建 |
| `m_tempFiles` | `QSet<QString>` | 本次运行创建的全部临时截图，30s 删除后移除；退出时由 `releaseAi()` 兜底清理 |

## 对外方法

| 方法 | 说明 |
|---|---|
| `openWebMode()` | 打开默认 Web 服务商（最左标签） |
| `initAi()` | 初始化所有 AI 子模块（私有） |
| `handleAiSearch(const QImage&)` | AI 搜统一入口：`saveScreenshot` → `sendToTarget(defaultTargetId)` |
| `saveScreenshot(const QImage&)` | RGB888 转 JPEG 存临时文件 + 记住图片 + 清空 `m_sentProviders` |
| `sendToTarget(const QString&)` | 按 `m_sentProviders` 去重；已发送过只激活标签，**不刷新、不重发** |
| `sendImageToProvider(const QString&)` | 临时文件失效则重新生成；**先 `showForRequest()` 唤醒全部页面，再注入**；已加载则复用并直接注入，仅首次创建+导航。顺序不可颠倒 |
| `handleTargetSwitched(const QString&)` | 用户切标签 → 重发截图给该服务商（无待发图则只激活） |
| `injectImageIntoWebView(providerId, url)` | 首次导航完成后把临时图片注入该服务商 Web 视图 |
| `cleanupStaleTempFiles()` | 启动时清理 `temp/` 下 1 小时前的残留截图 |
| `releaseAi()` | 由 `aboutToQuit` 触发（析构再调一次，幂等）：释放对话窗口/历史库/Web 适配器并强制删除剩余临时截图 |

## 关键连接（initAi 内）

```cpp
m_aiProvider = new OpenAiCompatAdapter(baseUrl, model, apiKey, this);
m_aiCoordinator.setProvider(m_aiProvider);          // 注入 API 适配器

m_aiConversationWindow = new AiConversationWindow();
m_aiConversationWindow->registerWebProvider({deepseek ...});  // 注册 DeepSeek
m_aiConversationWindow->registerWebProvider({doubao ...});    // 注册豆包
connect(coordinator, providerEvent, window, onProviderEvent);   // API 流式渲染
connect(window, webNavigationCompleted, this, injectImageIntoWebView); // Web 注入
connect(window, webProviderSwitched, this, handleWebProviderSwitched); // 切换重发
connect(window, webFileInjected, this, [延迟删除临时文件]);             // 注入后清理
```

## 数据流（Web 模式，多服务商）

```
handleAiSearch(image)
  └─> saveScreenshot(image)
        ├─> convertToFormat(RGB888) → 存 JPEG 到 %LOCALAPPDATA%\...\temp\<uuid>.jpg
        ├─> m_pendingWebImage = image   // 记住，供切换标签重发
        └─> m_sentProviders.clear()     // 新截图，重置去重
  └─> sendToTarget(defaultTargetId=最左标签)
        └─> sendImageToProvider(id)
              ├─ ① showForRequest() → restoreFromOffscreen()（若截图期间 parked）
              ├─ [常态] isProviderLoaded == true
              │     └─> activateWebProvider
              │           └─> QTimer::singleShot(0) → injectWebFileTo
              │                 └─> CDP setFileInputFiles（页面从未隐藏，直接生效）
              └─ [首次] openWebProvider → WebView2Host 创建 + navigate
                    └─> navigationCompleted → injectImageIntoWebView → CDP
              └─> webFileInjected → 延迟 30s 删除临时文件

[截图启动时] Flameshot::gui()
  └─> AiConversationWindow::parkOffscreen()
        // 窗口仍 WS_VISIBLE，只是移到虚拟桌面外；绝不调用 hide()
        └─> processEvents → new CaptureWidget（构造时 grab 桌面）
              └─> CaptureWidget destroyed / showForRequest → restoreFromOffscreen()

[用户切到豆包标签]
  └─> webProviderSwitched("doubao")
        └─> handleTargetSwitched → sendToTarget("doubao")
              ├─ 未发过：sendImageToProvider → 复用/首次加载 + 注入
              └─ 已发过：activateWebProvider，只激活，不刷新、不重发
```

## 解耦要点

`Flameshot` 是唯一知道"所有子模块存在"的地方，负责装配（composition root）。各子模块彼此不直接引用，通过信号/抽象接口解耦。新增一个 Web 服务商 = 在 initAi 里加一行 `registerWebProvider`，无需改其他模块。

## 关键决策记录

- **Web 模式默认**：`initAi()` 里 `m_webModeActive = true`。
- **API Key 本地存储**：直接存 AIShot.ini，不做凭据加密（用户明确：本地用）。
- **手动搜走 Web**：`aiSearchRequested` 连到 `handleAiSearch`（Web 分支），不再连协调器的 `onManualSearch`。
- **临时文件延迟删除**：注入后 30s 删除，避免页面异步读取时文件已消失导致"文件异常"。
- **对话上下文硬约束**：任何自动路径都不得 `Navigate()` / `Reload()` / 重建 `WebView2Host`，否则网页里的历史消息被清空。只有用户点 Refresh 才允许重建。见开发手册 §8.3.2。
- **白屏（未根治，真机验证待确认）**：已知根因线索是宿主 HWND 随顶层窗口 `hide()` 后 renderer 不再响应 CDP。当前只保留一处修复：`Flameshot::gui()` **无条件**用 `parkOffscreen()`（窗口仍 `WS_VISIBLE`、移到虚拟桌面外）代替 `hide()`，`CaptureWidget::destroyed` / `showForRequest()` 恢复；`WebView2Host` 的 `hideEvent/showEvent` 与标签切换同步 `put_IsVisible`。旧的「每次销毁重建」（`reopenProviderPage` / `m_skipInjection`）能消白屏但丢历史，禁止再用。
- **UI 保持原样**：`AiConversationWindow` 用标准 `QTabWidget` 三标签（可拖动）+ Refresh / Pin。为修白屏曾改成 `QTabBar + m_pageHost`，用户明确否决，2026-11-07 15:45 已整体撤销。日志验收点见开发手册 §8.3.2。
