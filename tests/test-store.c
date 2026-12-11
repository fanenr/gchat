/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "i18n.h"
#include "store.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct
{
  gchar     *dir, *path;
  GPtrArray *chats, *deleted_ids;
} Fixture;

static void
setup (Fixture      *f,
       gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (GError) error = NULL;
  f->dir = g_dir_make_tmp ("gchat-store-test-XXXXXX", &error);
  g_assert_no_error (error);
  f->path = g_build_filename (f->dir, "session.db", NULL);
  f->chats = g_ptr_array_new_with_free_func ((GDestroyNotify) chat_free);
  f->deleted_ids = g_ptr_array_new_with_free_func (g_free);
}

static void
teardown (Fixture      *f,
          gconstpointer data G_GNUC_UNUSED)
{
  g_ptr_array_unref (f->chats);
  g_ptr_array_unref (f->deleted_ids);
  g_unlink (f->path);
  g_assert_cmpint (g_rmdir (f->dir), ==, 0);
  g_free (f->path);
  g_free (f->dir);
}

static Chat *
add_chat (Fixture     *f,
          const gchar *id)
{
  Chat *chat = chat_new (id, "");
  g_ptr_array_add (f->chats, chat);
  return chat;
}

static Message *
add_message (Chat        *chat,
             MessageRole  role,
             const gchar *text)
{
  guint idx = chat->messages->len;
  Message *msg = message_new (role, text);
  g_ptr_array_add (chat->messages, msg);
  chat_dirty_messages (chat, idx);
  return msg;
}

static sqlite3 *
open_db (Fixture *f)
{
  g_autoptr (GError) error = NULL;
  sqlite3 *db = store_open (f->path, &error);
  g_assert_no_error (error);
  g_assert_nonnull (db);
  return db;
}

static sqlite3 *
open_raw (Fixture *f)
{
  sqlite3 *db = NULL;
  g_assert_cmpint (sqlite3_open (f->path, &db), ==, SQLITE_OK);
  return db;
}

static void
exec_sql (sqlite3     *db,
          const gchar *sql)
{
  gint rc = sqlite3_exec (db, sql, NULL, NULL, NULL);
  if (rc != SQLITE_OK)
    g_error ("%s: %s", sql, sqlite3_errmsg (db));
}

static gint
scalar_int (sqlite3     *db,
            const gchar *sql)
{
  sqlite3_stmt *stmt = NULL;
  gint rc = sqlite3_prepare_v2 (db, sql, -1, &stmt, NULL);
  g_assert_cmpint (rc, ==, SQLITE_OK);
  g_assert_cmpint (sqlite3_step (stmt), ==, SQLITE_ROW);
  gint value = sqlite3_column_int (stmt, 0);
  g_assert_cmpint (sqlite3_finalize (stmt), ==, SQLITE_OK);
  return value;
}

static void
save (Fixture     *f,
      sqlite3     *db,
      const gchar *current)
{
  g_autoptr (GError) error = NULL;
  g_assert_true (store_save (db, f->chats, f->deleted_ids, current,
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
}

static GPtrArray *
load (sqlite3     *db,
      const gchar *expected_id)
{
  g_autofree gchar *current = NULL;
  g_autofree gchar *model = NULL;
  g_autofree gchar *effort = NULL;
  g_autoptr (GError) error = NULL;
  GPtrArray *chats = store_load (db, &current, &model, &effort, &error);
  g_assert_no_error (error);
  g_assert_nonnull (chats);
  g_assert_cmpstr (current, ==, expected_id);
  if (expected_id != NULL)
    {
      g_assert_cmpstr (model, ==, "deepseek-flash");
      g_assert_cmpstr (effort, ==, "high");
    }
  return chats;
}

static void
roundtrip (Fixture      *f,
           gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) db = open_db (f);
  g_assert_cmpint (scalar_int (db, "PRAGMA user_version"), ==, 2);
  g_autoptr (GPtrArray) empty = load (db, NULL);
  g_assert_cmpuint (empty->len, ==, 0);
  GStatBuf st;
  g_assert_cmpint (g_stat (f->path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);

  Chat *chat = add_chat (f, "42");
  chat->pinned = TRUE;
  g_free (chat->draft);
  chat->draft = g_strdup ("  普通草稿\n ");
  chat->edit_from = 0;
  g_free (chat->edit_text);
  chat->edit_text = g_strdup ("编辑草稿");
  Message *q = add_message (chat, MESSAGE_ROLE_USER, "问题");
  q->latest_reminder = g_strdup ("2026-12-07,Monday,,App,English");
  Message *reply = add_message (chat, MESSAGE_ROLE_ASSISTANT, "答案");
  reply->reasoning = g_strdup ("已收到的推理");
  reply->duration = 1.5;
  reply->annotations = g_strdup ("[{\"type\":\"url_citation\"}]");
  reply->server_tool_calls = g_strdup ("[{\"type\":\"deepseek_web_search\"}]");
  reply->has_usage = TRUE;
  reply->usage.model = g_strdup ("deepseek-flash");
  reply->usage.prompt_tokens = 1200;
  reply->usage.cache_hit_tokens = 800;
  reply->usage.cache_miss_tokens = 400;
  reply->usage.completion_tokens = 300;
  reply->usage.reasoning_tokens = 100;
  add_message (chat, MESSAGE_ROLE_USER, "再问一个问题");
  chat->system_prompt = g_strdup ("自定义\n提示词");
  chat->summary = g_strdup ("Earlier context");
  chat->summary_until = 2;
  chat->summary_position = 3;
  chat->usage_model = g_strdup ("deepseek-flash");
  chat->prompt_tokens = 5000;

  Chat *archived = add_chat (f, "archived");
  add_message (archived, MESSAGE_ROLE_USER, "archived needle text");

  save (f, db, chat->id);
  g_assert_false (chat->dirty);
  g_clear_pointer (&db, sqlite3_close);
  db = open_db (f);

  g_autoptr (GPtrArray) restored = load (db, chat->id);
  g_assert_cmpuint (restored->len, ==, 2);
  const Chat *saved = g_ptr_array_index (restored, 0);
  Chat *other = g_ptr_array_index (restored, 1);
  g_assert_cmpstr (saved->title, ==, "");
  g_assert_cmpstr (saved->draft, ==, chat->draft);
  g_assert_cmpstr (saved->edit_text, ==, "编辑草稿");
  g_assert_cmpuint (saved->edit_from, ==, 0);
  g_assert_cmpstr (saved->system_prompt, ==, chat->system_prompt);
  g_assert_cmpstr (saved->summary, ==, chat->summary);
  g_assert_cmpuint (saved->summary_until, ==, 2);
  g_assert_cmpuint (saved->summary_position, ==, 3);
  g_assert_null (saved->usage_model);
  g_assert_cmpint (saved->prompt_tokens, ==, 0);
  g_assert_cmpint (saved->created, ==, chat->created);
  g_assert_true (saved->pinned);
  g_assert_false (saved->dirty);
  g_assert_true (saved->messages_loaded);
  g_assert_cmpuint (saved->messages->len, ==, 3);
  const Message *first = g_ptr_array_index (saved->messages, 0);
  g_assert_cmpint (first->role, ==, MESSAGE_ROLE_USER);
  g_assert_cmpstr (first->content, ==, "问题");
  g_assert_cmpstr (first->latest_reminder, ==,
                   "2026-12-07,Monday,,App,English");
  const Message *saved_reply = g_ptr_array_index (saved->messages, 1);
  g_assert_cmpint (saved_reply->role, ==, MESSAGE_ROLE_ASSISTANT);
  g_assert_cmpstr (saved_reply->reasoning, ==, "已收到的推理");
  g_assert_cmpfloat (saved_reply->duration, ==, 1.5);
  g_assert_cmpstr (saved_reply->annotations, ==,
                   "[{\"type\":\"url_citation\"}]");
  g_assert_cmpstr (saved_reply->server_tool_calls, ==,
                   "[{\"type\":\"deepseek_web_search\"}]");
  g_assert_true (saved_reply->has_usage);
  g_assert_cmpstr (saved_reply->usage.model, ==, "deepseek-flash");
  g_assert_cmpint (saved_reply->usage.prompt_tokens, ==, 1200);
  g_assert_cmpint (saved_reply->usage.reasoning_tokens, ==, 100);

  /* Non-active chat starts unloaded and searches directly in SQLite. */
  g_assert_false (other->messages_loaded);
  g_assert_null (other->messages);
  g_assert_cmpuint (other->message_count, ==, 1);
  g_autoptr (GRegex) re = g_regex_new ("needle", G_REGEX_CASELESS, 0, NULL);
  g_autofree gchar *hit = store_search_message (db, other->id, re);
  g_assert_cmpstr (hit, ==, "archived needle text");
  g_assert_false (other->messages_loaded);
  g_autoptr (GError) error = NULL;
  g_assert_true (store_load_messages (db, other, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (other->messages->len, ==, 1);
}

static void
incremental (Fixture      *f,
             gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) db = open_db (f);
  Chat *chat = add_chat (f, "first");
  add_chat (f, "untouched");
  save (f, db, chat->id);
  exec_sql (db, "CREATE TRIGGER protect_chat BEFORE UPDATE ON chats"
                " WHEN old.id = 'untouched' BEGIN"
                " SELECT RAISE(ABORT, 'unchanged chat written'); END");
  sqlite3_int64 changes = sqlite3_total_changes64 (db);
  save (f, db, chat->id);
  g_assert_cmpint (sqlite3_total_changes64 (db), ==, changes);
  g_free (chat->draft);
  chat->draft = g_strdup ("Changed draft");
  chat->dirty = TRUE;
  save (f, db, chat->id);
  g_assert_cmpint (sqlite3_total_changes64 (db), ==, changes + 1);
  g_autoptr (GPtrArray) restored = load (db, chat->id);
  g_assert_cmpuint (restored->len, ==, 2);
  Chat *saved = g_ptr_array_index (restored, 0);
  g_assert_cmpstr (saved->draft, ==, "Changed draft");
}

static void
incremental_messages_and_metadata (Fixture      *f,
                                   gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) db = store_open (f->path, &error);
  g_assert_no_error (error);

  Chat *chat = add_chat (f, "c1");
  add_message (chat, MESSAGE_ROLE_USER, "hello");
  add_message (chat, MESSAGE_ROLE_ASSISTANT, "world");
  g_assert_true (store_save (db, f->chats, f->deleted_ids, "c1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
  g_assert_true (chat->persisted);
  g_assert_false (chat->dirty);
  g_assert_cmpuint (chat->messages_dirty_from, ==, G_MAXUINT);

  /* Protect existing message rows 0..1 so any rewrite fails immediately. */
  exec_sql (db, "CREATE TRIGGER protect_msg_upd BEFORE UPDATE ON messages"
                " WHEN old.idx < 2 BEGIN"
                " SELECT RAISE(ABORT, 'untouched message updated'); END;"
                "CREATE TRIGGER protect_msg_del BEFORE DELETE ON messages"
                " WHEN old.idx < 2 BEGIN"
                " SELECT RAISE(ABORT, 'untouched message deleted'); END;");

  /* Metadata-only saves update chats without touching messages. */
  sqlite3_int64 before = sqlite3_total_changes64 (db);
  g_free (chat->draft);
  chat->draft = g_strdup ("typing...");
  g_free (chat->title);
  chat->title = g_strdup ("Renamed");
  chat->pinned = TRUE;
  chat->dirty = TRUE;
  g_assert_true (store_save (db, f->chats, f->deleted_ids, "c1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
  g_assert_cmpint (sqlite3_total_changes64 (db), ==, before + 1);

  /* Appending message #2 writes only 1 chat row + 1 new message row. */
  before = sqlite3_total_changes64 (db);
  add_message (chat, MESSAGE_ROLE_USER, "third message");
  g_assert_true (store_save (db, f->chats, f->deleted_ids, "c1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
  g_assert_cmpint (sqlite3_total_changes64 (db), ==, before + 2);

  /* Truncating message #2 deletes only idx >= 2 without touching 0..1. */
  g_ptr_array_remove_index (chat->messages, 2);
  chat_dirty_messages (chat, 2);
  g_assert_true (store_save (db, f->chats, f->deleted_ids, "c1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);

  g_autofree gchar *current_id = NULL;
  g_autofree gchar *model = NULL;
  g_autofree gchar *effort = NULL;
  g_autoptr (GPtrArray) loaded =
      store_load (db, &current_id, &model, &effort, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (loaded->len, ==, 1);
  Chat *reloaded = g_ptr_array_index (loaded, 0);
  g_assert_cmpstr (reloaded->draft, ==, "typing...");
  g_assert_cmpstr (reloaded->title, ==, "Renamed");
  g_assert_true (reloaded->pinned);
  g_assert_cmpuint (reloaded->messages->len, ==, 2);
}

static void
lazy_unload_reload (Fixture      *f,
                    gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) db = store_open (f->path, &error);
  g_assert_no_error (error);

  Chat *chat = add_chat (f, "lazy-1");
  add_message (chat, MESSAGE_ROLE_USER, "first question");
  add_message (chat, MESSAGE_ROLE_ASSISTANT, "first answer");
  /* Dirty messages must never be unloaded before commit. */
  chat_unload_messages (chat);
  g_assert_true (chat->messages_loaded);
  g_assert_nonnull (chat->messages);

  g_assert_true (store_save (db, f->chats, f->deleted_ids, "lazy-1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);

  chat_unload_messages (chat);
  g_assert_false (chat->messages_loaded);
  g_assert_null (chat->messages);
  g_assert_cmpuint (chat->message_count, ==, 2);

  /* Metadata save on an unloaded chat must preserve its stored messages. */
  g_free (chat->title);
  chat->title = g_strdup ("Unloaded Renamed");
  chat->dirty = TRUE;
  g_assert_true (store_save (db, f->chats, f->deleted_ids, "lazy-1",
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
  g_assert_false (chat->messages_loaded);

  g_assert_true (store_load_messages (db, chat, &error));
  g_assert_no_error (error);
  g_assert_true (chat->messages_loaded);
  g_assert_nonnull (chat->messages);
  g_assert_cmpuint (chat->messages->len, ==, 2);
}

static void
save_rollback (Fixture      *f,
               gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) db = open_db (f);
  add_chat (f, "old");
  save (f, db, "old");
  g_ptr_array_add (f->deleted_ids, g_strdup ("old"));
  g_ptr_array_remove_index (f->chats, 0);
  Chat *chat = add_chat (f, "new");
  exec_sql (db, "CREATE TRIGGER fail_delete BEFORE DELETE ON chats BEGIN"
                " SELECT RAISE(ABORT, 'injected delete failure'); END");
  g_autoptr (GError) error = NULL;
  g_assert_false (store_save (db, f->chats, f->deleted_ids, chat->id,
                              "deepseek-flash", "high", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_assert_true (chat->dirty);
  g_assert_cmpuint (f->deleted_ids->len, ==, 1);
  g_autoptr (GPtrArray) before = load (db, "old");
  g_assert_cmpuint (before->len, ==, 1);

  exec_sql (db, "DROP TRIGGER fail_delete");
  save (f, db, chat->id);
  g_assert_false (chat->dirty);
  g_assert_cmpuint (f->deleted_ids->len, ==, 0);
  g_autoptr (GPtrArray) after = load (db, chat->id);
  g_assert_cmpuint (after->len, ==, 1);
  Chat *saved = g_ptr_array_index (after, 0);
  g_assert_cmpstr (saved->id, ==, "new");
}

static void
upgrade_rollback (Fixture      *f,
                  gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) reader = open_raw (f);
  exec_sql (reader, "BEGIN; SELECT count(*) FROM sqlite_schema");
  /* The read lock lets schema init write but prevents its commit. */
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) failed = store_open (f->path, &error);
  g_assert_null (failed);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
  exec_sql (reader, "COMMIT");
  g_assert_cmpint (scalar_int (reader, "PRAGMA user_version"), ==, 0);
  g_assert_cmpint (scalar_int (reader, "SELECT count(*) FROM sqlite_schema"),
                   ==, 0);
  g_autoptr (sqlite3) opened = open_db (f);
  g_assert_cmpint (scalar_int (opened, "PRAGMA user_version"), ==, 2);
}

static void
create_v1_fixture (sqlite3 *raw)
{
  exec_sql (
      raw,
      "CREATE TABLE chats ("
      " id TEXT PRIMARY KEY NOT NULL CHECK (id <> ''),"
      " title TEXT NOT NULL,"
      " created INTEGER NOT NULL CHECK (created >= 0),"
      " pinned INTEGER NOT NULL CHECK (pinned IN (0, 1)),"
      " draft TEXT NOT NULL, draft_images TEXT,"
      " edit_from INTEGER, edit_text TEXT NOT NULL, edit_images TEXT,"
      " system_prompt TEXT, summary TEXT,"
      " summary_until INTEGER NOT NULL DEFAULT 0 CHECK (summary_until >= 0),"
      " summary_position INTEGER CHECK (summary_position > 0)"
      ") STRICT;"
      "CREATE TABLE messages ("
      " chat_id TEXT NOT NULL REFERENCES chats(id) ON DELETE CASCADE,"
      " idx INTEGER NOT NULL CHECK (idx >= 0),"
      " role TEXT NOT NULL CHECK (role IN ('user', 'assistant')),"
      " content TEXT NOT NULL,"
      " reasoning TEXT,"
      " duration REAL CHECK (duration IS NULL OR duration >= 0),"
      " latest_reminder TEXT,"
      " images TEXT,"
      " annotations TEXT,"
      " server_tool_calls TEXT,"
      " usage_model TEXT CHECK (usage_model IS NULL OR usage_model <> ''),"
      " usage_prompt INTEGER"
      "  CHECK (usage_prompt IS NULL OR usage_prompt >= 0),"
      " usage_cache_hit INTEGER"
      "  CHECK (usage_cache_hit IS NULL OR usage_cache_hit >= 0),"
      " usage_cache_miss INTEGER"
      "  CHECK (usage_cache_miss IS NULL OR usage_cache_miss >= 0),"
      " usage_completion INTEGER"
      "  CHECK (usage_completion IS NULL OR usage_completion >= 0),"
      " usage_reasoning INTEGER"
      "  CHECK (usage_reasoning IS NULL OR usage_reasoning >= 0),"
      " PRIMARY KEY (chat_id, idx)"
      ") STRICT;"
      "CREATE TABLE session_state ("
      " id INTEGER PRIMARY KEY CHECK (id = 1),"
      " current_id TEXT REFERENCES chats(id),"
      " model TEXT NOT NULL, effort TEXT NOT NULL"
      ") STRICT;"
      "CREATE TABLE usage_events ("
      " id INTEGER PRIMARY KEY AUTOINCREMENT,"
      " created INTEGER NOT NULL CHECK (created >= 0),"
      " chat_id TEXT,"
      " model TEXT NOT NULL CHECK (model <> ''),"
      " kind TEXT NOT NULL CHECK (kind IN ('chat', 'summary')),"
      " prompt_tokens INTEGER NOT NULL CHECK (prompt_tokens >= 0),"
      " cache_hit_tokens INTEGER NOT NULL CHECK (cache_hit_tokens >= 0),"
      " cache_miss_tokens INTEGER NOT NULL CHECK (cache_miss_tokens >= 0),"
      " completion_tokens INTEGER NOT NULL CHECK (completion_tokens >= 0),"
      " reasoning_tokens INTEGER NOT NULL CHECK (reasoning_tokens >= 0)"
      ") STRICT;"
      "INSERT INTO chats VALUES ('c1', 'v1', 1000, 0, '', NULL, NULL, '',"
      " NULL, NULL, NULL, 0, NULL);"
      "INSERT INTO messages VALUES ('c1', 0, 'user', 'hi', NULL, NULL, NULL,"
      " NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);"
      "INSERT INTO messages VALUES ('c1', 1, 'assistant', 'hello', NULL, NULL,"
      " NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);"
      "INSERT INTO session_state VALUES (1, 'c1', 'deepseek-flash', 'high');"
      "PRAGMA user_version = 1;");
}

static void
upgrade_v1_and_truncated (Fixture      *f,
                          gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) raw = open_raw (f);
  create_v1_fixture (raw);

  /* A read lock prevents commit so the v1 -> v2 upgrade must roll back. */
  exec_sql (raw, "BEGIN; SELECT count(*) FROM messages");
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) blocked = store_open (f->path, &error);
  g_assert_null (blocked);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_clear_error (&error);
  exec_sql (raw, "COMMIT");
  g_assert_cmpint (scalar_int (raw, "PRAGMA user_version"), ==, 1);

  g_autoptr (sqlite3) db = open_db (f);
  g_assert_cmpint (scalar_int (db, "PRAGMA user_version"), ==, 2);
  g_autoptr (GPtrArray) chats = load (db, "c1");
  g_assert_cmpuint (chats->len, ==, 1);
  Chat *chat = g_ptr_array_index (chats, 0);
  g_assert_cmpuint (chat->messages->len, ==, 2);
  Message *reply = g_ptr_array_index (chat->messages, 1);
  g_assert_cmpstr (reply->content, ==, "hello");
  g_assert_false (reply->truncated);

  reply->truncated = TRUE;
  chat_dirty_messages (chat, 1);
  g_assert_true (store_save (db, chats, f->deleted_ids, chat->id,
                             "deepseek-flash", "high", &error));
  g_assert_no_error (error);
  g_autoptr (GPtrArray) reloaded = load (db, "c1");
  Chat *saved = g_ptr_array_index (reloaded, 0);
  Message *saved_reply = g_ptr_array_index (saved->messages, 1);
  g_assert_true (saved_reply->truncated);
  g_autoptr (Message) copied = message_copy (saved_reply);
  g_assert_true (copied->truncated);

  /* User messages may never persist truncated = TRUE. */
  Message *user = g_ptr_array_index (saved->messages, 0);
  user->truncated = TRUE;
  chat_dirty_messages (saved, 0);
  g_assert_false (store_save (db, reloaded, f->deleted_ids, saved->id,
                              "deepseek-flash", "high", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

static void
usage_events (Fixture      *f,
              gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) db = open_db (f);
  Chat *first = add_chat (f, "c1");
  add_chat (f, "c2");
  save (f, db, first->id);

  const UsageRecord records[] = {
    { 1000, "c1", "deepseek-flash", "chat", 1000, 600, 400, 200, 50 },
    { 2000, "c1", "deepseek-flash", "summary", 500, 0, 500, 100, 0 },
    { 3000, "c2", "deepseek-v4-pro", "chat", 2000, 1500, 500, 400, 250 },
    { 4000, NULL, "deepseek-flash", "chat", 300, 100, 200, 50, 0 },
  };
  g_autoptr (GError) error = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (records); i++)
    {
      g_assert_true (store_record_usage (db, &records[i], &error));
      g_assert_no_error (error);
    }

  /* Reject invalid usage records. */
  UsageRecord bad_kind = records[0];
  bad_kind.kind = "other";
  g_assert_false (store_record_usage (db, &bad_kind, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);

  UsageRecord bad_tokens = records[0];
  bad_tokens.prompt_tokens = -1;
  g_assert_false (store_record_usage (db, &bad_tokens, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);

  /* Global all-time query with model breakdown. */
  UsageSummary totals = { 0 };
  g_autoptr (GPtrArray) models = NULL;
  g_assert_true (store_query_usage (db, 0, NULL, &totals, &models, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 4);
  g_assert_cmpint (totals.chat_requests, ==, 3);
  g_assert_cmpint (totals.summary_requests, ==, 1);
  g_assert_cmpint (totals.prompt_tokens, ==, 3800);
  g_assert_cmpint (totals.cache_hit_tokens, ==, 2200);
  g_assert_cmpint (totals.cache_miss_tokens, ==, 1600);
  g_assert_cmpint (totals.completion_tokens, ==, 750);
  g_assert_cmpint (totals.reasoning_tokens, ==, 300);
  g_assert_nonnull (models);
  g_assert_cmpuint (models->len, ==, 2);
  const ModelUsage *top = g_ptr_array_index (models, 0);
  const ModelUsage *second = g_ptr_array_index (models, 1);
  g_assert_cmpstr (top->model, ==, "deepseek-v4-pro");
  g_assert_cmpint (top->totals.prompt_tokens + top->totals.completion_tokens,
                   ==, 2400);
  g_assert_cmpstr (second->model, ==, "deepseek-flash");
  g_assert_cmpint (second->totals.requests, ==, 3);
  g_assert_cmpint (second->totals.summary_requests, ==, 1);

  /* Time-range query. */
  g_clear_pointer (&models, g_ptr_array_unref);
  g_assert_true (store_query_usage (db, 2500, NULL, &totals, &models, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 2);
  g_assert_cmpint (totals.prompt_tokens, ==, 2300);
  g_assert_cmpint (totals.completion_tokens, ==, 450);

  /* Per-conversation query includes both chat and summary events. */
  g_assert_true (store_query_usage (db, 0, "c1", &totals, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 2);
  g_assert_cmpint (totals.chat_requests, ==, 1);
  g_assert_cmpint (totals.summary_requests, ==, 1);
  g_assert_cmpint (totals.prompt_tokens, ==, 1500);
  g_assert_cmpint (totals.completion_tokens, ==, 300);

  /* Deleting a conversation preserves its historical usage events. */
  g_ptr_array_add (f->deleted_ids, g_strdup ("c1"));
  g_ptr_array_remove_index (f->chats, 0);
  save (f, db, "c2");
  g_assert_true (store_query_usage (db, 0, NULL, &totals, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 4);

  /* Clearing usage removes all events while keeping conversations intact. */
  g_assert_true (store_clear_usage (db, &error));
  g_assert_no_error (error);
  g_assert_true (store_query_usage (db, 0, NULL, &totals, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 0);
  g_autoptr (GPtrArray) restored = load (db, "c2");
  g_assert_cmpuint (restored->len, ==, 1);
}

static void
unsupported_schema (Fixture      *f,
                    gconstpointer data)
{
  gboolean newer = data != NULL;
  g_autoptr (sqlite3) raw = open_raw (f);
  exec_sql (raw, "CREATE TABLE contents (value INTEGER);"
                 " INSERT INTO contents VALUES (98)");
  if (newer)
    exec_sql (raw, "PRAGMA user_version = 3");
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) db = store_open (f->path, &error);
  g_assert_null (db);
  gint code = newer ? G_IO_ERROR_NOT_SUPPORTED : G_IO_ERROR_INVALID_DATA;
  g_assert_error (error, G_IO_ERROR, code);
  g_assert_cmpint (scalar_int (raw, "PRAGMA user_version"), ==, newer ? 3 : 0);
  g_assert_cmpint (scalar_int (raw, "SELECT value FROM contents"), ==, 98);
  g_assert_cmpint (scalar_int (raw, "SELECT count(*) FROM sqlite_schema"),
                   ==, 1);
}

static void
invalid_row (Fixture      *f,
             gconstpointer data)
{
  g_autoptr (sqlite3) db = open_db (f);
  Chat *chat = add_chat (f, "42");
  add_message (chat, MESSAGE_ROLE_USER, "Question");
  add_message (chat, MESSAGE_ROLE_ASSISTANT, "Answer");
  save (f, db, chat->id);
  exec_sql (db, data);
  g_autofree gchar *current = NULL;
  g_autofree gchar *model = NULL;
  g_autofree gchar *effort = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chats =
      store_load (db, &current, &model, &effort, &error);
  g_assert_null (chats);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_assert_null (current);
  g_assert_null (model);
  g_assert_null (effort);
}

static void
session_lock (Fixture      *f,
              gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (GError) error = NULL;
  gint first = store_lock (f->path, &error);
  g_assert_no_error (error);
  g_assert_cmpint (first, >=, 0);
  g_assert_cmpint (store_lock (f->path, &error), ==, -1);
  g_assert_nonnull (error);
  close (first);
  g_clear_error (&error);
  gint second = store_lock (f->path, &error);
  g_assert_no_error (error);
  g_assert_cmpint (second, >=, 0);
  close (second);
  g_autofree gchar *path = g_strconcat (f->path, ".lock", NULL);
  g_assert_cmpint (g_unlink (path), ==, 0);
}

static gchar *
image_file (const gchar *dir)
{
  g_autofree gchar *id = g_uuid_string_random ();
  g_autofree gchar *path = g_build_filename (dir, id, NULL);
  g_assert_true (g_file_set_contents (path, "image", -1, NULL));
  return g_steal_pointer (&path);
}

static void
image_storage (Fixture      *f,
               gconstpointer data G_GNUC_UNUSED)
{
  g_autofree gchar *dir = store_image_dir (f->path);
  g_assert_cmpint (g_mkdir (dir, 0700), ==, 0);
  g_autofree gchar *draft = image_file (dir);
  g_autofree gchar *edit = image_file (dir);
  g_autofree gchar *sent = image_file (dir);
  g_autofree gchar *other = image_file (dir);
  g_autofree gchar *orphan = image_file (dir);
  g_autoptr (sqlite3) db = open_db (f);
  g_autoptr (GPtrArray) initial = load (db, NULL);
  g_assert_cmpuint (initial->len, ==, 0);

  Chat *chat = add_chat (f, "42");
  Message *msg = add_message (chat, MESSAGE_ROLE_USER, "");
  g_autofree gchar *draft_id = g_path_get_basename (draft);
  g_autofree gchar *edit_id = g_path_get_basename (edit);
  g_autofree gchar *sent_id = g_path_get_basename (sent);
  g_autofree gchar *other_id = g_path_get_basename (other);
  chat->draft_images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (chat->draft_images, g_strdup (draft_id));
  chat->edit_from = 0;
  chat->edit_images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (chat->edit_images, g_strdup (edit_id));
  msg->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (msg->images, g_strdup (sent_id));
  g_ptr_array_add (msg->images, g_strdup (other_id));
  save (f, db, chat->id);

  g_autoptr (GPtrArray) restored = load (db, chat->id);
  const Chat *saved = g_ptr_array_index (restored, 0);
  const Message *message = g_ptr_array_index (saved->messages, 0);
  g_assert_nonnull (message->images);
  g_assert_cmpstr (g_ptr_array_index (message->images, 0), ==, sent_id);
  g_assert_cmpstr (g_ptr_array_index (message->images, 1), ==, other_id);
  store_cleanup_images (db, f->path);
  g_assert_false (g_file_test (orphan, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (draft, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (edit, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (sent, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (other, G_FILE_TEST_EXISTS));

  g_ptr_array_add (f->deleted_ids, g_strdup (chat->id));
  g_ptr_array_set_size (f->chats, 0);
  save (f, db, NULL);
  g_autoptr (GPtrArray) empty = load (db, NULL);
  g_assert_cmpuint (empty->len, ==, 0);
  store_cleanup_images (db, f->path);
  g_assert_cmpint (g_rmdir (dir), ==, 0);
}

static void
assert_storage_paths (const gchar *data_dir,
                      const gchar *config_dir)
{
  g_autofree gchar *session = store_session_path ();
  g_autofree gchar *config = store_config_path ();
  g_autofree gchar *expected_session =
      g_build_filename (data_dir, "gchat", "session.db", NULL);
  g_autofree gchar *expected_config =
      g_build_filename (config_dir, "gchat", "config.json", NULL);

  g_assert_cmpstr (session, ==, expected_session);
  g_assert_cmpstr (config, ==, expected_config);
}

static void
storage_paths (void)
{
  g_autofree gchar *host_data =
      g_build_filename (g_get_tmp_dir (), "gchat-host-data", NULL);
  g_autofree gchar *host_config =
      g_build_filename (g_get_tmp_dir (), "gchat-host-config", NULL);
  g_autofree gchar *default_data =
      g_build_filename (g_get_home_dir (), ".local", "share", NULL);
  g_autofree gchar *default_config =
      g_build_filename (g_get_home_dir (), ".config", NULL);

  g_setenv ("HOST_XDG_DATA_HOME", host_data, TRUE);
  g_setenv ("HOST_XDG_CONFIG_HOME", host_config, TRUE);
  assert_storage_paths (g_get_user_data_dir (), g_get_user_config_dir ());

  g_setenv ("FLATPAK_ID", GCHAT_APPLICATION_ID, TRUE);
  assert_storage_paths (host_data, host_config);

  g_unsetenv ("HOST_XDG_DATA_HOME");
  g_setenv ("HOST_XDG_CONFIG_HOME", "relative", TRUE);
  assert_storage_paths (default_data, default_config);

  g_unsetenv ("FLATPAK_ID");
  g_unsetenv ("HOST_XDG_CONFIG_HOME");
}

static void
invalid_config (gconstpointer data)
{
  g_autofree gchar *dir =
      g_build_filename (g_get_user_config_dir (), "gchat", NULL);
  g_autofree gchar *path = g_build_filename (dir, "config.json", NULL);
  g_assert_cmpint (g_mkdir (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (path, data, -1, NULL));
  g_autofree gchar *value = config_get ("api_key");
  g_assert_null (value);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "cannot write *");
  g_assert_false (config_set ("theme", "dark"));
  g_test_assert_expected_messages ();
  g_autofree gchar *primary = NULL;
  g_assert_true (g_file_get_contents (path, &primary, NULL, NULL));
  g_assert_cmpstr (primary, ==, data);
  g_unlink (path);
  g_rmdir (dir);
}

static void
config_roundtrip (void)
{
  g_assert_true (config_set ("api_key", "first-key"));
  g_assert_true (config_set ("theme", "dark"));
  g_assert_true (config_set ("api_key", "second-key"));
  g_assert_true (config_set ("message_font", "苹方-简"));
  g_assert_true (config_set ("message_font_size", "15.5"));
  g_assert_true (config_set ("code_font", "Monospace"));
  g_assert_true (config_set ("code_font_size", "12.5"));
  g_autofree gchar *message_font = config_get ("message_font");
  g_autofree gchar *message_size = config_get ("message_font_size");
  g_autofree gchar *code_font = config_get ("code_font");
  g_autofree gchar *code_size = config_get ("code_font_size");
  g_assert_cmpstr (message_font, ==, "苹方-简");
  g_assert_cmpstr (message_size, ==, "15.5");
  g_assert_cmpstr (code_font, ==, "Monospace");
  g_assert_cmpstr (code_size, ==, "12.5");
  g_autofree gchar *key = config_get ("api_key");
  g_autofree gchar *theme = config_get ("theme");
  g_assert_cmpstr (key, ==, "second-key");
  g_assert_cmpstr (theme, ==, "dark");
  g_autofree gchar *dir =
      g_build_filename (g_get_user_config_dir (), "gchat", NULL);
  g_autofree gchar *path = g_build_filename (dir, "config.json", NULL);
  g_autofree gchar *bak = g_strconcat (path, ".bak", NULL);
  g_assert_false (g_file_test (bak, G_FILE_TEST_EXISTS));
  GStatBuf st;
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
  g_unlink (path);
  g_rmdir (dir);
}

static void
config_cache_same_second (void)
{
  g_assert_true (config_set ("theme", "dark"));
  g_autofree gchar *first = config_get ("theme");
  g_assert_cmpstr (first, ==, "dark");

  g_autofree gchar *path = store_config_path ();
  g_autofree gchar *contents = NULL;
  gsize len = 0;
  g_assert_true (g_file_get_contents (path, &contents, &len, NULL));
  gchar *pos = strstr (contents, "dark");
  g_assert_nonnull (pos);
  memcpy (pos, "auto", 4);

  /* Atomic external replacement with identical byte length in same second. */
  g_autofree gchar *tmp = g_strconcat (path, ".ext", NULL);
  g_assert_true (g_file_set_contents (tmp, contents, (gssize) len, NULL));
  g_assert_cmpint (g_rename (tmp, path), ==, 0);

  g_autofree gchar *second = config_get ("theme");
  g_assert_cmpstr (second, ==, "auto");

  g_autofree gchar *dir = g_path_get_dirname (path);
  g_unlink (path);
  g_rmdir (dir);
}

static void
invalid_usage_save (Fixture      *f,
                    gconstpointer data G_GNUC_UNUSED)
{
  g_autoptr (sqlite3) db = open_db (f);
  Chat *chat = add_chat (f, "u1");
  Message *reply = add_message (chat, MESSAGE_ROLE_ASSISTANT, "answer");
  reply->has_usage = TRUE;
  reply->usage.model = NULL;

  g_autoptr (GError) error = NULL;
  g_assert_false (store_save (db, f->chats, f->deleted_ids, chat->id,
                              "deepseek-chat", "none", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);

  reply->has_usage = FALSE;
  Message *user = add_message (chat, MESSAGE_ROLE_USER, "question");
  user->has_usage = TRUE;
  user->usage.model = g_strdup ("deepseek-chat");
  g_assert_false (store_save (db, f->chats, f->deleted_ids, chat->id,
                              "deepseek-chat", "none", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

int
main (int    argc,
      char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_autofree gchar *config_dir =
      g_dir_make_tmp ("gchat-config-test-XXXXXX", NULL);
  g_assert_nonnull (config_dir);
  g_unsetenv ("FLATPAK_ID");
  g_setenv ("XDG_CONFIG_HOME", config_dir, TRUE);
  i18n_init (NULL);
  g_test_add_func ("/store/paths", storage_paths);
  g_test_add ("/store/roundtrip", Fixture, NULL, setup, roundtrip, teardown);
  g_test_add ("/store/incremental", Fixture, NULL, setup, incremental,
              teardown);
  g_test_add ("/store/incremental-messages", Fixture, NULL, setup,
              incremental_messages_and_metadata, teardown);
  g_test_add ("/store/lazy-unload-reload", Fixture, NULL, setup,
              lazy_unload_reload, teardown);
  g_test_add ("/store/save-rollback", Fixture, NULL, setup, save_rollback,
              teardown);
  g_test_add ("/store/upgrade-rollback", Fixture, NULL, setup, upgrade_rollback,
              teardown);
  g_test_add ("/store/upgrade-v1-and-truncated", Fixture, NULL, setup,
              upgrade_v1_and_truncated, teardown);
  g_test_add ("/store/usage-events", Fixture, NULL, setup, usage_events,
              teardown);
  g_test_add ("/store/invalid-usage-save", Fixture, NULL, setup,
              invalid_usage_save, teardown);
  g_test_add ("/store/images", Fixture, NULL, setup, image_storage, teardown);
  g_test_add ("/store/lock", Fixture, NULL, setup, session_lock, teardown);
  g_test_add ("/store/unversioned", Fixture, NULL, setup, unsupported_schema,
              teardown);
  g_test_add ("/store/newer", Fixture, GINT_TO_POINTER (1), setup,
              unsupported_schema, teardown);
  static const gchar *invalid[] = {
    "UPDATE messages SET images = '[\"../outside\"]' WHERE idx = 0",
    "UPDATE messages SET annotations = '{ broken' WHERE idx = 1",
    "UPDATE messages SET server_tool_calls = '{}' WHERE idx = 1",
    "UPDATE messages SET usage_model = 'm', usage_prompt = 1,"
    " usage_cache_hit = 0, usage_cache_miss = 1, usage_completion = 1,"
    " usage_reasoning = 0 WHERE idx = 0",
    "UPDATE messages SET usage_model = 'm', usage_prompt = 1 WHERE idx = 1",
    "UPDATE messages SET truncated = 1 WHERE idx = 0",
    "UPDATE messages SET idx = 2 WHERE idx = 1",
    "UPDATE chats SET draft_images = '[\"../outside\"]'",
    "UPDATE chats SET edit_from = 1",
    "UPDATE chats SET edit_images = '[1]'",
    "UPDATE chats SET summary_until = 1",
    "UPDATE chats SET summary = 'unbound'",
    "UPDATE chats SET summary = 'out of bounds', summary_until = 99",
    "UPDATE chats SET summary_position = 1",
    "UPDATE chats SET summary = 'missing position', summary_until = 1",
    "UPDATE chats SET summary = 'valid', summary_until = 1,"
    " summary_position = 99",
    "UPDATE chats SET summary = 'valid', summary_until = 2,"
    " summary_position = 1",
    "UPDATE session_state SET current_id = NULL",
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autofree gchar *name = g_strdup_printf ("/store/invalid/%u", i);
      g_test_add (name, Fixture, invalid[i], setup, invalid_row, teardown);
    }
  static const gchar *configs[] = { "{ broken", "[]", "null",
                                    "{\"api_key\":42}", "{\"api_key\":null}" };
  for (guint i = 0; i < G_N_ELEMENTS (configs); i++)
    {
      g_autofree gchar *name = g_strdup_printf ("/config/invalid/%u", i);
      g_test_add_data_func (name, configs[i], invalid_config);
    }
  g_test_add_func ("/config/roundtrip-no-backup", config_roundtrip);
  g_test_add_func ("/config/cache-same-second", config_cache_same_second);
  int status = g_test_run ();
  g_rmdir (config_dir);
  return status;
}
