/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "md-private.h"

#include <math.h>

/* Allow eight full-width glyphs at the default 14px size plus cell margins. */
#define TABLE_MIN_COL_WIDTH 136
#define MAX_QUOTE_BARS 8

typedef struct
{
  int      depth;
  gboolean pushed_scope;
} LiQuote;

static void
escape_into (GString     *out,
             const gchar *s,
             gsize        n)
{
  for (gsize i = 0; i < n; i++)
    {
      switch (s[i])
        {
        case '&':
          g_string_append (out, "&amp;");
          break;
        case '<':
          g_string_append (out, "&lt;");
          break;
        case '>':
          g_string_append (out, "&gt;");
          break;
        default:
          g_string_append_c (out, s[i]);
        }
    }
}

/* md4c hands entities over as they are; output an unknown one literally. */
static const struct
{
  const gchar *name;
  const gchar *utf8;
} ENTITIES[] = {
  { "amp", "&" },    { "lt", "<" },     { "gt", ">" },
  { "quot", "\"" },  { "apos", "'" },   { "nbsp", "\xc2\xa0" },
  { "hellip", "…" }, { "mdash", "—" },  { "ndash", "–" },
  { "laquo", "«" },  { "raquo", "»" },  { "times", "×" },
  { "divide", "÷" }, { "middot", "·" }, { "deg", "°" },
  { "plusmn", "±" }, { "ldquo", "“" },  { "rdquo", "”" },
  { "lsquo", "‘" },  { "rsquo", "’" },  { "bull", "•" },
  { "copy", "©" },   { "reg", "®" },    { "trade", "™" },
  { "dagger", "†" }, { "check", "✓" },
};

static void
entity_text (GString     *out,
             const gchar *s,
             gsize        n)
{
  if (n > 3 && s[0] == '&' && s[n - 1] == ';')
    {
      g_autofree gchar *body = g_strndup (s + 1, n - 2);
      guint32 codepoint = 0;
      if (body[0] == '#')
        {
          if (body[1] == 'x' || body[1] == 'X')
            codepoint = (guint32) g_ascii_strtoull (body + 2, NULL, 16);
          else
            codepoint = (guint32) g_ascii_strtoull (body + 1, NULL, 10);
        }
      if (codepoint && g_unichar_validate (codepoint))
        {
          gchar utf8[8];
          gint len = g_unichar_to_utf8 (codepoint, utf8);
          g_string_append_len (out, utf8, len);
          return;
        }
      if (body[0] == '#')
        {
          g_string_append (out, "\xef\xbf\xbd");
          return;
        }
      for (guint i = 0; i < G_N_ELEMENTS (ENTITIES); i++)
        {
          if (g_str_equal (body, ENTITIES[i].name))
            {
              g_string_append (out, ENTITIES[i].utf8);
              return;
            }
        }
    }
  g_string_append_len (out, s, (gssize) n);
}

static gchar *
attribute_text (const MD_ATTRIBUTE *attribute)
{
  g_autoptr (GString) href = g_string_new (NULL);
  for (guint i = 0;
       attribute->size && attribute->substr_offsets[i] < attribute->size; i++)
    {
      guint start = attribute->substr_offsets[i];
      guint size = attribute->substr_offsets[i + 1] - start;
      if (attribute->substr_types[i] == MD_TEXT_ENTITY)
        entity_text (href, attribute->text + start, size);
      else if (attribute->substr_types[i] == MD_TEXT_NULLCHAR)
        g_string_append (href, "\xef\xbf\xbd");
      else
        g_string_append_len (href, attribute->text + start, size);
    }
  return g_string_free (g_steal_pointer (&href), FALSE);
}

/* Markdown must not launch a local file or an arbitrary app scheme. */
static gchar *
link_href (const MD_ATTRIBUTE *attribute)
{
  g_autofree gchar *href = attribute_text (attribute);
  const gchar *scheme = g_uri_peek_scheme (href);
  if (scheme != NULL && (g_ascii_strcasecmp (scheme, "https") == 0 ||
                         g_ascii_strcasecmp (scheme, "http") == 0 ||
                         g_ascii_strcasecmp (scheme, "mailto") == 0))
    {
      return g_steal_pointer (&href);
    }
  return NULL;
}

/* Prose lives in one read-only GtkTextView per message, so a mouse drag
   selects across paragraphs. Code cards and tables are separate widgets
   between views. */

G_DEFINE_TYPE_WITH_PRIVATE (MdTextView, md_text_view, GTK_TYPE_TEXT_VIEW)

double
md_viewport_scroll_edge (GtkWidget *target,
                         GtkWidget *viewport,
                         double     pointer_y,
                         double     distance)
{
  int height = gtk_widget_get_height (viewport);
  if (pointer_y >= 0 && pointer_y < height)
    return 0.0;

  gboolean above = pointer_y < 0;
  double remaining = distance;
  if (target != NULL)
    {
      graphene_rect_t bounds;
      if (!gtk_widget_compute_bounds (target, viewport, &bounds))
        return 0.0;
      remaining = above ? -bounds.origin.y
                        : bounds.origin.y + bounds.size.height - height;
      /* Leave a small margin beyond the text block. */
      remaining += 48;
      if (remaining <= 0)
        return 0.0;
    }

  GtkAdjustment *adj =
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (viewport));
  double old = gtk_adjustment_get_value (adj);
  double delta = MIN (distance, remaining) * (above ? -1 : 1);
  gtk_adjustment_set_value (adj, old + delta);
  return gtk_adjustment_get_value (adj) - old;
}

/* GtkTextView does not auto-scroll an enclosing GtkViewport when dragging a
   selection past its edges; scroll the viewport manually while dragging. */
static gboolean
scroll_selection (GtkTextView            *view,
                  GtkWidget              *viewport,
                  const graphene_point_t *pointer,
                  double                  distance)
{
  graphene_point_t local;
  if (!gtk_widget_compute_point (viewport, GTK_WIDGET (view), pointer, &local))
    return FALSE;

  double delta = md_viewport_scroll_edge (GTK_WIDGET (view), viewport,
                                          pointer->y, distance);
  if (delta == 0.0)
    return FALSE;

  /* The viewport applies the new offset on its next allocation. */
  int x, y;
  gtk_text_view_window_to_buffer_coords (view, GTK_TEXT_WINDOW_WIDGET,
                                         (int) local.x, (int) (local.y + delta),
                                         &x, &y);
  GtkTextIter end;
  gtk_text_view_get_iter_at_location (view, &end, x, y);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  gtk_text_buffer_move_mark (buffer, gtk_text_buffer_get_insert (buffer), &end);
  return TRUE;
}

static gboolean
selection_scroll_tick (GtkWidget     *widget,
                       GdkFrameClock *clock,
                       gpointer       data G_GNUC_UNUSED)
{
  MdTextViewPrivate *priv = md_text_view_get_instance_private (
      (MdTextView *) widget);
  GtkWidget *viewport = gtk_widget_get_ancestor (widget, GTK_TYPE_VIEWPORT);
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  gint64 elapsed = MIN (now - priv->scroll_time, 50 * G_TIME_SPAN_MILLISECOND);
  double distance = elapsed * (600.0 / G_USEC_PER_SEC);
  priv->scroll_time = now;
  if (gtk_widget_has_focus (widget) && viewport != NULL &&
      (distance == 0 || scroll_selection (GTK_TEXT_VIEW (widget), viewport,
                                          &priv->pointer, distance)))
    {
      return G_SOURCE_CONTINUE;
    }

  priv->scroll_tick = 0;
  return G_SOURCE_REMOVE;
}

static void
stop_selection_scroll (MdTextView *view)
{
  MdTextViewPrivate *priv = md_text_view_get_instance_private (view);
  priv->selecting = FALSE;
  if (priv->scroll_tick != 0)
    {
      gtk_widget_remove_tick_callback (GTK_WIDGET (view), priv->scroll_tick);
      priv->scroll_tick = 0;
    }
}

static gboolean
selection_event_point (GdkEvent         *event,
                       GtkWidget        *widget,
                       graphene_point_t *point)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = gdk_event_get_surface (event);
  double x, y, nx, ny;
  if (native == NULL || gtk_native_get_surface (native) != surface ||
      !gdk_event_get_position (event, &x, &y))
    {
      return FALSE;
    }

  gtk_native_get_surface_transform (native, &nx, &ny);
  graphene_point_t pos = GRAPHENE_POINT_INIT (x - nx, y - ny);
  return gtk_widget_compute_point (GTK_WIDGET (native), widget, &pos, point);
}

static gboolean
starts_selection (GtkTextView *view,
                  GdkEvent    *event)
{
  if (gdk_event_triggers_context_menu (event))
    return FALSE;

  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter start, end;
  if ((gdk_event_get_modifier_state (event) & GDK_SHIFT_MASK) ||
      !gtk_text_buffer_get_selection_bounds (buffer, &start, &end))
    {
      return TRUE;
    }

  /* GTK drags the selected text rather than extending it from this press. */
  graphene_point_t point;
  if (!selection_event_point (event, GTK_WIDGET (view), &point))
    return FALSE;
  int x, y;
  gtk_text_view_window_to_buffer_coords (view, GTK_TEXT_WINDOW_WIDGET,
                                         (int) point.x, (int) point.y, &x, &y);
  GtkTextIter iter;
  gtk_text_view_get_iter_at_location (view, &iter, x, y);
  return !gtk_text_iter_in_range (&iter, &start, &end);
}

static gboolean
on_selection_event (GtkEventControllerLegacy *controller G_GNUC_UNUSED,
                    GdkEvent                 *event,
                    MdTextView               *view)
{
  GtkWidget *widget = GTK_WIDGET (view);
  MdTextViewPrivate *priv = md_text_view_get_instance_private (view);
  GdkEventType type = gdk_event_get_event_type (event);
  if (type == GDK_GRAB_BROKEN ||
      (type == GDK_BUTTON_RELEASE &&
       gdk_button_event_get_button (event) == GDK_BUTTON_PRIMARY))
    {
      stop_selection_scroll (view);
    }
  else if (type == GDK_BUTTON_PRESS &&
           gdk_button_event_get_button (event) == GDK_BUTTON_PRIMARY)
    {
      stop_selection_scroll (view);
      priv->selecting = starts_selection (GTK_TEXT_VIEW (view), event);
    }
  else if (type == GDK_MOTION_NOTIFY && priv->selecting)
    {
      GtkWidget *viewport = gtk_widget_get_ancestor (widget, GTK_TYPE_VIEWPORT);
      if (!(gdk_event_get_modifier_state (event) & GDK_BUTTON1_MASK))
        {
          stop_selection_scroll (view);
        }
      else if (viewport != NULL &&
               selection_event_point (event, viewport, &priv->pointer) &&
               (priv->pointer.y < 0 ||
                priv->pointer.y >= gtk_widget_get_height (viewport)) &&
               priv->scroll_tick == 0)
        {
          GdkFrameClock *clock = gtk_widget_get_frame_clock (widget);
          priv->scroll_time = gdk_frame_clock_get_frame_time (clock);
          priv->scroll_tick = gtk_widget_add_tick_callback (
              widget, selection_scroll_tick, NULL, NULL);
        }
    }
  return GDK_EVENT_PROPAGATE;
}

/* Select the entire paragraph (logical line) on triple-click instead of GTK's
   wrapped display line, matching native macOS/browser behavior and avoiding
   GTK's display-line truncation on non-whitespace wraps. */
static gboolean
extend_selection_paragraph (GtkTextExtendSelection  granularity,
                            const GtkTextIter      *location,
                            GtkTextIter            *start,
                            GtkTextIter            *end)
{
  if (granularity != GTK_TEXT_EXTEND_SELECTION_LINE)
    return GDK_EVENT_PROPAGATE;

  *start = *location;
  gtk_text_iter_set_line_offset (start, 0);

  *end = *location;
  if (!gtk_text_iter_ends_line (end))
    gtk_text_iter_forward_to_line_end (end);

  return GDK_EVENT_STOP;
}

static gboolean
on_text_view_extend_selection (GtkTextView            *view G_GNUC_UNUSED,
                               GtkTextExtendSelection  granularity,
                               const GtkTextIter      *location,
                               GtkTextIter            *start,
                               GtkTextIter            *end,
                               gpointer                data G_GNUC_UNUSED)
{
  return extend_selection_paragraph (granularity, location, start, end);
}

void
md_attach_paragraph_selection (GtkTextView *view)
{
  g_signal_connect (view, "extend-selection",
                    G_CALLBACK (on_text_view_extend_selection), NULL);
}

static gboolean
on_extend_selection (GtkTextView            *view,
                     GtkTextExtendSelection  granularity,
                     const GtkTextIter      *location,
                     GtkTextIter            *start,
                     GtkTextIter            *end,
                     gpointer                data G_GNUC_UNUSED)
{
  stop_selection_scroll ((MdTextView *) view);
  return extend_selection_paragraph (granularity, location, start, end);
}

static const gchar *
link_href_at_point (GtkTextView *view,
                    double       x,
                    double       y)
{
  int bx, by;
  GtkTextIter iter;
  gtk_text_view_window_to_buffer_coords (view, GTK_TEXT_WINDOW_WIDGET, (int) x,
                                         (int) y, &bx, &by);
  if (!gtk_text_view_get_iter_at_location (view, &iter, bx, by))
    return NULL;

  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      const gchar *href = g_object_get_data (G_OBJECT (l->data), "href");
      if (href != NULL)
        return href;
    }
  return NULL;
}

static void
clear_link_hover (MdTextView *view)
{
  MdTextViewPrivate *priv = md_text_view_get_instance_private (view);
  if (priv->hover_link)
    {
      priv->hover_link = FALSE;
      gtk_widget_set_cursor_from_name (GTK_WIDGET (view), "text");
    }
  if (priv->hover_href != NULL)
    {
      g_clear_pointer (&priv->hover_href, g_free);
      gtk_widget_set_tooltip_text (GTK_WIDGET (view), NULL);
    }
}

static void
on_link_motion (GtkEventControllerMotion *controller G_GNUC_UNUSED,
                double                    x,
                double                    y,
                MdTextView               *view)
{
  MdTextViewPrivate *priv = md_text_view_get_instance_private (view);
  if (!priv->has_links)
    return;
  const gchar *href = link_href_at_point (GTK_TEXT_VIEW (view), x, y);
  if (href == NULL)
    {
      clear_link_hover (view);
      return;
    }
  if (!priv->hover_link)
    {
      priv->hover_link = TRUE;
      gtk_widget_set_cursor_from_name (GTK_WIDGET (view), "pointer");
    }
  if (g_strcmp0 (priv->hover_href, href) != 0)
    {
      g_free (priv->hover_href);
      priv->hover_href = g_strdup (href);
      gtk_widget_set_tooltip_text (GTK_WIDGET (view), href);
    }
}

static void
on_link_leave (GtkEventControllerMotion *controller G_GNUC_UNUSED,
               MdTextView               *view)
{
  clear_link_hover (view);
}

static void
md_text_view_unmap (GtkWidget *widget)
{
  stop_selection_scroll ((MdTextView *) widget);
  clear_link_hover ((MdTextView *) widget);
  GTK_WIDGET_CLASS (md_text_view_parent_class)->unmap (widget);
}

static void
md_text_view_finalize (GObject *object)
{
  MdTextViewPrivate *priv =
      md_text_view_get_instance_private ((MdTextView *) object);
  g_clear_pointer (&priv->hover_href, g_free);
  g_clear_pointer (&priv->link_tags, g_hash_table_unref);
  g_clear_pointer (&priv->marker_widths, g_hash_table_unref);
  G_OBJECT_CLASS (md_text_view_parent_class)->finalize (object);
}

GQuark
md_gap_quark (void)
{
  static GQuark q = 0;
  if (q == 0)
    q = g_quark_from_static_string ("md-gap-pixels");
  return q;
}

static GQuark
md_quote_quark (void)
{
  static GQuark q = 0;
  if (q == 0)
    q = g_quark_from_static_string ("md-quote-meta");
  return q;
}

static GQuark
md_margin_order_quark (void)
{
  static GQuark q = 0;
  if (q == 0)
    q = g_quark_from_static_string ("md-margin-order");
  return q;
}

static GQuark
md_item_depth_quark (void)
{
  static GQuark q = 0;
  if (q == 0)
    q = g_quark_from_static_string ("md-item-depth");
  return q;
}

static GQuark
md_marker_quark (void)
{
  static GQuark q = 0;
  if (q == 0)
    q = g_quark_from_static_string ("md-marker");
  return q;
}

static gboolean
parse_quote_tag (const gchar *name,
                 int         *depth_out,
                 int         *base_out)
{
  if (name == NULL || !g_str_has_prefix (name, "quote"))
    return FALSE;
  gchar *end = NULL;
  int depth = (int) g_ascii_strtoll (name + 5, &end, 10);
  if (depth <= 0)
    return FALSE;
  int base = 0;
  if (end != NULL && *end == '-')
    base = atoi (end + 1);
  if (depth_out != NULL)
    *depth_out = depth;
  if (base_out != NULL)
    *base_out = base;
  return TRUE;
}

int
md_line_below_gap (GtkTextView       *view,
                   const GtkTextIter *line_start)
{
  int gap = gtk_text_view_get_pixels_below_lines (view);
  GQuark gap_q = md_gap_quark ();
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (line_start);
  for (GSList *it = tags; it != NULL; it = it->next)
    {
      gpointer meta = g_object_get_qdata (G_OBJECT (it->data), gap_q);
      if (meta != NULL)
        gap = GPOINTER_TO_INT (meta) - 1;
    }
  return gap;
}

void
md_line_quote_info (const GtkTextIter *line_start,
                    int               *depth_out,
                    int               *base_out)
{
  int depth = 0, base = 0;
  GQuark quote_q = md_quote_quark ();
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (line_start);
  for (GSList *it = tags; it != NULL; it = it->next)
    {
      gpointer meta = g_object_get_qdata (G_OBJECT (it->data), quote_q);
      if (meta != NULL)
        {
          gintptr packed = GPOINTER_TO_INT (meta);
          int d = (int) (packed & 0xff);
          int b = (int) (packed >> 8);
          if (d >= depth)
            {
              depth = d;
              base = b;
            }
        }
    }
  *depth_out = depth;
  *base_out = base;
}

static void
draw_quote_bar (GtkSnapshot   *snapshot,
                const GdkRGBA *color,
                float          x,
                float          top,
                float          bottom)
{
  float bar_y = top + 2.0f;
  float bar_h = bottom - top - 4.0f;
  if (bar_h < 4.0f)
    {
      bar_y = top;
      bar_h = MAX (2.0f, bottom - top);
    }
  graphene_rect_t bounds = GRAPHENE_RECT_INIT (x, bar_y, 3.0f, bar_h);
  GskRoundedRect rounded;
  gsk_rounded_rect_init_from_rect (&rounded, &bounds, 1.5f);
  gtk_snapshot_push_rounded_clip (snapshot, &rounded);
  gtk_snapshot_append_color (snapshot, color, &bounds);
  gtk_snapshot_pop (snapshot);
}

static void
flush_quote_bars (GtkSnapshot   *snapshot,
                  const GdkRGBA *color,
                  int            base,
                  const int     *run_top,
                  int            from_level,
                  int            to_level,
                  int            bottom)
{
  for (int l = from_level; l < to_level; l++)
    {
      draw_quote_bar (snapshot, color, (float) (base + QUOTE_INDENT * l + 1),
                      (float) run_top[l], (float) bottom);
    }
}

static void
snapshot_quote_bars (GtkWidget   *widget,
                     GtkSnapshot *snapshot)
{
  MdTextViewPrivate *priv =
      md_text_view_get_instance_private ((MdTextView *) widget);
  if (!priv->has_quotes)
    return;

  GtkTextView *view = GTK_TEXT_VIEW (widget);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  if (gtk_text_buffer_get_char_count (buffer) == 0)
    return;

  GdkRGBA color;
  gtk_widget_get_color (widget, &color);
  color.alpha *= 0.22f;

  int active_depth = 0;
  int active_base = 0;
  int run_top[MAX_QUOTE_BARS] = { 0 };
  int prev_bottom = 0;

  GtkTextIter iter;
  GdkRectangle vis;
  gtk_text_view_get_visible_rect (view, &vis);
  int end_line = G_MAXINT;
  if (vis.height > 0)
    {
      GtkTextIter end_iter;
      gtk_text_view_get_line_at_y (view, &iter, vis.y, NULL);
      gtk_text_view_get_line_at_y (view, &end_iter, vis.y + vis.height, NULL);
      end_line = gtk_text_iter_get_line (&end_iter);
      /* Check whether the quote started before the visible region so bars
         extend seamlessly past the top clip edge. */
      GtkTextIter prev = iter;
      if (gtk_text_iter_backward_line (&prev))
        {
          int pd = 0, pb = 0;
          md_line_quote_info (&prev, &pd, &pb);
          pd = MIN (pd, MAX_QUOTE_BARS);
          if (pd > 0)
            {
              int py = 0, ph = 0;
              gtk_text_view_get_line_yrange (view, &prev, &py, &ph);
              gtk_text_view_buffer_to_window_coords (
                  view, GTK_TEXT_WINDOW_WIDGET, 0, py, NULL, &py);
              int pgap = md_line_below_gap (view, &prev);
              active_depth = pd;
              active_base = pb;
              for (int l = 0; l < pd; l++)
                run_top[l] = MIN (py, -8);
              prev_bottom = py + ph - pgap;
            }
        }
    }
  else
    {
      gtk_text_buffer_get_start_iter (buffer, &iter);
    }

  do
    {
      int depth = 0, base = 0;
      md_line_quote_info (&iter, &depth, &base);
      depth = MIN (depth, MAX_QUOTE_BARS);

      int y = 0, line_height = 0;
      gtk_text_view_get_line_yrange (view, &iter, &y, &line_height);
      gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET, 0, y,
                                             NULL, &y);
      int gap = md_line_below_gap (view, &iter);

      if (active_depth > 0 && base != active_base)
        {
          flush_quote_bars (snapshot, &color, active_base, run_top, 0,
                            active_depth, prev_bottom);
          active_depth = 0;
        }

      if (depth < active_depth)
        {
          flush_quote_bars (snapshot, &color, active_base, run_top, depth,
                            active_depth, prev_bottom);
        }
      else if (depth > active_depth)
        {
          for (int l = active_depth; l < depth; l++)
            run_top[l] = y;
        }

      active_depth = depth;
      active_base = base;
      prev_bottom = y + line_height - gap;
      if (gtk_text_iter_get_line (&iter) >= end_line)
        {
          GtkTextIter next = iter;
          if (active_depth > 0 && gtk_text_iter_forward_line (&next))
            {
              int nd = 0, nb = 0;
              md_line_quote_info (&next, &nd, &nb);
              nd = MIN (nd, MAX_QUOTE_BARS);
              int cont = nb == active_base ? MIN (nd, active_depth) : 0;
              if (cont < active_depth)
                {
                  flush_quote_bars (snapshot, &color, active_base, run_top,
                                    cont, active_depth, prev_bottom);
                  active_depth = cont;
                }
              if (active_depth > 0)
                prev_bottom = y + line_height + 8;
            }
          break;
        }
    }
  while (gtk_text_iter_forward_line (&iter));

  flush_quote_bars (snapshot, &color, active_base, run_top, 0, active_depth,
                    prev_bottom);
}

static void
snapshot_slice (GtkSnapshot   *snapshot,
                GskRenderNode *node,
                int            width,
                int            top,
                int            bottom)
{
  if (bottom <= top)
    return;
  graphene_rect_t clip = GRAPHENE_RECT_INIT (0, top, width, bottom - top);
  gtk_snapshot_push_clip (snapshot, &clip);
  gtk_snapshot_append_node (snapshot, node);
  gtk_snapshot_pop (snapshot);
}

MdTextViewPrivate *
md_text_view_get_private (MdTextView *view)
{
  return md_text_view_get_instance_private (view);
}

void
md_text_view_set_cursor (GtkTextView *view,
                         gboolean     active)
{
  if (view == NULL)
    return;
  MdTextViewPrivate *priv =
      md_text_view_get_instance_private ((MdTextView *) view);
  if (priv->streaming_cursor == active)
    return;
  priv->streaming_cursor = active;
  gtk_widget_queue_draw (GTK_WIDGET (view));
}

static void
snapshot_streaming_cursor (GtkWidget   *widget,
                           GtkSnapshot *snapshot)
{
  MdTextViewPrivate *priv =
      md_text_view_get_instance_private ((MdTextView *) widget);
  if (!priv->streaming_cursor)
    return;

  GtkTextView *view = GTK_TEXT_VIEW (widget);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  if (gtk_text_buffer_get_char_count (buffer) == 0)
    return;

  GtkTextIter end;
  gtk_text_buffer_get_end_iter (buffer, &end);
  GdkRectangle loc;
  gtk_text_view_get_iter_location (view, &end, &loc);
  int wx, wy;
  gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET,
                                         loc.x, loc.y, &wx, &wy);

  int width = gtk_widget_get_width (widget);
  float caret_w = 2.5f;
  float caret_x = CLAMP ((float) wx + 1.5f, 0.0f,
                         MAX (0.0f, (float) width - caret_w));
  float pad = loc.height > 8 ? 2.0f : 0.0f;
  float caret_y = (float) wy + pad;
  float caret_h = MAX (2.0f, (float) loc.height - 2.0f * pad);

  GdkRGBA color;
  gtk_widget_get_color (widget, &color);
  color.alpha *= 0.55f;

  graphene_rect_t bounds =
      GRAPHENE_RECT_INIT (caret_x, caret_y, caret_w, caret_h);
  GskRoundedRect rounded;
  gsk_rounded_rect_init_from_rect (&rounded, &bounds, 1.25f);
  gtk_snapshot_push_rounded_clip (snapshot, &rounded);
  gtk_snapshot_append_color (snapshot, &color, &bounds);
  gtk_snapshot_pop (snapshot);
}

static void
md_text_view_snapshot (GtkWidget   *widget,
                       GtkSnapshot *snapshot)
{
  GtkTextView *view = GTK_TEXT_VIEW (widget);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkWidgetClass *parent = GTK_WIDGET_CLASS (md_text_view_parent_class);
  GtkTextIter start, end;
  if (!gtk_text_buffer_get_selection_bounds (buffer, &start, &end))
    {
      parent->snapshot (widget, snapshot);
      snapshot_quote_bars (widget, snapshot);
      snapshot_streaming_cursor (widget, snapshot);
      return;
    }

  GtkSnapshot *original = gtk_snapshot_new ();
  parent->snapshot (widget, original);
  g_autoptr (GskRenderNode) node = gtk_snapshot_free_to_node (original);
  if (node == NULL)
    return;

  int width = gtk_widget_get_width (widget);
  int height = gtk_widget_get_height (widget);
  int top = 0;
  int last_line = gtk_text_iter_get_line (&end);
  gtk_text_iter_set_line_offset (&start, 0);
  do
    {
      int gap = md_line_below_gap (view, &start);
      if (gap == 0)
        continue;

      int y, line_height;
      gtk_text_view_get_line_yrange (view, &start, &y, &line_height);
      gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET,
                                             0, y, NULL, &y);
      /* GTK includes paragraph spacing in the last line's selection. */
      int gap_top = CLAMP (y + line_height - gap, 0, height);
      int gap_bottom = CLAMP (y + line_height, 0, height);
      snapshot_slice (snapshot, node, width, top, gap_top);
      top = gap_bottom;
    }
  while (gtk_text_iter_forward_line (&start) &&
         gtk_text_iter_get_line (&start) <= last_line);
  snapshot_slice (snapshot, node, width, top, height);
  snapshot_quote_bars (widget, snapshot);
  snapshot_streaming_cursor (widget, snapshot);
}

static float
code_edge_pad (GtkTextView       *view,
               GtkTextTag        *code_tag,
               const GtkTextIter *iter,
               gboolean           before)
{
  if (before)
    {
      if (gtk_text_view_starts_display_line (view, iter))
        return 2.5f;
      GtkTextIter prev = *iter;
      if (!gtk_text_iter_backward_char (&prev))
        return 2.5f;
      if (!g_unichar_isspace (gtk_text_iter_get_char (&prev)))
        return 1.5f;
      GdkRectangle sp;
      gtk_text_view_get_iter_location (view, &prev, &sp);
      GtkTextIter before_sp = prev;
      if (gtk_text_iter_backward_char (&before_sp) &&
          gtk_text_iter_has_tag (&before_sp, code_tag))
        {
          return MIN (3.0f, (float) ABS (sp.width) * 0.4f);
        }
      return 3.0f;
    }

  if (gtk_text_iter_is_end (iter) || gtk_text_iter_ends_line (iter) ||
      gtk_text_view_starts_display_line (view, iter))
    {
      return 2.5f;
    }
  if (!g_unichar_isspace (gtk_text_iter_get_char (iter)))
    return 1.5f;
  GdkRectangle sp;
  gtk_text_view_get_iter_location (view, iter, &sp);
  GtkTextIter after_sp = *iter;
  if (gtk_text_iter_forward_char (&after_sp) &&
      gtk_text_iter_has_tag (&after_sp, code_tag))
    {
      return MIN (3.0f, (float) ABS (sp.width) * 0.4f);
    }
  return 3.0f;
}

static void
draw_code_segment (GtkTextView       *view,
                   GtkSnapshot       *snapshot,
                   GtkTextTag        *code_tag,
                   const GdkRGBA     *color,
                   const GtkTextIter *seg_start,
                   const GtkTextIter *seg_end)
{
  GtkTextIter last = *seg_end;
  if (!gtk_text_iter_backward_cursor_position (&last) ||
      gtk_text_iter_compare (&last, seg_start) < 0)
    {
      last = *seg_start;
    }
  while (gtk_text_iter_compare (&last, seg_start) > 0 &&
         gtk_text_iter_get_char (&last) == '\n')
    {
      if (!gtk_text_iter_backward_cursor_position (&last) ||
          gtk_text_iter_compare (&last, seg_start) < 0)
        {
          last = *seg_start;
          break;
        }
    }
  if (gtk_text_iter_equal (&last, seg_start) &&
      gtk_text_iter_get_char (&last) == '\n')
    {
      return;
    }

  GdkRectangle r_start, r_last;
  gtk_text_view_get_iter_location (view, seg_start, &r_start);
  gtk_text_view_get_iter_location (view, &last, &r_last);
  while (r_last.y != r_start.y &&
         gtk_text_iter_compare (&last, seg_start) > 0)
    {
      if (!gtk_text_iter_backward_cursor_position (&last) ||
          gtk_text_iter_compare (&last, seg_start) < 0)
        {
          last = *seg_start;
        }
      gtk_text_view_get_iter_location (view, &last, &r_last);
    }

  int x1 = MIN (r_start.x, r_start.x + r_start.width);
  int x2 = MAX (r_start.x, r_start.x + r_start.width);
  int x3 = MIN (r_last.x, r_last.x + r_last.width);
  int x4 = MAX (r_last.x, r_last.x + r_last.width);
  float left = (float) MIN (x1, x3);
  float right = (float) MAX (x2, x4);
  if (right <= left)
    return;

  int line_y = MIN (r_start.y, r_last.y);
  int line_bottom = MAX (r_start.y + r_start.height, r_last.y + r_last.height);
  float line_h = (float) (line_bottom - line_y);
  if (line_h <= 0.0f)
    return;

  float pad_left = code_edge_pad (view, code_tag, seg_start, TRUE);
  float pad_right = code_edge_pad (view, code_tag, seg_end, FALSE);
  float pill_left = MAX (0.0f, left - pad_left);
  float pill_right = right + pad_right;
  int view_width = gtk_widget_get_width (GTK_WIDGET (view));
  if (view_width > 0)
    pill_right = MIN ((float) view_width, pill_right);
  float pill_w = pill_right - pill_left;
  if (pill_w <= 0.0f)
    return;

  float v_pad = CLAMP (roundf (line_h * 0.14f), 1.5f, 3.0f);
  float pill_y = MAX (0.0f, (float) line_y - v_pad);
  float pill_bottom = (float) line_bottom + v_pad;
  float pill_h = MAX (2.0f, pill_bottom - pill_y);
  float radius = MIN (5.0f, pill_h * 0.28f);

  graphene_rect_t bounds =
      GRAPHENE_RECT_INIT (pill_left, pill_y, pill_w, pill_h);
  GskRoundedRect rounded;
  gsk_rounded_rect_init_from_rect (&rounded, &bounds, radius);
  gtk_snapshot_push_rounded_clip (snapshot, &rounded);
  gtk_snapshot_append_color (snapshot, color, &bounds);
  gtk_snapshot_pop (snapshot);
}

static void
snapshot_code_backgrounds (GtkTextView *view,
                           GtkSnapshot *snapshot)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  if (gtk_text_buffer_get_char_count (buffer) == 0)
    return;

  GtkTextTag *code_tag = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (buffer), "code");
  if (code_tag == NULL)
    return;

  GdkRGBA color = md_inline_code_background (md_current_dark ());
  GtkTextIter iter, limit;
  GdkRectangle vis;
  gtk_text_view_get_visible_rect (view, &vis);
  if (vis.height > 0)
    {
      gtk_text_view_get_line_at_y (view, &iter, vis.y, NULL);
      gtk_text_view_get_line_at_y (view, &limit, vis.y + vis.height, NULL);
      if (!gtk_text_iter_forward_line (&limit))
        gtk_text_buffer_get_end_iter (buffer, &limit);
    }
  else
    {
      gtk_text_buffer_get_start_iter (buffer, &iter);
      gtk_text_buffer_get_end_iter (buffer, &limit);
    }
  while (gtk_text_iter_compare (&iter, &limit) < 0)
    {
      if (!gtk_text_iter_has_tag (&iter, code_tag))
        {
          if (!gtk_text_iter_forward_to_tag_toggle (&iter, code_tag) ||
              gtk_text_iter_compare (&iter, &limit) >= 0)
            {
              break;
            }
          if (!gtk_text_iter_has_tag (&iter, code_tag))
            continue;
        }

      GtkTextIter span_end = iter;
      if (!gtk_text_iter_forward_to_tag_toggle (&span_end, code_tag))
        gtk_text_buffer_get_end_iter (buffer, &span_end);
      if (gtk_text_iter_compare (&span_end, &limit) > 0)
        span_end = limit;

      GtkTextIter seg_start = iter;
      while (gtk_text_iter_compare (&seg_start, &span_end) < 0)
        {
          GtkTextIter next = seg_start;
          gboolean has_next = gtk_text_view_forward_display_line (view, &next);
          GtkTextIter seg_end;
          if (!has_next || gtk_text_iter_compare (&next, &span_end) >= 0 ||
              gtk_text_iter_compare (&next, &seg_start) <= 0)
            {
              seg_end = span_end;
            }
          else
            {
              seg_end = next;
            }

          draw_code_segment (view, snapshot, code_tag, &color, &seg_start,
                             &seg_end);
          seg_start = seg_end;
        }
      iter = span_end;
    }
}

static void
md_text_view_snapshot_layer (GtkTextView      *view,
                             GtkTextViewLayer  layer,
                             GtkSnapshot      *snapshot)
{
  GtkTextViewClass *parent = GTK_TEXT_VIEW_CLASS (md_text_view_parent_class);
  if (parent->snapshot_layer != NULL)
    parent->snapshot_layer (view, layer, snapshot);
  if (layer == GTK_TEXT_VIEW_LAYER_BELOW_TEXT)
    snapshot_code_backgrounds (view, snapshot);
}

static void
md_text_view_class_init (MdTextViewClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = md_text_view_finalize;
  GTK_WIDGET_CLASS (klass)->snapshot = md_text_view_snapshot;
  GTK_WIDGET_CLASS (klass)->unmap = md_text_view_unmap;
  GTK_TEXT_VIEW_CLASS (klass)->snapshot_layer = md_text_view_snapshot_layer;
}

static void
md_text_view_init (MdTextView *view)
{
  /* Observe the drag without competing with GTK's selection gesture. */
  GtkEventController *events = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (events, GTK_PHASE_CAPTURE);
  g_signal_connect (events, "event", G_CALLBACK (on_selection_event), view);
  gtk_widget_add_controller (GTK_WIDGET (view), events);

  GtkEventController *motion = gtk_event_controller_motion_new ();
  g_signal_connect (motion, "motion", G_CALLBACK (on_link_motion), view);
  g_signal_connect (motion, "leave", G_CALLBACK (on_link_leave), view);
  gtk_widget_add_controller (GTK_WIDGET (view), motion);

  g_signal_connect (view, "extend-selection", G_CALLBACK (on_extend_selection),
                    NULL);
}

static void
on_link_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                 int              n_press G_GNUC_UNUSED,
                 double           x,
                 double           y,
                 gpointer         data)
{
  GtkTextView *view = data;
  /* Releasing a drag selection that started on a link must not open the
     browser. */
  if (gtk_text_buffer_get_has_selection (gtk_text_view_get_buffer (view)))
    return;
  const gchar *href = link_href_at_point (view, x, y);
  if (href == NULL)
    return;
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (view));
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (href);
  gtk_uri_launcher_launch (launcher,
                           GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                           NULL, NULL, NULL);
}

typedef struct
{
  GtkTextTag *tag;
  int         key;
  int         insert_before;
} MarginOrderSearch;

static void
find_margin_order_slot (GtkTextTag *other,
                        gpointer    data)
{
  MarginOrderSearch *search = data;
  if (other == search->tag)
    return;
  int other_key = GPOINTER_TO_INT (
      g_object_get_qdata (G_OBJECT (other), md_margin_order_quark ()));
  if (other_key <= search->key)
    return;
  int prio = gtk_text_tag_get_priority (other);
  if (search->insert_before < 0 || prio < search->insert_before)
    search->insert_before = prio;
}

/* Order margin tags monotonically by left-margin so nested items and quotes
   always override enclosing ones. */
static void
place_margin_tag (GtkTextTagTable *table,
                  GtkTextTag      *tag,
                  int              key)
{
  g_object_set_qdata (G_OBJECT (tag), md_margin_order_quark (),
                      GINT_TO_POINTER (key));
  MarginOrderSearch search = { tag, key, -1 };
  gtk_text_tag_table_foreach (table, find_margin_order_slot, &search);
  if (search.insert_before >= 0)
    gtk_text_tag_set_priority (tag, search.insert_before);
}

static GtkTextTag *
ensure_item_tag (GtkTextBuffer *buffer,
                 int            margin,
                 int            width,
                 int            depth)
{
  g_autofree gchar *name =
      g_strdup_printf ("item%d-%d-d%d", margin, width, depth);
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup (table, name);
  if (tag != NULL)
    return tag;

  int left_margin = margin + width;
  tag = gtk_text_buffer_create_tag (buffer, name, "left-margin", left_margin,
                                    NULL);
  g_object_set_qdata (G_OBJECT (tag), md_item_depth_quark (),
                      GINT_TO_POINTER (depth));
  place_margin_tag (table, tag, left_margin * 2 + 2);
  return tag;
}

static GtkTextTag *
ensure_marker_tag (GtkTextBuffer *buffer,
                   int            margin,
                   int            width,
                   int            depth)
{
  g_autofree gchar *name =
      g_strdup_printf ("marker%d-%d-d%d", margin, width, depth);
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup (table, name);
  if (tag != NULL)
    return tag;

  GdkRGBA grey = { 0.5, 0.5, 0.5, 1.0 };
  tag = gtk_text_buffer_create_tag (buffer, name, "left-margin", margin,
                                    "indent", -width, "foreground-rgba", &grey,
                                    NULL);
  g_object_set_qdata (G_OBJECT (tag), md_marker_quark (), GINT_TO_POINTER (1));
  place_margin_tag (table, tag, G_MAXINT);
  return tag;
}

static GtkTextTag *
ensure_quote_tag (GtkTextBuffer *buffer,
                  int            depth,
                  int            base)
{
  g_autofree gchar *name = base > 0 ? g_strdup_printf ("quote%d-%d", depth,
                                                       base)
                                    : g_strdup_printf ("quote%d", depth);
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup (table, name);
  if (tag != NULL)
    return tag;

  int left_margin = base + QUOTE_INDENT * depth;
  tag = gtk_text_buffer_create_tag (buffer, name, "left-margin", left_margin,
                                    NULL);
  int packed = (base << 8) | MIN (depth, 255);
  g_object_set_qdata (G_OBJECT (tag), md_quote_quark (),
                      GINT_TO_POINTER (packed));
  place_margin_tag (table, tag, left_margin * 2 + 1);
  return tag;
}

static GtkTextTag *
get_tag (MdCtx       *ctx,
         const gchar *name)
{
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (ctx->buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup (table, name);
  if (tag != NULL)
    return tag;

  if (g_str_has_prefix (name, "item"))
    {
      gchar *end = NULL;
      int margin = (int) g_ascii_strtoll (name + 4, &end, 10);
      int width = (int) g_ascii_strtoll (end + 1, &end, 10);
      int depth = (end != NULL && end[0] == '-' && end[1] == 'd')
                      ? atoi (end + 2)
                      : 1;
      return ensure_item_tag (ctx->buffer, margin, width, depth);
    }
  if (g_str_has_prefix (name, "marker"))
    {
      gchar *end = NULL;
      int margin = (int) g_ascii_strtoll (name + 6, &end, 10);
      int width = (int) g_ascii_strtoll (end + 1, &end, 10);
      int depth = (end != NULL && end[0] == '-' && end[1] == 'd')
                      ? atoi (end + 2)
                      : 1;
      return ensure_marker_tag (ctx->buffer, margin, width, depth);
    }
  if (g_str_has_prefix (name, "quote"))
    {
      int depth = 0, base = 0;
      if (parse_quote_tag (name, &depth, &base))
        tag = ensure_quote_tag (ctx->buffer, depth, base);
      else
        tag = gtk_text_buffer_create_tag (ctx->buffer, name, NULL);
      if (ctx->view != NULL)
        {
          MdTextViewPrivate *priv =
              md_text_view_get_instance_private ((MdTextView *) ctx->view);
          priv->has_quotes = TRUE;
        }
      return tag;
    }

  tag = gtk_text_buffer_create_tag (ctx->buffer, name, NULL);

  if (g_str_equal (name, "bold"))
    {
      g_object_set (tag, "weight", PANGO_WEIGHT_SEMIBOLD, NULL);
    }
  else if (g_str_equal (name, "italic"))
    {
      g_object_set (tag, "style", PANGO_STYLE_ITALIC, NULL);
    }
  else if (g_str_equal (name, "strike"))
    {
      g_object_set (tag, "strikethrough", TRUE, NULL);
    }
  else if (g_str_equal (name, "code"))
    {
      g_object_set (tag, "family", "monospace", "scale", 0.94, NULL);
    }
  else if (g_str_has_prefix (name, "h"))
    {
      int level = atoi (name + 1);
      double scale = level == 1   ? 1.3
                     : level == 2 ? 1.2
                     : level == 3 ? 1.1
                                  : 1;
      g_object_set (tag, "scale", scale, "weight", PANGO_WEIGHT_SEMIBOLD,
                    NULL);
    }
  else if (g_str_has_prefix (name, "gap"))
    {
      int gap = atoi (name + 3);
      g_object_set (tag, "pixels-below-lines", gap, NULL);
      g_object_set_qdata (G_OBJECT (tag), md_gap_quark (),
                          GINT_TO_POINTER (gap + 1));
    }
  return tag;
}

static void
ensure_view (MdCtx *ctx)
{
  if (ctx->view != NULL)
    return;

  GtkWidget *view = g_object_new (md_text_view_get_type (), NULL);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (view), 0);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (view), 0);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (view), 0);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (view), 0);
  gtk_widget_set_vexpand (view, FALSE);
  gtk_widget_add_css_class (view, "msg-text");
  md_watch_text_height (GTK_TEXT_VIEW (view));

  GtkGesture *click = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click),
                                 GDK_BUTTON_PRIMARY);
  gtk_gesture_single_set_exclusive (GTK_GESTURE_SINGLE (click), FALSE);
  g_signal_connect (click, "released", G_CALLBACK (on_link_clicked), view);
  gtk_widget_add_controller (view, GTK_EVENT_CONTROLLER (click));

  gtk_box_append (GTK_BOX (ctx->box), view);
  if (ctx->record_widgets != NULL)
    g_ptr_array_add (ctx->record_widgets, view);
  ctx->view = GTK_TEXT_VIEW (view);
  ctx->buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  /* Do not retain previous versions of the streaming tail. */
  gtk_text_buffer_set_enable_undo (ctx->buffer, FALSE);
  md_register_text_view (ctx->view);
  GtkTextIter start;
  gtk_text_buffer_get_start_iter (ctx->buffer, &start);
  for (guint i = 0; i < ctx->scopes->len; i++)
    {
      Scope *scope = &g_array_index (ctx->scopes, Scope, i);
      get_tag (ctx, scope->name);
      scope->mark =
          gtk_text_buffer_create_mark (ctx->buffer, NULL, &start, TRUE);
    }
}

/* Inserts text and applies the open inline tags (plus one extra tag) to it. */
static void
insert_text (MdCtx       *ctx,
             const gchar *text,
             gsize        n,
             GtkTextTag  *extra)
{
  ensure_view (ctx);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);

  if (ctx->spans->len == 0 && extra == NULL)
    {
      gtk_text_buffer_insert (ctx->buffer, &end, text, (gint) n);
      return;
    }

  gint offset = gtk_text_iter_get_offset (&end);
  gtk_text_buffer_insert (ctx->buffer, &end, text, (gint) n);

  GtkTextIter from;
  gtk_text_buffer_get_iter_at_offset (ctx->buffer, &from, offset);
  for (guint i = 0; i < ctx->spans->len; i++)
    {
      gtk_text_buffer_apply_tag (ctx->buffer,
                                 g_ptr_array_index (ctx->spans, i), &from,
                                 &end);
    }
  if (extra != NULL)
    gtk_text_buffer_apply_tag (ctx->buffer, extra, &from, &end);
}

/* Ends the previous block with one line break, spaced by the given gap tag. */
static void
break_line (MdCtx       *ctx,
            const gchar *gap_tag)
{
  ensure_view (ctx);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);
  if (gtk_text_iter_is_start (&end))
    return;

  GtkTextIter probe = end;
  if (gtk_text_iter_backward_char (&probe) &&
      gtk_text_iter_get_char (&probe) == '\n')
    {
      return;
    }
  int line = gtk_text_iter_get_line (&end);
  insert_text (ctx, "\n", 1, NULL);
  /* Paragraph spacing is read at the line start, not at the newline. */
  gtk_text_buffer_get_iter_at_line (ctx->buffer, &probe, line);
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);
  gtk_text_buffer_apply_tag (ctx->buffer, get_tag (ctx, gap_tag), &probe,
                             &end);
}

void
md_push_scope (MdCtx       *ctx,
               const gchar *name)
{
  ensure_view (ctx);
  get_tag (ctx, name);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);
  Scope scope = { g_strdup (name),
                  gtk_text_buffer_create_mark (ctx->buffer, NULL, &end, TRUE) };
  g_array_append_val (ctx->scopes, scope);
}

static void
finish_scope (MdCtx *ctx,
              Scope *scope)
{
  if (scope->mark == NULL)
    return;
  GtkTextIter start, end;
  gtk_text_buffer_get_iter_at_mark (ctx->buffer, &start, scope->mark);
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);
  GtkTextTag *tag = get_tag (ctx, scope->name);
  /* Heading size and weight take precedence over inline emphasis. */
  if (g_str_has_prefix (scope->name, "h"))
    {
      GtkTextTagTable *table = gtk_text_buffer_get_tag_table (ctx->buffer);
      gtk_text_tag_set_priority (tag, gtk_text_tag_table_get_size (table) - 1);
    }
  gtk_text_buffer_apply_tag (ctx->buffer, tag, &start, &end);
  gtk_text_buffer_delete_mark (ctx->buffer, scope->mark);
  scope->mark = NULL;
}

static void
pop_scope (MdCtx *ctx)
{
  if (ctx->scopes->len == 0)
    return;
  Scope *scope = &g_array_index (ctx->scopes, Scope, ctx->scopes->len - 1);
  finish_scope (ctx, scope);
  g_free (scope->name);
  g_array_remove_index (ctx->scopes, ctx->scopes->len - 1);
}

MdCtx
md_ctx_new (GtkBox *box)
{
  return (MdCtx){
    .box = box,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
  };
}

void
md_ctx_clear (MdCtx *ctx)
{
  while (ctx->scopes->len)
    pop_scope (ctx);
  g_ptr_array_unref (ctx->spans);
  g_array_unref (ctx->scopes);
  g_array_unref (ctx->ol_numbers);
  g_clear_pointer (&ctx->li_quote_depths, g_array_unref);
  g_clear_pointer (&ctx->reuse_cards, g_ptr_array_unref);
  g_string_free (ctx->cell, TRUE);
  if (ctx->image_alt != NULL)
    g_string_free (ctx->image_alt, TRUE);
  g_free (ctx->image_src);
  g_string_free (ctx->code, TRUE);
  g_free (ctx->code_lang);
}

static void
flush_view (MdCtx *ctx)
{
  /* The scope keeps names across widgets; a mark and a tag belong to the
     current text buffer only. */
  for (guint i = 0; i < ctx->scopes->len; i++)
    finish_scope (ctx, &g_array_index (ctx->scopes, Scope, i));
  ctx->view = NULL;
  ctx->buffer = NULL;
  ctx->record_link_tags = NULL;
}

static void
append_card (MdCtx     *ctx,
             GtkWidget *card)
{
  flush_view (ctx);
  gtk_box_append (GTK_BOX (ctx->box), card);
  if (ctx->record_widgets != NULL)
    g_ptr_array_add (ctx->record_widgets, card);
}

/* ---------- md4c callbacks ---------- */

static GtkWidget *
table_separator (MdCtx *ctx)
{
  GtkWidget *sep = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  const gchar *css = ctx->row_slot == 1 ? "table-head-sep" : "table-sep";
  gtk_widget_add_css_class (sep, css);
  gtk_widget_set_size_request (sep, -1, 1);
  gtk_grid_attach (ctx->grid, sep, 0, ctx->row_slot, (gint) ctx->col_count, 1);
  return sep;
}

static int
marker_width (GtkWidget   *view,
              const gchar *prefix)
{
  MdTextViewPrivate *priv =
      G_TYPE_CHECK_INSTANCE_TYPE (view, md_text_view_get_type ())
          ? md_text_view_get_instance_private ((MdTextView *) view)
          : NULL;
  if (priv != NULL && priv->marker_widths != NULL)
    {
      gpointer cached = g_hash_table_lookup (priv->marker_widths, prefix);
      if (cached != NULL)
        return GPOINTER_TO_INT (cached) - 1;
    }

  /* Match GtkTextView's separate marker run, including symbol fallback: append
     a sentinel and attach a no-op attribute to the prefix to force a Pango run
     boundary after the marker. */
  g_autofree gchar *probe = g_strconcat (prefix, "x", NULL);
  g_autoptr (PangoLayout) layout =
      gtk_widget_create_pango_layout (view, probe);
  g_autoptr (PangoAttrList) attrs = pango_attr_list_new ();
  PangoAttribute *height = pango_attr_line_height_new (1);
  height->end_index = (guint) strlen (prefix);
  pango_attr_list_insert (attrs, height);
  pango_layout_set_attributes (layout, attrs);
  PangoRectangle position;
  pango_layout_index_to_pos (layout, (int) strlen (prefix), &position);
  int width = PANGO_PIXELS (position.x);
  if (priv != NULL)
    {
      if (priv->marker_widths == NULL)
        {
          priv->marker_widths =
              g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
        }
      g_hash_table_insert (priv->marker_widths, g_strdup (prefix),
                           GINT_TO_POINTER (width + 1));
    }
  return width;
}

static int
enclosing_li_quote_depth (MdCtx *ctx)
{
  if (ctx->li_quote_depths == NULL || ctx->li_quote_depths->len == 0)
    return 0;
  return g_array_index (ctx->li_quote_depths, LiQuote,
                        ctx->li_quote_depths->len - 1)
      .depth;
}

static int
current_item_margin (MdCtx *ctx)
{
  for (guint i = ctx->scopes->len; i > 0; i--)
    {
      Scope *scope = &g_array_index (ctx->scopes, Scope, i - 1);
      if (g_str_has_prefix (scope->name, "item"))
        {
          int margin = 0;
          g_object_get (get_tag (ctx, scope->name), "left-margin", &margin,
                        NULL);
          return margin;
        }
    }
  return -1;
}

static void
push_quote_scope (MdCtx *ctx,
                  int    depth,
                  int    base)
{
  g_autofree gchar *tag_name =
      base > 0 ? g_strdup_printf ("quote%d-%d", depth, base)
               : g_strdup_printf ("quote%d", depth);
  md_push_scope (ctx, tag_name);
}

static gboolean
maybe_push_quote_scope (MdCtx *ctx)
{
  int enclosing = enclosing_li_quote_depth (ctx);
  if (ctx->quote_depth <= enclosing)
    return FALSE;
  int parent_margin = current_item_margin (ctx);
  push_quote_scope (ctx, ctx->quote_depth - enclosing,
                    parent_margin >= 0 ? parent_margin : 0);
  return TRUE;
}

static int
on_enter_block (MD_BLOCKTYPE type,
                void        *detail,
                void        *ud)
{
  MdCtx *ctx = ud;

  if (type != MD_BLOCK_DOC && type != MD_BLOCK_UL && type != MD_BLOCK_OL &&
      ctx->list_depth == 0)
    {
      ctx->continuing_list = FALSE;
    }

  switch (type)
    {
    case MD_BLOCK_QUOTE:
      ctx->quote_depth++;
      break;

    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
      {
        const gchar *gap =
            (ctx->list_depth > 0 || ctx->continuing_list) ? "gap4"
            : ctx->last_block == MD_BLOCK_H               ? "gap8"
                                                          : "gap10";
        ctx->continuing_list = FALSE;
        break_line (ctx, gap);
        /* -1 means an unordered list; 0 is a valid ordered list start. */
        gint64 start = -1;
        if (type == MD_BLOCK_OL && detail != NULL)
          start = ((MD_BLOCK_OL_DETAIL *) detail)->start;
        g_array_append_val (ctx->ol_numbers, start);
        ctx->list_depth++;
      }
      break;

    case MD_BLOCK_LI:
      {
        MD_BLOCK_LI_DETAIL *li = detail;
        gchar marker[16];
        gint64 *counter =
            &g_array_index (ctx->ol_numbers, gint64, ctx->list_depth - 1);
        if (li != NULL && li->is_task)
          {
            g_strlcpy (marker,
                       (li->task_mark == 'x' || li->task_mark == 'X')
                           ? "☑"
                           : "☐",
                       sizeof marker);
          }
        else if (*counter >= 0)
          {
            g_snprintf (marker, sizeof marker, "%" G_GINT64_FORMAT ".",
                        *counter);
          }
        else
          {
            g_strlcpy (marker, "•", sizeof marker);
          }
        if (*counter >= 0)
          (*counter)++;

        break_line (ctx, "gap4");
        g_autofree gchar *prefix = g_strdup_printf ("%s ", marker);
        int width = marker_width (GTK_WIDGET (ctx->view), prefix);
        int parent_margin = current_item_margin (ctx);
        int enclosing_quote = enclosing_li_quote_depth (ctx);
        int margin = parent_margin >= 0 ? parent_margin + 12 : 0;
        gboolean pushed_quote = FALSE;
        if (ctx->quote_depth > enclosing_quote)
          {
            int rel_depth = ctx->quote_depth - enclosing_quote;
            int base = parent_margin >= 0 ? parent_margin : 0;
            push_quote_scope (ctx, rel_depth, base);
            margin = base + QUOTE_INDENT * rel_depth;
            pushed_quote = TRUE;
          }
        if (ctx->li_quote_depths == NULL)
          ctx->li_quote_depths = g_array_new (FALSE, FALSE, sizeof (LiQuote));
        LiQuote li_quote = { ctx->quote_depth, pushed_quote };
        g_array_append_val (ctx->li_quote_depths, li_quote);

        /* Share tags by (margin, width, depth); get_tag orders margin tag
           priorities monotonically by left-margin. */
        g_autofree gchar *item_tag =
            g_strdup_printf ("item%d-%d-d%d", margin, width, ctx->list_depth);
        md_push_scope (ctx, item_tag);
        g_autofree gchar *marker_tag =
            g_strdup_printf ("marker%d-%d-d%d", margin, width, ctx->list_depth);
        GtkTextTag *marker_t = get_tag (ctx, marker_tag);
        insert_text (ctx, prefix, strlen (prefix), marker_t);
      }
      break;

    case MD_BLOCK_P:
      if (ctx->in_cell)
        break;
      /* The first paragraph of a list item follows the number; later
         paragraphs keep their own line. */
      if (ctx->list_depth == 0 || ctx->last_block != MD_BLOCK_LI)
        break_line (ctx, ctx->list_depth > 0 ? "gap8" : "gap10");
      ctx->p_quoted = maybe_push_quote_scope (ctx);
      break;

    case MD_BLOCK_H:
      {
        unsigned level =
            detail != NULL ? ((MD_BLOCK_H_DETAIL *) detail)->level : 2;
        break_line (ctx, ctx->last_block == MD_BLOCK_H ? "gap8"
                         : level <= 3                  ? "gap18"
                                                       : "gap10");
        ctx->h_quoted = maybe_push_quote_scope (ctx);
        g_autofree gchar *tag_name = g_strdup_printf ("h%u", level);
        md_push_scope (ctx, tag_name);
      }
      break;

    case MD_BLOCK_HR:
      {
        GtkWidget *rule = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_margin_bottom (rule, 4);
        if (ctx->last_block == MD_BLOCK_TABLE)
          {
            GtkWidget *area =
                gtk_widget_get_last_child (GTK_WIDGET (ctx->box));
            GtkWidget *card =
                area != NULL &&
                        g_object_get_data (G_OBJECT (area), "table-state") !=
                            NULL
                    ? gtk_widget_get_first_child (area)
                    : NULL;
            if (GTK_IS_BOX (card))
              {
                gtk_box_append (GTK_BOX (card), rule);
                if (ctx->record_widgets != NULL &&
                    !g_ptr_array_find (ctx->record_widgets, area, NULL))
                  {
                    g_ptr_array_add (ctx->record_widgets, rule);
                  }
                break;
              }
          }
        gtk_widget_set_margin_top (rule, 4);
        append_card (ctx, rule);
      }
      break;

    case MD_BLOCK_CODE:
    case MD_BLOCK_HTML:
      {
        g_autofree gchar *lang = NULL;
        if (type == MD_BLOCK_HTML)
          {
            lang = g_strdup ("html");
          }
        else
          {
            MD_BLOCK_CODE_DETAIL *code = detail;
            if (code != NULL && code->lang.text != NULL && code->lang.size)
              lang = g_strndup (code->lang.text, code->lang.size);
          }
        g_string_truncate (ctx->code, 0);
        g_free (ctx->code_lang);
        ctx->code_lang = g_steal_pointer (&lang);
        ctx->in_code = TRUE;
      }
      break;

    case MD_BLOCK_TABLE:
      {
        MD_BLOCK_TABLE_DETAIL *table = detail;
        ctx->col_count = table != NULL ? table->col_count : 1;
        ctx->row_slot = 0;
        ctx->table_row = 0;
        g_autoptr (GtkWidget) reused =
            md_take_reusable_table_card (ctx->reuse_cards, ctx->col_count);
        if (reused != NULL)
          {
            TableCardState *state =
                g_object_get_data (G_OBJECT (reused), "table-state");
            ctx->table_state = state;
            ctx->grid = state->grid;
            append_card (ctx, reused);
          }
        else
          {
            GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
            ctx->grid = GTK_GRID (gtk_grid_new ());
            gtk_box_append (GTK_BOX (card), GTK_WIDGET (ctx->grid));
            int min_width =
                (int) MIN (ctx->col_count, 32u) * TABLE_MIN_COL_WIDTH;
            GtkWidget *area = md_hscroll_new (card, min_width);
            gtk_widget_add_css_class (area, "table-card");
            TableCardState *state = g_new0 (TableCardState, 1);
            state->grid = ctx->grid;
            state->cols = ctx->col_count;
            state->rows =
                g_ptr_array_new_with_free_func (md_table_row_state_free);
            g_object_set_data_full (G_OBJECT (area), "table-state", state,
                                    md_table_card_state_free);
            ctx->table_state = state;
            append_card (ctx, area);
          }
      }
      break;

    case MD_BLOCK_TR:
      ctx->col = 0;
      if (ctx->table_state != NULL &&
          ctx->table_row < ctx->table_state->rows->len)
        {
          if (ctx->row_slot > 0)
            ctx->row_slot++;
        }
      else
        {
          GtkWidget *sep = NULL;
          if (ctx->row_slot > 0)
            {
              sep = table_separator (ctx);
              ctx->row_slot++;
            }
          if (ctx->table_state != NULL)
            {
              TableRowState *row = g_new0 (TableRowState, 1);
              row->sep = sep;
              row->cells =
                  g_ptr_array_new_with_free_func (md_table_cell_state_free);
              g_ptr_array_add (ctx->table_state->rows, row);
            }
        }
      break;

    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
      ctx->in_cell = TRUE;
      ctx->cell_header = (type == MD_BLOCK_TH);
      ctx->cell_align = detail != NULL
                            ? ((MD_BLOCK_TD_DETAIL *) detail)->align
                            : MD_ALIGN_DEFAULT;
      g_string_truncate (ctx->cell, 0);
      break;

    default:
      break;
    }

  if (type != MD_BLOCK_DOC)
    ctx->last_block = (int) type;
  return 0;
}

static int
on_leave_block (MD_BLOCKTYPE type,
                void        *detail G_GNUC_UNUSED,
                void        *ud)
{
  MdCtx *ctx = ud;

  switch (type)
    {
    case MD_BLOCK_QUOTE:
      ctx->quote_depth--;
      break;

    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
      g_array_remove_index (ctx->ol_numbers, ctx->ol_numbers->len - 1);
      ctx->list_depth--;
      break;

    case MD_BLOCK_LI:
      pop_scope (ctx);
      if (ctx->li_quote_depths != NULL && ctx->li_quote_depths->len > 0)
        {
          LiQuote li_quote = g_array_index (ctx->li_quote_depths, LiQuote,
                                            ctx->li_quote_depths->len - 1);
          g_array_remove_index (ctx->li_quote_depths,
                                ctx->li_quote_depths->len - 1);
          if (li_quote.pushed_scope)
            pop_scope (ctx);
        }
      break;

    case MD_BLOCK_H:
      pop_scope (ctx);
      if (ctx->h_quoted)
        {
          pop_scope (ctx);
          ctx->h_quoted = FALSE;
        }
      break;

    case MD_BLOCK_P:
      if (ctx->p_quoted)
        {
          pop_scope (ctx);
          ctx->p_quoted = FALSE;
        }
      break;

    case MD_BLOCK_CODE:
    case MD_BLOCK_HTML:
      {
        ctx->in_code = FALSE;
        g_autoptr (GtkWidget) reused =
            md_take_reusable_code_card (ctx->reuse_cards, ctx->code_lang);
        if (reused != NULL)
          {
            md_code_card_set_text (reused, ctx->code->str, ctx->code->len,
                                   FALSE);
            append_card (ctx, reused);
          }
        else
          {
            append_card (ctx, md_code_card (ctx->code_lang, ctx->code->str));
          }
        g_clear_pointer (&ctx->code_lang, g_free);
        g_string_truncate (ctx->code, 0);
      }
      break;

    case MD_BLOCK_TABLE:
      if (ctx->table_state != NULL)
        {
          while (ctx->table_state->rows->len > ctx->table_row)
            {
              TableRowState *row = g_ptr_array_index (
                  ctx->table_state->rows, ctx->table_state->rows->len - 1);
              if (row->sep != NULL)
                gtk_grid_remove (ctx->grid, row->sep);
              for (guint i = 0; i < row->cells->len; i++)
                {
                  TableCellState *cell = g_ptr_array_index (row->cells, i);
                  gtk_grid_remove (ctx->grid, cell->label);
                }
              g_ptr_array_remove_index (ctx->table_state->rows,
                                        ctx->table_state->rows->len - 1);
            }
          ctx->table_state = NULL;
        }
      ctx->grid = NULL;
      break;

    case MD_BLOCK_TR:
      if (ctx->table_state != NULL &&
          ctx->table_row < ctx->table_state->rows->len)
        {
          TableRowState *row =
              g_ptr_array_index (ctx->table_state->rows, ctx->table_row);
          while (row->cells->len > (guint) ctx->col)
            {
              TableCellState *cell =
                  g_ptr_array_index (row->cells, row->cells->len - 1);
              gtk_grid_remove (ctx->grid, cell->label);
              g_ptr_array_remove_index (row->cells, row->cells->len - 1);
            }
        }
      ctx->table_row++;
      ctx->row_slot++;
      break;

    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
      {
        TableRowState *row =
            ctx->table_state != NULL &&
                    ctx->table_row < ctx->table_state->rows->len
                ? g_ptr_array_index (ctx->table_state->rows, ctx->table_row)
                : NULL;
        if (row != NULL && (guint) ctx->col < row->cells->len)
          {
            TableCellState *cell = g_ptr_array_index (row->cells, ctx->col);
            if (cell->header == ctx->cell_header &&
                cell->align == ctx->cell_align)
              {
                if (!g_str_equal (cell->markup, ctx->cell->str))
                  {
                    md_cell_set_markup (GTK_LABEL (cell->label), ctx->cell->str,
                                        cell->header);
                    g_free (cell->markup);
                    cell->markup = g_strdup (ctx->cell->str);
                  }
              }
            else
              {
                gtk_grid_remove (ctx->grid, cell->label);
                GtkWidget *label =
                    md_cell_label (ctx->cell->str, ctx->cell_align,
                                   ctx->cell_header);
                if (ctx->col == 0)
                  gtk_widget_set_margin_start (label, 0);
                if (ctx->col == (int) ctx->col_count - 1)
                  gtk_widget_set_margin_end (label, 0);
                gtk_grid_attach (ctx->grid, label, ctx->col, ctx->row_slot, 1,
                                 1);
                cell->label = label;
                g_free (cell->markup);
                cell->markup = g_strdup (ctx->cell->str);
                cell->align = ctx->cell_align;
                cell->header = ctx->cell_header;
              }
          }
        else
          {
            GtkWidget *label = md_cell_label (ctx->cell->str, ctx->cell_align,
                                              ctx->cell_header);
            if (ctx->col == 0)
              gtk_widget_set_margin_start (label, 0);
            if (ctx->col == (int) ctx->col_count - 1)
              gtk_widget_set_margin_end (label, 0);
            gtk_grid_attach (ctx->grid, label, ctx->col, ctx->row_slot, 1, 1);
            if (row != NULL)
              {
                TableCellState *cell = g_new0 (TableCellState, 1);
                cell->label = label;
                cell->markup = g_strdup (ctx->cell->str);
                cell->align = ctx->cell_align;
                cell->header = ctx->cell_header;
                g_ptr_array_add (row->cells, cell);
              }
          }
      }
      ctx->col++;
      g_string_truncate (ctx->cell, 0);
      ctx->in_cell = FALSE;
      break;

    default:
      break;
    }
  if (type != MD_BLOCK_DOC)
    ctx->last_block = (int) type;
  return 0;
}

typedef struct
{
  const gchar *tag, *open, *close;
} SpanStyle;

static const SpanStyle SPAN_STYLES[] = {
  [MD_SPAN_EM] = { "italic", "<i>", "</i>" },
  [MD_SPAN_STRONG] = { "bold", "<span weight=\"semibold\">", "</span>" },
  [MD_SPAN_DEL] = { "strike", "<s>", "</s>" },
  [MD_SPAN_CODE] = { "code", "<tt>", "</tt>" },
};

static int
on_enter_span (MD_SPANTYPE type,
               void       *detail,
               void       *ud)
{
  MdCtx *ctx = ud;
  GString *cell = ctx->cell;

  if (ctx->image_depth > 0)
    {
      if (type == MD_SPAN_IMG)
        ctx->image_depth++;
      return 0;
    }

  switch (type)
    {
    case MD_SPAN_EM:
    case MD_SPAN_STRONG:
    case MD_SPAN_DEL:
    case MD_SPAN_CODE:
      {
        const SpanStyle *style = &SPAN_STYLES[type];
        if (ctx->in_cell)
          {
            g_string_append (cell, style->open);
          }
        else
          {
            ensure_view (ctx);
            g_ptr_array_add (ctx->spans, get_tag (ctx, style->tag));
          }
      }
      break;
    case MD_SPAN_A:
      {
        MD_SPAN_A_DETAIL *link = detail;
        g_autofree gchar *href = link_href (&link->href);
        if (ctx->in_cell)
          {
            ctx->cell_link_open = href != NULL;
            if (ctx->cell_link_open)
              {
                g_autofree gchar *escaped = g_markup_escape_text (href, -1);
                g_string_append_printf (cell, "<a href=\"%s\">", escaped);
              }
            else
              {
                g_string_append (cell, "<span>");
              }
            break;
          }
        ensure_view (ctx);
        MdTextViewPrivate *priv =
            md_text_view_get_instance_private ((MdTextView *) ctx->view);
        GtkTextTag *tag = NULL;
        if (href != NULL)
          {
            priv->has_links = TRUE;
            if (priv->link_tags != NULL)
              tag = g_hash_table_lookup (priv->link_tags, href);
            if (tag == NULL)
              {
                tag = gtk_text_buffer_create_tag (ctx->buffer, NULL, NULL);
                GdkRGBA color = md_link_foreground (md_current_dark ());
                g_object_set (tag, "foreground-rgba", &color, "underline",
                              PANGO_UNDERLINE_SINGLE, NULL);
                gchar *owned_href = g_steal_pointer (&href);
                g_object_set_data_full (G_OBJECT (tag), "href", owned_href,
                                        g_free);
                if (priv->link_tags == NULL)
                  {
                    priv->link_tags =
                        g_hash_table_new (g_str_hash, g_str_equal);
                  }
                g_hash_table_insert (priv->link_tags, owned_href, tag);
                if (ctx->record_link_tags != NULL)
                  g_ptr_array_add (ctx->record_link_tags, tag);
              }
          }
        else
          {
            if (priv->empty_link_tag == NULL)
              {
                priv->empty_link_tag =
                    gtk_text_buffer_create_tag (ctx->buffer, NULL, NULL);
              }
            tag = priv->empty_link_tag;
          }
        g_ptr_array_add (ctx->spans, tag);
      }
      break;
    case MD_SPAN_IMG:
      if (ctx->in_cell)
        {
          g_string_append (cell, "[");
        }
      else
        {
          MD_SPAN_IMG_DETAIL *image = detail;
          ctx->image_src = attribute_text (&image->src);
          ctx->image_alt = g_string_new (NULL);
          ctx->image_depth = 1;
        }
      break;
    default:
      break;
    }
  return 0;
}

static int
on_leave_span (MD_SPANTYPE  type,
               void        *detail G_GNUC_UNUSED,
               void        *ud)
{
  MdCtx *ctx = ud;

  if (ctx->image_depth > 0)
    {
      if (type == MD_SPAN_IMG && --ctx->image_depth == 0)
        {
          ensure_view (ctx);
          GtkTextIter end;
          gtk_text_buffer_get_end_iter (ctx->buffer, &end);
          GtkTextChildAnchor *anchor =
              gtk_text_buffer_create_child_anchor (ctx->buffer, &end);
          GtkWidget *widget = md_image_widget (ctx->image_src,
                                               ctx->image_alt->str,
                                               !ctx->defer_images);
          gtk_text_view_add_child_at_anchor (ctx->view, widget, anchor);
          g_clear_pointer (&ctx->image_src, g_free);
          g_string_free (ctx->image_alt, TRUE);
          ctx->image_alt = NULL;
        }
      return 0;
    }

  switch (type)
    {
    case MD_SPAN_EM:
    case MD_SPAN_STRONG:
    case MD_SPAN_DEL:
    case MD_SPAN_CODE:
    case MD_SPAN_A:
      if (ctx->in_cell)
        {
          if (type == MD_SPAN_A)
            {
              g_string_append (ctx->cell,
                               ctx->cell_link_open ? "</a>" : "</span>");
              ctx->cell_link_open = FALSE;
            }
          else
            {
              g_string_append (ctx->cell, SPAN_STYLES[type].close);
            }
        }
      else if (ctx->spans->len)
        {
          g_ptr_array_remove_index (ctx->spans, ctx->spans->len - 1);
        }
      break;
    case MD_SPAN_IMG:
      if (ctx->in_cell)
        g_string_append (ctx->cell, "]");
      else
        insert_text (ctx, "]", 1, NULL);
      break;
    default:
      break;
    }
  return 0;
}

static int
on_text (MD_TEXTTYPE    type,
         const MD_CHAR *text,
         MD_SIZE        size,
         void          *ud)
{
  MdCtx *ctx = ud;

  if (ctx->in_code)
    {
      g_string_append_len (ctx->code, text, (gssize) size);
      return 0;
    }

  g_autoptr (GString) decoded = NULL;
  gsize length = size;
  switch (type)
    {
    case MD_TEXT_NORMAL:
    case MD_TEXT_CODE:
    case MD_TEXT_HTML:
      break;
    case MD_TEXT_ENTITY:
      decoded = g_string_new (NULL);
      entity_text (decoded, text, size);
      text = decoded->str;
      length = decoded->len;
      break;
    case MD_TEXT_BR:
    case MD_TEXT_SOFTBR:
      text = "\n";
      length = 1;
      break;
    case MD_TEXT_NULLCHAR:
      text = "\xef\xbf\xbd";
      length = 3;
      break;
    default:
      return 0;
    }
  if (ctx->image_depth > 0)
    g_string_append_len (ctx->image_alt, text, (gssize) length);
  else if (ctx->in_cell)
    escape_into (ctx->cell, text, length);
  else
    insert_text (ctx, text, length, NULL);
  return 0;
}

typedef struct
{
  int    depth;
  int    margin;
  int    width;
  gchar *old_name;
} FontRefreshItem;

static void
font_refresh_item_clear (gpointer data)
{
  FontRefreshItem *item = data;
  g_free (item->old_name);
}

static const FontRefreshItem *
find_refresh_item (GArray      *stack,
                   int          depth,
                   const gchar *old_name)
{
  for (guint i = stack->len; i > 0; i--)
    {
      const FontRefreshItem *entry = &g_array_index (stack, FontRefreshItem,
                                                     i - 1);
      if (entry->depth == depth && g_strcmp0 (entry->old_name, old_name) == 0)
        return entry;
    }
  return NULL;
}

typedef struct
{
  GtkTextTag *tag;
  GtkTextTag *parent_item;
  int         depth;
} FontRefreshQuote;

void
md_refresh_fonts (GtkBox *box)
{
  GQuark depth_q = md_item_depth_quark ();
  GQuark marker_q = md_marker_quark ();
  GQuark quote_q = md_quote_quark ();
  g_autoptr (GArray) stack = g_array_new (FALSE, FALSE,
                                          sizeof (FontRefreshItem));
  g_array_set_clear_func (stack, font_refresh_item_clear);
  g_autoptr (GPtrArray) line_items = g_ptr_array_new ();
  g_autoptr (GArray) line_quotes = g_array_new (FALSE, FALSE,
                                                sizeof (FontRefreshQuote));

  for (GtkWidget *view = gtk_widget_get_first_child (GTK_WIDGET (box));
       view != NULL; view = gtk_widget_get_next_sibling (view))
    {
      if (!GTK_IS_TEXT_VIEW (view))
        continue;
      if (G_TYPE_CHECK_INSTANCE_TYPE (view, md_text_view_get_type ()))
        {
          MdTextViewPrivate *priv =
              md_text_view_get_instance_private ((MdTextView *) view);
          if (priv->marker_widths != NULL)
            g_hash_table_remove_all (priv->marker_widths);
        }
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
      GtkTextIter iter;
      gtk_text_buffer_get_start_iter (buffer, &iter);
      do
        {
          g_ptr_array_set_size (line_items, 0);
          g_array_set_size (line_quotes, 0);
          GtkTextTag *marker = NULL;
          GtkTextTag *last_item = NULL;
          int quote_depth = 0;
          int max_depth = 0;
          g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
          /* GTK returns tags in ascending priority, with child items last. */
          for (GSList *l = tags; l != NULL; l = l->next)
            {
              GtkTextTag *tag = l->data;
              int depth = GPOINTER_TO_INT (
                  g_object_get_qdata (G_OBJECT (tag), depth_q));
              if (depth > 0)
                {
                  g_ptr_array_add (line_items, tag);
                  last_item = tag;
                  if (depth > max_depth)
                    max_depth = depth;
                }
              else if (g_object_get_qdata (G_OBJECT (tag), marker_q) != NULL)
                {
                  marker = tag;
                }
              else
                {
                  gpointer meta = g_object_get_qdata (G_OBJECT (tag), quote_q);
                  if (meta != NULL)
                    {
                      gintptr packed = GPOINTER_TO_INT (meta);
                      int d = (int) (packed & 0xff);
                      int base = (int) (packed >> 8);
                      if (gtk_text_iter_starts_tag (&iter, tag) &&
                          d >= quote_depth)
                        {
                          quote_depth = d;
                        }
                      if (base > 0 && last_item != NULL)
                        {
                          FontRefreshQuote q = { tag, last_item, d };
                          g_array_append_val (line_quotes, q);
                        }
                    }
                }
            }

          if (line_items->len == 0 && marker == NULL)
            {
              g_array_set_size (stack, 0);
              continue;
            }

          GtkTextIter line_end = iter;
          if (!gtk_text_iter_forward_line (&line_end))
            gtk_text_buffer_get_end_iter (buffer, &line_end);

          if (marker != NULL && line_items->len > 0)
            {
              GtkTextTag *inner = g_ptr_array_index (line_items,
                                                     line_items->len - 1);
              int depth = GPOINTER_TO_INT (
                  g_object_get_qdata (G_OBJECT (inner), depth_q));
              while (stack->len > 0 &&
                     g_array_index (stack, FontRefreshItem,
                                    stack->len - 1).depth >= depth)
                {
                  g_array_set_size (stack, stack->len - 1);
                }

              GtkTextIter marker_end = iter;
              gtk_text_iter_forward_to_tag_toggle (&marker_end, marker);
              g_autofree gchar *prefix =
                  gtk_text_buffer_get_text (buffer, &iter, &marker_end, FALSE);
              int width = marker_width (view, prefix);
              int margin = 0;
              if (stack->len > 0)
                {
                  const FontRefreshItem *parent = &g_array_index (
                      stack, FontRefreshItem, stack->len - 1);
                  margin = parent->margin + parent->width +
                           (quote_depth > 0 ? QUOTE_INDENT * quote_depth : 12);
                }
              else if (quote_depth > 0)
                {
                  margin = QUOTE_INDENT * quote_depth;
                }

              gchar *old_name = NULL;
              g_object_get (inner, "name", &old_name, NULL);
              FontRefreshItem entry = { depth, margin, width, old_name };
              g_array_append_val (stack, entry);

              GtkTextTag *new_marker =
                  ensure_marker_tag (buffer, margin, width, depth);
              if (new_marker != marker)
                {
                  gtk_text_buffer_remove_tag (buffer, marker, &iter,
                                              &marker_end);
                  gtk_text_buffer_apply_tag (buffer, new_marker, &iter,
                                             &marker_end);
                }
            }
          else
            {
              while (stack->len > 0 &&
                     g_array_index (stack, FontRefreshItem,
                                    stack->len - 1).depth > max_depth)
                {
                  g_array_set_size (stack, stack->len - 1);
                }
            }

          /* Replace tags on this line instead of mutating shared tag objects
             in place, so distinct markers with matching prior widths stay
             independent after a font change. */
          for (guint i = 0; i < line_items->len; i++)
            {
              GtkTextTag *old_item = g_ptr_array_index (line_items, i);
              int depth = GPOINTER_TO_INT (
                  g_object_get_qdata (G_OBJECT (old_item), depth_q));
              g_autofree gchar *old_name = NULL;
              g_object_get (old_item, "name", &old_name, NULL);
              const FontRefreshItem *entry =
                  find_refresh_item (stack, depth, old_name);
              if (entry == NULL)
                continue;
              GtkTextTag *new_item =
                  ensure_item_tag (buffer, entry->margin, entry->width,
                                   entry->depth);
              if (new_item != old_item)
                {
                  gtk_text_buffer_remove_tag (buffer, old_item, &iter,
                                              &line_end);
                  gtk_text_buffer_apply_tag (buffer, new_item, &iter,
                                             &line_end);
                }
            }

          /* Update list-nested quotes whose base depends on the enclosing
             list item's margin. */
          for (guint i = 0; i < line_quotes->len; i++)
            {
              const FontRefreshQuote *q =
                  &g_array_index (line_quotes, FontRefreshQuote, i);
              int parent_depth = GPOINTER_TO_INT (
                  g_object_get_qdata (G_OBJECT (q->parent_item), depth_q));
              g_autofree gchar *parent_name = NULL;
              g_object_get (q->parent_item, "name", &parent_name, NULL);
              const FontRefreshItem *entry =
                  find_refresh_item (stack, parent_depth, parent_name);
              if (entry == NULL)
                continue;
              GtkTextTag *new_quote =
                  ensure_quote_tag (buffer, q->depth,
                                    entry->margin + entry->width);
              if (new_quote != q->tag)
                {
                  gtk_text_buffer_remove_tag (buffer, q->tag, &iter, &line_end);
                  gtk_text_buffer_apply_tag (buffer, new_quote, &iter,
                                             &line_end);
                }
            }
        }
      while (gtk_text_iter_forward_line (&iter));
      gtk_widget_queue_resize (view);
    }
}

static const MD_PARSER MD_STREAM_PARSER = {
  .abi_version = 0,
  .flags = MD_RENDER_FLAGS,
  .enter_block = on_enter_block,
  .leave_block = on_leave_block,
  .enter_span = on_enter_span,
  .leave_span = on_leave_span,
  .text = on_text,
  .debug_log = NULL,
  .syntax = NULL,
};

void
md_parse_into_ctx (MdCtx       *ctx,
                   const gchar *text,
                   gsize        len)
{
  if (len == 0)
    return;
  md_parse (text, (MD_SIZE) len, &MD_STREAM_PARSER, ctx);
  while (ctx->scopes->len)
    pop_scope (ctx);
}

void
md_render (GtkBox      *box,
           const gchar *text)
{
  g_auto (MdCtx) ctx = md_ctx_new (box);

  const gchar *input = text != NULL ? text : "";
  md_parse_into_ctx (&ctx, input, strlen (input));
}
