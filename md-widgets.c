/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "md-private.h"

#include "i18n.h"

#include <adwaita.h>
#include <libsoup/soup.h>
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

/* Nested horizontal scrollers can steal vertical or diagonal trackpad scrolls
   from the outer chat viewport. Capture scroll events and lock to horizontal
   scrolling only when horizontal motion dominates. */
typedef struct
{
  GtkAdjustment *adjustment;
  gboolean       horizontal;
} HorizontalScroll;

static void
horizontal_scroll_begin (GtkEventControllerScroll *controller G_GNUC_UNUSED,
                         HorizontalScroll         *scroll)
{
  scroll->horizontal = FALSE;
}

static void
horizontal_scroll_end (GtkEventControllerScroll *controller G_GNUC_UNUSED,
                       HorizontalScroll         *scroll)
{
  scroll->horizontal = FALSE;
}

static gboolean
horizontal_scroll (GtkEventControllerScroll *controller G_GNUC_UNUSED,
                   double                    delta_x,
                   double                    delta_y,
                   HorizontalScroll         *scroll)
{
  if (!scroll->horizontal && fabs (delta_x) > fabs (delta_y) * 1.2)
    scroll->horizontal = TRUE;
  if (!scroll->horizontal)
    return GDK_EVENT_PROPAGATE;

  gtk_adjustment_set_value (
      scroll->adjustment,
      gtk_adjustment_get_value (scroll->adjustment) + delta_x);
  return GDK_EVENT_STOP;
}

static void
attach_horizontal_scroll (GtkWidget     *widget,
                          GtkAdjustment *adjustment)
{
  HorizontalScroll *scroll = g_new0 (HorizontalScroll, 1);
  scroll->adjustment = adjustment;
  GtkEventController *controller = gtk_event_controller_scroll_new (
      GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
  g_signal_connect (controller, "scroll-begin",
                    G_CALLBACK (horizontal_scroll_begin), scroll);
  g_signal_connect (controller, "scroll", G_CALLBACK (horizontal_scroll),
                    scroll);
  g_signal_connect (controller, "scroll-end",
                    G_CALLBACK (horizontal_scroll_end), scroll);
  g_object_set_data_full (G_OBJECT (widget), "horizontal-scroll", scroll,
                          g_free);
  gtk_widget_add_controller (widget, controller);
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
  attach_horizontal_scroll (area,
                            gtk_scrolled_window_get_hadjustment (scroller));
  return area;
}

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

  double max_offset = MAX (0.0, (double) (child_w - width));
  double value =
      CLAMP (gtk_adjustment_get_value (priv->hadjustment), 0.0, max_offset);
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
md_hscroll_init (MdHScroll *self)
{
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  priv->hadjustment = g_object_ref_sink (gtk_adjustment_new (0, 0, 0, 0, 0, 0));
  g_signal_connect (priv->hadjustment, "value-changed",
                    G_CALLBACK (md_hscroll_adjustment_changed), self);
  attach_horizontal_scroll (GTK_WIDGET (self), priv->hadjustment);
}

MdHScrollPrivate *
md_hscroll_get_private (MdHScroll *self)
{
  return md_hscroll_get_instance_private (self);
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

static gboolean
resize_widget_cb (gpointer widget)
{
  g_object_set_data (G_OBJECT (widget), "md-resize-pending", NULL);
  gtk_widget_queue_resize (GTK_WIDGET (widget));
  return G_SOURCE_REMOVE;
}

/* The content height can change during size allocation; requeue the layout so
   the measure cache really invalidates, coalescing bursts per widget. */
void
md_defer_resize (GtkWidget *widget)
{
  if (g_object_get_data (G_OBJECT (widget), "md-resize-pending") != NULL)
    return;
  g_object_set_data (G_OBJECT (widget), "md-resize-pending",
                     GINT_TO_POINTER (1));
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, resize_widget_cb,
                   g_object_ref (widget), g_object_unref);
}

static GtkWidget *
code_view (const gchar      *lang,
           const gchar      *code,
           GtkSourceBuffer **buffer_out)
{
  ensure_style_hook ();

  GtkSourceLanguage *language = md_lookup_language (lang);
  g_autoptr (GtkSourceBuffer) buffer =
      language != NULL ? gtk_source_buffer_new_with_language (language)
                       : gtk_source_buffer_new (NULL);
  gtk_source_buffer_set_highlight_syntax (buffer, language != NULL);
  gtk_source_buffer_set_highlight_matching_brackets (buffer, FALSE);
  gtk_source_buffer_set_style_scheme (buffer, current_scheme ());
  /* md4c emits LF only; drop one trailing newline in the display and keep the
     full text for copy. */
  gsize display_length = strlen (code);
  if (display_length && code[display_length - 1] == '\n')
    display_length--;
  gtk_text_buffer_set_text (GTK_TEXT_BUFFER (buffer), code,
                            (gint) display_length);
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
  g_signal_connect_object (
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)), "changed",
      G_CALLBACK (md_defer_resize), view, G_CONNECT_SWAPPED);
  if (buffer_out != NULL)
    *buffer_out = buffer;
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
  gchar           *lang;
  GtkSourceBuffer *buffer; /* Borrowed from the card's GtkSourceView. */
  GtkWidget       *copy;   /* Borrowed from the card's header bar. */
  gsize            inserted;
  guint64          hash;
  gboolean         trailing_nl;
} CodeCardState;

static void
code_card_state_free (gpointer data)
{
  CodeCardState *state = data;
  g_free (state->lang);
  g_free (state);
}

void
md_code_card_set_text (GtkWidget   *card,
                       const gchar *code,
                       gsize        len)
{
  CodeCardState *state = g_object_get_data (G_OBJECT (card), "code-state");
  if (state == NULL || state->buffer == NULL)
    return;
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (state->buffer);
  if (len == state->inserted && fnv1a_hash (code, len) == state->hash)
    return;

  if (len > state->inserted &&
      fnv1a_hash (code, state->inserted) == state->hash)
    {
      const gchar *delta = code + state->inserted;
      gsize delta_len = len - state->inserted;
      GtkTextIter end;
      gtk_text_buffer_get_end_iter (buffer, &end);
      if (state->trailing_nl)
        {
          gtk_text_buffer_insert (buffer, &end, "\n", 1);
          state->trailing_nl = FALSE;
        }
      if (delta_len > 0 && delta[delta_len - 1] == '\n')
        {
          delta_len--;
          state->trailing_nl = TRUE;
        }
      if (delta_len > 0)
        gtk_text_buffer_insert (buffer, &end, delta, (gint) delta_len);
      state->hash = fnv1a_update (state->hash, code + state->inserted,
                                  len - state->inserted);
      state->inserted = len;
    }
  else
    {
      gsize display = len;
      state->trailing_nl = display > 0 && code[display - 1] == '\n';
      if (state->trailing_nl)
        display--;
      gtk_text_buffer_set_text (buffer, code, (gint) display);
      state->inserted = len;
      state->hash = fnv1a_hash (code, len);
    }

  if (state->copy != NULL)
    {
      g_object_set_data (G_OBJECT (state->copy), "trailing-nl",
                         GINT_TO_POINTER (state->trailing_nl));
    }
}

GtkWidget *
md_code_card_create (const gchar      *lang,
                     const gchar      *code,
                     GtkSourceBuffer **buffer_out,
                     GtkWidget       **copy_out)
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
  GtkSourceBuffer *buffer = NULL;
  GtkWidget *view = code_view (lang, code, &buffer);
  gsize code_len = strlen (code);
  gboolean trailing_nl = code_len > 0 && code[code_len - 1] == '\n';
  g_object_set_data (G_OBJECT (copy), "buffer", buffer);
  g_object_set_data (G_OBJECT (copy), "trailing-nl",
                     GINT_TO_POINTER (trailing_nl));
  CodeCardState *state = g_new0 (CodeCardState, 1);
  state->lang = g_strdup (lang != NULL ? lang : "");
  state->buffer = buffer;
  state->copy = copy;
  state->inserted = code_len;
  state->hash = fnv1a_hash (code, code_len);
  state->trailing_nl = trailing_nl;
  g_object_set_data_full (G_OBJECT (card), "code-state", state,
                          code_card_state_free);
  gtk_box_append (GTK_BOX (card), horizontal_scroll_area (view));
  if (buffer_out != NULL)
    *buffer_out = buffer;
  if (copy_out != NULL)
    *copy_out = copy;
  return card;
}

GtkWidget *
md_code_card (const gchar *lang,
              const gchar *code)
{
  return md_code_card_create (lang, code, NULL, NULL);
}

/* ---------- remote images ---------- */

#define IMAGE_MAX_BYTES (8 * 1024 * 1024)
#define IMAGE_MAX_PIXELS (16 * 1000 * 1000)
#define IMAGE_DISPLAY_WIDTH 320
#define IMAGE_DISPLAY_HEIGHT 240

static void
image_request_free (gpointer data)
{
  ImageRequest *request = data;
  g_clear_handle_id (&request->timeout, g_source_remove);
  g_weak_ref_clear (&request->widget);
  g_free (request->url);
  g_clear_object (&request->cancel);
  g_free (request);
}

static void
cancel_image (gpointer data)
{
  GCancellable *cancel = data;
  g_cancellable_cancel (cancel);
  g_object_unref (cancel);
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

static gboolean
image_format_allowed (const guchar *data,
                      gsize         len)
{
  return (len >= 8 && memcmp (data, "\x89PNG\r\n\x1a\n", 8) == 0) ||
         (len >= 3 && memcmp (data, "\xff\xd8\xff", 3) == 0) ||
         (len >= 6 && (memcmp (data, "GIF87a", 6) == 0 ||
                       memcmp (data, "GIF89a", 6) == 0)) ||
         (len >= 12 && memcmp (data, "RIFF", 4) == 0 &&
          memcmp (data + 8, "WEBP", 4) == 0);
}

void
md_image_size_prepared (GdkPixbufLoader *loader,
                        gint             width,
                        gint             height,
                        gpointer         data)
{
  gboolean *too_large = data;
  if (width <= 0 || height <= 0 ||
      (guint64) width * (guint64) height > IMAGE_MAX_PIXELS)
    {
      /* GdkPixbufLoader cannot abort inside size-prepared; shrink to 1x1 to
         avoid allocating the full oversized bitmap before rejecting it. */
      *too_large = TRUE;
      gdk_pixbuf_loader_set_size (loader, 1, 1);
      return;
    }

  double scale = MIN (1.0, MIN ((double) IMAGE_DISPLAY_WIDTH / width,
                                (double) IMAGE_DISPLAY_HEIGHT / height));
  if (scale < 1.0)
    {
      gdk_pixbuf_loader_set_size (loader, MAX (1, (int) (width * scale)),
                                  MAX (1, (int) (height * scale)));
    }
}

/* Return an owned thumbnail without enlarging the source. */
GdkPixbuf *
md_image_thumbnail (GdkPixbuf *pixbuf)
{
  int width = gdk_pixbuf_get_width (pixbuf);
  int height = gdk_pixbuf_get_height (pixbuf);
  double scale = MIN (1.0, MIN ((double) IMAGE_DISPLAY_WIDTH / width,
                                (double) IMAGE_DISPLAY_HEIGHT / height));
  if (scale == 1.0)
    return g_object_ref (pixbuf);
  return gdk_pixbuf_scale_simple (pixbuf, MAX (1, (int) (width * scale)),
                                  MAX (1, (int) (height * scale)),
                                  GDK_INTERP_BILINEAR);
}

/* Decode outside the GTK thread and bound both the response and image size. */
static void
image_load_thread (GTask        *task,
                   gpointer      source G_GNUC_UNUSED,
                   gpointer      task_data,
                   GCancellable *cancel)
{
  ImageRequest *request = task_data;
  g_autoptr (SoupSession) session = soup_session_new ();
  g_autoptr (SoupMessage) message =
      soup_message_new (SOUP_METHOD_GET, request->url);
  g_autoptr (GInputStream) stream = NULL;
  g_autoptr (GByteArray) bytes = g_byte_array_new ();
  g_autoptr (GdkPixbufLoader) loader = NULL;
  GdkPixbuf *pixbuf = NULL;
  gboolean too_large = FALSE;
  guchar chunk[16384];
  gssize count;

  if (message == NULL)
    goto done;
  soup_session_set_timeout (session, 15);
  soup_message_set_flags (message, SOUP_MESSAGE_NO_REDIRECT |
                                       SOUP_MESSAGE_DO_NOT_USE_AUTH_CACHE);
  stream = soup_session_send (session, message, cancel, NULL);
  if (stream == NULL || !SOUP_STATUS_IS_SUCCESSFUL (
                            soup_message_get_status (message)))
    {
      goto done;
    }
  if (soup_message_headers_get_content_length (
          soup_message_get_response_headers (message)) > IMAGE_MAX_BYTES)
    {
      goto done;
    }
  while ((count = g_input_stream_read (stream, chunk, sizeof chunk, cancel,
                                       NULL)) > 0)
    {
      if (bytes->len + (gsize) count > IMAGE_MAX_BYTES)
        goto done;
      g_byte_array_append (bytes, chunk, (guint) count);
    }
  if (count < 0 || !image_format_allowed (bytes->data, bytes->len))
    goto done;
  loader = gdk_pixbuf_loader_new ();
  g_signal_connect (loader, "size-prepared",
                    G_CALLBACK (md_image_size_prepared),
                    &too_large);
  gboolean written =
      gdk_pixbuf_loader_write (loader, bytes->data, bytes->len, NULL);
  gboolean closed = gdk_pixbuf_loader_close (loader, NULL);
  if (!written || !closed || too_large)
    goto done;
  GdkPixbuf *original = gdk_pixbuf_loader_get_pixbuf (loader);
  if (original != NULL)
    pixbuf = md_image_thumbnail (original);

done:
  g_task_return_pointer (task, pixbuf, g_object_unref);
}

static void
image_loaded (GObject      *source G_GNUC_UNUSED,
              GAsyncResult *result,
              gpointer      data G_GNUC_UNUSED)
{
  GTask *task = G_TASK (result);
  ImageRequest *request = g_task_get_task_data (task);
  g_clear_handle_id (&request->timeout, g_source_remove);
  g_autoptr (GdkPixbuf) pixbuf = g_task_propagate_pointer (task, NULL);
  g_autoptr (GtkWidget) box = g_weak_ref_get (&request->widget);
  if (box == NULL)
    return;
  if (pixbuf == NULL)
    {
      GtkWidget *child = gtk_widget_get_first_child (box);
      if (GTK_IS_BUTTON (child))
        {
          gtk_widget_set_sensitive (child, TRUE);
          app_toast (_ ("Image unavailable"));
        }
      return;
    }

  g_autoptr (GBytes) pixels = gdk_pixbuf_read_pixel_bytes (pixbuf);
  GdkMemoryFormat format = gdk_pixbuf_get_has_alpha (pixbuf)
                               ? GDK_MEMORY_R8G8B8A8
                               : GDK_MEMORY_R8G8B8;
  int width = gdk_pixbuf_get_width (pixbuf);
  int height = gdk_pixbuf_get_height (pixbuf);
  g_autoptr (GdkTexture) texture = gdk_memory_texture_new (
      width, height, format, pixels, gdk_pixbuf_get_rowstride (pixbuf));
  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  const gchar *alt = g_object_get_data (G_OBJECT (box), "image-alt");
  gtk_picture_set_alternative_text (GTK_PICTURE (picture), alt);
  gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
  gtk_picture_set_content_fit (GTK_PICTURE (picture),
                               GTK_CONTENT_FIT_SCALE_DOWN);
  gtk_widget_set_size_request (picture, width, height);
  GtkWidget *first = gtk_widget_get_first_child (box);
  if (first != NULL)
    gtk_box_remove (GTK_BOX (box), first);
  gtk_box_append (GTK_BOX (box), picture);
  gtk_widget_queue_resize (box);
}

void
md_start_image_request (GtkWidget   *box,
                        const gchar *url)
{
  GCancellable *cancel = g_cancellable_new ();
  ImageRequest *request = g_new0 (ImageRequest, 1);
  g_weak_ref_init (&request->widget, box);
  request->url = g_strdup (url);
  request->cancel = g_object_ref (cancel);
  request->timeout = g_timeout_add_seconds (20, md_image_timed_out, request);
  g_object_set_data_full (G_OBJECT (box), "image-cancel", cancel,
                          cancel_image);
  g_autoptr (GTask) task = g_task_new (NULL, cancel, image_loaded, NULL);
  g_task_set_task_data (task, request, image_request_free);
  g_task_run_in_thread (task, image_load_thread);
}

static gboolean auto_load_images;

void
md_set_auto_load_images (gboolean enabled)
{
  auto_load_images = enabled;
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
  g_autofree gchar *text =
      header ? g_strdup_printf ("<span weight=\"medium\">%s</span>", markup)
             : g_strdup (markup);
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
  if (pool == NULL || pool->len == 0)
    return NULL;
  const gchar *want = lang != NULL ? lang : "";
  for (guint i = 0; i < pool->len; i++)
    {
      GtkWidget *card = g_ptr_array_index (pool, i);
      CodeCardState *state = g_object_get_data (G_OBJECT (card), "code-state");
      if (state != NULL && g_strcmp0 (state->lang, want) == 0)
        {
          g_object_ref (card);
          g_ptr_array_remove_index (pool, i);
          return card;
        }
    }
  return NULL;
}

GtkWidget *
md_take_reusable_table_card (GPtrArray *pool,
                             guint      cols)
{
  if (pool == NULL || pool->len == 0)
    return NULL;
  for (guint i = 0; i < pool->len; i++)
    {
      GtkWidget *area = g_ptr_array_index (pool, i);
      TableCardState *state =
          g_object_get_data (G_OBJECT (area), "table-state");
      if (state != NULL && state->cols == cols)
        {
          g_object_ref (area);
          g_ptr_array_remove_index (pool, i);
          return area;
        }
    }
  return NULL;
}
