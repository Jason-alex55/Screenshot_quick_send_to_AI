# OpenAiCompatAdapter — OpenAI 兼容 API 流式适配器

**头文件**：`src/ai/openaiadapter.h`
**角色**：`ProviderAdapter` 的 API 实现，调用 DeepSeek/豆包等 OpenAI 兼容的 Chat Completions 接口，base64 图片 + SSE 流式输出。

## 职责

把 `ChatRequest`（含截图）转成 HTTP 请求，解析 SSE 流式响应，映射为 `ChatEvent` 序列（Started → 多个 Delta → Completed / Failed）。

## 构造函数

```cpp
OpenAiCompatAdapter(const QString& baseUrl,   // 端点前缀，如 "https://api.deepseek.com"
                    const QString& model,      // 模型名，如 "deepseek-flash"
                    const QString& apiKey,     // API Key
                    QObject* parent = nullptr);
```

**注意**：`baseUrl` 不含尾部路径，完整 URL 由实现拼接为 `baseUrl + "/chat/completions"`。

## 对外接口（继承自 ProviderAdapter 之外）

```cpp
RequestHandle send(const ChatRequest& request) override;  // 发送，返回句柄
void cancel(RequestHandle handle) override;               // 取消（abort 网络请求）
void setApiKey(const QString& apiKey);                     // 运行时改 Key
void setModel(const QString& model);                       // 运行时改模型
```

## 内部实现要点

- **图片编码**：截图转 base64，以 OpenAI 的 `image_url` 格式（`data:image/jpeg;base64,...`）内联到消息。
- **SSE 解析**：监听 `QNetworkReply::readyRead`，按 `\n` 分帧，解析 `data: {...}` 中的 `choices[0].delta.content` 增量，逐段发 `Delta` 事件。
- **错误映射**：HTTP 非 200 或 SSE 中的 `error` 字段 → 发 `Failed` 事件（带可读错误信息）。
- **句柄关联**：用 `QHash<RequestHandle, QNetworkReply*>` 和 `QHash<RequestHandle, QByteArray>` 分别跟踪网络回复和 SSE 缓冲。

## 依赖与被依赖

- **依赖**：`ProviderAdapter`（继承）、Qt Network（`QNetworkAccessManager`）。
- **被** `Flameshot::initAi()` 实例化并 `setProvider` 注入协调器。

## 解耦要点

- 服务商差异（DeepSeek vs 豆包）只体现在 `baseUrl`/`model` 两个参数，复用同一个类，不需要为每个服务商写适配器。
- 取消通过 `QNetworkReply::abort()` 实现，与上层无关。

## 注意

- API Key 为空时，`send` 会直接发 `Failed`（带"未配置"提示），不发起网络请求。
- 当前默认 Provider 是 DeepSeek（`baseUrl=https://api.deepseek.com`，`model=deepseek-flash`），配置见 `aisettings.md`。
