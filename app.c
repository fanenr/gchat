/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"
#ifdef __APPLE__
#include "macos-bundle.h"
#endif
#include "proxy-private.h"

#ifdef GDK_WINDOWING_MACOS
#include <gdk/macos/gdkmacos.h>
#endif
#if defined (GCHAT_APPIMAGE) || defined (__APPLE__)
#include <gtksourceview/gtksource.h>
#endif
#include <unistd.h>

/* Keep content aligned and transition smoothly from 85% to 65%. */
typedef struct
{
  GtkWidget parent_instance;
} ChatWidth;

typedef struct
{
  GtkWidget *child; /* Owned through GTK parenting. */
} ChatWidthPrivate;

typedef GtkWidgetClass ChatWidthClass;

G_DEFINE_TYPE_WITH_PRIVATE (ChatWidth, chat_width, GTK_TYPE_WIDGET)

static int
chat_width_for (int width)
{
  double progress = CLAMP ((width - 760) / 440.0, 0.0, 1.0);
  double fraction = 0.85 * (1.0 - progress) + 0.65 * progress;
  /* The child has 16px margins on both sides. */
  return MIN (width, (int) (width * fraction) + 32);
}

static GtkSizeRequestMode
chat_width_get_request_mode (GtkWidget *widget G_GNUC_UNUSED)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
chat_width_measure (GtkWidget      *widget,
                    GtkOrientation  orientation,
                    int             for_size,
                    int            *minimum,
                    int            *natural,
                    int            *minimum_baseline,
                    int            *natural_baseline)
{
  ChatWidthPrivate *priv = chat_width_get_instance_private (
      (ChatWidth *) widget);
  if (priv->child == NULL)
    return;
  if (orientation == GTK_ORIENTATION_VERTICAL && for_size >= 0)
    for_size = chat_width_for (for_size);
  gtk_widget_measure (priv->child, orientation, for_size, minimum, natural,
                      minimum_baseline, natural_baseline);
}

static void
chat_width_size_allocate (GtkWidget *widget,
                          int        width,
                          int        height,
                          int        baseline)
{
  ChatWidthPrivate *priv = chat_width_get_instance_private (
      (ChatWidth *) widget);
  if (priv->child == NULL)
    return;
  int child_width = chat_width_for (width);
  GtkAllocation allocation = { (width - child_width) / 2, 0,
                               child_width, height };
  gtk_widget_size_allocate (priv->child, &allocation, baseline);
}

static void
chat_width_snapshot (GtkWidget   *widget,
                     GtkSnapshot *snapshot)
{
  ChatWidthPrivate *priv = chat_width_get_instance_private (
      (ChatWidth *) widget);
  if (priv->child != NULL)
    gtk_widget_snapshot_child (widget, priv->child, snapshot);
}

static void
chat_width_dispose (GObject *object)
{
  ChatWidthPrivate *priv = chat_width_get_instance_private (
      (ChatWidth *) object);
  g_clear_pointer (&priv->child, gtk_widget_unparent);
  G_OBJECT_CLASS (chat_width_parent_class)->dispose (object);
}

static void
chat_width_class_init (ChatWidthClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  G_OBJECT_CLASS (klass)->dispose = chat_width_dispose;
  widget_class->get_request_mode = chat_width_get_request_mode;
  widget_class->measure = chat_width_measure;
  widget_class->size_allocate = chat_width_size_allocate;
  widget_class->snapshot = chat_width_snapshot;
}

static void
chat_width_init (ChatWidth *self G_GNUC_UNUSED)
{
}

static void
wrap_chat_width (AdwBin *host)
{
  GtkWidget *child = adw_bin_get_child (host);
  g_autoptr (GtkWidget) owned_child = g_object_ref (child);
  adw_bin_set_child (host, NULL);
  ChatWidth *wrapper = g_object_new (chat_width_get_type (), NULL);
  ChatWidthPrivate *priv = chat_width_get_instance_private (wrapper);
  priv->child = owned_child;
  gtk_widget_set_parent (owned_child, GTK_WIDGET (wrapper));
  adw_bin_set_child (host, GTK_WIDGET (wrapper));
}

App *app;

void
clear_box_children (GtkBox *box)
{
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (box))) != NULL)
    gtk_box_remove (box, child);
}

GtkWidget *
floating_builder_widget (GtkBuilder *builder,
                         GtkWidget  *widget)
{
  g_object_ref (widget);
  g_object_unref (builder);
  g_object_force_floating (G_OBJECT (widget));
  return widget;
}

/* Return the address of the active draft's owned image array. */
GPtrArray **
current_images (void)
{
  return app->chat->edit_from == G_MAXUINT ? &app->chat->draft_images
                                           : &app->chat->edit_images;
}

void
clear_edit (Chat *chat)
{
  chat->edit_from = G_MAXUINT;
  chat->dirty = TRUE;
  g_free (chat->edit_text);
  chat->edit_text = g_strdup ("");
  g_clear_pointer (&chat->edit_images, g_ptr_array_unref);
}

const Choice *
find_choice (const Choice *table,
             guint         n,
             const gchar  *value)
{
  for (guint i = 0; i < n; i++)
    {
      if (g_strcmp0 (table[i].value, value) == 0)
        return &table[i];
    }
  return NULL;
}

gboolean
web_tools_supported (void)
{
  const Model *model = model_lookup (app->model);
  return model != NULL && model->web_tools;
}

gboolean
uses_macos_display (void)
{
#ifdef GDK_WINDOWING_MACOS
  return app->window != NULL &&
         GDK_IS_MACOS_DISPLAY (gtk_widget_get_display (app->window));
#else
  return FALSE;
#endif
}

static const gchar *
shortcut_modifier_label (void)
{
  return uses_macos_display () ? "Cmd" : "Ctrl";
}

/* Return an owned hint formatted with the platform shortcut modifier. */
static gchar *
format_shortcut_hint (const gchar *format)
{
  return g_strdup_printf (format, shortcut_modifier_label ());
}

static void
set_shortcut_tooltip (GtkWidget   *widget,
                      const gchar *format)
{
  g_autofree gchar *hint = format_shortcut_hint (format);
  gtk_widget_set_tooltip_text (widget, hint);
}

/* Consume the toast, deferring window notifications while a dialog is open. */
static void
show_window_toast (AdwToast *toast)
{
  adw_toast_set_use_markup (toast, FALSE);
  if (app->window != NULL &&
      adw_application_window_get_visible_dialog (
          ADW_APPLICATION_WINDOW (app->window)) != NULL)
    {
      g_queue_push_tail (&app->pending_toasts, toast);
      return;
    }
  adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (app->toasts), toast);
}

static void
on_visible_dialog_changed (GObject    *window,
                           GParamSpec *pspec G_GNUC_UNUSED,
                           gpointer    data G_GNUC_UNUSED)
{
  if (app->closing)
    return;
  while (!g_queue_is_empty (&app->pending_toasts) &&
         adw_application_window_get_visible_dialog (
             ADW_APPLICATION_WINDOW (window)) == NULL)
    {
      adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (app->toasts),
                                   g_queue_pop_head (&app->pending_toasts));
    }
}

void
app_toast (const gchar *msg)
{
  if (app != NULL && !app->closing && app->toasts != NULL)
    show_window_toast (adw_toast_new (msg));
}

void
toast_context_compressed (void)
{
  if (app == NULL || app->closing || app->toasts == NULL)
    return;
  AdwToast *toast =
      adw_toast_new (_ ("Context compressed. Original messages were kept"));
  adw_toast_set_timeout (toast, 8);
  show_window_toast (toast);
}

static void
on_update_toast_clicked (AdwToast *toast,
                         gpointer  data G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    return;
  const gchar *url = g_object_get_data (G_OBJECT (toast), "update-url");
  open_update_url (url,
                   app->window != NULL ? GTK_WINDOW (app->window) : NULL);
}

void
app_toast_update (const gchar *version,
                  const gchar *url)
{
  if (app == NULL || app->closing || app->toasts == NULL ||
      version == NULL || !update_url_valid (url))
    {
      return;
    }
  g_autofree gchar *msg = g_strdup_printf (_ ("gchat %s is available"),
                                           version);
  AdwToast *toast = adw_toast_new (msg);
  g_object_set_data_full (G_OBJECT (toast), "update-url", g_strdup (url),
                          g_free);
  adw_toast_set_button_label (toast, _ ("View"));
  adw_toast_set_timeout (toast, 8);
  g_signal_connect (toast, "button-clicked",
                    G_CALLBACK (on_update_toast_clicked), NULL);
  show_window_toast (toast);
}

void
invalidate_retry (void)
{
  g_clear_weak_pointer (&app->retry_toast);
}

static void
on_retry_clicked (AdwToast *toast,
                  gpointer  data G_GNUC_UNUSED)
{
  if (app == NULL || app->closing || toast != app->retry_toast)
    return;

  /* Each session owns distinct messages, even when forked. */
  GPtrArray *messages = app->chat->messages;
  Message *last = g_object_get_data (G_OBJECT (toast), "retry-last");
  if (messages->len > 0 &&
      g_ptr_array_index (messages, messages->len - 1) == last)
    {
      regenerate ();
    }
}

/* Add a "Retry" button on failure so the user does not retype the prompt. */
void
app_toast_retry (const gchar *msg)
{
  if (app == NULL || app->closing || app->toasts == NULL)
    return;
  GPtrArray *messages = app->chat->messages;
  Message *last = g_ptr_array_index (messages, messages->len - 1);
  AdwToast *toast = adw_toast_new (msg);
  g_set_weak_pointer (&app->retry_toast, toast);
  g_object_set_data_full (G_OBJECT (toast), "retry-last", message_ref (last),
                          (GDestroyNotify) message_unref);
  g_signal_connect (toast, "button-clicked", G_CALLBACK (on_retry_clicked),
                    NULL);
  adw_toast_set_button_label (toast, _ ("Retry"));
  adw_toast_set_timeout (toast, 8);
  show_window_toast (toast);
}

/* ---------- sidebar ---------- */

static void     finish_row_rename          (gboolean commit,
                                            gboolean restore_focus);
static void     queue_search_refresh       (void);
static gboolean sidebar_interaction_active (void);

static gboolean
rename_active (void)
{
  return app->rename.row != NULL && app->rename.finish_source == 0;
}

static gboolean
has_search_query (void)
{
  if (app->search == NULL)
    return FALSE;
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (app->search));
  g_autofree gchar *query = g_strstrip (g_strdup (text));
  return *query != '\0';
}

void
update_request_ui (void)
{
  gboolean busy = request_busy ();
  if (busy)
    finish_row_rename (app->rename.finish_source != 0, FALSE);
  gtk_button_set_icon_name (GTK_BUTTON (app->send),
                            busy ? "process-stop-symbolic" : "go-up-symbolic");
  if (busy)
    {
      const gchar *tooltip = app->request.phase == REQUEST_COMPRESSING
                                 ? _ ("Stop compressing (%s+.)")
                                 : _ ("Stop generating (%s+.)");
      set_shortcut_tooltip (app->send, tooltip);
    }
  else
    {
      gtk_widget_set_tooltip_text (app->send, _ ("Send"));
    }
  gtk_widget_set_sensitive (app->sidebar_list, !busy);
  gtk_widget_set_sensitive (app->search, !busy);
  gtk_widget_set_sensitive (app->model_chip, !busy);
  gtk_widget_set_sensitive (app->web_toggle, !busy);
  gtk_widget_set_sensitive (app->new_btn, !busy);
  gtk_widget_set_sensitive (app->context_menu, !busy);
  if (app->attach != NULL)
    gtk_widget_set_sensitive (app->attach, !busy);
  refresh_providers_ui ();
  update_send_state ();
  refresh_context ();
}

static gboolean
same_day (GDateTime *a,
          GDateTime *b)
{
  return g_date_time_get_year (a) == g_date_time_get_year (b) &&
         g_date_time_get_month (a) == g_date_time_get_month (b) &&
         g_date_time_get_day_of_month (a) == g_date_time_get_day_of_month (b);
}

static const gchar *
chat_group_label (gint64     created,
                  GDateTime *now,
                  GDateTime *yday)
{
  g_autoptr (GDateTime) day =
      created > 0 ? g_date_time_new_from_unix_local (created / 1000) : NULL;
  const gchar *label = _ ("Earlier");
  if (day != NULL)
    {
      if (same_day (now, day))
        label = _ ("Today");
      else if (same_day (yday, day))
        label = _ ("Yesterday");
    }
  return label;
}

static gint
cmp_chat_desc (gconstpointer a,
               gconstpointer b)
{
  const Chat *x = *(Chat *const *) a;
  const Chat *y = *(Chat *const *) b;
  if (x->pinned != y->pinned)
    return x->pinned ? -1 : 1;
  if (x->created == y->created)
    return 0;
  return x->created > y->created ? -1 : 1;
}

static void
sidebar_add_group (const gchar *text)
{
  GtkWidget *row = gtk_list_box_row_new ();
  gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_widget_add_css_class (row, "sidebar-group");
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), label);
  gtk_list_box_append (GTK_LIST_BOX (app->sidebar_list), row);
}

static gchar *
format_search_excerpt (const gchar *text,
                       GRegex      *regex)
{
  g_autoptr (GMatchInfo) match = NULL;
  if (!g_regex_match (regex, text, 0, &match))
    return NULL;
  gint pos = 0;
  g_match_info_fetch_pos (match, 0, &pos, NULL);
  /* The excerpt starts at the match, so the narrow sidebar does not cut the
     keyword behind an ellipsis. */
  const gchar *start = text + pos;
  const gchar *end = start;
  for (guint chars = 0; chars < 120 && *end != '\0'; chars++)
    end = g_utf8_next_char (end);
  g_autofree gchar *excerpt = g_strndup (start, end - start);
  g_strdelimit (excerpt, "\r\n\t", ' ');
  return g_strdup_printf ("%s%s%s", start > text ? "…" : "", excerpt,
                          *end ? "…" : "");
}

/* NULL means no match, an empty string means the title matched, otherwise an
   excerpt around the body match. */
gchar *
search_preview (Chat   *chat,
                GRegex *regex)
{
  if (g_regex_match (regex, *chat->title ? chat->title : _ ("New chat"), 0,
                     NULL))
    {
      return g_strdup ("");
    }
  if (chat->messages == NULL)
    return NULL;
  for (guint i = 0; i < chat->messages->len; i++)
    {
      const Message *msg = g_ptr_array_index (chat->messages, i);
      gchar *excerpt = format_search_excerpt (msg->content, regex);
      if (excerpt != NULL)
        return excerpt;
    }
  return NULL;
}

static gboolean
sidebar_menu_open (void)
{
  if (app->sidebar_list == NULL)
    return FALSE;
  for (GtkWidget *child = gtk_widget_get_first_child (app->sidebar_list);
       child != NULL; child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LIST_BOX_ROW (child) &&
          g_object_get_data (G_OBJECT (child), "context-menu") != NULL)
        {
          return TRUE;
        }
    }
  return FALSE;
}

static gboolean
sidebar_interaction_active (void)
{
  return rename_active () || sidebar_menu_open ();
}

static gboolean
release_object_idle (gpointer data)
{
  g_object_unref (data);
  return G_SOURCE_REMOVE;
}

/* Keep popover alive until gtk_popover_popdown() finishes cascade_popdown()
   after emitting "closed". */
void
unparent_popover_later (GtkPopover *popover)
{
  g_idle_add_full (G_PRIORITY_HIGH_IDLE, release_object_idle,
                   g_object_ref (popover), NULL);
  gtk_widget_unparent (GTK_WIDGET (popover));
}

static void
close_row_menu (GtkPopover *popover,
                gpointer    data G_GNUC_UNUSED)
{
  GtkWidget *row = gtk_widget_get_parent (GTK_WIDGET (popover));
  if (row != NULL)
    {
      gtk_widget_remove_css_class (row, "has-open-popup");
      g_object_set_data (G_OBJECT (row), "context-menu", NULL);
      unparent_popover_later (popover);
      if (app != NULL && !app->preparing_close && !app->closing &&
          app->sidebar_search.pending && !sidebar_interaction_active ())
        {
          queue_search_refresh ();
        }
    }
}

static void
on_row_unmap (GtkWidget *row,
              gpointer   data G_GNUC_UNUSED)
{
  if (app != NULL && app->rename.row == row)
    finish_row_rename (app->rename.finish_source != 0, FALSE);
  GtkPopover *popover = g_object_get_data (G_OBJECT (row), "context-menu");
  if (popover != NULL)
    close_row_menu (popover, NULL);
}

static gboolean
chat_is_blank (const Chat *chat)
{
  guint msg_count = chat->messages != NULL ? chat->messages->len
                                           : chat->message_count;
  return !*chat->title && !chat->pinned && msg_count == 0 && !*chat->draft &&
         chat->draft_images == NULL && chat->system_prompt == NULL;
}

/* Return the active blank session, or the newest blank one in the list. */
static Chat *
find_blank_chat (void)
{
  if (chat_is_blank (app->chat))
    return app->chat;

  Chat *best = NULL;
  for (guint i = 0; i < app->chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (app->chats, i);
      if (!chat_is_blank (chat))
        continue;
      if (best == NULL || chat->created > best->created)
        best = chat;
    }
  return best;
}

static gboolean
modal_open (void)
{
  return app->viewer != NULL ||
         adw_application_window_get_visible_dialog (
             ADW_APPLICATION_WINDOW (app->window)) != NULL;
}

void
on_new_chat (void)
{
  if (request_busy () || modal_open ())
    return;
  gtk_editable_set_text (GTK_EDITABLE (app->search), "");
  Chat *blank = find_blank_chat ();
  if (blank != NULL)
    {
      if (blank != app->chat)
        {
          if (!ensure_chat_loaded (blank))
            {
              activate_new_chat (chat_new_empty ());
              return;
            }
          blank->created = g_get_real_time () / 1000;
          blank->dirty = TRUE;
          app->chat = blank;
          rebuild_sidebar ();
          render_chat ();
          save_session ();
        }
      gtk_widget_grab_focus (app->input);
      return;
    }
  activate_new_chat (chat_new_empty ());
}

static void
on_new_chat_clicked (GtkButton *button G_GNUC_UNUSED,
                     gpointer   data G_GNUC_UNUSED)
{
  on_new_chat ();
}

static GtkWidget *
sidebar_row_for_chat (const Chat *chat)
{
  if (chat == NULL || app->sidebar_list == NULL)
    return NULL;
  for (GtkWidget *child = gtk_widget_get_first_child (app->sidebar_list);
       child != NULL; child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LIST_BOX_ROW (child) &&
          g_object_get_data (G_OBJECT (child), "chat") == chat)
        {
          return child;
        }
    }
  return NULL;
}

static void
finish_row_rename (gboolean commit,
                   gboolean restore_focus)
{
  if (app == NULL || app->rename.row == NULL || app->rename.finishing)
    return;
  app->rename.finishing = TRUE;
  g_clear_handle_id (&app->rename.finish_source, g_source_remove);

  GtkWidget *row = app->rename.row;
  GtkWidget *stack = app->rename.stack;
  GtkWidget *entry = app->rename.entry;
  GtkWidget *title = app->rename.title;
  GtkWidget *del = app->rename.del;
  Chat *chat = app->rename.chat;
  g_autofree gchar *trimmed = NULL;

  if (commit && chat != NULL && entry != NULL)
    {
      const gchar *text = gtk_editable_get_text (GTK_EDITABLE (entry));
      trimmed = g_strstrip (g_strdup (text));
    }

  app->rename.row = NULL;
  app->rename.stack = NULL;
  app->rename.entry = NULL;
  app->rename.title = NULL;
  app->rename.del = NULL;
  app->rename.chat = NULL;
  app->rename.preedit = FALSE;

  gboolean changed = commit && trimmed != NULL && *trimmed &&
                     !g_str_equal (trimmed, chat->title);
  if (changed)
    {
      g_free (chat->title);
      chat->title = g_steal_pointer (&trimmed);
      chat->dirty = TRUE;
      gtk_label_set_text (GTK_LABEL (title), chat->title);
    }

  GtkWidget *focus = app->window != NULL
                         ? gtk_window_get_focus (GTK_WINDOW (app->window))
                         : NULL;
  gboolean had_focus = focus != NULL &&
                       (focus == entry ||
                        gtk_widget_is_ancestor (focus, entry));
  gtk_stack_set_visible_child (GTK_STACK (stack), title);
  /* Clear or move window focus before removing the entry so GTK does not
     leave the removed entry's text delegate focused until after paint. */
  if (restore_focus)
    gtk_widget_grab_focus (row);
  else if (had_focus)
    gtk_window_set_focus (GTK_WINDOW (app->window), NULL);
  gtk_stack_remove (GTK_STACK (stack), entry);
  gtk_widget_set_visible (del, TRUE);

  app->rename.finishing = FALSE;

  gboolean pending = app->sidebar_search.pending;
  app->sidebar_search.pending = FALSE;
  gboolean refresh_search = (pending || (changed && has_search_query ())) &&
                            !app->preparing_close && !app->closing;
  if (changed)
    {
      if (chat == app->chat)
        update_title ();
      if (!app->preparing_close && !app->closing)
        save_session ();
    }
  if (refresh_search)
    queue_search_refresh ();
}

static void
on_rename_activate (GtkEntry *entry G_GNUC_UNUSED,
                    gpointer  data G_GNUC_UNUSED)
{
  finish_row_rename (TRUE, TRUE);
}

static void
on_rename_preedit (GtkText     *text G_GNUC_UNUSED,
                   const gchar *preedit,
                   gpointer     data G_GNUC_UNUSED)
{
  if (app == NULL || app->rename.finishing)
    return;
  app->rename.preedit = preedit != NULL && *preedit;
}

static gboolean
on_rename_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
               guint                  keyval,
               guint                  keycode G_GNUC_UNUSED,
               GdkModifierType        state G_GNUC_UNUSED,
               gpointer               data G_GNUC_UNUSED)
{
  if (keyval == GDK_KEY_Escape && !app->rename.preedit)
    {
      finish_row_rename (FALSE, TRUE);
      return TRUE;
    }
  return FALSE;
}

static gboolean
finish_rename_idle (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->rename.finish_source = 0;
  finish_row_rename (TRUE, FALSE);
  return G_SOURCE_REMOVE;
}

static void
queue_rename_finish (void)
{
  if (app == NULL || app->rename.row == NULL || app->rename.finishing ||
      app->rename.finish_source != 0)
    {
      return;
    }
  /* Defer removing the entry until GTK finishes processing the current event
     or focus-crossing walk. */
  app->rename.finish_source =
      g_idle_add_full (G_PRIORITY_HIGH_IDLE, finish_rename_idle, NULL, NULL);
}

static void
on_rename_focus_leave (GtkEventControllerFocus *controller G_GNUC_UNUSED,
                       gpointer                 data G_GNUC_UNUSED)
{
  queue_rename_finish ();
}

static void
start_row_rename (GtkWidget *row)
{
  if (row == NULL || request_busy ())
    return;
  if (app->rename.row == row && app->rename.finish_source == 0)
    return;
  if (app->rename.row != NULL)
    finish_row_rename (TRUE, FALSE);

  Chat *chat = g_object_get_data (G_OBJECT (row), "chat");
  GtkWidget *stack = g_object_get_data (G_OBJECT (row), "title-stack");
  GtkWidget *title = g_object_get_data (G_OBJECT (row), "title-label");
  GtkWidget *del = g_object_get_data (G_OBJECT (row), "row-del");
  if (chat == NULL || stack == NULL || title == NULL || del == NULL)
    return;

  GtkWidget *entry = gtk_entry_new ();
  gtk_widget_add_css_class (entry, "sidebar-rename-entry");
  gtk_widget_set_hexpand (entry, TRUE);
  gtk_widget_set_valign (entry, GTK_ALIGN_CENTER);
  g_object_set (entry, "margin-start", 4, "margin-end", 4, NULL);
  gtk_editable_set_width_chars (GTK_EDITABLE (entry), 1);
  gtk_editable_set_text (GTK_EDITABLE (entry), chat->title);
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), _ ("New chat"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Rename"),
                                  -1);

  GtkEditable *delegate = gtk_editable_get_delegate (GTK_EDITABLE (entry));
  if (delegate != NULL)
    {
      g_signal_connect (delegate, "preedit-changed",
                        G_CALLBACK (on_rename_preedit), NULL);
    }

  GtkEventController *keys = gtk_event_controller_key_new ();
  /* Handle Escape before GtkText's bubble-phase IM controller. */
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_rename_key), NULL);
  gtk_widget_add_controller (entry, keys);

  GtkEventController *focus = gtk_event_controller_focus_new ();
  g_signal_connect (focus, "leave", G_CALLBACK (on_rename_focus_leave), NULL);
  gtk_widget_add_controller (entry, focus);

  g_signal_connect (entry, "activate", G_CALLBACK (on_rename_activate), NULL);

  app->rename.row = row;
  app->rename.stack = stack;
  app->rename.entry = entry;
  app->rename.title = title;
  app->rename.del = del;
  app->rename.chat = chat;
  app->rename.preedit = FALSE;

  gtk_stack_add_child (GTK_STACK (stack), entry);
  gtk_stack_set_visible_child (GTK_STACK (stack), entry);
  gtk_widget_set_visible (del, FALSE);
  gtk_widget_grab_focus (entry);
  gtk_editable_select_region (GTK_EDITABLE (entry), 0, -1);
}

static void
on_title_pressed (GtkGestureClick *gesture,
                  int              n_press,
                  double           x G_GNUC_UNUSED,
                  double           y G_GNUC_UNUSED,
                  gpointer         data)
{
  if (n_press != 2 || request_busy ())
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  start_row_rename (data);
}

static void
on_row_rename (GtkButton *button G_GNUC_UNUSED,
               gpointer   data)
{
  Chat *chat = data;
  if (request_busy ())
    return;
  start_row_rename (sidebar_row_for_chat (chat));
}

static void
on_row_pin (GtkButton *button G_GNUC_UNUSED,
            gpointer   data)
{
  Chat *chat = data;
  if (request_busy ())
    return;
  chat->pinned = !chat->pinned;
  chat->dirty = TRUE;
  rebuild_sidebar ();
  save_session ();
}

static void
on_row_copy (GtkButton *button G_GNUC_UNUSED,
             gpointer   data)
{
  Chat *source = data;
  if (request_busy ())
    return;

  if (!ensure_chat_loaded (source))
    return;

  g_autoptr (Chat) copy = chat_new_empty ();
  g_free (copy->title);
  copy->title = *source->title
                    ? g_strdup_printf (_ ("%s (Copy)"), source->title)
                    : g_strdup (_ ("Copy"));
  g_free (copy->draft);
  copy->draft = g_strdup (source->draft);
  copy->draft_images = image_list_copy (source->draft_images);
  copy->edit_images = image_list_copy (source->edit_images);
  copy->edit_from = source->edit_from;
  g_free (copy->edit_text);
  copy->edit_text = g_strdup (source->edit_text);
  copy_messages (copy->messages, source->messages, source->messages->len);
  copy_context (copy, source);
  activate_new_chat (g_steal_pointer (&copy));
}

void
delete_chat (const gchar *id)
{
  if (request_busy () || id == NULL)
    return;
  guint index;
  for (index = 0; index < app->chats->len; index++)
    {
      if (g_str_equal (((Chat *) g_ptr_array_index (app->chats, index))->id,
                       id))
        {
          break;
        }
    }
  if (index == app->chats->len)
    return;
  Chat *chat = g_ptr_array_index (app->chats, index);
  gboolean was_current = (chat == app->chat);
  if (was_current)
    app->chat = NULL;
  if (chat == app->context_cache.chat)
    invalidate_context_cache ();
  g_ptr_array_add (app->deleted_chat_ids, g_strdup (chat->id));
  g_ptr_array_remove_index (app->chats, index); /* This also frees the chat. */
  if (was_current)
    {
      Chat *next = NULL;
      if (app->chats->len > 0)
        {
          Chat *candidate = g_ptr_array_index (
              app->chats, MIN (index, app->chats->len - 1));
          if (ensure_chat_loaded (candidate))
            next = candidate;
        }
      if (next == NULL)
        {
          next = chat_new_empty ();
          g_ptr_array_add (app->chats, next);
        }
      app->chat = next;
      render_chat ();
    }
  rebuild_sidebar ();
  save_session ();
}

static void
on_delete_chat_response (AdwAlertDialog *dialog,
                         const gchar    *response,
                         gpointer        data G_GNUC_UNUSED)
{
  if (g_str_equal (response, "delete"))
    delete_chat (g_object_get_data (G_OBJECT (dialog), "chat-id"));
}

static void
on_delete_chat (GtkButton *button G_GNUC_UNUSED,
                gpointer   data)
{
  if (request_busy ())
    return;
  Chat *chat = data;
  if (!app->confirm_delete_chat)
    {
      delete_chat (chat->id);
      return;
    }
  g_autofree gchar *body = g_strdup_printf (
      _ ("Delete “%s” and all its messages and drafts? This cannot be undone"),
      *chat->title ? chat->title : _ ("New chat"));
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (
      adw_alert_dialog_new (_ ("Delete conversation?"), body));
  adw_alert_dialog_add_responses (dialog, "cancel", _ ("Cancel"), "delete",
                                  _ ("Delete"), NULL);
  adw_alert_dialog_set_response_appearance (dialog, "delete",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (dialog, "cancel");
  adw_alert_dialog_set_close_response (dialog, "cancel");
  g_object_set_data_full (G_OBJECT (dialog), "chat-id", g_strdup (chat->id),
                          g_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_delete_chat_response),
                    NULL);
  adw_dialog_present (ADW_DIALOG (dialog), app->window);
}

static GtkWidget *
row_menu_item (GtkWidget   *popover,
               const gchar *icon_name,
               const gchar *text,
               GCallback    callback,
               Chat        *chat,
               gboolean     danger)
{
  GtkWidget *button = gtk_button_new ();
  gtk_widget_add_css_class (button, "flat");
  gtk_widget_add_css_class (button, "row-menu-item");
  if (danger)
    gtk_widget_add_css_class (button, "row-menu-danger");
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 15);
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (content), icon);
  gtk_box_append (GTK_BOX (content), label);
  gtk_button_set_child (GTK_BUTTON (button), content);
  g_signal_connect_swapped (button, "clicked",
                            G_CALLBACK (gtk_popover_popdown), popover);
  g_signal_connect (button, "clicked", callback, chat);
  return button;
}

static void
on_row_menu (GtkGestureClick *gesture G_GNUC_UNUSED,
             int              n_press G_GNUC_UNUSED,
             double           x,
             double           y,
             gpointer         data)
{
  GtkWidget *row = data;
  Chat *chat = g_object_get_data (G_OBJECT (row), "chat");
  if (chat == NULL || request_busy ())
    return;
  if (app->rename.row == row && app->rename.finish_source == 0)
    return;
  if (app->rename.row != NULL)
    finish_row_rename (TRUE, FALSE);
  GtkPopover *old = g_object_get_data (G_OBJECT (row), "context-menu");
  if (old != NULL)
    close_row_menu (old, NULL);
  GtkWidget *popover = gtk_popover_new ();
  gtk_widget_add_css_class (popover, "row-menu");
  gtk_popover_set_position (GTK_POPOVER (popover), GTK_POS_BOTTOM);
  gtk_popover_set_has_arrow (GTK_POPOVER (popover), FALSE);
  gtk_widget_set_halign (popover, GTK_ALIGN_START);
  gtk_widget_set_parent (popover, row);
  gtk_widget_add_css_class (row, "has-open-popup");
  g_object_set_data (G_OBJECT (row), "context-menu", popover);
  GdkRectangle rect = { (int) x, (int) y, 1, 1 };
  gtk_popover_set_pointing_to (GTK_POPOVER (popover), &rect);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  const struct
  {
    const gchar *icon;
    const gchar *label;
    GCallback    callback;
  } items[] = {
    { "view-pin-symbolic", chat->pinned ? _ ("Unpin") : _ ("Pin"),
      G_CALLBACK (on_row_pin) },
    { "edit-copy-symbolic", _ ("Copy"), G_CALLBACK (on_row_copy) },
    { "document-edit-symbolic", _ ("Rename"), G_CALLBACK (on_row_rename) },
  };
  for (guint i = 0; i < G_N_ELEMENTS (items); i++)
    {
      gtk_box_append (GTK_BOX (box),
                      row_menu_item (popover, items[i].icon, items[i].label,
                                     items[i].callback, chat, FALSE));
    }
  gtk_box_append (GTK_BOX (box),
                  gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
  gtk_box_append (GTK_BOX (box),
                  row_menu_item (popover, "user-trash-symbolic", _ ("Delete"),
                                 G_CALLBACK (on_delete_chat), chat, TRUE));
  gtk_popover_set_child (GTK_POPOVER (popover), box);
  g_signal_connect (popover, "closed", G_CALLBACK (close_row_menu), NULL);
  gtk_popover_popup (GTK_POPOVER (popover));
}

static GtkWidget *
sidebar_chat_row (Chat        *chat,
                  const gchar *preview)
{
  GtkWidget *row = gtk_list_box_row_new ();
  gtk_widget_add_css_class (row, "sidebar-row");

  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *title =
      gtk_label_new (chat->title[0] ? chat->title : _ ("New chat"));
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  g_object_set (title, "margin-start", 10, "margin-end", 26, NULL);

  GtkWidget *stack = gtk_stack_new ();
  gtk_stack_set_vhomogeneous (GTK_STACK (stack), FALSE);
  gtk_stack_set_transition_type (GTK_STACK (stack),
                                 GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_add_child (GTK_STACK (stack), title);
  GtkGesture *dblclick = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (dblclick),
                                 GDK_BUTTON_PRIMARY);
  g_signal_connect (dblclick, "pressed", G_CALLBACK (on_title_pressed), row);
  gtk_widget_add_controller (title, GTK_EVENT_CONTROLLER (dblclick));

  GtkWidget *del = icon_button ("user-trash-symbolic", 13, TRUE,
                                _ ("Delete conversation"));
  gtk_widget_add_css_class (del, "row-del");
  gtk_widget_set_halign (del, GTK_ALIGN_END);
  gtk_widget_set_valign (del, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_end (del, 6);
  g_signal_connect (del, "clicked", G_CALLBACK (on_delete_chat), chat);

  GtkWidget *labels = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_valign (labels, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (labels), stack);
  if (preview != NULL && *preview)
    {
      GtkWidget *snippet = gtk_label_new (preview);
      gtk_label_set_xalign (GTK_LABEL (snippet), 0);
      gtk_label_set_single_line_mode (GTK_LABEL (snippet), TRUE);
      gtk_label_set_ellipsize (GTK_LABEL (snippet), PANGO_ELLIPSIZE_END);
      gtk_widget_add_css_class (snippet, "caption");
      gtk_widget_add_css_class (snippet, "dimmed");
      g_object_set (snippet, "margin-start", 10, "margin-end", 26, NULL);
      gtk_widget_set_tooltip_text (snippet, preview);
      gtk_box_append (GTK_BOX (labels), snippet);
    }
  gtk_overlay_set_child (GTK_OVERLAY (overlay), labels);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), del);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), overlay);
  g_object_set_data (G_OBJECT (row), "chat", chat);
  g_object_set_data (G_OBJECT (row), "title-stack", stack);
  g_object_set_data (G_OBJECT (row), "title-label", title);
  g_object_set_data (G_OBJECT (row), "row-del", del);
  g_signal_connect (row, "unmap", G_CALLBACK (on_row_unmap), NULL);
  gtk_widget_set_tooltip_text (row, _ ("Right-click for conversation menu"));
  GtkGesture *secondary = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (secondary),
                                 GDK_BUTTON_SECONDARY);
  g_signal_connect (secondary, "pressed", G_CALLBACK (on_row_menu), row);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (secondary));
  return row;
}

static void
show_sidebar (GHashTable *matches)
{
  finish_row_rename (app->rename.finish_source != 0, FALSE);
  app->syncing = TRUE;
  GtkWidget *child = gtk_widget_get_first_child (app->sidebar_list);
  while (child != NULL)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (child);
      if (GTK_IS_LIST_BOX_ROW (child))
        {
          GtkPopover *popover = g_object_get_data (G_OBJECT (child),
                                                   "context-menu");
          if (popover != NULL)
            close_row_menu (popover, NULL);
          gtk_list_box_remove (GTK_LIST_BOX (app->sidebar_list), child);
        }
      child = next;
    }

  /* Put pinned sessions first, then sort each group by creation time. */
  g_autoptr (GArray) sorted = g_array_new (FALSE, FALSE, sizeof (Chat *));
  for (guint i = 0; i < app->chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (app->chats, i);
      g_array_append_val (sorted, chat);
    }
  g_array_sort (sorted, cmp_chat_desc);

  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autoptr (GDateTime) yday = g_date_time_add_days (now, -1);
  const gchar *group = NULL;
  GtkListBoxRow *current_row = NULL;
  for (guint i = 0; i < sorted->len; i++)
    {
      Chat *chat = g_array_index (sorted, Chat *, i);
      const gchar *preview =
          matches != NULL ? g_hash_table_lookup (matches, chat->id) : NULL;
      if (matches != NULL && preview == NULL)
        continue;

      const gchar *label_text =
          chat->pinned ? _ ("Pinned")
                       : chat_group_label (chat->created, now, yday);
      if (group == NULL || !g_str_equal (group, label_text))
        {
          sidebar_add_group (label_text);
          group = label_text;
        }

      GtkWidget *row = sidebar_chat_row (chat, preview);
      gtk_list_box_append (GTK_LIST_BOX (app->sidebar_list), row);
      if (chat == app->chat)
        current_row = GTK_LIST_BOX_ROW (row);
    }
  if (current_row != NULL)
    gtk_list_box_select_row (GTK_LIST_BOX (app->sidebar_list), current_row);
  app->syncing = FALSE;
}

typedef struct
{
  gchar      *path;
  gchar      *query;
  GRegex     *regex;
  GPtrArray  *ids;
  GHashTable *matches;
} SidebarSearch;

static void
sidebar_search_free (gpointer data)
{
  SidebarSearch *search = data;
  g_free (search->path);
  g_free (search->query);
  g_regex_unref (search->regex);
  g_ptr_array_unref (search->ids);
  g_hash_table_unref (search->matches);
  g_free (search);
}

static void
cancel_search (void)
{
  g_clear_handle_id (&app->sidebar_search.restart_source, g_source_remove);
  app->sidebar_search.pending = FALSE;
  g_cancellable_cancel (app->sidebar_search.cancel);
  g_clear_object (&app->sidebar_search.cancel);
}

static gboolean
restart_search (gpointer data G_GNUC_UNUSED)
{
  app->sidebar_search.restart_source = 0;
  if (sidebar_interaction_active ())
    {
      app->sidebar_search.pending = TRUE;
      return G_SOURCE_REMOVE;
    }
  rebuild_sidebar ();
  return G_SOURCE_REMOVE;
}

static void
queue_search_refresh (void)
{
  if (app->sidebar_search.restart_source != 0 || app->preparing_close ||
      app->closing)
    {
      return;
    }
  app->sidebar_search.restart_source = g_idle_add (restart_search, NULL);
}

/* A rollback-journal writer needs all readers to release their locks at
   commit. Resume the current filter only after the write has finished. */
void
pause_search_for_write (void)
{
  if (app->sidebar_search.cancel == NULL)
    return;
  cancel_search ();
  if (!app->preparing_close && !app->closing)
    app->sidebar_search.restart_source = g_idle_add (restart_search, NULL);
}

static gint
search_cancelled (gpointer data)
{
  return g_cancellable_is_cancelled (data);
}

static void
search_session (SidebarSearch *search,
                sqlite3       *db,
                const gchar   *id)
{
  g_autofree gchar *body = store_search_message (db, id, search->regex);
  if (body != NULL)
    {
      gchar *preview = format_search_excerpt (body, search->regex);
      g_hash_table_insert (search->matches, g_strdup (id), preview);
    }
}

/* Never share the writer or live chat pointers with the search thread. */
static void
search_history (GTask        *task,
                gpointer      source G_GNUC_UNUSED,
                gpointer      data,
                GCancellable *cancel)
{
  SidebarSearch *search = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (sqlite3) db = store_open_reader (search->path, &error);
  if (db == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }
  sqlite3_busy_timeout (db, 250);
  sqlite3_progress_handler (db, 1000, search_cancelled, cancel);
  for (guint i = 0; i < search->ids->len; i++)
    {
      if (g_cancellable_is_cancelled (cancel))
        break;
      const gchar *id = g_ptr_array_index (search->ids, i);
      search_session (search, db, id);
    }
  g_task_return_boolean (task, TRUE);
}

static void
search_done (GObject      *source G_GNUC_UNUSED,
             GAsyncResult *result,
             gpointer      data G_GNUC_UNUSED)
{
  GTask *task = G_TASK (result);
  if (app == NULL || app->closing ||
      app->sidebar_search.cancel != g_task_get_cancellable (task))
    {
      return;
    }
  g_clear_object (&app->sidebar_search.cancel);
  SidebarSearch *search = g_task_get_task_data (task);
  const gchar *current = gtk_editable_get_text (GTK_EDITABLE (app->search));
  if (!g_str_equal (current, search->query))
    return;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (task, &error))
    app_toast (error->message);
  if (sidebar_interaction_active ())
    {
      app->sidebar_search.pending = TRUE;
      return;
    }
  show_sidebar (search->matches);
}

void
rebuild_sidebar (void)
{
  cancel_search ();
  if (app->preparing_close || app->closing)
    return;
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (app->search));
  g_autofree gchar *query = g_strstrip (g_strdup (text));
  g_autofree gchar *pattern = g_regex_escape_string (query, -1);
  g_autoptr (GRegex) regex = *query
      ? g_regex_new (pattern, G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL)
      : NULL;
  if (regex == NULL)
    {
      show_sidebar (NULL);
      return;
    }

  SidebarSearch *search = g_new0 (SidebarSearch, 1);
  search->query = g_strdup (text);
  search->regex = g_steal_pointer (&regex);
  search->ids = g_ptr_array_new_with_free_func (g_free);
  search->matches = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                           g_free);
  for (guint i = 0; i < app->chats->len; i++)
    {
      Chat *chat = g_ptr_array_index (app->chats, i);
      gchar *preview = search_preview (chat, search->regex);
      if (preview != NULL)
        g_hash_table_insert (search->matches, g_strdup (chat->id), preview);
      else if (chat->messages == NULL && chat->message_count > 0)
        g_ptr_array_add (search->ids, g_strdup (chat->id));
    }
  const gchar *path = app->db != NULL
      ? sqlite3_db_filename (app->db, "main")
      : NULL;
  if (path == NULL || !*path || search->ids->len == 0)
    {
      /* A new connection cannot see a private in-memory database. */
      for (guint i = 0; app->db != NULL && i < search->ids->len; i++)
        {
          const gchar *id = g_ptr_array_index (search->ids, i);
          search_session (search, app->db, id);
        }
      show_sidebar (search->matches);
      sidebar_search_free (search);
      return;
    }
  show_sidebar (search->matches);
  search->path = g_strdup (path);
  app->sidebar_search.cancel = g_cancellable_new ();
  g_autoptr (GTask) task =
      g_task_new (NULL, app->sidebar_search.cancel, search_done, NULL);
  g_task_set_task_data (task, search, sidebar_search_free);
  g_task_run_in_thread (task, search_history);
}

static void
select_sidebar_chat (Chat *chat)
{
  if (app->sidebar_list == NULL)
    return;
  app->syncing = TRUE;
  for (GtkWidget *child = gtk_widget_get_first_child (app->sidebar_list);
       child != NULL; child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LIST_BOX_ROW (child) &&
          g_object_get_data (G_OBJECT (child), "chat") == chat)
        {
          gtk_list_box_select_row (GTK_LIST_BOX (app->sidebar_list),
                                   GTK_LIST_BOX_ROW (child));
          break;
        }
    }
  app->syncing = FALSE;
}

void
on_row_selected (GtkListBox    *list G_GNUC_UNUSED,
                 GtkListBoxRow *row,
                 gpointer       data G_GNUC_UNUSED)
{
  if (app->syncing || row == NULL || request_busy ())
    return;
  Chat *chat = g_object_get_data (G_OBJECT (row), "chat");
  if (chat == NULL || chat == app->chat)
    return;
  if (!ensure_chat_loaded (chat))
    {
      select_sidebar_chat (app->chat);
      return;
    }
  app->chat = chat;
  render_chat ();
  save_session ();
  if (adw_overlay_split_view_get_collapsed (
          ADW_OVERLAY_SPLIT_VIEW (app->split)))
    {
      adw_overlay_split_view_set_show_sidebar (
          ADW_OVERLAY_SPLIT_VIEW (app->split), FALSE);
    }
}

static void
on_web_toggled (GtkToggleButton *button,
                gpointer         data G_GNUC_UNUSED)
{
  gboolean enabled = gtk_toggle_button_get_active (button);
  gboolean previous = app->web_enabled;

  if (enabled == previous)
    return;
  app->web_enabled = enabled;
  if (!config_set ("web_enabled", enabled ? "true" : "false"))
    {
      app->web_enabled = previous;
      gtk_toggle_button_set_active (button, previous);
      app_toast (_ ("Failed to save setting"));
    }
  refresh_context ();
}

static void
select_choice (gchar       **target,
               const gchar  *value)
{
  g_free (*target);
  *target = g_strdup (value);
  gtk_popover_popdown (GTK_POPOVER (app->choice_popover));
  refresh_choices ();
  refresh_context ();
  save_session ();
}

void
on_model_choice (GtkButton *button G_GNUC_UNUSED,
                 gpointer   value)
{
  if (request_busy ())
    return;
  if (!g_str_equal (app->model, value))
    {
      for (guint i = 0; i < app->chats->len; i++)
        {
          Chat *chat = g_ptr_array_index (app->chats, i);
          guint count = chat->messages != NULL ? chat->messages->len
                                               : chat->message_count;
          if (chat->extension_start != count)
            {
              chat->extension_start = count;
              chat->dirty = TRUE;
            }
          reset_token_estimate (chat);
        }
      invalidate_context_cache ();
    }
  select_choice (&app->model, value);
}

static void
on_effort_choice (GtkButton *button G_GNUC_UNUSED,
                  gpointer   value)
{
  select_choice (&app->effort, value);
}

static GtkWidget *
section_title (const gchar *text,
               const gchar *shortcut_key)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  g_object_set (row, "margin-start", 10, "margin-end", 10, "margin-top", 2,
                "margin-bottom", 4, NULL);

  GtkWidget *label = gtk_label_new (text);
  gtk_widget_add_css_class (label, "choice-section");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (row), label);

  if (shortcut_key == NULL)
    return row;
  g_autofree gchar *shortcut_text =
      g_strdup_printf ("%s+%s", shortcut_modifier_label (), shortcut_key);
  GtkWidget *shortcut = gtk_label_new (shortcut_text);
  gtk_widget_add_css_class (shortcut, "choice-shortcut");
  gtk_box_append (GTK_BOX (row), shortcut);

  return row;
}

typedef struct
{
  gchar     *id;
  gchar     *name;
  GtkWidget *button;
  gboolean   has_active;
} ChoiceProvider;

typedef struct
{
  GtkWidget *search;
  GtkWidget *rail_scroll;
  GtkWidget *rail_sep;
  GtkWidget *rail_box;
  GtkWidget *model_scroll;
  GtkWidget *model_box;
  GtkWidget *active_row;

  GPtrArray   *providers;
  gchar       *selected_provider_id;
  const gchar *first_match_ref;
  guint        scroll_idle;
} ChoicePicker;

static void
choice_provider_free (gpointer data)
{
  ChoiceProvider *provider = data;
  g_free (provider->id);
  g_free (provider->name);
  g_free (provider);
}

static void
choice_picker_free (gpointer data)
{
  ChoicePicker *picker = data;
  g_clear_handle_id (&picker->scroll_idle, g_source_remove);
  g_free (picker->selected_provider_id);
  g_ptr_array_unref (picker->providers);
  g_free (picker);
}

static GtkWidget *
choice_row_with_meta (const gchar *text,
                      const gchar *meta,
                      GCallback    callback,
                      const gchar *value,
                      gboolean     active)
{
  GtkWidget *row = gtk_button_new ();
  gtk_widget_add_css_class (row, "flat");
  gtk_widget_add_css_class (row, "choice-item");
  if (active)
    gtk_widget_add_css_class (row, "active");

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (box), label);

  if (meta != NULL && *meta)
    {
      GtkWidget *badge = gtk_label_new (meta);
      gtk_label_set_ellipsize (GTK_LABEL (badge), PANGO_ELLIPSIZE_END);
      gtk_label_set_max_width_chars (GTK_LABEL (badge), 14);
      gtk_widget_add_css_class (badge, "caption");
      gtk_widget_add_css_class (badge, "dimmed");
      gtk_widget_add_css_class (badge, "choice-item-provider");
      gtk_box_append (GTK_BOX (box), badge);
    }

  if (active)
    {
      GtkWidget *check =
          gtk_image_new_from_icon_name ("object-select-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (check), 14);
      gtk_widget_add_css_class (check, "choice-check");
      gtk_box_append (GTK_BOX (box), check);
    }

  gtk_button_set_child (GTK_BUTTON (row), box);
  g_signal_connect (row, "clicked", callback, (gpointer) value);
  return row;
}

static GtkWidget *
choice_row (const gchar *text,
            GCallback    callback,
            const gchar *value,
            gboolean     active)
{
  return choice_row_with_meta (text, NULL, callback, value, active);
}

static gboolean
scroll_choice_active_idle (gpointer data)
{
  ChoicePicker *picker = data;
  picker->scroll_idle = 0;
  if (picker->active_row == NULL || !gtk_widget_get_mapped (picker->active_row))
    return G_SOURCE_REMOVE;
  graphene_rect_t bounds;
  if (!gtk_widget_compute_bounds (picker->active_row, picker->model_box,
                                  &bounds))
    {
      return G_SOURCE_REMOVE;
    }
  GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment (
      GTK_SCROLLED_WINDOW (picker->model_scroll));
  double page = gtk_adjustment_get_page_size (vadj);
  if (page <= 0)
    return G_SOURCE_REMOVE;
  double top = bounds.origin.y;
  double bottom = top + bounds.size.height;
  double cur = gtk_adjustment_get_value (vadj);
  if (top < cur)
    gtk_adjustment_set_value (vadj, top);
  else if (bottom > cur + page)
    gtk_adjustment_set_value (vadj, bottom - page);
  return G_SOURCE_REMOVE;
}

static void
update_choice_picker (ChoicePicker *picker)
{
  g_clear_handle_id (&picker->scroll_idle, g_source_remove);
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (picker->search));
  g_autofree gchar *query = g_utf8_casefold (text, -1);
  g_strstrip (query);
  gboolean searching = *query != '\0';

  gtk_widget_set_visible (picker->rail_scroll, !searching);
  gtk_widget_set_visible (picker->rail_sep, !searching);

  for (guint i = 0; i < picker->providers->len; i++)
    {
      ChoiceProvider *provider = g_ptr_array_index (picker->providers, i);
      if (g_strcmp0 (provider->id, picker->selected_provider_id) == 0)
        gtk_widget_add_css_class (provider->button, "active");
      else
        gtk_widget_remove_css_class (provider->button, "active");
    }

  clear_box_children (GTK_BOX (picker->model_box));
  picker->active_row = NULL;
  picker->first_match_ref = NULL;

  const Model *active = model_lookup (app->model);
  gboolean any = FALSE;
  for (guint i = 0; i < model_count (); i++)
    {
      const Model *item = model_at (i);
      if (searching)
        {
          if (!model_matches_query (item, query))
            continue;
        }
      else if (g_strcmp0 (item->provider_id,
                          picker->selected_provider_id) != 0)
        {
          continue;
        }
      any = TRUE;
      if (searching && picker->first_match_ref == NULL)
        picker->first_match_ref = item->ref;
      const gchar *label = model_label (item);
      const gchar *meta = searching ? item->provider : NULL;
      GtkWidget *row = choice_row_with_meta (label, meta,
                                             G_CALLBACK (on_model_choice),
                                             item->ref, item == active);
      if (item->alias != NULL)
        gtk_widget_set_tooltip_text (row, item->id);
      if (item == active)
        picker->active_row = row;
      gtk_box_append (GTK_BOX (picker->model_box), row);
    }

  if (!any)
    {
      GtkWidget *empty = gtk_label_new (_ ("No matching models"));
      gtk_widget_add_css_class (empty, "dimmed");
      gtk_widget_add_css_class (empty, "choice-empty");
      gtk_box_append (GTK_BOX (picker->model_box), empty);
    }

  GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment (
      GTK_SCROLLED_WINDOW (picker->model_scroll));
  gtk_adjustment_set_value (vadj, 0);
}

static void
on_choice_provider_clicked (GtkButton *button,
                            gpointer   data)
{
  ChoicePicker *picker = data;
  const gchar *id = g_object_get_data (G_OBJECT (button), "provider-id");
  g_free (picker->selected_provider_id);
  picker->selected_provider_id = g_strdup (id);
  update_choice_picker (picker);
}

static void
on_choice_search_changed (GtkEditable *editable G_GNUC_UNUSED,
                          gpointer     data)
{
  update_choice_picker (data);
}

static void
on_choice_search_activate (GtkSearchEntry *entry G_GNUC_UNUSED,
                           gpointer        data)
{
  ChoicePicker *picker = data;
  if (picker->first_match_ref != NULL)
    on_model_choice (NULL, (gpointer) picker->first_match_ref);
}

static void
on_choice_search_stop (GtkSearchEntry *entry G_GNUC_UNUSED,
                       gpointer        data G_GNUC_UNUSED)
{
  gtk_popover_popdown (GTK_POPOVER (app->choice_popover));
}

static void
on_choice_popover_show (GtkWidget *popover,
                        gpointer   data G_GNUC_UNUSED)
{
  GtkWidget *child = gtk_popover_get_child (GTK_POPOVER (popover));
  if (child == NULL)
    return;
  ChoicePicker *picker = g_object_get_data (G_OBJECT (child), "picker");
  if (picker == NULL)
    return;
  const Model *active = model_lookup (app->model);
  const gchar *provider_id = active != NULL ? active->provider_id
                                            : model_at (0)->provider_id;
  g_free (picker->selected_provider_id);
  picker->selected_provider_id = g_strdup (provider_id);
  if (gtk_editable_get_text (GTK_EDITABLE (picker->search))[0] != '\0')
    gtk_editable_set_text (GTK_EDITABLE (picker->search), "");
  else
    update_choice_picker (picker);
  if (picker->active_row != NULL)
    picker->scroll_idle = g_idle_add (scroll_choice_active_idle, picker);
  gtk_widget_grab_focus (picker->search);
}

static GtkWidget *
effort_segment (const gchar *text,
                const gchar *value,
                gboolean     active)
{
  GtkWidget *button = gtk_button_new_with_label (text);
  gtk_widget_add_css_class (button, "flat");
  gtk_widget_add_css_class (button, "choice-segment");
  if (active)
    gtk_widget_add_css_class (button, "active");
  g_signal_connect (button, "clicked", G_CALLBACK (on_effort_choice),
                    (gpointer) value);
  return button;
}

static void
append_effort_section (GtkWidget    *box,
                       const Model  *model,
                       const Choice *effort)
{
  gtk_box_append (GTK_BOX (box),
                  gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
  gtk_box_append (GTK_BOX (box),
                  section_title (_ ("Reasoning level"), "Shift+T"));
  GtkWidget *segments = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_box_set_homogeneous (GTK_BOX (segments), TRUE);
  gtk_widget_add_css_class (segments, "choice-segment-track");
  for (guint i = 0; i < G_N_ELEMENTS (EFFORTS); i++)
    {
      if (!(model->efforts & (1u << i)))
        continue;
      const Choice *item = &EFFORTS[i];
      gboolean active = item == effort;
      GtkWidget *segment = effort_segment (_ (item->label), item->value,
                                           active);
      gtk_box_append (GTK_BOX (segments), segment);
    }
  gtk_box_append (GTK_BOX (box), segments);
}

static GtkWidget *
build_multi_provider_picker (const Model *active)
{
  ChoicePicker *picker = g_new0 (ChoicePicker, 1);
  picker->providers = g_ptr_array_new_with_free_func (choice_provider_free);
  const gchar *initial = active != NULL ? active->provider_id
                                        : model_at (0)->provider_id;
  picker->selected_provider_id = g_strdup (initial);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_size_request (box, 330, -1);
  g_object_set_data_full (G_OBJECT (box), "picker", picker, choice_picker_free);

  picker->search = gtk_search_entry_new ();
  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (picker->search),
                                         _ ("Search models"));
  gtk_widget_add_css_class (picker->search, "choice-search");
  g_signal_connect (picker->search, "changed",
                    G_CALLBACK (on_choice_search_changed), picker);
  g_signal_connect (picker->search, "activate",
                    G_CALLBACK (on_choice_search_activate), picker);
  g_signal_connect (picker->search, "stop-search",
                    G_CALLBACK (on_choice_search_stop), NULL);
  gtk_box_append (GTK_BOX (box), picker->search);

  GtkWidget *panes = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  /* Block hexpand from bubbling out of the rail labels into the panes box. */
  picker->rail_scroll = gtk_scrolled_window_new ();
  g_object_set (picker->rail_scroll, "hscrollbar-policy", GTK_POLICY_NEVER,
                "max-content-height", 280, "propagate-natural-height", TRUE,
                "width-request", 120, "hexpand", FALSE, NULL);
  gtk_widget_add_css_class (picker->rail_scroll, "choice-rail");
  picker->rail_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (picker->rail_scroll),
                                 picker->rail_box);

  picker->rail_sep = gtk_separator_new (GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (picker->rail_sep, "choice-rail-sep");

  picker->model_scroll = gtk_scrolled_window_new ();
  g_object_set (picker->model_scroll, "hscrollbar-policy", GTK_POLICY_NEVER,
                "min-content-width", 190, "max-content-height", 280,
                "propagate-natural-height", TRUE, "hexpand", TRUE, NULL);
  picker->model_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (picker->model_scroll),
                                 picker->model_box);

  const gchar *group_id = NULL;
  for (guint i = 0; i < model_count (); i++)
    {
      const Model *item = model_at (i);
      if (g_strcmp0 (group_id, item->provider_id) != 0)
        {
          group_id = item->provider_id;
          ChoiceProvider *entry = g_new0 (ChoiceProvider, 1);
          entry->id = g_strdup (item->provider_id);
          entry->name = g_strdup (item->provider);
          g_ptr_array_add (picker->providers, entry);
        }
      if (item == active && picker->providers->len > 0)
        {
          ChoiceProvider *cur = g_ptr_array_index (picker->providers,
                                                   picker->providers->len - 1);
          cur->has_active = TRUE;
        }
    }

  for (guint i = 0; i < picker->providers->len; i++)
    {
      ChoiceProvider *entry = g_ptr_array_index (picker->providers, i);
      GtkWidget *button = gtk_button_new ();
      gtk_widget_add_css_class (button, "flat");
      gtk_widget_add_css_class (button, "choice-provider");
      gtk_widget_set_tooltip_text (button, entry->name);
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
      GtkWidget *label = gtk_label_new (entry->name);
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (label, TRUE);
      gtk_box_append (GTK_BOX (row), label);
      if (entry->has_active)
        {
          GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
          gtk_widget_set_size_request (dot, 6, 6);
          gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
          gtk_widget_add_css_class (dot, "choice-provider-dot");
          gtk_box_append (GTK_BOX (row), dot);
        }
      gtk_button_set_child (GTK_BUTTON (button), row);
      g_object_set_data (G_OBJECT (button), "provider-id", entry->id);
      g_signal_connect (button, "clicked",
                        G_CALLBACK (on_choice_provider_clicked), picker);
      entry->button = button;
      gtk_box_append (GTK_BOX (picker->rail_box), button);
    }

  gtk_box_append (GTK_BOX (panes), picker->rail_scroll);
  gtk_box_append (GTK_BOX (panes), picker->rail_sep);
  gtk_box_append (GTK_BOX (panes), picker->model_scroll);
  gtk_box_append (GTK_BOX (box), panes);

  update_choice_picker (picker);
  return box;
}

void
refresh_choices (void)
{
  const Model *model = model_lookup (app->model);
  const Choice *effort = model_effort (model, app->effort);
  gboolean adjustable = model_can_cycle_effort (model);
  const gchar *label = model != NULL ? model_label (model)
                                     : _ ("Select a model");
  gtk_label_set_text (GTK_LABEL (app->chip_model), label);
  const gchar *mod = shortcut_modifier_label ();
  g_autofree gchar *keys = NULL;
  if (adjustable)
    {
      keys = g_strdup_printf (
          _ ("Model (%s+Shift+M) · Reasoning level (%s+Shift+T)"), mod, mod);
    }
  else
    {
      keys = g_strdup_printf ("%s+Shift+M", mod);
    }
  g_autofree gchar *hint = NULL;
  if (model != NULL && model->url != NULL)
    hint = g_strdup_printf ("%s / %s\n%s", model->provider, model->id, keys);
  gtk_widget_set_tooltip_text (app->model_chip, hint != NULL ? hint : keys);
  gtk_widget_set_visible (app->chip_effort, effort != NULL);
  if (effort != NULL)
    gtk_label_set_text (GTK_LABEL (app->chip_effort), _ (effort->label));
  gtk_widget_set_visible (app->web_toggle, web_tools_supported ());

  GtkWidget *box;
  if (app->models != NULL && app->models->len > 0)
    {
      box = build_multi_provider_picker (model);
    }
  else
    {
      box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
      gtk_box_append (GTK_BOX (box), section_title (_ ("Model"), "Shift+M"));
      for (guint i = 0; i < model_count (); i++)
        {
          const Model *item = model_at (i);
          gtk_box_append (GTK_BOX (box),
                          choice_row (item->name, G_CALLBACK (on_model_choice),
                                      item->ref, item == model));
        }
    }

  if (adjustable)
    append_effort_section (box, model, effort);

  gtk_popover_set_child (GTK_POPOVER (app->choice_popover), box);
}

static void
on_toggle_sidebar (GtkButton *button G_GNUC_UNUSED,
                   gpointer   data G_GNUC_UNUSED)
{
  AdwOverlaySplitView *split = ADW_OVERLAY_SPLIT_VIEW (app->split);
  adw_overlay_split_view_set_show_sidebar (
      split, !adw_overlay_split_view_get_show_sidebar (split));
}

/* ---------- input ---------- */

static void
kill_or_yank_input (guint keyval)
{
  GtkTextView *view = GTK_TEXT_VIEW (app->input);
  if (!gtk_text_view_get_editable (view))
    return;

  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter start, end;
  gboolean selected = gtk_text_buffer_get_selection_bounds (buffer, &start,
                                                            &end);
  if (keyval == GDK_KEY_k)
    {
      if (!selected)
        {
          if (gtk_text_iter_ends_line (&end))
            gtk_text_iter_forward_line (&end);
          else
            gtk_text_iter_forward_to_line_end (&end);
        }
      if (gtk_text_iter_equal (&start, &end))
        return;

      g_autofree gchar *text =
          gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
      g_autofree gchar *previous = g_steal_pointer (&app->kill_text);
      if (app->append_kill)
        app->kill_text = g_strconcat (previous, text, NULL);
      else
        app->kill_text = g_steal_pointer (&text);

      gtk_text_buffer_begin_user_action (buffer);
      gtk_text_buffer_delete (buffer, &start, &end);
      gtk_text_buffer_end_user_action (buffer);
      app->append_kill = TRUE;
    }
  else if (app->kill_text != NULL)
    {
      gtk_text_buffer_begin_user_action (buffer);
      if (selected)
        gtk_text_buffer_delete (buffer, &start, &end);
      gtk_text_buffer_insert_at_cursor (buffer, app->kill_text, -1);
      gtk_text_buffer_end_user_action (buffer);
    }
  gtk_text_view_scroll_mark_onscreen (view,
                                      gtk_text_buffer_get_insert (buffer));
}

static void
on_input_mark_set (GtkTextBuffer     *buffer,
                   const GtkTextIter *location G_GNUC_UNUSED,
                   GtkTextMark       *mark,
                   gpointer           data G_GNUC_UNUSED)
{
  if (mark == gtk_text_buffer_get_insert (buffer) ||
      mark == gtk_text_buffer_get_selection_bound (buffer))
    {
      app->append_kill = FALSE;
    }
}

static gboolean
on_input_key (GtkEventControllerKey *controller,
              guint                  keyval,
              guint                  keycode G_GNUC_UNUSED,
              GdkModifierType        state,
              gpointer               data G_GNUC_UNUSED)
{
  GdkModifierType mods = state & gtk_accelerator_get_default_mod_mask ();
  guint lower = gdk_keyval_to_lower (keyval);
  if (app->append_kill && (lower != GDK_KEY_k || mods != GDK_CONTROL_MASK))
    {
      GdkEvent *event = NULL;
      if (controller != NULL)
        {
          event = gtk_event_controller_get_current_event (
              GTK_EVENT_CONTROLLER (controller));
        }
      if (event == NULL || !gdk_key_event_is_modifier (event))
        app->append_kill = FALSE;
    }
  if (keyval == GDK_KEY_Escape && !app->preedit &&
      app->chat->edit_from != G_MAXUINT)
    {
      on_cancel_edit (NULL, NULL);
      return GDK_EVENT_STOP;
    }
  if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
      !(state & GDK_SHIFT_MASK))
    {
      /* Let the input method commit its composition before handling Enter. */
      if (app->preedit)
        return GDK_EVENT_PROPAGATE;
      if (request_busy ())
        {
          app_toast (app->request.phase == REQUEST_COMPRESSING
                         ? _ ("Compressing context. Click ■ to stop")
                         : _ ("Generating. Click ■ to stop"));
        }
      else
        {
          send_message ();
        }
      return GDK_EVENT_STOP;
    }
  /* GTK 4 on macOS does not implement Cocoa Control-key text navigation or
     kill/yank bindings in GtkTextView. */
  if (!app->preedit && mods == GDK_CONTROL_MASK && uses_macos_display ())
    {
      if (lower == GDK_KEY_k || lower == GDK_KEY_y)
        {
          kill_or_yank_input (lower);
          return GDK_EVENT_STOP;
        }
      static const struct
      {
        guint           key;
        GtkMovementStep step;
        gint            count;
      } moves[] = {
        { GDK_KEY_f, GTK_MOVEMENT_LOGICAL_POSITIONS, 1 },
        { GDK_KEY_b, GTK_MOVEMENT_LOGICAL_POSITIONS, -1 },
        { GDK_KEY_p, GTK_MOVEMENT_DISPLAY_LINES, -1 },
        { GDK_KEY_n, GTK_MOVEMENT_DISPLAY_LINES, 1 },
        { GDK_KEY_a, GTK_MOVEMENT_DISPLAY_LINE_ENDS, -1 },
        { GDK_KEY_e, GTK_MOVEMENT_DISPLAY_LINE_ENDS, 1 },
      };
      for (guint i = 0; i < G_N_ELEMENTS (moves); i++)
        {
          if (lower == moves[i].key)
            {
              g_signal_emit_by_name (app->input, "move-cursor", moves[i].step,
                                     moves[i].count, FALSE);
              return GDK_EVENT_STOP;
            }
        }
    }
  return GDK_EVENT_PROPAGATE;
}

static void
on_input_preedit (GtkTextView *view G_GNUC_UNUSED,
                  const gchar *preedit,
                  gpointer     data G_GNUC_UNUSED)
{
  app->preedit = preedit != NULL && *preedit;
  if (app->preedit)
    app->append_kill = FALSE;
  update_send_state ();
}

static gboolean
caret_at_end (void)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  GtkTextIter insert, end;
  gtk_text_buffer_get_iter_at_mark (buffer, &insert,
                                    gtk_text_buffer_get_insert (buffer));
  gtk_text_buffer_get_end_iter (buffer, &end);
  return gtk_text_iter_equal (&insert, &end);
}

/* Stick to the bottom whenever the content height changes (only with the cursor
   at the end, otherwise the user edits in the middle), until the user scrolls
   up. A paste inserts a whole block, and the height settles only after a few
   frames, so an event-driven check is more reliable than a timer. */
static void
on_input_content_changed (GtkAdjustment *adj G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    return;
  queue_input_fit ();
  if (app->scroll.input.follow && caret_at_end ())
    stick_queue_scroll (&app->scroll.input);
}

static void
on_input_value_changed (GtkAdjustment *adj G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    return;
  stick_on_value_changed (&app->scroll.input);
}

static gboolean
save_drafts (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->draft_save_source = 0;
  if (!app->closing)
    save_session ();
  return G_SOURCE_REMOVE;
}

static void
on_input_changed (GtkTextBuffer *buffer,
                  gpointer       data G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    return;
  app->append_kill = FALSE;
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  gchar **draft = app->chat->edit_from == G_MAXUINT ? &app->chat->draft
                                                    : &app->chat->edit_text;
  g_free (*draft);
  *draft = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  app->chat->dirty = TRUE;
  if (app->draft_save_source == 0)
    {
      app->draft_save_source = g_timeout_add (750, save_drafts, NULL);
    }
  else
    {
      GSource *source =
          g_main_context_find_source_by_id (NULL, app->draft_save_source);
      g_source_set_ready_time (source,
                               g_get_monotonic_time () +
                                   750 * G_TIME_SPAN_MILLISECOND);
    }
  refresh_input (TRUE);
}

static void
connect_input_buffer (GtkTextBuffer *buffer)
{
  g_signal_connect (buffer, "changed", G_CALLBACK (on_input_changed), NULL);
  g_signal_connect (buffer, "mark-set", G_CALLBACK (on_input_mark_set), NULL);
}

void
restore_input (void)
{
  g_cancellable_cancel (app->image_cancel);
  g_clear_object (&app->image_cancel);

  /* GTK pastes asynchronously into the original buffer. Detach it before
     changing drafts so even a late paste cannot update the new draft. */
  GtkTextView *view = GTK_TEXT_VIEW (app->input);
  GtkTextBuffer *old = gtk_text_view_get_buffer (view);
  g_signal_handlers_disconnect_by_func (old, on_input_changed, NULL);
  g_signal_handlers_disconnect_by_func (old, on_input_mark_set, NULL);
  gtk_text_view_reset_im_context (view);
  app->preedit = FALSE;
  app->append_kill = FALSE;
  gboolean editing = app->chat->edit_from != G_MAXUINT;
  g_autoptr (GtkTextBuffer) buffer = gtk_text_buffer_new (NULL);
  gtk_text_buffer_set_text (
      buffer, editing ? app->chat->edit_text : app->chat->draft, -1);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_place_cursor (buffer, &end);
  gtk_text_view_set_buffer (view, buffer);
  connect_input_buffer (buffer);
  gtk_widget_set_visible (app->edit_bar, editing);
  refresh_images ();
  refresh_input (FALSE);
}

/* ---------- lifecycle ---------- */

static void
cancel_ui_updates (void)
{
  cancel_search ();
  cancel_request_updates ();
  cancel_history_scroll ();
  cancel_scroll_updates ();
  cancel_update_check ();
  g_clear_handle_id (&app->rename.finish_source, g_source_remove);
  finish_row_rename (FALSE, FALSE);
  g_clear_handle_id (&app->layout.fit_source, g_source_remove);
  g_clear_handle_id (&app->draft_save_source, g_source_remove);
}

gboolean
on_close (GtkWindow *window G_GNUC_UNUSED,
          gpointer   data G_GNUC_UNUSED)
{
  if (app->closing)
    return FALSE;
  if (app->preparing_close)
    return TRUE;
  app->preparing_close = TRUE;
  finish_row_rename (TRUE, FALSE);
  cancel_search ();
  g_cancellable_cancel (app->image_cancel);
  request_stop_for_close ();
  gboolean saved = save_session ();
  app->preparing_close = FALSE;
  if (!saved)
    {
      rebuild_sidebar ();
      return TRUE;
    }
  app->closing = TRUE;
  cancel_ui_updates ();
  g_queue_clear_full (&app->pending_toasts, g_object_unref);
  return FALSE;
}

static void
on_send_clicked (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data G_GNUC_UNUSED)
{
  send_message ();
}

static void
on_shutdown (GApplication *application G_GNUC_UNUSED,
             gpointer      data G_GNUC_UNUSED)
{
  if (app->window != NULL && !app->closing && on_close (NULL, NULL))
    {
      g_printerr ("%s\n", _ ("Failed to save conversation"));
      app->save_failed = TRUE;
      app->closing = TRUE;
      cancel_ui_updates ();
    }
}

static void
on_search_changed (GtkSearchEntry *entry G_GNUC_UNUSED,
                   gpointer        data G_GNUC_UNUSED)
{
  if (sidebar_interaction_active ())
    {
      app->sidebar_search.pending = TRUE;
      return;
    }
  rebuild_sidebar ();
}

static void
on_search_stop (GtkSearchEntry *entry,
                gpointer        data G_GNUC_UNUSED)
{
  gtk_editable_set_text (GTK_EDITABLE (entry), "");
  gtk_widget_grab_focus (app->input);
}

static GtkWidget *
build_sidebar (void)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/sidebar.ui");
  GtkWidget *view = GTK_WIDGET (gtk_builder_get_object (builder, "sidebar"));
  GtkWidget *new_row =
      GTK_WIDGET (gtk_builder_get_object (builder, "new_chat"));
  GtkWidget *settings =
      GTK_WIDGET (gtk_builder_get_object (builder, "settings"));
  app->search = GTK_WIDGET (gtk_builder_get_object (builder, "search"));
  app->sidebar_list =
      GTK_WIDGET (gtk_builder_get_object (builder, "sidebar_list"));
  app->new_btn = new_row;

  set_shortcut_tooltip (new_row, _ ("New chat (%s+N)"));
  set_shortcut_tooltip (app->search, _ ("Search conversations (%s+F)"));
  set_shortcut_tooltip (settings, _ ("Settings (%s+,)"));
  g_signal_connect (new_row, "clicked", G_CALLBACK (on_new_chat_clicked), NULL);
  g_signal_connect (settings, "clicked", G_CALLBACK (on_settings_clicked),
                    NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (app->search),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _ ("Search conversations"), -1);
  g_signal_connect (app->search, "search-changed",
                    G_CALLBACK (on_search_changed), NULL);
  g_signal_connect (app->search, "stop-search", G_CALLBACK (on_search_stop),
                    NULL);

  GtkWidget *no_results = gtk_label_new (_ ("No conversations found"));
  gtk_widget_add_css_class (no_results, "dimmed");
  g_object_set (no_results, "margin-top", 16, "margin-bottom", 16, NULL);
  gtk_list_box_set_placeholder (GTK_LIST_BOX (app->sidebar_list), no_results);
  g_signal_connect (app->sidebar_list, "row-selected",
                    G_CALLBACK (on_row_selected), NULL);

  return floating_builder_widget (g_steal_pointer (&builder), view);
}

static GtkWidget *
build_content (void)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/content.ui");
  GtkWidget *view = GTK_WIDGET (gtk_builder_get_object (builder, "content"));
  GtkWidget *toggle =
      GTK_WIDGET (gtk_builder_get_object (builder, "toggle_sidebar"));
  GtkWidget *cancel_edit =
      GTK_WIDGET (gtk_builder_get_object (builder, "cancel_edit"));
  app->title_label =
      GTK_WIDGET (gtk_builder_get_object (builder, "title_label"));
  app->stack = GTK_WIDGET (gtk_builder_get_object (builder, "stack"));
  app->scroller = GTK_WIDGET (gtk_builder_get_object (builder, "scroller"));
  app->messages = GTK_WIDGET (gtk_builder_get_object (builder, "messages"));
  app->message_nav =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav"));
  app->message_nav_list =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav_list"));
  app->message_nav_search =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav_search"));
  app->message_nav_scroller =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav_scroller"));
  app->message_nav_empty =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav_empty"));
  app->context_menu =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_menu"));
  app->context_ring =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_ring"));
  app->context_progress =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_progress"));
  app->context_percent =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_percent"));
  app->context_prompt_info =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_prompt_info"));
  app->context_summary_info =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_summary_info"));
  app->context_messages_info =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_messages_info"));
  app->context_auto_info =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_auto_info"));
  app->context_usage_requests =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_requests"));
  app->context_usage_tokens_row =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_tokens_row"));
  app->context_usage_tokens =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_tokens"));
  app->context_usage_cache_row =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_cache_row"));
  app->context_usage_cache =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_cache"));
  app->context_usage_reasoning_row = GTK_WIDGET (
      gtk_builder_get_object (builder, "context_usage_reasoning_row"));
  app->context_usage_reasoning =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_usage_reasoning"));
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (app->context_ring),
                                  draw_context_ring, NULL, NULL);
  app->compress_button =
      GTK_WIDGET (gtk_builder_get_object (builder, "compress_context"));
  app->context_status =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_status"));
  GtkWidget *message_nav_latest =
      GTK_WIDGET (gtk_builder_get_object (builder, "message_nav_latest"));
  app->chat_bar = GTK_WIDGET (gtk_builder_get_object (builder, "chat_bar"));
  app->edit_bar = GTK_WIDGET (gtk_builder_get_object (builder, "edit_bar"));
  app->image_bar = GTK_WIDGET (gtk_builder_get_object (builder, "image_bar"));
  app->image_preview =
      GTK_WIDGET (gtk_builder_get_object (builder, "image_preview"));
  app->attach = GTK_WIDGET (gtk_builder_get_object (builder, "attach"));
  app->input_frame =
      GTK_WIDGET (gtk_builder_get_object (builder, "input_frame"));
  app->input = GTK_WIDGET (gtk_builder_get_object (builder, "input"));
  app->placeholder =
      GTK_WIDGET (gtk_builder_get_object (builder, "placeholder"));
  app->send = GTK_WIDGET (gtk_builder_get_object (builder, "send"));
  app->choice_popover =
      GTK_WIDGET (gtk_builder_get_object (builder, "choice_popover"));
  gtk_popover_set_offset (GTK_POPOVER (app->choice_popover), 0, -6);
  g_signal_connect (app->choice_popover, "show",
                    G_CALLBACK (on_choice_popover_show), NULL);
  app->model_chip = GTK_WIDGET (gtk_builder_get_object (builder, "model_chip"));
  app->chip_model = GTK_WIDGET (gtk_builder_get_object (builder, "chip_model"));
  app->chip_effort =
      GTK_WIDGET (gtk_builder_get_object (builder, "chip_effort"));
  app->web_toggle =
      GTK_WIDGET (gtk_builder_get_object (builder, "web_toggle"));

  AdwStatusPage *empty = ADW_STATUS_PAGE (
      gtk_builder_get_object (builder, "empty_status"));
  g_autofree gchar *hint = format_shortcut_hint (
      _ ("Enter to send · Shift+Enter for a new line · %s+N for a new chat"));
  adw_status_page_set_description (empty, hint);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle),
                                app->web_enabled);
  g_signal_connect (app->web_toggle, "toggled", G_CALLBACK (on_web_toggled),
                    NULL);

  wrap_chat_width (ADW_BIN (gtk_builder_get_object (builder,
                                                    "messages_width")));
  wrap_chat_width (ADW_BIN (gtk_builder_get_object (builder, "input_width")));

  gtk_image_set_pixel_size (
      GTK_IMAGE (gtk_button_get_child (GTK_BUTTON (toggle))), 15);
  g_signal_connect (toggle, "clicked", G_CALLBACK (on_toggle_sidebar), NULL);
  GtkWidget *context_popover =
      GTK_WIDGET (gtk_builder_get_object (builder, "context_popover"));
  g_signal_connect (context_popover, "show",
                    G_CALLBACK (on_context_popover_show), NULL);
  GtkWidget *nav_popover = GTK_WIDGET (
      gtk_menu_button_get_popover (GTK_MENU_BUTTON (app->message_nav)));
  g_signal_connect (nav_popover, "show",
                    G_CALLBACK (on_message_nav_popover_show), NULL);
  g_signal_connect (gtk_builder_get_object (builder, "system_prompt"),
                    "clicked", G_CALLBACK (on_prompt_clicked), NULL);
  g_signal_connect (app->compress_button, "clicked",
                    G_CALLBACK (on_compress_clicked), NULL);

  g_signal_connect (app->message_nav_list, "row-activated",
                    G_CALLBACK (on_message_nav_activate), NULL);
  g_signal_connect (app->message_nav_search, "changed",
                    G_CALLBACK (on_message_nav_search_changed), NULL);
  g_signal_connect (app->message_nav_search, "activate",
                    G_CALLBACK (on_message_nav_search_activate), NULL);
  g_signal_connect_swapped (app->message_nav_search, "stop-search",
                            G_CALLBACK (gtk_menu_button_popdown),
                            app->message_nav);
  g_signal_connect (message_nav_latest, "clicked",
                    G_CALLBACK (on_message_nav_latest), NULL);

  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (app->scroller);
  GtkWidget *viewport = gtk_scrolled_window_get_child (scroller);
  /* Manage focus scrolling manually so clicking visible text to start a
     selection does not make GtkViewport jump-scroll the bubble. */
  gtk_viewport_set_scroll_to_focus (GTK_VIEWPORT (viewport), FALSE);
  g_signal_connect_object (app->window, "notify::focus-widget",
                           G_CALLBACK (on_chat_focus_changed), viewport, 0);
  attach_chat_blank_selection (viewport, app->messages);

  /* The external scrollbar floats above the content without shifting it. */
  GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment (scroller);
  gtk_scrollbar_set_adjustment (GTK_SCROLLBAR (app->chat_bar), vadj);
  GtkEventController *hover = gtk_event_controller_motion_new ();
  g_signal_connect (hover, "enter", G_CALLBACK (on_chat_bar_enter), NULL);
  gtk_widget_add_controller (app->chat_bar, hover);
  app->scroll.chat.adj = vadj;
  g_signal_connect (app->window, "realize", G_CALLBACK (on_chat_realize), NULL);
  g_signal_connect (vadj, "changed", G_CALLBACK (on_content_changed), NULL);
  g_signal_connect (vadj, "value-changed", G_CALLBACK (on_value_changed), NULL);

  g_signal_connect (cancel_edit, "clicked", G_CALLBACK (on_cancel_edit), NULL);
  g_signal_connect (app->attach, "clicked", G_CALLBACK (on_attach_image), NULL);
  gtk_widget_set_size_request (app->input_frame, -1, INPUT_MIN_HEIGHT);
  gtk_accessible_update_property (
      GTK_ACCESSIBLE (app->input), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
      _ ("Message. Enter to send, Shift+Enter for a new line"), -1);
  GtkEventController *keys = gtk_event_controller_key_new ();
  /* Handle shortcuts before GtkTextView's bubble-phase IM controller. */
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_input_key), NULL);
  gtk_widget_add_controller (app->input, keys);
  g_signal_connect (app->input, "preedit-changed",
                    G_CALLBACK (on_input_preedit), NULL);
  g_signal_connect (app->input, "paste-clipboard", G_CALLBACK (on_input_paste),
                    NULL);
  md_attach_paragraph_selection (GTK_TEXT_VIEW (app->input));

  GtkAdjustment *input_adj = gtk_scrolled_window_get_vadjustment (
      GTK_SCROLLED_WINDOW (app->input_frame));
  app->scroll.input.adj = input_adj;
  g_signal_connect (input_adj, "changed", G_CALLBACK (on_input_content_changed),
                    NULL);
  g_signal_connect (input_adj, "value-changed",
                    G_CALLBACK (on_input_value_changed), NULL);
  connect_input_buffer (gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input)));
  GtkAdjustment *input_width = gtk_scrolled_window_get_hadjustment (
      GTK_SCROLLED_WINDOW (app->input_frame));
  g_signal_connect_swapped (input_width, "notify::page-size",
                            G_CALLBACK (queue_input_fit), NULL);

  gtk_image_set_pixel_size (
      GTK_IMAGE (gtk_button_get_child (GTK_BUTTON (app->send))), 15);
  g_signal_connect (app->send, "clicked", G_CALLBACK (on_send_clicked), NULL);
  refresh_choices ();

  return floating_builder_widget (g_steal_pointer (&builder), view);
}

static void
on_window_pressed (GtkGestureClick *gesture G_GNUC_UNUSED,
                   int              n_press G_GNUC_UNUSED,
                   double           x G_GNUC_UNUSED,
                   double           y G_GNUC_UNUSED,
                   GtkWindow       *window)
{
  /* GTK keeps keyboard focus rings on when a click moves focus. */
  gtk_window_set_focus_visible (window, FALSE);
}

static void
on_window_rename_press (GtkGestureClick *gesture G_GNUC_UNUSED,
                        int              n_press G_GNUC_UNUSED,
                        double           x,
                        double           y,
                        GtkWindow       *window)
{
  if (app == NULL || app->rename.row == NULL || app->rename.entry == NULL ||
      app->rename.finish_source != 0 || modal_open ())
    {
      return;
    }
  GtkWidget *picked =
      gtk_widget_pick (GTK_WIDGET (window), x, y, GTK_PICK_DEFAULT);
  if (picked == app->rename.entry ||
      (picked != NULL && gtk_widget_is_ancestor (picked, app->rename.entry)))
    {
      return;
    }
  queue_rename_finish ();
}

void
build_shell (void)
{
  g_signal_connect (app->window, "notify::visible-dialog",
                    G_CALLBACK (on_visible_dialog_changed), NULL);
  gtk_widget_set_size_request (app->window, 832, 600);
  GtkGesture *press = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (press), 0);
  GtkEventController *controller = GTK_EVENT_CONTROLLER (press);
  gtk_event_controller_set_static_name (controller, "gchat-pointer-focus");
  gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
  gtk_event_controller_set_propagation_limit (controller, GTK_LIMIT_NONE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_window_pressed),
                    app->window);
  gtk_widget_add_controller (app->window, controller);

  /* Clicking non-focusable areas (blank chat, welcome screen, header bar)
     does not trigger focus-leave on the rename entry. Keep the default
     GTK_LIMIT_SAME_NATIVE so the entry's own context-menu popover is
     excluded. */
  GtkGesture *dismiss = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (dismiss), 0);
  GtkEventController *dismiss_ctrl = GTK_EVENT_CONTROLLER (dismiss);
  gtk_event_controller_set_static_name (dismiss_ctrl, "gchat-rename-dismiss");
  gtk_event_controller_set_propagation_phase (dismiss_ctrl, GTK_PHASE_CAPTURE);
  g_signal_connect (dismiss, "pressed", G_CALLBACK (on_window_rename_press),
                    app->window);
  gtk_widget_add_controller (app->window, dismiss_ctrl);

  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/shell.ui");
  app->toasts = GTK_WIDGET (gtk_builder_get_object (builder, "shell"));
  app->shell_overlay =
      GTK_WIDGET (gtk_builder_get_object (builder, "shell_overlay"));
  app->split = GTK_WIDGET (gtk_builder_get_object (builder, "split"));
  adw_overlay_split_view_set_sidebar (ADW_OVERLAY_SPLIT_VIEW (app->split),
                                      build_sidebar ());
  adw_overlay_split_view_set_content (ADW_OVERLAY_SPLIT_VIEW (app->split),
                                      build_content ());
  adw_application_window_set_content (ADW_APPLICATION_WINDOW (app->window),
                                      app->toasts);
  gtk_window_set_focus (GTK_WINDOW (app->window), app->input);
}

static void
on_new_chat_action (GSimpleAction *action G_GNUC_UNUSED,
                    GVariant      *param G_GNUC_UNUSED,
                    gpointer       data G_GNUC_UNUSED)
{
  on_new_chat ();
}

static void
on_focus_input_action (GSimpleAction *action G_GNUC_UNUSED,
                       GVariant      *param G_GNUC_UNUSED,
                       gpointer       data G_GNUC_UNUSED)
{
  if (!modal_open ())
    gtk_widget_grab_focus (app->input);
}

static void
on_search_action (GSimpleAction *action G_GNUC_UNUSED,
                  GVariant      *param G_GNUC_UNUSED,
                  gpointer       data G_GNUC_UNUSED)
{
  if (request_busy () || modal_open ())
    return;
  adw_overlay_split_view_set_show_sidebar (ADW_OVERLAY_SPLIT_VIEW (app->split),
                                           TRUE);
  gtk_widget_grab_focus (app->search);
}

static void
on_settings_action (GSimpleAction *action G_GNUC_UNUSED,
                    GVariant      *param G_GNUC_UNUSED,
                    gpointer       data G_GNUC_UNUSED)
{
  if (!modal_open ())
    on_settings_clicked (NULL, NULL);
}

static void
on_stop_action (GSimpleAction *action G_GNUC_UNUSED,
                GVariant      *param G_GNUC_UNUSED,
                gpointer       data G_GNUC_UNUSED)
{
  if (request_busy ())
    g_cancellable_cancel (app->request.cancel);
}

static void
on_cycle_model_action (GSimpleAction *action G_GNUC_UNUSED,
                       GVariant      *param G_GNUC_UNUSED,
                       gpointer       data G_GNUC_UNUSED)
{
  if (request_busy () || modal_open ())
    return;
  guint i = 0;
  while (i < model_count () && !g_str_equal (model_at (i)->ref, app->model))
    i++;
  guint next = i < model_count () ? (i + 1) % model_count () : 0;
  on_model_choice (NULL, (gpointer) model_at (next)->ref);
}

static void
on_cycle_effort_action (GSimpleAction *action G_GNUC_UNUSED,
                        GVariant      *param G_GNUC_UNUSED,
                        gpointer       data G_GNUC_UNUSED)
{
  const Model *model = model_lookup (app->model);
  if (request_busy () || modal_open () || !model_can_cycle_effort (model))
    return;
  const Choice *current = model_effort (model, app->effort);
  guint index = (guint) (current - EFFORTS);
  do
    index = (index + 1) % EFFORT_COUNT;
  while (!(model->efforts & (1u << index)));
  on_effort_choice (NULL, (gpointer) EFFORTS[index].value);
}

static void
on_close_action (GSimpleAction *action G_GNUC_UNUSED,
                 GVariant      *param G_GNUC_UNUSED,
                 gpointer       data G_GNUC_UNUSED)
{
  gtk_window_close (GTK_WINDOW (app->window));
}

void
on_quit_action (GSimpleAction *action G_GNUC_UNUSED,
                GVariant      *param G_GNUC_UNUSED,
                gpointer       data G_GNUC_UNUSED)
{
  /* GApplication::shutdown cannot veto a quit or wait for held tasks. */
  if (!app->closing && !on_close (GTK_WINDOW (app->window), NULL))
    gtk_window_destroy (GTK_WINDOW (app->window));
}

void
register_actions (GtkApplication *gtk_app)
{
  const GActionEntry actions[] = {
    { .name = "new-chat", .activate = on_new_chat_action },
    { .name = "focus-input", .activate = on_focus_input_action },
    { .name = "search", .activate = on_search_action },
    { .name = "settings", .activate = on_settings_action },
    { .name = "stop", .activate = on_stop_action },
    { .name = "cycle-model", .activate = on_cycle_model_action },
    { .name = "cycle-effort", .activate = on_cycle_effort_action },
    { .name = "close", .activate = on_close_action },
  };
  const GActionEntry app_actions[] = {
    { .name = "quit", .activate = on_quit_action },
  };
  g_action_map_add_action_entries (G_ACTION_MAP (app->window), actions,
                                   G_N_ELEMENTS (actions), NULL);
  g_action_map_add_action_entries (G_ACTION_MAP (gtk_app), app_actions,
                                   G_N_ELEMENTS (app_actions), NULL);
  const struct
  {
    const gchar *action, *key;
  } shortcuts[] = {
    { "win.new-chat", "n" },
    { "win.focus-input", "l" },
    { "win.search", "f" },
    { "win.settings", "comma" },
    { "win.stop", "period" },
    { "win.cycle-model", "<Shift>m" },
    { "win.cycle-effort", "<Shift>t" },
    { "win.close", "w" },
    { "app.quit", "q" },
  };
  /* GTK 4 parses <Primary> as Ctrl, even on macOS. */
  const gchar *modifier = uses_macos_display () ? "<Meta>" : "<Control>";
  for (guint i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    {
      g_autofree gchar *accel = g_strconcat (modifier, shortcuts[i].key, NULL);
      const gchar *accels[] = { accel, NULL };
      gtk_application_set_accels_for_action (gtk_app, shortcuts[i].action,
                                             accels);
    }
}

static void
activate (GtkApplication *gtk_app,
          gpointer        data G_GNUC_UNUSED)
{
  if (app->window != NULL && !app->closing)
    {
      gtk_window_present (GTK_WINDOW (app->window));
      return;
    }

#if defined (GCHAT_APPIMAGE) || defined (__APPLE__)
  /* Initialize GtkSourceView before rebinding bundled locale domains so its
     internal bindtextdomain() call does not overwrite the bundle path later. */
  gtk_source_init ();
#endif
  i18n_bind_bundle_domains ();
  g_autofree gchar *theme = config_get ("theme");
  apply_theme (theme);

  g_clear_object (&app->window);
  app->closing = FALSE;
  app->layout.height_request = 0;
  app->window = adw_application_window_new (gtk_app);
  g_object_ref (app->window);
  gtk_window_set_default_size (GTK_WINDOW (app->window), 940, 800);
  g_signal_connect (app->window, "close-request", G_CALLBACK (on_close), NULL);

  build_shell ();

  register_actions (gtk_app);

  load_css ();
  rebuild_sidebar ();
  render_chat ();
  update_send_state ();
  gtk_window_present (GTK_WINDOW (app->window));
  fit_input_height ();

  if (app->api_key == NULL && (app->models == NULL || app->models->len == 0))
    prompt_api_key ();
  schedule_update_check ();
}

int
gchat_main (int     argc,
            gchar **argv)
{
  g_autofree gchar *language = config_get ("language");
  i18n_init (language);

  g_autoptr (GError) error = NULL;
#ifdef __APPLE__
  if (!macos_bundle_init (&error))
    {
      g_printerr ("%s\n", error->message);
      return 1;
    }
#endif
  Chat *current = NULL;
  g_autofree gchar *model = NULL;
  g_autofree gchar *effort = NULL;
  g_autofree gchar *path = store_session_path ();
  gint lock = store_lock (path, &error);
  if (lock < 0)
    {
      g_printerr ("%s\n", error->message);
      return 1;
    }
  g_autoptr (sqlite3) db = store_open (path, &error);
  g_autoptr (GPtrArray) chats = NULL;
  if (db != NULL)
    chats = store_load (db, &current, &model, &effort, &error);
  if (chats == NULL)
    {
      g_printerr (_ ("Unable to open conversation database: %s\n"),
                  error->message);
      g_clear_pointer (&db, sqlite3_close);
      close (lock);
      return 1;
    }

  store_cleanup_images (db, path);
  app = g_new0 (App, 1);
  app->db = g_steal_pointer (&db);
  /* Allow an in-progress read of an inactive session to release its lock. */
  sqlite3_busy_timeout (app->db, 250);
  app->deleted_chat_ids = g_ptr_array_new_with_free_func (g_free);
  app->chats = g_steal_pointer (&chats);
  app->model = g_steal_pointer (&model);
  app->effort = g_steal_pointer (&effort);
  app->auto_title = load_bool_preference ("auto_title", TRUE);
  app->confirm_delete_chat = load_bool_preference ("confirm_delete_chat", TRUE);
  app->web_enabled = load_bool_preference ("web_enabled", FALSE);
  app->latest_reminder = load_bool_preference ("latest_reminder", FALSE);
  app->auto_load_images = load_bool_preference ("auto_load_images", FALSE);
  app->check_updates = load_bool_preference ("check_updates", TRUE);
  md_set_auto_load_images (app->auto_load_images);
  app->auto_compact = load_bool_preference ("auto_compact", FALSE);
  app->context_threshold = load_context_threshold ();
  app->context_keep_turns = load_context_keep_turns ();
  app->default_system_prompt = config_get ("default_system_prompt");

  load_providers ();
  app->title_model = config_get ("title_model");
  app->summary_model = config_get ("summary_model");
  app->title_effort = config_get ("title_effort");
  app->summary_effort = config_get ("summary_effort");
  if (app->model == NULL || !*app->model)
    {
      g_free (app->model);
      app->model = g_strdup (model_at (0)->ref);
    }
  if (find_choice (EFFORTS, G_N_ELEMENTS (EFFORTS), app->effort) == NULL)
    {
      g_free (app->effort);
      app->effort = g_strdup ("high");
    }

  app->chat = current;
  if (app->chat == NULL)
    {
      app->chat = chat_new_empty ();
      g_ptr_array_add (app->chats, app->chat);
    }
  app->chat->last_used = ++app->chat_use_seq;
  const gchar *env_key = g_getenv ("DEEPSEEK_API_KEY");
  app->api_key = (env_key != NULL && *env_key)
                     ? g_strdup (env_key)
                     : config_get ("api_key");
  g_autofree gchar *deepseek_url = config_get ("deepseek_url");
  if (provider_valid (deepseek_url, NULL))
    app->deepseek_url = g_steal_pointer (&deepseek_url);
  g_autofree gchar *mode = config_get ("proxy_mode");
  g_autofree gchar *url = config_get ("proxy_url");
  app->session = proxy_session_new (mode, url);
  md_set_proxy_resolver (soup_session_get_proxy_resolver (app->session),
                         proxy_uses_system_mode (mode));

  /* Prevent GTK initialization from resetting the locale prepared by
     i18n_init(). */
  gtk_disable_setlocale ();
  g_autoptr (AdwApplication) gtk_app = adw_application_new (
      GCHAT_APPLICATION_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (gtk_app, "activate", G_CALLBACK (activate), NULL);
  g_signal_connect (gtk_app, "shutdown", G_CALLBACK (on_shutdown), NULL);

  int status = g_application_run (G_APPLICATION (gtk_app), argc, argv);
  if (app->window != NULL && (!app->closing || app->save_failed))
    status = 1;
  app_clear ();
  close (lock);
  return status;
}

void
app_clear (void)
{
  app->closing = TRUE;
  cancel_ui_updates ();
  if (app->window != NULL)
    {
      gtk_window_destroy (GTK_WINDOW (app->window));
      cancel_ui_updates ();
      g_clear_object (&app->window);
    }
  g_clear_object (&app->session);
  md_set_proxy_resolver (NULL, FALSE);
  request_clear ();
  g_clear_object (&app->image_cancel);
  update_clear ();
  invalidate_retry ();
  g_ptr_array_unref (app->chats);
  g_ptr_array_unref (app->deleted_chat_ids);
  g_clear_pointer (&app->usage.pending, g_ptr_array_unref);
  sqlite3_close (app->db);
  g_free (app->model);
  g_free (app->effort);
  g_free (app->api_key);
  g_free (app->deepseek_url);
  g_free (app->title_model);
  g_free (app->summary_model);
  g_free (app->title_effort);
  g_free (app->summary_effort);
  g_clear_pointer (&app->models, g_ptr_array_unref);
  g_clear_pointer (&app->providers, json_array_unref);
  g_free (app->default_system_prompt);
  g_free (app->kill_text);
  g_queue_clear_full (&app->pending_toasts, g_object_unref);
  clear_image_caches ();
  g_clear_pointer (&app, g_free);
}
