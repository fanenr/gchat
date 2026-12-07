/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Include the implementation to check the buffer lifetime without adding a test
   interface to production code. */
#include "config.h"

#include "../md.c"

void
app_toast (const gchar *msg G_GNUC_UNUSED)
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
clear_box (GtkWidget *box)
{
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  while (gtk_widget_get_first_child (box) != NULL)
    gtk_box_remove (GTK_BOX (box), gtk_widget_get_first_child (box));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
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
      GtkTextIter start, end;
      gtk_text_buffer_get_bounds (buffer, &start, &end);
      g_autofree gchar *text =
          gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
      const gchar *at = strstr (text, test->text);
      if (at != NULL)
        {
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
  g_assert_cmpuint (code_buffers != NULL ? code_buffers->len : 0, ==, 0);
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
      md_text_view_get_instance_private ((MdTextView *) view);
  g_assert_true (priv->has_quotes);
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_autofree gchar *text =
      gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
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
  line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  g_assert_cmpint (base, ==, 0);
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 1);
  line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  gtk_text_buffer_get_iter_at_line (buffer, &iter, 3);
  line_quote_info (&iter, &depth, &base);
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
  line_quote_info (&iter, &depth, &base);
  g_assert_cmpint (depth, ==, 1);
  g_assert_cmpint (base, >, 0);
  clear_box (box);
}

static guint
count_color_nodes (GskRenderNode *node)
{
  if (node == NULL)
    return 0;
  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_COLOR_NODE:
      return 1;
    case GSK_CONTAINER_NODE:
      {
        guint total = 0;
        guint n = gsk_container_node_get_n_children (node);
        for (guint i = 0; i < n; i++)
          total += count_color_nodes (gsk_container_node_get_child (node, i));
        return total;
      }
    case GSK_TRANSFORM_NODE:
      return count_color_nodes (gsk_transform_node_get_child (node));
    case GSK_CLIP_NODE:
      return count_color_nodes (gsk_clip_node_get_child (node));
    case GSK_ROUNDED_CLIP_NODE:
      return count_color_nodes (gsk_rounded_clip_node_get_child (node));
    case GSK_OPACITY_NODE:
      return count_color_nodes (gsk_opacity_node_get_child (node));
    default:
      return 0;
    }
}

static guint
snapshot_color_count (GtkWidget *widget)
{
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GTK_WIDGET_GET_CLASS (widget)->snapshot (widget, snapshot);
  g_autoptr (GskRenderNode) node = gtk_snapshot_free_to_node (snapshot);
  return count_color_nodes (node);
}

static void
quote_selection_invalidation (void)
{
  GtkWidget *window = gtk_window_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child (GTK_WINDOW (window), box);
  md_render (GTK_BOX (box),
             "如果指 AI Agent，中文可写“智能体”：\n\n"
             "> 开发了一个智能体（Agent）。\n"
             "> 构建了一个基于大模型的 Agent。\n"
             "> 设计并实现了一个 Agent 系统。\n\n"
             "简历/项目介绍里推荐：");
  gtk_widget_realize (window);
  gtk_widget_allocate (box, 600, 400, -1, NULL);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  gtk_widget_allocate (box, 600, 400, -1, NULL);

  GtkWidget *view = gtk_widget_get_first_child (box);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  guint baseline = snapshot_color_count (view);

  GtkTextIter start, end;
  gtk_text_buffer_get_iter_at_line (buffer, &start, 1);
  gtk_text_buffer_get_iter_at_line (buffer, &end, 4);
  gtk_text_buffer_select_range (buffer, &end, &start);
  guint selected = snapshot_color_count (view);
  g_assert_cmpuint (selected, >, baseline);

  gtk_text_buffer_place_cursor (buffer, &start);
  guint cleared = snapshot_color_count (view);
  g_assert_cmpuint (cleared, ==, baseline);

  clear_box (box);
  gtk_window_set_child (GTK_WINDOW (window), NULL);
  gtk_window_destroy (GTK_WINDOW (window));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_cmpuint (text_views != NULL ? text_views->len : 0, ==, 0);
}

typedef struct
{
  guint           count;
  GdkRGBA         first_color;
  graphene_rect_t first_bounds;
  float           first_radius;
} RoundedColorStats;

static void
collect_rounded_color_nodes (GskRenderNode     *node,
                             float              clip_radius,
                             RoundedColorStats *stats)
{
  if (node == NULL)
    return;
  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_COLOR_NODE:
      if (clip_radius > 0.0f)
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
          collect_rounded_color_nodes (gsk_container_node_get_child (node, i),
                                       clip_radius, stats);
      }
      return;
    case GSK_TRANSFORM_NODE:
      collect_rounded_color_nodes (gsk_transform_node_get_child (node),
                                   clip_radius, stats);
      return;
    case GSK_CLIP_NODE:
      collect_rounded_color_nodes (gsk_clip_node_get_child (node), clip_radius,
                                   stats);
      return;
    case GSK_ROUNDED_CLIP_NODE:
      {
        const GskRoundedRect *clip = gsk_rounded_clip_node_get_clip (node);
        float radius = clip->corner[0].width;
        collect_rounded_color_nodes (gsk_rounded_clip_node_get_child (node),
                                     radius, stats);
      }
      return;
    case GSK_OPACITY_NODE:
      collect_rounded_color_nodes (gsk_opacity_node_get_child (node),
                                   clip_radius, stats);
      return;
    default:
      return;
    }
}

static RoundedColorStats
snapshot_rounded_colors (GtkWidget *widget)
{
  RoundedColorStats stats = { 0 };
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GTK_WIDGET_GET_CLASS (widget)->snapshot (widget, snapshot);
  g_autoptr (GskRenderNode) node = gtk_snapshot_free_to_node (snapshot);
  collect_rounded_color_nodes (node, 0.0f, &stats);
  return stats;
}

static void
theme_text_styles (void)
{
  AdwStyleManager *style = adw_style_manager_get_default ();
  AdwColorScheme previous = adw_style_manager_get_color_scheme (style);
  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_LIGHT);

  GtkWidget *window = gtk_window_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child (GTK_WINDOW (window), box);
  md_render (GTK_BOX (box), "`code` and [link](https://example.com)");
  gtk_widget_realize (window);
  gtk_widget_allocate (box, 600, 200, -1, NULL);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  gtk_widget_allocate (box, 600, 200, -1, NULL);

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

  RoundedColorStats light = snapshot_rounded_colors (view);
  g_assert_cmpuint (light.count, ==, 1);
  g_assert_cmpfloat_with_epsilon (light.first_color.red, 0.0f, 0.01f);
  g_assert_cmpfloat (light.first_radius, >, 0.0f);
  g_assert_cmpfloat (light.first_bounds.size.height, >=,
                     (float) glyph_rect.height);
  g_assert_cmpfloat (light.first_bounds.size.height, <=,
                     (float) glyph_rect.height + 6.0f);

  GtkTextIter link_iter;
  gtk_text_buffer_get_iter_at_offset (buffer, &link_iter, 11);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&link_iter);
  GtkTextTag *link_tag = NULL;
  for (GSList *l = tags; l != NULL; l = l->next)
    if (g_object_get_data (G_OBJECT (l->data), "href") != NULL)
      link_tag = l->data;
  g_assert_nonnull (link_tag);

  g_autoptr (GdkRGBA) light_fg = NULL;
  g_object_get (link_tag, "foreground-rgba", &light_fg, NULL);
  g_assert_nonnull (light_fg);
  g_assert_cmpfloat (light_fg->red, <, 0.2f);

  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_DARK);
  RoundedColorStats dark = snapshot_rounded_colors (view);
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
  gtk_widget_allocate (box, 140, 200, -1, NULL);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  gtk_widget_allocate (box, 140, 200, -1, NULL);
  GtkWidget *wrapped = gtk_widget_get_first_child (box);
  RoundedColorStats pills = snapshot_rounded_colors (wrapped);
  g_assert_cmpuint (pills.count, >=, 2);

  adw_style_manager_set_color_scheme (style, previous);
  clear_box (box);
  gtk_window_set_child (GTK_WINDOW (window), NULL);
  gtk_window_destroy (GTK_WINDOW (window));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_cmpuint (text_views != NULL ? text_views->len : 0, ==, 0);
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
  g_assert_true (gtk_widget_has_css_class (head_sep, "table-head-sep"));
  g_assert_true (gtk_widget_has_css_class (body_sep, "table-sep"));
  clear_box (box);
}

static void
table_height_matches_grid (void)
{
  GtkWidget *window = gtk_window_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child (GTK_WINDOW (window), box);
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
  while (g_main_context_iteration (NULL, FALSE))
    {
    }

  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkWidget *grid = gtk_widget_get_first_child (card);
  g_assert_cmpint (gtk_widget_get_request_mode (area), ==,
                   GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH);

  static const int widths[] = { 680, 500 };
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
      gtk_widget_measure (card, GTK_ORIENTATION_VERTICAL, w, &card_min,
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

  clear_box (box);
  gtk_window_set_child (GTK_WINDOW (window), NULL);
  gtk_window_destroy (GTK_WINDOW (window));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
}

static void
table_wide_horizontal_scroll (void)
{
  GtkWidget *window = gtk_window_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child (GTK_WINDOW (window), box);
  md_render (
      GTK_BOX (box),
      "| Col 1 | Col 2 | Col 3 | Col 4 | Col 5 | Col 6 | Col 7 | Col 8 |\n"
      "| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |\n"
      "| Value 100 | Value 200 | Value 300 | Value 400 | "
      "Value 500 | Value 600 | Value 700 | Value 800 |\n");
  gtk_widget_realize (window);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }

  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  int box_min = 0, box_nat = 0;
  gtk_widget_measure (box, GTK_ORIENTATION_VERTICAL, 500, &box_min, &box_nat,
                      NULL, NULL);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);

  MdHScrollPrivate *priv = md_hscroll_get_instance_private ((MdHScroll *) area);
  g_assert_cmpfloat (gtk_adjustment_get_page_size (priv->hadjustment), ==, 500);
  g_assert_cmpfloat (gtk_adjustment_get_upper (priv->hadjustment), >, 500);

  gtk_adjustment_set_value (priv->hadjustment, 80);
  gtk_widget_allocate (box, 500, box_nat, -1, NULL);
  graphene_rect_t card_bounds;
  g_assert_true (gtk_widget_compute_bounds (card, area, &card_bounds));
  g_assert_cmpfloat (card_bounds.origin.x, ==, -80.0f);

  clear_box (box);
  gtk_window_set_child (GTK_WINDOW (window), NULL);
  gtk_window_destroy (GTK_WINDOW (window));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
}

static void
code_buffers_released (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  for (guint i = 0; i < 10; i++)
    {
      md_render (GTK_BOX (box), "```c\nint x;\n```\n");
      g_assert_cmpuint (code_buffers->len, ==, 1);
      clear_box (box);
      g_assert_cmpuint (code_buffers->len, ==, 0);
    }
}

static void
open_scopes_released (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  GtkTextMark *mark = NULL;

  {
    g_auto (MdCtx) ctx = {
      .box = GTK_BOX (box),
      .spans = g_ptr_array_new (),
      .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
      .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
      .cell = g_string_new (NULL),
      .code = g_string_new (NULL),
    };
    push_scope (&ctx, "item0-12-0");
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
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_autofree gchar *text =
      gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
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
  g_assert_true (G_TYPE_CHECK_INSTANCE_TYPE (area, md_hscroll_get_type ()));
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
    g_assert_cmpstr (gtk_label_get_label (GTK_LABEL (body)), ==,
                     test->body_markup);
  clear_box (box);
}

static void
table_outer_margins (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  md_render (GTK_BOX (box), "| one | two | three |\n| --- | --- | --- |\n");
  GtkWidget *area = gtk_widget_get_first_child (box);
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkGrid *grid = GTK_GRID (gtk_widget_get_first_child (card));
  GtkWidget *first = gtk_grid_get_child_at (grid, 0, 0);
  GtkWidget *middle = gtk_grid_get_child_at (grid, 1, 0);
  GtkWidget *last = gtk_grid_get_child_at (grid, 2, 0);
  g_assert_cmpint (gtk_widget_get_margin_start (first), ==, 0);
  g_assert_cmpint (gtk_widget_get_margin_end (first), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_start (middle), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_end (middle), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_start (last), ==, 12);
  g_assert_cmpint (gtk_widget_get_margin_end (last), ==, 0);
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
  GtkTextIter start;
  gtk_text_buffer_get_start_iter (
      gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), &start);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&start);
  const gchar *href = NULL;
  for (GSList *it = tags; it != NULL; it = it->next)
    if (g_object_get_data (G_OBJECT (it->data), "href") != NULL)
      href = g_object_get_data (G_OBJECT (it->data), "href");
  g_assert_cmpstr (href, ==, test->expected);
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
  g_assert_cmpstr (g_object_get_data (G_OBJECT (copy), "code"), ==,
                   test->content);
  GtkWidget *area = gtk_widget_get_last_child (card);
  GtkScrolledWindow *scroller =
      GTK_SCROLLED_WINDOW (gtk_widget_get_first_child (area));
  GtkWidget *view = gtk_scrolled_window_get_child (scroller);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_autofree gchar *text =
      gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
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
  g_autoptr (GdkPixbuf) thumbnail = image_thumbnail (original);
  g_assert_nonnull (thumbnail);
  g_assert_cmpint (gdk_pixbuf_get_width (thumbnail), ==, test->expected_width);
  g_assert_cmpint (gdk_pixbuf_get_height (thumbnail), ==,
                   test->expected_height);
}

static void
image_urls (void)
{
  g_assert_true (image_url_allowed ("https://example.com/image.png"));
  g_assert_true (image_url_allowed ("HTTPS://example.com/a?x=1&y=2"));
  g_assert_false (image_url_allowed ("http://example.com/image.png"));
  g_assert_false (image_url_allowed ("file:///tmp/image.png"));
  g_assert_false (image_url_allowed ("data:image/png;base64,abc"));
  g_assert_false (image_url_allowed ("/image.png"));
  g_assert_false (image_url_allowed ("https://user:pass@example.com/x"));
}

static void
image_pixel_limit (void)
{
  g_autoptr (GdkPixbufLoader) loader = gdk_pixbuf_loader_new ();
  gboolean too_large = FALSE;
  image_size_prepared (loader, 4000, 4000, &too_large);
  g_assert_false (too_large);
  image_size_prepared (loader, 4001, 4000, &too_large);
  g_assert_true (too_large);
  gdk_pixbuf_loader_close (loader, NULL);
}

static void
image_timeout (void)
{
  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  ImageRequest request = { .cancel = cancel, .timeout = 1 };
  g_assert_false (image_timed_out (&request));
  g_assert_true (g_cancellable_is_cancelled (cancel));
  g_assert_cmpuint (request.timeout, ==, 0);
}

static void
image_cancel_on_destroy (void)
{
  GtkWidget *widget = g_object_ref_sink (
      image_widget ("file:///not-loaded", "alt", TRUE));
  start_image_request (widget, "http://127.0.0.1:1/image.png");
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
  g_autofree gchar *t1 = text_view_content (prose);
  g_assert_cmpstr (t1, ==, "Heading\nSecond with bold");
  GtkTextTag *bold = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (prose_buf), "bold");
  g_assert_nonnull (bold);
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (prose_buf, &iter, 20);
  g_assert_true (gtk_text_iter_has_tag (&iter, bold));
  MdTextViewPrivate *priv =
      md_text_view_get_instance_private ((MdTextView *) prose);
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
  const gchar *copied = g_object_get_data (
      G_OBJECT (code_card_copy_button (card)), "code");
  g_assert_cmpstr (copied, ==, "print(1)\nprint(2)\n");
  g_autofree gchar *after_text = text_view_content (after);
  g_assert_cmpstr (after_text, ==, "After code.");
  MdTextViewPrivate *after_priv =
      md_text_view_get_instance_private ((MdTextView *) after);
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
  g_assert_cmpuint (code_buffers != NULL ? code_buffers->len : 0, ==, 0);
}

static void
stream_reference_links (void)
{
  g_autoptr (GtkWidget) box =
      g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  /* A pre-existing child such as the reasoning disclosure must be preserved. */
  GtkWidget *anchor = gtk_label_new ("reasoning");
  gtk_box_append (GTK_BOX (box), anchor);

  MdStream *stream = md_stream_new (GTK_BOX (box));
  const gchar *part = "Visit [site][ref].\n\nNext paragraph";
  md_stream_update (stream, part, strlen (part), TRUE);
  const gchar *full =
      "Visit [site][ref].\n\nNext paragraph\n\n[ref]: https://example.com\n";
  md_stream_finish (stream, full);

  g_assert_true (gtk_widget_get_first_child (box) == anchor);
  GtkWidget *view = gtk_widget_get_next_sibling (anchor);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, 7);
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&iter);
  const gchar *href = NULL;
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      const gchar *candidate = g_object_get_data (G_OBJECT (l->data), "href");
      if (candidate != NULL)
        href = candidate;
    }
  g_assert_cmpstr (href, ==, "https://example.com");
  clear_box (box);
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
  const gchar *copied = g_object_get_data (
      G_OBJECT (code_card_copy_button (card)), "code");
  g_assert_cmpstr (copied, ==, "int x = 1;\n");
  clear_box (box);
  g_assert_cmpuint (code_buffers != NULL ? code_buffers->len : 0, ==, 0);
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
          close_incomplete_tail (cases[i].markdown, strlen (cases[i].markdown));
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
      g_assert_true (lookup_language (names[i][0]) == expected);
    }
  g_assert_null (lookup_language (NULL));
  g_assert_null (lookup_language (""));
  g_assert_null (
      lookup_language ("gchat-unknown-language-that-does-not-exist"));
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
  g_test_add_func ("/markdown/quote-selection-invalidation",
                   quote_selection_invalidation);
  g_test_add_func ("/markdown/theme-text-styles", theme_text_styles);
  g_test_add_func ("/markdown/table/outer-margins", table_outer_margins);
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
  g_test_add_func ("/markdown/image/cancel", image_cancel_on_destroy);
  g_test_add_func ("/markdown/language-aliases", language_aliases);
  g_test_add_func ("/markdown/code-buffers-released", code_buffers_released);
  g_test_add_func ("/markdown/open-scopes-released", open_scopes_released);
  g_test_add_func ("/markdown/stream/incremental", stream_incremental);
  g_test_add_func ("/markdown/stream/inline-closure", stream_inline_closure);
  g_test_add_func ("/markdown/stream/reference-links", stream_reference_links);
  g_test_add_func ("/markdown/stream/unclosed-code-finish",
                   stream_unclosed_code_finish);
  return g_test_run ();
}
