/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

/* Return an owned path for a UUID inside dir, never a path from stored data. */
gchar *
image_path_in_dir (const gchar *dir,
                   const gchar *id)
{
  if (dir == NULL || id == NULL || !g_uuid_string_is_valid (id))
    return NULL;
  return g_build_filename (dir, id, NULL);
}

/* Return an owned path for a UUID, never a path from stored data. */
gchar *
image_path (const gchar *id)
{
  if (id == NULL || !g_uuid_string_is_valid (id))
    return NULL;
  g_autofree gchar *session = store_session_path ();
  g_autofree gchar *dir = store_image_dir (session);
  return g_build_filename (dir, id, NULL);
}

/* Return the owned bytes, bounded independently of the source file size. */
GBytes *
read_image_bytes (GFile         *file,
                  GCancellable  *cancellable,
                  GError       **error)
{
  g_autoptr (GFileInputStream) stream = g_file_read (file, cancellable, error);
  if (stream == NULL)
    return NULL;
  g_autoptr (GByteArray) data = g_byte_array_new ();
  guint8 buffer[16384];
  gssize count;
  while ((count = g_input_stream_read (G_INPUT_STREAM (stream), buffer,
                                       sizeof buffer, cancellable, error)) > 0)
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

static gboolean
image_dimensions_valid (gint width,
                        gint height)
{
  return width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
         (gint64) width * height <= 16000000;
}

typedef struct
{
  gint     longest_side;
  gboolean invalid;
} ImageDimensions;

static void
image_size_prepared (GdkPixbufLoader *loader,
                     gint             width,
                     gint             height,
                     gpointer         data)
{
  ImageDimensions *dimensions = data;
  dimensions->longest_side = MAX (width, height);
  dimensions->invalid = !image_dimensions_valid (width, height);
  if (dimensions->invalid)
    {
      /* GdkPixbufLoader cannot abort inside size-prepared; shrink to 1x1 to
         avoid allocating the full oversized bitmap before rejecting it. */
      gdk_pixbuf_loader_set_size (loader, 1, 1);
    }
  else if (width > 320 || height > 240)
    {
      /* Decode a small preview, not the original-sized bitmap. */
      gdouble scale = MIN (320.0 / width, 240.0 / height);
      gdk_pixbuf_loader_set_size (loader, MAX (1, (gint) (width * scale)),
                                  MAX (1, (gint) (height * scale)));
    }
}

typedef struct
{
  const gchar *name;
  const gchar *mime;
} ImageFormat;

static const ImageFormat SUPPORTED_IMAGE_FORMATS[] = {
  { "png", "image/png" },
  { "jpeg", "image/jpeg" },
  { "gif", "image/gif" },
  { "webp", "image/webp" },
};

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

GtkFileFilter *
image_file_filter_new (void)
{
  GtkFileFilter *filter = gtk_file_filter_new ();
  gtk_file_filter_set_name (filter, _ ("Images"));
  for (guint i = 0; i < G_N_ELEMENTS (SUPPORTED_IMAGE_FORMATS); i++)
    {
      if (image_format_available (SUPPORTED_IMAGE_FORMATS[i].name))
        gtk_file_filter_add_mime_type (filter, SUPPORTED_IMAGE_FORMATS[i].mime);
    }
  return filter;
}

/* Return an owned preview and optionally the borrowed MIME type and the
   longest side before scaling. */
GdkPixbuf *
decode_image (GBytes       *bytes,
              const gchar **mime,
              gint         *longest_side,
              GError      **error)
{
  gsize length;
  const guint8 *data = g_bytes_get_data (bytes, &length);
  const gchar *expected = NULL, *type = NULL;
  if (length >= 8 && memcmp (data, "\x89PNG\r\n\x1a\n", 8) == 0)
    {
      expected = "png";
      type = "image/png";
    }
  else if (length >= 3 && memcmp (data, "\xff\xd8\xff", 3) == 0)
    {
      expected = "jpeg";
      type = "image/jpeg";
    }
  else if (length >= 6 && (memcmp (data, "GIF87a", 6) == 0 ||
                           memcmp (data, "GIF89a", 6) == 0))
    {
      expected = "gif";
      type = "image/gif";
    }
  else if (length >= 12 && memcmp (data, "RIFF", 4) == 0 &&
           memcmp (data + 8, "WEBP", 4) == 0)
    {
      expected = "webp";
      type = "image/webp";
    }
  if (expected == NULL || !image_format_available (expected))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Unsupported image format"));
      return NULL;
    }
  g_autoptr (GdkPixbufLoader) loader = gdk_pixbuf_loader_new ();
  ImageDimensions dimensions = { 0 };
  g_signal_connect (loader, "size-prepared", G_CALLBACK (image_size_prepared),
                    &dimensions);
  gboolean written = gdk_pixbuf_loader_write (loader, data, length, error);
  g_autoptr (GError) close_error = NULL;
  gboolean closed = gdk_pixbuf_loader_close (loader, &close_error);
  if (!written)
    return NULL;
  if (!closed)
    {
      g_propagate_error (error, g_steal_pointer (&close_error));
      return NULL;
    }
  if (dimensions.invalid)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Image dimensions are too large"));
      return NULL;
    }
  GdkPixbufFormat *format = gdk_pixbuf_loader_get_format (loader);
  g_autofree gchar *name = format != NULL
                               ? gdk_pixbuf_format_get_name (format)
                               : NULL;
  GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf (loader);
  if (pixbuf == NULL || g_strcmp0 (name, expected) != 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           _ ("Unsupported image format"));
      return NULL;
    }
  if (mime != NULL)
    *mime = type;
  if (longest_side != NULL)
    *longest_side = dimensions.longest_side;
  return g_object_ref (pixbuf);
}

#define IMAGE_TEXTURE_CACHE_MAX 64
#define IMAGE_META_CACHE_MAX 256

typedef struct
{
  gchar       *key;
  GdkTexture  *texture;
  goffset      file_size;
  gint64       mtime;
  GList       *link; /* Borrowed node inside image_texture_lru. */
} ImageTextureEntry;

typedef struct
{
  gchar       *path;
  const gchar *mime;
  gint         longest_side;
  goffset      file_size;
  gint64       mtime;
  GList       *link; /* Borrowed node inside image_meta_lru. */
} ImageMetaEntry;

static GHashTable *image_texture_cache;
static GQueue      image_texture_lru = G_QUEUE_INIT;
static GHashTable *image_meta_cache;
static GQueue      image_meta_lru = G_QUEUE_INIT;

static void
image_texture_entry_free (gpointer data)
{
  ImageTextureEntry *entry = data;
  g_free (entry->key);
  g_clear_object (&entry->texture);
  g_free (entry);
}

static void
image_meta_entry_free (gpointer data)
{
  ImageMetaEntry *entry = data;
  g_free (entry->path);
  g_free (entry);
}

gboolean
stat_image_file (const gchar *path,
                 goffset     *size_out,
                 gint64      *mtime_out)
{
  GStatBuf st;
  if (path == NULL || g_stat (path, &st) != 0)
    return FALSE;
  *size_out = (goffset) st.st_size;
  *mtime_out = (gint64) st.st_mtime;
  return TRUE;
}

GdkTexture *
image_texture_cache_get (const gchar *key,
                         goffset      file_size,
                         gint64       mtime)
{
  if (key == NULL || image_texture_cache == NULL)
    return NULL;
  ImageTextureEntry *entry = g_hash_table_lookup (image_texture_cache, key);
  if (entry == NULL)
    return NULL;
  if (entry->file_size != file_size || entry->mtime != mtime)
    {
      g_queue_delete_link (&image_texture_lru, entry->link);
      g_hash_table_remove (image_texture_cache, key);
      return NULL;
    }
  g_queue_unlink (&image_texture_lru, entry->link);
  g_queue_push_head_link (&image_texture_lru, entry->link);
  return g_object_ref (entry->texture);
}

void
image_texture_cache_put (const gchar *key,
                         GdkTexture  *texture,
                         goffset      file_size,
                         gint64       mtime)
{
  if (key == NULL || texture == NULL)
    return;
  if (image_texture_cache == NULL)
    {
      image_texture_cache = g_hash_table_new_full (
          g_str_hash, g_str_equal, NULL, image_texture_entry_free);
    }
  ImageTextureEntry *existing = g_hash_table_lookup (image_texture_cache, key);
  if (existing != NULL)
    {
      g_queue_delete_link (&image_texture_lru, existing->link);
      g_hash_table_remove (image_texture_cache, key);
    }
  while (image_texture_lru.length >= IMAGE_TEXTURE_CACHE_MAX)
    {
      ImageTextureEntry *oldest = g_queue_pop_tail (&image_texture_lru);
      g_hash_table_remove (image_texture_cache, oldest->key);
    }
  ImageTextureEntry *entry = g_new0 (ImageTextureEntry, 1);
  entry->key = g_strdup (key);
  entry->texture = g_object_ref (texture);
  entry->file_size = file_size;
  entry->mtime = mtime;
  g_queue_push_head (&image_texture_lru, entry);
  entry->link = image_texture_lru.head;
  g_hash_table_insert (image_texture_cache, entry->key, entry);
}

void
image_meta_cache_put (const gchar *path,
                      const gchar *mime,
                      gint         longest_side,
                      goffset      file_size,
                      gint64       mtime)
{
  if (path == NULL || mime == NULL)
    return;
  if (image_meta_cache == NULL)
    {
      image_meta_cache = g_hash_table_new_full (
          g_str_hash, g_str_equal, NULL, image_meta_entry_free);
    }
  ImageMetaEntry *existing = g_hash_table_lookup (image_meta_cache, path);
  if (existing != NULL)
    {
      g_queue_delete_link (&image_meta_lru, existing->link);
      g_hash_table_remove (image_meta_cache, path);
    }
  while (image_meta_lru.length >= IMAGE_META_CACHE_MAX)
    {
      ImageMetaEntry *oldest = g_queue_pop_tail (&image_meta_lru);
      g_hash_table_remove (image_meta_cache, oldest->path);
    }
  ImageMetaEntry *entry = g_new0 (ImageMetaEntry, 1);
  entry->path = g_strdup (path);
  entry->mime = mime;
  entry->longest_side = longest_side;
  entry->file_size = file_size;
  entry->mtime = mtime;
  g_queue_push_head (&image_meta_lru, entry);
  entry->link = image_meta_lru.head;
  g_hash_table_insert (image_meta_cache, entry->path, entry);
}

gboolean
image_meta_cache_lookup (const gchar  *path,
                         const gchar **mime_out,
                         gint         *longest_side_out,
                         goffset      *file_size_out,
                         gint64       *mtime_out)
{
  if (path == NULL || image_meta_cache == NULL)
    return FALSE;
  ImageMetaEntry *entry = g_hash_table_lookup (image_meta_cache, path);
  if (entry == NULL)
    return FALSE;
  g_queue_unlink (&image_meta_lru, entry->link);
  g_queue_push_head_link (&image_meta_lru, entry->link);
  *mime_out = entry->mime;
  *longest_side_out = entry->longest_side;
  *file_size_out = entry->file_size;
  *mtime_out = entry->mtime;
  return TRUE;
}

void
clear_image_caches (void)
{
  g_queue_clear (&image_texture_lru);
  g_clear_pointer (&image_texture_cache, g_hash_table_unref);
  g_queue_clear (&image_meta_lru);
  g_clear_pointer (&image_meta_cache, g_hash_table_unref);
}

/* Textures are immutable. Only the main thread updates the shared caches. */
static GdkTexture *
preview_texture (GdkPixbuf *pixbuf,
                 gboolean   thumbnail)
{
  g_autoptr (GdkPixbuf) scaled = NULL;
  if (thumbnail)
    {
      gint width = gdk_pixbuf_get_width (pixbuf);
      gint height = gdk_pixbuf_get_height (pixbuf);
      gint side = MIN (width, height);
      g_autoptr (GdkPixbuf) square = gdk_pixbuf_new_subpixbuf (
          pixbuf, (width - side) / 2, (height - side) / 2, side, side);
      scaled = gdk_pixbuf_scale_simple (square, ATTACHMENT_THUMB_SIZE,
                                        ATTACHMENT_THUMB_SIZE,
                                        GDK_INTERP_BILINEAR);
      pixbuf = scaled;
    }
  g_autoptr (GBytes) pixels = gdk_pixbuf_read_pixel_bytes (pixbuf);
  GdkMemoryFormat format = gdk_pixbuf_get_has_alpha (pixbuf)
                               ? GDK_MEMORY_R8G8B8A8
                               : GDK_MEMORY_R8G8B8;
  return gdk_memory_texture_new (
      gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf), format,
      pixels, gdk_pixbuf_get_rowstride (pixbuf));
}

typedef struct
{
  GWeakRef     box;
  gchar       *path, *key;
  goffset      size;
  gint64       mtime;
  gboolean     thumbnail;
  const gchar *mime;
  gint         longest_side;
} Preview;

static void
preview_free (gpointer data)
{
  Preview *preview = data;
  g_weak_ref_clear (&preview->box);
  g_free (preview->path);
  g_free (preview->key);
  g_free (preview);
}

static void
preview_cancel (gpointer data)
{
  g_cancellable_cancel (data);
  g_object_unref (data);
}

static void
preview_thread (GTask        *task,
                gpointer      source G_GNUC_UNUSED,
                gpointer      data,
                GCancellable *cancel)
{
  Preview *preview = data;
  if (g_task_return_error_if_cancelled (task))
    return;
  g_autoptr (GFile) file = g_file_new_for_path (preview->path);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = read_image_bytes (file, cancel, &error);
  g_autoptr (GdkPixbuf) pixbuf = NULL;
  if (bytes != NULL)
    {
      pixbuf = decode_image (bytes, &preview->mime, &preview->longest_side,
                             &error);
    }
  if (pixbuf == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
    }
  else
    {
      GdkTexture *texture = preview_texture (pixbuf, preview->thumbnail);
      g_task_return_pointer (task, texture, g_object_unref);
    }
}

static GtkWidget *
preview_picture (GdkTexture *texture)
{
  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  gtk_picture_set_alternative_text (GTK_PICTURE (picture),
                                    _ ("Attached image"));
  gtk_widget_set_size_request (picture, gdk_texture_get_width (texture),
                               gdk_texture_get_height (texture));
  gtk_widget_set_halign (picture, GTK_ALIGN_START);
  return picture;
}

static GtkWidget *
missing_preview (gboolean thumbnail)
{
  if (!thumbnail)
    return gtk_label_new (_ ("Image unavailable"));
  GtkWidget *icon = gtk_image_new_from_icon_name ("image-missing-symbolic");
  gtk_widget_set_size_request (icon, ATTACHMENT_THUMB_SIZE,
                               ATTACHMENT_THUMB_SIZE);
  gtk_widget_set_tooltip_text (icon, _ ("Image unavailable"));
  return icon;
}

static void
preview_done (GObject      *source G_GNUC_UNUSED,
              GAsyncResult *result,
              gpointer      data G_GNUC_UNUSED)
{
  GTask *task = G_TASK (result);
  Preview *preview = g_task_get_task_data (task);
  g_autoptr (GtkBox) box = g_weak_ref_get (&preview->box);
  if (box == NULL || app == NULL || app->closing)
    return;
  g_autoptr (GdkTexture) texture = g_task_propagate_pointer (task, NULL);
  clear_box_children (box);
  if (texture == NULL)
    {
      gtk_box_append (box, missing_preview (preview->thumbnail));
      return;
    }
  image_meta_cache_put (preview->path, preview->mime, preview->longest_side,
                        preview->size, preview->mtime);
  image_texture_cache_put (preview->key, texture, preview->size,
                           preview->mtime);
  gtk_box_append (box, preview_picture (texture));
}

GtkWidget *
image_widget (const gchar *id,
              gboolean     thumbnail)
{
  g_autofree gchar *path = image_path (id);
  goffset size;
  gint64 mtime;
  if (!stat_image_file (path, &size, &mtime))
    return missing_preview (thumbnail);
  g_autofree gchar *key =
      g_strdup_printf ("%s:%c", path, thumbnail ? 't' : 'p');
  g_autoptr (GdkTexture) texture = image_texture_cache_get (key, size, mtime);
  if (texture != NULL)
    return preview_picture (texture);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_halign (box, GTK_ALIGN_START);
  if (thumbnail)
    {
      gtk_widget_set_size_request (box, ATTACHMENT_THUMB_SIZE,
                                   ATTACHMENT_THUMB_SIZE);
    }
  gtk_box_append (GTK_BOX (box), gtk_label_new ("…"));
  Preview *preview = g_new0 (Preview, 1);
  g_weak_ref_init (&preview->box, box);
  preview->thumbnail = thumbnail;
  preview->path = g_steal_pointer (&path);
  preview->key = g_steal_pointer (&key);
  preview->size = size;
  preview->mtime = mtime;
  GCancellable *cancel = g_cancellable_new ();
  g_object_set_data_full (G_OBJECT (box), "preview-cancel", cancel,
                          preview_cancel);
  g_autoptr (GTask) task = g_task_new (NULL, cancel, preview_done, NULL);
  g_task_set_task_data (task, preview, preview_free);
  g_task_run_in_thread (task, preview_thread);
  return box;
}

typedef struct
{
  GCancellable *cancel;
  GPtrArray    *files;
  GPtrArray    *thumbnails;
  GApplication *held_app;

  gboolean      has_texture;
} ImagePick;

static ImagePick *
image_pick_new (void)
{
  g_assert_null (app->image_cancel);
  app->image_cancel = g_cancellable_new ();
  ImagePick *pick = g_new0 (ImagePick, 1);
  pick->cancel = g_object_ref (app->image_cancel);
  pick->thumbnails = g_ptr_array_new_with_free_func (g_object_unref);
  return pick;
}

static void
image_pick_hold (ImagePick *pick)
{
  GApplication *gapp = g_application_get_default ();
  if (gapp != NULL)
    {
      g_application_hold (gapp);
      pick->held_app = g_object_ref (gapp);
    }
}

static gboolean
image_pick_current (ImagePick *pick)
{
  return !app->closing && app->image_cancel == pick->cancel &&
         !g_cancellable_is_cancelled (pick->cancel);
}

static void
image_pick_free (ImagePick *pick)
{
  if (pick->held_app != NULL)
    {
      g_application_release (pick->held_app);
      g_clear_object (&pick->held_app);
    }
  g_clear_object (&pick->cancel);
  g_clear_pointer (&pick->files, g_ptr_array_unref);
  g_ptr_array_unref (pick->thumbnails);
  g_free (pick);
}

static void
image_pick_finished (ImagePick *pick)
{
  if (app != NULL && app->image_cancel == pick->cancel)
    g_clear_object (&app->image_cancel);
  if (pick->held_app != NULL)
    {
      g_application_release (pick->held_app);
      g_clear_object (&pick->held_app);
    }
}

/* Return an owned UUID after storing a private copy. */
gchar *
save_image_bytes (GBytes        *bytes,
                  GCancellable  *cancellable,
                  GPtrArray     *thumbnails,
                  GError       **error)
{
  if (g_bytes_get_size (bytes) > IMAGE_MAX_SIZE)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                           _ ("Image exceeds the 8 MiB limit"));
      return NULL;
    }
  g_autoptr (GdkPixbuf) preview = decode_image (bytes, NULL, NULL, error);
  if (preview == NULL)
    return NULL;
  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return NULL;
  g_autofree gchar *id = g_uuid_string_random ();
  g_autofree gchar *path = image_path (id);
  g_autofree gchar *dir = g_path_get_dirname (path);
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno), "%s",
                   g_strerror (errno));
      return NULL;
    }
  gsize length;
  const gchar *contents = g_bytes_get_data (bytes, &length);
  if (!g_file_set_contents_full (path, contents, (gssize) length,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, error))
    {
      return NULL;
    }
  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    {
      g_unlink (path);
      return NULL;
    }
  if (thumbnails != NULL)
    g_ptr_array_add (thumbnails, preview_texture (preview, TRUE));
  return g_steal_pointer (&id);
}

/* Return an owned UUID for the imported file. */
gchar *
import_image (GFile         *file,
              GCancellable  *cancellable,
              GPtrArray     *thumbnails,
              GError       **error)
{
  g_autoptr (GBytes) bytes = read_image_bytes (file, cancellable, error);
  return bytes != NULL
      ? save_image_bytes (bytes, cancellable, thumbnails, error)
      : NULL;
}

/* Only discard files from a batch that was never committed to a draft. */
static void
discard_imported_images (GPtrArray *ids)
{
  for (guint i = 0; i < ids->len; i++)
    {
      g_autofree gchar *path = image_path (g_ptr_array_index (ids, i));
      g_unlink (path);
    }
}

static void
import_image_thread (GTask        *task,
                     gpointer      source G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable)
{
  ImagePick *pick = task_data;
  g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < pick->files->len; i++)
    {
      GFile *file = g_ptr_array_index (pick->files, i);
      g_autoptr (GError) error = NULL;
      g_autofree gchar *id =
          import_image (file, cancellable, pick->thumbnails, &error);
      if (id == NULL)
        {
          g_autofree gchar *name = g_file_get_basename (file);
          if (name != NULL)
            {
              g_autofree gchar *label = g_filename_display_name (name);
              g_prefix_error (&error, "%s: ", label);
            }
          discard_imported_images (ids);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
      g_ptr_array_add (ids, g_steal_pointer (&id));
    }
  g_task_return_pointer (task, g_steal_pointer (&ids),
                         (GDestroyNotify) g_ptr_array_unref);
}

static void
import_image_done (GObject      *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer      data G_GNUC_UNUSED)
{
  GTask *task = G_TASK (result);
  ImagePick *pick = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) ids = g_task_propagate_pointer (task, &error);
  gboolean current = !app->busy && image_pick_current (pick);
  if (ids != NULL && current)
    {
      GPtrArray **images = current_images ();
      if (*images == NULL)
        *images = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; i < ids->len; i++)
        {
          const gchar *id = g_ptr_array_index (ids, i);
          g_ptr_array_add (*images, g_strdup (id));
          g_autofree gchar *path = image_path (id);
          goffset size;
          gint64 mtime;
          if (stat_image_file (path, &size, &mtime))
            {
              g_autofree gchar *key = g_strconcat (path, ":t", NULL);
              GdkTexture *texture = g_ptr_array_index (pick->thumbnails, i);
              image_texture_cache_put (key, texture, size, mtime);
            }
        }
      app->chat->dirty = TRUE;
      refresh_images ();
      save_session ();
    }
  else if (ids != NULL)
    {
      discard_imported_images (ids);
    }
  else if (current)
    {
      app_toast (error->message);
    }
  image_pick_finished (pick);
}

/* Consume pick; the task holds its own reference to the supplied files. */
static void
start_file_import (GPtrArray *files,
                   ImagePick *pick)
{
  GPtrArray *images = *current_images ();
  guint count = images != NULL ? images->len : 0;
  if (count >= REQUEST_MAX_IMAGES || files->len > REQUEST_MAX_IMAGES - count)
    {
      app_toast (_ ("A request can contain at most 600 images"));
      image_pick_finished (pick);
      image_pick_free (pick);
      return;
    }
  pick->files = g_ptr_array_ref (files);
  g_autoptr (GTask) task =
      g_task_new (NULL, pick->cancel, import_image_done, NULL);
  /* Keep the UUIDs visible when cancellation races with the file write. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, pick, (GDestroyNotify) image_pick_free);
  g_task_run_in_thread (task, import_image_thread);
}

static void
image_selected (GObject      *source,
                GAsyncResult *result,
                gpointer      data)
{
  ImagePick *pick = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GListModel) selection = gtk_file_dialog_open_multiple_finish (
      GTK_FILE_DIALOG (source), result, &error);
  gboolean current = !app->busy && image_pick_current (pick);
  if (selection != NULL && current)
    {
      g_autoptr (GPtrArray) files =
          g_ptr_array_new_with_free_func (g_object_unref);
      for (guint i = 0; i < g_list_model_get_n_items (selection); i++)
        g_ptr_array_add (files, g_list_model_get_item (selection, i));
      if (files->len > 0)
        {
          start_file_import (files, pick);
          return;
        }
    }
  if (selection == NULL && current &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      app_toast (error->message);
    }
  image_pick_finished (pick);
  image_pick_free (pick);
}

void
on_attach_image (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data G_GNUC_UNUSED)
{
  if (app->busy)
    return;
  if (app->image_cancel != NULL)
    {
      app_toast (_ ("Wait for images to finish loading"));
      return;
    }
  ImagePick *pick = image_pick_new ();
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _ ("Select images"));
  g_autoptr (GtkFileFilter) filter = image_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  image_pick_hold (pick);
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (app->window), pick->cancel,
                                 image_selected, pick);
}

static void
import_texture_thread (GTask        *task,
                       gpointer      source,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
  GdkTexture *texture = GDK_TEXTURE (source);
  g_autoptr (GError) error = NULL;
  if (!image_dimensions_valid (gdk_texture_get_width (texture),
                               gdk_texture_get_height (texture)))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "%s", _ ("Image dimensions are too large"));
      return;
    }
  if (g_cancellable_set_error_if_cancelled (cancellable, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }
  g_autoptr (GBytes) bytes = gdk_texture_save_to_png_bytes (texture);
  if (bytes == NULL)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                               _ ("Unable to encode clipboard image"));
      return;
    }
  ImagePick *pick = task_data;
  g_autofree gchar *id =
      save_image_bytes (bytes, cancellable, pick->thumbnails, &error);
  if (id == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
    }
  else
    {
      g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (ids, g_steal_pointer (&id));
      g_task_return_pointer (task, g_steal_pointer (&ids),
                             (GDestroyNotify) g_ptr_array_unref);
    }
}

static void
clipboard_image_ready (GObject      *source,
                       GAsyncResult *result,
                       gpointer      data)
{
  ImagePick *pick = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = gdk_clipboard_read_texture_finish (
      GDK_CLIPBOARD (source), result, &error);
  gboolean current = !app->busy && image_pick_current (pick);
  if (texture == NULL || !current)
    {
      if (texture == NULL && current)
        app_toast (error->message);
      image_pick_finished (pick);
      image_pick_free (pick);
      return;
    }
  GPtrArray *images = *current_images ();
  if (images != NULL && images->len >= REQUEST_MAX_IMAGES)
    {
      app_toast (_ ("A request can contain at most 600 images"));
      image_pick_finished (pick);
      image_pick_free (pick);
      return;
    }
  g_autoptr (GTask) task =
      g_task_new (texture, pick->cancel, import_image_done, NULL);
  /* Keep the UUID visible when cancellation races with the file write. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, pick, (GDestroyNotify) image_pick_free);
  g_task_run_in_thread (task, import_texture_thread);
}

static void
clipboard_files_ready (GObject      *source,
                       GAsyncResult *result,
                       gpointer      data)
{
  ImagePick *pick = data;
  GdkClipboard *clipboard = GDK_CLIPBOARD (source);
  g_autoptr (GError) error = NULL;
  const GValue *value = gdk_clipboard_read_value_finish (clipboard, result,
                                                         &error);
  if (!image_pick_current (pick))
    {
      image_pick_finished (pick);
      image_pick_free (pick);
      return;
    }
  GdkFileList *list = value != NULL ? g_value_get_boxed (value) : NULL;
  g_autoptr (GSList) files =
      list != NULL ? gdk_file_list_get_files (list) : NULL;
  g_autoptr (GPtrArray) local = g_ptr_array_new_with_free_func (g_object_unref);
  GSList *entry;
  for (entry = files; entry != NULL; entry = entry->next)
    {
      if (!g_file_is_native (G_FILE (entry->data)))
        break;
      g_ptr_array_add (local, g_object_ref (entry->data));
    }
  gboolean local_files = entry == NULL && local->len > 0;
  if (local_files || pick->has_texture)
    {
      if (app->busy)
        {
          app_toast (_ ("Generating. Click ■ to stop"));
        }
      else if (local_files)
        {
          start_file_import (local, pick);
          return;
        }
      else
        {
          gdk_clipboard_read_texture_async (clipboard, pick->cancel,
                                            clipboard_image_ready, pick);
          return;
        }
    }
  else if (value == NULL)
    {
      app_toast (error->message);
    }
  else
    {
      const GdkContentFormats *formats = gdk_clipboard_get_formats (clipboard);
      if (files != NULL && files->next == NULL &&
          gdk_content_formats_contain_gtype (formats, G_TYPE_STRING))
        {
          GtkTextView *view = GTK_TEXT_VIEW (app->input);
          GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
          gtk_text_buffer_paste_clipboard (buffer, clipboard, NULL,
                                           gtk_text_view_get_editable (view));
        }
      else
        {
          app_toast (_ ("Only local image files can be pasted"));
        }
    }
  image_pick_finished (pick);
  image_pick_free (pick);
}

static gboolean
paste_image (GdkClipboard *clipboard)
{
  const GdkContentFormats *formats = gdk_clipboard_get_formats (clipboard);
  gboolean texture =
      gdk_content_formats_contain_gtype (formats, GDK_TYPE_TEXTURE);
  gboolean files =
      gdk_content_formats_contain_gtype (formats, GDK_TYPE_FILE_LIST);
  if (!texture && !files)
    return FALSE;
  if (texture && app->busy)
    {
      app_toast (_ ("Generating. Click ■ to stop"));
      return TRUE;
    }
  if (app->image_cancel != NULL)
    {
      app_toast (_ ("Wait for images to finish loading"));
      return TRUE;
    }
  ImagePick *pick = image_pick_new ();
  pick->has_texture = texture;
  image_pick_hold (pick);
  /* Prefer the originals when the clipboard also offers a bitmap. */
  if (files)
    {
      gdk_clipboard_read_value_async (clipboard, GDK_TYPE_FILE_LIST,
                                      G_PRIORITY_DEFAULT, pick->cancel,
                                      clipboard_files_ready, pick);
    }
  else
    {
      gdk_clipboard_read_texture_async (clipboard, pick->cancel,
                                        clipboard_image_ready, pick);
    }
  return TRUE;
}

void
on_input_paste (GtkTextView *view,
                gpointer     data G_GNUC_UNUSED)
{
  GdkClipboard *clipboard = gtk_widget_get_clipboard (GTK_WIDGET (view));
  if (paste_image (clipboard))
    g_signal_stop_emission_by_name (view, "paste-clipboard");
}
