/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <string.h>

typedef struct
{
  SoupMessage  *message;
  GCancellable *cancel;
  gboolean      manual;
} UpdateRequest;

void
update_info_free (UpdateInfo *info)
{
  if (info == NULL)
    return;
  g_free (info->version);
  g_free (info->url);
  g_free (info);
}

static void
update_request_free (UpdateRequest *request)
{
  g_clear_object (&request->message);
  g_clear_object (&request->cancel);
  g_free (request);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (UpdateRequest, update_request_free)

gboolean
update_url_valid (const gchar *url)
{
  if (url == NULL || !*url)
    return FALSE;
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  if (uri == NULL)
    return FALSE;
  const gchar *scheme = g_uri_get_scheme (uri);
  const gchar *host = g_uri_get_host (uri);
  return scheme != NULL && g_ascii_strcasecmp (scheme, "https") == 0 &&
         host != NULL && g_ascii_strcasecmp (host, "github.com") == 0 &&
         g_uri_get_port (uri) == -1 && g_uri_get_user (uri) == NULL &&
         g_uri_get_password (uri) == NULL;
}

static gboolean
parse_version_part (const gchar *start,
                    const gchar *end,
                    guint       *out)
{
  if (start == end)
    return FALSE;
  guint64 value = 0;
  for (const gchar *p = start; p < end; p++)
    {
      if (!g_ascii_isdigit (*p))
        return FALSE;
      value = value * 10 + (guint) (*p - '0');
      if (value > G_MAXUINT)
        return FALSE;
    }
  *out = (guint) value;
  return TRUE;
}

gboolean
update_parse_version (const gchar *text,
                      guint        parts[3])
{
  if (text == NULL || !*text)
    return FALSE;
  if (*text == 'v' || *text == 'V')
    text++;
  if (!*text)
    return FALSE;

  parts[0] = 0;
  parts[1] = 0;
  parts[2] = 0;

  guint count = 0;
  const gchar *cursor = text;
  while (TRUE)
    {
      if (count >= 3)
        return FALSE;
      const gchar *dot = strchr (cursor, '.');
      const gchar *end = dot != NULL ? dot : cursor + strlen (cursor);
      if (!parse_version_part (cursor, end, &parts[count]))
        return FALSE;
      count++;
      if (dot == NULL)
        break;
      cursor = dot + 1;
    }
  return count >= 2;
}

gboolean
update_is_newer (const gchar *current,
                 const gchar *candidate)
{
  guint cur[3], next[3];
  if (!update_parse_version (current, cur) ||
      !update_parse_version (candidate, next))
    {
      return FALSE;
    }
  for (guint i = 0; i < 3; i++)
    {
      if (next[i] != cur[i])
        return next[i] > cur[i];
    }
  return FALSE;
}

static gboolean
member_flag (JsonObject  *obj,
             const gchar *name)
{
  JsonNode *node = json_object_get_member (obj, name);
  return node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
         json_node_get_value_type (node) == G_TYPE_BOOLEAN &&
         json_node_get_boolean (node);
}

/* Return an owned UpdateInfo parsed from a GitHub release response, or NULL. */
UpdateInfo *
parse_update_release (GBytes *bytes)
{
  if (bytes == NULL)
    return NULL;
  gsize len;
  const gchar *data = g_bytes_get_data (bytes, &len);
  if (len == 0 || len > UPDATE_MAX_BYTES || memchr (data, '\0', len) != NULL)
    return NULL;
  g_autoptr (JsonObject) root = parse_response (data, len);
  if (root == NULL)
    return NULL;
  if (member_flag (root, "draft") || member_flag (root, "prerelease"))
    return NULL;

  const gchar *tag = member_string (root, "tag_name");
  const gchar *url = member_string (root, "html_url");
  guint parts[3];
  if (!update_parse_version (tag, parts) || !update_url_valid (url))
    return NULL;

  const gchar *version = (*tag == 'v' || *tag == 'V') ? tag + 1 : tag;
  UpdateInfo *info = g_new0 (UpdateInfo, 1);
  info->version = g_strdup (version);
  info->url = g_strdup (url);
  return info;
}

gboolean
update_check_due (gint64 now_sec)
{
  g_autofree gchar *saved = config_get ("last_update_check");
  guint64 last;
  if (saved == NULL ||
      !g_ascii_string_to_unsigned (saved, 10, 0, G_MAXINT64, &last, NULL))
    {
      return TRUE;
    }
  return now_sec < (gint64) last ||
         now_sec - (gint64) last >= UPDATE_CHECK_INTERVAL_SEC;
}

static void
record_update_check_time (void)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  g_autofree gchar *value = g_strdup_printf ("%" G_GINT64_FORMAT, now);
  (void) config_set ("last_update_check", value);
}

void
open_update_url (const gchar *url,
                 GtkWindow   *parent)
{
  if (!update_url_valid (url))
    return;
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);
  gtk_uri_launcher_launch (launcher, parent, NULL, NULL, NULL);
}

static void
refresh_update_widgets (void)
{
  if (app == NULL || app->closing || app->update.widgets == NULL)
    return;
  UpdateRowWidgets *widgets = app->update.widgets;
  gboolean checking = app->update.cancel != NULL;

  gtk_widget_set_visible (widgets->spinner, checking);
  if (checking)
    gtk_spinner_start (GTK_SPINNER (widgets->spinner));
  else
    gtk_spinner_stop (GTK_SPINNER (widgets->spinner));
  gtk_widget_set_sensitive (widgets->check, !checking);
  gtk_widget_set_visible (widgets->action,
                          !checking && app->update.available != NULL);

  g_autofree gchar *subtitle = NULL;
  if (checking)
    {
      subtitle = g_strdup_printf (_ ("%s · Checking for updates…"),
                                  GCHAT_VERSION);
    }
  else if (app->update.available != NULL)
    {
      subtitle = g_strdup_printf (_ ("%s · Update available: %s"),
                                  GCHAT_VERSION,
                                  app->update.available->version);
    }
  else
    {
      switch (app->update.status)
        {
        case UPDATE_UP_TO_DATE:
          subtitle = g_strdup_printf (_ ("%s · Up to date"), GCHAT_VERSION);
          break;
        case UPDATE_NO_RELEASES:
          subtitle = g_strdup_printf (_ ("%s · No releases yet"),
                                      GCHAT_VERSION);
          break;
        case UPDATE_FAILED:
          subtitle = g_strdup_printf (_ ("%s · Update check failed"),
                                      GCHAT_VERSION);
          break;
        case UPDATE_IDLE:
        case UPDATE_AVAILABLE:
        default:
          subtitle = g_strdup (GCHAT_VERSION " · GTK 4 + libadwaita");
          break;
        }
    }
  adw_action_row_set_subtitle (widgets->row, subtitle);
}

void
cancel_update_check (void)
{
  if (app == NULL)
    return;
  g_clear_handle_id (&app->update.timer, g_source_remove);
  if (app->update.cancel != NULL)
    {
      g_cancellable_cancel (app->update.cancel);
      g_clear_object (&app->update.cancel);
    }
  refresh_update_widgets ();
}

void
update_clear (void)
{
  if (app == NULL)
    return;
  cancel_update_check ();
  app->update.widgets = NULL;
  app->update.status = UPDATE_IDLE;
  g_clear_pointer (&app->update.available, update_info_free);
}

static void
on_update_redirect (SoupMessage  *message,
                    GCancellable *cancel)
{
  GUri *uri = soup_message_get_uri (message);
  const gchar *scheme = uri != NULL ? g_uri_get_scheme (uri) : NULL;
  if (scheme == NULL || g_ascii_strcasecmp (scheme, "https") != 0)
    g_cancellable_cancel (cancel);
}

static void
handle_update_failure (gboolean manual)
{
  if (manual && app->update.available == NULL)
    app->update.status = UPDATE_FAILED;
}

static void
update_check_done (GObject      *source,
                   GAsyncResult *result,
                   gpointer      data)
{
  g_autoptr (UpdateRequest) request = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = soup_send_bounded_finish (
      SOUP_SESSION (source), result, &error);
  if (app == NULL || app->closing || app->update.cancel != request->cancel)
    return;

  g_clear_object (&app->update.cancel);

  if (bytes == NULL)
    {
      handle_update_failure (request->manual);
      refresh_update_widgets ();
      return;
    }

  guint status = soup_message_get_status (request->message);
  if (status == SOUP_STATUS_NOT_FOUND)
    {
      record_update_check_time ();
      g_clear_pointer (&app->update.available, update_info_free);
      app->update.status = UPDATE_NO_RELEASES;
      refresh_update_widgets ();
      return;
    }
  if (status != SOUP_STATUS_OK)
    {
      handle_update_failure (request->manual);
      refresh_update_widgets ();
      return;
    }

  g_autoptr (UpdateInfo) info = parse_update_release (bytes);
  if (info == NULL)
    {
      handle_update_failure (request->manual);
      refresh_update_widgets ();
      return;
    }

  record_update_check_time ();
  if (update_is_newer (GCHAT_VERSION, info->version))
    {
      g_clear_pointer (&app->update.available, update_info_free);
      app->update.available = g_steal_pointer (&info);
      app->update.status = UPDATE_AVAILABLE;
      if (!request->manual)
        {
          app_toast_update (app->update.available->version,
                            app->update.available->url);
        }
    }
  else
    {
      g_clear_pointer (&app->update.available, update_info_free);
      app->update.status = UPDATE_UP_TO_DATE;
    }
  refresh_update_widgets ();
}

void
check_updates_url (const gchar *url,
                   gboolean     manual)
{
  if (app == NULL || app->closing || app->session == NULL || url == NULL)
    return;

  cancel_update_check ();

  g_autoptr (UpdateRequest) request = g_new0 (UpdateRequest, 1);
  request->message = soup_message_new (SOUP_METHOD_GET, url);
  if (request->message == NULL)
    {
      handle_update_failure (manual);
      refresh_update_widgets ();
      return;
    }
  SoupMessageHeaders *headers =
      soup_message_get_request_headers (request->message);
  soup_message_headers_append (headers, "Accept",
                               "application/vnd.github+json");
  soup_message_headers_append (headers, "X-GitHub-Api-Version", "2022-11-28");
  request->cancel = g_cancellable_new ();
  request->manual = manual;
  g_signal_connect_object (request->message, "restarted",
                           G_CALLBACK (on_update_redirect), request->cancel, 0);
  app->update.cancel = g_object_ref (request->cancel);

  refresh_update_widgets ();
  SoupMessage *message = request->message;
  GCancellable *cancel = request->cancel;
  soup_send_bounded_async (app->session, message, UPDATE_MAX_BYTES, cancel,
                           update_check_done, g_steal_pointer (&request));
}

static gboolean
on_update_timer (gpointer data G_GNUC_UNUSED)
{
  if (app == NULL || app->closing)
    return G_SOURCE_REMOVE;
  app->update.timer = 0;
  if (app->check_updates && app->update.cancel == NULL &&
      app->update.available == NULL)
    {
      check_updates_url (UPDATE_URL, FALSE);
    }
  return G_SOURCE_REMOVE;
}

void
schedule_update_check (void)
{
  if (app == NULL || app->closing || !app->check_updates ||
      app->session == NULL || app->update.timer != 0 ||
      app->update.cancel != NULL || app->update.available != NULL)
    {
      return;
    }
  if (!update_check_due (g_get_real_time () / G_USEC_PER_SEC))
    return;
  app->update.timer = g_timeout_add_seconds (UPDATE_CHECK_DELAY_SEC,
                                             on_update_timer, NULL);
}

static void
detach_update_widgets (UpdateRowWidgets *widgets)
{
  if (app != NULL && app->update.widgets == widgets)
    app->update.widgets = NULL;
}

static void
update_row_widgets_free (gpointer data)
{
  UpdateRowWidgets *widgets = data;
  detach_update_widgets (widgets);
  g_free (widgets);
}

static void
on_update_check_clicked (GtkButton *button G_GNUC_UNUSED,
                         gpointer   data G_GNUC_UNUSED)
{
  check_updates_url (UPDATE_URL, TRUE);
}

static void
on_update_action_clicked (GtkButton *button,
                          gpointer   data G_GNUC_UNUSED)
{
  if (app == NULL || app->update.available == NULL)
    return;
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (button));
  open_update_url (app->update.available->url,
                   GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL);
}

void
setup_update_ui (GtkBuilder           *builder,
                 AdwPreferencesDialog *dialog)
{
  UpdateRowWidgets *widgets = g_new0 (UpdateRowWidgets, 1);
  widgets->row = ADW_ACTION_ROW (gtk_builder_get_object (builder, "version"));
  widgets->spinner =
      GTK_WIDGET (gtk_builder_get_object (builder, "update_spinner"));
  widgets->action =
      GTK_WIDGET (gtk_builder_get_object (builder, "update_action"));
  widgets->check =
      GTK_WIDGET (gtk_builder_get_object (builder, "update_check"));

  app->update.widgets = widgets;
  g_object_set_data_full (G_OBJECT (dialog), "update-widgets", widgets,
                          update_row_widgets_free);
  g_signal_connect (widgets->check, "clicked",
                    G_CALLBACK (on_update_check_clicked), NULL);
  g_signal_connect (widgets->action, "clicked",
                    G_CALLBACK (on_update_action_clicked), NULL);
  g_signal_connect_swapped (dialog, "closed",
                            G_CALLBACK (detach_update_widgets), widgets);
  refresh_update_widgets ();
}
