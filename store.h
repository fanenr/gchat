/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib.h>
#include <json-glib/json-glib.h>
#include <sqlite3.h>

typedef enum
{
  MESSAGE_ROLE_USER,
  MESSAGE_ROLE_ASSISTANT,
} MessageRole;

typedef struct
{
  gchar  *model;
  gint64  prompt_tokens;
  gint64  cache_hit_tokens;
  gint64  cache_miss_tokens;
  gint64  completion_tokens;
  gint64  reasoning_tokens;
} MessageUsage;

typedef struct
{
  MessageRole   role;
  gchar        *content;
  gchar        *reasoning;
  gdouble       duration;
  gchar        *latest_reminder;
  GPtrArray    *images;            /* Owned gchar * UUIDs, or NULL. */
  gchar        *annotations;       /* Owned JSON array string, or NULL. */
  gchar        *server_tool_calls; /* Owned JSON array string, or NULL. */

  gboolean      truncated;
  gboolean      interrupted;

  gboolean      has_usage;
  MessageUsage  usage;
} Message;

typedef struct
{
  gchar     *id;
  gchar     *title;
  gchar     *draft, *edit_text;
  GPtrArray *draft_images, *edit_images; /* Owned gchar * UUIDs, or NULL. */

  guint      edit_from;           /* Use G_MAXUINT for a normal draft;
                                     otherwise edit the indexed user message. */
  gboolean   pinned;
  gboolean   dirty;               /* Set when metadata or messages need saving;
                                     clear only after commit. */
  guint      messages_dirty_from; /* Zero for new sessions, the first changed
                                     index on edit, G_MAXUINT when clean. */
  guint      message_count;       /* Message count in SQLite. */
  guint64    first_turn_revision; /* Survives message eviction in memory. */
  guint64    last_used;           /* Monotonic access counter for LRU
                                     eviction. */
  gint64     created;             /* Store Unix milliseconds for sidebar
                                     grouping. */
  GPtrArray *messages;            /* Owned Message * refs, or NULL while
                                     unloaded. */

  gchar     *system_prompt;    /* Use NULL to inherit or "" to omit. */
  gchar     *summary;
  guint      summary_until;    /* Count original messages covered by summary. */
  guint      extension_start;  /* Exclude older protocol extensions. */
  guint      summary_position; /* Count messages before the marker. */

  /* Keep the last measured and estimated input counts in memory only. */
  gchar     *usage_model;
  gint64     prompt_tokens;
  gint64     estimated_tokens;
} Chat;

typedef struct
{
  gint64       created; /* Store Unix milliseconds. */
  const gchar *chat_id; /* Borrowed conversation ID, or NULL. */
  const gchar *model;   /* Borrowed non-empty model ID. */
  const gchar *kind;    /* Borrowed request kind: chat, title or summary. */

  gint64       prompt_tokens;
  gint64       cache_hit_tokens;
  gint64       cache_miss_tokens;
  gint64       completion_tokens;
  gint64       reasoning_tokens;
} UsageRecord;

typedef struct
{
  gint64 requests;
  gint64 chat_requests;
  gint64 summary_requests;

  gint64 prompt_tokens;
  gint64 cache_hit_tokens;
  gint64 cache_miss_tokens;
  gint64 completion_tokens;
  gint64 reasoning_tokens;
} UsageSummary;

typedef struct
{
  gchar        *model;
  UsageSummary  totals;
} ModelUsage;

void         model_usage_free     (ModelUsage        *usage);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ModelUsage, model_usage_free)

/* Return an atomically refcounted Message; free with message_unref(). */
Message     *message_new          (MessageRole        role,
                                   const gchar       *content);
Message     *message_ref          (Message           *msg);
void         message_unref        (Message           *msg);
Message     *message_copy         (const Message     *msg);
const gchar *message_role_name    (MessageRole        role);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Message, message_unref)

/* Return an owned copy of an image UUID array, or NULL when empty. */
GPtrArray   *image_list_copy      (GPtrArray         *images);

Chat        *chat_new             (const gchar       *id,
                                   const gchar       *title);
Chat        *chat_new_empty       (void);
void         chat_free            (Chat              *chat);
void         chat_dirty_messages  (Chat              *chat,
                                   guint              from);
void         chat_unload_messages (Chat              *chat);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Chat, chat_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (sqlite3, sqlite3_close)

/* Return an owned connection. Hold the process lock until it is closed. */
sqlite3     *store_open           (const gchar       *path,
                                   GError           **error);

/* Return an owned query-only connection to an existing session database. */
sqlite3     *store_open_reader    (const gchar       *path,
                                   GError           **error);

/* Return an owned session array and owned model and effort strings. The
   current session is borrowed from the array, or NULL for an empty database.
   Only its messages are loaded. Return NULL if invalid or unreadable. */
GPtrArray   *store_load           (sqlite3           *db,
                                   Chat             **current,
                                   gchar            **model,
                                   gchar            **effort,
                                   GError           **error);

/* Populate chat->messages from SQLite when unloaded. */
gboolean     store_load_messages  (sqlite3           *db,
                                   Chat              *chat,
                                   GError           **error);

/* Return the owned content of the first message in chat_id matching regex. */
gchar       *store_search_message (sqlite3           *db,
                                   const gchar       *chat_id,
                                   GRegex            *regex);

/* On commit, clear dirty flags, deleted_ids and the optional array of
   pending UsageRecord pointers. All containers are borrowed. */
gboolean     store_save           (sqlite3           *db,
                                   GPtrArray         *chats,
                                   GPtrArray         *deleted_ids,
                                   GPtrArray         *pending_usage,
                                   const gchar       *current_id,
                                   const gchar       *model,
                                   const gchar       *effort,
                                   GError           **error);

/* Persist one usage event independently of chat rows. */
gboolean     store_record_usage   (sqlite3           *db,
                                   const UsageRecord *record,
                                   GError           **error);

/* Aggregate usage events from since (>= 0 Unix ms; 0 for all time) and
   optional chat_id. When by_model is non-NULL, return an owned array of
   ModelUsage sorted by total tokens descending. */
gboolean     store_query_usage    (sqlite3           *db,
                                   gint64             since,
                                   const gchar       *chat_id,
                                   UsageSummary      *totals,
                                   GPtrArray        **by_model,
                                   GError           **error);

/* Remove all recorded usage events without modifying conversations. */
gboolean     store_clear_usage    (sqlite3           *db,
                                   GError           **error);

/* Return newly allocated paths; the caller frees them. */
gchar       *store_session_path   (void);
gchar       *store_config_path    (void);
gchar       *store_image_dir      (const gchar       *path);

/* Remove unreferenced UUID files in attachments/ by querying SQLite. */
void         store_cleanup_images (sqlite3           *db,
                                   const gchar       *path);

/* Return the locked fd, or -1 on failure. Close it before the process exits;
   do not delete the .lock file. */
gint         store_lock           (const gchar       *path,
                                   GError           **error);

/* Return an owned array of custom providers. */
JsonArray   *config_providers     (void);
gboolean     config_set_providers (JsonArray         *providers);

/* Return an owned string, or NULL when the value is missing or empty. */
gchar       *config_get           (const gchar       *name);

/* Merge string key/value pairs into config.json atomically without a backup;
   refuse to overwrite an invalid configuration. */
gboolean     config_set           (const gchar       *name,
                                   const gchar       *value);
gboolean     config_set_pair      (const gchar       *name,
                                   const gchar       *value,
                                   const gchar       *other,
                                   const gchar       *second);
