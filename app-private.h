/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "md.h"
#include "store.h"

#include <adwaita.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#define API_URL "https://api.deepseek.com/chat/completions"
#define BALANCE_URL "https://api.deepseek.com/user/balance"

#define CHAT_BAR_FADE_MS 1200
#define STREAM_MIN_CHARS_PER_SEC 45.0
#define STREAM_CATCHUP_TAU 0.09
#define STICK_SMOOTH_RATE 18.0
#define SURFACE_SCROLL_SCALE 1.5
#define SURFACE_SCROLL_FRICTION 4.8
#define SURFACE_SCROLL_STOP_VELOCITY 60.0
#define SURFACE_SCROLL_IDLE_MS 100
#define MACOS_CLICK_GUARD_GRACE_US (100 * G_TIME_SPAN_MILLISECOND)
#define INPUT_MIN_HEIGHT 92
#define INPUT_MAX_HEIGHT 210
#define ATTACHMENT_THUMB_SIZE 64
#define IMAGE_MAX_SIZE (8 * 1024 * 1024)
#define BALANCE_MAX_BYTES (64 * 1024)
#define SUMMARY_MAX_BYTES (256 * 1024)
#define REQUEST_MAX_SIZE (48 * 1024 * 1024)
#define REQUEST_MAX_IMAGES 600
#define CONTEXT_DEFAULT_THRESHOLD 64000
#define CONTEXT_MIN_THRESHOLD 1024
#define CONTEXT_MAX_THRESHOLD 1000000
#define CONTEXT_DEFAULT_KEEP_TURNS 2
#define CONTEXT_MAX_KEEP_TURNS 100
#define SUMMARY_MAX_TOKENS 4096
#define SUMMARY_MODEL "deepseek-flash"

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

typedef struct
{
  GtkWidget    *window, *toasts, *split;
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
  GtkWidget    *reply_bubble, *reply_body, *reply_label;
  GtkWidget    *reason_box, *reason_view, *reason_title;

  Message      *reply_msg; /* Owned pending reply while streaming, or NULL. */
  MdStream     *reply_stream;
  GString      *answer, *reasoning;
  GQueue        pending_toasts;
  gchar        *reply_title;
  gchar        *reply_usage_model;
  UsageRecord   reply_usage;
  gboolean      reply_has_usage;
  GPtrArray    *pending_usage; /* Owned UsageRecord copies until commit. */
  guint         usage_retry_source;
  guint         reply_base;
  gboolean      reply_committed, reply_truncated;
  gchar        *retry_chat_id;
  Message      *retry_last; /* Owned ref to last message at retry toast. */
  guint64       retry_token;
  guint64       retry_active;
  SoupSession  *session;
  GCancellable *cancel, *image_cancel, *search_cancel;
  guint         search_restart_source;
  gboolean      preparing_close;

  sqlite3      *db;
  GPtrArray    *chats, *deleted_chat_ids;
  Chat         *chat;

  gchar        *model, *effort, *api_key;

  gchar        *default_system_prompt;
  guint         context_threshold, context_keep_turns;
  gboolean      auto_compact;

  gchar        *kill_text;
  gboolean      append_kill;

  gboolean      busy, syncing, preedit, closing, save_failed;
  gboolean      web_enabled, auto_title, confirm_delete_chat, latest_reminder;
  gboolean      auto_load_images;
  gboolean      request_title, compacting, encoding;

  Stick         chat_stick;
  Stick         input_stick;
  guint         focus_source;
  guint         chat_bar_timer;
  guint         fit_source;
  guint         fit_retry_timer;
  guint         sync_frames_left;
  guint         sync_tick;
  guint         sync_retry_timer;
  guint         reflow_timers[3];
  guint         draft_save_source;
  guint         earlier_load_source;
  guint         preserve_scroll_source;
  guint         deferred_jump_tick;
  guint         rendered_from;
  guint         rendered_count;
  gboolean      preserve_scroll_on_prepend;
  gdouble       earlier_anchor_upper;
  gdouble       earlier_anchor_value;
  guint         stream_tick;
  gint64        stream_last_frame;
  gsize         answer_shown;
  gsize         reasoning_shown;
  gdouble       answer_carry;
  gdouble       reasoning_carry;
  guint         web_searches, web_reads;
  gint64        request_token_estimate;
  gint64        request_started;
  gdouble       thought_seconds; /* Store the first content token's arrival
                                    time; use 0 while thinking. */
  gdouble       context_fraction;
  guint64       chat_use_seq;
  int           input_height_request;
  ContextCache  context_cache;
} App;

typedef struct
{
  GtkWidget     *widget; /* Borrowed; owns this struct via object data. */
  GtkAdjustment *adj;    /* Owned; keeps the adjustment alive until free. */

  gulong         value_changed_id;
  guint          tick_id;

  gboolean       active;
  gboolean       applying;

  guint32        last_time;
  gdouble        velocity;

  gint64         decel_start;
  gdouble        decel_origin;
} SurfaceScroll;

typedef struct
{
  GdkModifierType pressed_mask;
  gint64          dropped_since;
} MacosClickGuard;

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
  GtkWidget               *copy;         /* Borrowed child of actions. */
  GtkWidget               *usage_button; /* Borrowed child of actions. */
  GtkEventControllerFocus *focus;        /* Borrowed controller on bubble. */
  Message                 *copy_msg;     /* Owned ref for copy action. */
  Message                 *usage_msg;    /* Owned ref for lazy usage popover. */
  guint                    index;
  gboolean                 hovered;
} BubbleState;

typedef enum
{
  CHANGE_MESSAGE = 1,
  REGENERATE_MESSAGE,
} MessageChange;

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
  guint         turns;
  guint         until;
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
  AdwPreferencesDialog *dialog;
  AdwActionRow         *balance_row;
  GtkWidget            *balance_spinner;
  GtkWidget            *balance_refresh;
  AdwComboRow          *usage_range;
  AdwActionRow         *usage_requests;
  GtkLabel             *usage_requests_value;
  AdwActionRow         *usage_input;
  GtkLabel             *usage_input_value;
  AdwActionRow         *usage_output;
  GtkLabel             *usage_output_value;
  AdwActionRow         *usage_total;
  GtkLabel             *usage_total_value;
  AdwPreferencesGroup  *models_group;
  GtkWidget            *clear_usage;

  GPtrArray            *model_rows; /* Borrowed rows owned by models_group. */
  GCancellable         *balance_cancel;
  guint64               balance_seq;
  gboolean              balance_loaded;
} UsagePageState;

#define CHAT_RENDER_WINDOW 30

#define CHAT_RESIDENT_LIMIT 4

extern App *app;
extern const Choice MODELS[2];
extern const Choice LANGUAGES[3];
extern const FontSetting FONT_SETTINGS[2];

/* app.c */
void          app_toast                (const gchar *msg);
void          app_toast_retry          (const gchar *msg);
void          build_shell              (void);
void          cancel_ui_updates        (void);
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
void          on_retry_action          (GSimpleAction *action,
                                        GVariant      *param,
                                        gpointer       data);
void          on_row_selected          (GtkListBox    *list,
                                        GtkListBoxRow *row,
                                        gpointer       data);
void          pause_search_for_write   (void);
void          rebuild_sidebar          (void);
void          restore_input            (void);
/* Return an owned title or resident message match, or NULL. */
gchar        *search_preview           (Chat   *chat,
                                        GRegex *regex);
void          set_busy                 (gboolean busy);
void          toast_context_compressed (void);
gboolean      uses_macos_display       (void);
gboolean      web_tools_supported      (void);

/* image-cache.c */
void           clear_image_caches      (void);
/* Return an owned GdkPixbuf; *mime receives a borrowed static string. */
GdkPixbuf     *decode_image            (GBytes       *bytes,
                                        const gchar **mime,
                                        gint         *longest_side,
                                        GError      **error);
/* Return an owned GtkFileFilter matching available image loaders. */
GtkFileFilter *image_file_filter_new   (void);
gboolean       image_format_available  (const gchar *name);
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
void            attach_chat_blank_selection     (GtkWidget *viewport,
                                                 GtkWidget *messages);
void            attach_macos_click_guard        (GtkWidget *widget);
void            attach_macos_surface_scroll     (GtkScrolledWindow *scroller);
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
gboolean        fit_input_height                (void);
void            invalidate_chat_gap_targets     (void);
GdkModifierType macos_click_button_mask         (guint button);
gboolean        macos_click_guard_filter_motion (MacosClickGuard *guard,
                                                 GdkModifierType  state,
                                                 gint64           now);
void            macos_click_guard_reset         (MacosClickGuard *guard);
void            on_chat_bar_enter               (GtkEventControllerMotion *m,
                                                 double                    x,
                                                 double                    y,
                                                 gpointer                  d);
void            on_chat_focus_changed           (GtkWindow  *window,
                                                 GParamSpec *pspec,
                                                 GtkWidget  *viewport);
void            on_content_changed              (GtkAdjustment *adj);
void            on_value_changed                (GtkAdjustment *adj);
void            refresh_input                   (gboolean reuse_context);
void            schedule_geometry_sync          (void);
void            scroll_bottom                   (void);
gdouble         stick_bottom                    (Stick *stick);
void            stick_on_value_changed          (Stick *stick);
void            stick_queue_scroll              (Stick *stick);
gboolean        stick_smooth_step               (Stick  *stick,
                                                 gint64  now);
void            stick_stop_smooth               (Stick *stick);
void            stop_preserve_scroll            (void);
gboolean        stop_preserve_scroll_cb         (gpointer data);
gboolean        surface_scroll_move             (SurfaceScroll *scroll,
                                                 guint32        time,
                                                 gdouble        delta_y);
gboolean        surface_scroll_step             (SurfaceScroll *scroll,
                                                 gint64         now);
void            update_send_state               (void);
gboolean        widget_blocks_blank_selection   (GtkWidget *picked,
                                                 GtkWidget *viewport);

/* chat-view.c */
/* Take ownership of chat by appending it to app->chats. */
void          activate_new_chat              (Chat *chat);
void          add_bubble_change_action       (GtkWidget     *bubble,
                                              const gchar   *icon,
                                              const gchar   *tooltip,
                                              GCallback      callback,
                                              MessageChange  change);
void          add_fork_action                (GtkWidget *bubble);
/* Acquire a ref on msg for the bubble's lazy usage popover. */
void          add_usage_action               (GtkWidget *bubble,
                                              Message   *msg);
guint         bubble_index                   (GtkWidget *bubble);
/* Return a floating message bubble widget. */
GtkWidget    *bubble_new                     (const gchar *role);
/* Return borrowed BubbleState owned by bubble. */
BubbleState  *bubble_state                   (GtkWidget *bubble);
gboolean      can_regenerate_last_user       (const Chat *chat);
void          clear_deferred_jump            (void);
void          clear_messages                 (void);
void          clear_reflow_timers            (void);
void          copy_context                   (Chat       *target,
                                              const Chat *source);
void          copy_messages                  (GPtrArray *target,
                                              GPtrArray *source,
                                              guint      count);
gboolean      ensure_chat_loaded             (Chat *chat);
void          ensure_message_usage_popover   (GtkMenuButton *button);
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
void          on_regenerate_message          (GtkButton *button,
                                              gpointer   data);
void          prepend_earlier_messages       (guint    target_from,
                                              gboolean preserve_scroll);
void          queue_earlier_messages         (void);
void          read_only_notice               (void);
void          refresh_images                 (void);
void          refresh_summary_marker         (void);
void          remove_regenerate_actions      (GtkWidget *bubble);
void          render_chat                    (void);
void          render_citations               (GtkBox        *body,
                                              const Message *msg);
void          render_history                 (guint count);
void          render_message_bubble          (guint  index,
                                              guint  count,
                                              guint *turn);
void          render_reply_notice            (GtkBox        *body,
                                              const Message *msg);
void          reset_token_estimate           (Chat *chat);
/* Acquire a ref on msg for the bubble's copy action. */
void          set_copy_message               (GtkWidget *bubble,
                                              Message   *msg);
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
void          update_bubble_permissions      (GtkWidget *bubble,
                                              gboolean   can_regenerate);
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
void          cancel_stream_update           (void);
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
void          end_compression                (void);
void          end_encoding                   (void);
void          end_stream                     (void);
gint64        estimate_prompt                (ContextPrefix  prefix,
                                              guint          turns,
                                              const Message *extra);
gint64        estimate_text                  (const gchar *text);
void          fail_stream                    (const gchar *reason);
/* Return a borrowed choice JsonObject from response, or NULL. */
JsonObject   *first_choice                   (JsonObject *response);
void          flush_stream                   (void);
/* Return owned formatted strings. */
gchar        *format_int64_grouped           (gint64 value);
gchar        *format_latest_reminder         (GDateTime   *now,
                                              const gchar *language);
gchar        *format_token_count             (guint64 count);
gchar        *format_tokens_compact          (gint64 count);
/* Return an owned trimmed input string, or NULL when empty. */
gchar        *input_message                  (void);
guint         manual_compression_boundary    (void);
/* Return borrowed JSON members from obj, or NULL. */
JsonArray    *member_array                   (JsonObject  *obj,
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
void          prepare_reply_ui               (Message *reply_msg,
                                              guint    turns,
                                              gboolean rebuild);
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
void               apply_theme                (const gchar *name);
void               fetch_balance_url          (UsagePageState *page,
                                               const gchar    *url);
gboolean           font_family_valid          (const gchar *family);
double             font_size                  (const FontSetting *setting);
guint              load_context_keep_turns    (void);
guint              load_context_threshold     (void);
void               load_css                   (void);
gboolean           load_disabled_preference   (const gchar *key);
gboolean           load_enabled_preference    (const gchar *key);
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
/* Return an owned formatted balance string, or NULL. */
gchar             *parse_balance_response     (GBytes *bytes);
void               prompt_api_key             (void);
/* Return borrowed PromptEditorState owned by dialog. */
PromptEditorState *prompt_editor_state        (AdwAlertDialog *dialog);
void               refresh_default_prompt_row (AdwActionRow *row);
void               refresh_message_fonts      (void);
gboolean           save_api_key               (const gchar *key);
PromptMode         selected_prompt_mode       (AdwAlertDialog *dialog);
void               setup_combo_preference     (GtkBuilder   *builder,
                                               const gchar  *key,
                                               const Choice *choices,
                                               guint         count,
                                               GCallback     callback);
/* Borrow setting, key, and saved; they must outlive the dialog. */
void               setup_font_settings        (GtkBuilder        *builder,
                                               const FontSetting *setting);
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
