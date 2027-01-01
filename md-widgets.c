/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "md-private.h"

#include "i18n.h"
#include "image-private.h"

#include <adwaita.h>
#include <math.h>

/* ---------- code rendering ---------- */

/* Style hook and weak callbacks keep these registries for process lifetime. */
static GPtrArray *code_buffers;
static GPtrArray *text_views;

gboolean
md_current_dark (void)
{
  return adw_style_manager_get_dark (adw_style_manager_get_default ());
}

GdkRGBA
md_link_foreground (gboolean dark)
{
  if (dark)
    return (GdkRGBA){ 0.471f, 0.682f, 0.929f, 1.0f };
  return (GdkRGBA){ 0.110f, 0.443f, 0.847f, 1.0f };
}

GdkRGBA
md_inline_code_background (gboolean dark)
{
  if (dark)
    return (GdkRGBA){ 1.0f, 1.0f, 1.0f, 0.11f };
  return (GdkRGBA){ 0.0f, 0.0f, 0.0f, 0.065f };
}

static GtkSourceStyleScheme *
current_scheme (void)
{
  const gchar *id = md_current_dark () ? "Adwaita-dark" : "Adwaita";
  return gtk_source_style_scheme_manager_get_scheme (
      gtk_source_style_scheme_manager_get_default (), id);
}

static void
on_code_buffer_gone (gpointer data G_GNUC_UNUSED,
                     GObject *buffer)
{
  g_ptr_array_remove_fast (code_buffers, buffer);
}

static void
on_text_view_gone (gpointer data G_GNUC_UNUSED,
                   GObject *view)
{
  g_ptr_array_remove_fast (text_views, view);
}

static void
update_text_tag_theme (GtkTextTag *tag,
                       gpointer    data)
{
  gboolean dark = GPOINTER_TO_INT (data);
  if (g_object_get_data (G_OBJECT (tag), "href") != NULL)
    {
      GdkRGBA color = md_link_foreground (dark);
      g_object_set (tag, "foreground-rgba", &color, NULL);
    }
}

static void
on_dark_changed (GObject    *manager G_GNUC_UNUSED,
                 GParamSpec *pspec G_GNUC_UNUSED,
                 gpointer    data G_GNUC_UNUSED)
{
  gboolean dark = md_current_dark ();
  GtkSourceStyleScheme *scheme = current_scheme ();
  for (guint i = 0; i < code_buffers->len; i++)
    {
      gtk_source_buffer_set_style_scheme (g_ptr_array_index (code_buffers, i),
                                          scheme);
    }
  for (guint i = 0; i < text_views->len; i++)
    {
      GtkTextView *view = g_ptr_array_index (text_views, i);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
      gtk_text_tag_table_foreach (gtk_text_buffer_get_tag_table (buffer),
                                  update_text_tag_theme,
                                  GINT_TO_POINTER (dark));
      gtk_widget_queue_draw (GTK_WIDGET (view));
    }
}

static void
ensure_style_hook (void)
{
  static gboolean installed = FALSE;
  if (installed)
    return;
  installed = TRUE;
  code_buffers = g_ptr_array_new ();
  text_views = g_ptr_array_new ();
  g_signal_connect (adw_style_manager_get_default (), "notify::dark",
                    G_CALLBACK (on_dark_changed), NULL);
}

void
md_register_text_view (GtkTextView *view)
{
  ensure_style_hook ();
  g_object_weak_ref (G_OBJECT (view), on_text_view_gone, NULL);
  g_ptr_array_add (text_views, view);
}

guint
md_code_buffer_count (void)
{
  return code_buffers != NULL ? code_buffers->len : 0;
}

guint
md_text_view_count (void)
{
  return text_views != NULL ? text_views->len : 0;
}

/* The language name in a fence is not always a GtkSourceView id. */
static const gchar *
language_id (const gchar *lang)
{
  static const gchar *const ALIASES[][2] = {
    { "py", "python" },           { "python3", "python" },
    { "bash", "sh" },             { "shell", "sh" },
    { "zsh", "sh" },              { "yml", "yaml" },
    { "c++", "cpp" },             { "cc", "cpp" },
    { "cxx", "cpp" },             { "hpp", "cpp" },
    { "golang", "go" },           { "javascript", "js" },
    { "mjs", "js" },              { "cjs", "js" },
    { "ts", "typescript" },       { "mts", "typescript" },
    { "cts", "typescript" },      { "tsx", "typescript-jsx" },
    { "csharp", "c-sharp" },      { "c#", "c-sharp" },
    { "cs", "c-sharp" },          { "rs", "rust" },
    { "rb", "ruby" },             { "kt", "kotlin" },
    { "kts", "kotlin" },          { "md", "markdown" },
    { "dockerfile", "docker" },   { "make", "makefile" },
    { "mk", "makefile" },         { "objective-c", "objc" },
    { "objectivec", "objc" },     { "ps1", "powershell" },
    { "pwsh", "powershell" },     { "bat", "dosbatch" },
    { "batch", "dosbatch" },      { "cmd", "dosbatch" },
    { "protobuf", "proto" },      { "tf", "terraform" },
    { "hcl", "terraform" },       { "hs", "haskell" },
    { "ex", "elixir" },           { "exs", "elixir" },
    { "fs", "fsharp" },           { "f#", "fsharp" },
    { "ml", "ocaml" },            { "tex", "latex" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (ALIASES); i++)
    {
      if (g_str_equal (lang, ALIASES[i][0]))
        return ALIASES[i][1];
    }
  return lang;
}

GtkSourceLanguage *
md_lookup_language (const gchar *lang)
{
  if (lang == NULL || !*lang)
    return NULL;
  GtkSourceLanguageManager *manager =
      gtk_source_language_manager_get_default ();
  g_autofree gchar *lower = g_ascii_strdown (lang, -1);
  GtkSourceLanguage *found =
      gtk_source_language_manager_get_language (manager, language_id (lower));
  if (found == NULL)
    found = gtk_source_language_manager_get_language (manager, lower);
  return found;
}

static gboolean
horizontal_motion (double delta_x,
                   double delta_y)
{
  return fabs (delta_x) > fabs (delta_y) * 1.2;
}

static gboolean
scroll_by (GtkEventControllerScroll *controller,
           GtkAdjustment            *adjustment,
           double                    delta_x)
{
  /* Match GtkScrolledWindow's wheel step. Surface deltas are in pixels. */
  GdkScrollUnit unit = gtk_event_controller_scroll_get_unit (controller);
  if (unit == GDK_SCROLL_UNIT_WHEEL)
    delta_x *= pow (gtk_adjustment_get_page_size (adjustment), 2.0 / 3.0);

  double value = gtk_adjustment_get_value (adjustment);
  gtk_adjustment_set_value (adjustment, value + delta_x);
  return gtk_adjustment_get_value (adjustment) != value;
}

static gboolean
horizontal_scroll (GtkEventControllerScroll *controller,
                   double                    delta_x,
                   double                    delta_y,
                   GtkAdjustment            *adjustment)
{
  return horizontal_motion (delta_x, delta_y) &&
         scroll_by (controller, adjustment, delta_x);
}

static GtkEventController *
attach_horizontal_scroll (GtkWidget *widget)
{
  GtkEventController *controller = gtk_event_controller_scroll_new (
      GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (widget, controller);
  return controller;
}

static GtkWidget *
horizontal_scroll_area (GtkWidget *child)
{
  GtkWidget *area = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkScrolledWindow *scroller =
      GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_EXTERNAL,
                                  GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child (scroller, child);
  gtk_box_append (GTK_BOX (area), GTK_WIDGET (scroller));
  g_signal_connect_object (attach_horizontal_scroll (area), "scroll",
                           G_CALLBACK (horizontal_scroll),
                           gtk_scrolled_window_get_hadjustment (scroller), 0);
  return area;
}

typedef struct
{
  GtkWidget parent_instance;
} MdHScroll;

typedef GtkWidgetClass MdHScrollClass;

typedef struct
{
  GtkWidget     *child;
  GtkAdjustment *hadjustment;

  int            min_content_width;
  gboolean       allocating;
  gboolean       swiping;
  gboolean       horizontal;
} MdHScrollPrivate;

/* Horizontal-only scroll container that preserves height-for-width measurement.
   GtkScrolledWindow with hpolicy != NEVER drops for_size when measuring
   vertical height, inflating wrapping grids to single-character width. */
G_DEFINE_TYPE_WITH_PRIVATE (MdHScroll, md_hscroll, GTK_TYPE_WIDGET)

static int
md_hscroll_content_width (MdHScrollPrivate *priv,
                          int               for_size,
                          int               min_w,
                          int               nat_w)
{
  int floor_w =
      priv->min_content_width > 0 ? MIN (nat_w, priv->min_content_width) : 0;
  int min_scroll_w = MAX (min_w, floor_w);
  return for_size >= 0 ? MAX (for_size, min_scroll_w) : MAX (min_w, nat_w);
}

static GtkSizeRequestMode
md_hscroll_get_request_mode (GtkWidget *widget)
{
  MdHScrollPrivate *priv =
      md_hscroll_get_instance_private ((MdHScroll *) widget);
  if (priv->child != NULL && gtk_widget_should_layout (priv->child))
    return gtk_widget_get_request_mode (priv->child);
  return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static void
md_hscroll_measure (GtkWidget      *widget,
                    GtkOrientation  orientation,
                    int             for_size,
                    int            *minimum,
                    int            *natural,
                    int            *minimum_baseline,
                    int            *natural_baseline)
{
  MdHScrollPrivate *priv =
      md_hscroll_get_instance_private ((MdHScroll *) widget);
  *minimum = 0;
  *natural = 0;
  *minimum_baseline = -1;
  *natural_baseline = -1;

  if (priv->child == NULL || !gtk_widget_should_layout (priv->child) ||
      orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      return;
    }

  int min_w = 0, nat_w = 0;
  gtk_widget_measure (priv->child, GTK_ORIENTATION_HORIZONTAL, -1, &min_w,
                      &nat_w, NULL, NULL);
  int child_w = md_hscroll_content_width (priv, for_size, min_w, nat_w);
  gtk_widget_measure (priv->child, GTK_ORIENTATION_VERTICAL, child_w, minimum,
                      natural, NULL, NULL);
}

static void
md_hscroll_size_allocate (GtkWidget *widget,
                          int        width,
                          int        height,
                          int        baseline G_GNUC_UNUSED)
{
  MdHScrollPrivate *priv =
      md_hscroll_get_instance_private ((MdHScroll *) widget);
  if (priv->child == NULL || !gtk_widget_should_layout (priv->child))
    return;

  int min_w = 0, nat_w = 0;
  gtk_widget_measure (priv->child, GTK_ORIENTATION_HORIZONTAL, -1, &min_w,
                      &nat_w, NULL, NULL);
  int child_w = md_hscroll_content_width (priv, width, min_w, nat_w);

  int min_h = 0;
  gtk_widget_measure (priv->child, GTK_ORIENTATION_VERTICAL, child_w, &min_h,
                      NULL, NULL, NULL);
  int child_h = MAX (height, min_h);

  double value = gtk_adjustment_get_value (priv->hadjustment);
  priv->allocating = TRUE;
  gtk_adjustment_configure (priv->hadjustment, value, 0.0, child_w, width * 0.1,
                            width * 0.9, width);
  priv->allocating = FALSE;

  double offset = gtk_adjustment_get_value (priv->hadjustment);
  GskTransform *transform = NULL;
  if (offset != 0.0)
    {
      float dx = (float) -round (offset);
      transform = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (dx, 0));
    }
  gtk_widget_allocate (priv->child, child_w, child_h, -1, transform);
}

static void
md_hscroll_adjustment_changed (GtkAdjustment *adjustment G_GNUC_UNUSED,
                               MdHScroll     *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  if (!priv->allocating)
    gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
md_hscroll_dispose (GObject *object)
{
  MdHScrollPrivate *priv =
      md_hscroll_get_instance_private ((MdHScroll *) object);
  g_clear_pointer (&priv->child, gtk_widget_unparent);
  G_OBJECT_CLASS (md_hscroll_parent_class)->dispose (object);
  if (priv->hadjustment != NULL)
    {
      g_signal_handlers_disconnect_by_func (
          priv->hadjustment, md_hscroll_adjustment_changed, object);
      g_clear_object (&priv->hadjustment);
    }
}

static void
md_hscroll_class_init (MdHScrollClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = md_hscroll_dispose;
  GTK_WIDGET_CLASS (klass)->get_request_mode = md_hscroll_get_request_mode;
  GTK_WIDGET_CLASS (klass)->measure = md_hscroll_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = md_hscroll_size_allocate;
}

static void
table_swipe_begin (GtkEventControllerScroll *controller G_GNUC_UNUSED,
                   MdHScroll                *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  priv->swiping = TRUE;
  priv->horizontal = FALSE;
}

static void
table_swipe_end (GtkEventControllerScroll *controller G_GNUC_UNUSED,
                 MdHScroll                *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  priv->swiping = FALSE;
  priv->horizontal = FALSE;
}

static gboolean
table_scroll (GtkEventControllerScroll *controller,
              double                    delta_x,
              double                    delta_y,
              MdHScroll                *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  GtkAdjustment *adj = priv->hadjustment;
  if (gtk_adjustment_get_upper (adj) <= gtk_adjustment_get_page_size (adj))
    return GDK_EVENT_PROPAGATE;

  /* Discrete wheels need not emit begin/end. Only latch continuous swipes:
     at a reversal or an edge, vertical noise must not move the transcript. */
  GdkEvent *event = gtk_event_controller_get_current_event (
      GTK_EVENT_CONTROLLER (controller));
  if (!priv->swiping || (event != NULL &&
                         gdk_scroll_event_get_direction (event) !=
                             GDK_SCROLL_SMOOTH))
    {
      return horizontal_scroll (controller, delta_x, delta_y, adj);
    }
  if (!priv->horizontal && !horizontal_motion (delta_x, delta_y))
    return GDK_EVENT_PROPAGATE;

  priv->horizontal = TRUE;
  scroll_by (controller, adj, delta_x);
  return GDK_EVENT_STOP;
}

static void
md_hscroll_init (MdHScroll *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  priv->hadjustment = g_object_ref_sink (gtk_adjustment_new (0, 0, 0, 0, 0, 0));
  g_signal_connect (priv->hadjustment, "value-changed",
                    G_CALLBACK (md_hscroll_adjustment_changed), self);
  GtkEventController *scroll = attach_horizontal_scroll (GTK_WIDGET (self));
  g_signal_connect_object (scroll, "scroll-begin",
                           G_CALLBACK (table_swipe_begin), self, 0);
  g_signal_connect_object (scroll, "scroll-end", G_CALLBACK (table_swipe_end),
                           self, 0);
  g_signal_connect_object (scroll, "scroll", G_CALLBACK (table_scroll),
                           self, 0);
}

GtkWidget *
md_hscroll_new (GtkWidget *child,
                int        min_width)
{
  MdHScroll *self = g_object_new (md_hscroll_get_type (), NULL);
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  priv->child = child;
  priv->min_content_width = min_width;
  gtk_widget_set_parent (child, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

typedef struct
{
  double width;
  double upper;
} TextSize;

static void
flush_text_reflow (GdkSurface *surface,
                   int         width G_GNUC_UNUSED,
                   int         height G_GNUC_UNUSED,
                   GHashTable *pending)
{
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init (&iter, pending);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      GtkWidget *widget = GTK_WIDGET (key);
      if (!gtk_widget_get_mapped (widget) ||
          gtk_native_get_surface (gtk_widget_get_native (widget)) != surface)
        {
          continue;
        }

      /* GtkTextView measures its previous layout, then wraps at allocation.
         Its adjustment cannot report shrinkage below the allocated height. */
      GtkTextView *view = GTK_TEXT_VIEW (widget);
      GtkTextIter end;
      int y, line_height;
      gtk_text_buffer_get_end_iter (gtk_text_view_get_buffer (view), &end);
      gtk_text_view_get_line_yrange (view, &end, &y, &line_height);
      int total = y + line_height + gtk_text_view_get_top_margin (view) +
                  gtk_text_view_get_bottom_margin (view);
      if (total == gtk_widget_get_height (widget))
        continue;

      /* This pass supersedes any idle resize queued by the same reflow. */
      gpointer id = g_object_steal_data (G_OBJECT (view), "md-resize-pending");
      if (id != NULL)
        g_source_remove (GPOINTER_TO_UINT (id));
      gtk_widget_queue_resize (widget);
    }
  g_hash_table_remove_all (pending);
}

static void
on_text_map (GtkWidget *widget,
             gpointer   data G_GNUC_UNUSED)
{
  GdkSurface *surface = gtk_native_get_surface (gtk_widget_get_native (widget));
  if (g_object_get_data (G_OBJECT (surface), "md-reflow") != NULL)
    return;

  /* Install one handler per surface before its next allocation. GTK ignores
     resize requests made from within a widget's own allocation. */
  GHashTable *pending = g_hash_table_new_full (g_direct_hash, g_direct_equal,
                                               g_object_unref, NULL);
  g_object_set_data_full (G_OBJECT (surface), "md-reflow", pending,
                          (GDestroyNotify) g_hash_table_unref);
  g_signal_connect_after (surface, "layout", G_CALLBACK (flush_text_reflow),
                          pending);
}

static void
on_text_width_changed (GtkAdjustment *adj,
                       GParamSpec    *pspec G_GNUC_UNUSED,
                       GtkWidget     *widget)
{
  TextSize *size = g_object_get_data (G_OBJECT (widget), "md-text-size");
  double width = gtk_adjustment_get_page_size (adj);
  if (size->width == width)
    return;
  gboolean initial = size->width == 0;
  size->width = width;
  if (initial || !gtk_widget_get_mapped (widget))
    return;

  GdkSurface *surface = gtk_native_get_surface (gtk_widget_get_native (widget));
  GHashTable *pending = g_object_get_data (G_OBJECT (surface), "md-reflow");
  if (pending != NULL)
    g_hash_table_add (pending, g_object_ref (widget));
}

static gboolean
resize_widget_cb (gpointer widget)
{
  g_object_set_data (G_OBJECT (widget), "md-resize-pending", NULL);
  gtk_widget_queue_resize (GTK_WIDGET (widget));
  return G_SOURCE_REMOVE;
}

static void
on_text_height_changed (GtkAdjustment *adj,
                        GParamSpec    *pspec G_GNUC_UNUSED,
                        GtkTextView   *view)
{
  double upper = gtk_adjustment_get_upper (adj);
  TextSize *size = g_object_get_data (G_OBJECT (view), "md-text-size");
  if (size->upper == upper)
    return;
  size->upper = upper;

  /* GTK can change the height during allocation. Invalidate the measurement
     cache once after allocation, even if the height changes several times. */
  if (g_object_get_data (G_OBJECT (view), "md-resize-pending") != NULL)
    return;
  guint id = g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, resize_widget_cb,
                              g_object_ref (view), g_object_unref);
  g_object_set_data (G_OBJECT (view), "md-resize-pending",
                     GUINT_TO_POINTER (id));
}

/* GtkTextView updates both adjustments during allocation. Filter identical
   notifications so measuring a view cannot start a resize loop. */
void
md_watch_text_height (GtkTextView *view)
{
  GtkScrollable *scrollable = GTK_SCROLLABLE (view);
  GtkAdjustment *vadj = gtk_scrollable_get_vadjustment (scrollable);
  GtkAdjustment *hadj = gtk_scrollable_get_hadjustment (scrollable);
  if (vadj == NULL)
    return;
  TextSize *size = g_new0 (TextSize, 1);
  size->upper = gtk_adjustment_get_upper (vadj);
  g_object_set_data_full (G_OBJECT (view), "md-text-size", size, g_free);
  g_signal_connect_object (vadj, "notify::upper",
                           G_CALLBACK (on_text_height_changed), view, 0);
  if (hadj != NULL && gtk_text_view_get_wrap_mode (view) != GTK_WRAP_NONE)
    {
      size->width = gtk_adjustment_get_page_size (hadj);
      g_signal_connect (view, "map", G_CALLBACK (on_text_map), NULL);
      g_signal_connect_object (hadj, "notify::page-size",
                               G_CALLBACK (on_text_width_changed), view, 0);
    }
}

static GtkWidget *
code_view (const gchar *lang)
{
  ensure_style_hook ();

  GtkSourceLanguage *language = md_lookup_language (lang);
  g_autoptr (GtkSourceBuffer) buffer =
      language != NULL ? gtk_source_buffer_new_with_language (language)
                       : gtk_source_buffer_new (NULL);
  gtk_text_buffer_set_enable_undo (GTK_TEXT_BUFFER (buffer), FALSE);
  gtk_source_buffer_set_highlight_syntax (buffer, language != NULL);
  gtk_source_buffer_set_highlight_matching_brackets (buffer, FALSE);
  gtk_source_buffer_set_style_scheme (buffer, current_scheme ());
  g_object_weak_ref (G_OBJECT (buffer), on_code_buffer_gone, NULL);
  g_ptr_array_add (code_buffers, buffer);

  GtkWidget *view = gtk_source_view_new_with_buffer (buffer);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
  gtk_source_view_set_show_line_numbers (GTK_SOURCE_VIEW (view), FALSE);
  gtk_source_view_set_highlight_current_line (GTK_SOURCE_VIEW (view), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (view), TRUE);
  gtk_source_view_set_tab_width (GTK_SOURCE_VIEW (view), 4);
  gtk_widget_add_css_class (view, "source-code");
  g_object_set (view, "left-margin", 16, "right-margin", 16, "top-margin", 16,
                "bottom-margin", 16, NULL);
  md_attach_paragraph_selection (GTK_TEXT_VIEW (view));
  return view;
}

/* Return owned text for the code card copy button by reading its buffer. */
gchar *
md_code_card_copy_text (GtkWidget *button)
{
  GtkTextBuffer *buffer = g_object_get_data (G_OBJECT (button), "buffer");
  if (buffer == NULL)
    return NULL;
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_autofree gchar *text =
      gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  gboolean trailing_nl =
      g_object_get_data (G_OBJECT (button), "trailing-nl") != NULL;
  return trailing_nl ? g_strconcat (text, "\n", NULL) : g_steal_pointer (&text);
}

static void
on_copy_code (GtkButton *button,
              gpointer   data G_GNUC_UNUSED)
{
  g_autofree gchar *code = md_code_card_copy_text (GTK_WIDGET (button));
  if (code != NULL)
    {
      gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)),
                              code);
      app_toast (_ ("Code copied"));
    }
}

static guint64
fnv1a_update (guint64      hash,
              const gchar *data,
              gsize        len)
{
  for (gsize i = 0; i < len; i++)
    {
      hash ^= (guint8) data[i];
      hash *= 1099511628211ULL;
    }
  return hash;
}

static guint64
fnv1a_hash (const gchar *data,
            gsize        len)
{
  return fnv1a_update (14695981039346656037ULL, data, len);
}

typedef struct
{
  gchar         *lang;
  GtkTextBuffer *buffer; /* Borrowed from the card's GtkSourceView. */
  GtkWidget     *copy;   /* Borrowed from the card's header bar. */
  gsize          displayed;
  guint64        hash;
} CodeCardState;

static void
code_card_state_free (gpointer data)
{
  CodeCardState *state = data;
  g_free (state->lang);
  g_free (state);
}

/* Hide one final LF without dropping it from copied code. When more text
   arrives, that LF becomes the first byte of the newly displayed suffix. */
void
md_code_card_set_text (GtkWidget   *card,
                       const gchar *code,
                       gsize        len,
                       gboolean     append_only)
{
  CodeCardState *state = g_object_get_data (G_OBJECT (card), "code-state");
  gboolean trailing_nl = len > 0 && code[len - 1] == '\n';
  gsize display = trailing_nl ? len - 1 : len;
  g_object_set_data (G_OBJECT (state->copy), "trailing-nl",
                     GINT_TO_POINTER (trailing_nl));

  /* Reparsed blocks may change their prefix. A live fence only grows. */
  gsize previous = state->displayed;
  if (previous == 0 || display < previous ||
      (!append_only && fnv1a_hash (code, previous) != state->hash))
    {
      gtk_text_buffer_set_text (state->buffer, code, (gint) display);
      state->hash = fnv1a_hash (code, display);
    }
  else if (display > previous)
    {
      GtkTextIter end;
      gtk_text_buffer_get_end_iter (state->buffer, &end);
      gtk_text_buffer_insert (state->buffer, &end, code + previous,
                              (gint) (display - previous));
      state->hash = fnv1a_update (state->hash, code + previous,
                                  display - previous);
    }
  state->displayed = display;
}

GtkWidget *
md_code_card (const gchar *lang,
              const gchar *code)
{
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (card, "code-card");

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (bar, "code-bar");

  GtkWidget *lang_label = gtk_label_new (lang != NULL && *lang ? lang : "code");
  gtk_widget_add_css_class (lang_label, "caption");
  gtk_widget_set_hexpand (lang_label, TRUE);
  gtk_label_set_xalign (GTK_LABEL (lang_label), 0);

  GtkWidget *copy = gtk_button_new_from_icon_name ("edit-copy-symbolic");
  gtk_widget_add_css_class (copy, "flat");
  gtk_widget_add_css_class (copy, "compact-action");
  gtk_widget_set_tooltip_text (copy, _ ("Copy code"));
  gtk_image_set_pixel_size (
      GTK_IMAGE (gtk_button_get_child (GTK_BUTTON (copy))), 13);
  gtk_widget_set_valign (copy, GTK_ALIGN_CENTER);
  g_signal_connect (copy, "clicked", G_CALLBACK (on_copy_code), NULL);

  gtk_box_append (GTK_BOX (bar), lang_label);
  gtk_box_append (GTK_BOX (bar), copy);

  gtk_box_append (GTK_BOX (card), bar);
  GtkWidget *view = code_view (lang);
  CodeCardState *state = g_new0 (CodeCardState, 1);
  state->lang = g_strdup (lang != NULL ? lang : "");
  state->buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  state->copy = copy;
  g_object_set_data (G_OBJECT (copy), "buffer", state->buffer);
  g_object_set_data_full (G_OBJECT (card), "code-state", state,
                          code_card_state_free);
  gtk_box_append (GTK_BOX (card), horizontal_scroll_area (view));
  md_watch_text_height (GTK_TEXT_VIEW (view));
  md_code_card_set_text (card, code, strlen (code), TRUE);
  return card;
}

/* ---------- remote images ---------- */

static GProxyResolver *image_resolver;
static SoupSession *image_session;
static gboolean image_fresh_connections;

void
md_set_proxy_resolver (GProxyResolver *resolver,
                       gboolean        fresh_connections)
{
  g_set_object (&image_resolver, resolver);
  image_fresh_connections = fresh_connections;
  g_clear_object (&image_session);
}

static SoupSession *
ensure_image_session (void)
{
  if (image_session == NULL)
    {
      image_session = soup_session_new_with_options (
          "user-agent", "gchat/" GCHAT_VERSION, NULL);
      soup_session_set_proxy_resolver (image_session, image_resolver);
    }
  return image_session;
}

static void
image_request_free (gpointer data)
{
  ImageRequest *request = data;
  g_clear_handle_id (&request->timeout, g_source_remove);
  g_weak_ref_clear (&request->widget);
  g_free (request->url);
  g_clear_object (&request->cancel);
  g_clear_object (&request->message);
  g_clear_pointer (&request->buffer, g_byte_array_unref);
  g_clear_pointer (&request->bytes, g_bytes_unref);
  g_free (request);
}

gboolean
md_image_timed_out (gpointer data)
{
  ImageRequest *request = data;
  request->timeout = 0;
  g_cancellable_cancel (request->cancel);
  return G_SOURCE_REMOVE;
}

gboolean
md_image_url_allowed (const gchar *url)
{
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  return uri != NULL && g_uri_get_scheme (uri) != NULL &&
         g_ascii_strcasecmp (g_uri_get_scheme (uri), "https") == 0 &&
         g_uri_get_host (uri) != NULL && *g_uri_get_host (uri) != '\0' &&
         g_uri_get_userinfo (uri) == NULL;
}

static MdImageLoader image_loader;

void
md_set_image_loader (MdImageLoader loader)
{
  g_atomic_pointer_set (&image_loader, loader);
}

static void
image_decode_thread (GTask        *task,
                     gpointer      source G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancel)
{
  ImageRequest *request = task_data;
  MdImageLoader loader = g_atomic_pointer_get (&image_loader);
  GdkPixbuf *pixbuf = NULL;
  if (loader != NULL)
    {
      pixbuf = loader (request->url, cancel);
    }
  else if (request->bytes != NULL && !g_cancellable_is_cancelled (cancel))
    {
      pixbuf = decode_image_scaled (request->bytes, IMAGE_REMOTE,
                                    request->max_width, request->max_height,
                                    NULL, NULL, NULL);
    }
  g_task_return_pointer (task, pixbuf, g_object_unref);
}

static void
on_remote_picture_clicked (GtkGestureClick *gesture G_GNUC_UNUSED,
                           gint             n_press G_GNUC_UNUSED,
                           gdouble          x G_GNUC_UNUSED,
                           gdouble          y G_GNUC_UNUSED,
                           gpointer         data)
{
  GtkPicture *picture = GTK_PICTURE (data);
  const gchar *url = g_object_get_data (G_OBJECT (picture), "image-url");
  GdkPaintable *paintable = gtk_picture_get_paintable (picture);
  GdkTexture *texture = GDK_IS_TEXTURE (paintable)
                            ? GDK_TEXTURE (paintable)
                            : NULL;
  if (url != NULL)
    app_open_image_url (url, texture);
}

static void
on_remote_picture_menu (GtkGestureClick *gesture G_GNUC_UNUSED,
                        gint             n_press G_GNUC_UNUSED,
                        gdouble          x,
                        gdouble          y,
                        gpointer         data)
{
  GtkPicture *picture = GTK_PICTURE (data);
  GdkPaintable *paintable = gtk_picture_get_paintable (picture);
  if (GDK_IS_TEXTURE (paintable))
    {
      app_show_image_menu (GTK_WIDGET (picture), x, y,
                           GDK_TEXTURE (paintable));
    }
}

static void
image_finish_request (ImageRequest *request,
                      GdkPixbuf    *pixbuf)
{
  g_clear_handle_id (&request->timeout, g_source_remove);
  g_autoptr (GtkWidget) box = g_weak_ref_get (&request->widget);
  /* Ignore superseded requests, but let the active request handle timeout. */
  if (box == NULL ||
      g_object_get_data (G_OBJECT (box), "image-cancel") != request->cancel)
    {
      return;
    }
  g_autoptr (GdkTexture) texture =
      pixbuf != NULL ? image_texture (pixbuf) : NULL;
  if (request->callback != NULL)
    {
      request->callback (box, texture);
      return;
    }
  if (texture == NULL)
    {
      GtkWidget *child = gtk_widget_get_first_child (box);
      if (GTK_IS_BUTTON (child))
        {
          gtk_widget_set_sensitive (child, TRUE);
          app_toast (_ ("Image unavailable"));
        }
      return;
    }

  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  const gchar *alt = g_object_get_data (G_OBJECT (box), "image-alt");
  gtk_picture_set_alternative_text (GTK_PICTURE (picture), alt);
  gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
  gtk_picture_set_content_fit (GTK_PICTURE (picture),
                               GTK_CONTENT_FIT_SCALE_DOWN);
  gtk_widget_set_size_request (picture, gdk_texture_get_width (texture),
                               gdk_texture_get_height (texture));
  gtk_widget_set_cursor_from_name (picture, "pointer");
  g_object_set_data_full (G_OBJECT (picture), "image-url",
                          g_strdup (request->url), g_free);
  GtkGesture *click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_remote_picture_clicked),
                    picture);
  gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (click));
  GtkGesture *menu = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (menu),
                                 GDK_BUTTON_SECONDARY);
  g_signal_connect (menu, "pressed", G_CALLBACK (on_remote_picture_menu),
                    picture);
  gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (menu));
  GtkWidget *first = gtk_widget_get_first_child (box);
  if (first != NULL)
    gtk_box_remove (GTK_BOX (box), first);
  gtk_box_append (GTK_BOX (box), picture);
  gtk_widget_queue_resize (box);
}

static void
image_loaded (GObject      *source G_GNUC_UNUSED,
              GAsyncResult *result,
              gpointer      data G_GNUC_UNUSED)
{
  GTask *task = G_TASK (result);
  ImageRequest *request = g_task_get_task_data (task);
  g_autoptr (GdkPixbuf) pixbuf = g_task_propagate_pointer (task, NULL);
  image_finish_request (request, pixbuf);
}

/* Consume request and decode its downloaded bytes on a worker thread. */
static void
image_start_decode (ImageRequest *request)
{
  g_autoptr (GTask) task =
      g_task_new (NULL, request->cancel, image_loaded, NULL);
  g_task_set_task_data (task, request, image_request_free);
  g_task_run_in_thread (task, image_decode_thread);
}

static void image_read_chunk (ImageRequest *request,
                              GInputStream *stream);

static void
image_read_chunk_cb (GObject      *source,
                     GAsyncResult *result,
                     gpointer      data)
{
  ImageRequest *request = data;
  GInputStream *stream = G_INPUT_STREAM (source);
  g_autoptr (GBytes) chunk =
      g_input_stream_read_bytes_finish (stream, result, NULL);
  if (chunk == NULL)
    {
      image_finish_request (request, NULL);
      image_request_free (request);
      return;
    }
  gsize len = 0;
  const guint8 *bytes = g_bytes_get_data (chunk, &len);
  if (len == 0)
    {
      request->bytes =
          g_byte_array_free_to_bytes (g_steal_pointer (&request->buffer));
      g_clear_object (&request->message);
      image_start_decode (request);
      return;
    }
  if (len > IMAGE_MAX_SIZE - request->buffer->len)
    {
      image_finish_request (request, NULL);
      image_request_free (request);
      return;
    }
  g_byte_array_append (request->buffer, bytes, (guint) len);
  image_read_chunk (request, stream);
}

static void
image_read_chunk (ImageRequest *request,
                  GInputStream *stream)
{
  gsize remaining = IMAGE_MAX_SIZE - request->buffer->len;
  gsize want = remaining >= 16384 ? 16384 : remaining + 1;
  g_input_stream_read_bytes_async (stream, want, G_PRIORITY_DEFAULT,
                                   request->cancel, image_read_chunk_cb,
                                   request);
}

static void
image_response_cb (GObject      *source,
                   GAsyncResult *result,
                   gpointer      data)
{
  ImageRequest *request = data;
  g_autoptr (GInputStream) stream =
      soup_session_send_finish (SOUP_SESSION (source), result, NULL);
  if (stream == NULL ||
      !SOUP_STATUS_IS_SUCCESSFUL (soup_message_get_status (request->message)) ||
      soup_message_headers_get_content_length (
          soup_message_get_response_headers (request->message)) >
          IMAGE_MAX_SIZE)
    {
      image_finish_request (request, NULL);
      image_request_free (request);
      return;
    }
  request->buffer = g_byte_array_new ();
  image_read_chunk (request, stream);
}

static void
start_remote_image (GtkWidget       *widget,
                    const gchar     *url,
                    gint             max_width,
                    gint             max_height,
                    MdImageCallback  callback)
{
  GCancellable *cancel = g_cancellable_new ();
  ImageRequest *request = g_new0 (ImageRequest, 1);
  g_weak_ref_init (&request->widget, widget);
  request->url = g_strdup (url);
  request->cancel = g_object_ref (cancel);
  request->timeout = g_timeout_add_seconds (20, md_image_timed_out, request);
  request->max_width = max_width;
  request->max_height = max_height;
  request->callback = callback;
  g_object_set_data_full (G_OBJECT (widget), "image-cancel", cancel,
                          image_cancel);
  if (g_atomic_pointer_get (&image_loader) != NULL)
    {
      image_start_decode (request);
      return;
    }
  /* Remote images share an unauthenticated session without API credentials. */
  request->message = soup_message_new (SOUP_METHOD_GET, url);
  if (request->message == NULL)
    {
      image_finish_request (request, NULL);
      image_request_free (request);
      return;
    }
  SoupMessageFlags flags = SOUP_MESSAGE_NO_REDIRECT |
                           SOUP_MESSAGE_DO_NOT_USE_AUTH_CACHE;
  if (image_fresh_connections)
    flags |= SOUP_MESSAGE_NEW_CONNECTION;
  soup_message_set_flags (request->message, flags);
  soup_session_send_async (ensure_image_session (), request->message,
                           G_PRIORITY_DEFAULT, cancel, image_response_cb,
                           request);
}

void
md_load_image_into (GtkWidget       *widget,
                    const gchar     *url,
                    MdImageCallback  callback)
{
  start_remote_image (widget, url, 320, 240, callback);
}

void
md_load_image_full_into (GtkWidget       *widget,
                         const gchar     *url,
                         MdImageCallback  callback)
{
  start_remote_image (widget, url, IMAGE_VIEWER_MAX_SIDE,
                      IMAGE_VIEWER_MAX_SIDE, callback);
}

void
md_cancel_image_load (GtkWidget *widget)
{
  if (widget != NULL)
    g_object_set_data (G_OBJECT (widget), "image-cancel", NULL);
}

void
md_start_image_request (GtkWidget   *box,
                        const gchar *url)
{
  md_load_image_into (box, url, NULL);
}

static gboolean auto_load_images;

void
md_set_auto_load_images (gboolean enabled)
{
  auto_load_images = enabled;
}

gboolean
md_get_auto_load_images (void)
{
  return auto_load_images;
}

static void
load_image_clicked (GtkButton *button,
                    GtkWidget *box)
{
  const gchar *url = g_object_get_data (G_OBJECT (button), "image-url");
  gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
  md_start_image_request (box, url);
}

GtkWidget *
md_image_widget (const gchar *url,
                 const gchar *alt,
                 gboolean     fetch)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  const gchar *description = *alt != '\0' ? alt : _ ("Image");
  g_autofree gchar *fallback = g_strdup_printf ("[%s]", description);
  gboolean remote = fetch && md_image_url_allowed (url);
  if (remote && !auto_load_images)
    {
      g_autofree gchar *label = *alt != '\0'
          ? g_strdup_printf (_ ("Load image: %s"), alt)
          : g_strdup (_ ("Load image"));
      GtkWidget *button = gtk_button_new_with_label (label);
      GtkLabel *caption =
          GTK_LABEL (gtk_button_get_child (GTK_BUTTON (button)));
      gtk_label_set_single_line_mode (caption, TRUE);
      /* GtkTextView gives anchored children their minimum width. Let short
         labels use their full width and reserve space for long ones. */
      if (g_utf8_strlen (label, -1) > 24)
        {
          gtk_label_set_ellipsize (caption, PANGO_ELLIPSIZE_END);
          gtk_label_set_width_chars (caption, 30);
          gtk_label_set_max_width_chars (caption, 30);
        }
      gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                      GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
      gtk_widget_add_css_class (button, "flat");
      gtk_widget_set_tooltip_text (button, url);
      g_object_set_data_full (G_OBJECT (button), "image-url", g_strdup (url),
                              g_free);
      g_signal_connect_object (button, "clicked",
                               G_CALLBACK (load_image_clicked), box, 0);
      gtk_box_append (GTK_BOX (box), button);
    }
  else
    {
      gtk_box_append (GTK_BOX (box), gtk_label_new (fallback));
    }
  gtk_widget_set_tooltip_text (box, description);
  g_object_set_data_full (G_OBJECT (box), "image-alt", g_strdup (description),
                          g_free);
  if (remote && auto_load_images)
    md_start_image_request (box, url);
  return box;
}

/* ---------- table cell ---------- */

void
md_table_cell_state_free (gpointer data)
{
  TableCellState *cell = data;
  g_free (cell->markup);
  g_free (cell);
}

void
md_table_row_state_free (gpointer data)
{
  TableRowState *row = data;
  g_clear_pointer (&row->cells, g_ptr_array_unref);
  g_free (row);
}

void
md_table_card_state_free (gpointer data)
{
  TableCardState *state = data;
  g_clear_pointer (&state->rows, g_ptr_array_unref);
  g_free (state);
}

void
md_cell_set_markup (GtkLabel    *label,
                    const gchar *markup,
                    gboolean     header)
{
  if (!header)
    {
      gtk_label_set_markup (label, markup);
      return;
    }
  g_autofree gchar *text =
      g_strdup_printf ("<span weight=\"medium\">%s</span>", markup);
  gtk_label_set_markup (label, text);
}

GtkWidget *
md_cell_label (const gchar *markup,
               MD_ALIGN     align,
               gboolean     header)
{
  GtkWidget *label = gtk_label_new (NULL);
  md_cell_set_markup (GTK_LABEL (label), markup, header);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 40);
  gtk_label_set_xalign (GTK_LABEL (label), align == MD_ALIGN_CENTER  ? 0.5
                                           : align == MD_ALIGN_RIGHT ? 1
                                                                     : 0);
  gtk_label_set_justify (GTK_LABEL (label),
                         align == MD_ALIGN_CENTER  ? GTK_JUSTIFY_CENTER
                         : align == MD_ALIGN_RIGHT ? GTK_JUSTIFY_RIGHT
                                                   : GTK_JUSTIFY_LEFT);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  gtk_widget_add_css_class (label, "msg-text");
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_set_halign (label, GTK_ALIGN_FILL);
  gtk_widget_set_valign (label, GTK_ALIGN_START);
  g_object_set (label, "margin-start", 12, "margin-end", 12, "margin-top", 7,
                "margin-bottom", 7, NULL);
  return label;
}

GtkWidget *
md_take_reusable_code_card (GPtrArray   *pool,
                            const gchar *lang)
{
  if (pool == NULL)
    return NULL;
  const gchar *want = lang != NULL ? lang : "";
  for (guint i = 0; i < pool->len; i++)
    {
      GtkWidget *card = g_ptr_array_index (pool, i);
      CodeCardState *state = g_object_get_data (G_OBJECT (card), "code-state");
      if (state != NULL && g_str_equal (state->lang, want))
        return g_ptr_array_steal_index (pool, i);
    }
  return NULL;
}

GtkWidget *
md_take_reusable_table_card (GPtrArray *pool,
                             guint      cols)
{
  if (pool == NULL)
    return NULL;
  for (guint i = 0; i < pool->len; i++)
    {
      GtkWidget *area = g_ptr_array_index (pool, i);
      TableCardState *state =
          g_object_get_data (G_OBJECT (area), "table-state");
      if (state != NULL && state->cols == cols)
        {
          /* Only the grid survives reuse. A following rule belongs to the
             previous parse of the tail. */
          GtkWidget *grid = GTK_WIDGET (state->grid);
          GtkBox *card = GTK_BOX (gtk_widget_get_parent (grid));
          GtkWidget *rule;
          while ((rule = gtk_widget_get_next_sibling (grid)) != NULL)
            gtk_box_remove (card, rule);
          return g_ptr_array_steal_index (pool, i);
        }
    }
  return NULL;
}
