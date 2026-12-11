# gchat storage

**English** | [简体中文](STORAGE.zh-CN.md)

`gchat` stores sessions in SQLite, image attachments as files in the data directory, and preferences in a separate JSON file. Separating settings ensures session backups exclude the API key.

## Paths and backups

| File | Default location | Contents |
| --- | --- | --- |
| `session.db` | `~/.local/share/gchat/` | Sessions, messages, drafts, per-session prompts and summaries, active session, model, reasoning level, and usage history |
| `attachments/` | `~/.local/share/gchat/attachments/` | Image files named by UUID |
| `session.db.lock` | `~/.local/share/gchat/session.db.lock` | Single-instance process lock |
| `config.json` | `~/.config/gchat/` | API key and preferences |

- `XDG_DATA_HOME` and `XDG_CONFIG_HOME` override the default base directories. On Linux, Flatpak and native builds share these host paths and lock file.
- `gchat` creates files with `0600` permissions and directories with `0700` permissions, without encryption.
- To back up sessions, quit `gchat` and copy `session.db` together with `attachments/`.

## Configuration (`config.json`)

`config.json` is a flat JSON object mapping string keys to string values. Updates merge into the existing object and replace the file atomically without creating backup files. If the file is malformed or contains non-string values, writes fail and leave the existing file unchanged.

| Key | Values / Default |
| --- | --- |
| `api_key` | DeepSeek API key (overridden at runtime if `DEEPSEEK_API_KEY` is set) |
| `theme` | `"system"` (default), `"light"`, or `"dark"` |
| `language` | `"system"` (default), `"en"`, or `"zh_CN"` (applied on restart) |
| `web_enabled` | `"true"` or `"false"` (default `"false"`) |
| `auto_title` | `"true"` (default) or `"false"` |
| `latest_reminder` | `"true"` or `"false"` (default `"false"`); sends date, weekday, platform, and language with new user messages |
| `confirm_delete_chat` | `"true"` (default) or `"false"` |
| `default_system_prompt` | Multiline text; empty or absent disables the default system prompt |
| `auto_compact` | `"true"` or `"false"` (default `"false"`) |
| `context_threshold` | Estimated input token threshold, `1024`–`1000000` (default `64000`) |
| `context_keep_turns` | Recent turns to keep verbatim during compression, `0`–`100` (default `2`) |
| `message_font`, `code_font` | Font family name; empty or absent uses the default family |
| `message_font_size`, `code_font_size` | Decimal size in logical pixels (`6`–`72`; defaults: `14` for prose, `13` for code) |

## Database schema (version 2)

[`store.c`](../store.c) defines four SQLite `STRICT` tables.

### `chats`

| Column | Data |
| --- | --- |
| `id`, `title` | Nonempty text primary key; title string (can be empty) |
| `created`, `pinned` | Nonnegative Unix timestamp in milliseconds; `0` or `1` integer |
| `draft`, `draft_images` | Normal draft text; optional nonempty ordered JSON array of image UUIDs |
| `edit_from`, `edit_text`, `edit_images` | Zero-based user-message index, edit draft text, and optional nonempty ordered JSON array of image UUIDs |
| `system_prompt` | `NULL` to inherit, `""` to omit, or nonempty text to override |
| `summary`, `summary_until` | Optional summary text and covered original message count (`NULL` and `0` without a summary) |
| `summary_position` | Count of messages before the visible summary marker (`NULL` without a summary) |

- When not editing a message, `edit_from` and `edit_images` are `NULL` and `edit_text` is `""`. When a normal draft or edit draft has no images, `draft_images` or `edit_images` is `NULL`.

### `messages`

Each row stores one message belonging to a session (`PRIMARY KEY (chat_id, idx)` with `ON DELETE CASCADE` on `chats.id`).

| Column | Data |
| --- | --- |
| `chat_id`, `idx` | Foreign key to `chats.id`; contiguous zero-based message index |
| `role`, `content` | `"user"` or `"assistant"`; message text |
| `reasoning`, `duration` | Optional assistant reasoning text; nonnegative reasoning seconds (`NULL` when absent) |
| `latest_reminder` | Optional user metadata string (`NULL` when absent) |
| `images` | Optional nonempty JSON array of attachment UUID strings (`user` messages only; `NULL` otherwise) |
| `annotations`, `server_tool_calls` | Optional JSON arrays storing assistant citations and replayed web tool calls (`NULL` when absent) |
| `usage_model`, `usage_prompt`, `usage_cache_hit`, `usage_cache_miss`, `usage_completion`, `usage_reasoning` | Optional per-reply usage snapshot on assistant messages (all `NULL` when absent; otherwise nonempty model ID and nonnegative integers) |
| `truncated` | `0` or `1` integer; `1` when an assistant reply reached the output limit (`finish_reason = "length"`) |

### `session_state`

This table holds one row (`id = 1`) with `current_id` (foreign key to `chats.id`, or `NULL` only when no sessions exist), `model`, and `effort`.

### `usage_events`

Each row records one API request independently of `chats` so deleting a session preserves historical totals.

| Column | Data |
| --- | --- |
| `id` | Auto-incrementing integer primary key |
| `created` | Nonnegative Unix timestamp in milliseconds (indexed) |
| `chat_id` | Optional session ID without a foreign key (indexed) |
| `model`, `kind` | Nonempty model ID; `"chat"` or `"summary"` |
| `prompt_tokens`, `cache_hit_tokens`, `cache_miss_tokens`, `completion_tokens`, `reasoning_tokens` | Nonnegative integer token counts |

## Lifecycle and transactions

`gchat` keeps one SQLite connection using the default rollback journal (WAL is disabled).

- **Locking**: `app.c` acquires `session.db.lock` before opening the database and holds it until shutdown. If another instance holds the lock, the new process exits immediately.
- **Startup and cleanup**: `store_open` enables foreign keys and verifies or initializes the schema before `store_load` reads session metadata and loads messages for the active session. After a successful load, `store_cleanup_images` queries `chats` and `messages` directly in SQLite and removes unreferenced UUID files from `attachments/`.
- **Incremental saves**: `gchat` marks modified sessions dirty, tracks the lowest modified message index per session, and queues deleted session IDs. `store_save` runs one transaction that upserts dirty rows in `chats`, upserts or trims only modified rows in `messages`, updates `session_state`, and deletes queued rows from `chats` (cascading to `messages`). After the transaction commits, `gchat` clears the dirty flags and deletion queue.

## Schema migrations

`PRAGMA user_version` tracks the schema version (currently `2`). `store_open` accepts version `0` only on an empty database, upgrades version `1` databases to version `2` in place, and rejects any `user_version` newer than supported without downgrading.

To add a schema migration:

1. Append a new migration function to `upgrade_schema` in [`store.c`](../store.c), where index `n` upgrades version `n` to `n + 1`; keep released steps immutable and keep normal read/write paths targeting only the latest schema.
2. Run all SQL conversions inside the `BEGIN IMMEDIATE` transaction started by `store_open`, leaving `COMMIT` and `PRAGMA user_version` updates to `store_open` and unreferenced file cleanup to startup `store_cleanup_images`.
3. Add regression fixtures in [`tests/test-store.c`](../tests/test-store.c) for upgrades and rollback on failure, then run:

```sh
meson test -C build store --print-errorlogs
```
