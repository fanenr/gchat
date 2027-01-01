/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

#define IMAGE_MAX_SIZE (8 * 1024 * 1024)
#define IMAGE_VIEWER_MAX_SIDE 2048

typedef enum
{
  IMAGE_ATTACHMENT,
  IMAGE_REMOTE,
} ImageSource;

/* Sniff a supported image format from its header bytes. Returned strings are
   static and borrowed; returns NULL when unrecognized. */
const gchar *image_sniff_format     (const guint8  *data,
                                     gsize          length,
                                     const gchar  **mime_out,
                                     const gchar  **ext_out);
/* Return owned bytes, or NULL on read failure or size overflow. */
GBytes      *image_read_stream      (GInputStream  *stream,
                                     GCancellable  *cancel,
                                     GError       **error);
gboolean     image_dimensions_valid (ImageSource    source,
                                     gint           width,
                                     gint           height);
gboolean     image_format_available (const gchar   *name);
/* Return an owned preview. Optional outputs describe the original image;
   the MIME string is borrowed. */
GdkPixbuf   *decode_image           (GBytes        *bytes,
                                     ImageSource    source,
                                     const gchar  **mime,
                                     gint          *longest_side,
                                     GError       **error);
/* Return an owned image scaled to fit within max_width x max_height without
   upscaling. Optional outputs describe the original image; MIME is borrowed. */
GdkPixbuf   *decode_image_scaled    (GBytes        *bytes,
                                     ImageSource    source,
                                     gint           max_width,
                                     gint           max_height,
                                     const gchar  **mime,
                                     gint          *longest_side,
                                     GError       **error);
/* Return an owned texture sharing the pixbuf's pixel data. */
GdkTexture  *image_texture          (GdkPixbuf     *pixbuf);
/* Cancel and release the widget's reference to its pending image request. */
void         image_cancel           (gpointer       data);
