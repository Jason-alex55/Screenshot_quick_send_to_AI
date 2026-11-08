# ProviderAdapter — Provider 抽象接口

**头文件**：`src/ai/provideradapter.h`
**角色**：AI 传输层的统一抽象。所有"把截图发给 AI 并取回回答"的实现都必须继承它。

## 职责

定义 AI 请求/响应的数据契约，以及发送/取消的抽象方法。上层（协调器）只面向这个抽象编程，不关心具体是 API 调用还是网页注入。

## 数据契约

### ChatRequest（请求）

| 字段 | 类型 | 说明 |
|---|---|---|
| `profileId` | `QString` | 服务商标识（预留，如 "deepseek"/"doubao"） |
| `conversationId` | `QString` | 会话 ID（多轮对话用，当前 M3 未完整接入） |
| `prompt` | `QString` | 提示词 |
| `image` | `QImage` | 截图画面 |
| `imageSource` | `CaptureImageSource` | `RawSelection`（原始选区）或 `EditedCanvas`（编辑后） |
| `operationId` | `QUuid` | 本次截图操作的唯一 ID，用于去重 |

### ChatEvent（响应事件）

| 字段 | 类型 | 说明 |
|---|---|---|
| `type` | `ChatEventType` | `Started`/`Delta`/`Completed`/`Cancelled`/`Failed` |
| `text` | `QString` | 增量文本（仅 `Delta` 有效） |
| `error` | `QString` | 错误信息（仅 `Failed` 有效） |

### CaptureImageSource 枚举

- `RawSelection`：截图选区原始画面
- `EditedCanvas`：用户编辑（画箭头、打码等）后的画面

## 抽象接口（子类必须实现）

```cpp
// 发送一次请求，返回句柄（自增），后续事件都带这个句柄
virtual RequestHandle send(const ChatRequest& request) = 0;

// 取消指定句柄的请求
virtual void cancel(RequestHandle handle) = 0;
```

## 信号

```cpp
// 请求的生命周期事件，第一个参数是 send() 返回的句柄
void event(RequestHandle handle, const ChatEvent& event);
```

## 依赖与被依赖

- **不依赖**任何其他 AI 模块（最底层抽象）。
- **被** `CaptureAiCoordinator` 依赖（通过 `setProvider` 注入）。
- **子类**：`OpenAiCompatAdapter`（API）、`WebProviderAdapter`（Web）、`MockProviderAdapter`（测试）。

## 解耦要点

这是整个 AI 模块的**依赖倒置点**：协调器持 `ProviderAdapter*` 指针而非具体类型，新增一种传输方式只需新增一个子类，无需改动协调器。

## 注意事项

- `ChatRequest`/`ChatEvent` 已 `Q_DECLARE_METATYPE`，可跨线程经 `queued connection` 传递（信号参数用值传递）。
- `send()` 必须**立即返回**句柄，实际网络/注入异步进行，结果通过 `event` 信号回传。
