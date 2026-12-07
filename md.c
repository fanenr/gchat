/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "md.h"
#include "i18n.h"

#include <adwaita.h>
#include <gtksourceview/gtksource.h>
#include <libsoup/soup.h>
#include <math.h>
#include <md4c.h>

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
    return g_steal_pointer (&href);
  return NULL;
}

/* ---------- code rendering ---------- */

/* Style hook and weak callbacks keep these registries for process lifetime. */
static GPtrArray *code_buffers;
static GPtrArray *text_views;

static gboolean
current_dark (void)
{
  return adw_style_manager_get_dark (adw_style_manager_get_default ());
}

static GdkRGBA
link_foreground (gboolean dark)
{
  if (dark)
    return (GdkRGBA){ 0.471f, 0.682f, 0.929f, 1.0f };
  return (GdkRGBA){ 0.110f, 0.443f, 0.847f, 1.0f };
}

static GdkRGBA
inline_code_background (gboolean dark)
{
  if (dark)
    return (GdkRGBA){ 1.0f, 1.0f, 1.0f, 0.11f };
  return (GdkRGBA){ 0.0f, 0.0f, 0.0f, 0.065f };
}

static GtkSourceStyleScheme *
current_scheme (void)
{
  const gchar *id = current_dark () ? "Adwaita-dark" : "Adwaita";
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
      GdkRGBA color = link_foreground (dark);
      g_object_set (tag, "foreground-rgba", &color, NULL);
    }
}

static void
on_dark_changed (GObject    *manager G_GNUC_UNUSED,
                 GParamSpec *pspec G_GNUC_UNUSED,
                 gpointer    data G_GNUC_UNUSED)
{
  gboolean dark = current_dark ();
  GtkSourceStyleScheme *scheme = current_scheme ();
  for (guint i = 0; i < code_buffers->len; i++)
    gtk_source_buffer_set_style_scheme (g_ptr_array_index (code_buffers, i),
                                        scheme);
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

static void
register_text_view (GtkTextView *view)
{
  ensure_style_hook ();
  g_object_weak_ref (G_OBJECT (view), on_text_view_gone, NULL);
  g_ptr_array_add (text_views, view);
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
    if (g_str_equal (lang, ALIASES[i][0]))
      return ALIASES[i][1];
  return lang;
}

static GtkSourceLanguage *
lookup_language (const gchar *lang)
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
#define TABLE_MIN_COL_WIDTH 120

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
} MdHScrollPrivate;

static GType md_hscroll_get_type (void);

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

static GtkWidget *
md_hscroll_new (GtkWidget *child,
                int        min_content_width)
{
  MdHScroll *self = g_object_new (md_hscroll_get_type (), NULL);
  MdHScrollPrivate *priv = md_hscroll_get_instance_private (self);
  priv->child = child;
  priv->min_content_width = min_content_width;
  gtk_widget_set_parent (child, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

static gboolean
resize_widget_cb (gpointer widget)
{
  gtk_widget_queue_resize (GTK_WIDGET (widget));
  return G_SOURCE_REMOVE;
}

/* The content height can change during size allocation; requeue the layout so
   the measure cache really invalidates. */
static void
defer_resize (GtkWidget *widget)
{
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, resize_widget_cb,
                   g_object_ref (widget), g_object_unref);
}

static GtkWidget *
code_view (const gchar      *lang,
           const gchar      *code,
           GtkSourceBuffer **buffer_out)
{
  ensure_style_hook ();

  GtkSourceLanguage *language = lookup_language (lang);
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
      G_CALLBACK (defer_resize), view, G_CONNECT_SWAPPED);
  if (buffer_out != NULL)
    *buffer_out = buffer;
  return view;
}

static void
on_copy_code (GtkButton *button,
              gpointer   data G_GNUC_UNUSED)
{
  const gchar *code = g_object_get_data (G_OBJECT (button), "code");
  if (code != NULL)
    {
      gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)),
                              code);
      app_toast (_ ("Code copied"));
    }
}

static GtkWidget *
code_card_create (const gchar      *lang,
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
  g_object_set_data_full (G_OBJECT (copy), "code", g_strdup (code), g_free);
  g_signal_connect (copy, "clicked", G_CALLBACK (on_copy_code), NULL);

  gtk_box_append (GTK_BOX (bar), lang_label);
  gtk_box_append (GTK_BOX (bar), copy);

  gtk_box_append (GTK_BOX (card), bar);
  GtkWidget *view = code_view (lang, code, buffer_out);
  gtk_box_append (GTK_BOX (card), horizontal_scroll_area (view));
  if (copy_out != NULL)
    *copy_out = copy;
  return card;
}

static GtkWidget *
code_card (const gchar *lang,
           const gchar *code)
{
  return code_card_create (lang, code, NULL, NULL);
}

/* ---------- remote images ---------- */

#define IMAGE_MAX_BYTES (8 * 1024 * 1024)
#define IMAGE_MAX_PIXELS (16 * 1000 * 1000)
#define IMAGE_DISPLAY_WIDTH 320
#define IMAGE_DISPLAY_HEIGHT 240

typedef struct
{
  GWeakRef      widget;
  gchar        *url;
  GCancellable *cancel;
  guint         timeout;
} ImageRequest;

static void
image_request_free (gpointer data)
{
  ImageRequest *request = data;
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

static gboolean
image_timed_out (gpointer data)
{
  ImageRequest *request = data;
  request->timeout = 0;
  g_cancellable_cancel (request->cancel);
  return G_SOURCE_REMOVE;
}

static gboolean
image_url_allowed (const gchar *url)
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

static void
image_size_prepared (GdkPixbufLoader *loader,
                     gint             width,
                     gint             height,
                     gpointer         data)
{
  gboolean *too_large = data;
  if (width <= 0 || height <= 0 ||
      (guint64) width * (guint64) height > IMAGE_MAX_PIXELS)
    {
      *too_large = TRUE;
      gdk_pixbuf_loader_set_size (loader, 1, 1);
    }
}

/* Return an owned thumbnail without enlarging the source. */
static GdkPixbuf *
image_thumbnail (GdkPixbuf *pixbuf)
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
    goto done;
  if (soup_message_headers_get_content_length (
          soup_message_get_response_headers (message)) > IMAGE_MAX_BYTES)
    goto done;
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
  g_signal_connect (loader, "size-prepared", G_CALLBACK (image_size_prepared),
                    &too_large);
  gboolean written =
      gdk_pixbuf_loader_write (loader, bytes->data, bytes->len, NULL);
  gboolean closed = gdk_pixbuf_loader_close (loader, NULL);
  if (!written || !closed || too_large)
    goto done;
  GdkPixbuf *original = gdk_pixbuf_loader_get_pixbuf (loader);
  if (original != NULL)
    pixbuf = image_thumbnail (original);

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
  if (pixbuf == NULL || box == NULL)
    return;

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
  gtk_box_remove (GTK_BOX (box), gtk_widget_get_first_child (box));
  gtk_box_append (GTK_BOX (box), picture);
  gtk_widget_queue_resize (box);
}

static void
start_image_request (GtkWidget   *box,
                     const gchar *url)
{
  GCancellable *cancel = g_cancellable_new ();
  ImageRequest *request = g_new0 (ImageRequest, 1);
  g_weak_ref_init (&request->widget, box);
  request->url = g_strdup (url);
  request->cancel = g_object_ref (cancel);
  request->timeout = g_timeout_add_seconds (20, image_timed_out, request);
  g_object_set_data_full (G_OBJECT (box), "image-cancel", cancel,
                          cancel_image);
  g_autoptr (GTask) task = g_task_new (NULL, cancel, image_loaded, NULL);
  g_task_set_task_data (task, request, image_request_free);
  g_task_run_in_thread (task, image_load_thread);
}

static GtkWidget *
image_widget (const gchar *url,
              const gchar *alt,
              gboolean     fetch)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  const gchar *description = *alt != '\0' ? alt : _ ("Image");
  g_autofree gchar *fallback = g_strdup_printf ("[%s]", description);
  gtk_box_append (GTK_BOX (box), gtk_label_new (fallback));
  gtk_widget_set_tooltip_text (box, description);
  g_object_set_data_full (G_OBJECT (box), "image-alt", g_strdup (description),
                          g_free);
  if (fetch && image_url_allowed (url))
    start_image_request (box, url);
  return box;
}

/* ---------- table cell ---------- */

static GtkWidget *
cell_label (const gchar *markup,
            MD_ALIGN     align,
            gboolean     header)
{
  g_autofree gchar *text =
      header ? g_strdup_printf ("<span weight=\"medium\">%s</span>", markup)
             : g_strdup (markup);
  GtkWidget *label = gtk_label_new (NULL);
  gtk_label_set_markup (GTK_LABEL (label), text);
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

/* Prose lives in one read-only GtkTextView per message, so a mouse drag
   selects across paragraphs. Code cards and tables are separate widgets
   between views. */

typedef struct
{
  GtkTextView parent_instance;
} MdTextView;

typedef GtkTextViewClass MdTextViewClass;

#define QUOTE_INDENT 14
#define MAX_QUOTE_BARS 8

typedef struct
{
  gboolean         selecting;
  graphene_point_t pointer;

  guint            scroll_tick;
  gint64           scroll_time;

  gboolean         streaming_cursor;
  gboolean         has_quotes;
  gboolean         hover_link;
  gchar           *hover_href;

  gboolean         had_selection;
  int              sel_start_line;
  int              sel_end_line;
  GtkTextTag      *invalidate_tag; /* Borrowed from the view's buffer. */
} MdTextViewPrivate;

static GType md_text_view_get_type (void);

G_DEFINE_TYPE_WITH_PRIVATE (MdTextView, md_text_view, GTK_TYPE_TEXT_VIEW)

static gboolean
scroll_selection (GtkTextView            *view,
                  GtkWidget              *viewport,
                  const graphene_point_t *pointer,
                  double                  distance)
{
  int height = gtk_widget_get_height (viewport);
  if (pointer->y >= 0 && pointer->y < height)
    return FALSE;

  graphene_rect_t bounds;
  graphene_point_t local;
  if (!gtk_widget_compute_bounds (GTK_WIDGET (view), viewport, &bounds) ||
      !gtk_widget_compute_point (viewport, GTK_WIDGET (view), pointer, &local))
    {
      return FALSE;
    }

  gboolean above = pointer->y < 0;
  double remaining = above ? -bounds.origin.y
                           : bounds.origin.y + bounds.size.height - height;
  /* Leave a small margin beyond the text block. */
  remaining += 48;
  if (remaining <= 0)
    return FALSE;

  GtkAdjustment *adj =
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (viewport));
  double old = gtk_adjustment_get_value (adj);
  double delta = MIN (distance, remaining) * (above ? -1 : 1);
  gtk_adjustment_set_value (adj, old + delta);
  delta = gtk_adjustment_get_value (adj) - old;
  if (delta == 0)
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
        stop_selection_scroll (view);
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

static gboolean
on_extend_selection (GtkTextView            *view,
                     GtkTextExtendSelection  granularity G_GNUC_UNUSED,
                     const GtkTextIter      *location G_GNUC_UNUSED,
                     GtkTextIter            *start G_GNUC_UNUSED,
                     GtkTextIter            *end G_GNUC_UNUSED,
                     gpointer                data G_GNUC_UNUSED)
{
  /* Leave word and line selection to GTK. */
  stop_selection_scroll ((MdTextView *) view);
  return FALSE;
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
  G_OBJECT_CLASS (md_text_view_parent_class)->finalize (object);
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

static int
line_below_gap (GtkTextView       *view,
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
line_quote_info (const GtkTextIter *line_start,
                 int               *depth_out,
                 int               *base_out)
{
  int depth = 0, base = 0;
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (line_start);
  for (GSList *it = tags; it != NULL; it = it->next)
    {
      g_autofree gchar *name = NULL;
      g_object_get (it->data, "name", &name, NULL);
      int d = 0, b = 0;
      if (parse_quote_tag (name, &d, &b) && d >= depth)
        {
          depth = d;
          base = b;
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
    draw_quote_bar (snapshot, color, (float) (base + QUOTE_INDENT * l + 1),
                    (float) run_top[l], (float) bottom);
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
  gtk_text_buffer_get_start_iter (buffer, &iter);
  do
    {
      int depth = 0, base = 0;
      line_quote_info (&iter, &depth, &base);
      depth = MIN (depth, MAX_QUOTE_BARS);

      int y = 0, line_height = 0;
      gtk_text_view_get_line_yrange (view, &iter, &y, &line_height);
      gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_WIDGET, 0, y,
                                             NULL, &y);
      int gap = line_below_gap (view, &iter);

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

static void
md_text_view_set_streaming_cursor (GtkTextView *view,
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
      int gap = line_below_gap (view, &start);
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

  GdkRGBA color = inline_code_background (current_dark ());
  GtkTextIter iter;
  gtk_text_buffer_get_start_iter (buffer, &iter);
  while (!gtk_text_iter_is_end (&iter))
    {
      if (!gtk_text_iter_has_tag (&iter, code_tag))
        {
          if (!gtk_text_iter_forward_to_tag_toggle (&iter, code_tag))
            break;
          if (!gtk_text_iter_has_tag (&iter, code_tag))
            continue;
        }

      GtkTextIter span_end = iter;
      if (!gtk_text_iter_forward_to_tag_toggle (&span_end, code_tag))
        gtk_text_buffer_get_end_iter (buffer, &span_end);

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
on_selection_mark_set (GtkTextBuffer     *buffer,
                       const GtkTextIter *location G_GNUC_UNUSED,
                       GtkTextMark       *mark,
                       MdTextView        *view)
{
  if (mark != gtk_text_buffer_get_insert (buffer) &&
      mark != gtk_text_buffer_get_selection_bound (buffer))
    {
      return;
    }

  MdTextViewPrivate *priv = md_text_view_get_instance_private (view);
  GtkTextIter start, end;
  gboolean has_selection =
      gtk_text_buffer_get_selection_bounds (buffer, &start, &end);
  int cur_start = has_selection ? gtk_text_iter_get_line (&start) : 0;
  int cur_end = has_selection ? gtk_text_iter_get_line (&end) : 0;

  /* Invalidate deselected lines via a size-affecting tag because GTK's
     y-range cache invalidation can stop early when a taller paragraph precedes
     a shorter line, leaving stale selection render nodes on middle lines. */
  if (priv->had_selection && priv->sel_end_line > priv->sel_start_line &&
      (!has_selection || cur_start > priv->sel_start_line ||
       cur_end < priv->sel_end_line))
    {
      int max_line = gtk_text_buffer_get_line_count (buffer) - 1;
      int from_line = CLAMP (priv->sel_start_line, 0, max_line);
      int to_line = CLAMP (priv->sel_end_line, 0, max_line);
      GtkTextIter inv_start, inv_end;
      gtk_text_buffer_get_iter_at_line (buffer, &inv_start, from_line);
      gtk_text_buffer_get_iter_at_line (buffer, &inv_end, to_line);
      if (!gtk_text_iter_ends_line (&inv_end))
        gtk_text_iter_forward_to_line_end (&inv_end);
      if (!gtk_text_iter_equal (&inv_start, &inv_end))
        {
          if (priv->invalidate_tag == NULL)
            priv->invalidate_tag = gtk_text_buffer_create_tag (
                buffer, NULL, "pixels-above-lines", 0, NULL);
          gtk_text_buffer_remove_tag (buffer, priv->invalidate_tag, &inv_start,
                                      &inv_end);
        }
    }

  priv->had_selection = has_selection;
  priv->sel_start_line = cur_start;
  priv->sel_end_line = cur_end;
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

  g_signal_connect_object (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)),
                           "mark-set", G_CALLBACK (on_selection_mark_set), view,
                           0);

  g_signal_connect (view, "extend-selection", G_CALLBACK (on_extend_selection),
                    NULL);
}

typedef struct
{
  gchar       *name;
  GtkTextMark *mark;
} Scope;

typedef struct
{
  int      depth;
  gboolean pushed_scope;
} LiQuote;

typedef struct
{
  GtkBox         *box;
  GtkTextView    *view;
  GtkTextBuffer  *buffer;

  GPtrArray      *spans;  /* Track open inline tags. */
  GArray         *scopes; /* Track open paragraph scopes for list items,
                             headings, and quotes. */
  GArray         *ol_numbers;
  GArray         *li_quote_depths;
  int             list_depth;
  guint           item_number;
  int             quote_depth;
  gboolean        p_quoted;
  gboolean        h_quoted;
  int             last_block;

  gboolean        in_cell;
  GString        *cell;
  GString        *image_alt;
  gchar          *image_src;
  guint           image_depth;
  GString        *code;
  gchar          *code_lang;
  MD_ALIGN        cell_align;
  gboolean        cell_header;

  GtkGrid        *grid;
  unsigned        col_count;
  int             row_slot;
  int             col;

  GPtrArray      *record_widgets; /* Borrowed; tracks newly created tail
                                     widgets during streaming. */
  gboolean        defer_images;
} MdCtx;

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

static GtkTextTag *
get_tag (MdCtx       *ctx,
         const gchar *name)
{
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (ctx->buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup (table, name);
  if (tag != NULL)
    return tag;

  tag = gtk_text_buffer_create_tag (ctx->buffer, name, NULL);
  GdkRGBA grey = { 0.5, 0.5, 0.5, 1.0 };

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
      g_object_set (tag, "pixels-below-lines", atoi (name + 3), NULL);
    }
  else if (g_str_has_prefix (name, "item"))
    {
      gchar *end;
      int margin = (int) g_ascii_strtoll (name + 4, &end, 10);
      int width = atoi (end + 1);
      g_object_set (tag, "left-margin", margin + width, NULL);
    }
  else if (g_str_has_prefix (name, "marker"))
    {
      gchar *end;
      int margin = (int) g_ascii_strtoll (name + 6, &end, 10);
      int width = atoi (end + 1);
      g_object_set (tag, "left-margin", margin, "indent", -width,
                    "foreground-rgba", &grey, NULL);
    }
  else if (g_str_has_prefix (name, "quote"))
    {
      int depth = 0, base = 0;
      if (parse_quote_tag (name, &depth, &base))
        g_object_set (tag, "left-margin", base + QUOTE_INDENT * depth, NULL);
      if (ctx->view != NULL)
        {
          MdTextViewPrivate *priv =
              md_text_view_get_instance_private ((MdTextView *) ctx->view);
          priv->has_quotes = TRUE;
        }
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
  g_signal_connect_object (
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)), "changed",
      G_CALLBACK (defer_resize), view, G_CONNECT_SWAPPED);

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
  register_text_view (ctx->view);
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

/* Inserts text and applies the open inline tags (plus one extra tag) to it.
   A mark keeps the range valid across the insertion. */
static void
insert_text (MdCtx       *ctx,
             const gchar *text,
             gsize        n,
             GtkTextTag  *extra)
{
  ensure_view (ctx);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (ctx->buffer, &end);

  GtkTextMark *start =
      gtk_text_buffer_create_mark (ctx->buffer, NULL, &end, TRUE);
  gtk_text_buffer_insert (ctx->buffer, &end, text, (gint) n);

  GtkTextIter from, to;
  gtk_text_buffer_get_iter_at_mark (ctx->buffer, &from, start);
  gtk_text_buffer_get_end_iter (ctx->buffer, &to);
  for (guint i = 0; i < ctx->spans->len; i++)
    gtk_text_buffer_apply_tag (ctx->buffer, g_ptr_array_index (ctx->spans, i),
                               &from, &to);
  if (extra != NULL)
    gtk_text_buffer_apply_tag (ctx->buffer, extra, &from, &to);
  gtk_text_buffer_delete_mark (ctx->buffer, start);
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

static void
push_scope (MdCtx       *ctx,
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

static void
md_ctx_clear (MdCtx *ctx)
{
  while (ctx->scopes->len)
    pop_scope (ctx);
  g_ptr_array_unref (ctx->spans);
  g_array_unref (ctx->scopes);
  g_array_unref (ctx->ol_numbers);
  g_clear_pointer (&ctx->li_quote_depths, g_array_unref);
  g_string_free (ctx->cell, TRUE);
  if (ctx->image_alt != NULL)
    g_string_free (ctx->image_alt, TRUE);
  g_free (ctx->image_src);
  g_string_free (ctx->code, TRUE);
  g_free (ctx->code_lang);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (MdCtx, md_ctx_clear)

static void
flush_view (MdCtx *ctx)
{
  /* The scope keeps names across widgets; a mark and a tag belong to the
     current text buffer only. */
  for (guint i = 0; i < ctx->scopes->len; i++)
    finish_scope (ctx, &g_array_index (ctx->scopes, Scope, i));
  ctx->view = NULL;
  ctx->buffer = NULL;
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

static void
table_separator (MdCtx *ctx)
{
  GtkWidget *sep = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  const gchar *css = ctx->row_slot == 1 ? "table-head-sep" : "table-sep";
  gtk_widget_add_css_class (sep, css);
  gtk_widget_set_size_request (sep, -1, 1);
  gtk_grid_attach (ctx->grid, sep, 0, ctx->row_slot, (gint) ctx->col_count, 1);
}

static int
marker_width (GtkWidget   *view,
              const gchar *prefix)
{
  /* Match GtkTextView's separate marker run, including symbol fallback. */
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
  return PANGO_PIXELS (position.x);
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
  push_scope (ctx, tag_name);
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

  switch (type)
    {
    case MD_BLOCK_QUOTE:
      ctx->quote_depth++;
      break;

    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
      {
        break_line (ctx, ctx->list_depth > 0             ? "gap4"
                         : ctx->last_block == MD_BLOCK_H ? "gap8"
                                                         : "gap10");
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
                        (*counter)++);
          }
        else
          {
            g_strlcpy (marker, "•", sizeof marker);
          }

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

        /* Unique tags keep nested margins above their parent tags. */
        g_autofree gchar *item_tag =
            g_strdup_printf ("item%d-%d-%u", margin, width, ctx->item_number);
        push_scope (ctx, item_tag);
        g_autofree gchar *marker_tag =
            g_strdup_printf ("marker%d-%d-%u", margin, width,
                             ctx->item_number++);
        insert_text (ctx, prefix, strlen (prefix), get_tag (ctx, marker_tag));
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
        push_scope (ctx, tag_name);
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
            GtkWidget *card = gtk_widget_get_first_child (area);
            gtk_box_append (GTK_BOX (card), rule);
            if (ctx->record_widgets != NULL)
              g_ptr_array_add (ctx->record_widgets, rule);
          }
        else
          {
            gtk_widget_set_margin_top (rule, 4);
            append_card (ctx, rule);
          }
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
      }
      break;

    case MD_BLOCK_TABLE:
      {
        MD_BLOCK_TABLE_DETAIL *table = detail;
        GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
        ctx->grid = GTK_GRID (gtk_grid_new ());
        ctx->col_count = table != NULL ? table->col_count : 1;
        ctx->row_slot = 0;
        gtk_box_append (GTK_BOX (card), GTK_WIDGET (ctx->grid));
        int min_width = (int) MIN (ctx->col_count, 32u) * TABLE_MIN_COL_WIDTH;
        GtkWidget *area = md_hscroll_new (card, min_width);
        gtk_widget_add_css_class (area, "table-card");
        append_card (ctx, area);
      }
      break;

    case MD_BLOCK_TR:
      ctx->col = 0;
      if (ctx->row_slot > 0)
        {
          table_separator (ctx);
          ctx->row_slot++;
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
        append_card (ctx, code_card (ctx->code_lang, ctx->code->str));
        g_clear_pointer (&ctx->code_lang, g_free);
        g_string_truncate (ctx->code, 0);
      }
      break;

    case MD_BLOCK_TABLE:
      ctx->grid = NULL;
      break;

    case MD_BLOCK_TR:
      ctx->row_slot++;
      break;

    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
      {
        GtkWidget *label =
            cell_label (ctx->cell->str, ctx->cell_align, ctx->cell_header);
        if (ctx->col == 0)
          gtk_widget_set_margin_start (label, 0);
        if (ctx->col == (int) ctx->col_count - 1)
          gtk_widget_set_margin_end (label, 0);
        gtk_grid_attach (ctx->grid, label, ctx->col, ctx->row_slot, 1, 1);
      }
      ctx->col++;
      g_string_truncate (ctx->cell, 0);
      ctx->in_cell = FALSE;
      break;

    default:
      break;
    }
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
          g_string_append (cell, style->open);
        else
          g_ptr_array_add (ctx->spans, get_tag (ctx, style->tag));
      }
      break;
    case MD_SPAN_A:
      {
        MD_SPAN_A_DETAIL *link = detail;
        g_autofree gchar *href = link_href (&link->href);
        if (ctx->in_cell)
          {
            if (href != NULL)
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
        GtkTextTag *tag = gtk_text_buffer_create_tag (ctx->buffer, NULL, NULL);
        if (href != NULL)
          {
            GdkRGBA color = link_foreground (current_dark ());
            g_object_set (tag, "foreground-rgba", &color, "underline",
                          PANGO_UNDERLINE_SINGLE, NULL);
          }
        g_object_set_data_full (G_OBJECT (tag), "href",
                                g_steal_pointer (&href), g_free);
        g_ptr_array_add (ctx->spans, tag);
      }
      break;
    case MD_SPAN_IMG:
      if (ctx->in_cell)
        g_string_append (cell, "[");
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
on_leave_span (MD_SPANTYPE type,
               void       *detail,
               void       *ud)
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
          GtkWidget *widget = image_widget (ctx->image_src,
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
              g_autofree gchar *href =
                  link_href (&((MD_SPAN_A_DETAIL *) detail)->href);
              g_string_append (ctx->cell, href != NULL ? "</a>" : "</span>");
            }
          else
            {
              g_string_append (ctx->cell, SPAN_STYLES[type].close);
            }
        }
      else if (ctx->spans->len)
        g_ptr_array_remove_index (ctx->spans, ctx->spans->len - 1);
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

  if (ctx->last_block == MD_BLOCK_CODE || ctx->last_block == MD_BLOCK_HTML)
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

static void
restore_item_margin (GtkTextTag *tag,
                     gpointer    data)
{
  g_autofree gchar *name = NULL;
  g_object_get (tag, "name", &name, NULL);
  if (name == NULL)
    return;
  gpointer margin = g_hash_table_lookup (data, name);
  if (margin != NULL)
    g_object_set (tag, "left-margin", GPOINTER_TO_INT (margin), NULL);
}

void
md_refresh_fonts (GtkBox *box)
{
  g_autoptr (GHashTable) margins =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (GtkWidget *view = gtk_widget_get_first_child (GTK_WIDGET (box));
       view != NULL; view = gtk_widget_get_next_sibling (view))
    {
      if (!GTK_IS_TEXT_VIEW (view))
        continue;
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
      gtk_text_tag_table_foreach (gtk_text_buffer_get_tag_table (buffer),
                                  restore_item_margin, margins);
      GtkTextIter iter;
      gtk_text_buffer_get_start_iter (buffer, &iter);
      do
        {
          GtkTextTag *item = NULL, *parent = NULL, *marker = NULL;
          int quote_depth = 0, quote_base = 0;
          g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
          /* GTK returns tags in ascending priority, with child items last. */
          for (GSList *l = tags; l != NULL; l = l->next)
            {
              GtkTextTag *tag = l->data;
              g_autofree gchar *name = NULL;
              g_object_get (tag, "name", &name, NULL);
              if (name == NULL)
                continue;
              if (g_str_has_prefix (name, "item"))
                {
                  parent = item;
                  item = tag;
                }
              else if (g_str_has_prefix (name, "marker"))
                {
                  marker = tag;
                }
              else
                {
                  int d = 0, b = 0;
                  if (parse_quote_tag (name, &d, &b) && d >= quote_depth)
                    {
                      quote_depth = d;
                      quote_base = b;
                    }
                }
            }
          if (item == NULL || marker == NULL)
            continue;
          GtkTextIter end = iter;
          gtk_text_iter_forward_to_tag_toggle (&end, marker);
          g_autofree gchar *prefix =
              gtk_text_buffer_get_text (buffer, &iter, &end, FALSE);
          int width = marker_width (view, prefix);
          int margin = 0;
          if (parent != NULL)
            {
              g_object_get (parent, "left-margin", &margin, NULL);
              margin += (quote_depth > 0 && quote_base > 0)
                            ? QUOTE_INDENT * quote_depth
                            : 12;
            }
          else if (quote_depth > 0)
            {
              margin = QUOTE_INDENT * quote_depth;
            }
          g_object_set (marker, "left-margin", margin, "indent", -width,
                        NULL);
          g_object_set (item, "left-margin", margin + width, NULL);
          g_autofree gchar *name = NULL;
          g_object_get (item, "name", &name, NULL);
          g_hash_table_insert (margins, g_steal_pointer (&name),
                               GINT_TO_POINTER (margin + width));
        }
      while (gtk_text_iter_forward_line (&iter));
      defer_resize (view);
    }
}

static const MD_PARSER MD_STREAM_PARSER = {
  .abi_version = 0,
  .flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS |
           MD_FLAG_PERMISSIVEAUTOLINKS,
  .enter_block = on_enter_block,
  .leave_block = on_leave_block,
  .enter_span = on_enter_span,
  .leave_span = on_leave_span,
  .text = on_text,
  .debug_log = NULL,
  .syntax = NULL,
};

static void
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
  g_auto (MdCtx) ctx = {
    .box = box,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
  };

  const gchar *input = text != NULL ? text : "";
  md_parse_into_ctx (&ctx, input, strlen (input));

  /* A view inserted into a mapped container right after creation measures 0x0
     in this frame; requeue the layout for the next frame, or the reply stays
     blank. */
  defer_resize (GTK_WIDGET (box));
}

/* ---------- incremental streaming ---------- */

struct _MdStream
{
  GtkBox          *box;    /* Borrowed target container. */
  GtkWidget       *anchor; /* Borrowed last child before stream content. */

  gsize            committed;
  int              committed_last_block;
  guint            committed_item_number;

  GtkTextView     *tail_view;    /* Borrowed child of box. */
  GtkTextMark     *tail_mark;    /* Owned by tail_view's buffer. */
  GtkTextView     *cursor_view;  /* Borrowed child showing the live caret. */
  GPtrArray       *tail_widgets; /* Borrowed extra tail widgets. */

  GtkWidget       *live_code_card;
  GtkSourceBuffer *live_code_buffer;
  GtkWidget       *live_code_copy;
  gsize            live_code_start;
  gsize            live_code_inserted;
  gboolean         live_code_trailing_nl;
  gchar            live_fence_char;
  guint            live_fence_len;
};

static gboolean
line_is_blank (const gchar *line,
               gsize        len)
{
  for (gsize i = 0; i < len; i++)
    if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
      return FALSE;
  return TRUE;
}

/* Match a CommonMark top-level fenced code opener (0-3 leading spaces). */
static gboolean
parse_fence_open (const gchar  *line,
                  gsize         len,
                  gboolean      require_zero_indent,
                  gchar        *fence_char_out,
                  guint        *fence_len_out,
                  const gchar **lang_out,
                  gsize        *lang_len_out)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  if (require_zero_indent && i > 0)
    return FALSE;
  if (i >= len || (line[i] != '`' && line[i] != '~'))
    return FALSE;

  gchar ch = line[i];
  gsize start = i;
  while (i < len && line[i] == ch)
    i++;
  guint count = (guint) (i - start);
  if (count < 3)
    return FALSE;

  if (ch == '`')
    {
      for (gsize j = i; j < len; j++)
        if (line[j] == '`')
          return FALSE;
    }

  while (i < len && (line[i] == ' ' || line[i] == '\t'))
    i++;
  gsize lang_start = i;
  while (i < len && line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
    i++;

  if (fence_char_out != NULL)
    *fence_char_out = ch;
  if (fence_len_out != NULL)
    *fence_len_out = count;
  if (lang_out != NULL)
    *lang_out = line + lang_start;
  if (lang_len_out != NULL)
    *lang_len_out = i - lang_start;
  return TRUE;
}

static gboolean
is_fence_close (const gchar *line,
                gsize        len,
                gchar        fence_char,
                guint        fence_len)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  gsize start = i;
  while (i < len && line[i] == fence_char)
    i++;
  if (i - start < fence_len)
    return FALSE;
  while (i < len)
    {
      if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
      i++;
    }
  return TRUE;
}

/* Return TRUE if a partial trailing line could become a closing fence. */
static gboolean
is_potential_fence_close (const gchar *line,
                          gsize        len,
                          gchar        fence_char)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  gsize start = i;
  while (i < len && line[i] == fence_char)
    i++;
  if (i == start)
    return FALSE;
  while (i < len)
    {
      if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
      i++;
    }
  return TRUE;
}

static gboolean
line_continues_container (const gchar *line,
                          gsize        len)
{
  if (len == 0)
    return FALSE;
  if (line[0] == ' ' || line[0] == '\t' || line[0] == '>' || line[0] == '[')
    return TRUE;
  if ((line[0] == '-' || line[0] == '*' || line[0] == '+') &&
      (len == 1 || line[1] == ' ' || line[1] == '\t' || line[1] == '\r'))
    {
      return TRUE;
    }
  if (g_ascii_isdigit (line[0]))
    {
      gsize i = 0;
      while (i < len && i < 9 && g_ascii_isdigit (line[i]))
        i++;
      if (i < len && (line[i] == '.' || line[i] == ')') &&
          (i + 1 == len || line[i + 1] == ' ' || line[i + 1] == '\t' ||
           line[i + 1] == '\r'))
        {
          return TRUE;
        }
    }
  return FALSE;
}

/* Scan markdown[start..len) for the latest safe top-level block boundary. */
static gsize
find_commit_boundary (const gchar *text,
                      gsize        start,
                      gsize        len)
{
  gboolean in_fence = FALSE;
  gchar fence_char = 0;
  guint fence_len = 0;
  gboolean seen_content = FALSE;
  gboolean seen_blank = FALSE;
  gboolean in_container = FALSE;
  gsize blank_end = start;
  gsize best = start;
  gsize pos = start;

  while (pos < len)
    {
      const gchar *nl = memchr (text + pos, '\n', len - pos);
      gboolean complete = nl != NULL;
      gsize line_len = complete ? (gsize) (nl - (text + pos)) : len - pos;
      gsize next = complete ? pos + line_len + 1 : len;
      const gchar *line = text + pos;

      if (in_fence)
        {
          if (complete &&
              is_fence_close (line, line_len, fence_char, fence_len))
            {
              in_fence = FALSE;
              seen_content = FALSE;
              seen_blank = FALSE;
              in_container = FALSE;
              best = next;
            }
          pos = next;
          continue;
        }

      if (!complete)
        {
          /* Commit blocks before a blank line as soon as a new top-level block
             starts on the partial line. */
          if (seen_blank && !line_is_blank (line, line_len) &&
              !line_continues_container (line, line_len))
            {
              best = blank_end;
            }
          break;
        }

      if (line_is_blank (line, line_len))
        {
          if (seen_content)
            {
              seen_blank = TRUE;
              blank_end = next;
            }
          pos = next;
          continue;
        }

      gchar opened_char = 0;
      guint opened_len = 0;
      if (parse_fence_open (line, line_len, in_container, &opened_char,
                            &opened_len, NULL, NULL))
        {
          if (seen_blank)
            best = blank_end;
          else if (seen_content && !in_container)
            best = pos;
          in_fence = TRUE;
          fence_char = opened_char;
          fence_len = opened_len;
          seen_content = TRUE;
          seen_blank = FALSE;
          in_container = FALSE;
          pos = next;
          continue;
        }

      gboolean container = line_continues_container (line, line_len);
      if (seen_blank && !container)
        {
          best = blank_end;
          in_container = FALSE;
        }
      else if (container)
        {
          in_container = TRUE;
        }
      else if (line[0] == '#')
        {
          in_container = FALSE;
        }

      seen_content = TRUE;
      seen_blank = FALSE;
      pos = next;
    }

  return best;
}

static gboolean
has_link_reference_def (const gchar *text,
                        gsize        len)
{
  gboolean in_fence = FALSE;
  gchar fence_char = 0;
  guint fence_len = 0;
  gsize pos = 0;

  while (pos < len)
    {
      const gchar *nl = memchr (text + pos, '\n', len - pos);
      gsize line_len = nl != NULL ? (gsize) (nl - (text + pos)) : len - pos;
      gsize next = nl != NULL ? pos + line_len + 1 : len;
      const gchar *line = text + pos;

      if (in_fence)
        {
          if (is_fence_close (line, line_len, fence_char, fence_len))
            in_fence = FALSE;
          pos = next;
          continue;
        }

      if (parse_fence_open (line, line_len, FALSE, &fence_char, &fence_len,
                            NULL, NULL))
        {
          in_fence = TRUE;
          pos = next;
          continue;
        }

      gsize i = 0;
      while (i < line_len && line[i] == ' ' && i < 3)
        i++;
      if (i < line_len && line[i] == '[')
        {
          gsize close = i + 1;
          while (close < line_len && line[close] != ']')
            {
              if (line[close] == '\\' && close + 1 < line_len)
                close++;
              close++;
            }
          if (close > i + 1 && close + 1 < line_len && line[close] == ']' &&
              line[close + 1] == ':')
            {
              return TRUE;
            }
        }
      pos = next;
    }
  return FALSE;
}

/* Return TRUE if a trailing partial line looks like a fence opener being typed
   (e.g. "``" or "```py" without a newline yet). */
static gboolean
trailing_line_is_fence_prefix (const gchar *text,
                               gsize        len)
{
  gsize line_start = len;
  while (line_start > 0 && text[line_start - 1] != '\n')
    line_start--;
  const gchar *line = text + line_start;
  gsize line_len = len - line_start;

  gsize i = 0;
  while (i < line_len && line[i] == ' ' && i < 3)
    i++;
  if (i >= line_len || (line[i] != '`' && line[i] != '~'))
    return FALSE;
  gchar ch = line[i];
  gsize start = i;
  while (i < line_len && line[i] == ch)
    i++;
  gsize count = i - start;
  /* Two ticks alone at line start or three+ ticks with an info string. */
  if (count >= 3)
    return TRUE;
  return count >= 1 && i == line_len;
}

typedef struct
{
  const gchar *marker;
  gsize        content;
} InlineDelim;

static int
find_delim (const InlineDelim *delims,
            guint              count,
            const gchar       *marker)
{
  for (guint i = count; i > 0; i--)
    if (g_str_equal (delims[i - 1].marker, marker))
      return (int) (i - 1);
  return -1;
}

static void
pop_delim (InlineDelim *delims,
           guint       *count,
           int          index)
{
  if (index < 0 || (guint) index >= *count)
    return;
  for (guint i = (guint) index; i + 1 < *count; i++)
    delims[i] = delims[i + 1];
  (*count)--;
}

static void
push_delim (InlineDelim *delims,
            guint       *count,
            guint        capacity,
            const gchar *marker)
{
  if (*count >= capacity)
    return;
  delims[*count].marker = marker;
  delims[*count].content = 0;
  (*count)++;
}

static void
bump_delim_content (InlineDelim *delims,
                    guint        count)
{
  for (guint i = 0; i < count; i++)
    delims[i].content++;
}

/* Return an owned copy of tail with unclosed inline markers temporarily closed,
   or NULL when tail can be parsed as-is. */
static gchar *
close_incomplete_tail (const gchar *tail,
                       gsize        len)
{
  if (len == 0 || trailing_line_is_fence_prefix (tail, len))
    return NULL;

  /* Scan from the start of the last paragraph so earlier paragraphs in the
     tail do not leak unclosed state. */
  gsize scan = 0;
  for (gsize i = 0; i + 1 < len; i++)
    if (tail[i] == '\n' && tail[i + 1] == '\n')
      scan = i + 2;

  gsize code_ticks = 0;
  gsize code_content = 0;
  InlineDelim delims[8];
  guint delim_len = 0;
  gboolean in_link_url = FALSE;

  for (gsize i = scan; i < len;)
    {
      if (code_ticks > 0)
        {
          if (tail[i] == '`')
            {
              gsize run = 0;
              while (i + run < len && tail[i + run] == '`')
                run++;
              if (run == code_ticks)
                {
                  code_ticks = 0;
                  code_content = 0;
                }
              else
                {
                  code_content += run;
                }
              i += run;
              continue;
            }
          code_content++;
          i++;
          continue;
        }

      if (in_link_url)
        {
          if (tail[i] == ')' || tail[i] == '\n')
            in_link_url = FALSE;
          i++;
          continue;
        }

      if (tail[i] == '\\' && i + 1 < len)
        {
          bump_delim_content (delims, delim_len);
          i += 2;
          continue;
        }

      if (tail[i] == '`')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '`')
            run++;
          code_ticks = run;
          code_content = 0;
          i += run;
          continue;
        }

      if (tail[i] == ']' && i + 1 < len && tail[i + 1] == '(')
        {
          in_link_url = TRUE;
          i += 2;
          continue;
        }

      if (tail[i] == '~' && i + 1 < len && tail[i + 1] == '~')
        {
          int idx = find_delim (delims, delim_len, "~~");
          if (idx >= 0)
            pop_delim (delims, &delim_len, idx);
          else if (i + 2 < len && !g_ascii_isspace (tail[i + 2]))
            push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "~~");
          i += 2;
          continue;
        }

      if (tail[i] == '*')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '*')
            run++;
          if (run == 3)
            {
              int bold_idx = find_delim (delims, delim_len, "**");
              int em_idx = find_delim (delims, delim_len, "*");
              if (bold_idx >= 0 && em_idx >= 0)
                {
                  if (bold_idx > em_idx)
                    {
                      pop_delim (delims, &delim_len, bold_idx);
                      pop_delim (delims, &delim_len, em_idx);
                    }
                  else
                    {
                      pop_delim (delims, &delim_len, em_idx);
                      pop_delim (delims, &delim_len, bold_idx);
                    }
                }
              else if (i + 3 < len && !g_ascii_isspace (tail[i + 3]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "**");
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "*");
                }
            }
          else if (run == 2)
            {
              int idx = find_delim (delims, delim_len, "**");
              if (idx >= 0)
                pop_delim (delims, &delim_len, idx);
              else if (i + 2 < len && !g_ascii_isspace (tail[i + 2]))
                push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "**");
            }
          else if (run == 1)
            {
              int idx = find_delim (delims, delim_len, "*");
              if (idx >= 0 && i > scan && !g_ascii_isspace (tail[i - 1]))
                pop_delim (delims, &delim_len, idx);
              else if (i + 1 < len && !g_ascii_isspace (tail[i + 1]))
                push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "*");
            }
          i += run;
          continue;
        }

      if (tail[i] == '_')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '_')
            run++;
          gboolean prev_alnum = i > scan && g_ascii_isalnum (tail[i - 1]);
          gboolean next_alnum =
              i + run < len && g_ascii_isalnum (tail[i + run]);
          if (run == 2)
            {
              int idx = find_delim (delims, delim_len, "__");
              if (idx >= 0 && !next_alnum)
                {
                  pop_delim (delims, &delim_len, idx);
                }
              else if (!prev_alnum && i + 2 < len &&
                       !g_ascii_isspace (tail[i + 2]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "__");
                }
            }
          else if (run == 1)
            {
              int idx = find_delim (delims, delim_len, "_");
              if (idx >= 0 && !next_alnum && i > scan &&
                  !g_ascii_isspace (tail[i - 1]))
                {
                  pop_delim (delims, &delim_len, idx);
                }
              else if (!prev_alnum && i + 1 < len &&
                       !g_ascii_isspace (tail[i + 1]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "_");
                }
            }
          i += run;
          continue;
        }

      if (!g_ascii_isspace (tail[i]))
        bump_delim_content (delims, delim_len);
      i++;
    }

  gboolean close_code = code_ticks > 0 && code_content > 0;
  gboolean close_link = !close_code && in_link_url;
  gboolean close_delims = FALSE;
  if (!close_code)
    {
      for (guint i = 0; i < delim_len; i++)
        if (delims[i].content > 0)
          close_delims = TRUE;
    }

  if (!close_code && !close_delims && !close_link)
    return NULL;

  g_autoptr (GString) out = g_string_new_len (tail, (gssize) len);
  if (close_code)
    {
      for (gsize k = 0; k < code_ticks; k++)
        g_string_append_c (out, '`');
    }
  else
    {
      if (close_link)
        g_string_append_c (out, ')');
      for (guint i = delim_len; i > 0; i--)
        {
          if (delims[i - 1].content == 0)
            continue;
          const gchar *marker = delims[i - 1].marker;
          if (i == delim_len && !close_link && strlen (marker) == 2 &&
              len >= 2 && tail[len - 1] == marker[0] &&
              tail[len - 2] != marker[0])
            {
              g_string_append_c (out, marker[1]);
            }
          else
            {
              g_string_append (out, marker);
            }
        }
    }
  return g_string_free (g_steal_pointer (&out), FALSE);
}

static void
clear_line_gap_tags (GtkTextBuffer     *buffer,
                     const GtkTextIter *mark_iter)
{
  GtkTextIter line_start = *mark_iter;
  gtk_text_iter_set_line_offset (&line_start, 0);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&line_start);
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      GtkTextTag *tag = l->data;
      g_autofree gchar *name = NULL;
      g_object_get (tag, "name", &name, NULL);
      if (name != NULL && g_str_has_prefix (name, "gap"))
        gtk_text_buffer_remove_tag (buffer, tag, &line_start, mark_iter);
    }
}

static void
stream_set_cursor_view (MdStream    *stream,
                        GtkTextView *view)
{
  if (stream->cursor_view == view)
    return;
  if (stream->cursor_view != NULL)
    md_text_view_set_streaming_cursor (stream->cursor_view, FALSE);
  stream->cursor_view = view;
  if (stream->cursor_view != NULL)
    md_text_view_set_streaming_cursor (stream->cursor_view, TRUE);
}

static void
stream_clear_tail_widgets (MdStream *stream)
{
  for (guint i = 0; i < stream->tail_widgets->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (stream->tail_widgets, i);
      if (widget == (GtkWidget *) stream->cursor_view)
        stream->cursor_view = NULL;
      GtkWidget *parent = gtk_widget_get_parent (widget);
      if (parent != NULL && GTK_IS_BOX (parent))
        gtk_box_remove (GTK_BOX (parent), widget);
    }
  g_ptr_array_set_size (stream->tail_widgets, 0);
}

static void
stream_reset_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL || stream->tail_mark == NULL)
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  GtkTextIter from, end;
  gtk_text_buffer_get_iter_at_mark (buffer, &from, stream->tail_mark);
  gtk_text_buffer_get_end_iter (buffer, &end);
  if (!gtk_text_iter_equal (&from, &end))
    gtk_text_buffer_delete (buffer, &from, &end);
  gtk_text_buffer_get_iter_at_mark (buffer, &from, stream->tail_mark);
  if (!gtk_text_iter_is_start (&from))
    clear_line_gap_tags (buffer, &from);
}

static void
stream_drop_empty_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL)
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  if (gtk_text_buffer_get_char_count (buffer) > 0)
    return;
  if (stream->cursor_view == stream->tail_view)
    stream->cursor_view = NULL;
  if (stream->tail_mark != NULL)
    {
      gtk_text_buffer_delete_mark (buffer, stream->tail_mark);
      stream->tail_mark = NULL;
    }
  GtkWidget *widget = GTK_WIDGET (stream->tail_view);
  stream->tail_view = NULL;
  GtkWidget *parent = gtk_widget_get_parent (widget);
  if (parent != NULL && GTK_IS_BOX (parent))
    gtk_box_remove (GTK_BOX (parent), widget);
}

static void
stream_detach_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL)
    return;
  if (stream->cursor_view == stream->tail_view)
    stream_set_cursor_view (stream, NULL);
  if (stream->tail_mark != NULL)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
      gtk_text_buffer_delete_mark (buffer, stream->tail_mark);
      stream->tail_mark = NULL;
    }
  stream->tail_view = NULL;
}

static void
stream_live_code_set_text (MdStream    *stream,
                           const gchar *code,
                           gsize        len)
{
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (stream->live_code_buffer);
  if (len == stream->live_code_inserted)
    return;

  if (len < stream->live_code_inserted)
    {
      gsize display = len;
      stream->live_code_trailing_nl = display > 0 && code[display - 1] == '\n';
      if (stream->live_code_trailing_nl)
        display--;
      gtk_text_buffer_set_text (buffer, code, (gint) display);
      stream->live_code_inserted = len;
    }
  else
    {
      const gchar *delta = code + stream->live_code_inserted;
      gsize delta_len = len - stream->live_code_inserted;
      GtkTextIter end;
      gtk_text_buffer_get_end_iter (buffer, &end);
      if (stream->live_code_trailing_nl)
        {
          gtk_text_buffer_insert (buffer, &end, "\n", 1);
          stream->live_code_trailing_nl = FALSE;
        }
      if (delta_len > 0 && delta[delta_len - 1] == '\n')
        {
          delta_len--;
          stream->live_code_trailing_nl = TRUE;
        }
      if (delta_len > 0)
        gtk_text_buffer_insert (buffer, &end, delta, (gint) delta_len);
      stream->live_code_inserted = len;
    }

  if (stream->live_code_copy != NULL)
    g_object_set_data_full (G_OBJECT (stream->live_code_copy), "code",
                            g_strndup (code, len), g_free);
}

static void
stream_start_live_code (MdStream    *stream,
                        const gchar *lang,
                        gsize        lang_len,
                        gsize        code_start,
                        gchar        fence_char,
                        guint        fence_len)
{
  stream_clear_tail_widgets (stream);
  stream_reset_tail_view (stream);
  stream_drop_empty_tail_view (stream);
  stream_detach_tail_view (stream);

  g_autofree gchar *lang_copy =
      lang_len > 0 ? g_strndup (lang, lang_len) : NULL;
  GtkWidget *card = code_card_create (lang_copy, "", &stream->live_code_buffer,
                                      &stream->live_code_copy);
  gtk_box_append (stream->box, card);
  stream->live_code_card = card;
  stream->live_code_start = code_start;
  stream->live_code_inserted = 0;
  stream->live_code_trailing_nl = FALSE;
  stream->live_fence_char = fence_char;
  stream->live_fence_len = fence_len;
  defer_resize (GTK_WIDGET (stream->box));
}

static void
stream_finish_live_code (MdStream    *stream,
                         const gchar *code,
                         gsize        len,
                         gsize        commit_end)
{
  stream_live_code_set_text (stream, code, len);
  stream->live_code_card = NULL;
  stream->live_code_buffer = NULL;
  stream->live_code_copy = NULL;
  stream->live_code_start = 0;
  stream->live_code_inserted = 0;
  stream->live_code_trailing_nl = FALSE;
  stream->live_fence_char = 0;
  stream->live_fence_len = 0;
  stream->committed = commit_end;
  stream->committed_last_block = MD_BLOCK_CODE;
}

typedef struct
{
  gboolean active;
  gint     insert_offset;
  gint     bound_offset;
} SavedSelection;

static SavedSelection
save_committed_selection (MdStream *stream)
{
  SavedSelection saved = { 0 };
  if (stream->tail_view == NULL || stream->tail_mark == NULL)
    return saved;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  GtkTextIter sel_start, sel_end, limit;
  if (!gtk_text_buffer_get_selection_bounds (buffer, &sel_start, &sel_end))
    return saved;
  gtk_text_buffer_get_iter_at_mark (buffer, &limit, stream->tail_mark);
  if (gtk_text_iter_compare (&sel_end, &limit) > 0)
    return saved;

  GtkTextIter ins, bnd;
  gtk_text_buffer_get_iter_at_mark (buffer, &ins,
                                    gtk_text_buffer_get_insert (buffer));
  gtk_text_buffer_get_iter_at_mark (
      buffer, &bnd, gtk_text_buffer_get_selection_bound (buffer));
  saved.active = TRUE;
  saved.insert_offset = gtk_text_iter_get_offset (&ins);
  saved.bound_offset = gtk_text_iter_get_offset (&bnd);
  return saved;
}

static void
restore_committed_selection (GtkTextView          *view,
                             const SavedSelection *saved)
{
  if (!saved->active || view == NULL)
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter ins, bnd;
  gtk_text_buffer_get_iter_at_offset (buffer, &ins, saved->insert_offset);
  gtk_text_buffer_get_iter_at_offset (buffer, &bnd, saved->bound_offset);
  gtk_text_buffer_select_range (buffer, &ins, &bnd);
}

static void
stream_commit_range (MdStream    *stream,
                     const gchar *text,
                     gsize        end)
{
  if (end <= stream->committed)
    return;

  GtkTextView *prev_view = stream->tail_view;
  SavedSelection saved = save_committed_selection (stream);

  stream_clear_tail_widgets (stream);
  stream_reset_tail_view (stream);

  gboolean had_empty_tail = FALSE;
  if (stream->tail_view != NULL)
    {
      GtkTextBuffer *buf = gtk_text_view_get_buffer (stream->tail_view);
      had_empty_tail = gtk_text_buffer_get_char_count (buf) == 0;
    }

  g_auto (MdCtx) ctx = {
    .box = stream->box,
    .view = stream->tail_view,
    .buffer = stream->tail_view != NULL
                  ? gtk_text_view_get_buffer (stream->tail_view)
                  : NULL,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .item_number = stream->committed_item_number,
    .last_block = stream->committed_last_block,
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
  };

  md_parse_into_ctx (&ctx, text + stream->committed, end - stream->committed);

  /* Drop an unused empty prose view if the committed block was a card. */
  if (had_empty_tail && ctx.view != stream->tail_view)
    stream_drop_empty_tail_view (stream);

  if (ctx.view != NULL)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (ctx.view);
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter (buffer, &iter);
      if (stream->tail_view != ctx.view)
        {
          stream_detach_tail_view (stream);
          stream->tail_view = ctx.view;
          stream->tail_mark =
              gtk_text_buffer_create_mark (buffer, NULL, &iter, TRUE);
        }
      else if (stream->tail_mark != NULL)
        {
          gtk_text_buffer_move_mark (buffer, stream->tail_mark, &iter);
        }
      else
        {
          stream->tail_mark =
              gtk_text_buffer_create_mark (buffer, NULL, &iter, TRUE);
        }
    }
  else
    {
      stream_detach_tail_view (stream);
    }

  if (prev_view != NULL && (!had_empty_tail || ctx.view == prev_view))
    restore_committed_selection (prev_view, &saved);

  stream->committed = end;
  stream->committed_last_block = ctx.last_block;
  stream->committed_item_number = ctx.item_number;
  defer_resize (GTK_WIDGET (stream->box));
}

static void
stream_render_tail (MdStream    *stream,
                    const gchar *tail,
                    gsize        len,
                    gboolean     show_cursor)
{
  SavedSelection saved = save_committed_selection (stream);

  stream_clear_tail_widgets (stream);
  stream_reset_tail_view (stream);

  if (len == 0)
    {
      restore_committed_selection (stream->tail_view, &saved);
      stream_set_cursor_view (stream,
                              show_cursor ? stream->tail_view : NULL);
      return;
    }

  g_autofree gchar *closed = close_incomplete_tail (tail, len);
  const gchar *render_text = closed != NULL ? closed : tail;
  gsize render_len = closed != NULL ? strlen (closed) : len;

  gboolean reusing_view = stream->tail_view != NULL;
  g_auto (MdCtx) ctx = {
    .box = stream->box,
    .view = stream->tail_view,
    .buffer = stream->tail_view != NULL
                  ? gtk_text_view_get_buffer (stream->tail_view)
                  : NULL,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .item_number = stream->committed_item_number,
    .last_block = stream->committed_last_block,
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
    .record_widgets = stream->tail_widgets,
    .defer_images = TRUE,
  };

  md_parse_into_ctx (&ctx, render_text, render_len);

  /* Promote a freshly created first prose view into tail_view so subsequent
     frames update its buffer in place instead of recreating the widget. */
  if (!reusing_view && ctx.view != NULL && stream->tail_widgets->len == 1 &&
      g_ptr_array_index (stream->tail_widgets, 0) == GTK_WIDGET (ctx.view))
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (ctx.view);
      GtkTextIter start;
      gtk_text_buffer_get_start_iter (buffer, &start);
      stream->tail_view = ctx.view;
      stream->tail_mark =
          gtk_text_buffer_create_mark (buffer, NULL, &start, TRUE);
      g_ptr_array_set_size (stream->tail_widgets, 0);
      defer_resize (GTK_WIDGET (stream->box));
    }
  else if (stream->tail_widgets->len > 0)
    {
      defer_resize (GTK_WIDGET (stream->box));
    }

  restore_committed_selection (stream->tail_view, &saved);
  stream_set_cursor_view (stream, show_cursor ? ctx.view : NULL);
  if (ctx.view != NULL && show_cursor)
    gtk_widget_queue_draw (GTK_WIDGET (ctx.view));
}

MdStream *
md_stream_new (GtkBox *box)
{
  MdStream *stream = g_new0 (MdStream, 1);
  stream->box = box;
  stream->anchor = gtk_widget_get_last_child (GTK_WIDGET (box));
  stream->tail_widgets = g_ptr_array_new ();
  return stream;
}

void
md_stream_update (MdStream    *stream,
                  const gchar *markdown,
                  gsize        len,
                  gboolean     show_cursor)
{
  if (stream == NULL || markdown == NULL)
    return;

  /* If a live fenced code block is active, check whether its closing fence has
     arrived before advancing the rest of the document. */
  if (stream->live_code_card != NULL)
    {
      gsize pos = stream->live_code_start;
      gboolean closed = FALSE;
      gsize close_start = 0;
      gsize close_end = 0;

      while (pos < len)
        {
          const gchar *nl = memchr (markdown + pos, '\n', len - pos);
          if (nl == NULL)
            break;
          gsize line_len = (gsize) (nl - (markdown + pos));
          if (is_fence_close (markdown + pos, line_len,
                              stream->live_fence_char, stream->live_fence_len))
            {
              closed = TRUE;
              close_start = pos;
              close_end = pos + line_len + 1;
              break;
            }
          pos += line_len + 1;
        }

      if (!closed)
        {
          /* Hide a partial line that could become the closing fence. */
          gsize display_end = len;
          gsize last_line = stream->live_code_start;
          const gchar *last_nl = g_strrstr_len (
              markdown + stream->live_code_start,
              (gssize) (len - stream->live_code_start), "\n");
          if (last_nl != NULL)
            last_line = (gsize) (last_nl - markdown) + 1;
          if (last_line < len &&
              is_potential_fence_close (markdown + last_line, len - last_line,
                                        stream->live_fence_char))
            {
              display_end = last_line;
            }

          stream_live_code_set_text (stream, markdown + stream->live_code_start,
                                     display_end - stream->live_code_start);
          stream_set_cursor_view (stream, NULL);
          return;
        }

      stream_finish_live_code (stream, markdown + stream->live_code_start,
                               close_start - stream->live_code_start,
                               close_end);
    }

  gsize boundary = find_commit_boundary (markdown, stream->committed, len);
  if (boundary > stream->committed)
    stream_commit_range (stream, markdown, boundary);

  gsize tail_start = stream->committed;
  gsize tail_len = len - tail_start;

  /* Start a live code card as soon as a top-level fence opener finishes its
     header line. */
  const gchar *nl =
      tail_len > 0 ? memchr (markdown + tail_start, '\n', tail_len) : NULL;
  if (nl != NULL)
    {
      gsize header_len = (gsize) (nl - (markdown + tail_start));
      gchar fence_char = 0;
      guint fence_len = 0;
      const gchar *lang = NULL;
      gsize lang_len = 0;
      if (parse_fence_open (markdown + tail_start, header_len, FALSE,
                            &fence_char, &fence_len, &lang, &lang_len))
        {
          gsize code_start = tail_start + header_len + 1;
          stream_start_live_code (stream, lang, lang_len, code_start,
                                  fence_char, fence_len);
          md_stream_update (stream, markdown, len, show_cursor);
          return;
        }
    }

  stream_render_tail (stream, markdown + tail_start, tail_len, show_cursor);
}

static void
stream_clear_rendered (MdStream *stream)
{
  stream_set_cursor_view (stream, NULL);
  stream_detach_tail_view (stream);
  g_ptr_array_set_size (stream->tail_widgets, 0);
  stream->live_code_card = NULL;
  stream->live_code_buffer = NULL;
  stream->live_code_copy = NULL;

  GtkWidget *box_widget = GTK_WIDGET (stream->box);
  GtkWidget *child = stream->anchor != NULL
                         ? gtk_widget_get_next_sibling (stream->anchor)
                         : gtk_widget_get_first_child (box_widget);
  while (child != NULL)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (child);
      gtk_box_remove (stream->box, child);
      child = next;
    }
}

void
md_stream_finish (MdStream    *stream,
                  const gchar *markdown)
{
  if (stream == NULL)
    return;

  const gchar *input = markdown != NULL ? markdown : "";
  gsize len = strlen (input);

  /* Reference link definitions can retroactively affect committed paragraphs;
     fall back to a full render in that uncommon case. */
  if (stream->committed > 0 && has_link_reference_def (input, len))
    {
      stream_clear_rendered (stream);
      md_render (stream->box, input);
      md_stream_free (stream);
      return;
    }

  md_stream_update (stream, input, len, FALSE);

  if (stream->live_code_card != NULL)
    {
      /* Drop a trailing closing fence without a terminating newline if one is
         present at the end of the stream. */
      gsize code_end = len;
      gsize last_line = stream->live_code_start;
      const gchar *last_nl = g_strrstr_len (
          input + stream->live_code_start,
          (gssize) (len - stream->live_code_start), "\n");
      if (last_nl != NULL)
        last_line = (gsize) (last_nl - input) + 1;
      if (last_line < len &&
          is_fence_close (input + last_line, len - last_line,
                          stream->live_fence_char, stream->live_fence_len))
        {
          code_end = last_line;
        }

      stream_finish_live_code (stream, input + stream->live_code_start,
                               code_end - stream->live_code_start, len);
    }
  else if (len > stream->committed)
    {
      stream_commit_range (stream, input, len);
    }

  stream_drop_empty_tail_view (stream);
  stream_set_cursor_view (stream, NULL);
  md_stream_free (stream);
}

void
md_stream_free (MdStream *stream)
{
  if (stream == NULL)
    return;
  stream_set_cursor_view (stream, NULL);
  stream_detach_tail_view (stream);
  g_clear_pointer (&stream->tail_widgets, g_ptr_array_unref);
  g_free (stream);
}
