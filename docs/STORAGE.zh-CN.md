# gchat 存储

[English](STORAGE.md) | **简体中文**

`gchat` 使用 SQLite 保存会话，将图片附件存于数据目录，并将偏好设置单独保存在 JSON 文件中，确保备份会话不含 API 密钥。

## 文件路径与备份

| 文件 | 默认位置 | 内容 |
| --- | --- | --- |
| `session.db` | `~/.local/share/gchat/` | 会话、消息、草稿、提示词、摘要、当前会话、模型、推理级别与用量记录 |
| `attachments/` | `~/.local/share/gchat/attachments/` | 以 UUID 命名的图片文件 |
| `session.db.lock` | `~/.local/share/gchat/session.db.lock` | 单实例进程锁 |
| `config.json` | `~/.config/gchat/` | API 密钥与偏好设置 |

- `XDG_DATA_HOME` 与 `XDG_CONFIG_HOME` 覆盖基准目录。在 Linux 上，Flatpak 与原生构建共用这些路径和进程锁。
- 文件权限为 `0600`，目录权限为 `0700`，内容不加密。
- 备份会话时先退出 `gchat`，再同时复制 `session.db` 与 `attachments/`。

## 配置文件（`config.json`）

`config.json` 是键值均为字符串的扁平 JSON 对象。更新时合并已有键值并原子替换；原文件格式无效或含非字符串值时写入失败且不修改原文件。

| 键 | 取值 / 默认值 |
| --- | --- |
| `api_key` | DeepSeek API 密钥（环境变量 `DEEPSEEK_API_KEY` 优先） |
| `proxy_mode` | `"disabled"`、`"system"`（默认）或 `"manual"` |
| `proxy_url` | 带端口的手动代理 URI（如 `http://127.0.0.1:7890`、`socks5://[::1]:1080`），不含凭据、路径、查询或片段；切换模式时保留 |
| `theme` | `"system"`（默认）、`"light"` 或 `"dark"` |
| `language` | `"system"`（默认）、`"en"` 或 `"zh_CN"`（重启后生效） |
| `web_enabled` | `"true"` 或 `"false"`（默认 `"false"`） |
| `auto_title` | `"true"`（默认）或 `"false"` |
| `auto_load_images` | `"true"` 或 `"false"`（默认 `"false"`） |
| `check_updates` | `"true"`（默认）或 `"false"` |
| `last_update_check` | 上次成功检查更新的非负 Unix 秒级时间戳 |
| `latest_reminder` | `"true"` 或 `"false"`（默认 `"false"`）；随新消息发送日期、星期、平台与语言 |
| `confirm_delete_chat` | `"true"`（默认）或 `"false"` |
| `default_system_prompt` | 多行文本；为空或缺失时禁用 |
| `auto_compact` | `"true"` 或 `"false"`（默认 `"false"`） |
| `context_threshold` | 输入 token 阈值，`1024`–`1000000`（默认 `64000`） |
| `context_keep_turns` | 压缩时保留原文的最近轮数，`0`–`100`（默认 `2`） |
| `message_font`、`code_font` | 字体族名称；为空或缺失时用默认字体 |
| `message_font_size`、`code_font_size` | 逻辑像素字号（`6`–`72`；正文默认 `14`，代码默认 `13`） |

## 数据库结构

[`store.c`](../store.c) 定义四张 SQLite `STRICT` 表，`PRAGMA user_version` 当前为 `1`。

### `chats`

| 列 | 数据 |
| --- | --- |
| `id`、`title` | 非空文本主键；标题（可为空串） |
| `created`、`pinned` | 非负 Unix 毫秒时间戳；`0` 或 `1` |
| `draft`、`draft_images` | 普通草稿正文；可选的非空图片 UUID JSON 数组 |
| `edit_from`、`edit_text`、`edit_images` | 从 0 开始的用户消息索引、编辑草稿与可选图片 UUID JSON 数组（非编辑时为 `NULL` / `""` / `NULL`） |
| `system_prompt` | `NULL` 继承、`""` 省略、非空文本自定义 |
| `summary`、`summary_until` | 可选摘要文本及其替代的消息数（无摘要时为 `NULL` 和 `0`） |
| `summary_position` | 摘要标记之前的消息数（无摘要时为 `NULL`） |

### `messages`

主键 `(chat_id, idx)`，外键 `chat_id` 引用 `chats.id` 并启用 `ON DELETE CASCADE`。

| 列 | 数据 |
| --- | --- |
| `chat_id`、`idx` | 引用 `chats.id` 的外键；从 0 开始的连续索引 |
| `role`、`content` | `"user"` 或 `"assistant"`；消息正文 |
| `reasoning`、`duration` | 可选的助手推理内容与非负耗时秒数 |
| `latest_reminder` | 可选的用户元信息字符串 |
| `images` | 可选的非空附件 UUID JSON 数组（仅用户消息） |
| `annotations`、`server_tool_calls` | 可选的引用来源与回传联网工具记录 JSON 数组 |
| `usage_model`、`usage_prompt`、`usage_cache_hit`、`usage_cache_miss`、`usage_completion`、`usage_reasoning` | 可选的助手单条用量快照（无用量时均为 `NULL`） |
| `truncated`、`interrupted` | 达到输出上限或因错误中断时为 `1`，否则为 `0` |

### `session_state`

单行表（`id = 1`），记录 `current_id`（引用 `chats.id` 的外键，仅无会话时为 `NULL`）、`model` 和 `effort`。

### `usage_events`

与 `chats` 解耦，删除会话后保留历史统计。

| 列 | 数据 |
| --- | --- |
| `id` | 自增整数主键 |
| `created` | 非负 Unix 毫秒时间戳（建有索引） |
| `chat_id` | 可选的会话 ID，无外键约束（建有索引） |
| `model`、`kind` | 非空模型 ID；`"chat"` 或 `"summary"` |
| `prompt_tokens`、`cache_hit_tokens`、`cache_miss_tokens`、`completion_tokens`、`reasoning_tokens` | 非负整数 token 计数 |

## 生命周期与事务

- **加锁与建表**：`gchat` 运行期间持有 `session.db.lock`，已有实例持锁时新进程直接退出。`store_open` 启用外键，在同一事务中初始化版本号为 `0` 的空库，拒绝覆盖非空无版本或不支持版本的数据库。
- **加载与清理**：启动读取所有会话元数据和当前会话消息；仅在加载成功后清理 `attachments/` 中无引用的 UUID 文件。未加载会话的搜索在工作线程通过只读连接执行。
- **事务保存**：`store_save` 在同一回滚日志事务中提交有改动的会话（从每会话首条改动索引开始写入或裁剪）、当前状态、待删会话及待写用量记录，仅在提交成功后清除脏标记与队列。
