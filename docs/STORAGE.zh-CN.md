# gchat 存储

[English](STORAGE.md) | **简体中文**

`gchat` 使用 SQLite 保存会话，将图片附件存于数据目录，并将偏好设置单独保存在 JSON 文件中。将设置与会话分离后，备份会话不会包含 API 密钥。

## 文件路径与备份

| 文件 | 默认位置 | 内容 |
| --- | --- | --- |
| `session.db` | `~/.local/share/gchat/` | 会话、消息、草稿、单会话提示词与摘要、当前会话、模型、推理级别与用量记录 |
| `attachments/` | `~/.local/share/gchat/attachments/` | 以 UUID 命名的图片文件 |
| `session.db.lock` | `~/.local/share/gchat/session.db.lock` | 单实例进程锁 |
| `config.json` | `~/.config/gchat/` | API 密钥与偏好设置 |

- `XDG_DATA_HOME` 与 `XDG_CONFIG_HOME` 覆盖默认基准目录。在 Linux 上，Flatpak 版与原生构建共用这些宿主机路径和同一把进程锁。
- `gchat` 以 `0600` 权限创建文件、以 `0700` 权限创建目录，内容不加密。
- 备份会话时，先正常退出 `gchat`，再同时复制 `session.db` 与 `attachments/`。

## 配置文件（`config.json`）

`config.json` 是键值均为字符串的扁平 JSON 对象。更新配置时，`gchat` 合并已有键值并原子替换文件，不生成备份文件。如果原文件不是合法 JSON 对象或包含非字符串值，写入失败并保留原文件。

| 键 | 取值 / 默认值 |
| --- | --- |
| `api_key` | DeepSeek API 密钥（设置环境变量 `DEEPSEEK_API_KEY` 时，运行期优先使用环境变量） |
| `proxy_mode` | `"disabled"`、`"system"`（默认）或 `"manual"` |
| `proxy_url` | 带端口的手动代理 URI，如 `http://127.0.0.1:7890` 或 `socks5://[::1]:1080`。不含凭据、路径、查询参数或片段。切换至其他模式时保留此值。 |
| `theme` | `"system"`（默认）、`"light"` 或 `"dark"` |
| `language` | `"system"`（默认）、`"en"` 或 `"zh_CN"`（重启后生效） |
| `web_enabled` | `"true"` 或 `"false"`（默认 `"false"`） |
| `auto_title` | `"true"`（默认）或 `"false"` |
| `auto_load_images` | `"true"` 或 `"false"`（默认 `"false"`）；是否自动加载 Markdown 远程图片 |
| `check_updates` | `"true"`（默认）或 `"false"`；启动时是否自动检查 GitHub Releases 更新 |
| `last_update_check` | 上次成功检查更新的 Unix 秒级时间戳（非负整数） |
| `latest_reminder` | `"true"` 或 `"false"`（默认 `"false"`）；开启时随新用户消息发送日期、星期、平台和语言 |
| `confirm_delete_chat` | `"true"`（默认）或 `"false"` |
| `default_system_prompt` | 多行文本；为空或缺失时不发送默认系统提示词 |
| `auto_compact` | `"true"` 或 `"false"`（默认 `"false"`） |
| `context_threshold` | 输入 token 估算阈值，`1024`–`1000000`（默认 `64000`） |
| `context_keep_turns` | 压缩时保留原文的最近轮数，`0`–`100`（默认 `2`） |
| `message_font`、`code_font` | 字体族名称；为空或缺失时使用默认字体 |
| `message_font_size`、`code_font_size` | 逻辑像素十进制字号（`6`–`72`；正文默认 `14`，代码默认 `13`） |

## 数据库结构

[`store.c`](../store.c) 定义四张 SQLite `STRICT` 表。数据库版本由 `PRAGMA user_version` 标识，当前为 `1`。

### `chats`

| 列 | 数据 |
| --- | --- |
| `id`、`title` | 非空文本主键；标题文本（可以为空字符串） |
| `created`、`pinned` | 非负 Unix 毫秒时间戳；`0` 或 `1` 的整数 |
| `draft`、`draft_images` | 普通草稿正文；可选的非空有序图片 UUID JSON 数组 |
| `edit_from`、`edit_text`、`edit_images` | 从 0 开始的用户消息索引、编辑草稿正文与可选的非空有序图片 UUID JSON 数组 |
| `system_prompt` | `NULL` 表示继承，`""` 表示省略，非空文本表示自定义 |
| `summary`、`summary_until` | 可选摘要文本及其在请求中替换的原始消息数（无摘要时为 `NULL` 和 `0`） |
| `summary_position` | 可见摘要标记之前的消息数（无摘要时为 `NULL`） |

- 未处于编辑状态时，`edit_from` 与 `edit_images` 为 `NULL`，`edit_text` 为 `""`。普通草稿或编辑草稿无图片时，`draft_images` 或 `edit_images` 为 `NULL`。

### `messages`

每行保存一条会话消息（主键 `(chat_id, idx)`，外键 `chat_id` 引用 `chats.id` 并启用 `ON DELETE CASCADE`）。

| 列 | 数据 |
| --- | --- |
| `chat_id`、`idx` | 引用 `chats.id` 的外键；从 0 开始的连续消息索引 |
| `role`、`content` | `"user"` 或 `"assistant"`；消息正文 |
| `reasoning`、`duration` | 可选的助手推理内容与非负推理耗时秒数（无推理时为 `NULL`） |
| `latest_reminder` | 可选的用户元信息字符串（未记录时为 `NULL`） |
| `images` | 可选的非空附件 UUID JSON 数组（仅用户消息使用，否则为 `NULL`） |
| `annotations`、`server_tool_calls` | 可选的 JSON 数组，分别保存助手引用来源与回传的联网工具记录（无记录时为 `NULL`） |
| `usage_model`、`usage_prompt`、`usage_cache_hit`、`usage_cache_miss`、`usage_completion`、`usage_reasoning` | 可选的助手单条回复用量快照（无用量时均为 `NULL`；否则为非空模型 ID 与非负整数） |
| `truncated` | 助手回复达到输出上限时为 `1`，否则为 `0` |
| `interrupted` | 助手回复因网络、服务端或数据错误中断时为 `1`，否则为 `0` |

### `session_state`

该表只存一行（`id = 1`），记录 `current_id`（引用 `chats.id` 的外键，仅无会话时为 `NULL`）、`model` 和 `effort`。

### `usage_events`

每行记录一次 API 请求的用量，与 `chats` 解耦，删除会话后历史统计仍然保留。

| 列 | 数据 |
| --- | --- |
| `id` | 自增整数主键 |
| `created` | 非负 Unix 毫秒时间戳（建有索引） |
| `chat_id` | 可选的会话 ID，不设外键约束（建有索引） |
| `model`、`kind` | 非空模型 ID；`"chat"` 或 `"summary"` |
| `prompt_tokens`、`cache_hit_tokens`、`cache_miss_tokens`、`completion_tokens`、`reasoning_tokens` | 非负整数 token 计数 |

## 生命周期与事务

**打开数据库**。`gchat` 在打开数据库前获取 `session.db.lock`，退出时释放。若已有实例持锁，新进程直接退出。`store_open` 启用外键，在同一事务中为版本号为 `0` 的空数据库建表并设置版本号。非空的无版本数据库和不支持的版本均不会被覆盖。

**读取与清理**。启动时读取所有会话的元数据和当前会话的消息。只有加载成功后，`gchat` 才检查 `chats` 和 `messages` 中的图片引用，清理 `attachments/` 中没有引用的 UUID 文件。搜索未加载的会话时，后台任务使用独立的只读连接。在 macOS 上，`gchat` 通过 `PRAGMA query_only` 限制搜索连接，不以只读方式打开文件，以便写入连接获取预留锁。

**会话内存状态**。消息数组为 `NULL` 表示会话尚未加载消息。已加载但没有消息的会话使用空数组。事务提交前，`gchat` 不会卸载新会话或有未保存改动的消息。

**保存会话**。`gchat` 使用一条读写连接和 SQLite 默认回滚日志。`store_save` 在同一事务中写入有改动的会话、更新当前会话和模型设置、删除待移除的会话，并写入待保存的回复和摘要用量记录。每个会话只从首条改动的消息开始写入或裁剪。事务提交成功后才清除修改标记、删除队列和用量队列。如果保存失败且有待写入的用量记录，`gchat` 会在 500 毫秒后重试一次。后续保存会继续写入内存中尚未提交的记录。清空用量记录时也会清空用量队列。
