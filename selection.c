/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include <math.h>

/* ---------- scroll ---------- */

/* Stick to the bottom. Restoring history settles the layout over several
   rounds, and one set_value scrolls only to the bottom of that moment. So keep
   sticking while the content keeps growing, until the user scrolls up. There is
   one for the message area and one for the input box. */
gdouble
stick_bottom (Stick *stick)
{
  return gtk_adjustment_get_upper (stick->adj) -
         gtk_adjustment_get_page_size (stick->adj);
}

void
stick_stop_smooth (Stick *stick)
{
  if (stick->smooth_tick != 0 && app != NULL && app->scroller != NULL)
    gtk_widget_remove_tick_callback (app->scroller, stick->smooth_tick);
  stick->smooth_tick = 0;
  stick->smooth_time = 0;
}

static void
stick_scroll (Stick *stick)
{
  gdouble bottom = stick_bottom (stick);
  if (bottom <= 0)
    return;
  stick->setting = TRUE;
  gtk_adjustment_set_value (stick->adj, bottom);
  stick->setting = FALSE;
}

gboolean
stick_smooth_step (Stick *stick,
                   gint64 now)
{
  if (!stick->follow)
    return FALSE;
  gdouble target = stick_bottom (stick);
  gdouble current = gtk_adjustment_get_value (stick->adj);
  gdouble diff = target - current;
  if (diff <= 0.5)
    {
      stick_scroll (stick);
      return FALSE;
    }

  gdouble dt = stick->smooth_time > 0
                   ? CLAMP ((now - stick->smooth_time) /
                                (gdouble) G_USEC_PER_SEC,
                            1.0 / 240.0, 0.05)
                   : 1.0 / 60.0;
  stick->smooth_time = now;

  gdouble next = current + diff * (1.0 - exp (-STICK_SMOOTH_RATE * dt));
  gboolean done = target - next < 0.5;
  if (done)
    next = target;

  stick->setting = TRUE;
  gtk_adjustment_set_value (stick->adj, next);
  stick->setting = FALSE;
  return !done;
}

static gboolean
stick_smooth_tick (GtkWidget     *widget G_GNUC_UNUSED,
                   GdkFrameClock *clock,
                   gpointer       data)
{
  Stick *stick = data;
  if (stick_smooth_step (stick, gdk_frame_clock_get_frame_time (clock)))
    return G_SOURCE_CONTINUE;
  stick->smooth_tick = 0;
  stick->smooth_time = 0;
  return G_SOURCE_REMOVE;
}

static void
stick_queue_smooth (Stick *stick)
{
  if (app == NULL || app->scroller == NULL ||
      !gtk_widget_get_mapped (app->scroller))
    {
      stick_scroll (stick);
      return;
    }
  if (stick->smooth_tick != 0)
    return;
  GdkFrameClock *clock = gtk_widget_get_frame_clock (app->scroller);
  stick->smooth_time = clock != NULL ? gdk_frame_clock_get_frame_time (clock)
                                     : 0;
  stick->smooth_tick = gtk_widget_add_tick_callback (
      app->scroller, stick_smooth_tick, stick, NULL);
}

/* Resume following after the user scrolls them back to the bottom. */
void
stick_on_value_changed (Stick *stick)
{
  if (stick->setting)
    return;
  stick_stop_smooth (stick);
  gdouble bottom = stick_bottom (stick);
  stick->follow = bottom - gtk_adjustment_get_value (stick->adj) < 2;
}

static gboolean
stick_scroll_cb (gpointer data)
{
  Stick *stick = data;
  stick->scroll_source = 0;
  if (app == NULL || app->closing)
    return G_SOURCE_REMOVE;
  if (stick->follow)
    {
      stick_stop_smooth (stick);
      stick_scroll (stick);
    }
  return G_SOURCE_REMOVE;
}

void
stick_queue_scroll (Stick *stick)
{
  if (app == NULL || app->closing)
    return;
  /* changed fires during GtkViewport allocation; update the scroll position
     after allocation finishes. */
  if (!stick->scroll_source)
    stick->scroll_source = g_idle_add (stick_scroll_cb, stick);
}

void
scroll_bottom (void)
{
  stop_preserve_scroll ();
  app->chat_stick.follow = TRUE;
  stick_stop_smooth (&app->chat_stick);
  stick_queue_scroll (&app->chat_stick);
}

/* Scrollbar: shows on scroll and fades out after 1.2s idle; stays hidden while
   the content fits. Use a class instead of visible to avoid a layout pass. */
static gboolean
chat_bar_fade_cb (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->chat_bar_timer = 0;
  if (!app->closing && app->chat_bar != NULL)
    gtk_widget_add_css_class (app->chat_bar, "faded");
  return G_SOURCE_REMOVE;
}

static void
chat_bar_show (void)
{
  if (app == NULL || app->closing || app->chat_bar == NULL)
    return;
  gtk_widget_remove_css_class (app->chat_bar, "faded");
  if (app->chat_bar_timer == 0)
    {
      app->chat_bar_timer =
          g_timeout_add (CHAT_BAR_FADE_MS, chat_bar_fade_cb, NULL);
      return;
    }

  /* Extend the existing timeout rather than replace it for each scroll. */
  GSource *source =
      g_main_context_find_source_by_id (NULL, app->chat_bar_timer);
  gint64 deadline = g_get_monotonic_time () +
                    CHAT_BAR_FADE_MS * G_TIME_SPAN_MILLISECOND;
  g_source_set_ready_time (source, deadline);
}

static void
update_chat_bar (GtkAdjustment *adj,
                 gboolean       reveal)
{
  if (app->chat_bar == NULL)
    return;
  if (gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj) > 1)
    {
      if (reveal)
        chat_bar_show ();
      return;
    }
  if (app->chat_bar_timer)
    {
      g_source_remove (app->chat_bar_timer);
      app->chat_bar_timer = 0;
    }
  gtk_widget_add_css_class (app->chat_bar, "faded");
}

/* Reveal the scrollbar on hover so it can be dragged even after fading. */
void
on_chat_bar_enter (GtkEventControllerMotion *motion G_GNUC_UNUSED,
                   double                    x G_GNUC_UNUSED,
                   double                    y G_GNUC_UNUSED,
                   gpointer                  data G_GNUC_UNUSED)
{
  chat_bar_show ();
}

void
stop_preserve_scroll (void)
{
  if (app == NULL)
    return;
  app->preserve_scroll_on_prepend = FALSE;
  g_clear_handle_id (&app->preserve_scroll_source, g_source_remove);
}

gboolean
stop_preserve_scroll_cb (gpointer data G_GNUC_UNUSED)
{
  if (app != NULL)
    {
      app->preserve_scroll_source = 0;
      app->preserve_scroll_on_prepend = FALSE;
    }
  return G_SOURCE_REMOVE;
}

static void
shift_chat_selection_anchor (gdouble delta)
{
  if (app == NULL || app->scroller == NULL)
    return;
  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  if (viewport == NULL)
    return;
  ChatSelection *state = g_object_get_data (G_OBJECT (viewport),
                                            "chat-blank-selection");
  if (state != NULL && state->active)
    {
      state->anchor.y += (float) delta;
      g_clear_pointer (&state->gap_targets, g_array_unref);
    }
}

void
on_content_changed (GtkAdjustment *adj)
{
  if (app == NULL || app->closing)
    return;
  if (app->preserve_scroll_on_prepend)
    {
      gdouble upper = gtk_adjustment_get_upper (adj);
      gdouble delta = upper - app->earlier_anchor_upper;
      if (delta > 0.5)
        {
          app->chat_stick.setting = TRUE;
          gtk_adjustment_set_value (adj, app->earlier_anchor_value + delta);
          app->chat_stick.setting = FALSE;
          app->earlier_anchor_upper = upper;
          app->earlier_anchor_value = gtk_adjustment_get_value (adj);
          shift_chat_selection_anchor (delta);
        }
      update_chat_bar (adj, FALSE);
      return;
    }
  gboolean streaming = app->busy && !app->compacting && !app->encoding;
  if (app->chat_stick.follow)
    {
      /* Ease downward growth during streaming; snap immediately on initial
         layout or when collapsing content shrinks the range. */
      if (streaming && app->scroller != NULL &&
          gtk_widget_get_mapped (app->scroller) &&
          stick_bottom (&app->chat_stick) > gtk_adjustment_get_value (adj))
        {
          stick_queue_smooth (&app->chat_stick);
        }
      else
        {
          stick_stop_smooth (&app->chat_stick);
          stick_scroll (&app->chat_stick);
        }
    }
  update_chat_bar (adj, !(streaming && app->chat_stick.follow));
}

void
on_value_changed (GtkAdjustment *adj)
{
  if (app == NULL || app->closing)
    return;
  if (!app->chat_stick.setting && app->preserve_scroll_on_prepend)
    stop_preserve_scroll ();
  update_chat_bar (adj, !app->chat_stick.setting);
  stick_on_value_changed (&app->chat_stick);
  if (!app->chat_stick.setting && !app->chat_stick.follow &&
      !app->preserve_scroll_on_prepend && app->rendered_from > 0 &&
      gtk_adjustment_get_value (adj) < 320.0)
    {
      queue_earlier_messages ();
    }
}

/* GTK multiplies macOS trackpad deltas by 2.5 and leaks compressed stop events
   through GtkEventControllerScroll. Handle vertical surface scroll directly
   with legacy controllers for moderated tracking and crisp decay. */

static void
surface_scroll_stop (SurfaceScroll *scroll)
{
  if (scroll->tick_id != 0)
    {
      gtk_widget_remove_tick_callback (scroll->widget, scroll->tick_id);
      scroll->tick_id = 0;
    }
}

static gboolean
surface_scroll_apply (SurfaceScroll *scroll,
                      gdouble        value)
{
  gdouble lower = gtk_adjustment_get_lower (scroll->adj);
  gdouble max = MAX (lower, gtk_adjustment_get_upper (scroll->adj) -
                                gtk_adjustment_get_page_size (scroll->adj));
  gdouble clamped = CLAMP (value, lower, max);
  scroll->applying = TRUE;
  gtk_adjustment_set_value (scroll->adj, clamped);
  scroll->applying = FALSE;
  return clamped == value;
}

gboolean
surface_scroll_step (SurfaceScroll *scroll,
                     gint64         now)
{
  gdouble elapsed = MAX (0.0, (now - scroll->decel_start) /
                                  (gdouble) G_USEC_PER_SEC);
  gdouble decay = exp (-SURFACE_SCROLL_FRICTION * elapsed);
  gdouble target = scroll->decel_origin +
                   (scroll->velocity / SURFACE_SCROLL_FRICTION) * (1.0 - decay);
  gboolean within = surface_scroll_apply (scroll, target);
  return within && fabs (scroll->velocity * decay) >=
                       SURFACE_SCROLL_STOP_VELOCITY;
}

static gboolean
surface_scroll_tick (GtkWidget     *widget G_GNUC_UNUSED,
                     GdkFrameClock *clock,
                     gpointer       data)
{
  SurfaceScroll *scroll = data;
  if (surface_scroll_step (scroll, gdk_frame_clock_get_frame_time (clock)))
    return G_SOURCE_CONTINUE;
  scroll->tick_id = 0;
  return G_SOURCE_REMOVE;
}

gboolean
surface_scroll_move (SurfaceScroll *scroll,
                     guint32        time,
                     gdouble        delta_y)
{
  gdouble lower = gtk_adjustment_get_lower (scroll->adj);
  if (gtk_adjustment_get_upper (scroll->adj) -
          gtk_adjustment_get_page_size (scroll->adj) <=
      lower)
    {
      return FALSE;
    }

  surface_scroll_stop (scroll);
  scroll->active = TRUE;
  gdouble step = delta_y * SURFACE_SCROLL_SCALE;
  if (scroll->last_time == 0 || time < scroll->last_time ||
      time - scroll->last_time > SURFACE_SCROLL_IDLE_MS ||
      (step > 0.0) != (scroll->velocity > 0.0))
    {
      scroll->velocity = step * (1000.0 / 16.0);
    }
  else
    {
      gdouble dt = CLAMP ((gdouble) (time - scroll->last_time), 8.0, 50.0);
      scroll->velocity = 0.5 * scroll->velocity + 0.5 * (step * 1000.0 / dt);
    }
  scroll->last_time = time;
  surface_scroll_apply (scroll, gtk_adjustment_get_value (scroll->adj) + step);
  return TRUE;
}

static void
surface_scroll_decelerate (SurfaceScroll *scroll,
                           guint32        stop_time)
{
  gboolean active = scroll->active;
  scroll->active = FALSE;
  if (!active ||
      (stop_time != 0 && stop_time >= scroll->last_time &&
       stop_time - scroll->last_time > SURFACE_SCROLL_IDLE_MS) ||
      fabs (scroll->velocity) < SURFACE_SCROLL_STOP_VELOCITY)
    {
      return;
    }

  gdouble lower = gtk_adjustment_get_lower (scroll->adj);
  gdouble max = MAX (lower, gtk_adjustment_get_upper (scroll->adj) -
                                gtk_adjustment_get_page_size (scroll->adj));
  gdouble origin = gtk_adjustment_get_value (scroll->adj);
  if (max <= lower || (scroll->velocity < 0.0 && origin <= lower) ||
      (scroll->velocity > 0.0 && origin >= max) ||
      !gtk_widget_get_mapped (scroll->widget))
    {
      return;
    }
  GdkFrameClock *clock = gtk_widget_get_frame_clock (scroll->widget);
  if (clock == NULL)
    return;

  surface_scroll_stop (scroll);
  scroll->decel_start = gdk_frame_clock_get_frame_time (clock);
  scroll->decel_origin = origin;
  scroll->tick_id = gtk_widget_add_tick_callback (
      scroll->widget, surface_scroll_tick, scroll, NULL);
}

static gboolean
on_surface_scroll_event (SurfaceScroll *scroll,
                         GdkEvent      *event,
                         gboolean       capture)
{
  GdkEventType type = gdk_event_get_event_type (event);
  if (type == GDK_BUTTON_PRESS)
    {
      if (capture)
        surface_scroll_stop (scroll);
      return GDK_EVENT_PROPAGATE;
    }
  if (type != GDK_SCROLL)
    return GDK_EVENT_PROPAGATE;
  if (gdk_scroll_event_get_direction (event) != GDK_SCROLL_SMOOTH ||
      gdk_scroll_event_get_unit (event) != GDK_SCROLL_UNIT_SURFACE ||
      (gdk_event_get_modifier_state (event) & GDK_SHIFT_MASK) != 0)
    {
      if (capture)
        scroll->active = FALSE;
      return GDK_EVENT_PROPAGATE;
    }

  gdouble dx = 0.0, dy = 0.0;
  gdk_scroll_event_get_deltas (event, &dx, &dy);
  gboolean is_stop = gdk_scroll_event_is_stop (event);
  guint32 time = gdk_event_get_time (event);

  if (capture)
    {
      if (!scroll->active)
        {
          if (is_stop && dx == 0.0 && dy == 0.0)
            surface_scroll_stop (scroll);
          return GDK_EVENT_PROPAGATE;
        }
      if (dy != 0.0)
        surface_scroll_move (scroll, time, dy);
      if (is_stop)
        surface_scroll_decelerate (scroll, time);
      return GDK_EVENT_STOP;
    }

  if (scroll->active || dy == 0.0)
    return GDK_EVENT_PROPAGATE;
  scroll->last_time = 0;
  scroll->velocity = 0.0;
  if (!surface_scroll_move (scroll, time, dy))
    return GDK_EVENT_PROPAGATE;
  if (is_stop)
    surface_scroll_decelerate (scroll, time);
  return GDK_EVENT_STOP;
}

static gboolean
on_surface_scroll_capture (GtkEventControllerLegacy *controller G_GNUC_UNUSED,
                           GdkEvent                 *event,
                           SurfaceScroll            *scroll)
{
  return on_surface_scroll_event (scroll, event, TRUE);
}

static gboolean
on_surface_scroll_bubble (GtkEventControllerLegacy *controller G_GNUC_UNUSED,
                          GdkEvent                 *event,
                          SurfaceScroll            *scroll)
{
  return on_surface_scroll_event (scroll, event, FALSE);
}

static void
on_surface_scroll_adj_changed (GtkAdjustment *adj G_GNUC_UNUSED,
                               SurfaceScroll *scroll)
{
  if (!scroll->applying)
    surface_scroll_stop (scroll);
}

static void
on_surface_scroll_unmap (GtkWidget     *widget G_GNUC_UNUSED,
                         SurfaceScroll *scroll)
{
  scroll->active = FALSE;
  surface_scroll_stop (scroll);
}

static void
surface_scroll_free (gpointer data)
{
  SurfaceScroll *scroll = data;
  g_clear_signal_handler (&scroll->value_changed_id, scroll->adj);
  g_clear_object (&scroll->adj);
  g_free (scroll);
}

void
attach_macos_surface_scroll (GtkScrolledWindow *scroller)
{
  if (!uses_macos_display ())
    return;
  GtkWidget *child = gtk_scrolled_window_get_child (scroller);
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (scroller);
  if (child == NULL || adj == NULL)
    return;

  SurfaceScroll *scroll = g_new0 (SurfaceScroll, 1);
  scroll->widget = child;
  scroll->adj = g_object_ref (adj);
  scroll->value_changed_id =
      g_signal_connect (adj, "value-changed",
                        G_CALLBACK (on_surface_scroll_adj_changed), scroll);
  g_signal_connect (child, "unmap", G_CALLBACK (on_surface_scroll_unmap),
                    scroll);

  GtkEventController *capture = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (capture, GTK_PHASE_CAPTURE);
  g_signal_connect (capture, "event", G_CALLBACK (on_surface_scroll_capture),
                    scroll);
  gtk_widget_add_controller (child, capture);

  GtkEventController *bubble = gtk_event_controller_legacy_new ();
  g_signal_connect (bubble, "event", G_CALLBACK (on_surface_scroll_bubble),
                    scroll);
  gtk_widget_add_controller (child, bubble);

  g_object_set_data_full (G_OBJECT (child), "macos-surface-scroll", scroll,
                          surface_scroll_free);
}

/* GTK's macOS backend reads live [NSEvent pressedMouseButtons] for motion
   events, so a drag or synthetic motion processed after physical release can
   lack the button mask and reset an active GtkGestureSingle before the queued
   release arrives. Drop those stale motion events until release or timeout. */

GdkModifierType
macos_click_button_mask (guint button)
{
  if (button >= 1 && button <= 5)
    return (GdkModifierType) (GDK_BUTTON1_MASK << (button - 1));
  return 0;
}

void
macos_click_guard_reset (MacosClickGuard *guard)
{
  guard->pressed_mask = 0;
  guard->dropped_since = 0;
}

gboolean
macos_click_guard_filter_motion (MacosClickGuard *guard,
                                 GdkModifierType  state,
                                 gint64           now)
{
  if (guard->pressed_mask == 0)
    return GDK_EVENT_PROPAGATE;
  if ((state & guard->pressed_mask) == guard->pressed_mask)
    {
      guard->dropped_since = 0;
      return GDK_EVENT_PROPAGATE;
    }
  if (guard->dropped_since == 0)
    {
      guard->dropped_since = now;
      return GDK_EVENT_STOP;
    }
  if (now - guard->dropped_since < MACOS_CLICK_GUARD_GRACE_US)
    return GDK_EVENT_STOP;

  /* Re-sync with hardware state if the matching release never arrived. */
  guard->pressed_mask &= state;
  guard->dropped_since = 0;
  return GDK_EVENT_PROPAGATE;
}

static gboolean
on_macos_click_guard_event (GtkEventControllerLegacy *controller G_GNUC_UNUSED,
                            GdkEvent                 *event,
                            MacosClickGuard          *guard)
{
  GdkEventType type = gdk_event_get_event_type (event);
  if (type == GDK_BUTTON_PRESS)
    {
      guard->pressed_mask |=
          macos_click_button_mask (gdk_button_event_get_button (event));
      guard->dropped_since = 0;
      return GDK_EVENT_PROPAGATE;
    }
  if (type == GDK_BUTTON_RELEASE)
    {
      guard->pressed_mask &=
          ~macos_click_button_mask (gdk_button_event_get_button (event));
      guard->dropped_since = 0;
      return GDK_EVENT_PROPAGATE;
    }
  if (type == GDK_GRAB_BROKEN ||
      (type == GDK_FOCUS_CHANGE && !gdk_focus_event_get_in (event)))
    {
      macos_click_guard_reset (guard);
      return GDK_EVENT_PROPAGATE;
    }
  if (type == GDK_MOTION_NOTIFY)
    {
      if (guard->pressed_mask == 0)
        return GDK_EVENT_PROPAGATE;
      return macos_click_guard_filter_motion (
          guard, gdk_event_get_modifier_state (event),
          g_get_monotonic_time ());
    }
  return GDK_EVENT_PROPAGATE;
}

static void
on_macos_click_guard_unmap (GtkWidget       *widget G_GNUC_UNUSED,
                            MacosClickGuard *guard)
{
  macos_click_guard_reset (guard);
}

static void
on_macos_click_guard_active (GObject         *window,
                             GParamSpec      *pspec G_GNUC_UNUSED,
                             MacosClickGuard *guard)
{
  if (!gtk_window_is_active (GTK_WINDOW (window)))
    macos_click_guard_reset (guard);
}

void
attach_macos_click_guard (GtkWidget *widget)
{
  if (!uses_macos_display () || widget == NULL)
    return;

  MacosClickGuard *guard = g_new0 (MacosClickGuard, 1);
  GtkEventController *controller = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_static_name (controller, "gchat-macos-click-guard");
  gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
  gtk_event_controller_set_propagation_limit (controller, GTK_LIMIT_NONE);
  g_signal_connect (controller, "event",
                    G_CALLBACK (on_macos_click_guard_event), guard);
  gtk_widget_add_controller (widget, controller);

  g_signal_connect (widget, "unmap", G_CALLBACK (on_macos_click_guard_unmap),
                    guard);
  if (GTK_IS_WINDOW (widget))
    {
      g_signal_connect (widget, "notify::is-active",
                        G_CALLBACK (on_macos_click_guard_active), guard);
    }

  g_object_set_data_full (G_OBJECT (widget), "macos-click-guard", guard,
                          g_free);
}

static gboolean
is_selectable_chat_widget (GtkWidget *widget)
{
  if (GTK_IS_TEXT_VIEW (widget))
    {
      return gtk_text_buffer_get_char_count (
                 gtk_text_view_get_buffer (GTK_TEXT_VIEW (widget))) > 0;
    }
  if (GTK_IS_LABEL (widget) && gtk_label_get_selectable (GTK_LABEL (widget)))
    return *gtk_label_get_text (GTK_LABEL (widget)) != '\0';
  return FALSE;
}

static gboolean
widget_visible_in (GtkWidget *widget,
                   GtkWidget *ancestor)
{
  for (GtkWidget *w = widget; w != NULL; w = gtk_widget_get_parent (w))
    {
      if (!gtk_widget_get_visible (w))
        return FALSE;
      if (w == ancestor)
        return TRUE;
    }
  return FALSE;
}

static gboolean
selectable_widget_bounds (GtkWidget       *widget,
                          GtkWidget       *content,
                          graphene_rect_t *bounds)
{
  if (!widget_visible_in (widget, content) ||
      !gtk_widget_compute_bounds (widget, content, bounds))
    {
      return FALSE;
    }

  for (GtkWidget *parent = gtk_widget_get_parent (widget);
       parent != NULL && parent != content;
       parent = gtk_widget_get_parent (parent))
    {
      if (!GTK_IS_SCROLLED_WINDOW (parent))
        continue;
      graphene_rect_t clip;
      if (!gtk_widget_compute_bounds (parent, content, &clip) ||
          !graphene_rect_intersection (bounds, &clip, bounds))
        {
          return FALSE;
        }
    }

  return bounds->size.width > 0 && bounds->size.height > 0;
}

void
clear_widget_selection (GtkWidget *widget)
{
  if (GTK_IS_TEXT_VIEW (widget))
    {
      GtkTextBuffer *buffer =
          gtk_text_view_get_buffer (GTK_TEXT_VIEW (widget));
      GtkTextIter iter;
      if (gtk_text_buffer_get_selection_bounds (buffer, &iter, NULL))
        gtk_text_buffer_place_cursor (buffer, &iter);
    }
  else if (GTK_IS_LABEL (widget) &&
           gtk_label_get_selectable (GTK_LABEL (widget)))
    {
      if (gtk_label_get_selection_bounds (GTK_LABEL (widget), NULL, NULL))
        gtk_label_select_region (GTK_LABEL (widget), 0, 0);
    }
}

static void
clear_chat_selections (GtkWidget *root)
{
  clear_widget_selection (root);
  for (GtkWidget *child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      clear_chat_selections (child);
    }
}

/* Allow starting text selection by dragging from blank margins and gaps
   around chat messages, without intercepting clicks on interactive controls. */

typedef struct
{
  GtkWidget      *widget; /* Owned while cached in a target array. */
  graphene_rect_t bounds;
} SelectableTarget;

static void
selectable_target_clear (gpointer data)
{
  SelectableTarget *target = data;
  g_clear_object (&target->widget);
}

static GArray *
selectable_targets_new (void)
{
  GArray *targets = g_array_new (FALSE, FALSE, sizeof (SelectableTarget));
  g_array_set_clear_func (targets, selectable_target_clear);
  return targets;
}

static void
collect_selectable_targets (GtkWidget *root,
                            GtkWidget *content,
                            GArray    *targets)
{
  if (!gtk_widget_get_visible (root))
    return;

  if (is_selectable_chat_widget (root))
    {
      graphene_rect_t bounds;
      if (selectable_widget_bounds (root, content, &bounds))
        {
          SelectableTarget item = { g_object_ref (root), bounds };
          g_array_append_val (targets, item);
        }
      return;
    }

  for (GtkWidget *child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      collect_selectable_targets (child, content, targets);
    }
}

static float
rect_horizontal_distance (const graphene_rect_t *rect,
                          float                  x)
{
  if (x < rect->origin.x)
    return rect->origin.x - x;
  float right = rect->origin.x + rect->size.width;
  if (x > right)
    return x - right;
  return 0.0f;
}

static GtkWidget *
find_target_at_y (GtkWidget              *messages,
                  GtkWidget              *content,
                  const graphene_point_t *point)
{
  g_autoptr (GArray) targets = selectable_targets_new ();
  collect_selectable_targets (messages, content, targets);

  GtkWidget *best = NULL;
  float best_dx = G_MAXFLOAT;
  for (guint i = 0; i < targets->len; i++)
    {
      const SelectableTarget *t = &g_array_index (targets, SelectableTarget, i);
      float top = t->bounds.origin.y;
      float bottom = top + t->bounds.size.height;
      if (point->y < top || point->y > bottom)
        continue;
      float dx = rect_horizontal_distance (&t->bounds, point->x);
      if (best == NULL || dx < best_dx)
        {
          best = t->widget;
          best_dx = dx;
        }
    }
  return best;
}

static GtkWidget *
find_target_for_gap_drag (GtkWidget              *messages,
                          const GArray           *targets,
                          const graphene_point_t *anchor,
                          const graphene_point_t *current)
{
  if (current->y == anchor->y || targets == NULL)
    return NULL;

  gboolean downward = current->y > anchor->y;
  gboolean found = FALSE;
  float best_edge = downward ? G_MAXFLOAT : -G_MAXFLOAT;
  for (guint i = 0; i < targets->len; i++)
    {
      const SelectableTarget *t = &g_array_index (targets, SelectableTarget, i);
      if (!widget_visible_in (t->widget, messages))
        continue;
      float top = t->bounds.origin.y;
      float bottom = top + t->bounds.size.height;
      if (downward)
        {
          if (top >= anchor->y && top <= current->y &&
              (!found || top < best_edge))
            {
              best_edge = top;
              found = TRUE;
            }
        }
      else
        {
          if (bottom <= anchor->y && bottom >= current->y &&
              (!found || bottom > best_edge))
            {
              best_edge = bottom;
              found = TRUE;
            }
        }
    }
  if (!found)
    return NULL;

  GtkWidget *best = NULL;
  float best_dx = G_MAXFLOAT;
  for (guint i = 0; i < targets->len; i++)
    {
      const SelectableTarget *t = &g_array_index (targets, SelectableTarget, i);
      if (!widget_visible_in (t->widget, messages))
        continue;
      float top = t->bounds.origin.y;
      float bottom = top + t->bounds.size.height;
      if (downward)
        {
          if (top < anchor->y || top > current->y || top > best_edge + 1.0f)
            continue;
        }
      else
        {
          if (bottom > anchor->y || bottom < current->y ||
              bottom < best_edge - 1.0f)
            {
              continue;
            }
        }
      float dx = rect_horizontal_distance (&t->bounds, current->x);
      if (best == NULL || dx < best_dx)
        {
          best = t->widget;
          best_dx = dx;
        }
    }
  return best;
}

static int
text_view_line_gap (GtkTextView       *view,
                    const GtkTextIter *line_start)
{
  int gap = gtk_text_view_get_pixels_below_lines (view);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (line_start);
  for (GSList *it = tags; it != NULL; it = it->next)
    {
      gboolean set = FALSE;
      int pixels = 0;
      g_object_get (it->data, "pixels-below-lines-set", &set,
                    "pixels-below-lines", &pixels, NULL);
      if (set)
        gap = pixels;
    }
  return gap;
}

static void
text_view_iter_at_point (GtkTextView            *view,
                         GtkWidget              *content,
                         const graphene_point_t *doc_pt,
                         GtkTextIter            *iter)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  graphene_rect_t bounds;
  if (!gtk_widget_compute_bounds (GTK_WIDGET (view), content, &bounds))
    {
      gtk_text_buffer_get_start_iter (buffer, iter);
      return;
    }

  if (doc_pt->y < bounds.origin.y)
    {
      gtk_text_buffer_get_start_iter (buffer, iter);
      return;
    }
  if (doc_pt->y >= bounds.origin.y + bounds.size.height)
    {
      gtk_text_buffer_get_end_iter (buffer, iter);
      return;
    }

  graphene_point_t local;
  if (!gtk_widget_compute_point (content, GTK_WIDGET (view), doc_pt, &local))
    {
      gtk_text_buffer_get_start_iter (buffer, iter);
      return;
    }

  int width = gtk_widget_get_width (GTK_WIDGET (view));
  int local_x = CLAMP ((int) local.x, 0, width);
  int bx, by;
  gtk_text_view_window_to_buffer_coords (view, GTK_TEXT_WINDOW_WIDGET, local_x,
                                         (int) local.y, &bx, &by);
  gtk_text_view_get_iter_at_location (view, iter, bx, by);

  /* In the left margin, GTK maps pixels-below-lines gaps to the line end;
     advance to the next line start instead. */
  if (local.x <= 0)
    {
      GtkTextIter line_start = *iter;
      gtk_text_iter_set_line_offset (&line_start, 0);
      int gap = text_view_line_gap (view, &line_start);
      if (gap > 0)
        {
          int line_y = 0, line_height = 0;
          gtk_text_view_get_line_yrange (view, &line_start, &line_y,
                                         &line_height);
          if (by >= line_y + line_height - gap)
            gtk_text_iter_forward_line (iter);
        }
    }
}

static int
label_offset_at_point (GtkLabel               *label,
                       GtkWidget              *content,
                       const graphene_point_t *doc_pt)
{
  const gchar *text = gtk_label_get_text (label);
  int len = (int) g_utf8_strlen (text, -1);
  graphene_rect_t bounds;
  if (!gtk_widget_compute_bounds (GTK_WIDGET (label), content, &bounds))
    return 0;

  if (doc_pt->y < bounds.origin.y)
    return 0;
  if (doc_pt->y >= bounds.origin.y + bounds.size.height)
    return len;

  graphene_point_t local;
  if (!gtk_widget_compute_point (content, GTK_WIDGET (label), doc_pt, &local))
    return 0;

  int lx = 0, ly = 0;
  gtk_label_get_layout_offsets (label, &lx, &ly);
  PangoLayout *layout = gtk_label_get_layout (label);
  int index = 0, trailing = 0;
  pango_layout_xy_to_index (layout, (int) ((local.x - lx) * PANGO_SCALE),
                            (int) ((local.y - ly) * PANGO_SCALE), &index,
                            &trailing);
  int offset = (int) g_utf8_pointer_to_offset (text, text + index) + trailing;
  return CLAMP (offset, 0, len);
}

static void
apply_widget_selection (GtkWidget              *widget,
                        GtkWidget              *content,
                        const graphene_point_t *anchor_pt,
                        const graphene_point_t *cursor_pt,
                        gboolean                extending)
{
  if (GTK_IS_TEXT_VIEW (widget))
    {
      GtkTextView *view = GTK_TEXT_VIEW (widget);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
      GtkTextIter cursor;
      text_view_iter_at_point (view, content, cursor_pt, &cursor);

      if (extending)
        {
          if (!gtk_widget_has_focus (widget))
            gtk_widget_grab_focus (widget);
          gtk_text_buffer_move_mark (buffer,
                                     gtk_text_buffer_get_insert (buffer),
                                     &cursor);
          return;
        }

      GtkTextIter anchor;
      text_view_iter_at_point (view, content, anchor_pt, &anchor);
      if (!gtk_text_iter_equal (&anchor, &cursor))
        {
          if (!gtk_widget_has_focus (widget))
            gtk_widget_grab_focus (widget);
          gtk_text_buffer_select_range (buffer, &cursor, &anchor);
        }
      else if (gtk_text_buffer_get_has_selection (buffer))
        {
          gtk_text_buffer_place_cursor (buffer, &cursor);
        }
      return;
    }

  if (GTK_IS_LABEL (widget) && gtk_label_get_selectable (GTK_LABEL (widget)))
    {
      GtkLabel *label = GTK_LABEL (widget);
      int anchor = label_offset_at_point (label, content, anchor_pt);
      int cursor = label_offset_at_point (label, content, cursor_pt);
      if (anchor != cursor)
        {
          /* Focusing a selectable label selects all text; grab focus first. */
          if (!gtk_widget_has_focus (widget))
            gtk_widget_grab_focus (widget);
          gtk_label_select_region (label, anchor, cursor);
        }
      else if (gtk_label_get_selection_bounds (label, NULL, NULL))
        {
          gtk_label_select_region (label, cursor, cursor);
        }
    }
}

static void
chat_selection_stop_scroll (ChatSelection *state)
{
  if (state->scroll_tick != 0)
    {
      gtk_widget_remove_tick_callback (state->viewport, state->scroll_tick);
      state->scroll_tick = 0;
    }
}

void
chat_selection_reset (ChatSelection *state)
{
  chat_selection_stop_scroll (state);
  state->active = FALSE;
  state->dragged = FALSE;
  state->target_locked = FALSE;
  state->extending = FALSE;
  g_weak_ref_set (&state->target, NULL);
  g_clear_pointer (&state->gap_targets, g_array_unref);
}

static void
chat_selection_update_doc (ChatSelection          *state,
                           const graphene_point_t *current)
{
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (state->viewport));
  if (content == NULL)
    return;

  g_autoptr (GtkWidget) previous = g_weak_ref_get (&state->target);
  GtkWidget *target = previous;
  if (target != NULL &&
      (!widget_visible_in (target, state->messages) ||
       !is_selectable_chat_widget (target)))
    {
      g_weak_ref_set (&state->target, NULL);
      target = NULL;
      if (!state->extending)
        state->target_locked = FALSE;
    }

  if (!state->target_locked)
    {
      /* Streaming updates can add, remove, or resize bubbles every frame. */
      if (app != NULL && app->busy)
        g_clear_pointer (&state->gap_targets, g_array_unref);
      if (state->gap_targets == NULL)
        {
          state->gap_targets = selectable_targets_new ();
          collect_selectable_targets (state->messages, content,
                                      state->gap_targets);
        }
      GtkWidget *picked = find_target_for_gap_drag (
          state->messages, state->gap_targets, &state->anchor, current);
      if (picked != target)
        {
          if (target != NULL)
            clear_widget_selection (target);
          g_weak_ref_set (&state->target, picked);
          target = picked;
        }
    }

  if (target == NULL)
    return;

  apply_widget_selection (target, content, &state->anchor, current,
                          state->extending);
}

gboolean
chat_selection_scroll (ChatSelection *state,
                       double         distance)
{
  GtkWidget *viewport = state->viewport;
  int height = gtk_widget_get_height (viewport);
  if (state->pointer.y >= 0 && state->pointer.y < height)
    return FALSE;

  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  if (content == NULL)
    return FALSE;

  gboolean above = state->pointer.y < 0;
  double remaining = distance;
  g_autoptr (GtkWidget) target = g_weak_ref_get (&state->target);
  if (target != NULL && widget_visible_in (target, state->messages))
    {
      graphene_rect_t bounds;
      if (!gtk_widget_compute_bounds (target, viewport, &bounds))
        return FALSE;
      remaining = above ? -bounds.origin.y
                        : bounds.origin.y + bounds.size.height - height;
      /* Leave a small margin beyond the text block. */
      remaining += 48;
      if (remaining <= 0)
        return FALSE;
    }

  GtkAdjustment *adj =
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (viewport));
  double old = gtk_adjustment_get_value (adj);
  double delta = MIN (distance, remaining) * (above ? -1 : 1);
  gtk_adjustment_set_value (adj, old + delta);
  delta = gtk_adjustment_get_value (adj) - old;
  if (delta == 0)
    return FALSE;

  /* The viewport applies the new offset on its next allocation. */
  graphene_point_t current;
  if (!gtk_widget_compute_point (viewport, content, &state->pointer, &current))
    return FALSE;
  current.y += (float) delta;
  chat_selection_update_doc (state, &current);
  return TRUE;
}

static gboolean
chat_selection_scroll_tick (GtkWidget     *widget G_GNUC_UNUSED,
                            GdkFrameClock *clock,
                            gpointer       data)
{
  ChatSelection *state = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  gint64 elapsed = MIN (now - state->scroll_time, 50 * G_TIME_SPAN_MILLISECOND);
  double distance = elapsed * (600.0 / G_USEC_PER_SEC);
  state->scroll_time = now;
  if (state->active && (distance == 0 || chat_selection_scroll (state,
                                                                distance)))
    {
      return G_SOURCE_CONTINUE;
    }

  state->scroll_tick = 0;
  return G_SOURCE_REMOVE;
}

gboolean
widget_blocks_blank_selection (GtkWidget *picked,
                               GtkWidget *viewport)
{
  for (GtkWidget *w = picked; w != NULL && w != viewport;
       w = gtk_widget_get_parent (w))
    {
      if (GTK_IS_TEXT_VIEW (w) || GTK_IS_BUTTON (w) || GTK_IS_SCROLLBAR (w) ||
          GTK_IS_EDITABLE (w))
        {
          return TRUE;
        }
      if (GTK_IS_LABEL (w) &&
          (gtk_label_get_selectable (GTK_LABEL (w)) ||
           gtk_label_get_current_uri (GTK_LABEL (w)) != NULL))
        {
          return TRUE;
        }
    }
  return FALSE;
}

static gboolean
pick_blocks_blank_selection (GtkWidget *viewport,
                             double     x,
                             double     y)
{
  GtkWidget *picked = gtk_widget_pick (viewport, x, y, GTK_PICK_DEFAULT);
  return widget_blocks_blank_selection (picked, viewport);
}

gboolean
chat_selection_begin (ChatSelection  *state,
                      double          start_x,
                      double          start_y,
                      GdkModifierType modifiers)
{
  chat_selection_reset (state);

  GtkWidget *viewport = state->viewport;
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  if (content == NULL ||
      pick_blocks_blank_selection (viewport, start_x, start_y))
    {
      return FALSE;
    }

  graphene_point_t vp_point =
      GRAPHENE_POINT_INIT ((float) start_x, (float) start_y);
  graphene_point_t doc_point;
  if (!gtk_widget_compute_point (viewport, content, &vp_point, &doc_point))
    return FALSE;

  state->active = TRUE;
  state->anchor = doc_point;
  state->pointer = vp_point;

  if ((modifiers & GDK_SHIFT_MASK) != 0)
    {
      GtkRoot *root = gtk_widget_get_root (viewport);
      GtkWidget *focus = GTK_IS_WINDOW (root)
                             ? gtk_window_get_focus (GTK_WINDOW (root))
                             : NULL;
      if (focus != NULL && GTK_IS_TEXT_VIEW (focus) &&
          widget_visible_in (focus, state->messages) &&
          is_selectable_chat_widget (focus))
        {
          state->extending = TRUE;
          state->target_locked = TRUE;
          g_weak_ref_set (&state->target, focus);
          apply_widget_selection (focus, content, &state->anchor,
                                  &state->anchor, TRUE);
          return TRUE;
        }
    }

  clear_chat_selections (state->messages);
  GtkWidget *target = find_target_at_y (state->messages, content, &doc_point);
  if (target != NULL)
    {
      g_weak_ref_set (&state->target, target);
      state->target_locked = TRUE;
    }
  return TRUE;
}

void
chat_selection_update (ChatSelection *state,
                       double         x,
                       double         y)
{
  if (!state->active)
    return;

  GtkWidget *viewport = state->viewport;
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  if (content == NULL)
    return;

  state->pointer = GRAPHENE_POINT_INIT ((float) x, (float) y);
  graphene_point_t current;
  if (gtk_widget_compute_point (viewport, content, &state->pointer, &current))
    chat_selection_update_doc (state, &current);

  int height = gtk_widget_get_height (viewport);
  if (state->pointer.y < 0 || state->pointer.y >= height)
    {
      if (state->scroll_tick == 0)
        {
          GdkFrameClock *clock = gtk_widget_get_frame_clock (viewport);
          if (clock != NULL)
            {
              state->scroll_time = gdk_frame_clock_get_frame_time (clock);
              state->scroll_tick = gtk_widget_add_tick_callback (
                  viewport, chat_selection_scroll_tick, state, NULL);
            }
        }
    }
  else
    {
      chat_selection_stop_scroll (state);
    }
}

static void
on_chat_drag_begin (GtkGestureDrag *gesture,
                    double          start_x,
                    double          start_y,
                    ChatSelection  *state)
{
  GdkEvent *event =
      gtk_event_controller_get_current_event (GTK_EVENT_CONTROLLER (gesture));
  GdkDevice *device = event != NULL ? gdk_event_get_device (event) : NULL;
  if (event != NULL &&
      (gdk_event_triggers_context_menu (event) ||
       (device != NULL &&
        gdk_device_get_source (device) == GDK_SOURCE_TOUCHSCREEN)))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }

  GdkModifierType modifiers =
      event != NULL ? gdk_event_get_modifier_state (event) : 0;
  if (!chat_selection_begin (state, start_x, start_y, modifiers))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }

  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

void
chat_selection_drag_update (ChatSelection *state,
                            double         start_x,
                            double         start_y,
                            double         offset_x,
                            double         offset_y)
{
  if (!state->active)
    return;
  if (!state->dragged && !state->extending &&
      !gtk_drag_check_threshold (state->viewport, 0, 0, (int) round (offset_x),
                                 (int) round (offset_y)))
    {
      return;
    }
  state->dragged = TRUE;
  chat_selection_update (state, start_x + offset_x, start_y + offset_y);
}

static void
on_chat_drag_update (GtkGestureDrag *gesture,
                     double          offset_x,
                     double          offset_y,
                     ChatSelection  *state)
{
  double start_x = 0.0, start_y = 0.0;
  if (!gtk_gesture_drag_get_start_point (gesture, &start_x, &start_y))
    return;
  chat_selection_drag_update (state, start_x, start_y, offset_x, offset_y);
}

static void
on_chat_drag_end (GtkGestureDrag *gesture G_GNUC_UNUSED,
                  double          offset_x G_GNUC_UNUSED,
                  double          offset_y G_GNUC_UNUSED,
                  ChatSelection  *state)
{
  chat_selection_reset (state);
}

static void
on_chat_drag_cancel (GtkGesture       *gesture G_GNUC_UNUSED,
                     GdkEventSequence *sequence G_GNUC_UNUSED,
                     ChatSelection    *state)
{
  chat_selection_reset (state);
}

static void
on_chat_selection_unmap (GtkWidget     *widget G_GNUC_UNUSED,
                         ChatSelection *state)
{
  chat_selection_reset (state);
}

static void
chat_selection_free (gpointer data)
{
  ChatSelection *state = data;
  g_clear_pointer (&state->gap_targets, g_array_unref);
  g_weak_ref_clear (&state->target);
  g_free (state);
}

void
attach_chat_blank_selection (GtkWidget *viewport,
                             GtkWidget *messages)
{
  ChatSelection *state = g_new0 (ChatSelection, 1);
  state->viewport = viewport;
  state->messages = messages;
  g_weak_ref_init (&state->target, NULL);

  g_signal_connect (viewport, "unmap", G_CALLBACK (on_chat_selection_unmap),
                    state);

  GtkGesture *drag = gtk_gesture_drag_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag), GDK_BUTTON_PRIMARY);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_chat_drag_begin), state);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_chat_drag_update),
                    state);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_chat_drag_end), state);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_chat_drag_cancel), state);
  gtk_widget_add_controller (viewport, GTK_EVENT_CONTROLLER (drag));

  g_object_set_data_full (G_OBJECT (viewport), "chat-blank-selection", state,
                          chat_selection_free);
}

void
invalidate_chat_gap_targets (void)
{
  if (app == NULL || app->scroller == NULL)
    return;
  GtkWidget *viewport =
      gtk_scrolled_window_get_child (GTK_SCROLLED_WINDOW (app->scroller));
  if (viewport == NULL)
    return;
  ChatSelection *state =
      g_object_get_data (G_OBJECT (viewport), "chat-blank-selection");
  if (state != NULL)
    g_clear_pointer (&state->gap_targets, g_array_unref);
}

void
on_chat_focus_changed (GtkWindow  *window,
                       GParamSpec *pspec G_GNUC_UNUSED,
                       GtkWidget  *viewport)
{
  GtkWidget *focus = gtk_window_get_focus (window);
  if (focus == NULL || !gtk_widget_is_ancestor (focus, viewport) ||
      gtk_widget_get_native (focus) != gtk_widget_get_native (viewport))
    {
      return;
    }

  /* Keep visible text stationary while GTK starts selecting at the pointer. */
  graphene_rect_t bounds;
  if ((GTK_IS_TEXT_VIEW (focus) ||
       (GTK_IS_LABEL (focus) &&
        gtk_label_get_selectable (GTK_LABEL (focus)))) &&
      gtk_widget_compute_bounds (focus, viewport, &bounds) &&
      bounds.origin.y < gtk_widget_get_height (viewport) &&
      bounds.origin.y + bounds.size.height > 0)
    {
      return;
    }

  gtk_viewport_scroll_to (GTK_VIEWPORT (viewport), focus, NULL);
}

/* The card grows with its content and scrolls internally at the limit.
   Return TRUE when the requested height changed. */
gboolean
fit_input_height (void)
{
  int target = INPUT_MIN_HEIGHT;
  if (gtk_text_buffer_get_char_count (
          gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input))) > 0)
    {
      /* The text area has 14px margins on both sides; measure the real usable
         width, or the line count is underestimated. */
      int width = gtk_widget_get_width (app->input_frame) - 28;
      if (width <= 0)
        return FALSE;

      int min = 0, natural = 0;
      gtk_widget_measure (app->input, GTK_ORIENTATION_VERTICAL, width, &min,
                          &natural, NULL, NULL);
      /* The result of gtk_widget_measure already includes the margins of the
         text view (14px top, 42px bottom), so add only 4px for rounding, not
         the margins again. */
      target = CLAMP (natural + 4, INPUT_MIN_HEIGHT, INPUT_MAX_HEIGHT);
    }

  if (app->input_height_request == target)
    return FALSE;
  app->input_height_request = target;
  gtk_widget_set_size_request (app->input_frame, -1, target);
  return TRUE;
}

void
update_send_state (void)
{
  gboolean has_text = gtk_text_buffer_get_char_count (gtk_text_view_get_buffer (
                          GTK_TEXT_VIEW (app->input))) > 0;
  gboolean has_images = app->chat != NULL && *current_images () != NULL;
  gtk_widget_set_sensitive (app->send, app->busy || has_text || has_images);
  /* The buffer is empty during composition, and the placeholder would
     collapse with the preedit text. */
  if (app->placeholder != NULL)
    gtk_widget_set_visible (app->placeholder, !has_text && !app->preedit);
}

/* With the EXTERNAL policy, GtkScrolledWindow sometimes does not update
   page-size: the computed max is larger than the real one, so the view scrolls
   past the end (blank space below, or a list that does not scroll further).
   After a geometry change, correct it over several frames and pull the
   page-size of both scrolled areas back to the real visible height. */
static void
clamp_adjustment (GtkAdjustment *adj)
{
  gdouble max =
      gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);
  if (max > 0 && gtk_adjustment_get_value (adj) > max)
    gtk_adjustment_set_value (adj, max);
}

static void
sync_one_scroller (GtkScrolledWindow *scroller,
                   int                viewport)
{
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (scroller);
  if (viewport <= 0 ||
      ABS (gtk_adjustment_get_page_size (adj) - viewport) < 0.5)
    {
      return;
    }
  gtk_adjustment_set_page_size (adj, viewport);
  clamp_adjustment (adj);
}

/* Correct page-size and invalidate the whole message area subtree once: a
   taller input box changes the message area height, but the measure caches of
   the text views inside do not invalidate by themselves. The last message then
   stays measured at its old size, which shows as missing content and a bottom
   that cannot be reached, until the next input triggers a new layout. */
static void
sync_geometry_now (void)
{
  if (app == NULL || app->closing || app->input_frame == NULL ||
      app->scroller == NULL)
    {
      return;
    }

  app->input_stick.setting = TRUE;
  sync_one_scroller (GTK_SCROLLED_WINDOW (app->input_frame),
                     gtk_widget_get_height (app->input));
  app->input_stick.setting = FALSE;

  app->chat_stick.setting = TRUE;
  sync_one_scroller (GTK_SCROLLED_WINDOW (app->scroller),
                     gtk_widget_get_height (app->scroller));
  app->chat_stick.setting = FALSE;

  for (GtkWidget *msg = gtk_widget_get_first_child (app->messages); msg != NULL;
       msg = gtk_widget_get_next_sibling (msg))
    {
      gtk_widget_queue_resize (msg);
    }
  gtk_widget_queue_resize (GTK_WIDGET (app->messages));
  gtk_widget_queue_draw (app->scroller);
}

static gboolean
geometry_sync_tick (GtkWidget     *widget G_GNUC_UNUSED,
                    GdkFrameClock *clock G_GNUC_UNUSED,
                    gpointer       data G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    {
      if (app != NULL)
        app->sync_tick = app->sync_frames_left = 0;
      return G_SOURCE_REMOVE;
    }
  sync_geometry_now ();

  if (--app->sync_frames_left)
    return G_SOURCE_CONTINUE;
  app->sync_tick = 0;
  return G_SOURCE_REMOVE;
}

static gboolean
geometry_sync_retry_cb (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->sync_retry_timer = 0;
  if (!app->closing)
    sync_geometry_now ();
  return G_SOURCE_REMOVE;
}

void
schedule_geometry_sync (void)
{
  if (app == NULL || app->closing)
    return;
  /* Keep a delayed fallback pass in case GTK finishes laying out after the
     three immediate frame ticks. */
  if (app->sync_retry_timer)
    g_source_remove (app->sync_retry_timer);
  app->sync_retry_timer = g_timeout_add (250, geometry_sync_retry_cb, NULL);

  if (app->sync_frames_left)
    return;
  app->sync_frames_left = 3;
  app->sync_tick =
      gtk_widget_add_tick_callback (app->input, geometry_sync_tick, NULL, NULL);
}

static gboolean
fit_input_height_retry (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->fit_retry_timer = 0;
  if (!app->closing && fit_input_height ())
    schedule_geometry_sync ();
  return G_SOURCE_REMOVE;
}

/* After a multi-line paste, the text view layout updates only on the next
   frame. Measuring at once returns the old height, so measure from an idle
   callback. */
static gboolean
fit_input_height_idle (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL)
    return G_SOURCE_REMOVE;
  app->fit_source = 0;
  if (app->closing)
    return G_SOURCE_REMOVE;
  if (fit_input_height ())
    schedule_geometry_sync ();
  /* A paste inserts a whole block, so this frame may still measure the old
     height; measure again after the layout settles. */
  if (app->fit_retry_timer)
    g_source_remove (app->fit_retry_timer);
  app->fit_retry_timer = g_timeout_add (120, fit_input_height_retry, NULL);
  return G_SOURCE_REMOVE;
}

void
refresh_input (gboolean reuse_context)
{
  if (app == NULL || app->closing)
    return;
  update_send_state ();
  update_context_display (reuse_context);
  if (!app->fit_source)
    app->fit_source = g_idle_add (fit_input_height_idle, NULL);
}
