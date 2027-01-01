/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "image-private.h"

#include "i18n.h"

#include <string.h>

const gchar *
image_sniff_format (const guint8  *data,
                    gsize          length,
                    const gchar  **mime_out,
                    const gchar  **ext_out)
{
  const gchar *format = NULL, *mime = NULL, *ext = NULL;
  if (length >= 8 && memcmp (data, "\x89PNG\r\n\x1a\n", 8) == 0)
    {
      format = "png";
      mime = "image/png";
      ext = "png";
    }
  else if (length >= 3 && memcmp (data, "\xff\xd8\xff", 3) == 0)
    {
      format = "jpeg";
      mime = "image/jpeg";
      ext = "jpg";
    }
  else if (length >= 6 && (memcmp (data, "GIF87a", 6) == 0 ||
                           memcmp (data, "GIF89a", 6) == 0))
    {
      format = "gif";
      mime = "image/gif";
      ext = "gif";
    }
  else if (length >= 12 && memcmp (data, "RIFF", 4) == 0 &&
           memcmp (data + 8, "WEBP", 4) == 0)
    {
      format = "webp";
      mime = "image/webp";
      ext = "webp";
    }
  if (mime_out != NULL)
    *mime_out = mime;
  if (ext_out != NULL)
    *ext_out = ext;
  return format;
}

GBytes *
image_read_stream (GInputStream  *stream,
                   GCancellable  *cancel,
                   GError       **error)
{
  g_autoptr (GByteArray) data = g_byte_array_new ();
  guint8 buffer[16384];
  gssize count;
  while ((count = g_input_stream_read (stream, buffer, sizeof buffer, cancel,
                                       error)) > 0)
    {
      if (data->len + (gsize) count > IMAGE_MAX_SIZE)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                               _ ("Image exceeds the 8 MiB limit"));
          return NULL;
        }
      g_byte_array_append (data, buffer, (guint) count);
    }
  if (count < 0)
    return NULL;
  return g_byte_array_free_to_bytes (g_steal_pointer (&data));
}

gboolean
image_dimensions_valid (ImageSource source,
                        gint        width,
                        gint        height)
{
  return width > 0 && height > 0 && (gint64) width * height <= 16000000 &&
         (source == IMAGE_REMOTE || MAX (width, height) <= 8192);
}

typedef struct
{
  ImageSource source;
  gint        max_width;
  gint        max_height;
  gint        longest_side;
} ImageDimensions;

static void
fit_image_size (gint *width,
                gint *height,
                gint  max_width,
                gint  max_height)
{
  gdouble scale = MIN ((gdouble) max_width / *width,
                       (gdouble) max_height / *height);
  if (scale < 1.0)
    {
      *width = MAX (1, (gint) (*width * scale));
      *height = MAX (1, (gint) (*height * scale));
    }
}

static void
image_size_prepared (GdkPixbufLoader *loader,
                     gint             width,
                     gint             height,
                     gpointer         data)
{
  ImageDimensions *dimensions = data;
  if (!image_dimensions_valid (dimensions->source, width, height))
    {
      /* The loader cannot abort inside size-prepared. Avoid allocating the
         full bitmap and leave longest_side zero to reject it after close. */
      gdk_pixbuf_loader_set_size (loader, 1, 1);
      return;
    }
  dimensions->longest_side = MAX (width, height);
  fit_image_size (&width, &height, dimensions->max_width,
                  dimensions->max_height);
  gdk_pixbuf_loader_set_size (loader, width, height);
}

gboolean
image_format_available (const gchar *name)
{
  if (name == NULL || !*name)
    return FALSE;
  g_autoptr (GSList) formats = gdk_pixbuf_get_formats ();
  for (GSList *l = formats; l != NULL; l = l->next)
    {
      GdkPixbufFormat *format = l->data;
      if (gdk_pixbuf_format_is_disabled (format))
        continue;
      g_autofree gchar *format_name = gdk_pixbuf_format_get_name (format);
      if (g_strcmp0 (format_name, name) == 0)
        return TRUE;
    }
  return FALSE;
}

GdkPixbuf *
decode_image_scaled (GBytes       *bytes,
                     ImageSource   source,
                     gint          max_width,
                     gint          max_height,
                     const gchar **mime,
                     gint         *longest_side,
                     GError      **error)
{
  gsize length;
  const guint8 *data = g_bytes_get_data (bytes, &length);
  /* Clipboard textures can reach the decoder without a bounded stream. */
  if (length > IMAGE_MAX_SIZE)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                           _ ("Image exceeds the 8 MiB limit"));
      return NULL;
    }
  const gchar *type = NULL;
  const gchar *expected = image_sniff_format (data, length, &type, NULL);
  if (expected == NULL || !image_format_available (expected))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Unsupported image format"));
      return NULL;
    }
  g_autoptr (GdkPixbufLoader) loader =
      gdk_pixbuf_loader_new_with_type (expected, error);
  if (loader == NULL)
    return NULL;
  ImageDimensions dimensions = {
    .source = source,
    .max_width = max_width,
    .max_height = max_height,
  };
  g_signal_connect (loader, "size-prepared", G_CALLBACK (image_size_prepared),
                    &dimensions);
  gboolean written = gdk_pixbuf_loader_write (loader, data, length, error);
  gboolean closed = gdk_pixbuf_loader_close (loader, written ? error : NULL);
  if (!written || !closed)
    return NULL;
  if (dimensions.longest_side == 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Image dimensions are too large"));
      return NULL;
    }
  GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf (loader);
  if (pixbuf == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Unsupported image format"));
      return NULL;
    }
  if (mime != NULL)
    *mime = type;
  if (longest_side != NULL)
    *longest_side = dimensions.longest_side;

  /* Some loaders only approximate the requested decode size. */
  gint width = gdk_pixbuf_get_width (pixbuf);
  gint height = gdk_pixbuf_get_height (pixbuf);
  fit_image_size (&width, &height, max_width, max_height);
  if (width != gdk_pixbuf_get_width (pixbuf) ||
      height != gdk_pixbuf_get_height (pixbuf))
    {
      return gdk_pixbuf_scale_simple (pixbuf, width, height,
                                      GDK_INTERP_BILINEAR);
    }
  return g_object_ref (pixbuf);
}

GdkPixbuf *
decode_image (GBytes       *bytes,
              ImageSource   source,
              const gchar **mime,
              gint         *longest_side,
              GError      **error)
{
  return decode_image_scaled (bytes, source, 320, 240, mime, longest_side,
                              error);
}

GdkTexture *
image_texture (GdkPixbuf *pixbuf)
{
  g_autoptr (GBytes) pixels = gdk_pixbuf_read_pixel_bytes (pixbuf);
  GdkMemoryFormat format = gdk_pixbuf_get_has_alpha (pixbuf)
                               ? GDK_MEMORY_R8G8B8A8
                               : GDK_MEMORY_R8G8B8;
  return gdk_memory_texture_new (
      gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf), format,
      pixels, gdk_pixbuf_get_rowstride (pixbuf));
}

void
image_cancel (gpointer data)
{
  g_cancellable_cancel (data);
  g_object_unref (data);
}
