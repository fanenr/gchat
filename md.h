/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

typedef struct _MdStream MdStream;
typedef void (*MdImageCallback) (GtkWidget  *widget,
                                 GdkTexture *texture);

/* Apply the remote image policy to subsequently rendered Markdown. */
void       md_set_auto_load_images       (gboolean         enabled);
gboolean   md_get_auto_load_images       (void);
/* Retain the resolver for future image requests. NULL means direct. When
   fresh_connections is TRUE, avoid pooling so system proxy/PAC changes
   take effect immediately. */
void       md_set_proxy_resolver         (GProxyResolver  *resolver,
                                          gboolean         fresh_connections);

/* Return TRUE when url is an HTTPS URL without userinfo. */
gboolean   md_image_url_allowed          (const gchar     *url);

/* Fetch url for widget without credentials or redirects. Calls callback on
   the main loop with a borrowed texture, or NULL on failure. */
void       md_load_image_into            (GtkWidget       *widget,
                                          const gchar     *url,
                                          MdImageCallback  callback);

/* Fetch url up to lightbox resolution without credentials or redirects. */
void       md_load_image_full_into       (GtkWidget       *widget,
                                          const gchar     *url,
                                          MdImageCallback  callback);

/* Cancel any pending remote image load bound to widget. */
void       md_cancel_image_load          (GtkWidget       *widget);

/* Return a floating container for a remote image loaded on demand or
   automatically according to md_set_auto_load_images (). */
GtkWidget *md_image_widget               (const gchar     *url,
                                          const gchar     *alt,
                                          gboolean         fetch);

/* Track content height and remeasure wrapped text after width changes. */
void       md_watch_text_height          (GtkTextView *view);

/* Select the full paragraph (logical line) on triple-click in view. */
void       md_attach_paragraph_selection (GtkTextView *view);

/* Return pixels-below-lines for line_start, honoring Markdown gap tags. */
int        md_line_below_gap             (GtkTextView       *view,
                                          const GtkTextIter *line_start);

/* Scroll viewport when pointer_y leaves its vertical bounds during drag
   selection, clamping to target (plus a small margin) when non-NULL.
   Return the applied adjustment delta, or 0 if no scroll occurred. */
double     md_viewport_scroll_edge       (GtkWidget *target,
                                          GtkWidget *viewport,
                                          double     pointer_y,
                                          double     distance);

/* Render Markdown into box: the body goes into one read-only text
   view, while code blocks and tables become separate widgets. */
void       md_render                     (GtkBox      *box,
                                          const gchar *markdown);

/* Create an incremental Markdown renderer targeting box (borrowed). */
MdStream  *md_stream_new                 (GtkBox      *box);

/* Update box to show markdown[0..len), freezing committed blocks and updating
   only the active tail. When show_cursor is TRUE, draw a trailing caret. */
void       md_stream_update              (MdStream    *stream,
                                          const gchar *markdown,
                                          gsize        len,
                                          gboolean     show_cursor);

/* Finalize markdown in box and consume stream. */
void       md_stream_finish              (MdStream    *stream,
                                          const gchar *markdown);

/* Free stream state without removing rendered widgets from box. */
void       md_stream_free                (MdStream    *stream);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (MdStream, md_stream_free)

/* Recalculate list margins after a font change without replacing widgets. */
void       md_refresh_fonts              (GtkBox      *box);

/* The app implements this to report copy results and similar notices. */
void       app_toast                     (const gchar *msg);

/* The app implements this to open a remote image in the lightbox viewer. */
void       app_open_image_url            (const gchar *url,
                                          GdkTexture  *preview);

/* The app implements this to open a Copy/Save menu for a remote image. */
void       app_show_image_menu           (GtkWidget   *widget,
                                          gdouble      x,
                                          gdouble      y,
                                          GdkTexture  *texture);
