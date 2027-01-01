# gchat storage

**English** | [简体中文](STORAGE.zh-CN.md)

`gchat` stores sessions in SQLite, image attachments in the data directory, and preferences in a separate JSON file so session backups exclude the API key.

## Paths and backups

| File | Default location | Contents |
| --- | --- | --- |
| `session.db` | `~/.local/share/gchat/` | Sessions, messages, drafts, prompts, summaries, active session, model, reasoning level, and usage history |
| `attachments/` | `~/.local/share/gchat/attachments/` | UUID-named image files |
| `session.db.lock` | `~/.local/share/gchat/session.db.lock` | Single-instance process lock |
| `config.json` | `~/.config/gchat/` | API keys, providers, and preferences |

- `XDG_DATA_HOME` and `XDG_CONFIG_HOME` override the base directories. On Linux, Flatpak and native builds share these paths and lock file.
- Files are created with `0600` permissions and directories with `0700`, unencrypted.
- To back up sessions, quit `gchat` and copy `session.db` and `attachments/` together.

## Configuration (`config.json`)

`config.json` stores strings except for the `providers` array. Writes merge existing keys and replace the file atomically. Invalid JSON or unsupported top-level value types prevent writes.

| Key | Values / Default |
| --- | --- |
| `api_key` | DeepSeek API key (`DEEPSEEK_API_KEY` overrides at runtime) |
| `deepseek_url` | Optional DeepSeek base URL (default `https://api.deepseek.com`); HTTPS or loopback HTTP only |
| `providers` | Custom endpoint array: `id` (UUID), `name`, `base_url`, `api_key`, `include_usage`, and `models` (`id`, optional `name`, `vision`, `context` in tokens or `0`, optional `reasoning_efforts` array of `none`/`low`/`medium`/`high`/`xhigh`/`max`) |
| `title_model`, `summary_model` | Model reference (bare ID for built-in, `UUID/model-id` for custom); empty or absent follows the chat model |
| `title_effort`, `summary_effort` | `none`, `low`, `medium`, `high`, `xhigh`, or `max` (fixed single-level models override); empty, absent, or unsupported uses task defaults |
| `proxy_mode` | `"disabled"`, `"system"` (default), or `"manual"` |
| `proxy_url` | Manual proxy URI with port (e.g. `http://127.0.0.1:7890`, `socks5://[::1]:1080`), no credentials/path/query/fragment; retained across mode changes |
| `theme` | `"system"` (default), `"light"`, or `"dark"` |
| `language` | `"system"` (default), `"en"`, or `"zh_CN"` (applied on restart) |
| `web_enabled` | `"true"` or `"false"` (default `"false"`) |
| `auto_title` | `"true"` (default) or `"false"` |
| `auto_load_images` | `"true"` or `"false"` (default `"false"`) |
| `check_updates` | `"true"` (default) or `"false"` |
| `last_update_check` | Nonnegative Unix timestamp (seconds) of last successful check |
| `latest_reminder` | `"true"` or `"false"` (default `"false"`); sends date, weekday, platform, and language to DeepSeek with new messages |
| `confirm_delete_chat` | `"true"` (default) or `"false"` |
| `default_system_prompt` | Multiline text; empty or absent disables it |
| `auto_compact` | `"true"` or `"false"` (default `"false"`) |
| `context_threshold` | Input token threshold, `1024`–`1000000` (default `64000`) |
| `context_keep_turns` | Recent turns kept verbatim during compression, `0`–`100` (default `2`) |
| `message_font`, `code_font` | Font family name; empty or absent uses the default |
| `message_font_size`, `code_font_size` | Logical pixels (`6`–`72`; defaults: `14` prose, `13` code) |

## Database schema

[`store.c`](../store.c) defines four SQLite `STRICT` tables. `PRAGMA user_version` is `2` (version `1` migrates in one transaction, adding `extension_start` and rebuilding `usage_events` while preserving rows).

### `chats`

| Column | Data |
| --- | --- |
| `id`, `title` | Nonempty text PK; title string (may be empty) |
| `created`, `pinned` | Nonnegative Unix ms timestamp; `0` or `1` |
| `draft`, `draft_images` | Normal draft text; optional nonempty JSON array of image UUIDs |
| `edit_from`, `edit_text`, `edit_images` | Zero-based user-message index, edit draft text, and optional JSON array of image UUIDs (`NULL` / `""` / `NULL` when not editing) |
| `system_prompt` | `NULL` inherit, `""` omit, nonempty custom prompt |
| `summary`, `summary_until` | Optional summary text and covered message count (`NULL` and `0` when absent) |
| `summary_position` | Messages before the visible summary marker (`NULL` when absent) |
| `extension_start` | First message index eligible for protocol extensions (default `0`) |

### `messages`

Primary key `(chat_id, idx)` with `ON DELETE CASCADE` on `chats.id`.

| Column | Data |
| --- | --- |
| `chat_id`, `idx` | Foreign key to `chats.id`; contiguous zero-based index |
| `role`, `content` | `"user"` or `"assistant"`; message text |
| `reasoning`, `duration` | Optional assistant reasoning text and nonnegative duration in seconds |
| `latest_reminder` | Optional user metadata string |
| `images` | Optional nonempty JSON array of attachment UUIDs (`user` messages only) |
| `annotations`, `server_tool_calls` | Optional JSON arrays of citations and replayed web tool calls |
| `usage_model`, `usage_prompt`, `usage_cache_hit`, `usage_cache_miss`, `usage_completion`, `usage_reasoning` | Optional per-reply usage snapshot on assistant messages (all `NULL` when absent) |
| `truncated`, `interrupted` | `1` when output hit the length limit or was interrupted by an error, else `0` |

### `session_state`

Single row (`id = 1`) holding `current_id` (FK to `chats.id`, `NULL` only when no sessions exist), `model` (model reference), and `effort`.

### `usage_events`

Decoupled from `chats` so deleting a session preserves historical totals.

| Column | Data |
| --- | --- |
| `id` | Auto-increment integer PK |
| `created` | Nonnegative Unix ms timestamp (indexed) |
| `chat_id` | Optional session ID without FK (indexed) |
| `model`, `kind` | Model reference; `"chat"`, `"title"`, or `"summary"` |
| `prompt_tokens`, `cache_hit_tokens`, `cache_miss_tokens`, `completion_tokens`, `reasoning_tokens` | Nonnegative integer token counts |

## Lifecycle and transactions

- **Locking and schema init**: `gchat` holds `session.db.lock` for its lifetime and exits if another instance holds it. `store_open` enables foreign keys, initializes empty version `0` databases in one transaction, and refuses nonempty unversioned or unsupported schema versions without overwriting them.
- **Loading and orphan cleanup**: Startup loads all session metadata and only the active session's messages. Only after a successful load does `gchat` delete unreferenced UUID files from `attachments/`. Unloaded sessions are searched via a separate query-only connection on a worker thread.
- **Transactional saves**: `store_save` commits dirty sessions (rewriting from each session's first modified message index), active state, queued deletions, and pending usage events in one rollback-journal transaction, clearing dirty flags and queues only on commit.
