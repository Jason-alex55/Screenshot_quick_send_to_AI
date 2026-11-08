# WebProviderAdapter — Web 模式适配器

**头文件**：`src/ai/webprovideradapter.h`
**角色**：`ProviderAdapter` 的 Web 实现（Beta）。网页自己渲染回答，AIShot 不抓取、不复制转录。

## 职责

作为 Web 模式的"占位"适配器，持有服务商 URL 和 User Data Folder 配置。与 API 适配器不同，它**不产生流式 Delta 事件**——网页负责渲染最终回答。

## 构造函数

```cpp
WebProviderAdapter(const QString& url,             // 服务商网页，如 "https://chat.deepseek.com"
                   const QString& userDataFolder,  // 隔离的 User Data Folder
                   QObject* parent = nullptr);
```

## 对外接口

```cpp
RequestHandle send(const ChatRequest& request) override;  // 只发 Started+Completed，不产生文本
void cancel(RequestHandle handle) override;               // 空操作
QString url() const;                                       // 服务商 URL
QString userDataFolder() const;                            // User Data Folder 路径
```

## 语义说明

- `send()` 返回句柄，并立即发 `Started` → `Completed` 两个事件（无 Delta），用于让协调器推进状态。**实际的网页加载、登录、图片注入由 `AiConversationWindow` + `WebView2Host` 负责，不走本适配器。**

## 依赖与被依赖

- **依赖**：`ProviderAdapter`（继承）。
- **被** `Flameshot` 持有（`m_webProvider`），但当前主要作为配置载体；实际的 Web 流程由 `Flameshot::sendImageToWeb` 直接驱动 `AiConversationWindow`。

## 解耦要点

本类是 Web 模式与 Provider 抽象之间的"语义适配"：它声明"Web 模式也是合法 Provider"，但不承担网页自动化（网页自动化在 `webview2host.md` 和 `flameshot-ai-integration.md`）。

## 注意

- 若未来要把 Web 模式也纳入协调器统一调度，需在本类内补全"等待登录、注入图片、等待页面确认"的有限流程（开发手册 §8.3 对此有约束）。
