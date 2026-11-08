# HistoryRepository — SQLite 历史存储

**头文件**：`src/ai/historyrepository.h`
**角色**：把 API 对话文本和缩略图路径持久化到本地 SQLite。**不存原始截图。**

## 职责

1. 记录会话（conversation）和消息（message）。
2. 关联缩略图路径。
3. 定期清理过期历史（默认 7 天）。

## 对外接口

```cpp
bool open();                                          // 打开数据库
void close();                                         // 关闭

QString createConversation();                         // 新会话，返回 ID
bool addMessage(conversationId, role, text);          // 追加消息
bool addThumbnail(conversationId, thumbnailPath);     // 关联缩略图

int purgeOlderThan(int days);                          // 删除 N 天前的会话
bool clearAll();                                       // 清空全部

static QString databasePath();                         // DB 文件路径
static QString thumbnailsDirectory();                  // 缩略图目录
```

## 存储

- 数据库：`%LOCALAPPDATA%\AIShot\AIShot\history\conversations.db`（`QStandardPaths::AppLocalDataLocation` 自动追加组织/应用名）。
- 表结构（`ensureSchema` 建立）：`conversations`（会话）、`messages`（消息，含 role/text/缩略图路径）。

## 依赖与被依赖

- **依赖**：Qt SQL（`QSqlDatabase`）。
- **被** `Flameshot::initAi()` 实例化，`open()` 后 `purgeOlderThan(7)`。

## 解耦要点

历史持久化完全独立，只接受"会话 ID + 文本 + 缩略图路径"这类纯数据，不感知截图流程或 Provider。任何模块要记录历史，调本类的公开方法即可。

## 注意

- 只存**缩略图路径**（缩略图已由别处写盘），不存原始截图内容。
- 当前无历史浏览 UI（待办项），但存储层已就绪。
- **Qt SQLite 每次 `exec()` 只能执行一条语句**：`ensureSchema()`（4 条 DDL）与 `clearAll()` 必须逐条执行并包在事务里。早期把多条 DDL 用 `;` 拼接会静默失败，实测留下 0 字节的 `conversations.db`。
- `UPDATE ... ORDER BY ... LIMIT` 需要 `SQLITE_ENABLE_UPDATE_DELETE_LIMIT`，Qt 插件默认未启用；`addThumbnail()` 改用 `WHERE id = (SELECT id ... ORDER BY id DESC LIMIT 1)` 标量子查询。
- SQLite 外键默认关闭，`purgeOlderThan()` 必须**先删 messages 再删 conversations**，否则孤儿消息永久累积。已为 `messages.conversation_id`、`conversations.created_at` 建索引。
- 调用方（`Flameshot::initAi()`）必须检查 `open()` 返回值；`close()` 中 `QSqlDatabase` 句柄需先出作用域再 `removeDatabase()`。
