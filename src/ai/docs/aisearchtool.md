# AISearchTool — 截图工具栏"AI 搜"按钮

**头文件**：`src/tools/aisearch/aisearchtool.h`
**角色**：截图编辑工具栏上的一个按钮，用户点它触发"把截图发给 AI"。

## 职责

作为 `AbstractActionTool` 的一个工具，出现在截图工具栏。按下时通过 `CaptureContext` 发出请求信号，交给上层处理。

## 对外接口（继承/重写自 AbstractActionTool）

| 方法 | 说明 |
|---|---|
| `pressed(CaptureContext& context)` | 槽：按钮被按下时触发，内部发出 `REQ_AI_SEARCH` 请求 |
| `type()` | 返回 `CaptureTool::Type::TYPE_AISEARCH`（=25） |
| `name()` / `description()` | 工具名/描述 |
| `icon(background, inEditor)` | 图标（auto-awesome，黑/白两版） |
| `closeOnButtonPressed()` | 按下后是否关闭截图窗口 |

## 信号链路

```
用户点击按钮
  └─> AISearchTool::pressed(context)
        └─> CaptureContext 发出 REQ_AI_SEARCH 请求
              └─> CaptureWidget 捕获 → aiSearchRequested(editedSelectionImage)
                    └─> Flameshot::handleAiSearch(image)
```

## 依赖与被依赖

- **依赖**：`AbstractActionTool`（Flameshot 工具基类）、`CaptureContext`。
- **被** `CaptureWidget` 注册并显示在工具栏。
- **下游**：`Flameshot::handleAiSearch`（见 `flameshot-ai-integration.md`）。

## 解耦要点

本工具**不直接**调任何 AI 逻辑，只负责"发出请求"。实际的 AI 发送在 `Flameshot::handleAiSearch` 完成。这样工具栏与 AI 模块解耦——改 AI 流程不影响工具按钮。

## 注意

- 图标资源 `data/img/material/{black,white}/auto-awesome.svg` 已加入 `graphics.qrc`。
- 手动搜传的是 `editedSelectionImage()`（用户编辑后的画面），自动搜传原始选区。
