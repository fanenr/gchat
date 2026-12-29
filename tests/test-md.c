/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "i18n.h"
#include "image-private.h"
#include "md-private.h"

#include <adwaita.h>
#include <math.h>
#include <stdlib.h>

void
app_toast (const gchar *msg G_GNUC_UNUSED)
{
}

void
app_open_image_url (const gchar *url G_GNUC_UNUSED,
                    GdkTexture  *preview G_GNUC_UNUSED)
{
}

void
app_show_image_menu (GtkWidget  *widget G_GNUC_UNUSED,
                     gdouble     x G_GNUC_UNUSED,
                     gdouble     y G_GNUC_UNUSED,
                     GdkTexture *texture G_GNUC_UNUSED)
{
}

typedef struct
{
  const gchar *markdown, *text, *tag;
  gboolean     active;
} TagCase;

static gchar *
text_view_content (GtkWidget *view)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static void
drain_events (void)
{
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
}

static void
clear_box (GtkWidget *box)
{
  drain_events ();
  while (gtk_widget_get_first_child (box) != NULL)
    gtk_box_remove (GTK_BOX (box), gtk_widget_get_first_child (box));
  drain_events ();
}

static GtkWidget *
window_box_new (GtkWidget **window_out)
{
  GtkWidget *window = gtk_window_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child (GTK_WINDOW (window), box);
  *window_out = window;
  return box;
}

static void
window_box_destroy (GtkWidget *window,
                    GtkWidget *box)
{
  clear_box (box);
  gtk_window_set_child (GTK_WINDOW (window), NULL);
  gtk_window_destroy (GTK_WINDOW (window));
  drain_events ();
}

static void
allocate_box (GtkWidget *box,
              int        width,
              int        height)
{
  for (int pass = 0; pass < 2; pass++)
    {
      if (pass != 0)
        drain_events ();
      gtk_widget_measure (box, GTK_ORIENTATION_HORIZONTAL, -1,
                          NULL, NULL, NULL, NULL);
      gtk_widget_measure (box, GTK_ORIENTATION_VERTICAL, width,
                          NULL, NULL, NULL, NULL);
      gtk_widget_allocate (box, width, height, -1, NULL);
    }
}

static GtkTextTag *
link_tag_at_offset (GtkWidget *view,
                    gint       offset)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, offset);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
  GtkTextTag *link_tag = NULL;
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      if (g_object_get_data (G_OBJECT (l->data), "href") != NULL)
        link_tag = l->data;
    }
  return link_tag;
}

static const gchar *
link_href_at_offset (GtkWidget *view,
                     gint       offset)
{
  GtkTextTag *tag = link_tag_at_offset (view, offset);
  return tag != NULL ? g_object_get_data (G_OBJECT (tag), "href") : NULL;
}

static void
text_tags (gconstpointer data)
{
  const TagCase *test = data;
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), test->markdown);
  gboolean found = FALSE;
  for (GtkWidget *view = gtk_widget_get_first_child (box); view != NULL;
       view = gtk_widget_get_next_sibling (view))
    {
      if (!GTK_IS_TEXT_VIEW (view))
        continue;
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
      g_autofree gchar *text = text_view_content (view);
      const gchar *at = strstr (text, test->text);
      if (at != NULL)
        {
          GtkTextIter start;
          gtk_text_buffer_get_iter_at_offset (
              buffer, &start, g_utf8_pointer_to_offset (text, at));
          if (g_str_has_prefix (test->tag, "item"))
            {
              int depth = 0;
              g_autoptr (GSList) tags = gtk_text_iter_get_tags (&start);
              for (GSList *it = tags; it != NULL; it = it->next)
                {
                  g_autofree gchar *name = NULL;
                  g_object_get (it->data, "name", &name, NULL);
                  if (name != NULL && g_str_has_prefix (name, "item"))
                    depth++;
                }
              g_assert_cmpint (depth, ==, atoi (test->tag + 4));
            }
          else
            {
              GtkTextTag *tag = gtk_text_tag_table_lookup (
                  gtk_text_buffer_get_tag_table (buffer), test->tag);
              g_assert_nonnull (tag);
              g_assert_cmpint (gtk_text_iter_has_tag (&start, tag), ==,
                               test->active);
            }
          found = TRUE;
        }
    }
  g_assert_true (found);
  clear_box (box);
  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

static void
heading_styles (void)
{
  static const double scales[] = { 1.3, 1.2, 1.1, 1, 1, 1 };
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  for (guint i = 0; i < G_N_ELEMENTS (scales); i++)
    {
      g_autofree gchar *prefix = g_strnfill (i + 1, '#');
      g_autofree gchar *markdown =
          g_strdup_printf ("%s **Heading** `code`\n\nplain", prefix);
      md_render (GTK_BOX (box), markdown);
      GtkWidget *view = gtk_widget_get_first_child (box);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
      GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
      g_autofree gchar *name = g_strdup_printf ("h%u", i + 1);
      GtkTextTag *heading = gtk_text_tag_table_lookup (table, name);
      g_assert_nonnull (heading);
      double scale;
      int weight;
      g_object_get (heading, "scale", &scale, "weight", &weight, NULL);
      g_assert_cmpfloat (scale, ==, scales[i]);
      g_assert_cmpint (weight, ==, PANGO_WEIGHT_SEMIBOLD);
      GtkTextTag *bold = gtk_text_tag_table_lookup (table, "bold");
      GtkTextTag *code = gtk_text_tag_table_lookup (table, "code");
      g_object_get (bold, "weight", &weight, NULL);
      g_assert_cmpint (weight, ==, PANGO_WEIGHT_SEMIBOLD);
      g_assert_cmpint (gtk_text_tag_get_priority (heading), >,
                       gtk_text_tag_get_priority (bold));
      g_assert_cmpint (gtk_text_tag_get_priority (heading), >,
                       gtk_text_tag_get_priority (code));
      GtkTextIter start, end;
      gtk_text_buffer_get_start_iter (buffer, &start);
      g_assert_true (gtk_text_iter_has_tag (&start, heading));
      g_assert_true (gtk_text_iter_forward_search (
          &start, "plain", GTK_TEXT_SEARCH_TEXT_ONLY, &start, &end, NULL));
      g_assert_false (gtk_text_iter_has_tag (&start, heading));
      g_assert_false (gtk_text_iter_has_tag (&start, bold));
      clear_box (box);
    }
}

static void
quote_style (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), "> quoted text\n\noutside");
  GtkWidget *view = gtk_widget_get_first_child (box);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextTag *quote = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (buffer), "quote1");
  g_assert_nonnull (quote);
  gboolean foreground_set;
  int margin = 0;
  g_object_get (quote, "foreground-set", &foreground_set, "left-margin",
                &margin, NULL);
  g_assert_false (foreground_set);
  g_assert_cmpint (margin, ==, QUOTE_INDENT);
  MdTextViewPrivate *priv =
      md_text_view_get_private ((MdTextView *) view);
  g_assert_true (priv->has_quotes);
  g_autofree gchar *text = text_view_content (view);
  g_assert_cmpstr (text, ==, "quoted text\noutside");
  clear_box (box);

  /* Headings and lists inside a quote inherit quote tags without bar glyphs. */
  md_render (GTK_BOX (box),
             "> ## Heading\n>\n> - first\n> - second\n>\n>> nested\n");
  view = gtk_widget_get_first_child (box);
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  g_autofree gchar *rich = text_view_content (view);
  g_assert_cmpstr (rich, ==, "Heading\n• first\n• second\nnested");
  GtkTextIter iter;
  int depth = 0, base = 0;
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 0);
  md_line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  g_assert_cmpint (base, ==, 0);
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 1);
  md_line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 3);
  md_line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 2);

  /* Refreshing fonts keeps quoted list items indented past the quote bar. */
  md_refresh_fonts (GTK_BOX (box));
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 1);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
  int marker_margin = -1;
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      g_autofree gchar *name = NULL;
      g_object_get (l->data, "name", &name, NULL);
      if (name != NULL && g_str_has_prefix (name, "marker"))
        g_object_get (l->data, "left-margin", &marker_margin, NULL);
    }
  g_assert_cmpint (marker_margin, ==, QUOTE_INDENT);
  clear_box (box);

  /* A blockquote nested inside a list item offsets its bar past the item. */
  md_render (GTK_BOX (box), "- item\n\n  > quoted\n");
  view = gtk_widget_get_first_child (box);
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 1);
  md_line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  g_assert_cmpint (base, >, 0);
  clear_box (box);
}

typedef struct
{
  guint           count;
  guint           text_nodes;
  GdkRGBA         first_color;
  graphene_rect_t first_bounds;
  float           first_radius;
} ColorNodeStats;

static void
collect_color_nodes (GskRenderNode  *node,
                     float           clip_radius,
                     gboolean        rounded_only,
                     ColorNodeStats *stats)
{
  if (node == NULL)
    return;
  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_TEXT_NODE:
      stats->text_nodes++;
      return;
    case GSK_COLOR_NODE:
      if (!rounded_only || clip_radius > 0.0f)
        {
          if (stats->count == 0)
            {
              stats->first_color = *gsk_color_node_get_color (node);
              gsk_render_node_get_bounds (node, &stats->first_bounds);
              stats->first_radius = clip_radius;
            }
          stats->count++;
        }
      return;
    case GSK_CONTAINER_NODE:
      {
        guint n = gsk_container_node_get_n_children (node);
        for (guint i = 0; i < n; i++)
          {
            collect_color_nodes (gsk_container_node_get_child (node, i),
                                 clip_radius, rounded_only, stats);
          }
      }
      return;
    case GSK_TRANSFORM_NODE:
      collect_color_nodes (gsk_transform_node_get_child (node), clip_radius,
                           rounded_only, stats);
      return;
    case GSK_CLIP_NODE:
      collect_color_nodes (gsk_clip_node_get_child (node), clip_radius,
                           rounded_only, stats);
      return;
    case GSK_ROUNDED_CLIP_NODE:
      {
        const GskRoundedRect *clip = gsk_rounded_clip_node_get_clip (node);
        collect_color_nodes (gsk_rounded_clip_node_get_child (node),
                             clip->corner[0].width, rounded_only, stats);
      }
      return;
    case GSK_OPACITY_NODE:
      collect_color_nodes (gsk_opacity_node_get_child (node), clip_radius,
                           rounded_only, stats);
      return;
    default:
      return;
    }
}

static ColorNodeStats
snapshot_colors (GtkWidget *widget,
                 gboolean   rounded_only)
{
  ColorNodeStats stats = { 0 };
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GTK_WIDGET_GET_CLASS (widget)->snapshot (widget, snapshot);
  g_autoptr (GskRenderNode) node = gtk_snapshot_free_to_node (snapshot);
  collect_color_nodes (node, 0.0f, rounded_only, &stats);
  return stats;
}

static gchar *
extend_selection_text (GtkTextView            *view,
                       GtkTextExtendSelection  granularity,
                       const GtkTextIter      *location)
{
  GtkTextIter start, end;
  gboolean handled = FALSE;
  g_signal_emit_by_name (view, "extend-selection", granularity, location,
                         &start, &end, &handled);
  g_assert_true (handled);
  return gtk_text_buffer_get_text (gtk_text_view_get_buffer (view), &start,
                                   &end, FALSE);
}

static void
assert_paragraph_selection (GtkTextView *view,
                            int          line,
                            const gchar *expected)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter start, end;
  gtk_text_buffer_get_iter_at_line (buffer, &start, line);
  end = start;
  if (!gtk_text_iter_ends_line (&end))
    gtk_text_iter_forward_to_line_end (&end);

  int start_off = gtk_text_iter_get_offset (&start);
  int end_off = gtk_text_iter_get_offset (&end);
  int mid_off = start_off + (end_off - start_off) / 2;
  int offsets[] = { start_off, mid_off, end_off };
  for (guint i = 0; i < G_N_ELEMENTS (offsets); i++)
    {
      GtkTextIter loc;
      gtk_text_buffer_get_iter_at_offset (buffer, &loc, offsets[i]);
      g_autofree gchar *selected =
          extend_selection_text (view, GTK_TEXT_EXTEND_SELECTION_LINE, &loc);
      g_assert_cmpstr (selected, ==, expected);
    }
}

static void
paragraph_selection (void)
{
  const gchar *p0 = "Gatekeeper（苹果的应用程序安全验证机制）在运行该文件时，"
                    "不再弹出安全警告或阻止其执行。";
  g_autofree gchar *markdown = g_strdup_printf ("%s\n\n命令拆解", p0);

  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  md_render (GTK_BOX (box), markdown);
  gtk_widget_realize (window);
  allocate_box (box, 260, 400);

  GtkTextView *view = GTK_TEXT_VIEW (gtk_widget_get_first_child (box));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);

  /* Confirm the first paragraph wraps across multiple display lines. */
  GtkTextIter dl1;
  gtk_text_buffer_get_start_iter (buffer, &dl1);
  g_assert_true (gtk_text_view_forward_display_line (view, &dl1));
  g_assert_cmpint (gtk_text_iter_get_line (&dl1), ==, 0);

  /* Triple-click anywhere in a wrapped paragraph selects the whole paragraph
     without its trailing newline. */
  assert_paragraph_selection (view, 0, p0);
  g_autofree gchar *at_dl1 =
      extend_selection_text (view, GTK_TEXT_EXTEND_SELECTION_LINE, &dl1);
  g_assert_cmpstr (at_dl1, ==, p0);

  /* Final single-line paragraph at EOF. */
  assert_paragraph_selection (view, 1, "命令拆解");

  /* Word selection still delegates to GTK. */
  GtkTextIter word_loc;
  gtk_text_buffer_get_iter_at_offset (buffer, &word_loc, 4);
  g_autofree gchar *word =
      extend_selection_text (view, GTK_TEXT_EXTEND_SELECTION_WORD, &word_loc);
  g_assert_cmpstr (word, ==, "Gatekeeper");

  /* Plain GtkTextView with md_attach_paragraph_selection handles wrapped
     paragraphs and empty lines. */
  const gchar *plain_p0 = "苹果的应用程序安全验证机制在运行该文件时"
                          "不再弹出安全警告或阻止其执行。";
  g_autofree gchar *plain_text = g_strdup_printf ("%s\n\nend", plain_p0);
  GtkWidget *plain = gtk_text_view_new ();
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (plain), GTK_WRAP_WORD_CHAR);
  md_attach_paragraph_selection (GTK_TEXT_VIEW (plain));
  GtkTextBuffer *plain_buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (plain));
  gtk_text_buffer_set_text (plain_buf, plain_text, -1);
  gtk_box_append (GTK_BOX (box), plain);
  allocate_box (box, 260, 500);

  GtkTextIter plain_dl1;
  gtk_text_buffer_get_start_iter (plain_buf, &plain_dl1);
  g_assert_true (gtk_text_view_forward_display_line (GTK_TEXT_VIEW (plain),
                                                     &plain_dl1));
  g_assert_cmpint (gtk_text_iter_get_line (&plain_dl1), ==, 0);
  assert_paragraph_selection (GTK_TEXT_VIEW (plain), 0, plain_p0);
  assert_paragraph_selection (GTK_TEXT_VIEW (plain), 1, "");
  assert_paragraph_selection (GTK_TEXT_VIEW (plain), 2, "end");

  window_box_destroy (window, box);
  g_assert_cmpuint (md_text_view_count (), ==, 0);
}

static void
assert_quote_selection_clears (const gchar *markdown,
                               int          first_line,
                               int          end_line)
{
  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  md_render (GTK_BOX (box), markdown);
  gtk_widget_realize (window);
  allocate_box (box, 600, 400);

  GtkWidget *view = gtk_widget_get_first_child (box);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  guint baseline = snapshot_colors (view, FALSE).count;

  GtkTextIter start, end;
  gtk_text_buffer_get_iter_at_line (buffer, &start, first_line);
  if (end_line < 0)
    gtk_text_buffer_get_end_iter (buffer, &end);
  else
    gtk_text_buffer_get_iter_at_line (buffer, &end, end_line);
  gtk_text_buffer_select_range (buffer, &end, &start);
  /* GTK validates visible text during allocation, before snapshot. */
  allocate_box (box, 600, 400);
  g_assert_cmpuint (snapshot_colors (view, FALSE).count, >, baseline);

  gtk_text_buffer_place_cursor (buffer, &start);
  allocate_box (box, 600, 400);
  g_assert_cmpuint (snapshot_colors (view, FALSE).count, ==, baseline);

  window_box_destroy (window, box);
  g_assert_cmpuint (md_text_view_count (), ==, 0);
}

static void
quote_selection_invalidation (void)
{
  assert_quote_selection_clears ("如果指 AI Agent，中文可写“智能体”：\n\n"
                                 "> 开发了一个智能体（Agent）。\n"
                                 "> 构建了一个基于大模型的 Agent。\n"
                                 "> 设计并实现了一个 Agent 系统。\n\n"
                                 "简历/项目介绍里推荐：", 1, 4);

  /* Only bundled GTK guarantees the fix for a taller preceding line. */
  if (g_getenv ("GCHAT_TEST_BUNDLED_GTK") != NULL)
    {
      assert_quote_selection_clears ("> x\n> x\n# Title\n\n> x\n> x\n> x\n",
                                     3, -1);
    }
}

static void
theme_text_styles (void)
{
  AdwStyleManager *style = adw_style_manager_get_default ();
  AdwColorScheme previous = adw_style_manager_get_color_scheme (style);
  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_LIGHT);

  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  md_render (GTK_BOX (box), "`code` and [link](https://example.com)");
  gtk_widget_realize (window);
  allocate_box (box, 600, 200);

  GtkWidget *view = gtk_widget_get_first_child (box);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextTag *code = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (buffer), "code");
  g_assert_nonnull (code);

  gboolean bg_set = TRUE;
  g_object_get (code, "background-set", &bg_set, NULL);
  g_assert_false (bg_set);

  GtkTextIter code_start;
  gtk_text_buffer_get_start_iter (buffer, &code_start);
  GdkRectangle glyph_rect;
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &code_start,
                                   &glyph_rect);

  ColorNodeStats light = snapshot_colors (view, TRUE);
  g_assert_cmpuint (light.count, ==, 1);
  g_assert_cmpfloat_with_epsilon (light.first_color.red, 0.0f, 0.01f);
  g_assert_cmpfloat (light.first_radius, >, 0.0f);
  g_assert_cmpfloat (light.first_bounds.size.height, >=,
                     (float) glyph_rect.height);
  g_assert_cmpfloat (light.first_bounds.size.height, <=,
                     (float) glyph_rect.height + 6.0f);

  GtkTextTag *link_tag = link_tag_at_offset (view, 11);
  g_assert_nonnull (link_tag);

  g_autoptr (GdkRGBA) light_fg = NULL;
  g_object_get (link_tag, "foreground-rgba", &light_fg, NULL);
  g_assert_nonnull (light_fg);
  g_assert_cmpfloat (light_fg->red, <, 0.2f);

  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_DARK);
  ColorNodeStats dark = snapshot_colors (view, TRUE);
  g_assert_cmpuint (dark.count, ==, 1);
  g_assert_cmpfloat_with_epsilon (dark.first_color.red, 1.0f, 0.01f);

  g_autoptr (GdkRGBA) dark_fg = NULL;
  g_object_get (link_tag, "foreground-rgba", &dark_fg, NULL);
  g_assert_nonnull (dark_fg);
  g_assert_cmpfloat (dark_fg->red, >, 0.4f);

  /* Wrapped inline code draws one rounded pill per display line. */
  clear_box (box);
  md_render (GTK_BOX (box),
             "`alpha_beta_gamma_delta_epsilon_zeta_eta_theta_iota_kappa`");
  allocate_box (box, 140, 200);
  GtkWidget *wrapped = gtk_widget_get_first_child (box);
  g_assert_cmpuint (snapshot_colors (wrapped, TRUE).count, >=, 2);

  adw_style_manager_set_color_scheme (style, previous);
  window_box_destroy (window, box);
  g_assert_cmpuint (md_text_view_count (), ==, 0);
}

static void
table_wrapping_and_header (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box),
             "| Left | Center | Right |\n"
             "| :--- | :---: | ---: |\n"
             "| a | b | c |\n"
             "| d | e | f |\n");
  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkGrid *grid = GTK_GRID (gtk_widget_get_first_child (card));

  GtkWidget *h_left = gtk_grid_get_child_at (grid, 0, 0);
  GtkWidget *h_center = gtk_grid_get_child_at (grid, 1, 0);
  GtkWidget *h_right = gtk_grid_get_child_at (grid, 2, 0);
  GtkWidget *head_sep = gtk_grid_get_child_at (grid, 0, 1);
  GtkWidget *body_cell = gtk_grid_get_child_at (grid, 0, 2);
  GtkWidget *body_sep = gtk_grid_get_child_at (grid, 0, 3);

  g_assert_true (gtk_label_get_wrap (GTK_LABEL (h_left)));
  g_assert_true (gtk_label_get_wrap (GTK_LABEL (body_cell)));
  g_assert_cmpint (gtk_label_get_max_width_chars (GTK_LABEL (body_cell)), ==,
                   40);
  g_assert_cmpint (gtk_widget_get_valign (body_cell), ==, GTK_ALIGN_START);
  g_assert_cmpint (gtk_label_get_justify (GTK_LABEL (h_left)), ==,
                   GTK_JUSTIFY_LEFT);
  g_assert_cmpint (gtk_label_get_justify (GTK_LABEL (h_center)), ==,
                   GTK_JUSTIFY_CENTER);
  g_assert_cmpint (gtk_label_get_justify (GTK_LABEL (h_right)), ==,
                   GTK_JUSTIFY_RIGHT);
  g_assert_cmpint (gtk_widget_get_margin_start (h_left), ==, 0);
  g_assert_cmpint (gtk_widget_get_margin_end (h_left), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_start (h_center), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_end (h_center), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_start (h_right), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_end (h_right), ==, 0);
  g_assert_true (gtk_widget_has_css_class (head_sep, "table-head-sep"));
  g_assert_true (gtk_widget_has_css_class (body_sep, "table-sep"));
  clear_box (box);
}

static void
table_height_matches_grid (void)
{
  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  md_render (
      GTK_BOX (box),
      "| 模型 | 计费项 | 截图原价（单位：元 / 百万 tokens） | "
      "截图原价（单位：$ / 百万 tokens） |\n"
      "| :--- | :--- | :--- | :--- |\n"
      "| **MiniMax-M4** | 输入 | 5.00 元 | - |\n"
      "| | 输出 | 20.00 元 | - |\n"
      "| | 缓存读取 | 0.30 元 | - |\n"
      "| **GPT-6.2-Sol (短上下文)** | 输入 | - | $2.00 |\n"
      "| | 输出 | - | $10.00 |\n"
      "| | 读取缓存 | - | $0.10 |\n"
      "| | 写入缓存 | - | $2.50 |\n"
      "| **GPT-6.2-Sol (长上下文)** | 输入 | - | $4.00 |\n"
      "| | 输出 | - | $15.00 |\n"
      "| | 读取缓存 | - | $0.20 |\n"
      "| | 写入缓存 | - | $5.00 |\n\n"
      "---\n\n"
      "After table\n");
  gtk_widget_realize (window);
  drain_events ();

  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkWidget *grid = gtk_widget_get_first_child (card);
  g_assert_cmpint (gtk_widget_get_request_mode (area), ==,
                   GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH);

  static const int widths[] = { 680, 560, 500 };
  for (guint i = 0; i < G_N_ELEMENTS (widths); i++)
    {
      int w = widths[i];
      int box_min = 0, box_nat = 0;
      gtk_widget_measure (box, GTK_ORIENTATION_VERTICAL, w, &box_min, &box_nat,
                          NULL, NULL);
      gtk_widget_allocate (box, w, box_nat, -1, NULL);

      int area_min = 0, area_nat = 0;
      int card_min = 0, card_nat = 0;
      gtk_widget_measure (area, GTK_ORIENTATION_VERTICAL, w, &area_min,
                          &area_nat, NULL, NULL);
      /* A scrolling card can be wider than its viewport. Compare heights
         at the width GTK actually allocated to the wrapped cells. */
      int card_width = gtk_widget_get_width (card);
      g_assert_cmpint (card_width, >=, w);
      gtk_widget_measure (card, GTK_ORIENTATION_VERTICAL, card_width, &card_min,
                          &card_nat, NULL, NULL);
      g_assert_cmpint (area_min, ==, card_min);
      g_assert_cmpint (area_nat, ==, card_nat);

      graphene_rect_t area_bounds, grid_bounds;
      g_assert_true (gtk_widget_compute_bounds (area, box, &area_bounds));
      g_assert_true (gtk_widget_compute_bounds (grid, area, &grid_bounds));
      /* Only the 1 px trailing rule plus its 4 px bottom margin sits below. */
      g_assert_cmpfloat (area_bounds.size.height - grid_bounds.size.height, <=,
                         10.0f);
    }

  window_box_destroy (window, box);
}

static void
table_wide_horizontal_scroll (void)
{
  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  md_render (
      GTK_BOX (box),
      "| Col 1 | Col 2 | Col 3 | Col 4 | Col 5 | Col 6 | Col 7 | Col 8 |\n"
      "| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |\n"
      "| Value 100 | Value 200 | Value 300 | Value 400 | "
      "Value 500 | Value 600 | Value 700 | Value 800 |\n");
  gtk_widget_realize (window);
  drain_events ();

  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  int box_min = 0, box_nat = 0;
  gtk_widget_measure (box, GTK_ORIENTATION_VERTICAL, 500, &box_min, &box_nat,
                      NULL, NULL);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);

  g_assert_cmpint (gtk_widget_get_width (area), ==, 500);
  g_assert_cmpint (gtk_widget_get_width (card), >, 500);
  g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (area);
  g_autoptr (GtkEventController) scroll = NULL;
  for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr (GtkEventController) controller =
          g_list_model_get_item (controllers, i);
      if (GTK_IS_EVENT_CONTROLLER_SCROLL (controller))
        {
          scroll = g_steal_pointer (&controller);
          break;
        }
    }
  g_assert_nonnull (scroll);
  gboolean handled = FALSE;
  g_signal_emit_by_name (scroll, "scroll", 1.0, 0.0, &handled);
  g_assert_true (handled);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);
  graphene_rect_t card_bounds;
  g_assert_true (gtk_widget_compute_bounds (card, area, &card_bounds));
  g_assert_cmpfloat (card_bounds.origin.x, ==, -round (pow (500, 2.0 / 3.0)));
  g_signal_emit_by_name (scroll, "scroll", 0.0, 1.0, &handled);
  g_assert_false (handled);

  /* The right edge stops at the viewport, and vertical gestures propagate. */
  g_signal_emit_by_name (scroll, "scroll", 10000.0, 0.0, &handled);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);
  g_assert_true (gtk_widget_compute_bounds (card, area, &card_bounds));
  g_assert_cmpfloat (card_bounds.origin.x + card_bounds.size.width, ==, 500);
  g_signal_emit_by_name (scroll, "scroll", 1.0, 0.0, &handled);
  g_assert_false (handled);
  g_signal_emit_by_name (scroll, "scroll", 0.0, 80.0, &handled);
  g_assert_false (handled);

  /* A horizontal swipe can reverse at the edge with only vertical noise
     in the intervening event. None of it should scroll the transcript. */
  g_signal_emit_by_name (scroll, "scroll-begin");
  g_signal_emit_by_name (scroll, "scroll", 1.0, 0.2, &handled);
  g_assert_true (handled);
  g_signal_emit_by_name (scroll, "scroll", 0.0, -0.3, &handled);
  g_assert_true (handled);
  g_signal_emit_by_name (scroll, "scroll", -1.0, 0.1, &handled);
  g_assert_true (handled);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);
  g_assert_true (gtk_widget_compute_bounds (card, area, &card_bounds));
  g_assert_cmpfloat (card_bounds.origin.x + card_bounds.size.width, >, 500);
  g_signal_emit_by_name (scroll, "scroll-end");
  g_signal_emit_by_name (scroll, "scroll-begin");
  g_signal_emit_by_name (scroll, "scroll", 0.1, 1.0, &handled);
  g_assert_false (handled);
  g_signal_emit_by_name (scroll, "scroll-end");

  window_box_destroy (window, box);
}

static void
code_buffers_released (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  for (guint i = 0; i < 10; i++)
    {
      md_render (GTK_BOX (box), "```c\nint x;\n```\n");
      g_assert_cmpuint (md_code_buffer_count (), ==, 1);
      clear_box (box);
      g_assert_cmpuint (md_code_buffer_count (), ==, 0);
    }
}

static void
open_scopes_released (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  GtkTextMark *mark = NULL;

  {
    g_auto (MdCtx) ctx = md_ctx_new (GTK_BOX (box));
    md_push_scope (&ctx, "item0-12-0");
    mark = g_array_index (ctx.scopes, Scope, 0).mark;
    g_object_add_weak_pointer (G_OBJECT (mark), (gpointer *) &mark);
  }

  g_assert_null (mark);
  clear_box (box);
}

typedef struct
{
  const gchar *markdown, *expected;
} TextCase;

static void
list_paragraphs (gconstpointer data)
{
  const TextCase *test = data;
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), test->markdown);
  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  g_autofree gchar *text = text_view_content (view);
  g_assert_cmpstr (text, ==, test->expected);
  clear_box (box);
}

typedef struct
{
  const gchar *markdown, *header, *body, *body_markup;
} TableCase;

static void
table_cells (gconstpointer data)
{
  const TableCase *test = data;
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), test->markdown);
  GtkWidget *area = gtk_widget_get_first_child (box);
  g_assert_true (gtk_widget_has_css_class (area, "table-card"));
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkWidget *grid = gtk_widget_get_first_child (card);
  g_assert_true (GTK_IS_GRID (grid));
  GtkWidget *header = gtk_grid_get_child_at (GTK_GRID (grid), 0, 0);
  GtkWidget *body = gtk_grid_get_child_at (GTK_GRID (grid), 0, 2);
  g_assert_true (GTK_IS_LABEL (header));
  g_assert_true (GTK_IS_LABEL (body));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (header)), ==, test->header);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (body)), ==, test->body);
  g_assert_cmpint (gtk_widget_get_margin_start (header), ==, 0);
  g_assert_cmpint (gtk_widget_get_margin_end (header), ==, 0);
  g_assert_cmpint (gtk_widget_get_margin_start (body), ==, 0);
  g_assert_cmpint (gtk_widget_get_margin_end (body), ==, 0);
  g_assert_nonnull (strstr (gtk_label_get_label (GTK_LABEL (header)),
                            "weight=\"medium\""));
  if (test->body_markup != NULL)
    {
      g_assert_cmpstr (gtk_label_get_label (GTK_LABEL (body)), ==,
                       test->body_markup);
    }
  clear_box (box);
}

static void
link_targets (gconstpointer data)
{
  const TextCase *test = data;
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), test->markdown);
  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  g_assert_cmpstr (link_href_at_offset (view, 0), ==, test->expected);
  clear_box (box);
}

typedef struct
{
  const gchar *markdown, *content, *display;
} CodeBlockCase;

static void
code_block_content (gconstpointer data)
{
  const CodeBlockCase *test = data;
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), test->markdown);
  GtkWidget *card = gtk_widget_get_first_child (box);
  g_assert_true (gtk_widget_has_css_class (card, "code-card"));
  GtkWidget *copy =
      gtk_widget_get_last_child (gtk_widget_get_first_child (card));
  g_autofree gchar *copied = md_code_card_copy_text (copy);
  g_assert_cmpstr (copied, ==, test->content);
  GtkWidget *area = gtk_widget_get_last_child (card);
  GtkScrolledWindow *scroller =
      GTK_SCROLLED_WINDOW (gtk_widget_get_first_child (area));
  GtkWidget *view = gtk_scrolled_window_get_child (scroller);
  g_autofree gchar *text = text_view_content (view);
  g_assert_cmpstr (text, ==, test->display);
  clear_box (box);
}

static void
image_markup (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box),
             "before ![an *image* &amp; text](file:///tmp/x) after "
             "![](file:///tmp/y)");
  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, 7);
  GtkTextChildAnchor *anchor = gtk_text_iter_get_child_anchor (&iter);
  g_assert_nonnull (anchor);
  guint count = 0;
  GtkWidget **widgets = gtk_text_child_anchor_get_widgets (anchor, &count);
  g_assert_cmpuint (count, ==, 1);
  GtkWidget *label = gtk_widget_get_first_child (widgets[0]);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==,
                   "[an image & text]");
  g_free (widgets);
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, 15);
  anchor = gtk_text_iter_get_child_anchor (&iter);
  g_assert_nonnull (anchor);
  widgets = gtk_text_child_anchor_get_widgets (anchor, &count);
  g_assert_cmpuint (count, ==, 1);
  label = gtk_widget_get_first_child (widgets[0]);
  g_autofree gchar *empty_alt = g_strdup_printf ("[%s]", _ ("Image"));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, empty_alt);
  g_free (widgets);
  clear_box (box);
}

typedef struct
{
  int width, height;
  int expected_width, expected_height;
} ThumbnailCase;

static void
image_thumbnail_size (gconstpointer data)
{
  const ThumbnailCase *test = data;
  g_autoptr (GdkPixbuf) original = gdk_pixbuf_new (
      GDK_COLORSPACE_RGB, TRUE, 8, test->width, test->height);
  gdk_pixbuf_fill (original, 0xff0000ff);
  g_autofree gchar *png = NULL;
  gsize len;
  g_assert_true (gdk_pixbuf_save_to_buffer (original, &png, &len, "png", NULL,
                                            NULL));
  g_autoptr (GBytes) bytes = g_bytes_new_take (g_steal_pointer (&png), len);
  const gchar *mime = NULL;
  gint side = 0;
  g_autoptr (GdkPixbuf) thumbnail =
      decode_image (bytes, IMAGE_REMOTE, &mime, &side, NULL);
  g_assert_nonnull (thumbnail);
  g_assert_cmpstr (mime, ==, "image/png");
  g_assert_cmpint (side, ==, MAX (test->width, test->height));
  g_assert_cmpint (gdk_pixbuf_get_width (thumbnail), ==, test->expected_width);
  g_assert_cmpint (gdk_pixbuf_get_height (thumbnail), ==,
                   test->expected_height);
}

static void
image_urls (void)
{
  g_assert_true (md_image_url_allowed ("https://example.com/image.png"));
  g_assert_true (md_image_url_allowed ("HTTPS://example.com/a?x=1&y=2"));
  g_assert_false (md_image_url_allowed ("http://example.com/image.png"));
  g_assert_false (md_image_url_allowed ("file:///tmp/image.png"));
  g_assert_false (md_image_url_allowed ("data:image/png;base64,abc"));
  g_assert_false (md_image_url_allowed ("/image.png"));
  g_assert_false (md_image_url_allowed ("https://user:pass@example.com/x"));
}

static void
image_pixel_limit (void)
{
  g_assert_true (image_dimensions_valid (IMAGE_REMOTE, 4000, 4000));
  g_assert_false (image_dimensions_valid (IMAGE_REMOTE, 4001, 4000));
  g_assert_false (image_dimensions_valid (IMAGE_ATTACHMENT, 4001, 4000));
  g_assert_true (image_dimensions_valid (IMAGE_REMOTE, 8193, 1));
  g_assert_false (image_dimensions_valid (IMAGE_ATTACHMENT, 8193, 1));
}

static void
image_timeout (void)
{
  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  ImageRequest request = { .cancel = cancel, .timeout = 1 };
  g_assert_false (md_image_timed_out (&request));
  g_assert_true (g_cancellable_is_cancelled (cancel));
  g_assert_cmpuint (request.timeout, ==, 0);
}

static void
remote_image_policy (void)
{
  const gchar *url = "https://127.0.0.1:1/image.png";
  md_set_auto_load_images (FALSE);
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (md_image_widget (url, "test", TRUE));
  GtkWidget *button = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_BUTTON (button));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (button), ==, url);
  const gchar *label = gtk_button_get_label (GTK_BUTTON (button));
  g_assert_nonnull (strstr (label, "test"));
  GtkWidget *caption = gtk_button_get_child (GTK_BUTTON (button));
  g_assert_cmpint (gtk_label_get_ellipsize (GTK_LABEL (caption)), ==,
                   PANGO_ELLIPSIZE_NONE);
  g_autoptr (GtkWidget) long_alt = g_object_ref_sink (md_image_widget (
      url, "A detailed description of a trail along the coast", TRUE));
  GtkWidget *wide = gtk_widget_get_first_child (long_alt);
  GtkWidget *child = gtk_button_get_child (GTK_BUTTON (wide));
  g_assert_cmpint (gtk_label_get_ellipsize (GTK_LABEL (child)), ==,
                   PANGO_ELLIPSIZE_END);
  g_assert_cmpint (gtk_label_get_width_chars (GTK_LABEL (child)), >, 0);
  gint minimum, natural;
  gtk_widget_measure (box, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural,
                      NULL, NULL);
  g_assert_cmpint (minimum, ==, natural);
  g_autoptr (GtkWidget) plain =
      g_object_ref_sink (md_image_widget (url, "", TRUE));
  GtkWidget *other = gtk_widget_get_first_child (plain);
  g_assert_null (strstr (gtk_button_get_label (GTK_BUTTON (other)), "test"));
  g_assert_null (g_object_get_data (G_OBJECT (box), "image-cancel"));
  g_signal_emit_by_name (button, "clicked");
  g_assert_nonnull (g_object_get_data (G_OBJECT (box), "image-cancel"));
  md_set_auto_load_images (TRUE);
  g_autoptr (GtkWidget) live =
      g_object_ref_sink (md_image_widget (url, "test", FALSE));
  g_assert_null (g_object_get_data (G_OBJECT (live), "image-cancel"));
  g_autoptr (GtkWidget) automatic =
      g_object_ref_sink (md_image_widget (url, "test", TRUE));
  g_assert_nonnull (g_object_get_data (G_OBJECT (automatic), "image-cancel"));
  md_set_auto_load_images (FALSE);
}

static GdkPixbuf *
timeout_loader (const gchar  *url G_GNUC_UNUSED,
                GCancellable *cancel)
{
  while (!g_cancellable_is_cancelled (cancel))
    g_usleep (1000);
  return NULL;
}

static gboolean
md_wait_timed_out (gpointer data)
{
  gboolean *timed_out = data;
  *timed_out = TRUE;
  g_main_context_wakeup (NULL);
  return G_SOURCE_REMOVE;
}

static void
image_timeout_restores_button (void)
{
  md_set_auto_load_images (FALSE);
  md_set_image_loader (timeout_loader);
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (md_image_widget ("https://127.0.0.1:1/slow.png",
                                          "slow", TRUE));
  GtkWidget *button = gtk_widget_get_first_child (box);
  g_signal_emit_by_name (button, "clicked");
  g_assert_false (gtk_widget_get_sensitive (button));
  GCancellable *cancel = g_object_get_data (G_OBJECT (box), "image-cancel");
  g_assert_nonnull (cancel);
  /* Simulate md_image_timed_out () cancelling the active request. */
  g_cancellable_cancel (cancel);

  gboolean timed_out = FALSE;
  guint timeout = g_timeout_add (2000, md_wait_timed_out, &timed_out);
  while (!timed_out && !gtk_widget_get_sensitive (button))
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (timed_out);
  g_source_remove (timeout);
  g_assert_true (gtk_widget_get_sensitive (button));
  md_set_image_loader (NULL);
}

static void
image_cancel_on_destroy (void)
{
  GtkWidget *widget = g_object_ref_sink (
      md_image_widget ("file:///not-loaded", "alt", TRUE));
  md_start_image_request (widget, "http://127.0.0.1:1/image.png");
  GCancellable *cancel = g_object_ref (
      g_object_get_data (G_OBJECT (widget), "image-cancel"));
  g_object_unref (widget);
  g_assert_true (g_cancellable_is_cancelled (cancel));
  g_object_unref (cancel);
}

static GtkWidget *
code_card_source_view (GtkWidget *card)
{
  GtkWidget *area = gtk_widget_get_last_child (card);
  GtkWidget *scroller = gtk_widget_get_first_child (area);
  return gtk_scrolled_window_get_child (GTK_SCROLLED_WINDOW (scroller));
}

static GtkWidget *
code_card_copy_button (GtkWidget *card)
{
  GtkWidget *bar = gtk_widget_get_first_child (card);
  return gtk_widget_get_last_child (bar);
}

static void
code_first_paint (void)
{
  if (md_lookup_language ("yaml") == NULL)
    {
      g_test_skip ("YAML language definition unavailable");
      return;
    }
  g_autoptr (GtkWidget) card = g_object_ref_sink (
      md_code_card ("yaml", "hosts:\n  example.org:\n    user: 'foo'\n"));
  GtkWidget *view = code_card_source_view (card);
  /* GtkSourceView can defer highlighting, but the first frame must contain
     text even when the syntax engine has already parsed the buffer. */
  drain_events ();
  gtk_widget_allocate (view, 500, 180, -1, NULL);
  g_assert_cmpuint (snapshot_colors (view, FALSE).text_nodes, >, 0);
}

static void
stream_code_newlines (void)
{
  /* A hidden LF still belongs to the copy button. It becomes visible when
     another line arrives, even if a CRLF spans two updates. */
  static const struct
  {
    const gchar *chunk;
    const gchar *shown;
    const gchar *copied;
  } steps[] = {
    { "~~~c\nπ", "π", "π" },
    { "\n", "π", "π\n" },
    { "\n", "π\n", "π\n\n" },
    { "~", "π\n", "π\n\n" },
    { "x\r", "π\n\n~x", "π\n\n~x" },
    { "\n~~~", "π\n\n~x", "π\n\n~x\n" },
  };
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  g_autoptr (GString) text = g_string_new (NULL);
  MdStream *stream = md_stream_new (GTK_BOX (box));
  GtkWidget *card = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (steps); i++)
    {
      g_string_append (text, steps[i].chunk);
      md_stream_update (stream, text->str, text->len, TRUE);
      if (i == 0)
        card = gtk_widget_get_first_child (box);
      g_assert_true (gtk_widget_get_first_child (box) == card);
      GtkWidget *view = code_card_source_view (card);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
      g_assert_false (gtk_text_buffer_get_enable_undo (buffer));
      g_autofree gchar *shown = text_view_content (view);
      g_autofree gchar *copied =
          md_code_card_copy_text (code_card_copy_button (card));
      g_assert_cmpstr (shown, ==, steps[i].shown);
      g_assert_cmpstr (copied, ==, steps[i].copied);
    }
  md_stream_finish (stream, text->str);
  g_assert_true (gtk_widget_get_first_child (box) == card);
  g_autofree gchar *final =
      md_code_card_copy_text (code_card_copy_button (card));
  g_assert_cmpstr (final, ==, "π\n\n~x\n");
}

static void
stream_incremental (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *stream = md_stream_new (GTK_BOX (box));

  /* Phase 1: heading and unclosed inline formatting in the active tail. */
  const gchar *p1 = "# Heading\n\nSecond with **bold";
  md_stream_update (stream, p1, strlen (p1), TRUE);
  GtkWidget *prose = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (prose));
  g_assert_null (gtk_widget_get_next_sibling (prose));

  GtkTextBuffer *prose_buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (prose));
  g_assert_false (gtk_text_buffer_get_enable_undo (prose_buf));
  g_autofree gchar *t1 = text_view_content (prose);
  g_assert_cmpstr (t1, ==, "Heading\nSecond with bold");
  GtkTextTag *bold = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (prose_buf), "bold");
  g_assert_nonnull (bold);
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (prose_buf, &iter, 20);
  g_assert_true (gtk_text_iter_has_tag (&iter, bold));
  MdTextViewPrivate *priv =
      md_text_view_get_private ((MdTextView *) prose);
  g_assert_true (priv->streaming_cursor);

  /* Select inside the committed heading and verify tail updates keep it. */
  GtkTextIter s1, s2;
  gtk_text_buffer_get_iter_at_offset (prose_buf, &s1, 0);
  gtk_text_buffer_get_iter_at_offset (prose_buf, &s2, 7);
  gtk_text_buffer_select_range (prose_buf, &s1, &s2);

  /* Phase 2: grow active tail with unclosed inline code and link. */
  const gchar *p2 = "# Heading\n\nSecond with **bold** and `code";
  md_stream_update (stream, p2, strlen (p2), TRUE);
  g_assert_true (gtk_widget_get_first_child (box) == prose);
  g_assert_true (gtk_text_buffer_get_selection_bounds (prose_buf, &s1, &s2));
  g_assert_cmpint (gtk_text_iter_get_offset (&s1), ==, 0);
  g_assert_cmpint (gtk_text_iter_get_offset (&s2), ==, 7);
  g_autofree gchar *t2 = text_view_content (prose);
  g_assert_cmpstr (t2, ==, "Heading\nSecond with bold and code");

  /* Phase 3: fenced code block starts and streams into one live code card. */
  const gchar *p3 =
      "# Heading\n\nSecond with **bold** and `code`\n\n```python\nprint(1)\n";
  md_stream_update (stream, p3, strlen (p3), TRUE);
  g_assert_true (gtk_widget_get_first_child (box) == prose);
  GtkWidget *card = gtk_widget_get_next_sibling (prose);
  g_assert_nonnull (card);
  g_assert_true (gtk_widget_has_css_class (card, "code-card"));
  GtkWidget *code_widget = code_card_source_view (card);
  g_autofree gchar *c3 = text_view_content (code_widget);
  g_assert_cmpstr (c3, ==, "print(1)");
  g_assert_false (priv->streaming_cursor);

  /* Phase 4: append code plus a partial closing fence that stays hidden. */
  const gchar *p4 =
      "# Heading\n\nSecond with **bold** and `code`\n\n"
      "```python\nprint(1)\nprint(2)\n``";
  md_stream_update (stream, p4, strlen (p4), TRUE);
  g_assert_true (gtk_widget_get_next_sibling (prose) == card);
  g_autofree gchar *c4 = text_view_content (code_widget);
  g_assert_cmpstr (c4, ==, "print(1)\nprint(2)");

  /* Phase 5: close the fence and stream a trailing paragraph. */
  const gchar *final_md =
      "# Heading\n\nSecond with **bold** and `code`\n\n"
      "```python\nprint(1)\nprint(2)\n```\n\nAfter code.";
  md_stream_finish (stream, final_md);
  g_assert_true (gtk_widget_get_first_child (box) == prose);
  g_assert_true (gtk_widget_get_next_sibling (prose) == card);
  GtkWidget *after = gtk_widget_get_next_sibling (card);
  g_assert_true (GTK_IS_TEXT_VIEW (after));
  g_assert_null (gtk_widget_get_next_sibling (after));

  g_autofree gchar *c_final = text_view_content (code_widget);
  g_assert_cmpstr (c_final, ==, "print(1)\nprint(2)");
  g_autofree gchar *copied =
      md_code_card_copy_text (code_card_copy_button (card));
  g_assert_cmpstr (copied, ==, "print(1)\nprint(2)\n");
  g_autofree gchar *after_text = text_view_content (after);
  g_assert_cmpstr (after_text, ==, "After code.");
  MdTextViewPrivate *after_priv =
      md_text_view_get_private ((MdTextView *) after);
  g_assert_false (after_priv->streaming_cursor);

  /* Compare against a fresh full md_render of the same document. */
  g_autoptr (GtkWidget) ref_box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (ref_box), final_md);
  GtkWidget *ref_prose = gtk_widget_get_first_child (ref_box);
  GtkWidget *ref_card = gtk_widget_get_next_sibling (ref_prose);
  GtkWidget *ref_after = gtk_widget_get_next_sibling (ref_card);
  g_autofree gchar *prose_final = text_view_content (prose);
  g_autofree gchar *ref_prose_text = text_view_content (ref_prose);
  g_assert_cmpstr (prose_final, ==, ref_prose_text);
  g_autofree gchar *ref_after_text = text_view_content (ref_after);
  g_assert_cmpstr (after_text, ==, ref_after_text);

  clear_box (box);
  clear_box (ref_box);
  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

static void
stream_reference_links (void)
{
  const gchar *full =
      "Visit [site][ref].\n\nNext paragraph\n\n[ref]: https://example.com\n";
  g_autoptr (GtkWidget) ref_box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (ref_box), full);
  g_autofree gchar *expected =
      text_view_content (gtk_widget_get_first_child (ref_box));

  /* Test finishing both after a block commit and while committed == 0. */
  static const gsize prefixes[] = { 34, 4 };
  for (guint i = 0; i < G_N_ELEMENTS (prefixes); i++)
    {
      g_autoptr (GtkWidget) box =
          g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
      /* Pre-existing children such as reasoning must be preserved. */
      GtkWidget *anchor = gtk_label_new ("reasoning");
      gtk_box_append (GTK_BOX (box), anchor);

      MdStream *stream = md_stream_new (GTK_BOX (box));
      md_stream_update (stream, full, prefixes[i], TRUE);
      md_stream_finish (stream, full);

      g_assert_true (gtk_widget_get_first_child (box) == anchor);
      GtkWidget *view = gtk_widget_get_next_sibling (anchor);
      g_assert_true (GTK_IS_TEXT_VIEW (view));
      g_autofree gchar *actual = text_view_content (view);
      g_assert_cmpstr (actual, ==, expected);
      g_assert_cmpstr (actual, ==, "Visit site.\nNext paragraph");
      g_assert_cmpstr (link_href_at_offset (view, 7), ==,
                       "https://example.com");
      clear_box (box);
    }
  clear_box (ref_box);
}

static void
stream_link_tag_reuse (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *stream = md_stream_new (GTK_BOX (box));
  const gchar *markdown =
      "Read [One](https://example.com/1), [Two](https://example.com/2), and "
      "[Three](https://example.com/3) while streaming extra words across many "
      "incremental updates without committing the paragraph.";
  gsize total = strlen (markdown);
  for (gsize pos = 3; pos < total; pos += 3)
    md_stream_update (stream, markdown, pos, TRUE);
  md_stream_finish (stream, markdown);

  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
  g_assert_cmpint (gtk_text_tag_table_get_size (table), <=, 10);
  g_assert_cmpstr (link_href_at_offset (view, 6), ==, "https://example.com/1");
  clear_box (box);
}

static void
stream_containers_reuse (void)
{
  /* Verify streaming table reuse, nested code-card reuse, and top-level list
     item freezing match a full md_render without widget churn or tag bloat. */
  const gchar *table_md =
      "| Col1 | Col2 | Col3 |\n"
      "| --- | --- | --- |\n"
      "| A1 | **B1** | `C1` |\n"
      "| A2 | **B2** | `C2` |\n"
      "| A3 | **B3** | `C3` |\n";
  g_autoptr (GtkWidget) tbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ts = md_stream_new (GTK_BOX (tbox));
  GtkWidget *first_table = NULL;
  const gchar *body_start = strstr (table_md, "| A1");
  gsize header_ready = (gsize) (body_start - table_md);
  for (gsize pos = 10; pos < strlen (table_md); pos += 7)
    {
      md_stream_update (ts, table_md, pos, TRUE);
      if (pos < header_ready)
        continue;
      for (GtkWidget *child = gtk_widget_get_first_child (tbox); child != NULL;
           child = gtk_widget_get_next_sibling (child))
        {
          if (gtk_widget_has_css_class (child, "table-card"))
            {
              if (first_table == NULL)
                first_table = child;
              else
                g_assert_true (child == first_table);
            }
        }
    }
  md_stream_finish (ts, table_md);
  g_assert_nonnull (first_table);
  g_assert_true (gtk_widget_get_first_child (tbox) == first_table);
  clear_box (tbox);

  const gchar *nested_md =
      "- Step 1\n\n  ```c\n  int a = 1;\n  int b = 2;\n  int c = 3;\n  ```\n";
  g_autoptr (GtkWidget) nbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ns = md_stream_new (GTK_BOX (nbox));
  GtkWidget *first_card = NULL;
  for (gsize pos = 12; pos < strlen (nested_md); pos += 5)
    {
      md_stream_update (ns, nested_md, pos, TRUE);
      for (GtkWidget *c = gtk_widget_get_first_child (nbox); c != NULL;
           c = gtk_widget_get_next_sibling (c))
        {
          if (gtk_widget_has_css_class (c, "code-card"))
            {
              if (first_card == NULL)
                first_card = c;
              else
                g_assert_true (c == first_card);
            }
        }
    }
  md_stream_finish (ns, nested_md);
  g_assert_nonnull (first_card);
  g_autofree gchar *code_text =
      text_view_content (code_card_source_view (first_card));
  g_assert_cmpstr (code_text, ==, "int a = 1;\nint b = 2;\nint c = 3;");
  clear_box (nbox);

  g_autoptr (GString) list_md = g_string_new ("");
  for (int i = 1; i <= 20; i++)
    g_string_append_printf (list_md, "%d. Item %d with **bold**\n", i, i);
  g_autoptr (GtkWidget) lbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ls = md_stream_new (GTK_BOX (lbox));
  for (gsize pos = 8; pos < list_md->len; pos += 11)
    md_stream_update (ls, list_md->str, pos, TRUE);
  md_stream_finish (ls, list_md->str);

  g_autoptr (GtkWidget) ref_lbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (ref_lbox), list_md->str);
  GtkWidget *lview = gtk_widget_get_first_child (lbox);
  GtkWidget *rview = gtk_widget_get_first_child (ref_lbox);
  g_autofree gchar *ltext = text_view_content (lview);
  g_autofree gchar *rtext = text_view_content (rview);
  g_assert_cmpstr (ltext, ==, rtext);
  GtkTextBuffer *lbuf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (lview));
  GtkTextBuffer *rbuf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (rview));
  int ltags =
      gtk_text_tag_table_get_size (gtk_text_buffer_get_tag_table (lbuf));
  int rtags =
      gtk_text_tag_table_get_size (gtk_text_buffer_get_tag_table (rbuf));
  g_assert_cmpint (ltags, ==, rtags);
  g_assert_cmpint (ltags, <, 40);
  clear_box (lbox);
  clear_box (ref_lbox);
  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

static void
stream_unclosed_code_finish (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *stream = md_stream_new (GTK_BOX (box));
  const gchar *partial = "```c\nint x = 1;\n```";
  md_stream_update (stream, partial, 14, TRUE);
  md_stream_finish (stream, partial);

  GtkWidget *card = gtk_widget_get_first_child (box);
  g_assert_nonnull (card);
  g_assert_true (gtk_widget_has_css_class (card, "code-card"));
  g_autofree gchar *shown = text_view_content (code_card_source_view (card));
  g_assert_cmpstr (shown, ==, "int x = 1;");
  g_autofree gchar *copied =
      md_code_card_copy_text (code_card_copy_button (card));
  g_assert_cmpstr (copied, ==, "int x = 1;\n");
  clear_box (box);
  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

static void
stream_block_parity (void)
{
  static const gchar *const cases[] = {
    "<pre>\nalpha\n\n**beta**\n</pre>\n",
    "<PRE class='demo'>\n\n- a\n- b\n</PRE>\n",
    "<!-- first\n\nsecond -->\n",
    "1. [x] first\n2. second\n3. third\n",
    "```c\nabc",
    "  ```c\n  abc  ",
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      const gchar *text = cases[i];
      g_autoptr (GtkWidget) ref =
          g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
      md_render (GTK_BOX (ref), text);
      GtkWidget *expected = gtk_widget_get_first_child (ref);
      g_assert_null (gtk_widget_get_next_sibling (expected));
      for (gsize step = 1; step <= 9; step += 4)
        {
          g_autoptr (GtkWidget) box =
              g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
          MdStream *stream = md_stream_new (GTK_BOX (box));
          for (gsize pos = step; pos < strlen (text); pos += step)
            md_stream_update (stream, text, pos, TRUE);
          md_stream_finish (stream, text);
          GtkWidget *actual = gtk_widget_get_first_child (box);
          g_assert_nonnull (actual);
          g_assert_null (gtk_widget_get_next_sibling (actual));
          if (GTK_IS_TEXT_VIEW (expected))
            {
              g_assert_true (GTK_IS_TEXT_VIEW (actual));
              g_autofree gchar *list = text_view_content (actual);
              g_autofree gchar *full = text_view_content (expected);
              g_assert_cmpstr (list, ==, full);
              g_assert_nonnull (strstr (list, "2. second\n3. third"));
            }
          else
            {
              g_assert_true (gtk_widget_has_css_class (actual, "code-card"));
              g_autofree gchar *code =
                  md_code_card_copy_text (code_card_copy_button (actual));
              g_autofree gchar *full =
                  md_code_card_copy_text (code_card_copy_button (expected));
              g_assert_cmpstr (code, ==, full);
            }
        }
    }
}

/* Compare both the displayed prose and the exact bytes copied from cards. */
static void
assert_same_blocks (GtkWidget *actual,
                    GtkWidget *expected)
{
  GtkWidget *a = gtk_widget_get_first_child (actual);
  GtkWidget *b = gtk_widget_get_first_child (expected);
  while (b != NULL)
    {
      g_assert_nonnull (a);
      g_assert_true (G_OBJECT_TYPE (a) == G_OBJECT_TYPE (b));
      gboolean prose = GTK_IS_TEXT_VIEW (b);
      g_autofree gchar *left = prose
          ? text_view_content (a)
          : md_code_card_copy_text (code_card_copy_button (a));
      g_autofree gchar *right = prose
          ? text_view_content (b)
          : md_code_card_copy_text (code_card_copy_button (b));
      g_assert_cmpstr (left, ==, right);
      a = gtk_widget_get_next_sibling (a);
      b = gtk_widget_get_next_sibling (b);
    }
  g_assert_null (a);
}

static void
stream_html_boundaries (void)
{
  static const struct
  {
    const gchar *prefix;
    const gchar *tail;
  } cases[] = {
    { "    <pre>\n\nfirst\n\n", "second\n" },
    { "\t<!-- demo\n\nfirst\n\n", "second\n" },
    { "first\n\n", "<pre>\ntext\n\n**literal\n" },
    { "first\n\n", "   <pre>\n\nnot prose\n" },
    { "> <pre>\n> raw\n\nfirst\n\n", "second\n" },
    { "> <!DOCTYPE html\n> example\n> >\n\n", "after\n" },
    { "", "> <!DOCTYPE html\n> **literal\n" },
    { "- <pre>\n  raw\n\nfirst\n\n", "second\n" },
    { "first\n\n<pre>\nraw\n</pre>\n\n", "<!-- next\n\nraw\n" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree gchar *text = g_strconcat (cases[i].prefix, cases[i].tail,
                                            NULL);
      g_autoptr (GtkWidget) ref =
          g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
      md_render (GTK_BOX (ref), text);
      gsize len = strlen (text);
      const gsize steps[] = { 1, 5, len };
      for (guint j = 0; j < G_N_ELEMENTS (steps); j++)
        {
          g_test_message ("case %u, step %zu", i, steps[j]);
          g_autoptr (GtkWidget) box =
              g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
          MdStream *stream = md_stream_new (GTK_BOX (box));
          for (gsize n = steps[j]; n < len; n += steps[j])
            md_stream_update (stream, text, n, TRUE);
          md_stream_update (stream, text, len, TRUE);
          g_assert_cmpuint (md_stream_committed (stream), ==,
                            strlen (cases[i].prefix));
          assert_same_blocks (box, ref);
          md_stream_finish (stream, text);
          assert_same_blocks (box, ref);
        }
    }
}

static void
stream_inline_closure (void)
{
  static const TextCase cases[] = {
    { "*italic", "*italic*" },
    { "_italic", "_italic_" },
    { "__bold", "__bold__" },
    { "**bold *both", "**bold *both***" },
    { "***both", "***both***" },
    { "**bold*", "**bold**" },
    { "~~del~", "~~del~~" },
    { "* list item", NULL },
    { "2 * 3", NULL },
    { "foo_bar_baz", NULL },
    { "[site](https://example.com/a_b", "[site](https://example.com/a_b)" },
    { "`code *unclosed", "`code *unclosed`" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree gchar *closed =
          md_close_incomplete_tail (cases[i].markdown,
                                    strlen (cases[i].markdown));
      g_assert_cmpstr (closed, ==, cases[i].expected);
    }

  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *stream = md_stream_new (GTK_BOX (box));
  const gchar *partial = "Lead *emph";
  md_stream_update (stream, partial, strlen (partial), TRUE);
  GtkWidget *view = gtk_widget_get_first_child (box);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  g_autofree gchar *text = text_view_content (view);
  g_assert_cmpstr (text, ==, "Lead emph");
  GtkTextTag *italic = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (buffer), "italic");
  g_assert_nonnull (italic);
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, 6);
  g_assert_true (gtk_text_iter_has_tag (&iter, italic));
  md_stream_finish (stream, "Lead *emph*");
  clear_box (box);
}

static void
stream_hr_between_lists (void)
{
  gchar kind = 0;
  gint64 num = 0;
  g_assert_true (md_is_thematic_break ("- - -", 5));
  g_assert_true (md_is_thematic_break ("* * *", 5));
  g_assert_true (md_is_thematic_break ("  ___  ", 7));
  g_assert_false (md_is_thematic_break ("- item", 6));
  g_assert_false (md_parse_top_list_item ("- - -", 5, &kind, &num));
  g_assert_false (md_parse_top_list_item ("* * *", 5, &kind, &num));

  const gchar *md = "- item 1\n- - -\n\npara\n\n- item 2\n";
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *stream = md_stream_new (GTK_BOX (box));
  gsize len = strlen (md);
  for (gsize n = 1; n <= len; n++)
    md_stream_update (stream, md, n, n < len);
  md_stream_finish (stream, md);

  /* Expect: text view ("• item 1"), separator, text view ("para\n• item 2"). */
  GtkWidget *first = gtk_widget_get_first_child (box);
  g_assert_nonnull (first);
  g_assert_true (GTK_IS_TEXT_VIEW (first));
  GtkWidget *sep = gtk_widget_get_next_sibling (first);
  g_assert_nonnull (sep);
  g_assert_true (GTK_IS_SEPARATOR (sep));
  GtkWidget *after = gtk_widget_get_next_sibling (sep);
  g_assert_nonnull (after);
  g_assert_true (GTK_IS_TEXT_VIEW (after));
  g_autofree gchar *after_text = text_view_content (after);
  g_assert_cmpstr (after_text, ==, "para\n• item 2");

  GtkTextBuffer *buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (after));
  GtkTextTag *gap10 = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (buf), "gap10");
  g_assert_nonnull (gap10);
  GtkTextIter nl;
  gtk_text_buffer_get_iter_at_offset (buf, &nl, 4);
  g_assert_true (gtk_text_iter_has_tag (&nl, gap10));
  clear_box (box);
}

static void
list_quote_tag_priority (void)
{
  const gchar *md = "- outer\n"
                    "  - inner\n"
                    "    > quoted text\n"
                    "\n"
                    "100. wider outer\n"
                    "     - inner\n";
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), md);
  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_nonnull (view);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  GtkTextBuffer *buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  g_autofree gchar *text = text_view_content (view);
  const gchar *hit = strstr (text, "quoted text");
  g_assert_nonnull (hit);
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (
      buf, &iter, (gint) g_utf8_pointer_to_offset (text, hit));
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
  g_autofree gchar *winning_margin = NULL;
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      g_autofree gchar *name = NULL;
      g_object_get (l->data, "name", &name, NULL);
      if (name != NULL &&
          (g_str_has_prefix (name, "item") || g_str_has_prefix (name, "quote")))
        {
          g_free (winning_margin);
          winning_margin = g_steal_pointer (&name);
        }
    }
  g_assert_nonnull (winning_margin);
  g_assert_true (g_str_has_prefix (winning_margin, "quote"));
  clear_box (box);
}

static void
language_aliases (void)
{
  static const gchar *const names[][2] = {
    { "js", "js" },             { "javascript", "js" },
    { "ts", "typescript" },     { "tsx", "typescript-jsx" },
    { "py", "python" },         { "python3", "python" },
    { "Python", "python" },     { "csharp", "c-sharp" },
    { "c#", "c-sharp" },        { "c-sharp", "c-sharp" },
    { "C++", "cpp" },           { "rs", "rust" },
    { "rb", "ruby" },           { "kt", "kotlin" },
    { "md", "markdown" },       { "dockerfile", "docker" },
    { "JSON", "json" },         { "R", "r" },
  };
  GtkSourceLanguageManager *manager =
      gtk_source_language_manager_get_default ();
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      GtkSourceLanguage *expected =
          gtk_source_language_manager_get_language (manager, names[i][1]);
      g_assert_nonnull (expected);
      g_assert_true (md_lookup_language (names[i][0]) == expected);
    }
  g_assert_null (md_lookup_language (NULL));
  g_assert_null (md_lookup_language (""));
  g_assert_null (
      md_lookup_language ("gchat-unknown-language-that-does-not-exist"));
}

static void
tight_list_after_card (void)
{
  const gchar *md = "- before\n  ```c\n  int x;\n  ```\n  **after** plain\n"
                    "- second\n  ---\n  `code` tail\n";
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), md);

  g_autoptr (GString) all_text = g_string_new ("");
  gboolean found_bold_after = FALSE;
  gboolean found_code_tail = FALSE;
  for (GtkWidget *c = gtk_widget_get_first_child (box); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    {
      if (!GTK_IS_TEXT_VIEW (c))
        continue;
      g_autofree gchar *text = text_view_content (c);
      g_string_append (all_text, text);
      GtkTextBuffer *buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (c));
      GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buf);
      const gchar *after = strstr (text, "after");
      if (after != NULL)
        {
          GtkTextTag *bold = gtk_text_tag_table_lookup (table, "bold");
          g_assert_nonnull (bold);
          GtkTextIter it;
          gtk_text_buffer_get_iter_at_offset (
              buf, &it, (gint) g_utf8_pointer_to_offset (text, after));
          g_assert_true (gtk_text_iter_has_tag (&it, bold));
          found_bold_after = TRUE;
        }
      const gchar *code = strstr (text, "code");
      if (code != NULL)
        {
          GtkTextTag *code_tag = gtk_text_tag_table_lookup (table, "code");
          g_assert_nonnull (code_tag);
          GtkTextIter it;
          gtk_text_buffer_get_iter_at_offset (
              buf, &it, (gint) g_utf8_pointer_to_offset (text, code));
          g_assert_true (gtk_text_iter_has_tag (&it, code_tag));
          found_code_tail = TRUE;
        }
    }
  g_assert_true (found_bold_after);
  g_assert_true (found_code_tail);
  g_assert_nonnull (strstr (all_text->str, "plain"));
  g_assert_nonnull (strstr (all_text->str, "tail"));
  clear_box (box);
  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

static void
stream_edge_cases (void)
{
  /* Unclosed nested fence must not receive inline backticks. */
  const gchar *nested = "- Step 1\n\n  ```c\n  int a = 1;";
  g_assert_null (md_close_incomplete_tail (nested, strlen (nested)));
  g_autoptr (GtkWidget) nbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ns = md_stream_new (GTK_BOX (nbox));
  md_stream_update (ns, nested, strlen (nested), TRUE);
  GtkWidget *card = NULL;
  for (GtkWidget *c = gtk_widget_get_first_child (nbox); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    {
      if (gtk_widget_has_css_class (c, "code-card"))
        card = c;
    }
  g_assert_nonnull (card);
  g_autofree gchar *mid = text_view_content (code_card_source_view (card));
  g_assert_cmpstr (mid, ==, "int a = 1;");
  md_stream_finish (ns, nested);
  clear_box (nbox);

  /* Cross-chunk last_block preserves heading-to-heading gap8 and table+HR. */
  const gchar *headings = "# H1\n\n## H2\n";
  g_autoptr (GtkWidget) hbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *hs = md_stream_new (GTK_BOX (hbox));
  md_stream_update (hs, headings, 8, TRUE);
  md_stream_finish (hs, headings);
  GtkWidget *hview = gtk_widget_get_first_child (hbox);
  g_assert_true (GTK_IS_TEXT_VIEW (hview));
  GtkTextBuffer *hbuf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (hview));
  GtkTextTag *gap8 = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (hbuf), "gap8");
  g_assert_nonnull (gap8);
  GtkTextIter hiter;
  gtk_text_buffer_get_iter_at_line (hbuf, &hiter, 0);
  gtk_text_iter_forward_to_line_end (&hiter);
  g_assert_true (gtk_text_iter_has_tag (&hiter, gap8));
  clear_box (hbox);

  /* Non-1 ordered marker cannot interrupt a paragraph. */
  const gchar *para = "In the year\n2. two\n3. three\n";
  g_autoptr (GtkWidget) pbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  g_autoptr (GtkWidget) rbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ps = md_stream_new (GTK_BOX (pbox));
  for (gsize pos = 4; pos < strlen (para); pos += 5)
    md_stream_update (ps, para, pos, TRUE);
  md_stream_finish (ps, para);
  md_render (GTK_BOX (rbox), para);
  g_autofree gchar *ptext =
      text_view_content (gtk_widget_get_first_child (pbox));
  g_autofree gchar *rtext =
      text_view_content (gtk_widget_get_first_child (rbox));
  g_assert_cmpstr (ptext, ==, rtext);
  clear_box (pbox);
  clear_box (rbox);

  /* In-place header cell update keeps medium font weight. */
  g_autoptr (GtkWidget) tbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ts = md_stream_new (GTK_BOX (tbox));
  const gchar *t1 = "| H1 |\n| --- |\n| a |\n";
  const gchar *t2 = "| H1 updated |\n| --- |\n| a |\n";
  md_stream_update (ts, t1, strlen (t1), TRUE);
  md_stream_update (ts, t2, strlen (t2), TRUE);
  md_stream_finish (ts, t2);
  GtkWidget *area = gtk_widget_get_first_child (tbox);
  GtkWidget *tcard = gtk_widget_get_first_child (area);
  GtkGrid *grid = GTK_GRID (gtk_widget_get_first_child (tcard));
  GtkLabel *hdr = GTK_LABEL (gtk_grid_get_child_at (grid, 0, 0));
  g_assert_nonnull (hdr);
  g_assert_cmpstr (gtk_label_get_label (hdr), ==,
                   "<span weight=\"medium\">H1 updated</span>");
  clear_box (tbox);

  /* Indented top-level fence strips fence indent and normalizes CRLF. */
  const gchar *indented =
      "  ```c\r\n  int a = 1;\r\n    int b = 2;\r\n  ```\r\n";
  g_autoptr (GtkWidget) ibox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *is = md_stream_new (GTK_BOX (ibox));
  md_stream_update (is, indented, 22, TRUE);
  md_stream_finish (is, indented);
  GtkWidget *icard = gtk_widget_get_first_child (ibox);
  g_assert_true (gtk_widget_has_css_class (icard, "code-card"));
  g_autofree gchar *itext = text_view_content (code_card_source_view (icard));
  g_assert_cmpstr (itext, ==, "int a = 1;\n  int b = 2;");
  clear_box (ibox);

  /* Table and trailing HR in the same tail detach cleanly without UAF. */
  const gchar *table_hr = "| A |\n| --- |\n| 1 |\n---\n";
  g_autoptr (GtkWidget) thbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *ths = md_stream_new (GTK_BOX (thbox));
  md_stream_update (ths, table_hr, strlen (table_hr) - 1, TRUE);
  md_stream_update (ths, table_hr, strlen (table_hr), TRUE);
  md_stream_finish (ths, table_hr);
  g_assert_nonnull (gtk_widget_get_first_child (thbox));
  clear_box (thbox);

  /* Live code card moving from LF fast path to CRLF must not duplicate. */
  const gchar *crlf_code = "```c\nint x = 1;\r\nint y = 2;\r\n```\n";
  g_autoptr (GtkWidget) crlf_box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *cs = md_stream_new (GTK_BOX (crlf_box));
  md_stream_update (cs, crlf_code, 15, TRUE);
  md_stream_update (cs, crlf_code, 27, TRUE);
  md_stream_finish (cs, crlf_code);
  GtkWidget *ccard = gtk_widget_get_first_child (crlf_box);
  g_assert_true (gtk_widget_has_css_class (ccard, "code-card"));
  g_autofree gchar *ctext = text_view_content (code_card_source_view (ccard));
  g_assert_cmpstr (ctext, ==, "int x = 1;\nint y = 2;");
  clear_box (crlf_box);

  /* Repeated ordered markers preserve CommonMark numbering across stream. */
  const gchar *ord = "1. first\n1. second\n2. third\n";
  g_autoptr (GtkWidget) obox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  g_autoptr (GtkWidget) orbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *os = md_stream_new (GTK_BOX (obox));
  for (gsize pos = 3; pos < strlen (ord); pos += 4)
    md_stream_update (os, ord, pos, TRUE);
  md_stream_finish (os, ord);
  md_render (GTK_BOX (orbox), ord);
  g_autofree gchar *otext =
      text_view_content (gtk_widget_get_first_child (obox));
  g_autofree gchar *ortext =
      text_view_content (gtk_widget_get_first_child (orbox));
  g_assert_cmpstr (otext, ==, ortext);
  clear_box (obox);
  clear_box (orbox);

  /* Starting prose turning into a table drops the empty ghost text view. */
  const gchar *table_start = "| Col |\n| --- |\n| val |\n";
  g_autoptr (GtkWidget) gbox =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  MdStream *gs = md_stream_new (GTK_BOX (gbox));
  md_stream_update (gs, table_start, 7, TRUE);
  g_assert_true (GTK_IS_TEXT_VIEW (gtk_widget_get_first_child (gbox)));
  md_stream_update (gs, table_start, strlen (table_start), TRUE);
  g_assert_false (GTK_IS_TEXT_VIEW (gtk_widget_get_first_child (gbox)));
  md_stream_finish (gs, table_start);
  clear_box (gbox);

  g_assert_cmpuint (md_code_buffer_count (), ==, 0);
}

/* Let GTK allocate new children in an already mapped container. Calling
   allocate_box here would hide a missing layout invalidation. */
static void
wait_for_height (GtkWidget *widget,
                 int        previous)
{
  g_test_message ("Waiting for %s to grow past %d",
                  G_OBJECT_TYPE_NAME (widget), previous);
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (gtk_widget_get_height (widget) <= previous &&
         g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
    }
  g_assert_cmpint (gtk_widget_get_height (widget), >, previous);
}

static void
mapped_reply_layout (void)
{
  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  gtk_widget_set_valign (box, GTK_ALIGN_START);
  GtkWidget *label = gtk_label_new ("Earlier message");
  gtk_box_append (GTK_BOX (box), label);
  gtk_window_set_default_size (GTK_WINDOW (window), 400, 400);
  gtk_window_present (GTK_WINDOW (window));
  wait_for_height (label, 0);
  g_assert_true (gtk_widget_get_mapped (box));

  md_render (GTK_BOX (box), "New reply");
  GtkWidget *view = gtk_widget_get_last_child (box);
  wait_for_height (view, 0);

  MdStream *stream = md_stream_new (GTK_BOX (box));
  const gchar *text = "First\n\nSecond\n\nThird\n\nFourth\n\nFifth\n\n"
                      "```c\nint i;\nint j;\n";
  md_stream_update (stream, "First", 5, TRUE);
  view = gtk_widget_get_last_child (box);
  wait_for_height (view, 0);
  int height = gtk_widget_get_height (view);
  md_stream_update (stream, text, strlen (text), TRUE);
  wait_for_height (view, height);
  GtkWidget *card = gtk_widget_get_next_sibling (view);
  g_assert_nonnull (card);
  wait_for_height (card, 0);
  md_stream_finish (stream, text);
  window_box_destroy (window, box);
}

static void
wrapped_text_reflow (void)
{
  GtkWidget *window = NULL;
  GtkWidget *box = window_box_new (&window);
  gtk_widget_set_valign (box, GTK_ALIGN_START);
  gtk_window_set_default_size (GTK_WINDOW (window), 600, 500);
  g_autoptr (GString) paragraph = g_string_new (NULL);
  for (int i = 0; i < 50; i++)
    g_string_append (paragraph, "word ");
  md_render (GTK_BOX (box), paragraph->str);
  GtkWidget *view = gtk_widget_get_first_child (box);
  gtk_widget_set_margin_end (view, 300);
  gtk_window_present (GTK_WINDOW (window));
  wait_for_height (view, 0);

  /* Only this view widens. Its height must shrink in the first layout
     frame, even though the vertical adjustment still spans the old height. */
  int width = gtk_widget_get_width (view);
  int height = gtk_widget_get_height (view);
  gtk_widget_set_margin_end (view, 0);
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (gtk_widget_get_width (view) == width)
    {
      g_assert_true (g_get_monotonic_time () < deadline);
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
    }
  g_assert_cmpint (gtk_widget_get_height (view), <, height);
  window_box_destroy (window, box);
}

static void
text_height_resize_settles (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), "Paragraph text");
  GtkWidget *view = gtk_widget_get_first_child (box);
  g_assert_true (GTK_IS_TEXT_VIEW (view));

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  g_assert_null (g_object_get_data (G_OBJECT (view), "md-resize-pending"));

  GtkAdjustment *adj = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
  g_assert_nonnull (adj);

  /* Changing upper schedules a deferred resize. */
  g_object_set (adj, "lower", 0.0, "upper", 100.0, "page-size", 100.0, NULL);
  g_assert_nonnull (g_object_get_data (G_OBJECT (view), "md-resize-pending"));
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  g_assert_null (g_object_get_data (G_OBJECT (view), "md-resize-pending"));

  /* Re-setting identical values still emits notify::upper in GTK, but must not
     requeue layout in an infinite allocation loop. */
  g_object_set (adj, "lower", 0.0, "upper", 100.0, "page-size", 100.0, NULL);
  g_assert_null (g_object_get_data (G_OBJECT (view), "md-resize-pending"));

  /* Other changes to the adjustment do not invalidate text height. */
  gtk_adjustment_set_page_size (adj, 80.0);
  g_assert_null (g_object_get_data (G_OBJECT (view), "md-resize-pending"));

  /* Coalesce height changes and remember the latest value. */
  g_object_set (adj, "upper", 120.0, NULL);
  g_object_set (adj, "upper", 140.0, NULL);
  g_assert_nonnull (g_object_get_data (G_OBJECT (view), "md-resize-pending"));
  drain_events ();
  g_object_set (adj, "upper", 140.0, NULL);
  g_assert_null (g_object_get_data (G_OBJECT (view), "md-resize-pending"));
}

int
main (int    argc,
      char **argv)
{
  g_test_init (&argc, &argv, NULL);
  i18n_init (NULL);
  gtk_disable_setlocale ();
  if (!gtk_init_check ())
    {
      g_test_message ("需要 GTK 显示后端");
      return 77;
    }
  adw_init ();
  static const TagCase cases[] = {
    { "- before\n\n  ```c\n  int x;\n  ```\n\n  after\n", "after", "item1",
      TRUE },
    { "- before\n\n  ```c\n  int x;\n  ```\n", "before", "item1", TRUE },
    { "- before\n\n  ---\n\n  after\n", "after", "item1", TRUE },
    { "- before\n\n  | head |\n  | --- |\n  | body |\n\n  after\n", "after",
      "item1", TRUE },
    { "- outer\n  - inner\n\n    ```c\n    int x;\n    ```\n\n    after\n",
      "after", "item2", TRUE },
    { "> before\n>\n> ```c\n> int x;\n> ```\n>\n> after\n", "after", "quote1",
      TRUE },
    { "- before\n\n  ```c\n  int x;\n  ```\n\n  after\n\n  ```c\n  int y;\n  "
      "```\n\n  last\n",
      "last", "item1", TRUE },
    { "**bold** plain", "bold", "bold", TRUE },
    { "**bold** plain", "plain", "bold", FALSE },
    { "*italic* plain", "italic", "italic", TRUE },
    { "~~deleted~~ plain", "deleted", "strike", TRUE },
    { "`code` plain", "code", "code", TRUE },
    { "**outer *inner* tail** plain", "tail", "bold", TRUE },
    { "**outer *inner* tail** plain", "tail", "italic", FALSE },
    { "first\n\nsecond", "\n", "gap10", TRUE },
    { "first\n\n## title", "\n", "gap18", TRUE },
    { "first\n\n#### title", "\n", "gap10", TRUE },
    { "# Title\n\n## Subtitle", "\n", "gap8", TRUE },
    { "# Title\n\nparagraph", "\n", "gap10", TRUE },
    { "- item\n\n## title", "\n", "gap18", TRUE },
    { "- first\n- second", "\n", "gap4", TRUE },
    { "- first\n\n  continuation", "\n", "gap8", TRUE },
    { "#### title\n\n- item", "\n", "gap8", TRUE },
    { "paragraph\n\n- item", "\n", "gap10", TRUE },
    { "- outer\n  - inner", "\n", "gap4", TRUE },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/text-tag/%u", i);
      g_test_add_data_func (name, &cases[i], text_tags);
    }
  g_test_add_func ("/markdown/heading-styles", heading_styles);
  g_test_add_func ("/markdown/quote-style", quote_style);
  g_test_add_func ("/markdown/paragraph-selection", paragraph_selection);
  g_test_add_func ("/markdown/quote-selection-invalidation",
                   quote_selection_invalidation);
  g_test_add_func ("/markdown/theme-text-styles", theme_text_styles);
  g_test_add_func ("/markdown/table/wrapping-and-header",
                   table_wrapping_and_header);
  g_test_add_func ("/markdown/table/height-matches-grid",
                   table_height_matches_grid);
  g_test_add_func ("/markdown/table/wide-horizontal-scroll",
                   table_wide_horizontal_scroll);
  static const TextCase lists[] = {
    { "1. **问答与解释**\n   解释概念，分析问题。\n\n2. **写作与润色**\n   "
      "写文章，修改表达。\n",
      "1. 问答与解释\n解释概念，分析问题。\n2. "
      "写作与润色\n写文章，修改表达。" },
    { "- first\n\n- second\n", "• first\n• second" },
    { "- [x] done\n\n- [ ] pending\n", "☑ done\n☐ pending" },
    { "1. first\n2. second\n", "1. first\n2. second" },
    { "1. first\n\n   another paragraph\n\n2. second\n",
      "1. first\nanother paragraph\n2. second" },
    { "- first\n- second\n\noutside\n", "• first\n• second\noutside" },
    { "- outer\n\n  1. inner\n  2. next\n\n  after inner\n\n- last\n",
      "• outer\n1. inner\n2. next\nafter inner\n• last" },
    { "&#0; &#xD800; &#x110000;", "� � �" },
    { "0. first\n1. second\n", "0. first\n1. second" },
    { "3. first\n\n4. second\n", "3. first\n4. second" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (lists); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/list-paragraphs/%u", i);
      g_test_add_data_func (name, &lists[i], list_paragraphs);
    }
  static const TableCase tables[] = {
    { "| header |\n| --- |\n| **bold *both* tail** ~~old~~ `code` |\n",
      "header", "bold both tail old code",
      "<span weight=\"semibold\">bold <i>both</i> tail</span> "
      "<s>old</s> <tt>code</tt>" },
    { "| header |\n| --- |\n| ![alt](https://example.com/a.png) `code` |\n",
      "header", "[alt] code", "[alt] <tt>code</tt>" },
    { "| header |\n| --- |\n| [local](file:///tmp/example) |\n", "header",
      "local", "<span>local</span>" },
    { "| header |\n| --- |\n| [link](https://example.com/?a=1&amp;b=2) |\n",
      "header", "link",
      "<a href=\"https://example.com/?a=1&amp;b=2\">link</a>" },
    { "| **Name** *label* ~~old~~ `code` &amp; <b>literal</b> |\n| --- |\n| "
      "body & <i>literal</i> |\n",
      "Name label old code & <b>literal</b>", "body & <i>literal</i>", NULL },
    { "| header |\n| --- |\n| [link](<https://example.com/\"quoted\"?x=1&y=2>) "
      "|\n",
      "header", "link",
      "<a "
      "href=\"https://example.com/&quot;quoted&quot;?x=1&amp;y=2\">link</a>" },
    { "| [标题](<https://example.com/\"中文\">) |\n| --- |\n| "
      "[链接](<https://example.com/\"中文\">) |\n",
      "标题", "链接",
      "<a href=\"https://example.com/&quot;中文&quot;\">链接</a>" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (tables); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/table/%u", i);
      g_test_add_data_func (name, &tables[i], table_cells);
    }
  static const TextCase links[] = {
    { "[web](https://example.com/?a=1&amp;b=2)",
      "https://example.com/?a=1&b=2" },
    { "[web](HTTP://example.com)", "HTTP://example.com" },
    { "[mail](mailto:user@example.com)", "mailto:user@example.com" },
    { "[local](file:///tmp/example)", NULL },
    { "[app](custom-app://open)", NULL },
    { "[script](javascript:alert)", NULL },
    { "[empty]()", NULL },
    { "[relative](/path)", NULL },
  };
  for (guint i = 0; i < G_N_ELEMENTS (links); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/link/%u", i);
      g_test_add_data_func (name, &links[i], link_targets);
    }
  static const CodeBlockCase code_blocks[] = {
    { "```text\nline\n```\n", "line\n", "line" },
    { "```text\nline  \n\n```\n", "line  \n\n", "line  \n" },
    { "```text\nfirst\n\nlast  \n```\n", "first\n\nlast  \n",
      "first\n\nlast  " },
    { "```text\nline  ", "line  \n", "line  " },
    { "```text\r\nline\r\n```\r\n", "line\n", "line" },
    { "```text\n```\n", "", "" },
    { "```text\n\n```\n", "\n", "" },
    { "```text\n\n\n```\n", "\n\n", "\n" },
    { "    line  \r\n", "line  \n", "line  " },
    { "<div>\r\ntext\r\n</div>\r\n", "<div>\ntext\n</div>\n",
      "<div>\ntext\n</div>" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (code_blocks); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/code-block/content/%u", i);
      g_test_add_data_func (name, &code_blocks[i], code_block_content);
    }
  static const ThumbnailCase thumbnails[] = {
    { 1200, 600, 320, 160 },
    { 600, 1200, 120, 240 },
    { 100, 50, 100, 50 },
    { 320, 240, 320, 240 },
    { 1, 16000, 1, 240 },
    { 16000, 1, 320, 1 },
  };
  for (guint i = 0; i < G_N_ELEMENTS (thumbnails); i++)
    {
      g_autofree gchar *name =
          g_strdup_printf ("/markdown/image/thumbnail/%u", i);
      g_test_add_data_func (name, &thumbnails[i], image_thumbnail_size);
    }
  g_test_add_func ("/markdown/image/markup", image_markup);
  g_test_add_func ("/markdown/image/urls", image_urls);
  g_test_add_func ("/markdown/image/pixel-limit", image_pixel_limit);
  g_test_add_func ("/markdown/image/timeout", image_timeout);
  g_test_add_func ("/markdown/image/timeout-restores-button",
                   image_timeout_restores_button);
  g_test_add_func ("/markdown/image/cancel", image_cancel_on_destroy);
  g_test_add_func ("/markdown/image/policy", remote_image_policy);
  g_test_add_func ("/markdown/language-aliases", language_aliases);
  g_test_add_func ("/markdown/code-buffers-released", code_buffers_released);
  g_test_add_func ("/markdown/open-scopes-released", open_scopes_released);
  g_test_add_func ("/markdown/stream/incremental", stream_incremental);
  g_test_add_func ("/markdown/stream/code-newlines", stream_code_newlines);
  g_test_add_func ("/markdown/stream/inline-closure", stream_inline_closure);
  g_test_add_func ("/markdown/stream/reference-links", stream_reference_links);
  g_test_add_func ("/markdown/stream/link-tag-reuse", stream_link_tag_reuse);
  g_test_add_func ("/markdown/stream/containers-reuse",
                   stream_containers_reuse);
  g_test_add_func ("/markdown/stream/hr-between-lists",
                   stream_hr_between_lists);
  g_test_add_func ("/markdown/list-quote-priority", list_quote_tag_priority);
  g_test_add_func ("/markdown/stream/unclosed-code-finish",
                   stream_unclosed_code_finish);
  g_test_add_func ("/markdown/tight-list-after-card", tight_list_after_card);
  g_test_add_func ("/markdown/stream/block-parity", stream_block_parity);
  g_test_add_func ("/markdown/stream/html-boundaries", stream_html_boundaries);
  g_test_add_func ("/markdown/stream/edge-cases", stream_edge_cases);
  if (g_test_slow ())
    g_test_add_func ("/markdown/mapped-reply-layout", mapped_reply_layout);
  g_test_add_func ("/markdown/wrapped-text-reflow", wrapped_text_reflow);
  g_test_add_func ("/markdown/text-height-resize-settles",
                   text_height_resize_settles);
  g_test_add_func ("/markdown/code-first-paint", code_first_paint);
  return g_test_run ();
}
