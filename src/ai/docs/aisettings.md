# AiSettings — 本地 AI 配置

**头文件**：`src/ai/aisettings.h`
**角色**：单例，读写本地 AI 配置（API Key、模型、Base URL）。存 `AIShot.ini` 的 `[AI]` 组。

## 职责

集中管理 AI Provider 的配置项，供各模块读取/修改。因 AIShot 是本地工具，**API Key 直接存本地配置文件**（非系统凭据库），这是产品决策。

## 对外接口

```cpp
static AiSettings& instance();   // 单例

QString apiKey() const;
void setApiKey(const QString& key);

QString model() const;
void setModel(const QString& model);

QString baseUrl() const;
void setBaseUrl(const QString& url);

bool isConfigured() const;        // 是否有可用配置

static QString defaultBaseUrl();  // 默认 "https://api.deepseek.com"
static QString defaultModel();    // 默认 "deepseek-flash"
```

## 存储

- 使用 `QSettings`（IniFormat，UserScope，组织/应用 = "AIShot"）。
- 配置项落在 `%APPDATA%\AIShot\AIShot.ini` 的 `[AI]` 组（`apiKey`/`model`/`baseUrl`）。

## 依赖与被依赖

- **不依赖**其他 AI 模块。
- **被** `Flameshot::initAi()` 读取（构造 `OpenAiCompatAdapter`）。

## 解耦要点

配置读写与业务逻辑分离。任何模块需要 Provider 配置时调 `AiSettings::instance()`，不直接碰 `QSettings`。未来若加 GUI 设置页，只需在本类增加对应 getter/setter。

## 注意

- `isConfigured()` 判断"API Key 是否为空"，空则 API 模式不可用（走 Web 模式）。
- 当前无 GUI 设置页，API Key 需手改 ini（待办项）。
