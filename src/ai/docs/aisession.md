# AiSession

对应文件：`src/ai/aisession.h`、`src/ai/aisession.cpp`

## 一句话

一次截图从"拿到图"到"送进网页输入框"的全部流程都在这里，`Flameshot` 不再自己维护这套状态。

## 为什么会有这个类

改造前这套流程写在 `Flameshot` 的 8 个私有方法里（`handleAiSearch` /
`saveScreenshot` / `sendToTarget` / `sendImageToProvider` /
`injectImageIntoWebView` / `handleTargetSwitched` / `releaseAi` /
`cleanupStaleTempFiles`），并把 7 个成员状态（待发的图、待发的路径、已发送去重
集合、临时文件集合、窗口、历史库、`m_webModeActive`）摊在同一个 1900 行的类上。
任何"改一次发送行为"都要动那个大类。

现在这些状态与流程内聚到 `AiSession`，`Flameshot` 只保留**窗口呈现**（park /
restore / dismiss / 托盘 / 诊断）与**截图调度**。

## 所有权

- `AiSession` 用 `std::unique_ptr` 拥有 `AiConversationWindow`。
- `Flameshot` 保存一个裸指针 `m_aiConversationWindow` 用于 UI 操作（只读观察，
  不负责销毁）。`Flameshot::releaseAi()` 里先 `m_aiSession->release()` 再置空。
- 销毁顺序：窗口必须在 `QApplication` 仍存活时析构，否则
  `ICoreWebView2Controller::Close()` 不被调用，User Data Folder 被锁，下次启动
  报 `ENV CREATE FAILED`。

## 公开接口

| 方法 | 触发者 | 行为 |
|---|---|---|
| `init()` | `Flameshot::initAi()` | 建窗口、连接信号、调用 `reloadProviders()` 注册内置站点 + 配置里的自定义站点（默认站点排在最左）、900ms 后预热默认站点 |
| `reloadProviders()` | 设置页增删自定义站点 / 切默认 / 启动 | 比较 `General/customAiProviders` 与窗口已注册 tab：新增站点中若为默认站点用 `registerWebProvider(..., true)` 插到最左，其余追加到末尾（不重排已有 tab）；移除的站点销毁 tab 并清 profile；若 `General/defaultAiProvider` 失效则回退到 `doubao`；最后 `setDefaultWebProvider()` 把默认站点标签移到最左，保证最左 = 发送目标 |
| `release()` | `Flameshot::releaseAi()` | 销毁窗口 + 强删本进程留下的所有临时截图（幂等） |
| `submitScreenshot(image, anchor, question)` | `CaptureWidget::aiSearchRequested` | 保存本次截图和问题，临时目标优先，缺省时使用最左 AI 标签。原 AI 主按钮传入空的 `ai::Question` |
| `presentDefaultProvider()` | 托盘 / 全局热键 | 不发图，只把默认站点页面摆出来 |
| `prepareForQuit()` | 退出流程 | 允许窗口"真关"，否则 `closeEvent` 只会把它移出屏幕，进程退不掉 |

## 私有流程与不变量

1. **落盘**：CDP `DOM.setFileInputFiles` 需要一个真实文件，所以图先写成
   `%LOCALAPPDATA%/<AppData>/temp/<uuid>.jpg`，同时保留内存副本用于切标签重发。
   JPEG 质量保持 90。RGB32、ARGB32 和 RGB888 可直接编码。预乘 Alpha 等格式仍先转成 RGB888，避免透明像素在 JPEG 中偏色。
2. **去重**：`m_sentProviders` 保证"一张截图对同一个站点只上传一次"。豆包对重复
   上传是**追加**而不是替换，重复发会堆出两张图。
3. **已加载则复用**：`isProviderLoaded()` 为真时只 `activateWebProvider` +
   `injectWebFileTo`，**绝不** `openWebProvider`/`navigate`/重建，否则网页里的
   对话记录被清空（这是产品最核心的体验，见 `INVARIANTS.md`）。首次才导航。
4. **注入前的 120ms 延迟**：窗口重新显示与切标签的 Win32 消息还在飞，
   `SetWindowPos` / 页面 show-resize 没结算时发出的 CDP DOM 命令会被丢弃。
   0ms 不够，实测需要 120ms。
5. **临时文件三重清理**：注入成功后 30s 删（页面还在异步读文件，删早了会报
   "文件损坏"）；进程启动时删 1 小时前的残留；`release()` 强删本进程全部。
   截图属于敏感数据，不允许跨进程存活。
6. **失败恢复**　落盘失败保留当前内存图和问题，状态条提供重试。只在用户要求时重新生成临时文件，重建文件不会清空已访问站点集合。
7. **问题来源**　`ai::resolveQuestion` 在发起请求时解析一次。编辑后的非空文字替代固定提示词。发送方式选「跟随设置」时读取全局值。单次站点选择不改默认站点，切换 AI 标签沿用本次问题。
8. **附件和文字分开重试**　每个目标有独立的 `AiDeliveryBar`。只有 `prepareDelivery` 之后的首次 `beginAttachment` 能添加图片，后台预加载和普通浏览标签不会接收截图。已添加图片时，重试填写只触发 `insertPrompt`。

## 不要做的事

- 不要在 `submitScreenshot` / `sendImageToProvider` 里调用 `hide()` 或任何
  `put_IsVisible(FALSE)` 路径 —— 会永久杀死渲染进程（见 `INVARIANTS.md`）。
- 不要给"复用已加载页面"这条分支加导航。
- 不要在窗口未 `showForRequest()` 之前发 CDP 命令。
