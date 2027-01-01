/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <string.h>

/* ---------- bubbles ---------- */

static void
bubble_state_free (gpointer data)
{
  BubbleState *state = data;
  message_unref (state->message);
  g_free (state);
}

BubbleState *
bubble_state (GtkWidget *bubble)
{
  if (bubble == NULL)
    return NULL;
  return g_object_get_data (G_OBJECT (bubble), "bubble-state");
}

GtkWidget *
icon_button (const gchar *icon,
             gint         px,
             gboolean     compact,
             const gchar *tooltip)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon);
  GtkWidget *image = gtk_button_get_child (GTK_BUTTON (button));
  if (image != NULL && GTK_IS_IMAGE (image))
    gtk_image_set_pixel_size (GTK_IMAGE (image), px);
  gtk_widget_add_css_class (button, "flat");
  if (compact)
    gtk_widget_add_css_class (button, "compact-action");
  if (tooltip != NULL)
    gtk_widget_set_tooltip_text (button, tooltip);
  return button;
}

static void
on_copy_message (GtkButton *button,
                 gpointer   data)
{
  BubbleState *state = bubble_state (GTK_WIDGET (data));
  const Message *msg = state->message;
  const gchar *text = NULL;
  if (msg != NULL)
    {
      text = msg->content;
      if ((text == NULL || !*text) && msg->role != MESSAGE_ROLE_USER)
        text = msg->reasoning;
    }
  if (text == NULL)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)), text);
  app_toast (_ ("Copied"));
}

/* The message action row supports copy, edit, fork, regenerate, and delete. */
static GtkWidget *
add_bubble_action (GtkWidget   *bubble,
                   const gchar *icon,
                   const gchar *tooltip,
                   GCallback    callback)
{
  BubbleState *state = bubble_state (bubble);
  GtkWidget *button = icon_button (icon, 14, TRUE, tooltip);
  g_signal_connect (button, "clicked", callback, bubble);
  gtk_box_append (GTK_BOX (state->actions), button);
  return button;
}

/* Return the borrowed last message widget, ignoring a trailing marker. */
GtkWidget *
last_message_bubble (GtkWidget *messages)
{
  GtkWidget *last = gtk_widget_get_last_child (messages);
  if (last != NULL && last == app->summary_marker)
    return gtk_widget_get_prev_sibling (last);
  return last;
}

void
update_bubble_actions (GtkWidget *bubble)
{
  GtkWidget *parent = gtk_widget_get_parent (bubble);
  BubbleState *state = bubble_state (bubble);
  if (state == NULL)
    return;
  gboolean show = (parent != NULL && last_message_bubble (parent) == bubble) ||
                  gtk_event_controller_focus_contains_focus (state->focus) ||
                  (state->usage_button != NULL &&
                   gtk_menu_button_get_active (
                       GTK_MENU_BUTTON (state->usage_button))) ||
                  state->hovered;
  gtk_widget_set_opacity (state->actions, show ? 1 : 0);
  gtk_widget_set_can_target (state->actions, show);
}

static void
append_usage_kv_row (GtkBox      *box,
                     const gchar *label_text,
                     const gchar *value_text,
                     gboolean     strong)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (row, "popover-info-row");
  GtkWidget *key = gtk_label_new (label_text);
  gtk_label_set_xalign (GTK_LABEL (key), 0);
  gtk_widget_set_valign (key, GTK_ALIGN_START);
  gtk_widget_add_css_class (key, "dimmed");
  GtkWidget *value = gtk_label_new (value_text);
  gtk_label_set_xalign (GTK_LABEL (value), 1);
  gtk_widget_set_hexpand (value, TRUE);
  gtk_widget_add_css_class (value, "numeric");
  if (strong)
    gtk_widget_add_css_class (value, "heading");
  gtk_box_append (GTK_BOX (row), key);
  gtk_box_append (GTK_BOX (row), value);
  gtk_box_append (box, row);
}

static GtkWidget *
build_message_usage_popover (const MessageUsage *usage)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_size_request (box, 230, -1);
  g_object_set (box, "margin-top", 6, "margin-bottom", 6, "margin-start", 6,
                "margin-end", 6, NULL);

  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *title = gtk_label_new (_ ("Token usage"));
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_widget_add_css_class (title, "heading");
  GtkWidget *model_label = gtk_label_new (model_display_name (usage->model));
  gtk_widget_add_css_class (model_label, "dimmed");
  gtk_widget_add_css_class (model_label, "caption");
  gtk_box_append (GTK_BOX (header), title);
  gtk_box_append (GTK_BOX (header), model_label);
  gtk_box_append (GTK_BOX (box), header);

  GtkWidget *details = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  g_autofree gchar *prompt = format_int64_grouped (usage->prompt_tokens);
  append_usage_kv_row (GTK_BOX (details), _ ("Input"), prompt, FALSE);
  if (usage->prompt_tokens > 0)
    {
      g_autofree gchar *hit = format_int64_grouped (usage->cache_hit_tokens);
      g_autofree gchar *hit_text = g_strdup_printf (
          "%s (%u%%)", hit,
          usage_percent (usage->cache_hit_tokens, usage->prompt_tokens));
      append_usage_kv_row (GTK_BOX (details), _ ("Cache hit"), hit_text, FALSE);
      g_autofree gchar *miss = format_int64_grouped (usage->cache_miss_tokens);
      append_usage_kv_row (GTK_BOX (details), _ ("Cache miss"), miss, FALSE);
    }

  g_autofree gchar *completion =
      format_int64_grouped (usage->completion_tokens);
  append_usage_kv_row (GTK_BOX (details), _ ("Output"), completion, FALSE);
  if (usage->reasoning_tokens > 0)
    {
      g_autofree gchar *reasoning =
          format_int64_grouped (usage->reasoning_tokens);
      append_usage_kv_row (GTK_BOX (details), _ ("Reasoning"), reasoning,
                           FALSE);
    }
  gtk_box_append (GTK_BOX (box), details);

  gtk_box_append (GTK_BOX (box),
                  gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));

  g_autofree gchar *total = format_int64_grouped (usage->prompt_tokens +
                                                  usage->completion_tokens);
  append_usage_kv_row (GTK_BOX (box), _ ("Total"), total, TRUE);

  GtkWidget *popover = gtk_popover_new ();
  gtk_popover_set_child (GTK_POPOVER (popover), box);
  return popover;
}

void
create_message_usage_popover (GtkMenuButton *button,
                              gpointer       data)
{
  BubbleState *state = data;
  GtkWidget *popover = build_message_usage_popover (&state->message->usage);
  gtk_menu_button_set_popover (button, popover);
  gtk_menu_button_set_create_popup_func (button, NULL, NULL, NULL);
}

static void
add_usage_action (GtkWidget *bubble)
{
  BubbleState *state = bubble_state (bubble);
  const Message *msg = state->message;
  GtkWidget *button = gtk_menu_button_new ();
  gtk_menu_button_set_has_frame (GTK_MENU_BUTTON (button), FALSE);
  gtk_menu_button_set_direction (GTK_MENU_BUTTON (button), GTK_ARROW_UP);
  gtk_widget_add_css_class (button, "flat");
  gtk_widget_add_css_class (button, "msg-usage");
  gtk_widget_set_tooltip_text (button, _ ("Token usage"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _ ("Token usage"), -1);

  g_autofree gchar *in_short = format_tokens_compact (msg->usage.prompt_tokens);
  g_autofree gchar *out_short =
      format_tokens_compact (msg->usage.completion_tokens);
  g_autofree gchar *summary =
      g_strdup_printf ("↑%s ↓%s", in_short, out_short);
  GtkWidget *label = gtk_label_new (summary);
  gtk_widget_add_css_class (label, "caption");
  gtk_widget_add_css_class (label, "numeric");
  gtk_menu_button_set_child (GTK_MENU_BUTTON (button), label);
  gtk_menu_button_set_create_popup_func (GTK_MENU_BUTTON (button),
                                         create_message_usage_popover, state,
                                         NULL);
  g_signal_connect_swapped (button, "notify::active",
                            G_CALLBACK (update_bubble_actions), bubble);
  state->usage_button = button;
  gtk_box_append (GTK_BOX (state->actions), button);
}

static void
on_bubble_focus_changed (GObject    *controller,
                         GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer    data G_GNUC_UNUSED)
{
  GtkWidget *bubble =
      gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (controller));
  if (bubble != NULL)
    update_bubble_actions (bubble);
}

static void
on_bubble_enter (GtkEventControllerMotion *controller G_GNUC_UNUSED,
                 double                    x G_GNUC_UNUSED,
                 double                    y G_GNUC_UNUSED,
                 gpointer                  data)
{
  GtkWidget *bubble = data;
  BubbleState *state = bubble_state (bubble);
  if (state != NULL)
    state->hovered = TRUE;
  update_bubble_actions (bubble);
}

static void
on_bubble_leave (GtkEventControllerMotion *controller G_GNUC_UNUSED,
                 gpointer                  data)
{
  GtkWidget *bubble = data;
  BubbleState *state = bubble_state (bubble);
  if (state != NULL)
    state->hovered = FALSE;
  update_bubble_actions (bubble);
}

static GtkWidget *
bubble_new_at (MessageRole role,
               GtkWidget  *after,
               gboolean    prepend)
{
  gboolean is_user = role == MESSAGE_ROLE_USER;

  GtkWidget *bubble = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (bubble, "msg");
  if (is_user)
    gtk_widget_set_halign (bubble, GTK_ALIGN_END);

  /* Lay out the body and the action row separately; the user background shrinks
     to the body plus the fixed padding. */
  GtkWidget *surface = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  if (is_user)
    {
      gtk_widget_add_css_class (surface, "user-bubble");
      gtk_widget_set_halign (surface, GTK_ALIGN_END);
    }
  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_box_append (GTK_BOX (surface), body);
  gtk_box_append (GTK_BOX (bubble), surface);

  GtkWidget *actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (actions, "msg-actions-row");
  if (is_user)
    gtk_widget_set_halign (actions, GTK_ALIGN_END);
  GtkWidget *copy =
      icon_button ("edit-copy-symbolic", 14, TRUE,
                   is_user ? _ ("Copy message") : _ ("Copy reply"));
  g_signal_connect (copy, "clicked", G_CALLBACK (on_copy_message), bubble);
  gtk_box_append (GTK_BOX (actions), copy);
  gtk_box_append (GTK_BOX (bubble), actions);

  GtkEventController *focus = gtk_event_controller_focus_new ();
  g_signal_connect (focus, "notify::contains-focus",
                    G_CALLBACK (on_bubble_focus_changed), NULL);
  gtk_widget_add_controller (bubble, focus);
  GtkEventController *motion = gtk_event_controller_motion_new ();
  g_signal_connect (motion, "enter", G_CALLBACK (on_bubble_enter), bubble);
  g_signal_connect (motion, "leave", G_CALLBACK (on_bubble_leave), bubble);
  gtk_widget_add_controller (bubble, motion);

  BubbleState *state = g_new0 (BubbleState, 1);
  state->body = body;
  state->actions = actions;
  state->focus = GTK_EVENT_CONTROLLER_FOCUS (focus);
  g_object_set_data_full (G_OBJECT (bubble), "bubble-state", state,
                          bubble_state_free);
  if (prepend)
    {
      gtk_box_insert_child_after (GTK_BOX (app->messages), bubble, after);
    }
  else
    {
      GtkWidget *previous = last_message_bubble (app->messages);
      gtk_box_append (GTK_BOX (app->messages), bubble);
      if (previous != NULL)
        {
          BubbleState *prev = bubble_state (previous);
          if (prev->regenerate != NULL)
            {
              gtk_box_remove (GTK_BOX (prev->actions), prev->regenerate);
              prev->regenerate = NULL;
            }
          update_bubble_actions (previous);
        }
    }
  update_bubble_actions (bubble);
  return bubble;
}

/* ---------- chat rendering ---------- */

static void
nav_row_state_free (gpointer data)
{
  NavRowState *state = data;
  g_free (state->search_text);
  g_free (state);
}

NavRowState *
nav_row_state (GtkWidget *row)
{
  if (row == NULL)
    return NULL;
  return g_object_get_data (G_OBJECT (row), "nav-row-state");
}

static void
add_message_nav_row (GtkWidget   *bubble,
                     const gchar *content,
                     guint        index,
                     guint        turn)
{
  const gchar *start = content;
  while (g_ascii_isspace (*start))
    start++;
  if (*start == '\0')
    start = _ ("No text");
  const gchar *end = start;
  for (guint i = 0; i < 100 && *end != '\0'; i++)
    end = g_utf8_next_char (end);
  g_autofree gchar *preview = g_strndup (start, end - start);
  g_strdelimit (preview, "\r\n\t", ' ');
  g_autofree gchar *text = g_strdup_printf ("%u. %s%s", turn, preview,
                                            *end != '\0' ? "…" : "");
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  g_object_set (label, "margin-start", 8, "margin-end", 8,
                "margin-top", 6, "margin-bottom", 6, NULL);

  GtkWidget *row = gtk_list_box_row_new ();
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), label);
  /* The transcript owns the bubble and outlives its navigation row. */
  NavRowState *state = g_new0 (NavRowState, 1);
  state->bubble = bubble;
  state->index = index;
  state->search_text = g_utf8_casefold (content, -1);
  g_object_set_data_full (G_OBJECT (row), "nav-row-state", state,
                          nav_row_state_free);
  gtk_list_box_append (GTK_LIST_BOX (app->message_nav_list), row);
}

static void
bind_message_nav_bubble (guint      index,
                         GtkWidget *bubble)
{
  for (GtkWidget *row = gtk_widget_get_first_child (app->message_nav_list);
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      if (!GTK_IS_LIST_BOX_ROW (row))
        continue;
      NavRowState *state = nav_row_state (row);
      if (state != NULL && state->index == index)
        {
          state->bubble = bubble;
          return;
        }
    }
}

static void
reset_message_nav_scroll (void)
{
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (app->message_nav_scroller);
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (scroller);
  gtk_adjustment_set_value (adj, 0);
}

/* Disable vertical scrolling when the list is shorter than the scrollbar,
   or GTK_POLICY_AUTOMATIC reserves the scrollbar's natural height as blank
   space below the list. */
static void
update_message_nav_scroller (void)
{
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (app->message_nav_scroller);
  GtkWidget *vscrollbar = gtk_scrolled_window_get_vscrollbar (scroller);
  int list_nat = 0, sb_nat = 0;

  gtk_widget_measure (app->message_nav_list, GTK_ORIENTATION_VERTICAL, -1, NULL,
                      &list_nat, NULL, NULL);
  gtk_widget_measure (vscrollbar, GTK_ORIENTATION_VERTICAL, -1, NULL, &sb_nat,
                      NULL, NULL);

  GtkPolicyType vpolicy =
      list_nat < sb_nat ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC;
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, vpolicy);
}

static void
filter_message_nav (gboolean reset_scroll)
{
  const gchar *text =
      app->message_nav_search != NULL
          ? gtk_editable_get_text (GTK_EDITABLE (app->message_nav_search))
          : "";
  g_autofree gchar *query = g_utf8_casefold (text, -1);
  g_strstrip (query);

  /* Hide non-results from CSS so the theme can style the last visible row. */
  gboolean found = FALSE;
  for (GtkWidget *row = gtk_widget_get_first_child (app->message_nav_list);
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      if (!GTK_IS_LIST_BOX_ROW (row))
        continue;
      NavRowState *state = nav_row_state (row);
      const gchar *message = state != NULL ? state->search_text : "";
      gboolean matches = strstr (message, query) != NULL;
      gtk_widget_set_visible (row, matches);
      found |= matches;
    }
  gtk_widget_set_visible (app->message_nav_empty, !found);
  update_message_nav_scroller ();
  if (reset_scroll)
    reset_message_nav_scroll ();
}

void
sync_message_nav (guint turns)
{
  gtk_widget_set_visible (app->message_nav, turns > 0);
  if (turns == 0)
    {
      gtk_widget_set_visible (app->message_nav_empty, TRUE);
      update_message_nav_scroller ();
      return;
    }
  filter_message_nav (FALSE);
}

void
on_message_nav_popover_show (GtkWidget *popover G_GNUC_UNUSED,
                             gpointer   data G_GNUC_UNUSED)
{
  update_message_nav_scroller ();
}

void
on_message_nav_search_changed (GtkEditable *entry G_GNUC_UNUSED,
                               gpointer     data G_GNUC_UNUSED)
{
  filter_message_nav (TRUE);
}

static void prepend_earlier_messages (guint target_from);

void
cancel_history_scroll (void)
{
  g_clear_handle_id (&app->history.earlier_load_source, g_source_remove);
  g_clear_weak_pointer (&app->history.anchor);
}

void
on_message_nav_activate (GtkListBox    *list G_GNUC_UNUSED,
                         GtkListBoxRow *row,
                         gpointer       data G_GNUC_UNUSED)
{
  NavRowState *state = nav_row_state (GTK_WIDGET (row));
  if (state == NULL)
    return;

  /* Stop following before layout growth can pull the view to the bottom. */
  cancel_history_scroll ();
  stick_stop_smooth (&app->scroll.chat);
  app->scroll.chat.follow = FALSE;
  if (state->bubble == NULL)
    prepend_earlier_messages (state->index > 4 ? state->index - 4 : 0);
  gtk_menu_button_popdown (GTK_MENU_BUTTON (app->message_nav));
  if (state->bubble != NULL)
    scroll_to_message (state->bubble);
}

void
on_message_nav_search_activate (GtkSearchEntry *entry G_GNUC_UNUSED,
                                gpointer        data G_GNUC_UNUSED)
{
  GtkListBox *list = GTK_LIST_BOX (app->message_nav_list);
  for (GtkWidget *child = gtk_widget_get_first_child (app->message_nav_list);
       child != NULL; child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LIST_BOX_ROW (child) && gtk_widget_get_visible (child))
        {
          on_message_nav_activate (list, GTK_LIST_BOX_ROW (child), NULL);
          return;
        }
    }
}

void
on_message_nav_latest (GtkButton *button G_GNUC_UNUSED,
                       gpointer   data G_GNUC_UNUSED)
{
  gtk_menu_button_popdown (GTK_MENU_BUTTON (app->message_nav));
  scroll_bottom ();
}

void
clear_messages (void)
{
  invalidate_chat_gap_targets ();
  cancel_history_scroll ();
  app->history.rendered_from = 0;
  gtk_menu_button_popdown (GTK_MENU_BUTTON (app->message_nav));
  GtkListBox *list = GTK_LIST_BOX (app->message_nav_list);
  GtkListBoxRow *row;
  /* Remove only rows so the empty-state placeholder stays installed. */
  while ((row = gtk_list_box_get_row_at_index (list, 0)) != NULL)
    gtk_list_box_remove (list, GTK_WIDGET (row));
  gtk_editable_set_text (GTK_EDITABLE (app->message_nav_search), "");
  reset_message_nav_scroll ();
  app->summary_marker = NULL;
  clear_box_children (GTK_BOX (app->messages));
}

void
update_title (void)
{
  const gchar *title = app->chat->title[0] ? app->chat->title : "gchat";
  adw_window_title_set_title (ADW_WINDOW_TITLE (app->title_label), title);
  gtk_window_set_title (GTK_WINDOW (app->window), title);
}

/* The user body shrinks to its longest line, up to 520px; the bubble padding
   provides the space under a paragraph. */
void
layout_user_bubble (GtkWidget   *body,
                    const gchar *content)
{
  for (GtkWidget *child = gtk_widget_get_first_child (body); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_TEXT_VIEW (child))
        gtk_text_view_set_pixels_below_lines (GTK_TEXT_VIEW (child), 0);
    }
  g_autoptr (PangoLayout) layout =
      pango_layout_new (gtk_widget_get_pango_context (body));
  pango_layout_set_text (layout, content, -1);
  int width = 0;
  pango_layout_get_pixel_size (layout, &width, NULL);
  /* A shown GtkTextView reserves room for the cursor; add 2px so a trailing
     punctuation mark does not wrap. */
  gtk_widget_set_size_request (body, MIN (width + 2, 520), -1);
}

static void
on_remove_image (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data)
{
  if (request_locks_input ())
    return;
  GPtrArray **images = current_images ();
  guint index = GPOINTER_TO_UINT (data);
  if (*images == NULL || index >= (*images)->len)
    return;
  g_ptr_array_remove_index (*images, index);
  if ((*images)->len == 0)
    g_clear_pointer (images, g_ptr_array_unref);
  app->chat->dirty = TRUE;
  refresh_images ();
  save_session ();
  gtk_widget_grab_focus (app->input);
}

typedef struct
{
  gchar      *image_id;   /* Local attachment UUID, or NULL. */
  gchar      *image_url;  /* Remote HTTPS image URL, or NULL. */
  gchar      *source_url; /* Optional source page URL (http/https). */
  GdkTexture *preview;    /* Optional owned initial texture. */
} ImageViewerItem;

typedef struct
{
  /* Borrowed widgets owned by the overlay tree. */
  GtkWidget *scrim;
  GtkWidget *picture;
  GtkWidget *counter;
  GtkWidget *prev;
  GtkWidget *next;
  GtkWidget *open_link;
  GtkWidget *copy;
  GtkWidget *save;

  GWeakRef   previous_focus;
  GPtrArray *items; /* Owned ImageViewerItem entries. */
  guint      index;
  gboolean   full_loading;
  gboolean   full_ready;
  gboolean   split_was_sensitive;
} ImageViewerState;

static void
image_viewer_item_free (gpointer data)
{
  ImageViewerItem *item = data;
  g_free (item->image_id);
  g_free (item->image_url);
  g_free (item->source_url);
  g_clear_object (&item->preview);
  g_free (item);
}

static void
image_viewer_state_free (gpointer data)
{
  ImageViewerState *state = data;
  g_weak_ref_clear (&state->previous_focus);
  g_clear_pointer (&state->items, g_ptr_array_unref);
  g_free (state);
}

static void
on_image_viewer_destroy (GtkWidget *widget,
                         gpointer   data G_GNUC_UNUSED)
{
  /* Do not touch app->split here: GtkOverlay disposes its main child before
     overlay children. close_image_viewer () restores split sensitivity. */
  if (app != NULL && app->viewer == widget)
    app->viewer = NULL;
}

static void
close_image_viewer (void)
{
  if (app == NULL || app->viewer == NULL)
    return;
  GtkWidget *scrim = app->viewer;
  ImageViewerState *state =
      g_object_get_data (G_OBJECT (scrim), "viewer-state");
  g_autoptr (GtkWidget) restore =
      state != NULL ? g_weak_ref_get (&state->previous_focus) : NULL;
  gboolean was_sensitive = state != NULL ? state->split_was_sensitive : TRUE;
  app->viewer = NULL;
  if (app->split != NULL)
    gtk_widget_set_sensitive (app->split, was_sensitive);
  gtk_overlay_remove_overlay (GTK_OVERLAY (app->shell_overlay), scrim);
  if (restore != NULL && gtk_widget_get_mapped (restore))
    gtk_widget_grab_focus (restore);
}

static gboolean
point_in_picture (GtkPicture *picture,
                  GtkWidget  *scrim,
                  double      x,
                  double      y)
{
  graphene_rect_t rect;
  if (!gtk_widget_compute_bounds (GTK_WIDGET (picture), scrim, &rect))
    return FALSE;
  GdkPaintable *paintable = gtk_picture_get_paintable (picture);
  if (paintable == NULL)
    return FALSE;
  int iw = gdk_paintable_get_intrinsic_width (paintable);
  int ih = gdk_paintable_get_intrinsic_height (paintable);
  if (iw <= 0 || ih <= 0 || rect.size.width <= 0 || rect.size.height <= 0)
    return FALSE;
  double scale = MIN (rect.size.width / (double) iw,
                      rect.size.height / (double) ih);
  double draw_w = iw * scale;
  double draw_h = ih * scale;
  double draw_x = rect.origin.x + (rect.size.width - draw_w) / 2.0;
  double draw_y = rect.origin.y + (rect.size.height - draw_h) / 2.0;
  return x >= draw_x && x <= draw_x + draw_w && y >= draw_y &&
         y <= draw_y + draw_h;
}

static void
on_image_viewer_scrim_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                               gint             n_press G_GNUC_UNUSED,
                               gdouble          x,
                               gdouble          y,
                               gpointer         data)
{
  ImageViewerState *state = data;
  GtkWidget *picked =
      gtk_widget_pick (state->scrim, x, y, GTK_PICK_DEFAULT);
  if (picked != NULL &&
      (GTK_IS_BUTTON (picked) ||
       gtk_widget_get_ancestor (picked, GTK_TYPE_BUTTON) != NULL))
    {
      return;
    }
  if (!point_in_picture (GTK_PICTURE (state->picture), state->scrim, x, y))
    close_image_viewer ();
}

static GdkTexture *
widget_current_texture (GtkWidget *widget)
{
  while (widget != NULL)
    {
      if (GTK_IS_PICTURE (widget))
        {
          GdkPaintable *paintable =
              gtk_picture_get_paintable (GTK_PICTURE (widget));
          return GDK_IS_TEXTURE (paintable) ? GDK_TEXTURE (paintable) : NULL;
        }
      widget = gtk_widget_get_first_child (widget);
    }
  return NULL;
}

static void
update_viewer_actions (ImageViewerState *state)
{
  GdkPaintable *paintable =
      gtk_picture_get_paintable (GTK_PICTURE (state->picture));
  gboolean has_texture = GDK_IS_TEXTURE (paintable);
  const ImageViewerItem *item = g_ptr_array_index (state->items, state->index);
  gboolean can_copy = item->image_id != NULL
                          ? (has_texture && state->full_ready)
                          : (has_texture && !state->full_loading);
  gtk_widget_set_sensitive (state->copy, can_copy);
  gtk_widget_set_sensitive (state->save,
                            item->image_id != NULL ||
                                (has_texture && !state->full_loading));
}

static void
image_viewer_loaded (GtkWidget  *picture,
                     GdkTexture *texture)
{
  ImageViewerState *state = g_object_get_data (G_OBJECT (picture),
                                               "viewer-state");
  if (texture != NULL)
    {
      gtk_picture_set_paintable (GTK_PICTURE (picture),
                                 GDK_PAINTABLE (texture));
      if (state != NULL)
        state->full_ready = TRUE;
    }
  if (state != NULL)
    {
      state->full_loading = FALSE;
      update_viewer_actions (state);
    }
}

static void
image_viewer_show_index (ImageViewerState *state,
                         guint             index)
{
  if (state->items == NULL || index >= state->items->len)
    return;
  state->index = index;
  const ImageViewerItem *item = g_ptr_array_index (state->items, index);

  /* Cancel any pending high-resolution load from the previous image. */
  g_object_set_data (G_OBJECT (state->picture), "preview-cancel", NULL);
  g_object_set_data (G_OBJECT (state->picture), "image-cancel", NULL);
  gtk_picture_set_paintable (GTK_PICTURE (state->picture),
                             GDK_PAINTABLE (item->preview));
  state->full_loading = item->image_id != NULL || item->image_url != NULL;
  state->full_ready = FALSE;

  gboolean multi = state->items->len > 1;
  gtk_widget_set_visible (state->counter, multi);
  gtk_widget_set_visible (state->prev, multi);
  gtk_widget_set_visible (state->next, multi);
  if (multi)
    {
      g_autofree gchar *text =
          g_strdup_printf ("%u / %u", index + 1, state->items->len);
      gtk_label_set_text (GTK_LABEL (state->counter), text);
      gtk_widget_set_sensitive (state->prev, index > 0);
      gtk_widget_set_sensitive (state->next, index + 1 < state->items->len);
    }

  gtk_widget_set_visible (state->open_link, item->source_url != NULL);
  gtk_widget_set_tooltip_text (state->open_link, item->source_url);
  g_object_set_data_full (G_OBJECT (state->open_link), "source-url",
                          g_strdup (item->source_url), g_free);
  update_viewer_actions (state);

  if (item->image_id != NULL)
    image_full_load (state->picture, item->image_id, image_viewer_loaded);
  else if (item->image_url != NULL)
    {
      md_load_image_full_into (state->picture, item->image_url,
                               image_viewer_loaded);
    }
}

static void
on_image_viewer_step (GtkButton *button G_GNUC_UNUSED,
                      gpointer   data)
{
  ImageViewerState *state = data;
  gboolean forward = GPOINTER_TO_INT (
      g_object_get_data (G_OBJECT (button), "step-forward"));
  if (!forward && state->index > 0)
    image_viewer_show_index (state, state->index - 1);
  else if (forward && state->index + 1 < state->items->len)
    image_viewer_show_index (state, state->index + 1);
}

typedef struct
{
  gchar      *image_id; /* Local attachment UUID, or NULL. */
  GdkTexture *texture;  /* Fallback texture encoded as PNG. */
  GFile      *dest;     /* Owned destination file chosen by the user. */
} SaveImageTask;

static void
save_image_task_free (gpointer data)
{
  SaveImageTask *task = data;
  g_free (task->image_id);
  g_clear_object (&task->texture);
  g_clear_object (&task->dest);
  g_free (task);
}

static const gchar *
local_image_extension (const gchar *image_id)
{
  if (image_id == NULL)
    return "png";
  g_autofree gchar *path = image_path (image_id);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GFileInputStream) stream = g_file_read (file, NULL, NULL);
  if (stream == NULL)
    return "png";
  guint8 header[12];
  gssize n = g_input_stream_read (G_INPUT_STREAM (stream), header,
                                  sizeof header, NULL, NULL);
  if (n >= 8 && memcmp (header, "\x89PNG\r\n\x1a\n", 8) == 0)
    return "png";
  if (n >= 3 && memcmp (header, "\xff\xd8\xff", 3) == 0)
    return "jpg";
  if (n >= 6 && (memcmp (header, "GIF87a", 6) == 0 ||
                 memcmp (header, "GIF89a", 6) == 0))
    {
      return "gif";
    }
  if (n >= 12 && memcmp (header, "RIFF", 4) == 0 &&
      memcmp (header + 8, "WEBP", 4) == 0)
    {
      return "webp";
    }
  return "png";
}

static void
save_image_thread (GTask        *task,
                   gpointer      source G_GNUC_UNUSED,
                   gpointer      task_data,
                   GCancellable *cancel)
{
  SaveImageTask *req = task_data;
  g_autoptr (GBytes) bytes = NULL;
  if (req->image_id != NULL)
    {
      g_autofree gchar *path = image_path (req->image_id);
      g_autoptr (GFile) src = g_file_new_for_path (path);
      bytes = read_image_bytes (src, cancel, NULL);
    }
  else if (req->texture != NULL)
    {
      bytes = gdk_texture_save_to_png_bytes (req->texture);
    }
  if (bytes == NULL)
    {
      g_task_return_boolean (task, FALSE);
      return;
    }
  gsize len = 0;
  const guint8 *data = g_bytes_get_data (bytes, &len);
  gboolean ok = g_file_replace_contents (
      req->dest, (const char *) data, len, NULL, FALSE,
      G_FILE_CREATE_REPLACE_DESTINATION, NULL, cancel, NULL);
  g_task_return_boolean (task, ok);
}

static void
on_image_saved (GObject      *source G_GNUC_UNUSED,
                GAsyncResult *result,
                gpointer      data G_GNUC_UNUSED)
{
  gboolean ok = g_task_propagate_boolean (G_TASK (result), NULL);
  if (app == NULL || app->closing)
    return;
  app_toast (ok ? _ ("Image saved") : _ ("Failed to save image"));
}

static void
on_image_save_chosen (GObject      *source,
                      GAsyncResult *result,
                      gpointer      data)
{
  SaveImageTask *req = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) dest = gtk_file_dialog_save_finish (
      GTK_FILE_DIALOG (source), result, &error);
  if (dest == NULL)
    {
      if (!g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_DISMISSED) &&
          app != NULL && !app->closing)
        {
          app_toast (_ ("Failed to save image"));
        }
      save_image_task_free (req);
      return;
    }
  req->dest = g_steal_pointer (&dest);
  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_image_saved, NULL);
  g_task_set_task_data (task, req, save_image_task_free);
  g_task_run_in_thread (task, save_image_thread);
}

static void
on_image_viewer_copy (GtkButton *button G_GNUC_UNUSED,
                      gpointer   data)
{
  ImageViewerState *state = data;
  GdkPaintable *paintable =
      gtk_picture_get_paintable (GTK_PICTURE (state->picture));
  if (!GDK_IS_TEXTURE (paintable))
    return;
  GdkClipboard *clipboard =
      gtk_widget_get_clipboard (GTK_WIDGET (state->scrim));
  gdk_clipboard_set_texture (clipboard, GDK_TEXTURE (paintable));
  app_toast (_ ("Copied"));
}

static void
save_image_dialog (const gchar *image_id,
                   GdkTexture  *texture)
{
  if (image_id == NULL && texture == NULL)
    return;
  SaveImageTask *req = g_new0 (SaveImageTask, 1);
  req->image_id = g_strdup (image_id);
  req->texture = texture != NULL ? g_object_ref (texture) : NULL;
  const gchar *ext = req->image_id != NULL
                         ? local_image_extension (req->image_id)
                         : "png";
  g_autofree gchar *name = g_strdup_printf ("image.%s", ext);
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _ ("Save image"));
  gtk_file_dialog_set_initial_name (dialog, name);
  gtk_file_dialog_save (dialog, GTK_WINDOW (app->window), NULL,
                        on_image_save_chosen, req);
}

static void
on_image_viewer_save (GtkButton *button G_GNUC_UNUSED,
                      gpointer   data)
{
  ImageViewerState *state = data;
  const ImageViewerItem *item = g_ptr_array_index (state->items, state->index);
  GdkPaintable *paintable =
      gtk_picture_get_paintable (GTK_PICTURE (state->picture));
  GdkTexture *texture = GDK_IS_TEXTURE (paintable)
                            ? GDK_TEXTURE (paintable)
                            : NULL;
  save_image_dialog (item->image_id, texture);
}

typedef struct
{
  gchar      *image_id; /* Local attachment UUID, or NULL. */
  GdkTexture *texture;  /* Optional fallback texture. */
} ImageMenuTarget;

static void
image_menu_target_free (gpointer data)
{
  ImageMenuTarget *target = data;
  g_free (target->image_id);
  g_clear_object (&target->texture);
  g_free (target);
}

static void
copy_local_image_thread (GTask        *task,
                         gpointer      source G_GNUC_UNUSED,
                         gpointer      task_data,
                         GCancellable *cancel)
{
  ImageMenuTarget *req = task_data;
  g_autofree gchar *path = image_path (req->image_id);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GBytes) bytes = read_image_bytes (file, cancel, NULL);
  g_autoptr (GdkPixbuf) pixbuf =
      bytes != NULL
          ? decode_image_scaled (bytes, IMAGE_ATTACHMENT, IMAGE_VIEWER_MAX_SIDE,
                                 IMAGE_VIEWER_MAX_SIDE, NULL, NULL, NULL)
          : NULL;
  GdkTexture *texture = pixbuf != NULL ? image_texture (pixbuf) : NULL;
  g_task_return_pointer (task, texture, g_object_unref);
}

static void
on_local_image_copied (GObject      *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer      data G_GNUC_UNUSED)
{
  g_autoptr (GdkTexture) texture = g_task_propagate_pointer (
      G_TASK (result), NULL);
  if (app == NULL || app->closing)
    return;
  if (texture == NULL)
    {
      app_toast (_ ("Image unavailable"));
      return;
    }
  GdkClipboard *clipboard = gtk_widget_get_clipboard (app->window);
  gdk_clipboard_set_texture (clipboard, texture);
  app_toast (_ ("Copied"));
}

static void
on_image_menu_copy (GtkButton *button G_GNUC_UNUSED,
                    gpointer   data)
{
  ImageMenuTarget *target = data;
  if (target->image_id != NULL)
    {
      ImageMenuTarget *req = g_new0 (ImageMenuTarget, 1);
      req->image_id = g_strdup (target->image_id);
      g_autoptr (GTask) task =
          g_task_new (NULL, NULL, on_local_image_copied, NULL);
      g_task_set_task_data (task, req, image_menu_target_free);
      g_task_run_in_thread (task, copy_local_image_thread);
      return;
    }
  if (target->texture == NULL || app == NULL || app->window == NULL)
    return;
  GdkClipboard *clipboard = gtk_widget_get_clipboard (app->window);
  gdk_clipboard_set_texture (clipboard, target->texture);
  app_toast (_ ("Copied"));
}

static void
on_image_menu_save (GtkButton *button G_GNUC_UNUSED,
                    gpointer   data)
{
  ImageMenuTarget *target = data;
  save_image_dialog (target->image_id, target->texture);
}

static void
close_image_menu (GtkPopover *popover,
                  gpointer    data G_GNUC_UNUSED)
{
  GtkWidget *parent = gtk_widget_get_parent (GTK_WIDGET (popover));
  if (parent != NULL)
    {
      if (g_object_get_data (G_OBJECT (parent), "image-menu") == popover)
        g_object_set_data (G_OBJECT (parent), "image-menu", NULL);
      gtk_widget_unparent (GTK_WIDGET (popover));
    }
}

static GtkWidget *
image_menu_item (GtkWidget       *popover,
                 const gchar     *icon_name,
                 const gchar     *text,
                 GCallback        callback,
                 ImageMenuTarget *target)
{
  GtkWidget *button = gtk_button_new ();
  gtk_widget_add_css_class (button, "flat");
  gtk_widget_add_css_class (button, "row-menu-item");
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 15);
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (content), icon);
  gtk_box_append (GTK_BOX (content), label);
  gtk_button_set_child (GTK_BUTTON (button), content);
  /* Run the action before popdown so the popover's target stays alive. */
  g_signal_connect (button, "clicked", callback, target);
  g_signal_connect_swapped (button, "clicked",
                            G_CALLBACK (gtk_popover_popdown), popover);
  return button;
}

static void
show_image_menu (GtkWidget   *widget,
                 double       x,
                 double       y,
                 const gchar *image_id,
                 GdkTexture  *texture)
{
  if (app == NULL || app->shell_overlay == NULL ||
      (image_id == NULL && texture == NULL))
    {
      return;
    }
  GtkPopover *old =
      g_object_get_data (G_OBJECT (app->shell_overlay), "image-menu");
  if (old != NULL)
    close_image_menu (old, NULL);

  graphene_point_t src = GRAPHENE_POINT_INIT ((float) x, (float) y);
  graphene_point_t dst = src;
  if (!gtk_widget_compute_point (widget, app->shell_overlay, &src, &dst))
    return;

  GtkWidget *popover = gtk_popover_new ();
  gtk_widget_add_css_class (popover, "row-menu");
  gtk_popover_set_position (GTK_POPOVER (popover), GTK_POS_BOTTOM);
  gtk_popover_set_has_arrow (GTK_POPOVER (popover), FALSE);
  gtk_widget_set_halign (popover, GTK_ALIGN_START);
  gtk_widget_set_parent (popover, app->shell_overlay);
  g_object_set_data (G_OBJECT (app->shell_overlay), "image-menu", popover);
  GdkRectangle rect = { (int) dst.x, (int) dst.y, 1, 1 };
  gtk_popover_set_pointing_to (GTK_POPOVER (popover), &rect);

  ImageMenuTarget *target = g_new0 (ImageMenuTarget, 1);
  target->image_id = g_strdup (image_id);
  target->texture = texture != NULL ? g_object_ref (texture) : NULL;
  g_object_set_data_full (G_OBJECT (popover), "image-menu-target", target,
                          image_menu_target_free);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_box_append (GTK_BOX (box),
                  image_menu_item (popover, "edit-copy-symbolic", _ ("Copy"),
                                   G_CALLBACK (on_image_menu_copy), target));
  gtk_box_append (GTK_BOX (box),
                  image_menu_item (popover, "document-save-symbolic",
                                   _ ("Save"), G_CALLBACK (on_image_menu_save),
                                   target));
  gtk_popover_set_child (GTK_POPOVER (popover), box);
  g_signal_connect (popover, "closed", G_CALLBACK (close_image_menu), NULL);
  gtk_popover_popup (GTK_POPOVER (popover));
}

void
app_show_image_menu (GtkWidget  *widget,
                     gdouble     x,
                     gdouble     y,
                     GdkTexture *texture)
{
  show_image_menu (widget, x, y, NULL, texture);
}

static void
on_image_viewer_close (GtkButton *button G_GNUC_UNUSED,
                       gpointer   data G_GNUC_UNUSED)
{
  close_image_viewer ();
}

static void
on_open_source_url (GtkButton *button,
                    gpointer   data G_GNUC_UNUSED)
{
  const gchar *url = g_object_get_data (G_OBJECT (button), "source-url");
  if (url == NULL)
    return;
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (button));
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);
  gtk_uri_launcher_launch (launcher,
                           GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                           NULL, NULL, NULL);
}

static gboolean
on_image_viewer_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                     guint                  keyval,
                     guint                  keycode G_GNUC_UNUSED,
                     GdkModifierType        mods G_GNUC_UNUSED,
                     gpointer               data)
{
  ImageViewerState *state = data;
  if (keyval == GDK_KEY_Left)
    {
      if (state->index > 0)
        image_viewer_show_index (state, state->index - 1);
      return TRUE;
    }
  if (keyval == GDK_KEY_Right)
    {
      if (state->index + 1 < state->items->len)
        image_viewer_show_index (state, state->index + 1);
      return TRUE;
    }
  if (keyval == GDK_KEY_Escape)
    {
      close_image_viewer ();
      return TRUE;
    }
  return FALSE;
}

static GtkWidget *
viewer_icon_button (const gchar *icon_name,
                    const gchar *tooltip)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon_name);
  gtk_widget_add_css_class (button, "image-viewer-btn");
  gtk_widget_set_tooltip_text (button, tooltip);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, tooltip, -1);
  return button;
}

static void
open_image_viewer (GPtrArray *items,
                   guint      index)
{
  if (items == NULL || items->len == 0 || app == NULL ||
      app->shell_overlay == NULL)
    {
      g_clear_pointer (&items, g_ptr_array_unref);
      return;
    }
  if (index >= items->len)
    index = 0;

  close_image_viewer ();

  GtkWidget *scrim = gtk_overlay_new ();
  gtk_widget_add_css_class (scrim, "image-viewer-scrim");
  gtk_widget_set_focusable (scrim, TRUE);
  gtk_widget_set_hexpand (scrim, TRUE);
  gtk_widget_set_vexpand (scrim, TRUE);

  GtkWidget *picture = gtk_picture_new ();
  gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
  gtk_picture_set_content_fit (GTK_PICTURE (picture), GTK_CONTENT_FIT_CONTAIN);
  gtk_widget_set_hexpand (picture, TRUE);
  gtk_widget_set_vexpand (picture, TRUE);
  gtk_widget_set_margin_top (picture, 48);
  gtk_widget_set_margin_bottom (picture, items->len > 1 ? 56 : 48);
  gint side_margin = items->len > 1 ? 72 : 36;
  gtk_widget_set_margin_start (picture, side_margin);
  gtk_widget_set_margin_end (picture, side_margin);
  gtk_overlay_set_child (GTK_OVERLAY (scrim), picture);

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (bar, "image-viewer-bar");
  gtk_widget_set_halign (bar, GTK_ALIGN_END);
  gtk_widget_set_valign (bar, GTK_ALIGN_START);
  GtkWidget *open_link = gtk_button_new_with_label (_ ("Open source"));
  gtk_widget_add_css_class (open_link, "image-viewer-link");
  g_signal_connect (open_link, "clicked", G_CALLBACK (on_open_source_url),
                    NULL);
  GtkWidget *copy = viewer_icon_button ("edit-copy-symbolic",
                                        _ ("Copy image"));
  GtkWidget *save = viewer_icon_button ("document-save-symbolic",
                                        _ ("Save image"));
  GtkWidget *close = viewer_icon_button ("window-close-symbolic",
                                         _ ("Close preview"));
  g_signal_connect (close, "clicked", G_CALLBACK (on_image_viewer_close), NULL);
  gtk_box_append (GTK_BOX (bar), open_link);
  gtk_box_append (GTK_BOX (bar), copy);
  gtk_box_append (GTK_BOX (bar), save);
  gtk_box_append (GTK_BOX (bar), close);
  gtk_overlay_add_overlay (GTK_OVERLAY (scrim), bar);

  GtkWidget *counter = gtk_label_new (NULL);
  gtk_widget_add_css_class (counter, "image-viewer-counter");
  gtk_widget_set_halign (counter, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (counter, GTK_ALIGN_END);
  gtk_overlay_add_overlay (GTK_OVERLAY (scrim), counter);

  GtkWidget *prev = viewer_icon_button ("go-previous-symbolic",
                                        _ ("Previous image"));
  gtk_widget_add_css_class (prev, "image-viewer-nav");
  gtk_widget_set_halign (prev, GTK_ALIGN_START);
  gtk_widget_set_valign (prev, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (prev, 16);
  g_object_set_data (G_OBJECT (prev), "step-forward", GINT_TO_POINTER (FALSE));
  gtk_overlay_add_overlay (GTK_OVERLAY (scrim), prev);

  GtkWidget *next = viewer_icon_button ("go-next-symbolic", _ ("Next image"));
  gtk_widget_add_css_class (next, "image-viewer-nav");
  gtk_widget_set_halign (next, GTK_ALIGN_END);
  gtk_widget_set_valign (next, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_end (next, 16);
  g_object_set_data (G_OBJECT (next), "step-forward", GINT_TO_POINTER (TRUE));
  gtk_overlay_add_overlay (GTK_OVERLAY (scrim), next);

  ImageViewerState *state = g_new0 (ImageViewerState, 1);
  state->scrim = scrim;
  state->picture = picture;
  state->counter = counter;
  state->prev = prev;
  state->next = next;
  state->open_link = open_link;
  state->copy = copy;
  state->save = save;
  state->items = items;
  state->split_was_sensitive =
      app->split != NULL ? gtk_widget_get_sensitive (app->split) : TRUE;
  GtkWidget *focused =
      app->window != NULL ? gtk_window_get_focus (GTK_WINDOW (app->window))
                          : NULL;
  g_weak_ref_init (&state->previous_focus, focused);
  g_object_set_data_full (G_OBJECT (scrim), "viewer-state", state,
                          image_viewer_state_free);
  g_object_set_data (G_OBJECT (picture), "viewer-state", state);
  g_signal_connect (scrim, "destroy", G_CALLBACK (on_image_viewer_destroy),
                    NULL);
  g_signal_connect (copy, "clicked", G_CALLBACK (on_image_viewer_copy), state);
  g_signal_connect (save, "clicked", G_CALLBACK (on_image_viewer_save), state);
  g_signal_connect (prev, "clicked", G_CALLBACK (on_image_viewer_step), state);
  g_signal_connect (next, "clicked", G_CALLBACK (on_image_viewer_step), state);

  GtkGesture *backdrop_click = gtk_gesture_click_new ();
  g_signal_connect (backdrop_click, "released",
                    G_CALLBACK (on_image_viewer_scrim_clicked), state);
  gtk_widget_add_controller (scrim, GTK_EVENT_CONTROLLER (backdrop_click));

  GtkEventController *keys = gtk_event_controller_key_new ();
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_image_viewer_key),
                    state);
  gtk_widget_add_controller (scrim, keys);

  app->viewer = scrim;
  if (app->split != NULL)
    gtk_widget_set_sensitive (app->split, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (app->shell_overlay), scrim);
  image_viewer_show_index (state, index);
  gtk_widget_grab_focus (scrim);
}

void
app_open_image_url (const gchar *url,
                    GdkTexture  *preview)
{
  if (url == NULL || !md_image_url_allowed (url))
    return;
  GPtrArray *items = g_ptr_array_new_with_free_func (image_viewer_item_free);
  ImageViewerItem *item = g_new0 (ImageViewerItem, 1);
  item->image_url = g_strdup (url);
  item->preview = preview != NULL ? g_object_ref (preview) : NULL;
  g_ptr_array_add (items, item);
  open_image_viewer (items, 0);
}

static void
on_draft_image_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                        gint             n_press G_GNUC_UNUSED,
                        gdouble          x G_GNUC_UNUSED,
                        gdouble          y G_GNUC_UNUSED,
                        gpointer         data)
{
  GPtrArray *images = *current_images ();
  if (images == NULL || images->len == 0)
    return;
  guint clicked = GPOINTER_TO_UINT (data);
  GPtrArray *items = g_ptr_array_new_with_free_func (image_viewer_item_free);
  GtkWidget *tile = gtk_widget_get_first_child (app->image_preview);
  for (guint i = 0; i < images->len; i++)
    {
      ImageViewerItem *item = g_new0 (ImageViewerItem, 1);
      item->image_id = g_strdup (g_ptr_array_index (images, i));
      GtkWidget *child =
          tile != NULL ? gtk_overlay_get_child (GTK_OVERLAY (tile)) : NULL;
      GdkTexture *preview = widget_current_texture (child);
      item->preview = preview != NULL ? g_object_ref (preview) : NULL;
      g_ptr_array_add (items, item);
      if (tile != NULL)
        tile = gtk_widget_get_next_sibling (tile);
    }
  open_image_viewer (items, clicked);
}

static void
on_draft_image_menu (GtkGestureClick *gesture G_GNUC_UNUSED,
                     gint             n_press G_GNUC_UNUSED,
                     gdouble          x,
                     gdouble          y,
                     gpointer         data)
{
  GtkWidget *preview = GTK_WIDGET (data);
  const gchar *id = g_object_get_data (G_OBJECT (preview), "image-id");
  GdkTexture *texture = widget_current_texture (preview);
  show_image_menu (preview, x, y, id, texture);
}

void
refresh_images (void)
{
  if (app->image_bar == NULL)
    return;
  clear_box_children (GTK_BOX (app->image_preview));
  GPtrArray *images = *current_images ();
  gtk_widget_set_visible (app->image_bar, images != NULL);
  if (images != NULL)
    {
      for (guint i = 0; i < images->len; i++)
        {
          const gchar *id = g_ptr_array_index (images, i);
          GtkWidget *tile = gtk_overlay_new ();
          gtk_widget_set_overflow (tile, GTK_OVERFLOW_HIDDEN);
          gtk_widget_add_css_class (tile, "attachment-tile");
          GtkWidget *preview = image_widget (id, TRUE);
          g_object_set_data_full (G_OBJECT (preview), "image-id", g_strdup (id),
                                  g_free);
          gtk_widget_set_cursor_from_name (preview, "pointer");
          GtkGesture *click = gtk_gesture_click_new ();
          g_signal_connect (click, "released",
                            G_CALLBACK (on_draft_image_clicked),
                            GUINT_TO_POINTER (i));
          gtk_widget_add_controller (preview, GTK_EVENT_CONTROLLER (click));
          GtkGesture *menu = gtk_gesture_click_new ();
          gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (menu),
                                         GDK_BUTTON_SECONDARY);
          g_signal_connect (menu, "pressed", G_CALLBACK (on_draft_image_menu),
                            preview);
          gtk_widget_add_controller (preview, GTK_EVENT_CONTROLLER (menu));
          gtk_overlay_set_child (GTK_OVERLAY (tile), preview);
          GtkWidget *remove = gtk_button_new_from_icon_name (
              "window-close-symbolic");
          g_autofree gchar *label = g_strdup_printf (_ ("Remove image %u"),
                                                     i + 1);
          gtk_widget_set_tooltip_text (remove, label);
          gtk_accessible_update_property (GTK_ACCESSIBLE (remove),
                                          GTK_ACCESSIBLE_PROPERTY_LABEL,
                                          label, -1);
          gtk_widget_set_halign (remove, GTK_ALIGN_END);
          gtk_widget_set_valign (remove, GTK_ALIGN_START);
          gtk_widget_add_css_class (remove, "attachment-remove");
          gtk_overlay_add_overlay (GTK_OVERLAY (tile), remove);
          g_signal_connect (remove, "clicked", G_CALLBACK (on_remove_image),
                            GUINT_TO_POINTER (i));
          gtk_box_append (GTK_BOX (app->image_preview), tile);
        }
    }
  update_send_state ();
  refresh_context ();
}

static gboolean
disclosure_is_open (GtkWidget *content)
{
  return GTK_IS_REVEALER (content)
             ? gtk_revealer_get_reveal_child (GTK_REVEALER (content))
             : gtk_widget_get_visible (content);
}

static void
thought_state_free (gpointer data)
{
  ThoughtState *state = data;
  g_clear_pointer (&state->msg, message_unref);
  g_free (state);
}

ThoughtState *
thought_state (GtkWidget *revealer)
{
  if (revealer == NULL)
    return NULL;
  return g_object_get_data (G_OBJECT (revealer), "thought-state");
}

#define IMAGE_RESULT_THUMB_WIDTH  120
#define IMAGE_RESULT_THUMB_HEIGHT 96
#define USER_IMAGE_MAX_WIDTH        128
#define USER_IMAGE_MAX_HEIGHT       96
#define USER_IMAGE_PLACEHOLDER_SIZE 96

typedef struct
{
  gchar    *url;
  gchar    *title;
  gchar    *site_name;
  gchar    *image_url;
  gboolean  unpreviewable_image;
} ImageSearchResult;

typedef struct
{
  GtkWidget *grid;
  GPtrArray *items; /* Owned ImageSearchResult entries until expanded. */
} ImageResultsState;

static void
image_search_result_free (gpointer data)
{
  ImageSearchResult *item = data;
  g_free (item->url);
  g_free (item->title);
  g_free (item->site_name);
  g_free (item->image_url);
  g_free (item);
}

static void
image_results_state_free (gpointer data)
{
  ImageResultsState *state = data;
  g_clear_pointer (&state->items, g_ptr_array_unref);
  g_free (state);
}

static guint
image_result_hash (gconstpointer data)
{
  const ImageSearchResult *item = data;
  return (item->url != NULL ? g_str_hash (item->url) : 0) ^
         ((item->image_url != NULL ? g_str_hash (item->image_url) : 0) * 33u);
}

static gboolean
image_result_equal (gconstpointer a,
                    gconstpointer b)
{
  const ImageSearchResult *x = a;
  const ImageSearchResult *y = b;
  return g_strcmp0 (x->url, y->url) == 0 &&
         g_strcmp0 (x->image_url, y->image_url) == 0;
}

static gchar *
citation_host (const gchar *url)
{
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  const gchar *host = uri != NULL ? g_uri_get_host (uri) : NULL;
  if (host == NULL || *host == '\0')
    return NULL;
  if (g_ascii_strncasecmp (host, "www.", 4) == 0 && host[4] != '\0')
    host += 4;
  return g_strdup (host);
}

static void
resolve_source_labels (const gchar  *url,
                       const gchar  *title,
                       const gchar  *site_name,
                       const gchar **display_out,
                       const gchar **source_out,
                       gchar       **host_out)
{
  gboolean has_title = title != NULL && *title != '\0';
  gboolean has_site = site_name != NULL && *site_name != '\0';
  gchar *host = (has_title && !has_site) || (!has_title && has_site)
                    ? citation_host (url)
                    : NULL;
  *display_out = has_title ? title : (has_site ? site_name : url);
  *source_out = (has_title && has_site) ? site_name : host;
  *host_out = host;
}

static gchar *
source_markup (const gchar *url,
               const gchar *title,
               const gchar *site_name)
{
  const gchar *display = NULL;
  const gchar *source = NULL;
  g_autofree gchar *host = NULL;
  resolve_source_labels (url, title, site_name, &display, &source, &host);
  return source != NULL
             ? g_markup_printf_escaped (
                   "<a href=\"%s\">%s</a> "
                   "<span alpha=\"55%%\" size=\"smaller\">%s</span>",
                   url, display, source)
             : g_markup_printf_escaped ("<a href=\"%s\">%s</a>", url, display);
}

/* Fixed-size container so remote image natural sizes never reflow the grid. */
#define IMAGE_TYPE_THUMB (image_thumb_get_type ())
G_DECLARE_FINAL_TYPE (ImageThumb, image_thumb, IMAGE, THUMB, GtkWidget)

struct _ImageThumb
{
  GtkWidget parent_instance;
};

typedef struct
{
  GtkWidget *child;
  gchar     *url;
  int        width;
  int        height;
} ImageThumbPrivate;

G_DEFINE_TYPE_WITH_PRIVATE (ImageThumb, image_thumb, GTK_TYPE_WIDGET)

static GtkSizeRequestMode
image_thumb_get_request_mode (GtkWidget *widget G_GNUC_UNUSED)
{
  return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static void
image_thumb_measure (GtkWidget      *widget,
                     GtkOrientation  orientation,
                     int             for_size G_GNUC_UNUSED,
                     int            *minimum,
                     int            *natural,
                     int            *minimum_baseline,
                     int            *natural_baseline)
{
  ImageThumbPrivate *priv =
      image_thumb_get_instance_private (IMAGE_THUMB (widget));
  int size = orientation == GTK_ORIENTATION_HORIZONTAL
                 ? priv->width
                 : priv->height;
  *minimum = size;
  *natural = size;
  if (minimum_baseline != NULL)
    *minimum_baseline = -1;
  if (natural_baseline != NULL)
    *natural_baseline = -1;
}

static void
image_thumb_size_allocate (GtkWidget *widget,
                           int        width,
                           int        height,
                           int        baseline)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (
      IMAGE_THUMB (widget));
  if (priv->child != NULL && gtk_widget_should_layout (priv->child))
    gtk_widget_allocate (priv->child, width, height, baseline, NULL);
}

static void
image_thumb_dispose (GObject *object)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (
      IMAGE_THUMB (object));
  g_clear_pointer (&priv->child, gtk_widget_unparent);
  G_OBJECT_CLASS (image_thumb_parent_class)->dispose (object);
}

static void
image_thumb_finalize (GObject *object)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (
      IMAGE_THUMB (object));
  g_free (priv->url);
  G_OBJECT_CLASS (image_thumb_parent_class)->finalize (object);
}

static void
image_thumb_class_init (ImageThumbClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  object_class->dispose = image_thumb_dispose;
  object_class->finalize = image_thumb_finalize;
  widget_class->get_request_mode = image_thumb_get_request_mode;
  widget_class->measure = image_thumb_measure;
  widget_class->size_allocate = image_thumb_size_allocate;
}

static void
image_thumb_init (ImageThumb *self)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (self);
  priv->width = IMAGE_RESULT_THUMB_WIDTH;
  priv->height = IMAGE_RESULT_THUMB_HEIGHT;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

static void
image_thumb_set_size (ImageThumb *self,
                      int         width,
                      int         height)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (self);
  if (priv->width == width && priv->height == height)
    return;
  priv->width = width;
  priv->height = height;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
image_thumb_set_child (ImageThumb *self,
                       GtkWidget  *child)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (self);
  if (priv->child == child)
    return;
  g_clear_pointer (&priv->child, gtk_widget_unparent);
  priv->child = child;
  if (child != NULL)
    gtk_widget_set_parent (child, GTK_WIDGET (self));
}

static GtkWidget *
image_thumb_button_content (const gchar *icon_name,
                            const gchar *label)
{
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  gtk_widget_set_halign (inner, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (inner, GTK_ALIGN_CENTER);
  GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 14);
  GtkWidget *caption = gtk_label_new (label);
  gtk_box_append (GTK_BOX (inner), icon);
  gtk_box_append (GTK_BOX (inner), caption);
  return inner;
}

static void image_result_apply_texture (GtkWidget  *widget,
                                        GdkTexture *texture);

static void
on_load_image_result (GtkButton  *button,
                      ImageThumb *thumb)
{
  ImageThumbPrivate *priv = image_thumb_get_instance_private (thumb);
  gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
  md_load_image_into (GTK_WIDGET (thumb), priv->url,
                      image_result_apply_texture);
}

static GtkWidget *
image_thumb_make_button (ImageThumb  *thumb,
                         const gchar *icon_name,
                         const gchar *label,
                         const gchar *tooltip)
{
  GtkWidget *button = gtk_button_new ();
  gtk_button_set_child (GTK_BUTTON (button),
                        image_thumb_button_content (icon_name, label));
  gtk_widget_set_tooltip_text (button, tooltip);
  g_signal_connect_object (button, "clicked", G_CALLBACK (on_load_image_result),
                           thumb, 0);
  return button;
}

static void
on_search_image_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                         gint             n_press G_GNUC_UNUSED,
                         gdouble          x G_GNUC_UNUSED,
                         gdouble          y G_GNUC_UNUSED,
                         gpointer         data)
{
  GtkWidget *clicked = GTK_WIDGET (data);
  GtkWidget *card = gtk_widget_get_parent (clicked);
  GtkWidget *flow_child = card != NULL ? gtk_widget_get_parent (card) : NULL;
  GtkWidget *grid =
      flow_child != NULL ? gtk_widget_get_parent (flow_child) : NULL;
  if (grid == NULL || !GTK_IS_FLOW_BOX (grid))
    return;

  GPtrArray *items = g_ptr_array_new_with_free_func (image_viewer_item_free);
  guint start_index = 0;
  for (gint i = 0;; i++)
    {
      GtkFlowBoxChild *fc =
          gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), i);
      if (fc == NULL)
        break;
      GtkWidget *thumb = gtk_widget_get_first_child (
          gtk_flow_box_child_get_child (fc));
      if (thumb == NULL || !IMAGE_IS_THUMB (thumb))
        continue;
      ImageThumbPrivate *priv =
          image_thumb_get_instance_private (IMAGE_THUMB (thumb));
      GdkTexture *preview = widget_current_texture (thumb);
      if (priv->url == NULL || preview == NULL)
        continue;
      if (thumb == clicked)
        start_index = items->len;
      ImageViewerItem *item = g_new0 (ImageViewerItem, 1);
      item->image_url = g_strdup (priv->url);
      item->source_url = g_strdup (
          g_object_get_data (G_OBJECT (thumb), "source-url"));
      item->preview = g_object_ref (preview);
      g_ptr_array_add (items, item);
    }
  open_image_viewer (items, start_index);
}

static void
on_thumb_image_menu (GtkGestureClick *gesture,
                     gint             n_press G_GNUC_UNUSED,
                     gdouble          x,
                     gdouble          y,
                     gpointer         data)
{
  GtkWidget *thumb = GTK_WIDGET (data);
  GtkWidget *source = gtk_event_controller_get_widget (
      GTK_EVENT_CONTROLLER (gesture));
  const gchar *id = g_object_get_data (G_OBJECT (thumb), "image-id");
  GdkTexture *texture = widget_current_texture (thumb);
  show_image_menu (source, x, y, id, texture);
}

static void
image_result_apply_texture (GtkWidget  *widget,
                            GdkTexture *texture)
{
  ImageThumb *thumb = IMAGE_THUMB (widget);
  ImageThumbPrivate *priv = image_thumb_get_instance_private (thumb);
  if (texture != NULL)
    {
      GtkWidget *picture =
          gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
      gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
      gtk_picture_set_content_fit (GTK_PICTURE (picture),
                                   GTK_CONTENT_FIT_SCALE_DOWN);
      gtk_widget_set_cursor_from_name (picture, "pointer");
      GtkGesture *click = gtk_gesture_click_new ();
      g_signal_connect (click, "released",
                        G_CALLBACK (on_search_image_clicked), thumb);
      gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (click));
      GtkGesture *menu = gtk_gesture_click_new ();
      gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (menu),
                                     GDK_BUTTON_SECONDARY);
      g_signal_connect (menu, "pressed", G_CALLBACK (on_thumb_image_menu),
                        thumb);
      gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (menu));
      image_thumb_set_child (thumb, picture);
      return;
    }

  if (GTK_IS_BUTTON (priv->child))
    {
      gtk_button_set_child (
          GTK_BUTTON (priv->child),
          image_thumb_button_content ("image-missing-symbolic", _ ("Retry")));
      gtk_widget_set_tooltip_text (priv->child, _ ("Image unavailable"));
      gtk_widget_set_sensitive (priv->child, TRUE);
      app_toast (_ ("Image unavailable"));
      return;
    }

  GtkWidget *button = image_thumb_make_button (thumb, "image-missing-symbolic",
                                               _ ("Retry"),
                                               _ ("Image unavailable"));
  image_thumb_set_child (thumb, button);
}

static GtkWidget *
image_result_placeholder (const gchar *icon_name)
{
  GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 24);
  gtk_widget_add_css_class (icon, "dimmed");
  gtk_widget_set_hexpand (icon, TRUE);
  gtk_widget_set_vexpand (icon, TRUE);
  return icon;
}

static GtkWidget *
image_result_card (const ImageSearchResult *item,
                   gboolean                 show_thumb)
{
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (card, "image-result-card");
  gtk_widget_set_hexpand (card, TRUE);
  gtk_widget_set_valign (card, GTK_ALIGN_FILL);

  if (show_thumb)
    {
      ImageThumb *thumb = g_object_new (IMAGE_TYPE_THUMB, NULL);
      gtk_widget_add_css_class (GTK_WIDGET (thumb), "image-result-thumb");
      gtk_widget_set_hexpand (GTK_WIDGET (thumb), TRUE);
      ImageThumbPrivate *priv = image_thumb_get_instance_private (thumb);
      if (item->url != NULL)
        {
          g_object_set_data_full (G_OBJECT (thumb), "source-url",
                                  g_strdup (item->url), g_free);
        }
      if (item->image_url != NULL)
        {
          priv->url = g_strdup (item->image_url);
          gtk_widget_set_tooltip_text (GTK_WIDGET (thumb), item->image_url);
          if (md_get_auto_load_images ())
            {
              GtkWidget *placeholder =
                  image_result_placeholder ("image-x-generic-symbolic");
              image_thumb_set_child (thumb, placeholder);
              md_load_image_into (GTK_WIDGET (thumb), item->image_url,
                                  image_result_apply_texture);
            }
          else
            {
              GtkWidget *button = image_thumb_make_button (
                  thumb, "image-x-generic-symbolic", _ ("Load image"),
                  item->image_url);
              image_thumb_set_child (thumb, button);
            }
        }
      else
        {
          GtkWidget *placeholder =
              image_result_placeholder ("image-x-generic-symbolic");
          image_thumb_set_child (thumb, placeholder);
          if (item->unpreviewable_image)
            {
              gtk_widget_set_tooltip_text (GTK_WIDGET (thumb),
                                           _ ("Image preview unavailable"));
            }
        }
      gtk_box_append (GTK_BOX (card), GTK_WIDGET (thumb));
    }

  if (item->url != NULL)
    {
      const gchar *display = NULL;
      const gchar *source = NULL;
      g_autofree gchar *host = NULL;
      resolve_source_labels (item->url, item->title, item->site_name, &display,
                             &source, &host);

      GtkWidget *footer = gtk_button_new ();
      gtk_widget_add_css_class (footer, "image-result-link");
      gtk_widget_set_halign (footer, GTK_ALIGN_FILL);
      gtk_widget_set_tooltip_text (footer, item->url);
      g_object_set_data_full (G_OBJECT (footer), "source-url",
                              g_strdup (item->url), g_free);
      g_signal_connect (footer, "clicked", G_CALLBACK (on_open_source_url),
                        NULL);

      GtkWidget *meta = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
      gtk_widget_set_hexpand (meta, TRUE);
      GtkWidget *title = gtk_label_new (display);
      gtk_label_set_wrap (GTK_LABEL (title), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (title), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_lines (GTK_LABEL (title), 2);
      gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
      gtk_label_set_max_width_chars (GTK_LABEL (title), 12);
      gtk_label_set_xalign (GTK_LABEL (title), 0);
      gtk_box_append (GTK_BOX (meta), title);
      if (source != NULL)
        {
          GtkWidget *sub = gtk_label_new (source);
          gtk_label_set_ellipsize (GTK_LABEL (sub), PANGO_ELLIPSIZE_END);
          gtk_label_set_max_width_chars (GTK_LABEL (sub), 12);
          gtk_label_set_xalign (GTK_LABEL (sub), 0);
          gtk_widget_add_css_class (sub, "caption");
          gtk_widget_add_css_class (sub, "dimmed");
          gtk_box_append (GTK_BOX (meta), sub);
        }
      gtk_button_set_child (GTK_BUTTON (footer), meta);
      gtk_box_append (GTK_BOX (card), footer);
    }

  return card;
}

static void
populate_image_results (GtkWidget *grid,
                        GPtrArray *items)
{
  gboolean show_thumbs = FALSE;
  for (guint i = 0; i < items->len; i++)
    {
      const ImageSearchResult *item = g_ptr_array_index (items, i);
      if (item->image_url != NULL)
        {
          show_thumbs = TRUE;
          break;
        }
    }
  for (guint i = 0; i < items->len; i++)
    {
      const ImageSearchResult *item = g_ptr_array_index (items, i);
      GtkWidget *card = image_result_card (item, show_thumbs);
      gtk_flow_box_append (GTK_FLOW_BOX (grid), card);
      gtk_widget_set_focusable (gtk_widget_get_parent (card), FALSE);
    }
}

static void
on_disclosure_toggle (GtkButton *button,
                      gpointer   content)
{
  GtkWidget *target = GTK_WIDGET (content);
  gboolean open = !disclosure_is_open (target);
  if (open)
    {
      ThoughtState *state = thought_state (target);
      if (state != NULL && state->msg != NULL && state->view != NULL)
        {
          if (state->msg->reasoning != NULL)
            {
              gtk_text_buffer_set_text (
                  gtk_text_view_get_buffer (GTK_TEXT_VIEW (state->view)),
                  state->msg->reasoning, -1);
            }
          g_clear_pointer (&state->msg, message_unref);
        }
      ImageResultsState *images =
          g_object_get_data (G_OBJECT (target), "image-results-state");
      if (images != NULL && images->items != NULL)
        {
          populate_image_results (images->grid, images->items);
          g_clear_pointer (&images->items, g_ptr_array_unref);
        }
    }
  if (GTK_IS_REVEALER (target))
    gtk_revealer_set_reveal_child (GTK_REVEALER (target), open);
  else
    gtk_widget_set_visible (target, open);
  GtkWidget *chevron = g_object_get_data (G_OBJECT (button), "chevron");
  if (chevron != NULL)
    {
      gtk_image_set_from_icon_name (
          GTK_IMAGE (chevron), open ? "pan-down-symbolic" : "pan-end-symbolic");
    }
  gtk_accessible_update_state (GTK_ACCESSIBLE (button),
                               GTK_ACCESSIBLE_STATE_EXPANDED, open, -1);
  gtk_widget_queue_resize (target);
}

static void
bind_disclosure (GtkWidget *toggle,
                 GtkWidget *chevron,
                 GtkWidget *content)
{
  g_object_set_data (G_OBJECT (toggle), "chevron", chevron);
  g_signal_connect_object (toggle, "clicked", G_CALLBACK (on_disclosure_toggle),
                           content, 0);
  gtk_accessible_update_state (GTK_ACCESSIBLE (toggle),
                               GTK_ACCESSIBLE_STATE_EXPANDED,
                               disclosure_is_open (content), -1);
}

void
set_disclosure_expanded (GtkWidget *root,
                         gboolean   expanded)
{
  GtkWidget *toggle = gtk_widget_get_first_child (root);
  GtkWidget *content = gtk_widget_get_last_child (root);

  if (disclosure_is_open (content) != expanded)
    on_disclosure_toggle (GTK_BUTTON (toggle), content);
}

gchar *
thought_title (gdouble seconds)
{
  if (seconds <= 0)
    return g_strdup (_ ("Thought"));
  return seconds >= 10 ? g_strdup_printf (_ ("Thought (%.0f s)"), seconds)
                       : g_strdup_printf (_ ("Thought (%.1f s)"), seconds);
}

/* Return a floating reference; view_out and title_out receive borrowed
   children that must not be released separately. */
GtkWidget *
thought_widget (const gchar *reasoning,
                gdouble      seconds,
                GtkWidget  **view_out,
                GtkWidget  **title_out)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/thought.ui");
  GtkWidget *root = GTK_WIDGET (gtk_builder_get_object (builder, "thought"));
  GtkWidget *toggle = GTK_WIDGET (gtk_builder_get_object (builder, "toggle"));
  GtkWidget *revealer =
      GTK_WIDGET (gtk_builder_get_object (builder, "revealer"));
  GtkWidget *view = GTK_WIDGET (gtk_builder_get_object (builder, "text"));
  GtkWidget *title_label =
      GTK_WIDGET (gtk_builder_get_object (builder, "title"));
  GtkWidget *chevron = GTK_WIDGET (gtk_builder_get_object (builder, "chevron"));

  g_autofree gchar *title = thought_title (seconds);
  gtk_label_set_text (GTK_LABEL (title_label), title);

  /* GtkTextView avoids gaps in selection at fractional line heights. */
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_buffer_set_enable_undo (buffer, FALSE);
  gtk_text_buffer_set_text (buffer, reasoning, -1);
  md_watch_text_height (GTK_TEXT_VIEW (view));
  md_attach_paragraph_selection (GTK_TEXT_VIEW (view));
  bind_disclosure (toggle, chevron, revealer);

  if (view_out != NULL)
    *view_out = view;
  if (title_out != NULL)
    *title_out = title_label;

  return floating_builder_widget (g_steal_pointer (&builder), root);
}

/* Defer filling the reasoning buffer until the disclosure is opened. */
static GtkWidget *
thought_widget_for_message (Message *msg,
                            gdouble  seconds)
{
  GtkWidget *view = NULL;
  GtkWidget *root = thought_widget ("", seconds, &view, NULL);
  GtkWidget *revealer = gtk_widget_get_last_child (root);
  ThoughtState *state = g_new0 (ThoughtState, 1);
  state->view = view;
  state->msg = message_ref (msg);
  g_object_set_data_full (G_OBJECT (revealer), "thought-state", state,
                          thought_state_free);
  return root;
}

static gboolean
citation_url_allowed (const gchar *url)
{
  if (url == NULL)
    return FALSE;
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  if (uri == NULL)
    return FALSE;
  const gchar *scheme = g_uri_get_scheme (uri);
  const gchar *host = g_uri_get_host (uri);
  return (g_strcmp0 (scheme, "https") == 0 ||
          g_strcmp0 (scheme, "http") == 0) &&
         host != NULL && *host != '\0' && g_uri_get_userinfo (uri) == NULL;
}

static GtkWidget *
create_disclosure (GtkBox      *body,
                   const gchar *heading,
                   GtkWidget   *content,
                   GtkWidget  **revealer_out)
{
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root, "citations-box");

  GtkWidget *toggle = gtk_button_new ();
  gtk_widget_set_halign (toggle, GTK_ALIGN_START);
  gtk_widget_add_css_class (toggle, "disclosure-toggle");
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *title = gtk_label_new (heading);
  gtk_widget_add_css_class (title, "caption");
  gtk_widget_add_css_class (title, "dimmed");
  GtkWidget *chevron = gtk_image_new_from_icon_name ("pan-end-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (chevron), 13);
  gtk_widget_add_css_class (chevron, "dimmed");
  gtk_box_append (GTK_BOX (header), title);
  gtk_box_append (GTK_BOX (header), chevron);
  gtk_button_set_child (GTK_BUTTON (toggle), header);
  gtk_box_append (GTK_BOX (root), toggle);

  GtkWidget *revealer = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (revealer),
                                    GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_revealer_set_transition_duration (GTK_REVEALER (revealer), 180);
  gtk_revealer_set_reveal_child (GTK_REVEALER (revealer), FALSE);
  gtk_revealer_set_child (GTK_REVEALER (revealer), content);
  gtk_box_append (GTK_BOX (root), revealer);

  bind_disclosure (toggle, chevron, revealer);
  gtk_box_append (body, root);
  if (revealer_out != NULL)
    *revealer_out = revealer;
  return root;
}

static void
render_citations (GtkBox        *body,
                  const Message *msg)
{
  if (msg->annotations == NULL)
    return;
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, msg->annotations, -1, NULL))
    return;
  JsonNode *root_node = json_parser_get_root (parser);
  if (root_node == NULL || !JSON_NODE_HOLDS_ARRAY (root_node))
    return;
  JsonArray *annotations = json_node_get_array (root_node);

  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < json_array_get_length (annotations); i++)
    {
      JsonNode *node = json_array_get_element (annotations, i);
      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      JsonObject *entry = json_node_get_object (node);
      if (g_strcmp0 (member_string (entry, "type"), "url_citation") != 0)
        continue;
      JsonObject *citation = member_object (entry, "url_citation");
      const gchar *url = member_string (citation, "url");
      if (!citation_url_allowed (url) ||
          !g_hash_table_add (seen, (gpointer) url))
        {
          continue;
        }
      const gchar *title = member_string (citation, "title");
      g_ptr_array_add (items, source_markup (url, title, NULL));
    }

  if (items->len == 0)
    return;

  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_set_margin_top (content, 4);
  gtk_widget_set_margin_bottom (content, 2);

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (bar, 3, -1);
  gtk_widget_add_css_class (bar, "quote-bar");
  gtk_box_append (GTK_BOX (content), bar);

  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_hexpand (list, TRUE);
  for (guint i = 0; i < items->len; i++)
    {
      GtkWidget *label = gtk_label_new (NULL);
      gtk_label_set_markup (GTK_LABEL (label), g_ptr_array_index (items, i));
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_widget_add_css_class (label, "msg-text");
      gtk_box_append (GTK_BOX (list), label);
    }
  gtk_box_append (GTK_BOX (content), list);

  g_autofree gchar *heading = g_strdup_printf (_ ("Sources (%u)"), items->len);
  create_disclosure (body, heading, content, NULL);
}

/* Defer card creation so auto-loaded previews stay idle until expanded. */
static void
render_image_search_results (GtkBox        *body,
                             const Message *msg)
{
  if (msg->server_tool_calls == NULL)
    return;
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, msg->server_tool_calls, -1, NULL))
    return;
  JsonNode *root_node = json_parser_get_root (parser);
  if (root_node == NULL || !JSON_NODE_HOLDS_ARRAY (root_node))
    return;
  JsonArray *steps = json_node_get_array (root_node);

  g_autoptr (GPtrArray) items =
      g_ptr_array_new_with_free_func (image_search_result_free);
  g_autoptr (GHashTable) seen =
      g_hash_table_new (image_result_hash, image_result_equal);
  for (guint i = 0; i < json_array_get_length (steps); i++)
    {
      JsonNode *step_node = json_array_get_element (steps, i);
      if (!JSON_NODE_HOLDS_OBJECT (step_node))
        continue;
      JsonArray *calls =
          member_array (json_node_get_object (step_node), "calls");
      if (calls == NULL)
        continue;
      for (guint j = 0; j < json_array_get_length (calls); j++)
        {
          JsonNode *call_node = json_array_get_element (calls, j);
          if (!JSON_NODE_HOLDS_OBJECT (call_node))
            continue;
          JsonObject *call = json_node_get_object (call_node);
          const gchar *kind = member_string (call, "kind");
          if (g_strcmp0 (kind, "image_search") != 0 &&
              g_strcmp0 (kind, "deep_image_search") != 0)
            {
              continue;
            }
          JsonArray *sources = member_array (call, "sources");
          if (sources == NULL)
            continue;
          for (guint k = 0; k < json_array_get_length (sources); k++)
            {
              JsonNode *source_node = json_array_get_element (sources, k);
              if (!JSON_NODE_HOLDS_OBJECT (source_node))
                continue;
              JsonObject *source = json_node_get_object (source_node);
              const gchar *url = member_string (source, "url");
              const gchar *image_url = member_string (source, "image_url");
              gboolean valid_url = citation_url_allowed (url);
              gboolean has_image = image_url != NULL && *image_url != '\0';
              gboolean valid_image =
                  has_image && md_image_url_allowed (image_url);
              if (!valid_url && !valid_image)
                continue;
              ImageSearchResult key = {
                .url = valid_url ? (gchar *) url : NULL,
                .image_url = valid_image ? (gchar *) image_url : NULL,
              };
              if (g_hash_table_contains (seen, &key))
                continue;
              ImageSearchResult *item = g_new0 (ImageSearchResult, 1);
              item->url = valid_url ? g_strdup (url) : NULL;
              item->title = g_strdup (member_string (source, "title"));
              item->site_name = g_strdup (member_string (source, "site_name"));
              item->image_url = valid_image ? g_strdup (image_url) : NULL;
              item->unpreviewable_image = has_image && !valid_image;
              g_hash_table_add (seen, item);
              g_ptr_array_add (items, item);
            }
        }
    }

  if (items->len == 0)
    return;

  GtkWidget *grid = gtk_flow_box_new ();
  gtk_widget_add_css_class (grid, "image-results-grid");
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (grid), GTK_SELECTION_NONE);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (grid), FALSE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (grid), TRUE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (grid), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (grid), 8);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (grid), 1);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (grid), 4);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_halign (grid, GTK_ALIGN_FILL);

  g_autofree gchar *heading =
      g_strdup_printf (_ ("Image results (%u)"), items->len);
  GtkWidget *revealer = NULL;
  create_disclosure (body, heading, grid, &revealer);
  ImageResultsState *state = g_new0 (ImageResultsState, 1);
  state->grid = grid;
  state->items = g_steal_pointer (&items);
  g_object_set_data_full (G_OBJECT (revealer), "image-results-state", state,
                          image_results_state_free);
}

static void
render_reply_notice (GtkBox        *body,
                     const Message *msg)
{
  if (!msg->truncated && !msg->interrupted)
    return;
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (row, "truncated-notice");
  GtkWidget *icon = gtk_image_new_from_icon_name ("dialog-warning-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 13);
  const gchar *notice = msg->interrupted
      ? _ ("The response was interrupted and may be incomplete")
      : _ ("Output limit reached. The response was truncated");
  GtkWidget *label = gtk_label_new (notice);
  gtk_widget_add_css_class (label, "caption");
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_box_append (GTK_BOX (row), icon);
  gtk_box_append (GTK_BOX (row), label);
  gtk_box_append (body, row);
}

/* Message actions. The bubble holds the index from render time and reads it on
   click; a re-render after a delete refreshes the index. */
guint
bubble_index (GtkWidget *bubble)
{
  BubbleState *state = bubble_state (bubble);
  return state != NULL ? state->index : 0;
}

gboolean
message_is_read_only (const Chat *chat,
                      guint       index)
{
  return index < chat->summary_position;
}

void
read_only_notice (void)
{
  app_toast (_ ("Messages before compression are read-only"));
}

/* Return the number of messages through the regenerable trailing user message,
   or zero when the trailing reply has no immediately preceding user prompt. */
guint
last_user_count (const Chat *chat)
{
  if (chat == NULL || chat->messages == NULL || chat->messages->len == 0)
    return 0;
  guint len = chat->messages->len;
  const Message *last = g_ptr_array_index (chat->messages, len - 1);
  if (last->role == MESSAGE_ROLE_USER)
    return len;
  if (len >= 2)
    {
      const Message *prev = g_ptr_array_index (chat->messages, len - 2);
      if (prev->role == MESSAGE_ROLE_USER)
        return len - 1;
    }
  return 0;
}

static void
update_bubble_permissions (BubbleState *state)
{
  gboolean editable = !message_is_read_only (app->chat, state->index);
  gtk_widget_set_visible (state->remove, editable);
  if (state->edit != NULL)
    gtk_widget_set_visible (state->edit, editable);
  if (state->regenerate != NULL)
    {
      /* Regeneration also requires the preceding prompt to be editable. */
      gtk_widget_set_visible (state->regenerate,
                              state->index > app->chat->summary_position);
    }
}

static void
refresh_message_permissions (void)
{
  for (GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
       bubble != NULL; bubble = gtk_widget_get_next_sibling (bubble))
    {
      BubbleState *state = bubble_state (bubble);
      if (state != NULL && state->message != NULL)
        update_bubble_permissions (state);
    }
}

void
reset_token_estimate (Chat *chat)
{
  g_clear_pointer (&chat->usage_model, g_free);
  chat->prompt_tokens = 0;
  chat->estimated_tokens = 0;
}

void
invalidate_context_cache (void)
{
  if (app == NULL)
    return;
  app->context_cache.valid = FALSE;
  app->context_cache.chat = NULL;
}

void
on_delete_message (GtkButton *button G_GNUC_UNUSED,
                   gpointer   data)
{
  guint index = bubble_index (data);
  if (request_busy () || index >= app->chat->messages->len)
    return;
  if (message_is_read_only (app->chat, index))
    {
      read_only_notice ();
      return;
    }
  invalidate_retry ();
  reset_token_estimate (app->chat);
  g_ptr_array_remove_index (app->chat->messages, index);
  if (index < app->chat->extension_start)
    app->chat->extension_start--;
  chat_dirty_messages (app->chat, index);
  if (app->chat->edit_from != G_MAXUINT)
    {
      if (index == app->chat->edit_from)
        clear_edit (app->chat);
      else if (index < app->chat->edit_from)
        app->chat->edit_from--;
    }
  render_chat ();
  save_session ();
}

void
on_edit_message (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data)
{
  guint index = bubble_index (data);
  if (request_busy () || app->chat->edit_from != G_MAXUINT ||
      index >= app->chat->messages->len)
    {
      return;
    }
  if (message_is_read_only (app->chat, index))
    {
      read_only_notice ();
      return;
    }
  const Message *msg = g_ptr_array_index (app->chat->messages, index);

  /* The normal draft and the edit draft are separate; truncate the history only
     on send. */
  invalidate_retry ();
  app->chat->edit_from = index;
  app->chat->dirty = TRUE;
  g_free (app->chat->edit_text);
  app->chat->edit_text = g_strdup (msg->content);
  g_clear_pointer (&app->chat->edit_images, g_ptr_array_unref);
  app->chat->edit_images = image_list_copy (msg->images);
  render_chat ();
  save_session ();
  gtk_widget_grab_focus (app->input);
}

void
copy_messages (GPtrArray *target,
               GPtrArray *source,
               guint      count)
{
  for (guint i = 0; i < count; i++)
    g_ptr_array_add (target, message_copy (g_ptr_array_index (source, i)));
}

void
copy_context (Chat       *target,
              const Chat *source)
{
  target->system_prompt = g_strdup (source->system_prompt);
  guint count = target->messages->len;
  target->extension_start = MIN (source->extension_start, count);
  if (source->summary_until <= count)
    {
      target->summary = g_strdup (source->summary);
      target->summary_until = source->summary_until;
      target->summary_position = MIN (source->summary_position, count);
    }
}

/* Consume chat, add it to the session list, and switch the UI to it. */
void
activate_new_chat (Chat *chat)
{
  gtk_editable_set_text (GTK_EDITABLE (app->search), "");
  app->chat = chat;
  g_ptr_array_add (app->chats, chat);
  rebuild_sidebar ();
  render_chat ();
  save_session ();
  gtk_widget_grab_focus (app->input);
}

void
on_fork_message (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data)
{
  guint index = bubble_index (data);
  if (request_busy () || index >= app->chat->messages->len)
    return;

  Chat *source = app->chat;
  const Message *selected = g_ptr_array_index (source->messages, index);
  gboolean is_user = selected->role == MESSAGE_ROLE_USER;
  g_autoptr (Chat) fork = chat_new_empty ();
  g_free (fork->title);
  fork->title = *source->title
                    ? g_strdup_printf (_ ("%s (Fork)"), source->title)
                    : g_strdup (_ ("Fork"));
  if (is_user)
    {
      g_free (fork->draft);
      fork->draft = g_strdup (selected->content);
      fork->draft_images = image_list_copy (selected->images);
    }
  copy_messages (fork->messages, source->messages, index + !is_user);
  copy_context (fork, source);
  activate_new_chat (g_steal_pointer (&fork));
}

static void
draw_fork_icon (GtkDrawingArea *area,
                cairo_t        *cr,
                int             width,
                int             height,
                gpointer        data G_GNUC_UNUSED)
{
  GdkRGBA color;
  gtk_widget_get_color (GTK_WIDGET (area), &color);
  gdk_cairo_set_source_rgba (cr, &color);
  cairo_scale (cr, width / 16.0, height / 16.0);
  cairo_set_line_width (cr, 1.5);
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  cairo_move_to (cr, 4, 5);
  cairo_line_to (cr, 4, 11);
  cairo_move_to (cr, 12, 5);
  cairo_curve_to (cr, 12, 9, 4, 6, 4, 11);
  cairo_stroke (cr);
  cairo_arc (cr, 4, 3.5, 1.5, 0, 2 * G_PI);
  cairo_new_sub_path (cr);
  cairo_arc (cr, 4, 12.5, 1.5, 0, 2 * G_PI);
  cairo_new_sub_path (cr);
  cairo_arc (cr, 12, 3.5, 1.5, 0, 2 * G_PI);
  cairo_fill (cr);
}

static void
add_fork_action (GtkWidget *bubble)
{
  /* Adwaita has no standard fork icon; create a compact action button with a
     placeholder icon and replace its child with a custom Cairo drawing. */
  GtkWidget *button = add_bubble_action (bubble, "list-add-symbolic",
                                         _ ("Fork conversation"),
                                         G_CALLBACK (on_fork_message));
  GtkWidget *icon = gtk_drawing_area_new ();
  gtk_widget_set_size_request (icon, 14, 14);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (icon), draw_fork_icon,
                                  NULL, NULL);
  gtk_button_set_child (GTK_BUTTON (button), icon);
}

void
on_cancel_edit (GtkButton *button G_GNUC_UNUSED,
                gpointer   data G_GNUC_UNUSED)
{
  if (request_busy () || app->chat->edit_from == G_MAXUINT)
    return;
  clear_edit (app->chat);
  render_chat ();
  save_session ();
  gtk_widget_grab_focus (app->input);
}

static void
on_regenerate_message (GtkButton *button G_GNUC_UNUSED,
                       gpointer   data)
{
  if (message_is_read_only (app->chat, bubble_index (data)))
    {
      read_only_notice ();
      return;
    }
  regenerate ();
}

void
refresh_summary_marker (void)
{
  if (app->messages == NULL)
    return;
  refresh_message_permissions ();
  GtkBox *messages = GTK_BOX (app->messages);
  if (app->summary_marker != NULL)
    {
      GtkWidget *marker = app->summary_marker;
      app->summary_marker = NULL;
      gtk_box_remove (messages, marker);
    }

  Chat *chat = app->chat;
  if (chat->summary == NULL)
    return;

  /* In edit mode, the visible history may end before the original marker. */
  guint visible_count = chat->edit_from == G_MAXUINT
                            ? chat->messages->len
                            : chat->edit_from;
  if (visible_count < chat->summary_until ||
      chat->summary_position <= app->history.rendered_from)
    {
      return;
    }
  GtkWidget *anchor = NULL;
  for (GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
       bubble != NULL; bubble = gtk_widget_get_next_sibling (bubble))
    {
      if (bubble_index (bubble) >= chat->summary_position)
        break;
      anchor = bubble;
    }
  if (anchor == NULL)
    return;

  GtkWidget *marker = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (marker, "context-summary-marker");
  GtkWidget *toggle = gtk_button_new ();
  gtk_widget_set_halign (toggle, GTK_ALIGN_START);
  gtk_widget_add_css_class (toggle, "disclosure-toggle");
  g_autofree gchar *label = g_strdup_printf (
      ngettext ("Context compressed · %u message",
                "Context compressed · %u messages", chat->summary_until),
      chat->summary_until);
  gtk_accessible_update_property (GTK_ACCESSIBLE (toggle),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *title = gtk_label_new (label);
  gtk_widget_add_css_class (title, "caption");
  gtk_widget_add_css_class (title, "dimmed");
  GtkWidget *chevron = gtk_image_new_from_icon_name ("pan-end-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (chevron), 13);
  gtk_widget_add_css_class (chevron, "dimmed");
  gtk_box_append (GTK_BOX (header), title);
  gtk_box_append (GTK_BOX (header), chevron);
  gtk_button_set_child (GTK_BUTTON (toggle), header);
  gtk_box_append (GTK_BOX (marker), toggle);

  GtkWidget *view = gtk_text_view_new ();
  gtk_widget_add_css_class (view, "msg-text");
  gtk_widget_add_css_class (view, "context-summary-text");
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (view), GTK_WRAP_WORD_CHAR);
  md_watch_text_height (GTK_TEXT_VIEW (view));
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
  md_attach_paragraph_selection (GTK_TEXT_VIEW (view));
  gtk_accessible_update_property (GTK_ACCESSIBLE (view),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _ ("Context summary"), -1);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_buffer_set_text (buffer, chat->summary, -1);
  gtk_widget_set_visible (view, FALSE);
  gtk_box_append (GTK_BOX (marker), view);
  bind_disclosure (toggle, chevron, view);
  app->summary_marker = marker;
  gtk_box_insert_child_after (messages, marker, anchor);
}

/* History and streamed replies share the same actions and permissions. */
static void
finish_message_bubble (GtkWidget *bubble,
                       guint      index)
{
  BubbleState *state = bubble_state (bubble);
  Chat *chat = app->chat;
  Message *msg = g_ptr_array_index (chat->messages, index);
  state->index = index;
  state->message = message_ref (msg);
  if (msg->role == MESSAGE_ROLE_ASSISTANT)
    {
      render_citations (GTK_BOX (state->body), msg);
      render_image_search_results (GTK_BOX (state->body), msg);
      render_reply_notice (GTK_BOX (state->body), msg);
    }

  if (chat->edit_from == G_MAXUINT)
    {
      if (msg->role == MESSAGE_ROLE_USER)
        {
          state->edit = add_bubble_action (bubble, "document-edit-symbolic",
                                           _ ("Edit and resend"),
                                           G_CALLBACK (on_edit_message));
        }
      else if (index > 0 && index + 1 == chat->messages->len &&
               last_user_count (chat) == index)
        {
          state->regenerate = add_bubble_action (
              bubble, "view-refresh-symbolic", _ ("Regenerate"),
              G_CALLBACK (on_regenerate_message));
        }
    }
  add_fork_action (bubble);
  state->remove = add_bubble_action (bubble, "user-trash-symbolic",
                                     _ ("Delete message"),
                                     G_CALLBACK (on_delete_message));
  if (msg->has_usage)
    add_usage_action (bubble);
}

void
finish_reply_ui (void)
{
  finish_message_bubble (app->reply.bubble, app->reply.base);
  update_bubble_permissions (bubble_state (app->reply.bubble));
  invalidate_chat_gap_targets ();
}

static void
on_user_image_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                       gint             n_press G_GNUC_UNUSED,
                       gdouble          x G_GNUC_UNUSED,
                       gdouble          y G_GNUC_UNUSED,
                       gpointer         data)
{
  GtkWidget *clicked = GTK_WIDGET (data);
  GtkWidget *flow_child = gtk_widget_get_parent (clicked);
  GtkWidget *strip =
      flow_child != NULL ? gtk_widget_get_parent (flow_child) : NULL;
  if (strip == NULL || !GTK_IS_FLOW_BOX (strip))
    return;

  GPtrArray *items = g_ptr_array_new_with_free_func (image_viewer_item_free);
  guint start_index = 0;
  for (gint i = 0;; i++)
    {
      GtkFlowBoxChild *fc =
          gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip), i);
      if (fc == NULL)
        break;
      GtkWidget *tile = gtk_flow_box_child_get_child (fc);
      const gchar *id = g_object_get_data (G_OBJECT (tile), "image-id");
      if (id == NULL)
        continue;
      if (tile == clicked)
        start_index = items->len;
      ImageViewerItem *item = g_new0 (ImageViewerItem, 1);
      item->image_id = g_strdup (id);
      GdkTexture *preview = widget_current_texture (tile);
      item->preview = preview != NULL ? g_object_ref (preview) : NULL;
      g_ptr_array_add (items, item);
    }
  open_image_viewer (items, start_index);
}

static void
user_image_apply_texture (GtkWidget  *widget,
                          GdkTexture *texture)
{
  ImageThumb *thumb = IMAGE_THUMB (widget);
  if (texture == NULL)
    {
      GtkWidget *icon = gtk_image_new_from_icon_name ("image-missing-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (icon), 24);
      gtk_widget_add_css_class (icon, "dimmed");
      gtk_widget_set_tooltip_text (GTK_WIDGET (thumb), _ ("Image unavailable"));
      gtk_widget_set_cursor (GTK_WIDGET (thumb), NULL);
      image_thumb_set_size (thumb, USER_IMAGE_PLACEHOLDER_SIZE,
                            USER_IMAGE_PLACEHOLDER_SIZE);
      image_thumb_set_child (thumb, icon);
      return;
    }
  int width = gdk_texture_get_width (texture);
  int height = gdk_texture_get_height (texture);
  if (width > USER_IMAGE_MAX_WIDTH || height > USER_IMAGE_MAX_HEIGHT)
    {
      gdouble scale = MIN ((gdouble) USER_IMAGE_MAX_WIDTH / width,
                           (gdouble) USER_IMAGE_MAX_HEIGHT / height);
      width = MAX (1, (int) (width * scale + 0.5));
      height = MAX (1, (int) (height * scale + 0.5));
    }
  image_thumb_set_size (thumb, width, height);
  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  gtk_picture_set_alternative_text (GTK_PICTURE (picture),
                                    _ ("Attached image"));
  gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
  gtk_picture_set_content_fit (GTK_PICTURE (picture),
                               GTK_CONTENT_FIT_CONTAIN);
  gtk_widget_set_cursor_from_name (picture, "pointer");
  GtkGesture *click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_user_image_clicked),
                    thumb);
  gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (click));
  GtkGesture *menu = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (menu),
                                 GDK_BUTTON_SECONDARY);
  g_signal_connect (menu, "pressed", G_CALLBACK (on_thumb_image_menu), thumb);
  gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (menu));
  image_thumb_set_child (thumb, picture);
}

static GtkWidget *
user_images_strip (GPtrArray *images)
{
  GtkWidget *strip = gtk_flow_box_new ();
  gtk_widget_add_css_class (strip, "user-images");
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (strip), GTK_SELECTION_NONE);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (strip), FALSE);
  /* Homogeneous columns avoid a GTK4 GtkFlowBox bug where right-aligned
     mixed-width rows measure a child with the wrong column width. */
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (strip), TRUE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (strip), 6);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (strip), 6);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (strip), 1);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (strip),
                                          MIN (images->len, 4u));
  gtk_widget_set_halign (strip, GTK_ALIGN_END);
  for (guint j = 0; j < images->len; j++)
    {
      const gchar *id = g_ptr_array_index (images, j);
      ImageThumb *tile = g_object_new (IMAGE_TYPE_THUMB, NULL);
      gtk_widget_add_css_class (GTK_WIDGET (tile), "user-image-tile");
      g_object_set_data_full (G_OBJECT (tile), "image-id", g_strdup (id),
                              g_free);
      image_thumb_set_size (tile, USER_IMAGE_PLACEHOLDER_SIZE,
                            USER_IMAGE_PLACEHOLDER_SIZE);
      gtk_widget_set_halign (GTK_WIDGET (tile), GTK_ALIGN_END);
      gtk_widget_set_valign (GTK_WIDGET (tile), GTK_ALIGN_END);
      image_thumb_set_child (tile, gtk_label_new ("…"));
      image_preview_load (GTK_WIDGET (tile), id, user_image_apply_texture);
      gtk_flow_box_append (GTK_FLOW_BOX (strip), GTK_WIDGET (tile));
      gtk_widget_set_focusable (gtk_widget_get_parent (GTK_WIDGET (tile)),
                                FALSE);
    }
  return strip;
}

/* Prepended history reuses existing navigation rows and has no counter. */
static GtkWidget *
render_message_bubble (guint      index,
                       guint     *turn,
                       GtkWidget *after)
{
  Message *msg = g_ptr_array_index (app->chat->messages, index);
  GtkWidget *bubble = bubble_new_at (msg->role, after, turn == NULL);
  GtkBox *body = GTK_BOX (bubble_state (bubble)->body);
  GtkWidget *surface = gtk_widget_get_parent (GTK_WIDGET (body));
  gboolean has_text = msg->content != NULL && *msg->content != '\0';
  gboolean has_images = msg->images != NULL && msg->images->len > 0;
  if (msg->role == MESSAGE_ROLE_USER)
    {
      if (turn != NULL)
        add_message_nav_row (bubble, msg->content, index, ++(*turn));
      else
        bind_message_nav_bubble (index, bubble);
      if (has_images)
        {
          gtk_box_insert_child_after (GTK_BOX (bubble),
                                      user_images_strip (msg->images), NULL);
          if (!has_text)
            gtk_widget_set_visible (surface, FALSE);
        }
    }
  else if (msg->reasoning != NULL && *msg->reasoning)
    {
      gtk_box_append (body, thought_widget_for_message (msg, msg->duration));
    }
  if (has_text || !has_images)
    md_render (body, msg->content);
  if (msg->role == MESSAGE_ROLE_USER && has_text)
    layout_user_bubble (GTK_WIDGET (body), msg->content);
  finish_message_bubble (bubble, index);
  return bubble;
}

static void
prepend_earlier_messages (guint target_from)
{
  if (target_from >= app->history.rendered_from)
    return;

  guint old_from = app->history.rendered_from;
  GtkWidget *after = NULL;
  for (guint i = target_from; i < old_from; i++)
    after = render_message_bubble (i, NULL, after);
  app->history.rendered_from = target_from;
  invalidate_chat_gap_targets ();
  refresh_summary_marker ();
}

static gboolean
load_earlier_idle_cb (gpointer data G_GNUC_UNUSED)
{
  app->history.earlier_load_source = 0;
  if (app->closing || app->history.rendered_from == 0)
    return G_SOURCE_REMOVE;
  guint target = app->history.rendered_from > CHAT_RENDER_WINDOW
                     ? app->history.rendered_from - CHAT_RENDER_WINDOW
                     : 0;
  preserve_scroll_position ();
  prepend_earlier_messages (target);
  return G_SOURCE_REMOVE;
}

void
queue_earlier_messages (void)
{
  if (app == NULL || app->closing || app->history.earlier_load_source != 0 ||
      app->history.rendered_from == 0)
    {
      return;
    }
  app->history.earlier_load_source = g_idle_add (load_earlier_idle_cb, NULL);
}

void
render_history (guint count)
{
  guint start = count > CHAT_RENDER_WINDOW ? count - CHAT_RENDER_WINDOW : 0;
  app->history.rendered_from = start;

  guint turn = 0;
  for (guint i = 0; i < start; i++)
    {
      const Message *msg = g_ptr_array_index (app->chat->messages, i);
      if (msg->role == MESSAGE_ROLE_USER)
        add_message_nav_row (NULL, msg->content, i, ++turn);
    }
  for (guint i = start; i < count; i++)
    render_message_bubble (i, &turn, NULL);
  refresh_summary_marker ();
  sync_message_nav (turn);
}

static guint
count_user_turns (guint count)
{
  guint turns = 0;
  for (guint i = 0; i < count; i++)
    {
      const Message *msg = g_ptr_array_index (app->chat->messages, i);
      if (msg->role == MESSAGE_ROLE_USER)
        turns++;
    }
  return turns;
}

void
prepare_reply_ui (guint    turns,
                  gboolean rebuild)
{
  GtkWidget *last = last_message_bubble (app->messages);
  gboolean can_append =
      !rebuild && turns > 0 &&
      (turns == 1 ? last == NULL
                  : (last != NULL && bubble_index (last) + 1 == turns - 1));
  if (!can_append)
    {
      clear_messages ();
      render_history (turns);
    }
  else
    {
      guint user_turn = count_user_turns (turns - 1);
      render_message_bubble (turns - 1, &user_turn, NULL);
      refresh_summary_marker ();
      sync_message_nav (user_turn);
    }
  gtk_stack_set_visible_child_name (GTK_STACK (app->stack), "chat");

  app->reply.bubble = bubble_new_at (MESSAGE_ROLE_ASSISTANT, NULL, FALSE);
  app->reply.body = bubble_state (app->reply.bubble)->body;
  app->reply.answer = g_string_new (NULL);
  app->reply.reasoning = g_string_new (NULL);
  app->reply.msg = message_new (MESSAGE_ROLE_ASSISTANT, "");
  app->reply.base = turns;
  app->reply.committed = FALSE;
  app->reply.label = gtk_label_new ("…");
  gtk_label_set_wrap (GTK_LABEL (app->reply.label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (app->reply.label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (app->reply.label), 0);
  gtk_label_set_selectable (GTK_LABEL (app->reply.label), TRUE);
  gtk_widget_add_css_class (app->reply.label, "msg-text");
  gtk_box_append (GTK_BOX (app->reply.body), app->reply.label);
}

static void
evict_inactive_chats (Chat *keep)
{
  if (app == NULL || app->chats == NULL)
    return;
  for (;;)
    {
      guint loaded_inactive = 0;
      Chat *oldest = NULL;
      for (guint i = 0; i < app->chats->len; i++)
        {
          Chat *chat = g_ptr_array_index (app->chats, i);
          if (chat == app->chat || chat == keep || chat->messages == NULL ||
              chat->messages_dirty_from != G_MAXUINT)
            {
              continue;
            }
          loaded_inactive++;
          if (oldest == NULL || chat->last_used < oldest->last_used)
            oldest = chat;
        }
      if (loaded_inactive <= CHAT_RESIDENT_LIMIT)
        break;
      chat_unload_messages (oldest);
    }
}

gboolean
ensure_chat_loaded (Chat *chat)
{
  g_autoptr (GError) error = NULL;
  if (!store_load_messages (app->db, chat, &error))
    {
      g_warning ("cannot load conversation messages: %s", error->message);
      app_toast (error->message);
      return FALSE;
    }
  chat->last_used = ++app->chat_use_seq;
  evict_inactive_chats (chat);
  return TRUE;
}

void
render_chat (void)
{
  invalidate_context_cache ();
  clear_messages ();
  if (!ensure_chat_loaded (app->chat))
    return;
  guint count = app->chat->edit_from == G_MAXUINT
                    ? app->chat->messages->len
                    : app->chat->edit_from;
  restore_input ();
  render_history (count);
  gtk_stack_set_visible_child_name (GTK_STACK (app->stack),
                                    count ? "chat" : "empty");
  update_title ();
  scroll_bottom ();
}
