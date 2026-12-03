/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cairo.h>
#include <gtk/gtk.h>

static gboolean
render_size (GtkSvg      *svg,
             const gchar *iconset,
             gint         base,
             gint         scale)
{
  gint size = base * scale;
  gint edge = size * 13 / 16;
  gdouble inset = (size - edge) / 2.0;
  const gchar *suffix = scale == 2 ? "@2x" : "";
  g_autofree gchar *name = g_strdup_printf ("icon_%dx%d%s.png",
                                            base, base, suffix);
  g_autofree gchar *path = g_build_filename (iconset, name, NULL);

  GtkSnapshot *snapshot = gtk_snapshot_new ();
  graphene_point_t offset = GRAPHENE_POINT_INIT ((float) inset, (float) inset);
  gtk_snapshot_translate (snapshot, &offset);
  gdk_paintable_snapshot (GDK_PAINTABLE (svg), snapshot, edge, edge);
  GskRenderNode *node = gtk_snapshot_free_to_node (snapshot);

  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                                         size, size);
  if (node != NULL)
    {
      cairo_t *cr = cairo_create (surface);
      gsk_render_node_draw (node, cr);
      cairo_destroy (cr);
      gsk_render_node_unref (node);
    }

  cairo_status_t status = cairo_surface_write_to_png (surface, path);
  cairo_surface_destroy (surface);
  if (status != CAIRO_STATUS_SUCCESS)
    {
      g_printerr ("Failed to write %s: %s\n", path,
                  cairo_status_to_string (status));
      return FALSE;
    }

  return TRUE;
}

int
main (int     argc,
      gchar **argv)
{
  if (argc != 3)
    {
      g_printerr ("Usage: %s <svg> <iconset-dir>\n", argv[0]);
      return 2;
    }

  gtk_init_check ();

  gchar *contents = NULL;
  gsize length = 0;
  g_autoptr (GError) error = NULL;
  if (!g_file_get_contents (argv[1], &contents, &length, &error))
    {
      g_printerr ("Failed to read %s: %s\n", argv[1], error->message);
      return 1;
    }

  g_autoptr (GBytes) bytes = g_bytes_new_take (contents, length);
  g_autoptr (GtkSvg) svg = gtk_svg_new ();
  gtk_svg_load_from_bytes (svg, bytes);

  const gint bases[] = { 16, 32, 128, 256, 512 };
  for (gsize i = 0; i < G_N_ELEMENTS (bases); i++)
    {
      if (!render_size (svg, argv[2], bases[i], 1) ||
          !render_size (svg, argv[2], bases[i], 2))
        return 1;
    }

  return 0;
}
