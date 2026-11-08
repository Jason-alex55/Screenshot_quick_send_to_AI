# CaptureAiCoordinator — 截图→AI 协调器

**头文件**：`src/ai/captureaicoordinator.h`
**角色**：截图流程与 AI 发送之间的状态机，负责去重、串行化、错误分发。

## 职责

1. 跟踪一次截图操作的状态（开始 → 选区提交 → 发送）。
2. 防止同一选区被重复发送（去重）。
3. 把底层的 `ProviderAdapter::event(handle, event)` 转换为简化信号转发给 UI。

## 对外接口

```cpp
void setProvider(ProviderAdapter* provider);       // 注入传输实现
void beginCapture();                                // 标记一次截图操作开始
bool onSelectionCommitted(const QImage& image);     // 选区完成自动发送，返回是否触发
RequestHandle onManualSearch(const QImage& image);  // 手动点"AI 搜"，返回句柄
bool cancelActiveRequest();                          // 取消当前请求
bool hasActiveRequest() const;                       // 是否有进行中的请求
QUuid operationId() const;                           // 当前操作 ID
static QString defaultPrompt();                      // 默认提示词
```

## 信号

```cpp
void requestQueued(const ChatRequest& request);   // 请求已入队
void providerEvent(const ChatEvent& event);       // 转发给 UI（已剥离 handle）
void unavailable(const QString& reason);          // 无可用 Provider 时的错误
```

## 内部状态

| 成员 | 说明 |
|---|---|
| `m_provider` | 注入的 `ProviderAdapter*` |
| `m_operationId` | 当前操作的 `QUuid` |
| `m_autoSubmitted` | 是否已自动发送（去重标记） |
| `m_activeHandle` | 当前进行中的请求句柄 |
| `m_requests` | 句柄 → 请求的映射 |

## 关键行为

- **去重**：`onSelectionCommitted` 自动发送一次后，`m_autoSubmitted` 置真，同一操作重复触发不再发送。手动搜 `onManualSearch` 会重置并重新发送（带编辑后画面）。
- **无 Provider**：若 `m_provider` 为空，发出 `unavailable` 信号而不是崩溃。

## 依赖与被依赖

- **依赖**：`ProviderAdapter`（抽象）。
- **被** `Flameshot` 依赖（`Flameshot::m_aiCoordinator` 成员），Flameshot 负责 `setProvider` 注入，并把 `CaptureWidget` 的信号连到协调器。

## 解耦要点

协调器不关心 Provider 具体是 API 还是 Web，也不关心 UI 长什么样——它只管"何时发、发什么、去重"，把"怎么发"交给 Provider，"怎么显示"交给 `AiConversationWindow`（通过 `providerEvent` 信号）。

## 注意

- `onManualSearch` 走 API 模式时才被调用；Web 模式下 `Flameshot::handleAiSearch` 直接走 `sendImageToWeb`，**不经过**协调器的 `send()`（Web 模式不发 Delta 事件，网页自己渲染回答）。
