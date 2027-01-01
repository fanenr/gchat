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
  g_autofree gchar *session = store_session_path ();
  g_autofree gchar *dir = store_image_dir (session);
  return image_path_in_dir (dir, id);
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
  return image_read_stream (G_INPUT_STREAM (stream), cancellable, error);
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

/* The main thread maintains separate budgets for textures and metadata. */
typedef struct
{
  GHashTable *entries;
  GQueue      lru;
  guint       limit;
} ImageCache;

typedef struct
{
  gchar       *key;
  GList       *link; /* Borrowed queue node. */
  goffset      file_size;
  gint64       mtime;
  GdkTexture  *texture;
  const gchar *mime;
  gint         longest_side;
} ImageEntry;

static ImageCache textures = { .limit = 64 };
static ImageCache metadata = { .limit = 256 };

static void
image_entry_free (gpointer data)
{
  ImageEntry *entry = data;
  g_free (entry->key);
  g_clear_object (&entry->texture);
  g_free (entry);
}

static ImageEntry *
cache_lookup (ImageCache  *cache,
              const gchar *key)
{
  if (cache->entries == NULL || key == NULL)
    return NULL;
  ImageEntry *entry = g_hash_table_lookup (cache->entries, key);
  if (entry != NULL)
    {
      g_queue_unlink (&cache->lru, entry->link);
      g_queue_push_head_link (&cache->lru, entry->link);
    }
  return entry;
}

static ImageEntry *
cache_put (ImageCache  *cache,
           const gchar *key,
           goffset      file_size,
           gint64       mtime)
{
  if (cache->entries == NULL)
    {
      cache->entries = g_hash_table_new_full (g_str_hash, g_str_equal, NULL,
                                              image_entry_free);
    }
  ImageEntry *entry = cache_lookup (cache, key);
  if (entry == NULL)
    {
      if (cache->lru.length == cache->limit)
        {
          ImageEntry *oldest = g_queue_pop_tail (&cache->lru);
          g_hash_table_remove (cache->entries, oldest->key);
        }
      entry = g_new0 (ImageEntry, 1);
      entry->key = g_strdup (key);
      g_queue_push_head (&cache->lru, entry);
      entry->link = cache->lru.head;
      g_hash_table_insert (cache->entries, entry->key, entry);
    }
  entry->file_size = file_size;
  entry->mtime = mtime;
  return entry;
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
  ImageEntry *entry = cache_lookup (&textures, key);
  if (entry == NULL)
    return NULL;
  if (entry->file_size != file_size || entry->mtime != mtime)
    {
      g_queue_delete_link (&textures.lru, entry->link);
      g_hash_table_remove (textures.entries, key);
      return NULL;
    }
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
  ImageEntry *entry = cache_put (&textures, key, file_size, mtime);
  g_set_object (&entry->texture, texture);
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
  ImageEntry *entry = cache_put (&metadata, path, file_size, mtime);
  entry->mime = mime;
  entry->longest_side = longest_side;
}

gboolean
image_meta_cache_lookup (const gchar  *path,
                         const gchar **mime_out,
                         gint         *longest_side_out,
                         goffset      *file_size_out,
                         gint64       *mtime_out)
{
  ImageEntry *entry = cache_lookup (&metadata, path);
  if (entry == NULL)
    return FALSE;
  *mime_out = entry->mime;
  *longest_side_out = entry->longest_side;
  *file_size_out = entry->file_size;
  *mtime_out = entry->mtime;
  return TRUE;
}

void
clear_image_caches (void)
{
  g_queue_clear (&textures.lru);
  g_clear_pointer (&textures.entries, g_hash_table_unref);
  g_queue_clear (&metadata.lru);
  g_clear_pointer (&metadata.entries, g_hash_table_unref);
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
  return image_texture (pixbuf);
}

typedef struct
{
  GWeakRef         box;
  gchar           *path, *key;
  goffset          size;
  gint64           mtime;
  gboolean         thumbnail;
  gboolean         full_res;
  const gchar     *mime;
  gint             longest_side;
  MdImageCallback  callback;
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
preview_thread (GTask        *task,
                gpointer      source G_GNUC_UNUSED,
                gpointer      data,
                GCancellable *cancel)
{
  Preview *preview = data;
  if (g_task_return_error_if_cancelled (task))
    return;
  g_autoptr (GFile) file = g_file_new_for_path (preview->path);
  g_autoptr (GBytes) bytes = read_image_bytes (file, cancel, NULL);
  g_autoptr (GdkPixbuf) pixbuf = NULL;
  if (bytes != NULL)
    {
      pixbuf = preview->full_res
                   ? decode_image_scaled (bytes, IMAGE_ATTACHMENT,
                                          IMAGE_VIEWER_MAX_SIDE,
                                          IMAGE_VIEWER_MAX_SIDE, NULL, NULL,
                                          NULL)
                   : decode_image (bytes, IMAGE_ATTACHMENT, &preview->mime,
                                   &preview->longest_side, NULL);
    }
  GdkTexture *texture = pixbuf != NULL
                            ? preview_texture (pixbuf, preview->thumbnail)
                            : NULL;
  g_task_return_pointer (task, texture, g_object_unref);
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
  g_autoptr (GtkWidget) target = g_weak_ref_get (&preview->box);
  /* Ignore superseded requests, keeping timeout/failure callbacks intact. */
  if (target == NULL || app == NULL || app->closing ||
      g_object_get_data (G_OBJECT (target), "preview-cancel") !=
          g_task_get_cancellable (task))
    {
      return;
    }
  g_autoptr (GdkTexture) texture = g_task_propagate_pointer (task, NULL);
  if (texture != NULL && !preview->full_res)
    {
      image_meta_cache_put (preview->path, preview->mime, preview->longest_side,
                            preview->size, preview->mtime);
      image_texture_cache_put (preview->key, texture, preview->size,
                               preview->mtime);
    }
  if (preview->callback != NULL)
    {
      preview->callback (target, texture);
      return;
    }
  GtkBox *box = GTK_BOX (target);
  clear_box_children (box);
  if (texture == NULL)
    {
      gtk_box_append (box, missing_preview (preview->thumbnail));
      return;
    }
  gtk_box_append (box, preview_picture (texture));
}

static void
start_preview_task (GtkWidget       *target,
                    gchar           *path,
                    gchar           *key,
                    goffset          size,
                    gint64           mtime,
                    gboolean         thumbnail,
                    gboolean         full_res,
                    MdImageCallback  callback)
{
  Preview *preview = g_new0 (Preview, 1);
  g_weak_ref_init (&preview->box, target);
  preview->thumbnail = thumbnail;
  preview->full_res = full_res;
  preview->path = path;
  preview->key = key;
  preview->size = size;
  preview->mtime = mtime;
  preview->callback = callback;
  GCancellable *cancel = g_cancellable_new ();
  g_object_set_data_full (G_OBJECT (target), "preview-cancel", cancel,
                          image_cancel);
  g_autoptr (GTask) task = g_task_new (NULL, cancel, preview_done, NULL);
  g_task_set_task_data (task, preview, preview_free);
  g_task_run_in_thread (task, preview_thread);
}

void
image_cancel_load (GtkWidget *widget)
{
  if (widget != NULL)
    g_object_set_data (G_OBJECT (widget), "preview-cancel", NULL);
}

void
image_full_load (GtkWidget       *widget,
                 const gchar     *id,
                 MdImageCallback  callback)
{
  g_autofree gchar *path = image_path (id);
  goffset size;
  gint64 mtime;
  if (!stat_image_file (path, &size, &mtime))
    {
      callback (widget, NULL);
      return;
    }
  start_preview_task (widget, g_steal_pointer (&path), NULL, size, mtime, FALSE,
                      TRUE, callback);
}

void
image_preview_load (GtkWidget       *widget,
                    const gchar     *id,
                    MdImageCallback  callback)
{
  g_autofree gchar *path = image_path (id);
  goffset size;
  gint64 mtime;
  if (!stat_image_file (path, &size, &mtime))
    {
      callback (widget, NULL);
      return;
    }
  g_autofree gchar *key = g_strdup_printf ("%s:p", path);
  g_autoptr (GdkTexture) texture = image_texture_cache_get (key, size, mtime);
  if (texture != NULL)
    {
      callback (widget, texture);
      return;
    }
  start_preview_task (widget, g_steal_pointer (&path), g_steal_pointer (&key),
                      size, mtime, FALSE, FALSE, callback);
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
  start_preview_task (box, g_steal_pointer (&path), g_steal_pointer (&key),
                      size, mtime, thumbnail, FALSE, NULL);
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
  GApplication *gapp = g_application_get_default ();
  if (gapp != NULL)
    {
      g_application_hold (gapp);
      pick->held_app = g_object_ref (gapp);
    }
  return pick;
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
  if (app != NULL && app->image_cancel == pick->cancel)
    g_clear_object (&app->image_cancel);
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

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ImagePick, image_pick_free)

/* Persist already-validated image bytes under a new UUID. */
static gchar *
write_image_file (GBytes        *bytes,
                  GCancellable  *cancellable,
                  GError       **error)
{
  gsize length;
  const gchar *contents = g_bytes_get_data (bytes, &length);
  if (length > IMAGE_MAX_SIZE)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                           _ ("Image exceeds the 8 MiB limit"));
      return NULL;
    }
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
  return g_steal_pointer (&id);
}

static GdkTexture *
texture_thumbnail (GdkTexture *texture)
{
  g_autoptr (GdkTextureDownloader) downloader =
      gdk_texture_downloader_new (texture);
  gdk_texture_downloader_set_format (downloader, GDK_MEMORY_R8G8B8A8);
  gsize stride = 0;
  g_autoptr (GBytes) pixels =
      gdk_texture_downloader_download_bytes (downloader, &stride);
  g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_new_from_bytes (
      pixels, GDK_COLORSPACE_RGB, TRUE, 8, gdk_texture_get_width (texture),
      gdk_texture_get_height (texture), (gint) stride);
  return preview_texture (pixbuf, TRUE);
}

/* Return an owned UUID after storing a private copy. */
gchar *
save_image_bytes (GBytes        *bytes,
                  GCancellable  *cancellable,
                  GPtrArray     *thumbnails,
                  GError       **error)
{
  g_autoptr (GdkPixbuf) preview =
      decode_image (bytes, IMAGE_ATTACHMENT, NULL, NULL, error);
  if (preview == NULL)
    return NULL;
  g_autofree gchar *id = write_image_file (bytes, cancellable, error);
  if (id == NULL)
    return NULL;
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
                   gpointer      data)
{
  GTask *task = G_TASK (result);
  g_autoptr (ImagePick) pick = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) ids = g_task_propagate_pointer (task, &error);
  gboolean current = !request_busy () && image_pick_current (pick);
  if (ids != NULL && current)
    {
      for (guint i = 0; i < ids->len; i++)
        {
          const gchar *id = g_ptr_array_index (ids, i);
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
      GPtrArray **images = current_images ();
      if (*images == NULL)
        *images = g_steal_pointer (&ids);
      else
        g_ptr_array_extend_and_steal (*images, g_steal_pointer (&ids));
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
}

static void
import_texture_thread (GTask        *task,
                       gpointer      source,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
  GdkTexture *texture = GDK_TEXTURE (source);
  g_autoptr (GError) error = NULL;
  if (!image_dimensions_valid (IMAGE_ATTACHMENT,
                               gdk_texture_get_width (texture),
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
  g_autofree gchar *id = write_image_file (bytes, cancellable, &error);
  if (id == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
    }
  else
    {
      if (pick->thumbnails != NULL)
        g_ptr_array_add (pick->thumbnails, texture_thumbnail (texture));
      g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (ids, g_steal_pointer (&id));
      g_task_return_pointer (task, g_steal_pointer (&ids),
                             (GDestroyNotify) g_ptr_array_unref);
    }
}

/* Consume pick. The completion callback owns it until the worker returns,
   so application release and draft updates run on the main thread. */
static void
start_image_import (ImagePick  *pick,
                    GdkTexture *texture)
{
  GPtrArray *images = *current_images ();
  guint count = images != NULL ? images->len : 0;
  guint added = texture != NULL ? 1 : pick->files->len;
  if (count >= REQUEST_MAX_IMAGES || added > REQUEST_MAX_IMAGES - count)
    {
      app_toast (_ ("A request can contain at most 600 images"));
      image_pick_free (pick);
      return;
    }
  g_autoptr (GTask) task =
      g_task_new (texture, pick->cancel, import_image_done, pick);
  /* Keep the UUIDs visible when cancellation races with the file write. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, pick, NULL);
  g_task_run_in_thread (task, texture != NULL ? import_texture_thread
                                             : import_image_thread);
}

static void
image_selected (GObject      *source,
                GAsyncResult *result,
                gpointer      data)
{
  g_autoptr (ImagePick) pick = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GListModel) selection = gtk_file_dialog_open_multiple_finish (
      GTK_FILE_DIALOG (source), result, &error);
  if (!image_pick_current (pick) || request_busy ())
    return;
  if (selection != NULL)
    {
      pick->files = g_ptr_array_new_with_free_func (g_object_unref);
      for (guint i = 0; i < g_list_model_get_n_items (selection); i++)
        g_ptr_array_add (pick->files, g_list_model_get_item (selection, i));
      if (pick->files->len > 0)
        start_image_import (g_steal_pointer (&pick), NULL);
      return;
    }
  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      app_toast (error->message);
    }
}

void
on_attach_image (GtkButton *button G_GNUC_UNUSED,
                 gpointer   data G_GNUC_UNUSED)
{
  if (request_busy ())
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
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (app->window), pick->cancel,
                                 image_selected, pick);
}

static void
clipboard_image_ready (GObject      *source,
                       GAsyncResult *result,
                       gpointer      data)
{
  g_autoptr (ImagePick) pick = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = gdk_clipboard_read_texture_finish (
      GDK_CLIPBOARD (source), result, &error);
  if (!image_pick_current (pick) || request_busy ())
    return;
  if (texture == NULL)
    app_toast (error->message);
  else
    start_image_import (g_steal_pointer (&pick), texture);
}

static void
clipboard_files_ready (GObject      *source,
                       GAsyncResult *result,
                       gpointer      data)
{
  g_autoptr (ImagePick) pick = data;
  GdkClipboard *clipboard = GDK_CLIPBOARD (source);
  g_autoptr (GError) error = NULL;
  const GValue *value = gdk_clipboard_read_value_finish (clipboard, result,
                                                         &error);
  if (!image_pick_current (pick))
    return;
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
      if (request_busy ())
        {
          app_toast (_ ("Generating. Click ■ to stop"));
        }
      else if (local_files)
        {
          pick->files = g_steal_pointer (&local);
          start_image_import (g_steal_pointer (&pick), NULL);
          return;
        }
      else
        {
          GCancellable *cancel = pick->cancel;
          gdk_clipboard_read_texture_async (clipboard, cancel,
                                            clipboard_image_ready,
                                            g_steal_pointer (&pick));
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
  if (texture && request_busy ())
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
