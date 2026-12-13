/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "store.h"

#include "i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <sys/file.h>
#include <unistd.h>

void
model_usage_free (ModelUsage *usage)
{
  if (usage == NULL)
    return;
  g_free (usage->model);
  g_free (usage);
}

static void
message_clear (gpointer data)
{
  Message *msg = data;
  g_free (msg->content);
  g_free (msg->reasoning);
  g_free (msg->latest_reminder);
  g_clear_pointer (&msg->images, g_ptr_array_unref);
  g_free (msg->annotations);
  g_free (msg->server_tool_calls);
  g_free (msg->usage.model);
}

Message *
message_new (MessageRole  role,
             const gchar *content)
{
  Message *msg = g_atomic_rc_box_new0 (Message);
  msg->role = role;
  msg->content = g_strdup (content != NULL ? content : "");
  return msg;
}

Message *
message_ref (Message *msg)
{
  return msg != NULL ? g_atomic_rc_box_acquire (msg) : NULL;
}

void
message_unref (Message *msg)
{
  if (msg != NULL)
    g_atomic_rc_box_release_full (msg, message_clear);
}

GPtrArray *
image_list_copy (GPtrArray *images)
{
  if (images == NULL || images->len == 0)
    return NULL;
  GPtrArray *copy = g_ptr_array_new_full (images->len, g_free);
  for (guint i = 0; i < images->len; i++)
    g_ptr_array_add (copy, g_strdup (g_ptr_array_index (images, i)));
  return copy;
}

Message *
message_copy (const Message *msg)
{
  if (msg == NULL)
    return NULL;
  Message *copy = message_new (msg->role, msg->content);
  copy->reasoning = g_strdup (msg->reasoning);
  copy->duration = msg->duration;
  copy->latest_reminder = g_strdup (msg->latest_reminder);
  copy->images = image_list_copy (msg->images);
  copy->annotations = g_strdup (msg->annotations);
  copy->server_tool_calls = g_strdup (msg->server_tool_calls);
  copy->truncated = msg->truncated;
  copy->interrupted = msg->interrupted;
  copy->has_usage = msg->has_usage;
  if (msg->has_usage)
    {
      copy->usage = msg->usage;
      copy->usage.model = g_strdup (msg->usage.model);
    }
  return copy;
}

const gchar *
message_role_name (MessageRole role)
{
  return role == MESSAGE_ROLE_USER ? "user" : "assistant";
}

Chat *
chat_new (const gchar *id,
          const gchar *title)
{
  g_autoptr (Chat) chat = g_new0 (Chat, 1);
  chat->id = g_strdup (id);
  chat->title = g_strdup (title);
  chat->draft = g_strdup ("");
  chat->edit_text = g_strdup ("");
  chat->edit_from = G_MAXUINT;
  chat->dirty = TRUE;
  chat->messages_dirty_from = 0;
  chat->messages_loaded = TRUE;
  chat->created = g_get_real_time () / 1000;
  chat->messages =
      g_ptr_array_new_with_free_func ((GDestroyNotify) message_unref);
  return g_steal_pointer (&chat);
}

Chat *
chat_new_empty (void)
{
  g_autofree gchar *id = g_uuid_string_random ();
  return chat_new (id, "");
}

void
chat_dirty_messages (Chat  *chat,
                     guint  from)
{
  if (chat == NULL)
    return;
  if (from < chat->messages_dirty_from)
    chat->messages_dirty_from = from;
  chat->dirty = TRUE;
}

void
chat_unload_messages (Chat *chat)
{
  if (chat == NULL || !chat->messages_loaded || !chat->persisted ||
      chat->messages_dirty_from != G_MAXUINT)
    {
      return;
    }
  chat->message_count = chat->messages != NULL ? chat->messages->len : 0;
  g_clear_pointer (&chat->messages, g_ptr_array_unref);
  chat->messages_loaded = FALSE;
}

void
chat_free (Chat *chat)
{
  if (chat == NULL)
    return;
  g_free (chat->id);
  g_free (chat->title);
  g_free (chat->draft);
  g_free (chat->edit_text);
  g_free (chat->system_prompt);
  g_free (chat->summary);
  g_free (chat->usage_model);
  g_clear_pointer (&chat->draft_images, g_ptr_array_unref);
  g_clear_pointer (&chat->edit_images, g_ptr_array_unref);
  g_clear_pointer (&chat->messages, g_ptr_array_unref);
  g_free (chat);
}

static gchar *
store_user_path (const gchar *xdg_dir,
                 const gchar *host_env,
                 const gchar *home_subdir,
                 const gchar *filename)
{
  /* Flatpak replaces the normal XDG paths with sandbox-private paths. */
  if (g_strcmp0 (g_getenv ("FLATPAK_ID"), GCHAT_APPLICATION_ID) == 0)
    {
      const gchar *host_dir = g_getenv (host_env);
      if (host_dir != NULL && g_path_is_absolute (host_dir))
        {
          xdg_dir = host_dir;
        }
      else
        {
          return g_build_filename (g_get_home_dir (), home_subdir, "gchat",
                                   filename, NULL);
        }
    }

  return g_build_filename (xdg_dir, "gchat", filename, NULL);
}

gchar *
store_session_path (void)
{
  return store_user_path (g_get_user_data_dir (), "HOST_XDG_DATA_HOME",
                          ".local/share", "session.db");
}

gint
store_lock (const gchar *path,
            GError     **error)
{
  g_autofree gchar *dir = g_path_get_dirname (path);
  gint fd = -1;
  gint saved_errno = 0;
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      saved_errno = errno;
    }
  else
    {
      g_autofree gchar *lock = g_strconcat (path, ".lock", NULL);
      fd = g_open (lock, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
      if (fd < 0)
        {
          saved_errno = errno;
        }
      else if (flock (fd, LOCK_EX | LOCK_NB) != 0)
        {
          saved_errno = errno;
          close (fd);
          fd = -1;
        }
    }
  if (fd < 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   _ ("Cannot lock conversation file %s: %s"), path,
                   g_strerror (saved_errno));
    }
  return fd;
}

gchar *
store_config_path (void)
{
  return store_user_path (g_get_user_config_dir (), "HOST_XDG_CONFIG_HOME",
                          ".config", "config.json");
}

gchar *
store_image_dir (const gchar *path)
{
  g_autofree gchar *dir = g_path_get_dirname (path);
  return g_build_filename (dir, "attachments", NULL);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (sqlite3_stmt, sqlite3_finalize)

static gboolean
db_error (sqlite3 *db,
          gint     rc,
          GError **error)
{
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       db != NULL ? sqlite3_errmsg (db) : sqlite3_errstr (rc));
  return FALSE;
}

static gboolean
db_exec (sqlite3     *db,
         const gchar *sql,
         GError     **error)
{
  gint rc = sqlite3_exec (db, sql, NULL, NULL, NULL);
  return rc == SQLITE_OK || db_error (db, rc, error);
}

static sqlite3_stmt *
db_prepare (sqlite3     *db,
            const gchar *sql,
            GError     **error)
{
  sqlite3_stmt *stmt = NULL;
  gint rc = sqlite3_prepare_v2 (db, sql, -1, &stmt, NULL);
  if (rc != SQLITE_OK)
    db_error (db, rc, error);
  return stmt;
}

static gboolean
db_read_int (sqlite3     *db,
             const gchar *sql,
             gint        *value,
             GError     **error)
{
  g_autoptr (sqlite3_stmt) stmt = db_prepare (db, sql, error);
  if (stmt == NULL)
    return FALSE;
  gint rc = sqlite3_step (stmt);
  if (rc != SQLITE_ROW)
    return db_error (db, rc, error);
  *value = sqlite3_column_int (stmt, 0);
  return TRUE;
}

static gboolean
db_finish (sqlite3  *db,
           gboolean  ok,
           GError  **error)
{
  if (ok && db_exec (db, "COMMIT", error))
    return TRUE;
  if (!sqlite3_get_autocommit (db))
    sqlite3_exec (db, "ROLLBACK", NULL, NULL, NULL);
  return FALSE;
}

#define SCHEMA_VERSION 1

static gboolean
ensure_schema (sqlite3 *db,
               GError **error)
{
  gint version;
  if (!db_read_int (db, "PRAGMA user_version", &version, error))
    return FALSE;
  if (version == SCHEMA_VERSION)
    return TRUE;
  if (version != 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _ ("Unsupported conversation database version %d "
                      "(maximum supported: %d)"),
                   version, SCHEMA_VERSION);
      return FALSE;
    }

  gint occupied;
  if (!db_read_int (db,
                    "SELECT EXISTS(SELECT 1 FROM sqlite_schema"
                    " WHERE name NOT GLOB 'sqlite_*')",
                    &occupied, error))
    {
      return FALSE;
    }
  if (occupied != 0)
    {
      g_set_error_literal (
          error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
          _ ("Unversioned conversation database is not empty"));
      return FALSE;
    }

  return db_exec (
      db,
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
      " truncated INTEGER NOT NULL DEFAULT 0 CHECK (truncated IN (0, 1)),"
      " interrupted INTEGER NOT NULL DEFAULT 0 CHECK (interrupted IN (0, 1)),"
      " PRIMARY KEY (chat_id, idx)"
      ") STRICT;"
      "CREATE TABLE session_state ("
      " id INTEGER PRIMARY KEY CHECK (id = 1),"
      " current_id TEXT REFERENCES chats(id),"
      " model TEXT NOT NULL, effort TEXT NOT NULL"
      ") STRICT;"
      "INSERT INTO session_state VALUES (1, NULL, '', '');"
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
      "CREATE INDEX usage_events_created ON usage_events (created);"
      "CREATE INDEX usage_events_chat_id ON usage_events (chat_id);"
      "PRAGMA user_version = " G_STRINGIFY (SCHEMA_VERSION),
      error);
}

sqlite3 *
store_open (const gchar *path,
            GError     **error)
{
  g_autoptr (sqlite3) db = NULL;
  g_autofree gchar *dir = g_path_get_dirname (path);
  if (g_mkdir_with_parents (dir, 0700) != 0)
    goto file_error;
  /* SQLite inherits the database mode for its rollback journal. */
  gint fd = g_open (path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
  if (fd >= 0)
    close (fd);
  else if (errno != EEXIST)
    goto file_error;

  gint rc = sqlite3_open_v2 (path, &db, SQLITE_OPEN_READWRITE, NULL);
  if (rc != SQLITE_OK)
    {
      db_error (db, rc, error);
      return NULL;
    }
  if (!db_exec (db, "PRAGMA foreign_keys = ON; BEGIN IMMEDIATE", error) ||
      !db_finish (db, ensure_schema (db, error), error))
    {
      return NULL;
    }
  return g_steal_pointer (&db);

file_error:
  g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
               "%s: %s", path, g_strerror (errno));
  return NULL;
}

sqlite3 *
store_open_reader (const gchar *path,
                   GError     **error)
{
  g_autoptr (sqlite3) db = NULL;
#ifdef __APPLE__
  /* With a read-only descriptor holding a shared lock, macOS SQLite can
     fail the writer's BEGIN IMMEDIATE with SQLITE_IOERR_LOCK (EBADF).
     Restrict the connection at the SQL level instead. */
  gint flags = SQLITE_OPEN_READWRITE;
#else
  gint flags = SQLITE_OPEN_READONLY;
#endif
  gint rc = sqlite3_open_v2 (path, &db, flags, NULL);
  if (rc != SQLITE_OK)
    {
      db_error (db, rc, error);
      return NULL;
    }
#ifdef __APPLE__
  if (!db_exec (db, "PRAGMA query_only = ON", error))
    return NULL;
#endif
  return g_steal_pointer (&db);
}

static gboolean
invalid_data (GError **error)
{
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                       _ ("Invalid conversation database data"));
  return FALSE;
}

static gboolean
string_node_valid (JsonNode *node)
{
  return node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
         json_node_get_value_type (node) == G_TYPE_STRING;
}

static gboolean
string_member_valid (JsonObject  *obj,
                     const gchar *name)
{
  return string_node_valid (json_object_get_member (obj, name));
}

/* Return borrowed text, or NULL for a value that is not valid UTF-8 text. */
static const gchar *
column_text (sqlite3_stmt *stmt,
             gint          column)
{
  if (sqlite3_column_type (stmt, column) != SQLITE_TEXT)
    return NULL;
  const gchar *text = (const gchar *) sqlite3_column_text (stmt, column);
  gint length = sqlite3_column_bytes (stmt, column);
  return text != NULL && g_utf8_validate (text, length, NULL) ? text : NULL;
}

static gboolean
read_optional_text (sqlite3_stmt  *stmt,
                    gint           column,
                    gchar        **out)
{
  if (sqlite3_column_type (stmt, column) == SQLITE_NULL)
    {
      *out = NULL;
      return TRUE;
    }
  const gchar *text = column_text (stmt, column);
  if (text == NULL)
    return FALSE;
  *out = g_strdup (text);
  return TRUE;
}

static gboolean
json_array_text_valid (const gchar *text)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, text, -1, NULL))
    return FALSE;
  JsonNode *root = json_parser_get_root (parser);
  return root != NULL && JSON_NODE_HOLDS_ARRAY (root);
}

static GPtrArray *
parse_image_list (const gchar *text)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, text, -1, NULL))
    return NULL;
  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    return NULL;
  JsonArray *array = json_node_get_array (root);
  guint count = json_array_get_length (array);
  if (count == 0)
    return NULL;
  g_autoptr (GPtrArray) list = g_ptr_array_new_full (count, g_free);
  for (guint i = 0; i < count; i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      if (!string_node_valid (node))
        return NULL;
      const gchar *id = json_node_get_string (node);
      if (!g_uuid_string_is_valid (id))
        return NULL;
      g_ptr_array_add (list, g_strdup (id));
    }
  return g_steal_pointer (&list);
}

static gboolean
read_images (sqlite3_stmt  *stmt,
             gint           column,
             GPtrArray    **images)
{
  if (sqlite3_column_type (stmt, column) == SQLITE_NULL)
    return TRUE;
  const gchar *text = column_text (stmt, column);
  if (text == NULL)
    return FALSE;
  *images = parse_image_list (text);
  return *images != NULL;
}

static gboolean
message_is_user (sqlite3     *db,
                 const gchar *chat_id,
                 gint64       index)
{
  g_autoptr (sqlite3_stmt) stmt = db_prepare (
      db, "SELECT role FROM messages WHERE chat_id = ? AND idx = ?", NULL);
  if (stmt == NULL ||
      sqlite3_bind_text (stmt, 1, chat_id, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_int64 (stmt, 2, index) != SQLITE_OK)
    {
      return FALSE;
    }
  if (sqlite3_step (stmt) != SQLITE_ROW)
    return FALSE;
  const gchar *role = column_text (stmt, 0);
  return role != NULL && g_str_equal (role, "user");
}

static Chat *
read_chat (sqlite3      *db,
           sqlite3_stmt *stmt)
{
  const gchar *id = column_text (stmt, 0);
  const gchar *title = column_text (stmt, 1);
  const gchar *draft = column_text (stmt, 4);
  const gchar *edit_text = column_text (stmt, 7);
  if (id == NULL || !*id || title == NULL || draft == NULL ||
      edit_text == NULL || sqlite3_column_type (stmt, 2) != SQLITE_INTEGER ||
      sqlite3_column_type (stmt, 3) != SQLITE_INTEGER ||
      sqlite3_column_type (stmt, 13) != SQLITE_INTEGER)
    {
      return NULL;
    }
  gint64 created = sqlite3_column_int64 (stmt, 2);
  gint64 pinned = sqlite3_column_int64 (stmt, 3);
  gint64 count = sqlite3_column_int64 (stmt, 13);
  if (created < 0 || (pinned != 0 && pinned != 1) || count < 0)
    return NULL;

  const gchar *prompt = column_text (stmt, 9);
  const gchar *summary = column_text (stmt, 10);
  gint64 summary_until = sqlite3_column_int64 (stmt, 11);
  guint message_count = (guint) count;
  if ((prompt == NULL && sqlite3_column_type (stmt, 9) != SQLITE_NULL) ||
      (summary == NULL && sqlite3_column_type (stmt, 10) != SQLITE_NULL) ||
      sqlite3_column_type (stmt, 11) != SQLITE_INTEGER ||
      summary_until < 0 || summary_until > message_count ||
      (summary == NULL ? summary_until != 0 : !*summary || summary_until == 0))
    {
      return NULL;
    }
  gint position_type = sqlite3_column_type (stmt, 12);
  gint64 position = sqlite3_column_int64 (stmt, 12);
  gint expected_type = summary == NULL ? SQLITE_NULL : SQLITE_INTEGER;
  if (position_type != expected_type || position < summary_until ||
      position > message_count)
    {
      return NULL;
    }

  g_autoptr (Chat) chat = chat_new (id, title);
  if (!read_images (stmt, 5, &chat->draft_images) ||
      !read_images (stmt, 8, &chat->edit_images))
    {
      return NULL;
    }
  gint edit_type = sqlite3_column_type (stmt, 6);
  if (edit_type == SQLITE_INTEGER)
    {
      gint64 index = sqlite3_column_int64 (stmt, 6);
      if (index < 0 || index >= message_count ||
          !message_is_user (db, id, index))
        {
          return NULL;
        }
      chat->edit_from = (guint) index;
    }
  else if (edit_type != SQLITE_NULL || *edit_text || chat->edit_images != NULL)
    {
      return NULL;
    }

  chat->created = created;
  chat->pinned = pinned != 0;
  chat->system_prompt = g_strdup (prompt);
  chat->summary = g_strdup (summary);
  chat->summary_until = (guint) summary_until;
  chat->summary_position = (guint) position;
  g_free (chat->draft);
  chat->draft = g_strdup (draft);
  g_free (chat->edit_text);
  chat->edit_text = g_strdup (edit_text);
  g_clear_pointer (&chat->messages, g_ptr_array_unref);
  chat->message_count = message_count;
  chat->messages_loaded = FALSE;
  chat->dirty = FALSE;
  chat->messages_dirty_from = G_MAXUINT;
  chat->persisted = TRUE;
  return g_steal_pointer (&chat);
}

GPtrArray *
store_load (sqlite3  *db,
            gchar   **current_id,
            gchar   **model,
            gchar   **effort,
            GError  **error)
{
  *current_id = NULL;
  *model = NULL;
  *effort = NULL;
  g_autoptr (sqlite3_stmt) rows = db_prepare (
      db, "SELECT c.id, c.title, c.created, c.pinned, c.draft, c.draft_images,"
          " c.edit_from, c.edit_text, c.edit_images, c.system_prompt,"
          " c.summary, c.summary_until, c.summary_position,"
          " (SELECT COUNT(*) FROM messages m WHERE m.chat_id = c.id)"
          " FROM chats c ORDER BY c.rowid",
      error);
  if (rows == NULL)
    return NULL;
  g_autoptr (GPtrArray) chats =
      g_ptr_array_new_with_free_func ((GDestroyNotify) chat_free);
  gint rc;
  while ((rc = sqlite3_step (rows)) == SQLITE_ROW)
    {
      g_autoptr (Chat) chat = read_chat (db, rows);
      if (chat == NULL)
        {
          invalid_data (error);
          return NULL;
        }
      g_ptr_array_add (chats, g_steal_pointer (&chat));
    }
  if (rc != SQLITE_DONE)
    {
      db_error (db, rc, error);
      return NULL;
    }

  g_autoptr (sqlite3_stmt) state = db_prepare (
      db, "SELECT current_id, model, effort FROM session_state WHERE id = 1",
      error);
  if (state == NULL)
    return NULL;
  rc = sqlite3_step (state);
  if (rc != SQLITE_ROW)
    {
      if (rc == SQLITE_DONE)
        invalid_data (error);
      else
        db_error (db, rc, error);
      return NULL;
    }
  const gchar *current = column_text (state, 0);
  const gchar *saved_model = column_text (state, 1);
  const gchar *saved_effort = column_text (state, 2);
  Chat *active = NULL;
  gboolean found = chats->len == 0 &&
                   sqlite3_column_type (state, 0) == SQLITE_NULL;
  for (guint i = 0; !found && current != NULL && i < chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (chats, i);
      if (g_str_equal (chat->id, current))
        {
          active = chat;
          found = TRUE;
        }
    }
  if (!found || saved_model == NULL || saved_effort == NULL)
    {
      invalid_data (error);
      return NULL;
    }
  if (active != NULL && !store_load_messages (db, active, error))
    return NULL;

  *current_id = g_strdup (current);
  *model = g_strdup (saved_model);
  *effort = g_strdup (saved_effort);
  return g_steal_pointer (&chats);
}

static gboolean
read_nonneg_int64 (sqlite3_stmt *stmt,
                   gint          column,
                   gint64       *out)
{
  if (sqlite3_column_type (stmt, column) != SQLITE_INTEGER)
    return FALSE;
  gint64 value = sqlite3_column_int64 (stmt, column);
  if (value < 0)
    return FALSE;
  *out = value;
  return TRUE;
}

static GPtrArray *
read_messages (sqlite3     *db,
               const gchar *chat_id,
               GError     **error)
{
  if (db == NULL || chat_id == NULL || !*chat_id)
    {
      invalid_data (error);
      return NULL;
    }
  g_autoptr (sqlite3_stmt) stmt = db_prepare (
      db, "SELECT idx, role, content, reasoning, duration, latest_reminder,"
          " images, annotations, server_tool_calls, usage_model, usage_prompt,"
          " usage_cache_hit, usage_cache_miss, usage_completion,"
          " usage_reasoning, truncated, interrupted"
          " FROM messages WHERE chat_id = ? ORDER BY idx",
      error);
  if (stmt == NULL)
    return NULL;
  gint rc = sqlite3_bind_text (stmt, 1, chat_id, -1, SQLITE_TRANSIENT);
  if (rc != SQLITE_OK)
    {
      db_error (db, rc, error);
      return NULL;
    }

  g_autoptr (GPtrArray) messages =
      g_ptr_array_new_with_free_func ((GDestroyNotify) message_unref);
  guint expected = 0;
  while ((rc = sqlite3_step (stmt)) == SQLITE_ROW)
    {
      if (sqlite3_column_type (stmt, 0) != SQLITE_INTEGER ||
          sqlite3_column_int64 (stmt, 0) != (gint64) expected)
        {
          invalid_data (error);
          return NULL;
        }
      const gchar *role_text = column_text (stmt, 1);
      const gchar *content = column_text (stmt, 2);
      if (role_text == NULL || content == NULL)
        {
          invalid_data (error);
          return NULL;
        }
      gboolean user = g_str_equal (role_text, "user");
      if (!user && !g_str_equal (role_text, "assistant"))
        {
          invalid_data (error);
          return NULL;
        }

      g_autoptr (Message) msg =
          message_new (user ? MESSAGE_ROLE_USER : MESSAGE_ROLE_ASSISTANT,
                       content);
      if (!read_optional_text (stmt, 3, &msg->reasoning) ||
          !read_optional_text (stmt, 5, &msg->latest_reminder) ||
          !read_images (stmt, 6, &msg->images) ||
          !read_optional_text (stmt, 7, &msg->annotations) ||
          !read_optional_text (stmt, 8, &msg->server_tool_calls))
        {
          invalid_data (error);
          return NULL;
        }

      gint dur_type = sqlite3_column_type (stmt, 4);
      if (dur_type == SQLITE_FLOAT || dur_type == SQLITE_INTEGER)
        {
          gdouble value = sqlite3_column_double (stmt, 4);
          if (!isfinite (value) || value < 0)
            {
              invalid_data (error);
              return NULL;
            }
          msg->duration = value;
        }
      else if (dur_type != SQLITE_NULL)
        {
          invalid_data (error);
          return NULL;
        }

      if ((msg->images != NULL && !user) ||
          (msg->annotations != NULL &&
           (user || !json_array_text_valid (msg->annotations))) ||
          (msg->server_tool_calls != NULL &&
           (user || !json_array_text_valid (msg->server_tool_calls))))
        {
          invalid_data (error);
          return NULL;
        }

      gboolean any_usage = FALSE;
      for (gint col = 9; col <= 14; col++)
        {
          if (sqlite3_column_type (stmt, col) != SQLITE_NULL)
            any_usage = TRUE;
        }
      if (any_usage)
        {
          const gchar *usage_model = column_text (stmt, 9);
          if (user || usage_model == NULL || !*usage_model ||
              !read_nonneg_int64 (stmt, 10, &msg->usage.prompt_tokens) ||
              !read_nonneg_int64 (stmt, 11, &msg->usage.cache_hit_tokens) ||
              !read_nonneg_int64 (stmt, 12, &msg->usage.cache_miss_tokens) ||
              !read_nonneg_int64 (stmt, 13, &msg->usage.completion_tokens) ||
              !read_nonneg_int64 (stmt, 14, &msg->usage.reasoning_tokens))
            {
              invalid_data (error);
              return NULL;
            }
          msg->usage.model = g_strdup (usage_model);
          msg->has_usage = TRUE;
        }

      if (sqlite3_column_type (stmt, 15) != SQLITE_INTEGER ||
          sqlite3_column_type (stmt, 16) != SQLITE_INTEGER)
        {
          invalid_data (error);
          return NULL;
        }
      gint64 truncated = sqlite3_column_int64 (stmt, 15);
      gint64 interrupted = sqlite3_column_int64 (stmt, 16);
      if ((truncated != 0 && truncated != 1) ||
          (interrupted != 0 && interrupted != 1) ||
          (user && (truncated || interrupted)))
        {
          invalid_data (error);
          return NULL;
        }
      msg->truncated = truncated != 0;
      msg->interrupted = interrupted != 0;

      g_ptr_array_add (messages, g_steal_pointer (&msg));
      expected++;
    }
  if (rc != SQLITE_DONE)
    {
      db_error (db, rc, error);
      return NULL;
    }
  return g_steal_pointer (&messages);
}

gboolean
store_load_messages (sqlite3  *db,
                     Chat     *chat,
                     GError  **error)
{
  if (chat == NULL)
    return invalid_data (error);
  if (chat->messages_loaded)
    return TRUE;
  g_autoptr (GPtrArray) messages = read_messages (db, chat->id, error);
  if (messages == NULL)
    return FALSE;
  chat->message_count = messages->len;
  g_clear_pointer (&chat->messages, g_ptr_array_unref);
  chat->messages = g_steal_pointer (&messages);
  chat->messages_loaded = TRUE;
  chat->messages_dirty_from = G_MAXUINT;
  return TRUE;
}

gchar *
store_search_message (sqlite3     *db,
                      const gchar *chat_id,
                      GRegex      *regex)
{
  if (db == NULL || chat_id == NULL || !*chat_id || regex == NULL)
    return NULL;
  g_autoptr (sqlite3_stmt) stmt = db_prepare (
      db, "SELECT content FROM messages WHERE chat_id = ? ORDER BY idx", NULL);
  if (stmt == NULL ||
      sqlite3_bind_text (stmt, 1, chat_id, -1, SQLITE_TRANSIENT) != SQLITE_OK)
    {
      return NULL;
    }
  while (sqlite3_step (stmt) == SQLITE_ROW)
    {
      const gchar *text = column_text (stmt, 0);
      if (text != NULL && g_regex_match (regex, text, 0, NULL))
        return g_strdup (text);
    }
  return NULL;
}

static gchar *
images_to_text (GPtrArray *images)
{
  if (images == NULL || images->len == 0)
    return NULL;
  g_autoptr (JsonArray) array = json_array_new ();
  for (guint i = 0; i < images->len; i++)
    json_array_add_string_element (array, g_ptr_array_index (images, i));
  g_autoptr (JsonNode) node = json_node_alloc ();
  json_node_init (node, JSON_NODE_ARRAY);
  json_node_set_array (node, array);
  return json_to_string (node, FALSE);
}

static gint
bind_text (sqlite3_stmt *stmt,
           gint          column,
           const gchar  *value)
{
  return sqlite3_bind_text (stmt, column, value, -1, SQLITE_TRANSIENT);
}

static gboolean
write_row (sqlite3_stmt *stmt,
           GError      **error)
{
  gint rc = sqlite3_step (stmt);
  if (rc != SQLITE_DONE)
    return db_error (sqlite3_db_handle (stmt), rc, error);
  sqlite3_reset (stmt);
  return TRUE;
}

static gboolean
write_message_row (sqlite3_stmt  *stmt,
                   const gchar   *chat_id,
                   guint          idx,
                   const Message *msg,
                   GError       **error)
{
  if ((msg->truncated || msg->interrupted) &&
      msg->role != MESSAGE_ROLE_ASSISTANT)
    {
      return invalid_data (error);
    }
  g_autofree gchar *images = images_to_text (msg->images);
  gboolean has_duration = msg->duration > 0 ||
                          (msg->reasoning != NULL && *msg->reasoning);
  gint rc;
  if ((rc = bind_text (stmt, 1, chat_id)) != SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 2, idx)) != SQLITE_OK ||
      (rc = bind_text (stmt, 3, message_role_name (msg->role))) != SQLITE_OK ||
      (rc = bind_text (stmt, 4, msg->content)) != SQLITE_OK ||
      (rc = bind_text (stmt, 5, msg->reasoning)) != SQLITE_OK ||
      (rc = has_duration ? sqlite3_bind_double (stmt, 6, msg->duration)
                         : sqlite3_bind_null (stmt, 6)) != SQLITE_OK ||
      (rc = bind_text (stmt, 7, msg->latest_reminder)) != SQLITE_OK ||
      (rc = bind_text (stmt, 8, images)) != SQLITE_OK ||
      (rc = bind_text (stmt, 9, msg->annotations)) != SQLITE_OK ||
      (rc = bind_text (stmt, 10, msg->server_tool_calls)) != SQLITE_OK)
    {
      return db_error (sqlite3_db_handle (stmt), rc, error);
    }
  if (msg->has_usage)
    {
      if (msg->role != MESSAGE_ROLE_ASSISTANT || msg->usage.model == NULL ||
          !*msg->usage.model || msg->usage.prompt_tokens < 0 ||
          msg->usage.cache_hit_tokens < 0 || msg->usage.cache_miss_tokens < 0 ||
          msg->usage.completion_tokens < 0 || msg->usage.reasoning_tokens < 0)
        {
          return invalid_data (error);
        }
      if ((rc = bind_text (stmt, 11, msg->usage.model)) != SQLITE_OK ||
          (rc = sqlite3_bind_int64 (stmt, 12, msg->usage.prompt_tokens)) !=
              SQLITE_OK ||
          (rc = sqlite3_bind_int64 (stmt, 13, msg->usage.cache_hit_tokens)) !=
              SQLITE_OK ||
          (rc = sqlite3_bind_int64 (stmt, 14, msg->usage.cache_miss_tokens)) !=
              SQLITE_OK ||
          (rc = sqlite3_bind_int64 (stmt, 15, msg->usage.completion_tokens)) !=
              SQLITE_OK ||
          (rc = sqlite3_bind_int64 (stmt, 16, msg->usage.reasoning_tokens)) !=
              SQLITE_OK)
        {
          return db_error (sqlite3_db_handle (stmt), rc, error);
        }
    }
  else
    {
      for (gint col = 11; col <= 16; col++)
        {
          if ((rc = sqlite3_bind_null (stmt, col)) != SQLITE_OK)
            return db_error (sqlite3_db_handle (stmt), rc, error);
        }
    }
  if ((rc = sqlite3_bind_int (stmt, 17, !!msg->truncated)) != SQLITE_OK ||
      (rc = sqlite3_bind_int (stmt, 18, !!msg->interrupted)) != SQLITE_OK)
    {
      return db_error (sqlite3_db_handle (stmt), rc, error);
    }
  return write_row (stmt, error);
}

static gboolean
write_chat (sqlite3_stmt *stmt,
            Chat         *chat,
            GError      **error)
{
  g_autofree gchar *draft_images = images_to_text (chat->draft_images);
  g_autofree gchar *edit_images = images_to_text (chat->edit_images);
  gint rc;
  if ((rc = bind_text (stmt, 1, chat->id)) != SQLITE_OK ||
      (rc = bind_text (stmt, 2, chat->title)) != SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 3, chat->created)) != SQLITE_OK ||
      (rc = sqlite3_bind_int (stmt, 4, !!chat->pinned)) != SQLITE_OK ||
      (rc = bind_text (stmt, 5, chat->draft)) != SQLITE_OK ||
      (rc = bind_text (stmt, 6, draft_images)) != SQLITE_OK ||
      (rc = chat->edit_from == G_MAXUINT
                ? sqlite3_bind_null (stmt, 7)
                : sqlite3_bind_int64 (stmt, 7, chat->edit_from)) != SQLITE_OK ||
      (rc = bind_text (stmt, 8, chat->edit_text)) != SQLITE_OK ||
      (rc = bind_text (stmt, 9, edit_images)) != SQLITE_OK ||
      (rc = bind_text (stmt, 10, chat->system_prompt)) != SQLITE_OK ||
      (rc = bind_text (stmt, 11, chat->summary)) != SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 12, chat->summary_until)) != SQLITE_OK ||
      (rc = chat->summary == NULL
                ? sqlite3_bind_null (stmt, 13)
                : sqlite3_bind_int64 (stmt, 13, chat->summary_position)) !=
          SQLITE_OK)
    {
      return db_error (sqlite3_db_handle (stmt), rc, error);
    }
  return write_row (stmt, error);
}

static gboolean
write_changes (sqlite3     *db,
               GPtrArray   *chats,
               GPtrArray   *deleted_ids,
               const gchar *current_id,
               const gchar *model,
               const gchar *effort,
               GError     **error)
{
  g_autoptr (sqlite3_stmt) upsert = NULL;
  g_autoptr (sqlite3_stmt) upsert_msg = NULL;
  g_autoptr (sqlite3_stmt) trim_msgs = NULL;
  for (guint i = 0; i < chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (chats, i);
      if (!chat->dirty && chat->persisted &&
          chat->messages_dirty_from == G_MAXUINT)
        {
          continue;
        }
      if (upsert == NULL)
        {
          upsert = db_prepare (
              db, "INSERT INTO chats (id, title, created, pinned, draft,"
                  " draft_images, edit_from, edit_text, edit_images,"
                  " system_prompt, summary, summary_until, summary_position)"
                  " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
                  " ON CONFLICT(id) DO UPDATE SET title=excluded.title,"
                  " created=excluded.created, pinned=excluded.pinned,"
                  " draft=excluded.draft,"
                  " draft_images=excluded.draft_images,"
                  " edit_from=excluded.edit_from,"
                  " edit_text=excluded.edit_text,"
                  " edit_images=excluded.edit_images,"
                  " system_prompt=excluded.system_prompt,"
                  " summary=excluded.summary,"
                  " summary_until=excluded.summary_until,"
                  " summary_position=excluded.summary_position",
              error);
        }
      if (upsert == NULL || !write_chat (upsert, chat, error))
        return FALSE;

      if (chat->messages_dirty_from == G_MAXUINT || !chat->messages_loaded ||
          chat->messages == NULL)
        {
          continue;
        }
      guint count = chat->messages->len;
      guint from = MIN (chat->messages_dirty_from, count);
      if (from < count)
        {
          if (upsert_msg == NULL)
            {
              upsert_msg = db_prepare (
                  db, "INSERT INTO messages (chat_id, idx, role, content,"
                      " reasoning, duration, latest_reminder, images,"
                      " annotations, server_tool_calls, usage_model,"
                      " usage_prompt, usage_cache_hit, usage_cache_miss,"
                      " usage_completion, usage_reasoning, truncated,"
                      " interrupted)"
                      " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?,"
                      " ?, ?)"
                      " ON CONFLICT(chat_id, idx) DO UPDATE SET"
                      " role=excluded.role, content=excluded.content,"
                      " reasoning=excluded.reasoning,"
                      " duration=excluded.duration,"
                      " latest_reminder=excluded.latest_reminder,"
                      " images=excluded.images,"
                      " annotations=excluded.annotations,"
                      " server_tool_calls=excluded.server_tool_calls,"
                      " usage_model=excluded.usage_model,"
                      " usage_prompt=excluded.usage_prompt,"
                      " usage_cache_hit=excluded.usage_cache_hit,"
                      " usage_cache_miss=excluded.usage_cache_miss,"
                      " usage_completion=excluded.usage_completion,"
                      " usage_reasoning=excluded.usage_reasoning,"
                      " truncated=excluded.truncated,"
                      " interrupted=excluded.interrupted",
                  error);
            }
          if (upsert_msg == NULL)
            return FALSE;
          for (guint idx = from; idx < count; idx++)
            {
              const Message *msg = g_ptr_array_index (chat->messages, idx);
              if (!write_message_row (upsert_msg, chat->id, idx, msg, error))
                return FALSE;
            }
        }
      if (chat->persisted && count < chat->message_count)
        {
          if (trim_msgs == NULL)
            {
              trim_msgs = db_prepare (
                  db, "DELETE FROM messages WHERE chat_id = ? AND idx >= ?",
                  error);
            }
          if (trim_msgs == NULL)
            return FALSE;
          gint rc;
          if ((rc = bind_text (trim_msgs, 1, chat->id)) != SQLITE_OK ||
              (rc = sqlite3_bind_int64 (trim_msgs, 2, count)) != SQLITE_OK)
            {
              return db_error (db, rc, error);
            }
          if (!write_row (trim_msgs, error))
            return FALSE;
        }
    }

  /* Move the current-session reference before applying deletions. */
  g_autoptr (sqlite3_stmt) state = db_prepare (
      db, "UPDATE session_state SET current_id=?1, model=?2, effort=?3"
          " WHERE id=1 AND (current_id IS NOT ?1 OR model IS NOT ?2"
          " OR effort IS NOT ?3)",
      error);
  if (state == NULL)
    return FALSE;
  gint rc;
  if ((rc = bind_text (state, 1, current_id)) != SQLITE_OK ||
      (rc = bind_text (state, 2, model)) != SQLITE_OK ||
      (rc = bind_text (state, 3, effort)) != SQLITE_OK)
    {
      return db_error (db, rc, error);
    }
  if (!write_row (state, error))
    return FALSE;

  if (deleted_ids->len == 0)
    return TRUE;
  g_autoptr (sqlite3_stmt) remove = db_prepare (
      db, "DELETE FROM chats WHERE id=?", error);
  if (remove == NULL)
    return FALSE;
  for (guint i = 0; i < deleted_ids->len; i++)
    {
      rc = bind_text (remove, 1, g_ptr_array_index (deleted_ids, i));
      if (rc != SQLITE_OK)
        return db_error (db, rc, error);
      if (!write_row (remove, error))
        return FALSE;
    }
  return TRUE;
}

gboolean
store_save (sqlite3     *db,
            GPtrArray   *chats,
            GPtrArray   *deleted_ids,
            GPtrArray   *pending_usage,
            const gchar *current_id,
            const gchar *model,
            const gchar *effort,
            GError     **error)
{
  if ((current_id == NULL) != (chats->len == 0))
    return invalid_data (error);
  if (!db_exec (db, "BEGIN IMMEDIATE", error))
    return FALSE;
  gboolean ok = write_changes (db, chats, deleted_ids, current_id, model,
                               effort, error);
  if (pending_usage != NULL)
    {
      for (guint i = 0; ok && i < pending_usage->len; i++)
        {
          const UsageRecord *record = g_ptr_array_index (pending_usage, i);
          ok = store_record_usage (db, record, error);
        }
    }
  if (!db_finish (db, ok, error))
    return FALSE;
  for (guint i = 0; i < chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (chats, i);
      if (chat->dirty || !chat->persisted ||
          chat->messages_dirty_from != G_MAXUINT)
        {
          chat->persisted = TRUE;
        }
      if (chat->messages_loaded && chat->messages != NULL)
        chat->message_count = chat->messages->len;
      chat->dirty = FALSE;
      chat->messages_dirty_from = G_MAXUINT;
    }
  g_ptr_array_set_size (deleted_ids, 0);
  if (pending_usage != NULL)
    g_ptr_array_set_size (pending_usage, 0);
  return TRUE;
}

static void
read_usage_summary (sqlite3_stmt *stmt,
                    gint          first_column,
                    UsageSummary *summary)
{
  summary->requests = sqlite3_column_int64 (stmt, first_column);
  summary->chat_requests = sqlite3_column_int64 (stmt, first_column + 1);
  summary->summary_requests = sqlite3_column_int64 (stmt, first_column + 2);
  summary->prompt_tokens = sqlite3_column_int64 (stmt, first_column + 3);
  summary->cache_hit_tokens = sqlite3_column_int64 (stmt, first_column + 4);
  summary->cache_miss_tokens = sqlite3_column_int64 (stmt, first_column + 5);
  summary->completion_tokens = sqlite3_column_int64 (stmt, first_column + 6);
  summary->reasoning_tokens = sqlite3_column_int64 (stmt, first_column + 7);
}

gboolean
store_record_usage (sqlite3           *db,
                    const UsageRecord *record,
                    GError           **error)
{
  if (db == NULL || record == NULL || record->created < 0 ||
      record->model == NULL || !*record->model ||
      !g_utf8_validate (record->model, -1, NULL) ||
      (g_strcmp0 (record->kind, "chat") != 0 &&
       g_strcmp0 (record->kind, "summary") != 0) ||
      record->prompt_tokens < 0 || record->cache_hit_tokens < 0 ||
      record->cache_miss_tokens < 0 || record->completion_tokens < 0 ||
      record->reasoning_tokens < 0)
    {
      return invalid_data (error);
    }

  const gchar *chat_id =
      record->chat_id != NULL && *record->chat_id ? record->chat_id : NULL;
  if (chat_id != NULL && !g_utf8_validate (chat_id, -1, NULL))
    return invalid_data (error);

  g_autoptr (sqlite3_stmt) stmt = db_prepare (
      db, "INSERT INTO usage_events (created, chat_id, model, kind,"
          " prompt_tokens, cache_hit_tokens, cache_miss_tokens,"
          " completion_tokens, reasoning_tokens)"
          " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
      error);
  if (stmt == NULL)
    return FALSE;
  gint rc;
  if ((rc = sqlite3_bind_int64 (stmt, 1, record->created)) != SQLITE_OK ||
      (rc = bind_text (stmt, 2, chat_id)) != SQLITE_OK ||
      (rc = bind_text (stmt, 3, record->model)) != SQLITE_OK ||
      (rc = bind_text (stmt, 4, record->kind)) != SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 5, record->prompt_tokens)) != SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 6, record->cache_hit_tokens)) !=
          SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 7, record->cache_miss_tokens)) !=
          SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 8, record->completion_tokens)) !=
          SQLITE_OK ||
      (rc = sqlite3_bind_int64 (stmt, 9, record->reasoning_tokens)) !=
          SQLITE_OK)
    {
      return db_error (db, rc, error);
    }
  return write_row (stmt, error);
}

static void
add_usage_summary (UsageSummary       *dst,
                   const UsageSummary *src)
{
  dst->requests += src->requests;
  dst->chat_requests += src->chat_requests;
  dst->summary_requests += src->summary_requests;
  dst->prompt_tokens += src->prompt_tokens;
  dst->cache_hit_tokens += src->cache_hit_tokens;
  dst->cache_miss_tokens += src->cache_miss_tokens;
  dst->completion_tokens += src->completion_tokens;
  dst->reasoning_tokens += src->reasoning_tokens;
}

static const gchar *
usage_where_clause (gint64       since,
                    const gchar *filter_chat)
{
  if (since > 0 && filter_chat != NULL)
    return " WHERE chat_id = ? AND created >= ?";
  if (filter_chat != NULL)
    return " WHERE chat_id = ?";
  if (since > 0)
    return " WHERE created >= ?";
  return "";
}

static gboolean
bind_usage_filter (sqlite3_stmt *stmt,
                   gint64        since,
                   const gchar  *filter_chat,
                   GError      **error)
{
  gint col = 1;
  gint rc = SQLITE_OK;
  if (filter_chat != NULL)
    rc = bind_text (stmt, col++, filter_chat);
  if (rc == SQLITE_OK && since > 0)
    rc = sqlite3_bind_int64 (stmt, col++, since);
  return rc == SQLITE_OK || db_error (sqlite3_db_handle (stmt), rc, error);
}

gboolean
store_query_usage (sqlite3       *db,
                   gint64         since,
                   const gchar   *chat_id,
                   UsageSummary  *totals,
                   GPtrArray    **by_model,
                   GError       **error)
{
  if (by_model != NULL)
    *by_model = NULL;
  if (totals != NULL)
    *totals = (UsageSummary){ 0 };
  if (db == NULL || since < 0)
    return invalid_data (error);

  const gchar *filter_chat = chat_id != NULL && *chat_id ? chat_id : NULL;
  const gchar *where = usage_where_clause (since, filter_chat);

  if (by_model == NULL)
    {
      if (totals == NULL)
        return TRUE;
      g_autofree gchar *sql = g_strconcat (
          "SELECT COUNT(*),"
          " COALESCE(SUM(CASE WHEN kind = 'chat' THEN 1 ELSE 0 END), 0),"
          " COALESCE(SUM(CASE WHEN kind = 'summary' THEN 1 ELSE 0 END), 0),"
          " COALESCE(SUM(prompt_tokens), 0),"
          " COALESCE(SUM(cache_hit_tokens), 0),"
          " COALESCE(SUM(cache_miss_tokens), 0),"
          " COALESCE(SUM(completion_tokens), 0),"
          " COALESCE(SUM(reasoning_tokens), 0)"
          " FROM usage_events",
          where, NULL);
      g_autoptr (sqlite3_stmt) stmt = db_prepare (db, sql, error);
      if (stmt == NULL || !bind_usage_filter (stmt, since, filter_chat, error))
        return FALSE;
      gint rc = sqlite3_step (stmt);
      if (rc != SQLITE_ROW)
        return db_error (db, rc, error);
      read_usage_summary (stmt, 0, totals);
      return TRUE;
    }

  g_autofree gchar *sql = g_strconcat (
      "SELECT model, COUNT(*),"
      " COALESCE(SUM(CASE WHEN kind = 'chat' THEN 1 ELSE 0 END), 0),"
      " COALESCE(SUM(CASE WHEN kind = 'summary' THEN 1 ELSE 0 END), 0),"
      " COALESCE(SUM(prompt_tokens), 0),"
      " COALESCE(SUM(cache_hit_tokens), 0),"
      " COALESCE(SUM(cache_miss_tokens), 0),"
      " COALESCE(SUM(completion_tokens), 0),"
      " COALESCE(SUM(reasoning_tokens), 0)"
      " FROM usage_events",
      where,
      " GROUP BY model"
      " ORDER BY (SUM(prompt_tokens) + SUM(completion_tokens)) DESC,"
      " model ASC",
      NULL);
  g_autoptr (sqlite3_stmt) rows = db_prepare (db, sql, error);
  if (rows == NULL || !bind_usage_filter (rows, since, filter_chat, error))
    return FALSE;

  g_autoptr (GPtrArray) models =
      g_ptr_array_new_with_free_func ((GDestroyNotify) model_usage_free);
  UsageSummary sum = { 0 };
  gint rc;
  while ((rc = sqlite3_step (rows)) == SQLITE_ROW)
    {
      const gchar *model = column_text (rows, 0);
      if (model == NULL || !*model)
        return invalid_data (error);
      g_autoptr (ModelUsage) entry = g_new0 (ModelUsage, 1);
      entry->model = g_strdup (model);
      read_usage_summary (rows, 1, &entry->totals);
      if (totals != NULL)
        add_usage_summary (&sum, &entry->totals);
      g_ptr_array_add (models, g_steal_pointer (&entry));
    }
  if (rc != SQLITE_DONE)
    return db_error (db, rc, error);

  if (totals != NULL)
    *totals = sum;
  *by_model = g_steal_pointer (&models);
  return TRUE;
}

gboolean
store_clear_usage (sqlite3  *db,
                   GError  **error)
{
  if (db == NULL)
    return invalid_data (error);
  return db_exec (db, "DELETE FROM usage_events", error);
}

static gboolean
collect_image_column (GHashTable   *refs,
                      sqlite3_stmt *stmt,
                      gint          column)
{
  if (sqlite3_column_type (stmt, column) == SQLITE_NULL)
    return TRUE;
  const gchar *text = column_text (stmt, column);
  if (text == NULL)
    return FALSE;
  g_autoptr (GPtrArray) images = parse_image_list (text);
  if (images == NULL)
    return FALSE;
  for (guint i = 0; i < images->len; i++)
    g_hash_table_add (refs, g_strdup (g_ptr_array_index (images, i)));
  return TRUE;
}

void
store_cleanup_images (sqlite3     *db,
                      const gchar *path)
{
  if (db == NULL)
    return;
  g_autoptr (GHashTable) refs =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (sqlite3_stmt) chat_imgs = db_prepare (
      db, "SELECT draft_images, edit_images FROM chats"
          " WHERE draft_images IS NOT NULL OR edit_images IS NOT NULL",
      NULL);
  if (chat_imgs == NULL)
    return;
  gint rc;
  while ((rc = sqlite3_step (chat_imgs)) == SQLITE_ROW)
    {
      if (!collect_image_column (refs, chat_imgs, 0) ||
          !collect_image_column (refs, chat_imgs, 1))
        {
          return;
        }
    }
  if (rc != SQLITE_DONE)
    return;

  g_autoptr (sqlite3_stmt) msg_imgs = db_prepare (
      db, "SELECT images FROM messages WHERE images IS NOT NULL", NULL);
  if (msg_imgs == NULL)
    return;
  while ((rc = sqlite3_step (msg_imgs)) == SQLITE_ROW)
    {
      if (!collect_image_column (refs, msg_imgs, 0))
        return;
    }
  if (rc != SQLITE_DONE)
    return;

  g_autofree gchar *dir = store_image_dir (path);
  g_autoptr (GDir) folder = g_dir_open (dir, 0, NULL);
  if (folder == NULL)
    return;
  const gchar *name;
  while ((name = g_dir_read_name (folder)) != NULL)
    {
      if (g_uuid_string_is_valid (name) &&
          !g_hash_table_contains (refs, name))
        {
          g_autofree gchar *file = g_build_filename (dir, name, NULL);
          if (g_unlink (file) != 0)
            {
              g_warning ("cannot remove unused image %s: %s", file,
                         g_strerror (errno));
            }
        }
    }
}

typedef struct
{
  gchar      *path;
  dev_t       dev;
  ino_t       ino;
  goffset     size;
  gint64      mtime_sec;
  glong       mtime_nsec;
  JsonObject *root;
} ConfigCache;

static ConfigCache config_cache;

static void
stat_mtime (const GStatBuf *st,
            gint64         *sec,
            glong          *nsec)
{
#if defined (__APPLE__)
  *sec = (gint64) st->st_mtimespec.tv_sec;
  *nsec = st->st_mtimespec.tv_nsec;
#elif defined (_WIN32)
  *sec = (gint64) st->st_mtime;
  *nsec = 0;
#else
  *sec = (gint64) st->st_mtim.tv_sec;
  *nsec = st->st_mtim.tv_nsec;
#endif
}

static void
config_cache_clear (void)
{
  g_clear_pointer (&config_cache.path, g_free);
  g_clear_pointer (&config_cache.root, json_object_unref);
  config_cache.dev = 0;
  config_cache.ino = 0;
  config_cache.size = 0;
  config_cache.mtime_sec = 0;
  config_cache.mtime_nsec = 0;
}

static void
config_cache_store (const gchar    *path,
                    const GStatBuf *st,
                    JsonObject     *root)
{
  gint64 sec = 0;
  glong nsec = 0;
  stat_mtime (st, &sec, &nsec);
  g_autoptr (JsonObject) owned_root = json_object_ref (root);
  config_cache_clear ();
  config_cache.path = g_strdup (path);
  config_cache.dev = st->st_dev;
  config_cache.ino = st->st_ino;
  config_cache.size = (goffset) st->st_size;
  config_cache.mtime_sec = sec;
  config_cache.mtime_nsec = nsec;
  config_cache.root = g_steal_pointer (&owned_root);
}

static gboolean
config_cache_matches (const gchar    *path,
                      const GStatBuf *st)
{
  if (config_cache.root == NULL || g_strcmp0 (config_cache.path, path) != 0)
    return FALSE;
  gint64 sec = 0;
  glong nsec = 0;
  stat_mtime (st, &sec, &nsec);
  return config_cache.dev == st->st_dev && config_cache.ino == st->st_ino &&
         config_cache.size == (goffset) st->st_size &&
         config_cache.mtime_sec == sec && config_cache.mtime_nsec == nsec;
}

/* Consume root and replace the configuration atomically. */
static gboolean
write_config (const gchar *path,
              JsonObject  *root)
{
  g_autoptr (JsonNode) node = json_node_alloc ();
  json_node_init (node, JSON_NODE_OBJECT);
  json_node_take_object (node, root);
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  json_generator_set_root (gen, node);
  json_generator_set_pretty (gen, TRUE);
  gsize len;
  g_autofree gchar *data = json_generator_to_data (gen, &len);

  g_autofree gchar *dir = g_path_get_dirname (path);
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_warning ("cannot write %s: %s", path, g_strerror (errno));
      return FALSE;
    }

  /* Replace the target file only after the temporary file is written. */
  g_autofree gchar *tmp = g_strconcat (path, ".tmp", NULL);
  g_autoptr (GError) error = NULL;
  /* Use 0600 because config.json holds the API key. */
  if (!g_file_set_contents_full (tmp, data, (gssize) len,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
    {
      g_warning ("cannot write %s: %s", path, error->message);
      g_unlink (tmp);
      return FALSE;
    }
  if (g_rename (tmp, path) != 0)
    {
      g_warning ("cannot write %s: %s", path, g_strerror (errno));
      g_unlink (tmp);
      return FALSE;
    }

  GStatBuf st;
  if (g_stat (path, &st) == 0)
    config_cache_store (path, &st, root);
  else
    config_cache_clear ();

  return TRUE;
}

gchar *
config_get (const gchar *name)
{
  g_autofree gchar *path = store_config_path ();
  GStatBuf st;
  if (g_stat (path, &st) != 0)
    {
      config_cache_clear ();
      return NULL;
    }
  JsonObject *obj = NULL;
  if (config_cache_matches (path, &st))
    {
      obj = config_cache.root;
    }
  else
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (!json_parser_load_from_file (parser, path, NULL))
        {
          config_cache_clear ();
          return NULL;
        }
      JsonNode *root = json_parser_get_root (parser);
      if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
        {
          config_cache_clear ();
          return NULL;
        }
      obj = json_node_get_object (root);
      config_cache_store (path, &st, obj);
    }
  if (!string_member_valid (obj, name))
    return NULL;
  const gchar *value = json_object_get_string_member (obj, name);
  return *value ? g_strdup (value) : NULL;
}

gboolean
config_set (const gchar *name,
            const gchar *value)
{
  g_autofree gchar *path = store_config_path ();
  g_autoptr (JsonObject) root = NULL;

  /* Refuse to write when the existing configuration does not parse, so the key
     and other settings are not lost. */
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;
  if (json_parser_load_from_file (parser, path, &error))
    {
      JsonNode *node = json_parser_get_root (parser);
      if (node != NULL && JSON_NODE_HOLDS_OBJECT (node))
        {
          JsonObject *old = json_node_get_object (node);
          g_autoptr (GList) members = json_object_get_members (old);
          GList *it = members;
          while (it != NULL && string_member_valid (old, it->data))
            it = it->next;
          if (it == NULL)
            root = json_object_ref (old);
        }
    }
  else if (g_error_matches (error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
    {
      root = json_object_new ();
    }
  if (root == NULL)
    {
      g_warning ("cannot write %s: %s", path,
                 error != NULL ? error->message
                               : "invalid configuration structure");
      return FALSE;
    }

  json_object_set_string_member (root, name, value != NULL ? value : "");
  return write_config (path, g_steal_pointer (&root));
}
