/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "image-private.h"
#include "md.h"
#include "store.h"

#include <adwaita.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#define DEEPSEEK_URL "https://api.deepseek.com"
#define API_URL DEEPSEEK_URL "/chat/completions"
#define UPDATE_URL "https://api.github.com/repos/fanenr/gchat/releases/latest"

#define CHAT_BAR_FADE_MS 1200
#define STREAM_MIN_CHARS_PER_SEC 45.0
#define STREAM_CATCHUP_TAU 0.09
#define STICK_SMOOTH_RATE 18.0
#define INPUT_MIN_HEIGHT 92
#define INPUT_MAX_HEIGHT 210
#define ATTACHMENT_THUMB_SIZE 64
#define BALANCE_MAX_BYTES (64 * 1024)
#define UPDATE_MAX_BYTES (512 * 1024)
#define UPDATE_CHECK_DELAY_SEC 3
#define UPDATE_CHECK_INTERVAL_SEC (24 * 60 * 60)
#define SUMMARY_MAX_BYTES (256 * 1024)
#define REQUEST_MAX_SIZE (48 * 1024 * 1024)
#define REQUEST_MAX_IMAGES 600
#define CONTEXT_DEFAULT_THRESHOLD 64000
#define CONTEXT_MIN_THRESHOLD 1024
#define CONTEXT_MAX_THRESHOLD 1000000
#define CONTEXT_DEFAULT_KEEP_TURNS 2
#define CONTEXT_MAX_KEEP_TURNS 100
#define SUMMARY_MAX_TOKENS 4096

typedef enum
{
  EFFORT_OFF,
  EFFORT_LOW,
  EFFORT_MEDIUM,
  EFFORT_HIGH,
  EFFORT_XHIGH,
  EFFORT_MAX,
  EFFORT_COUNT
} Effort;

typedef struct
{
  const gchar *ref;
  const gchar *id;
  const gchar *alias; /* Optional local display name. */
  const gchar *name;  /* Include the provider for usage and task summaries. */
  const gchar *provider;
  const gchar *provider_id;
  const gchar *url; /* NULL for the built-in DeepSeek endpoint. */
  const gchar *key;
  gboolean     vision;
  gboolean     include_usage;
  gboolean     web_tools;
  gboolean     native_title;
  guint        context;
  guint        efforts; /* Bitset indexed by Effort. */
} Model;

/* Share stored values and UI names with the picker, the chip, and startup
   validation. */
typedef struct
{
  const gchar *value;
  const gchar *label;
} Choice;

typedef struct
{
  gboolean valid;
  Chat    *chat;
  guint    until;
  guint    turns;
  gboolean web_tools;
  gboolean reminder;
  gint64   base_tokens;
  guint    messages;
  guint    user_turns;
} ContextCache;

typedef struct
{
  GtkAdjustment *adj;
  gboolean       follow;
  gboolean       setting; /* Do not treat our own value change as a user
                             scroll. */
  guint          scroll_source;
  guint          smooth_tick;
  gint64         smooth_time;
} Stick;

typedef enum
{
  REQUEST_IDLE,
  REQUEST_ENCODING,
  REQUEST_COMPRESSING,
  REQUEST_STREAMING
} RequestPhase;

typedef struct
{
  RequestPhase  phase;
  GCancellable *cancel; /* Owned. Its identity rejects stale callbacks. */
} RequestState;

typedef struct
{
  /* The widget tree owns these widgets. */
  GtkWidget   *bubble, *body, *label;
  GtkWidget   *reason_box, *reason_view, *reason_title;

  /* The reply owns these resources until completion or teardown. */
  Message     *msg;
  MdStream    *stream;
  GString     *answer, *reasoning;
  gchar       *title, *usage_model, *initial_title;
  UsageRecord  usage;
  gboolean     has_usage, request_title, committed;
  guint        base;

  guint        tick;
  gint64       last_frame;
  gsize        answer_shown, reasoning_shown;
  gdouble      answer_carry, reasoning_carry;
  guint        web_searches, web_image_searches, web_reads;
  gint64       token_estimate, started;
  gdouble      thought_seconds; /* Zero until the first content token. */
} ReplyState;

typedef struct
{
  GCancellable *cancel;
  guint         restart_source;
  gboolean      pending; /* Re-run search once inline rename finishes. */
} SearchState;

typedef struct
{
  GtkWidget *row;           /* Borrowed sidebar row being renamed, or NULL. */
  GtkWidget *stack;         /* Borrowed GtkStack switching label and entry. */
  GtkWidget *entry;         /* Borrowed GtkEntry while editing. */
  GtkWidget *title;         /* Borrowed GtkLabel showing the title. */
  GtkWidget *del;           /* Borrowed overlay delete button. */
  Chat      *chat;          /* Borrowed from app->chats while editing. */
  guint      finish_source; /* Deferred blur commit outside focus crossing. */
  gboolean   preedit;
  gboolean   finishing;
} RenameState;

typedef struct
{
  GPtrArray *pending; /* Owned UsageRecord copies until commit. */
  guint      retry_source;
} UsageState;

typedef enum
{
  UPDATE_IDLE,
  UPDATE_UP_TO_DATE,
  UPDATE_NO_RELEASES,
  UPDATE_AVAILABLE,
  UPDATE_FAILED
} UpdateStatus;

typedef struct
{
  gchar *version;
  gchar *url;
} UpdateInfo;

typedef struct
{
  AdwActionRow *row;     /* Borrowed row in the open settings dialog. */
  GtkWidget    *spinner; /* Borrowed spinner widget in row. */
  GtkWidget    *action;  /* Borrowed release link button in row. */
  GtkWidget    *check;   /* Borrowed refresh button in row. */
} UpdateRowWidgets;

typedef struct
{
  GCancellable     *cancel;
  guint             timer;
  UpdateInfo       *available; /* Owned when a newer release is known. */
  UpdateStatus      status;
  UpdateRowWidgets *widgets;   /* Borrowed while the settings dialog is open. */
} UpdateState;

typedef struct
{
  Stick  chat, input;
  guint  bar_timer;

  int    message_width;
  gint64 reflow_frame;
} ScrollState;

typedef struct
{
  guint fit_source;
  int   height_request;
} InputLayout;

typedef struct
{
  guint      earlier_load_source;
  guint      rendered_from;
  GtkWidget *anchor; /* Weak pointer to the anchored message. */
  gdouble    anchor_offset;
} HistoryState;

typedef struct
{
  /* App owns the window and borrows the widgets in its tree. */
  GtkWidget    *window, *toasts, *shell_overlay, *split, *viewer;
  GtkWidget    *sidebar_list, *search;
  GtkWidget    *messages, *scroller, *chat_bar, *input, *input_frame, *send,
               *stack, *placeholder;
  GtkWidget    *summary_marker;
  GtkWidget    *message_nav, *message_nav_list, *message_nav_search,
               *message_nav_scroller, *message_nav_empty;
  GtkWidget    *context_menu, *compress_button, *context_status;
  GtkWidget    *context_ring, *context_progress, *context_percent,
               *context_prompt_info, *context_summary_info,
               *context_messages_info, *context_auto_info;
  GtkWidget    *context_usage_requests, *context_usage_tokens_row,
               *context_usage_tokens, *context_usage_cache_row,
               *context_usage_cache, *context_usage_reasoning_row,
               *context_usage_reasoning;
  GtkWidget    *model_chip, *chip_model, *chip_effort, *choice_popover,
               *web_toggle;
  GtkWidget    *new_btn, *title_label, *edit_bar;
  GtkWidget    *image_bar, *image_preview, *attach;

  RequestState  request;
  ReplyState    reply;
  SearchState   sidebar_search;
  RenameState   rename;
  UsageState    usage;
  UpdateState   update;
  ScrollState   scroll;
  InputLayout   layout;
  HistoryState  history;

  GQueue        pending_toasts;
  AdwToast     *retry_toast; /* Weak pointer to the latest retry offer. */
  SoupSession  *session;
  GCancellable *image_cancel;
  gboolean      preparing_close;

  sqlite3      *db;
  GPtrArray    *chats, *deleted_chat_ids;
  Chat         *chat; /* Borrowed from chats. */

  gchar        *model, *effort, *api_key, *deepseek_url;
  gchar        *title_model, *summary_model;
  gchar        *title_effort, *summary_effort;
  JsonArray    *providers;
  GPtrArray    *models;

  gchar        *default_system_prompt;
  guint         context_threshold, context_keep_turns;
  gboolean      auto_compact;

  gchar        *kill_text;
  gboolean      append_kill;

  gboolean      syncing, preedit, closing, save_failed;
  gboolean      web_enabled, auto_title, confirm_delete_chat, latest_reminder;
  gboolean      auto_load_images, check_updates;

  guint         draft_save_source;
  gdouble       context_fraction;
  guint64       chat_use_seq;
  ContextCache  context_cache;
} App;

typedef struct
{
  GtkWidget       *viewport; /* Borrowed; owns this struct via object data. */
  GtkWidget       *messages; /* Borrowed chat message box. */
  GWeakRef         target;

  gboolean         active;
  gboolean         dragged;
  gboolean         target_locked;
  gboolean         extending;
  graphene_point_t anchor;   /* Stored in viewport child coordinates. */
  graphene_point_t pointer;  /* Stored in viewport coordinates. */

  guint            scroll_tick;
  gint64           scroll_time;
  GArray          *gap_targets; /* Cached selectable targets during gap drag. */
} ChatSelection;

typedef struct
{
  GtkWidget               *body;         /* Borrowed child of bubble. */
  GtkWidget               *actions;      /* Borrowed child of bubble. */
  GtkWidget               *edit, *regenerate, *remove;
  GtkWidget               *usage_button; /* Borrowed child of actions. */
  GtkEventControllerFocus *focus;        /* Borrowed controller on bubble. */
  Message                 *message;      /* Owned by a completed bubble. */
  guint                    index;
  gboolean                 hovered;
} BubbleState;

typedef struct
{
  GtkWidget *bubble;      /* Borrowed bubble in app->messages, or NULL. */
  gchar     *search_text; /* Owned casefolded message text. */
  guint      index;
} NavRowState;

typedef struct
{
  GtkWidget *view; /* Borrowed GtkTextView inside the revealer. */
  Message   *msg;  /* Owned ref for deferred reasoning fill, or NULL. */
} ThoughtState;

typedef struct
{
  const gchar *summary; /* Borrow the text from the chat or pending summary. */
  guint        until;
} ContextPrefix;

typedef struct
{
  gint64 estimate;
  guint  summarized, messages, turns;
} ContextUsage;

typedef struct
{
  SoupMessage  *message;
  GCancellable *cancel;
  Message      *extra;
  gchar        *chat_id;
  gchar        *model;
  guint         turns;
  guint         until;
  guint         target;
} Compression;

typedef enum
{
  PROMPT_INHERIT,
  PROMPT_CUSTOM,
  PROMPT_OMIT,
} PromptMode;

typedef struct
{
  GtkWidget     *mode;            /* Borrowed linked toggle box, or NULL. */
  GtkWidget     *scroll;          /* Borrowed prompt scroller. */
  GtkTextView   *view;            /* Borrowed prompt text view. */
  GtkTextBuffer *buffer;          /* Owned ref to editable buffer. */
  GtkTextBuffer *preview;         /* Owned ref to read-only preview buffer. */
  GtkLabel      *tokens_label;    /* Borrowed token estimate label. */
  GtkWidget     *settings_parent; /* Owned ref to parent settings dialog. */
} PromptEditorState;

typedef struct
{
  const gchar *key;
  const gchar *size_key;
  const gchar *selector;
  const gchar *default_family;
  const gchar *fallback;
  double       default_size;
} FontSetting;

typedef struct
{
  gchar    *currency;
  gchar    *total;
  gchar    *topped_up;
  gchar    *granted;
  gboolean  non_zero;
} BalanceInfo;

typedef struct
{
  gboolean   available;
  GPtrArray *items; /* Owned BalanceInfo elements. */
} BalanceData;

typedef struct
{
  AdwPreferencesDialog *dialog;
  GtkWidget            *balance_badge;
  GtkWidget            *balance_status;
  GtkWidget            *balance_items;
  GtkWidget            *balance_spinner;
  GtkWidget            *balance_refresh;
  GtkWidget            *usage_range_box;
  GtkLabel             *usage_total_value;
  GtkLabel             *usage_total_sub;
  GtkLabel             *usage_requests_value;
  GtkLabel             *usage_requests_sub;
  GtkLabel             *usage_cache_value;
  GtkLabel             *usage_cache_sub;
  GtkLabel             *usage_comp_summary;
  GtkWidget            *usage_comp_bar;
  GtkWidget            *usage_swatch_hit;
  GtkWidget            *usage_swatch_miss;
  GtkWidget            *usage_swatch_out;
  GtkWidget            *usage_swatch_reason;
  GtkLabel             *usage_hit_value;
  GtkLabel             *usage_miss_value;
  GtkLabel             *usage_out_value;
  GtkLabel             *usage_reason_value;
  AdwPreferencesGroup  *models_group;
  GtkWidget            *clear_usage;

  gint64                comp_hit;
  gint64                comp_miss;
  gint64                comp_out;
  gint64                comp_reason;
  guint                 usage_range_index;
  GPtrArray            *model_rows; /* Borrowed rows owned by models_group. */
  GCancellable         *balance_cancel;
  gboolean              balance_loaded;
} UsagePageState;

#define CHAT_RENDER_WINDOW 30

#define CHAT_RESIDENT_LIMIT 4

extern App *app;
extern const Choice LANGUAGES[3];
extern const Choice EFFORTS[EFFORT_COUNT];
extern const FontSetting FONT_SETTINGS[2];

/* provider.c. Model lookups borrow from the current catalog. */
const Model  *model_lookup             (const gchar *ref);
const Choice *model_effort             (const Model *model,
                                        const gchar *preferred);
gboolean      model_can_cycle_effort   (const Model *model);
const gchar  *model_label              (const Model *model);
const Model  *model_at                 (guint        index);
guint         model_count              (void);
gboolean      model_matches_query      (const Model *model,
                                        const gchar *query);
void          load_providers           (void);
/* Borrow the configured DeepSeek base URL or the built-in default. */
const gchar  *deepseek_base_url        (void);
/* Return the owned DeepSeek balance endpoint URL. */
gchar        *deepseek_balance_url     (void);
gboolean      provider_valid           (const gchar *url,
                                        const gchar *key);
/* Return an owned message with credentials bound to this endpoint. */
SoupMessage  *provider_request         (const gchar *url,
                                        const gchar *key,
                                        gboolean     list);
void          setup_providers          (GtkBuilder  *builder);
void          refresh_providers_ui     (void);
void          refresh_choices          (void);

/* app.c */
void          app_clear                (void);
void          app_toast                (const gchar *msg);
void          app_toast_retry          (const gchar *msg);
void          app_toast_update         (const gchar *version,
                                        const gchar *url);
void          build_shell              (void);
void          clear_box_children       (GtkBox *box);
void          clear_edit               (Chat *chat);
/* Return the borrowed address of the active draft's owned image array. */
GPtrArray   **current_images           (void);
void          delete_chat              (const gchar *id);
/* Return a borrowed Choice entry from table, or NULL. */
const Choice *find_choice              (const Choice *table,
                                        guint         n,
                                        const gchar  *value);
/* Consume builder and return a floating GtkWidget. */
GtkWidget    *floating_builder_widget  (GtkBuilder *builder,
                                        GtkWidget  *widget);
int           gchat_main               (int     argc,
                                        gchar **argv);
void          invalidate_retry         (void);
gboolean      on_close                 (GtkWindow *window,
                                        gpointer   data);
void          on_model_choice          (GtkButton *button,
                                        gpointer   value);
void          on_new_chat              (void);
void          on_quit_action           (GSimpleAction *action,
                                        GVariant      *param,
                                        gpointer       data);
void          on_row_selected          (GtkListBox    *list,
                                        GtkListBoxRow *row,
                                        gpointer       data);
void          pause_search_for_write   (void);
void          rebuild_sidebar          (void);
void          register_actions         (GtkApplication *gtk_app);
void          restore_input            (void);
/* Return an owned title or resident message match, or NULL. */
gchar        *search_preview           (Chat   *chat,
                                        GRegex *regex);
void          unparent_popover_later   (GtkPopover *popover);
void          update_request_ui        (void);
void          toast_context_compressed (void);
gboolean      uses_macos_display       (void);
gboolean      web_tools_supported      (void);

/* image-cache.c */
void           clear_image_caches      (void);
/* Return an owned GtkFileFilter matching available image loaders. */
GtkFileFilter *image_file_filter_new   (void);
/* Store a borrowed static MIME string in *mime_out on cache hit. */
gboolean       image_meta_cache_lookup (const gchar  *path,
                                        const gchar **mime_out,
                                        gint         *longest_side_out,
                                        goffset      *file_size_out,
                                        gint64       *mtime_out);
/* Copy path and store borrowed static mime string. */
void           image_meta_cache_put    (const gchar *path,
                                        const gchar *mime,
                                        gint         longest_side,
                                        goffset      file_size,
                                        gint64       mtime);
/* Return owned attachment paths, or NULL for invalid IDs. */
gchar         *image_path              (const gchar *id);
gchar         *image_path_in_dir       (const gchar *dir,
                                        const gchar *id);
/* Return an owned ref to a cached GdkTexture, or NULL. */
GdkTexture    *image_texture_cache_get (const gchar *key,
                                        goffset      file_size,
                                        gint64       mtime);
/* Copy key and acquire a ref on texture. */
void           image_texture_cache_put (const gchar *key,
                                        GdkTexture  *texture,
                                        goffset      file_size,
                                        gint64       mtime);
/* Cancel any pending local attachment load bound to widget. */
void           image_cancel_load       (GtkWidget       *widget);
/* Load a high-resolution attachment (up to IMAGE_VIEWER_MAX_SIDE) into widget
   on the main loop without modifying thumbnail caches. Texture is borrowed. */
void           image_full_load         (GtkWidget       *widget,
                                        const gchar     *id,
                                        MdImageCallback  callback);
/* Load an uncropped attachment preview into widget on the main loop. Calls
   callback synchronously on a cache hit or missing file, or asynchronously on
   a cache miss (cancelling when widget is destroyed). Texture is borrowed. */
void           image_preview_load      (GtkWidget       *widget,
                                        const gchar     *id,
                                        MdImageCallback  callback);
/* Return a floating widget that cancels pending decoding on destruction. */
GtkWidget     *image_widget            (const gchar *id,
                                        gboolean     thumbnail);
/* Return an owned UUID and optionally append an owned thumbnail. */
gchar         *import_image            (GFile         *file,
                                        GCancellable  *cancellable,
                                        GPtrArray     *thumbnails,
                                        GError       **error);
void           on_attach_image         (GtkButton *button,
                                        gpointer   data);
void           on_input_paste          (GtkTextView *view,
                                        gpointer     data);
/* Return owned image bytes bounded by IMAGE_MAX_SIZE, or NULL. */
GBytes        *read_image_bytes        (GFile         *file,
                                        GCancellable  *cancellable,
                                        GError       **error);
/* Return an owned UUID and optionally append an owned thumbnail. */
gchar         *save_image_bytes        (GBytes        *bytes,
                                        GCancellable  *cancellable,
                                        GPtrArray     *thumbnails,
                                        GError       **error);
gboolean       stat_image_file         (const gchar *path,
                                        goffset     *size_out,
                                        gint64      *mtime_out);

/* selection.c */
void            cancel_scroll_updates           (void);
void            attach_chat_blank_selection     (GtkWidget *viewport,
                                                 GtkWidget *messages);
gboolean        chat_selection_begin            (ChatSelection   *state,
                                                 double           start_x,
                                                 double           start_y,
                                                 GdkModifierType  modifiers);
void            chat_selection_drag_update      (ChatSelection *state,
                                                 double         start_x,
                                                 double         start_y,
                                                 double         offset_x,
                                                 double         offset_y);
void            chat_selection_reset            (ChatSelection *state);
gboolean        chat_selection_scroll           (ChatSelection *state,
                                                 double         distance);
void            chat_selection_update           (ChatSelection *state,
                                                 double         x,
                                                 double         y);
void            clear_widget_selection          (GtkWidget *widget);
void            fit_input_height                (void);
void            invalidate_chat_gap_targets     (void);
void            on_chat_bar_enter               (GtkEventControllerMotion *m,
                                                 double                    x,
                                                 double                    y,
                                                 gpointer                  d);
void            on_chat_focus_changed           (GtkWindow  *window,
                                                 GParamSpec *pspec,
                                                 GtkWidget  *viewport);
void            on_content_changed              (GtkAdjustment *adj);
void            on_chat_realize                 (GtkWidget *window,
                                                 gpointer   data);
void            on_value_changed                (GtkAdjustment *adj);
void            preserve_scroll_position        (void);
void            scroll_to_message               (GtkWidget *bubble);
void            queue_input_fit                 (void);
void            refresh_input                   (gboolean reuse_context);
void            scroll_bottom                   (void);
gdouble         stick_bottom                    (Stick *stick);
void            stick_on_value_changed          (Stick *stick);
void            stick_queue_scroll              (Stick *stick);
void            stick_set_value                 (Stick  *stick,
                                                 gdouble value);
gboolean        stick_smooth_step               (Stick  *stick,
                                                 gint64  now);
void            stick_stop_smooth               (Stick *stick);
void            update_send_state               (void);
gboolean        widget_blocks_blank_selection   (GtkWidget *picked,
                                                 GtkWidget *viewport);

/* chat-view.c */
/* Take ownership of chat by appending it to app->chats. */
void          activate_new_chat              (Chat *chat);
guint         bubble_index                   (GtkWidget *bubble);
/* Return borrowed BubbleState owned by bubble. */
BubbleState  *bubble_state                   (GtkWidget *bubble);
void          cancel_history_scroll          (void);
void          clear_messages                 (void);
void          copy_context                   (Chat       *target,
                                              const Chat *source);
void          copy_messages                  (GPtrArray *target,
                                              GPtrArray *source,
                                              guint      count);
void          create_message_usage_popover   (GtkMenuButton *button,
                                              gpointer       data);
gboolean      ensure_chat_loaded             (Chat *chat);
void          finish_reply_ui                (void);
GtkWidget    *icon_button                    (const gchar *icon,
                                              gint         px,
                                              gboolean     compact,
                                              const gchar *tooltip);
void          invalidate_context_cache       (void);
GtkWidget    *last_message_bubble            (GtkWidget *messages);
guint         last_user_count                (const Chat *chat);
void          layout_user_bubble             (GtkWidget   *body,
                                              const gchar *content);
gboolean      message_is_read_only           (const Chat *chat,
                                              guint       index);
NavRowState  *nav_row_state                  (GtkWidget *row);
void          on_cancel_edit                 (GtkButton *button,
                                              gpointer   data);
void          on_delete_message              (GtkButton *button,
                                              gpointer   data);
void          on_edit_message                (GtkButton *button,
                                              gpointer   data);
void          on_fork_message                (GtkButton *button,
                                              gpointer   data);
void          on_message_nav_activate        (GtkListBox    *list,
                                              GtkListBoxRow *row,
                                              gpointer       data);
void          on_message_nav_latest          (GtkButton *button,
                                              gpointer   data);
void          on_message_nav_popover_show    (GtkWidget *popover,
                                              gpointer   data);
void          on_message_nav_search_activate (GtkSearchEntry *entry,
                                              gpointer        data);
void          on_message_nav_search_changed  (GtkEditable *entry,
                                              gpointer     data);
void          prepare_reply_ui               (guint    turns,
                                              gboolean rebuild);
void          queue_earlier_messages         (void);
void          read_only_notice               (void);
void          refresh_images                 (void);
void          refresh_summary_marker         (void);
void          render_chat                    (void);
void          render_history                 (guint count);
void          reset_token_estimate           (Chat *chat);
void          set_disclosure_expanded        (GtkWidget *root,
                                              gboolean   expanded);
void          sync_message_nav               (guint turns);
/* Return borrowed ThoughtState owned by revealer. */
ThoughtState *thought_state                  (GtkWidget *revealer);
/* Return an owned heading string for a thought disclosure. */
gchar        *thought_title                  (gdouble seconds);
/* Return a floating thought widget; view_out and title_out are borrowed. */
GtkWidget    *thought_widget                 (const gchar  *reasoning,
                                              gdouble       seconds,
                                              GtkWidget   **view_out,
                                              GtkWidget   **title_out);
void          update_bubble_actions          (GtkWidget *bubble);
void          update_title                   (void);

/* net.c */
gsize         advance_utf8_paced             (const GString *text,
                                              gsize          shown,
                                              gdouble       *carry,
                                              gdouble        dt);
/* Take ownership of summary and apply it to the compressed chat. */
void          apply_compression              (const Compression *compression,
                                              gchar             *summary);
guint         automatic_compression_boundary (ContextPrefix prefix,
                                              guint         turns,
                                              gint64        estimate);
gint64        calibrated_prompt              (gint64 estimate);
void          cancel_request_updates         (void);
/* Return an owned JSON request payload, or NULL on error. */
gchar        *chat_request_body              (ContextPrefix   prefix,
                                              guint           turns,
                                              const Message  *extra,
                                              gboolean        request_title,
                                              gsize          *len,
                                              GError        **error);
/* Persist the borrowed message and/or new summary before sending. */
gboolean      commit_turn                    (Message       *user_msg,
                                              ContextPrefix  prefix);
guint         compression_boundary           (ContextPrefix prefix,
                                              guint         count);
ContextPrefix context_prefix                 (const Chat *chat,
                                              guint       turns);
ContextUsage  context_usage                  (gboolean use_cache);
void          draw_context_ring              (GtkDrawingArea *area,
                                              cairo_t        *cr,
                                              int             width,
                                              int             height,
                                              gpointer        data);
void          drop_reply                     (void);
void          end_stream                     (void);
gint64        estimate_prompt                (ContextPrefix  prefix,
                                              guint          turns,
                                              const Message *extra);
gint64        estimate_text                  (const gchar *text);
void          fail_stream                    (const gchar *reason);
/* Return a borrowed choice JsonObject from response, or NULL. */
JsonObject   *first_choice                   (JsonObject *response);
/* Prepare the reply UI before starting a streaming request. */
void          request_begin                  (RequestPhase phase);
gboolean      request_busy                   (void);
/* Stop frame callbacks before releasing request resources. */
void          request_clear                  (void);
gboolean      request_locks_input            (void);
void          request_stop_for_close         (void);
/* Return owned formatted strings. */
gchar        *format_int64_grouped           (gint64 value);
gchar        *format_latest_reminder         (GDateTime   *now,
                                              const gchar *language);
gchar        *format_tokens_compact          (gint64 count);
/* Return an owned trimmed input string, or NULL when empty. */
gchar        *input_message                  (void);
guint         manual_compression_boundary    (void);
/* Return borrowed JSON members from obj, or NULL. */
JsonArray    *member_array                   (JsonObject  *obj,
                                              const gchar *name);
gboolean      member_bool                    (JsonObject  *obj,
                                              const gchar *name);
JsonObject   *member_object                  (JsonObject  *obj,
                                              const gchar *name);
const gchar  *member_string                  (JsonObject  *obj,
                                              const gchar *name);
const gchar  *model_display_name             (const gchar *model);
/* Return an owned Message ref populated from the active draft. */
Message      *new_user_message               (const gchar *text);
void          on_compress_clicked            (GtkButton *button,
                                              gpointer   data);
void          on_context_popover_show        (GtkWidget *popover,
                                              gpointer   data);
/* Return an owned JsonObject ref parsed from data, or NULL. */
JsonObject   *parse_response                 (const gchar *data,
                                              gssize       len);
/* Return an owned summary string parsed from bytes, or NULL. */
gchar        *parse_summary_response         (GBytes      *bytes,
                                              UsageRecord *usage,
                                              gboolean    *has_usage);
gboolean      parse_usage_object             (JsonObject  *response,
                                              UsageRecord *out);
/* Copy usage and its request metadata for the next session transaction. */
void          queue_usage                    (const UsageRecord *usage);
void          process_sse_event              (const gchar *event);
void          read_stream_bounded_async      (GInputStream        *stream,
                                              gsize                max_bytes,
                                              GCancellable        *cancellable,
                                              GAsyncReadyCallback  callback,
                                              gpointer             user_data);
/* Return owned bytes up to the bounded limit, or NULL on error. */
GBytes       *read_stream_bounded_finish     (GInputStream  *stream,
                                              GAsyncResult  *result,
                                              GError       **error);
void          refresh_chat_usage             (void);
void          refresh_context                (void);
void          regenerate                     (void);
gboolean      save_session                   (void);
void          send_message                   (void);
/* Return an owned shortened title string. */
gchar        *short_title                    (const gchar *text);
void          soup_send_bounded_async        (SoupSession         *session,
                                              SoupMessage         *msg,
                                              gsize                max_bytes,
                                              GCancellable        *cancellable,
                                              GAsyncReadyCallback  callback,
                                              gpointer             user_data);
/* Return owned response bytes up to max_bytes, or NULL on error. */
GBytes       *soup_send_bounded_finish       (SoupSession   *session,
                                              GAsyncResult  *result,
                                              GError       **error);
const gchar  *sse_data                       (const gchar *line);
void          stream_line_cb                 (GObject      *src,
                                              GAsyncResult *res,
                                              gpointer      data);
/* Return an owned JSON summary request payload, or NULL on error. */
gchar        *summary_request_body           (ContextPrefix   prefix,
                                              guint           until,
                                              gsize          *len,
                                              GError        **error);
const gchar  *system_prompt                  (const Chat *chat);
void          update_context_display         (gboolean use_cache);
gboolean      update_stream_frame            (GtkWidget     *widget,
                                              GdkFrameClock *clock,
                                              gpointer       data);
guint         usage_percent                  (gint64 part,
                                              gint64 total);

/* settings.c */
void               settings_toast             (GtkWidget   *source,
                                               const gchar *message);
void               apply_theme                (const gchar *name);
void               fetch_balance_url          (UsagePageState *page,
                                               const gchar    *url);
gboolean           font_family_valid          (const gchar *family);
double             font_size                  (const FontSetting *setting);
guint              load_context_keep_turns    (void);
guint              load_context_threshold     (void);
void               load_css                   (void);
gboolean           load_bool_preference       (const gchar *key,
                                               gboolean     fallback);
void               on_clear_usage_response    (AdwAlertDialog *alert,
                                               const gchar    *response,
                                               gpointer        data);
void               on_font_reset              (GtkButton *reset,
                                               gpointer   data);
void               on_language_selected       (GObject    *combo,
                                               GParamSpec *pspec,
                                               gpointer    data);
void               on_prompt_clicked          (GtkButton *button,
                                               gpointer   data);
void               on_prompt_response         (AdwAlertDialog *dialog,
                                               const gchar    *response,
                                               gpointer        data);
void               on_settings_clicked        (GtkButton *button,
                                               gpointer   data);
void               on_settings_key_apply      (AdwEntryRow *row,
                                               gpointer     data);
/* Free owned balance data returned by parse_balance_data(). */
void               balance_data_free          (BalanceData *data);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (BalanceData, balance_data_free)
/* Return owned parsed balance details, or NULL on invalid payload. */
BalanceData       *parse_balance_data         (GBytes *bytes);
void               render_balance_data        (UsagePageState    *page,
                                               const BalanceData *data);
void               prompt_api_key             (void);
/* Return borrowed PromptEditorState owned by dialog. */
PromptEditorState *prompt_editor_state        (AdwAlertDialog *dialog);
void               refresh_default_prompt_row (AdwActionRow *row);
void               refresh_message_fonts      (void);
gboolean           save_api_key               (const gchar *key);
gboolean           save_deepseek_url          (const gchar *url,
                                               gboolean    *invalid);
PromptMode         selected_prompt_mode       (AdwAlertDialog *dialog);
void               setup_combo_preference     (GtkBuilder   *builder,
                                               const gchar  *key,
                                               const Choice *choices,
                                               guint         count,
                                               GCallback     callback);
/* Borrow setting, key, and saved; they must outlive the dialog. */
void               setup_font_settings        (GtkBuilder        *builder,
                                               const FontSetting *setting);
void               setup_proxy_settings       (GtkBuilder *builder);
void               setup_switch_preference    (GtkBuilder  *builder,
                                               const gchar *key,
                                               gboolean    *saved);
void               setup_uint_preference      (GtkBuilder  *builder,
                                               const gchar *key,
                                               guint       *saved);
/* Return borrowed UsagePageState owned by dialog. */
UsagePageState    *setup_usage_page           (GtkBuilder           *builder,
                                               AdwPreferencesDialog *dialog);
gint64             usage_range_since          (const gchar *range,
                                               GDateTime   *now);

/* update.c */
void        cancel_update_check   (void);
void        check_updates_url     (const gchar *url,
                                   gboolean     manual);
void        open_update_url       (const gchar *url,
                                   GtkWindow   *parent);
/* Return an owned UpdateInfo parsed from a GitHub release response, or NULL. */
UpdateInfo *parse_update_release  (GBytes *bytes);
void        schedule_update_check (void);
void        setup_update_ui       (GtkBuilder           *builder,
                                   AdwPreferencesDialog *dialog);
gboolean    update_check_due      (gint64 now_sec);
void        update_clear          (void);
void        update_info_free      (UpdateInfo *info);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (UpdateInfo, update_info_free)
gboolean    update_is_newer       (const gchar *current,
                                   const gchar *candidate);
gboolean    update_parse_version  (const gchar *text,
                                   guint        parts[3]);
gboolean    update_url_valid      (const gchar *url);
