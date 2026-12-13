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
  g_clear_pointer (&state->copy_msg, message_unref);
  g_clear_pointer (&state->usage_msg, message_unref);
  g_free (state);
}

BubbleState *
bubble_state (GtkWidget *bubble)
{
  if (bubble == NULL)
    return NULL;
  return g_object_get_data (G_OBJECT (bubble), "bubble-state");
}

void
set_copy_message (GtkWidget *bubble,
                  Message   *msg)
{
  BubbleState *state = bubble_state (bubble);
  if (state == NULL)
    return;
  g_clear_pointer (&state->copy_msg, message_unref);
  if (msg != NULL)
    state->copy_msg = message_ref (msg);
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
  const Message *msg = state != NULL ? state->copy_msg : NULL;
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

void
add_bubble_change_action (GtkWidget    *bubble,
                          const gchar  *icon,
                          const gchar  *tooltip,
                          GCallback     callback,
                          MessageChange change)
{
  GtkWidget *button = add_bubble_action (bubble, icon, tooltip, callback);
  g_object_set_data (G_OBJECT (button), "message-change",
                     GINT_TO_POINTER (change));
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
on_bubble_usage_active (GObject    *button G_GNUC_UNUSED,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer    data)
{
  update_bubble_actions (GTK_WIDGET (data));
}

static void
append_usage_kv_row (GtkBox      *box,
                     const gchar *label_text,
                     const gchar *value_text,
                     gboolean     strong)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *key = gtk_label_new (label_text);
  gtk_label_set_xalign (GTK_LABEL (key), 0);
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
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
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

  g_autofree gchar *prompt = format_int64_grouped (usage->prompt_tokens);
  append_usage_kv_row (GTK_BOX (box), _ ("Input"), prompt, FALSE);
  if (usage->prompt_tokens > 0)
    {
      g_autofree gchar *hit = format_int64_grouped (usage->cache_hit_tokens);
      g_autofree gchar *hit_text = g_strdup_printf (
          "%s (%u%%)", hit,
          usage_percent (usage->cache_hit_tokens, usage->prompt_tokens));
      append_usage_kv_row (GTK_BOX (box), _ ("Cache hit"), hit_text, FALSE);
      g_autofree gchar *miss = format_int64_grouped (usage->cache_miss_tokens);
      append_usage_kv_row (GTK_BOX (box), _ ("Cache miss"), miss, FALSE);
    }

  g_autofree gchar *completion =
      format_int64_grouped (usage->completion_tokens);
  append_usage_kv_row (GTK_BOX (box), _ ("Output"), completion, FALSE);
  if (usage->reasoning_tokens > 0)
    {
      g_autofree gchar *reasoning =
          format_int64_grouped (usage->reasoning_tokens);
      append_usage_kv_row (GTK_BOX (box), _ ("Reasoning"), reasoning, FALSE);
    }

  g_autofree gchar *total = format_int64_grouped (usage->prompt_tokens +
                                                  usage->completion_tokens);
  append_usage_kv_row (GTK_BOX (box), _ ("Total"), total, TRUE);
  gtk_widget_set_margin_top (gtk_widget_get_last_child (box), 4);

  GtkWidget *popover = gtk_popover_new ();
  gtk_popover_set_child (GTK_POPOVER (popover), box);
  attach_macos_click_guard (popover);
  return popover;
}

void
ensure_message_usage_popover (GtkMenuButton *button)
{
  if (gtk_menu_button_get_popover (button) != NULL)
    return;
  GtkWidget *actions = gtk_widget_get_parent (GTK_WIDGET (button));
  GtkWidget *bubble = actions != NULL ? gtk_widget_get_parent (actions) : NULL;
  BubbleState *state = bubble_state (bubble);
  if (state == NULL || state->usage_msg == NULL || !state->usage_msg->has_usage)
    return;
  GtkWidget *popover = build_message_usage_popover (&state->usage_msg->usage);
  gtk_menu_button_set_popover (button, popover);
  gtk_menu_button_set_create_popup_func (button, NULL, NULL, NULL);
  g_clear_pointer (&state->usage_msg, message_unref);
}

static void
create_message_usage_popover (GtkMenuButton *button,
                              gpointer       data G_GNUC_UNUSED)
{
  ensure_message_usage_popover (button);
}

void
add_usage_action (GtkWidget *bubble,
                  Message   *msg)
{
  if (msg == NULL || !msg->has_usage)
    return;

  BubbleState *state = bubble_state (bubble);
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
  g_clear_pointer (&state->usage_msg, message_unref);
  state->usage_msg = message_ref (msg);
  gtk_menu_button_set_create_popup_func (GTK_MENU_BUTTON (button),
                                         create_message_usage_popover, NULL,
                                         NULL);
  g_signal_connect (button, "notify::active",
                    G_CALLBACK (on_bubble_usage_active), bubble);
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
bubble_new_at (const gchar *role,
               GtkWidget   *after,
               gboolean     prepend)
{
  gboolean is_user = g_str_equal (role, "user");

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
  state->copy = copy;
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
        update_bubble_actions (previous);
    }
  update_bubble_actions (bubble);
  return bubble;
}

GtkWidget *
bubble_new (const gchar *role)
{
  return bubble_new_at (role, NULL, FALSE);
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

typedef struct
{
  GtkWidget *bubble; /* Owned ref until deferred jump finishes. */
  guint      frames_left;
} DeferredJump;

static void
deferred_jump_free (gpointer data)
{
  DeferredJump *jump = data;
  g_clear_object (&jump->bubble);
  g_free (jump);
}

void
clear_deferred_jump (void)
{
  if (app == NULL || app->deferred_jump_tick == 0)
    return;
  if (app->scroller != NULL)
    gtk_widget_remove_tick_callback (app->scroller, app->deferred_jump_tick);
  app->deferred_jump_tick = 0;
}

static gboolean
jump_to_chat_widget (GtkWidget *widget)
{
  /* A history jump must suspend following even when the widget is not yet
     allocated or the adjustment value is clamped. */
  stop_preserve_scroll ();
  stick_stop_smooth (&app->chat_stick);
  app->chat_stick.follow = FALSE;

  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  graphene_rect_t bounds;
  if (!gtk_widget_compute_bounds (widget, content, &bounds))
    return FALSE;

  app->chat_stick.setting = TRUE;
  gtk_adjustment_set_value (app->chat_stick.adj, bounds.origin.y - 12);
  app->chat_stick.setting = FALSE;
  return bounds.size.height > 0;
}

static gboolean
deferred_jump_tick (GtkWidget     *widget G_GNUC_UNUSED,
                    GdkFrameClock *clock G_GNUC_UNUSED,
                    gpointer       data)
{
  DeferredJump *jump = data;
  if (app == NULL || app->closing || app->scroller == NULL ||
      app->chat_stick.follow ||
      gtk_widget_get_parent (jump->bubble) != app->messages)
    {
      if (app != NULL)
        app->deferred_jump_tick = 0;
      return G_SOURCE_REMOVE;
    }

  jump_to_chat_widget (jump->bubble);
  if (--jump->frames_left > 0)
    return G_SOURCE_CONTINUE;

  app->deferred_jump_tick = 0;
  return G_SOURCE_REMOVE;
}

void
on_message_nav_activate (GtkListBox    *list G_GNUC_UNUSED,
                         GtkListBoxRow *row,
                         gpointer       data G_GNUC_UNUSED)
{
  clear_deferred_jump ();
  NavRowState *state = nav_row_state (GTK_WIDGET (row));
  if (state == NULL)
    return;
  GtkWidget *bubble = state->bubble;
  gboolean prepended = FALSE;
  if (bubble == NULL)
    {
      /* Suspend following before prepending so layout growth cannot pull the
         viewport back to the bottom before the deferred jump runs. */
      stop_preserve_scroll ();
      stick_stop_smooth (&app->chat_stick);
      app->chat_stick.follow = FALSE;
      guint index = state->index;
      guint target_from = index > 4 ? index - 4 : 0;
      prepend_earlier_messages (target_from, FALSE);
      prepended = TRUE;
      /* Force one allocation while unmapped (e.g., in headless tests) so
         the prepended bubble has bounds for the immediate jump below. */
      if (app->scroller != NULL && !gtk_widget_get_mapped (app->scroller))
        {
          int width = gtk_widget_get_width (app->scroller);
          int height = gtk_widget_get_height (app->scroller);
          if (width > 0 && height > 0)
            {
              gtk_widget_measure (app->scroller, GTK_ORIENTATION_HORIZONTAL,
                                  -1, NULL, NULL, NULL, NULL);
              gtk_widget_measure (app->scroller, GTK_ORIENTATION_VERTICAL,
                                  width, NULL, NULL, NULL, NULL);
              gtk_widget_allocate (app->scroller, width, height, -1, NULL);
            }
        }
      bubble = state->bubble;
    }
  gtk_menu_button_popdown (GTK_MENU_BUTTON (app->message_nav));
  if (bubble == NULL)
    return;
  jump_to_chat_widget (bubble);
  /* Prepended bubbles settle their wrapped heights over a few frames; retry
     the jump across three frame ticks so the target stays anchored. */
  if (prepended && app->scroller != NULL &&
      gtk_widget_get_mapped (app->scroller))
    {
      DeferredJump *jump = g_new0 (DeferredJump, 1);
      jump->bubble = g_object_ref (bubble);
      jump->frames_left = 3;
      app->deferred_jump_tick = gtk_widget_add_tick_callback (
          app->scroller, deferred_jump_tick, jump, deferred_jump_free);
    }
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
  clear_deferred_jump ();
  gtk_menu_button_popdown (GTK_MENU_BUTTON (app->message_nav));
  scroll_bottom ();
}

void
clear_messages (void)
{
  invalidate_chat_gap_targets ();
  stop_preserve_scroll ();
  g_clear_handle_id (&app->earlier_load_source, g_source_remove);
  clear_deferred_jump ();
  app->rendered_from = 0;
  app->rendered_count = 0;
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

static GtkWidget *
image_widget (const gchar *id,
              gboolean     thumbnail)
{
  g_autofree gchar *path = image_path (id);
  goffset file_size = 0;
  gint64 mtime = 0;
  gboolean has_stat = stat_image_file (path, &file_size, &mtime);
  g_autofree gchar *cache_key =
      has_stat ? g_strdup_printf ("%s:%c", path, thumbnail ? 't' : 'p') : NULL;
  g_autoptr (GdkTexture) texture =
      cache_key != NULL ? image_texture_cache_get (cache_key, file_size, mtime)
                        : NULL;

  if (texture == NULL)
    {
      g_autoptr (GFile) file =
          has_stat ? g_file_new_for_path (path) : NULL;
      g_autoptr (GBytes) bytes =
          file != NULL ? read_image_bytes (file, NULL, NULL) : NULL;
      const gchar *mime = NULL;
      gint longest_side = 0;
      g_autoptr (GdkPixbuf) pixbuf =
          bytes != NULL ? decode_image (bytes, &mime, &longest_side, NULL)
                        : NULL;
      if (pixbuf == NULL)
        {
          if (!thumbnail)
            return gtk_label_new (_ ("Image unavailable"));
          GtkWidget *missing = gtk_image_new_from_icon_name (
              "image-missing-symbolic");
          gtk_widget_set_size_request (missing, ATTACHMENT_THUMB_SIZE,
                                       ATTACHMENT_THUMB_SIZE);
          gtk_widget_set_tooltip_text (missing, _ ("Image unavailable"));
          return missing;
        }
      image_meta_cache_put (path, mime, longest_side, file_size, mtime);
      if (thumbnail)
        {
          gint width = gdk_pixbuf_get_width (pixbuf);
          gint height = gdk_pixbuf_get_height (pixbuf);
          gint side = MIN (width, height);
          g_autoptr (GdkPixbuf) square = gdk_pixbuf_new_subpixbuf (
              pixbuf, (width - side) / 2, (height - side) / 2, side, side);
          g_clear_object (&pixbuf);
          pixbuf = gdk_pixbuf_scale_simple (square, ATTACHMENT_THUMB_SIZE,
                                            ATTACHMENT_THUMB_SIZE,
                                            GDK_INTERP_BILINEAR);
        }
      g_autoptr (GBytes) pixels = gdk_pixbuf_read_pixel_bytes (pixbuf);
      GdkMemoryFormat format = gdk_pixbuf_get_has_alpha (pixbuf)
                                   ? GDK_MEMORY_R8G8B8A8
                                   : GDK_MEMORY_R8G8B8;
      texture = gdk_memory_texture_new (
          gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf), format,
          pixels, gdk_pixbuf_get_rowstride (pixbuf));
      if (cache_key != NULL)
        image_texture_cache_put (cache_key, texture, file_size, mtime);
    }

  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  gtk_picture_set_alternative_text (GTK_PICTURE (picture),
                                    _ ("Attached image"));
  gtk_widget_set_size_request (picture, gdk_texture_get_width (texture),
                               gdk_texture_get_height (texture));
  gtk_widget_set_halign (picture, GTK_ALIGN_START);
  return picture;
}

static void
on_remove_image (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data)
{
  if (app->compacting || app->encoding)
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
          gtk_overlay_set_child (GTK_OVERLAY (tile), image_widget (id, TRUE));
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

/* Update measure caches in stages after a text view is mapped; requeue the
   layout to get a stable height. */
static gboolean
kick_reflow_cb (gpointer box)
{
  g_object_set_data (G_OBJECT (box), "gchat-resize-pending", NULL);
  gtk_widget_queue_resize (GTK_WIDGET (box));
  return G_SOURCE_REMOVE;
}

static void
defer_widget_resize (GtkWidget *widget)
{
  if (g_object_get_data (G_OBJECT (widget), "gchat-resize-pending") != NULL)
    return;
  g_object_set_data (G_OBJECT (widget), "gchat-resize-pending",
                     GINT_TO_POINTER (1));
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, kick_reflow_cb,
                   g_object_ref (widget), g_object_unref);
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
      "/cc/arthur63/gchat/thought.ui");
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
  gtk_text_buffer_set_text (
      gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), reasoning, -1);
  g_signal_connect_object (
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)), "changed",
      G_CALLBACK (defer_widget_resize), view, G_CONNECT_SWAPPED);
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

void
render_citations (GtkBox        *body,
                  const Message *msg)
{
  if (msg == NULL || msg->annotations == NULL)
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
      gboolean has_title = title != NULL && *title != '\0';
      g_autofree gchar *host = has_title ? citation_host (url) : NULL;
      gchar *markup =
          host != NULL
              ? g_markup_printf_escaped (
                    "<a href=\"%s\">%s</a> "
                    "<span alpha=\"55%%\" size=\"smaller\">%s</span>",
                    url, title, host)
              : g_markup_printf_escaped ("<a href=\"%s\">%s</a>", url,
                                         has_title ? title : url);
      g_ptr_array_add (items, markup);
    }

  if (items->len == 0)
    return;

  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (root, "citations-box");

  GtkWidget *toggle = gtk_button_new ();
  gtk_widget_set_halign (toggle, GTK_ALIGN_START);
  gtk_widget_add_css_class (toggle, "disclosure-toggle");
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  g_autofree gchar *heading = g_strdup_printf (_ ("Sources (%u)"), items->len);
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
  gtk_revealer_set_child (GTK_REVEALER (revealer), content);
  gtk_box_append (GTK_BOX (root), revealer);

  bind_disclosure (toggle, chevron, revealer);
  gtk_box_append (body, root);
}

void
render_truncated_notice (GtkBox        *body,
                         const Message *msg)
{
  if (msg == NULL || !msg->truncated)
    return;
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (row, "truncated-notice");
  GtkWidget *icon = gtk_image_new_from_icon_name ("dialog-warning-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 13);
  GtkWidget *label =
      gtk_label_new (_ ("Output limit reached. The response was truncated"));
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

void
update_bubble_permissions (GtkWidget *bubble,
                           gboolean   can_regenerate)
{
  BubbleState *state = bubble_state (bubble);
  if (state == NULL || state->actions == NULL)
    return;
  GtkWidget *actions = state->actions;
  gboolean editable = !message_is_read_only (app->chat, bubble_index (bubble));
  for (GtkWidget *button = gtk_widget_get_first_child (actions);
       button != NULL; button = gtk_widget_get_next_sibling (button))
    {
      gint change = GPOINTER_TO_INT (
          g_object_get_data (G_OBJECT (button), "message-change"));
      if (change == CHANGE_MESSAGE)
        gtk_widget_set_visible (button, editable);
      else if (change == REGENERATE_MESSAGE)
        gtk_widget_set_visible (button, editable && can_regenerate);
    }
}

gboolean
can_regenerate_last_user (const Chat *chat)
{
  return last_user_count (chat) > chat->summary_position;
}

static void
refresh_message_permissions (void)
{
  gboolean can_regenerate = can_regenerate_last_user (app->chat);
  for (GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
       bubble != NULL; bubble = gtk_widget_get_next_sibling (bubble))
    {
      update_bubble_permissions (bubble, can_regenerate);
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

/* Take ownership of summary and invalidate the prior token estimate. */
void
set_summary (Chat  *chat,
             gchar *summary,
             guint  until,
             guint  position)
{
  g_free (chat->summary);
  chat->summary = summary;
  chat->summary_until = until;
  chat->summary_position = position;
  chat->dirty = TRUE;
  invalidate_retry ();
  reset_token_estimate (chat);
  invalidate_context_cache ();
}

void
on_delete_message (GtkButton *button G_GNUC_UNUSED,
                   gpointer   data)
{
  guint index = bubble_index (data);
  if (app->busy || index >= app->chat->messages->len)
    return;
  if (message_is_read_only (app->chat, index))
    {
      read_only_notice ();
      return;
    }
  invalidate_retry ();
  reset_token_estimate (app->chat);
  g_ptr_array_remove_index (app->chat->messages, index);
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
  if (app->busy || index >= app->chat->messages->len)
    return;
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
  if (app->busy || index >= app->chat->messages->len)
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

void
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
  if (app->busy || app->chat->edit_from == G_MAXUINT)
    return;
  clear_edit (app->chat);
  render_chat ();
  save_session ();
  gtk_widget_grab_focus (app->input);
}

void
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
      chat->summary_position <= app->rendered_from)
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
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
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

void
remove_regenerate_actions (GtkWidget *bubble)
{
  BubbleState *state = bubble_state (bubble);
  if (state == NULL || state->actions == NULL)
    return;
  GtkWidget *actions = state->actions;
  for (GtkWidget *button = gtk_widget_get_first_child (actions);
       button != NULL;)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (button);
      gint change = GPOINTER_TO_INT (
          g_object_get_data (G_OBJECT (button), "message-change"));
      if (change == REGENERATE_MESSAGE)
        gtk_box_remove (GTK_BOX (actions), button);
      button = next;
    }
}

static GtkWidget *
render_message_bubble_at (guint      index,
                          guint      count,
                          guint     *turn,
                          gboolean   add_nav,
                          GtkWidget *after,
                          gboolean   prepend)
{
  Message *msg = g_ptr_array_index (app->chat->messages, index);
  const gchar *role = message_role_name (msg->role);
  const gchar *content = msg->content;
  GtkWidget *bubble = bubble_new_at (role, after, prepend);
  BubbleState *state = bubble_state (bubble);
  state->index = index;
  GtkBox *body = GTK_BOX (state->body);
  if (msg->role == MESSAGE_ROLE_USER)
    {
      if (add_nav && turn != NULL)
        add_message_nav_row (bubble, content, index, ++(*turn));
      else
        bind_message_nav_bubble (index, bubble);
      if (msg->images != NULL)
        {
          for (guint j = 0; j < msg->images->len; j++)
            {
              const gchar *id = g_ptr_array_index (msg->images, j);
              gtk_box_append (body, image_widget (id, FALSE));
            }
        }
      /* User messages and replies share the same Markdown rendering. */
      md_render (body, content);
      layout_user_bubble (GTK_WIDGET (body), content);
      add_bubble_change_action (bubble, "document-edit-symbolic",
                                _ ("Edit and resend"),
                                G_CALLBACK (on_edit_message), CHANGE_MESSAGE);
    }
  else
    {
      if (msg->reasoning != NULL && *msg->reasoning)
        gtk_box_append (body, thought_widget_for_message (msg, msg->duration));
      md_render (body, content);
      render_citations (body, msg);
      render_truncated_notice (body, msg);
      /* Only the last message is worth regenerating, and only when it replies
         directly to the preceding user message. */
      if (index + 1 == count && app->chat->edit_from == G_MAXUINT && index > 0)
        {
          const Message *prev =
              g_ptr_array_index (app->chat->messages, index - 1);
          if (prev->role == MESSAGE_ROLE_USER)
            {
              add_bubble_change_action (bubble, "view-refresh-symbolic",
                                        _ ("Regenerate"),
                                        G_CALLBACK (on_regenerate_message),
                                        REGENERATE_MESSAGE);
            }
        }
    }
  add_fork_action (bubble);
  add_bubble_change_action (bubble, "user-trash-symbolic",
                            _ ("Delete message"),
                            G_CALLBACK (on_delete_message), CHANGE_MESSAGE);
  if (msg->role == MESSAGE_ROLE_ASSISTANT)
    add_usage_action (bubble, msg);
  set_copy_message (bubble, msg);
  return bubble;
}

void
render_message_bubble (guint  index,
                       guint  count,
                       guint *turn)
{
  render_message_bubble_at (index, count, turn, TRUE, NULL, FALSE);
}

void
prepend_earlier_messages (guint    target_from,
                          gboolean preserve_scroll)
{
  if (app == NULL || app->chat == NULL || !app->chat->messages_loaded ||
      target_from >= app->rendered_from)
    {
      return;
    }

  if (preserve_scroll && app->chat_stick.adj != NULL)
    {
      app->earlier_anchor_upper =
          gtk_adjustment_get_upper (app->chat_stick.adj);
      app->earlier_anchor_value =
          gtk_adjustment_get_value (app->chat_stick.adj);
      app->preserve_scroll_on_prepend = TRUE;
      g_clear_handle_id (&app->preserve_scroll_source, g_source_remove);
      app->preserve_scroll_source =
          g_timeout_add (200, stop_preserve_scroll_cb, NULL);
    }
  else
    {
      stop_preserve_scroll ();
    }

  guint old_from = app->rendered_from;
  GtkWidget *after = NULL;
  for (guint i = target_from; i < old_from; i++)
    {
      after = render_message_bubble_at (i, app->rendered_count, NULL, FALSE,
                                        after, TRUE);
    }
  app->rendered_from = target_from;
  invalidate_chat_gap_targets ();
  refresh_summary_marker ();
}

static gboolean
load_earlier_idle_cb (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->earlier_load_source = 0;
  if (app->closing || app->rendered_from == 0)
    return G_SOURCE_REMOVE;
  guint target = app->rendered_from > CHAT_RENDER_WINDOW
                     ? app->rendered_from - CHAT_RENDER_WINDOW
                     : 0;
  prepend_earlier_messages (target, TRUE);
  return G_SOURCE_REMOVE;
}

void
queue_earlier_messages (void)
{
  if (app == NULL || app->closing || app->earlier_load_source != 0 ||
      app->rendered_from == 0)
    {
      return;
    }
  app->earlier_load_source = g_idle_add (load_earlier_idle_cb, NULL);
}

void
render_history (guint count)
{
  app->rendered_count = count;
  guint start = count > CHAT_RENDER_WINDOW ? count - CHAT_RENDER_WINDOW : 0;
  app->rendered_from = start;

  guint turn = 0;
  for (guint i = 0; i < start; i++)
    {
      const Message *msg = g_ptr_array_index (app->chat->messages, i);
      if (msg->role == MESSAGE_ROLE_USER)
        add_message_nav_row (NULL, msg->content, i, ++turn);
    }
  for (guint i = start; i < count; i++)
    render_message_bubble (i, count, &turn);
  refresh_summary_marker ();
  sync_message_nav (turn);
}

void
restore_input (void)
{
  if (app->image_cancel != NULL)
    g_cancellable_cancel (app->image_cancel);
  g_clear_object (&app->image_cancel);
  gboolean editing = app->chat->edit_from != G_MAXUINT;
  app->restoring_input = TRUE;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  gtk_text_buffer_set_text (
      buffer, editing ? app->chat->edit_text : app->chat->draft, -1);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_place_cursor (buffer, &end);
  app->restoring_input = FALSE;
  gtk_widget_set_visible (app->edit_bar, editing);
  refresh_images ();
  refresh_input (FALSE);
}

void
clear_reflow_timers (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (app->reflow_timers); i++)
    g_clear_handle_id (&app->reflow_timers[i], g_source_remove);
}

/* GtkTextView measure caches can lag behind initial history layout across
   multiple frames; schedule staged resize passes so wrapped heights settle. */
static gboolean
render_reflow_cb (gpointer data)
{
  guint index = GPOINTER_TO_UINT (data);
  if (app != NULL && index < G_N_ELEMENTS (app->reflow_timers))
    app->reflow_timers[index] = 0;
  if (app != NULL && !app->closing && app->messages != NULL)
    gtk_widget_queue_resize (app->messages);
  return G_SOURCE_REMOVE;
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
          if (chat == app->chat || chat == keep || !chat->messages_loaded ||
              !chat->persisted || chat->messages_dirty_from != G_MAXUINT)
            {
              continue;
            }
          loaded_inactive++;
          if (oldest == NULL || chat->last_used < oldest->last_used)
            oldest = chat;
        }
      if (loaded_inactive <= CHAT_RESIDENT_LIMIT || oldest == NULL)
        break;
      chat_unload_messages (oldest);
    }
}

gboolean
ensure_chat_loaded (Chat *chat)
{
  if (chat == NULL)
    return FALSE;
  if (!chat->messages_loaded)
    {
      g_autoptr (GError) error = NULL;
      if (!store_load_messages (app->db, chat, &error))
        {
          const gchar *detail =
              error != NULL ? error->message : "unknown error";
          g_warning ("cannot load conversation messages: %s", detail);
          app_toast (detail);
          return FALSE;
        }
    }
  chat->last_used = ++app->chat_use_seq;
  evict_inactive_chats (chat);
  return TRUE;
}

void
render_chat (void)
{
  invalidate_context_cache ();
  clear_reflow_timers ();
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
  schedule_geometry_sync ();
  for (guint i = 0; i < G_N_ELEMENTS (app->reflow_timers); i++)
    {
      app->reflow_timers[i] =
          g_timeout_add (300 * (i + 1), render_reflow_cb, GUINT_TO_POINTER (i));
    }
}
