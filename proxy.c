/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "proxy-private.h"

#include "i18n.h"

#include <string.h>

gchar *
proxy_uri (const gchar *scheme,
           const gchar *host,
           gint         port)
{
  if ((g_strcmp0 (scheme, "http") != 0 && g_strcmp0 (scheme, "socks5") != 0) ||
      host == NULL || *host == '\0' || port < 1 || port > 65535)
    {
      return NULL;
    }
  g_autofree gchar *ascii = g_hostname_to_ascii (host);
  if (ascii == NULL || *ascii == '\0')
    return NULL;
  if (!g_hostname_is_ip_address (ascii))
    {
      g_auto (GStrv) labels = g_strsplit (ascii, ".", -1);
      if (strlen (ascii) > 253)
        return NULL;
      for (guint i = 0; labels[i] != NULL; i++)
        {
          const gchar *label = labels[i];
          gsize len = strlen (label);
          if (len == 0 || len > 63 || *label == '-' || label[len - 1] == '-')
            return NULL;
          for (; *label != '\0'; label++)
            {
              if (!g_ascii_isalnum (*label) && *label != '-')
                return NULL;
            }
        }
    }
  return g_uri_join (0, scheme, NULL, ascii, port, "", NULL, NULL);
}

gchar *
proxy_parse (const gchar *url)
{
  if (url == NULL)
    return NULL;
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  if (uri == NULL || g_uri_get_userinfo (uri) != NULL ||
      g_uri_get_query (uri) != NULL || g_uri_get_fragment (uri) != NULL ||
      *g_uri_get_path (uri) != '\0')
    {
      return NULL;
    }
  return proxy_uri (g_uri_get_scheme (uri), g_uri_get_host (uri),
                    g_uri_get_port (uri));
}

#ifdef __APPLE__
typedef struct
{
  CFArrayRef list;
  gboolean   done;
} PacResult;

static void
pac_ready (void       *data,
           CFArrayRef  list,
           CFErrorRef  error)
{
  PacResult *result = data;
  if (list != NULL && error == NULL)
    result->list = CFRetain (list);
  result->done = TRUE;
}

/* Run CFNetwork on the lookup worker, not GTK's main context. */
static CFArrayRef
copy_pac_routes (CFDictionaryRef   route,
                 CFURLRef          target,
                 GCancellable     *cancel,
                 GError          **error)
{
  PacResult result = { 0 };
  CFStreamClientContext context = { 0, &result, NULL, NULL, NULL };
  CFURLRef url = CFDictionaryGetValue (route, kCFProxyAutoConfigurationURLKey);
  CFStringRef script =
      CFDictionaryGetValue (route, kCFProxyAutoConfigurationJavaScriptKey);
  CFRunLoopSourceRef source = NULL;
  if (url != NULL)
    {
      source = CFNetworkExecuteProxyAutoConfigurationURL (
          url, target, pac_ready, &context);
    }
  else if (script != NULL)
    {
      source = CFNetworkExecuteProxyAutoConfigurationScript (
          script, target, pac_ready, &context);
    }
  if (source == NULL)
    return NULL;
  CFRunLoopRef loop = CFRunLoopGetCurrent ();
  CFStringRef mode = CFSTR ("gchat-pac");
  CFRunLoopAddSource (loop, source, mode);
  gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
  while (!result.done && !g_cancellable_is_cancelled (cancel) &&
         g_get_monotonic_time () < deadline)
    {
      CFRunLoopRunInMode (mode, 0.05, TRUE);
    }
  CFRunLoopSourceInvalidate (source);
  CFRelease (source);
  if (!result.done && !g_cancellable_set_error_if_cancelled (cancel, error))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                           _ ("PAC lookup timed out"));
    }
  return result.list;
}

static gchar *
route_uri (CFDictionaryRef route)
{
  CFStringRef type = CFDictionaryGetValue (route, kCFProxyTypeKey);
  if (type == NULL)
    return NULL;
  if (CFEqual (type, kCFProxyTypeNone))
    return g_strdup ("direct://");
  gboolean socks = CFEqual (type, kCFProxyTypeSOCKS);
  if (!socks && !CFEqual (type, kCFProxyTypeHTTP) &&
      !CFEqual (type, kCFProxyTypeHTTPS))
    {
      return NULL;
    }
  CFStringRef name = CFDictionaryGetValue (route, kCFProxyHostNameKey);
  CFNumberRef num = CFDictionaryGetValue (route, kCFProxyPortNumberKey);
  gchar host[1024];
  gint port;
  if (name == NULL || num == NULL ||
      !CFStringGetCString (name, host, sizeof host, kCFStringEncodingUTF8) ||
      !CFNumberGetValue (num, kCFNumberIntType, &port))
    {
      return NULL;
    }
  return proxy_uri (socks ? "socks5" : "http", host, port);
}

gchar **
proxy_mac_routes (CFDictionaryRef   config,
                  const gchar      *uri,
                  GCancellable     *cancel,
                  GError          **error)
{
  CFURLRef target = CFURLCreateWithBytes (NULL, (const UInt8 *) uri,
                                          strlen (uri), kCFStringEncodingUTF8,
                                          NULL);
  if (target == NULL)
    return NULL;
  CFArrayRef list = CFNetworkCopyProxiesForURL (target, config);
  if (list != NULL && CFArrayGetCount (list) > 0)
    {
      CFDictionaryRef first = CFArrayGetValueAtIndex (list, 0);
      CFStringRef type = CFDictionaryGetValue (first, kCFProxyTypeKey);
      if (type != NULL &&
          (CFEqual (type, kCFProxyTypeAutoConfigurationURL) ||
           CFEqual (type, kCFProxyTypeAutoConfigurationJavaScript)))
        {
          /* CFNetwork appends a direct route outside the PAC policy.
             Discard it even when the script fails. */
          CFArrayRef routes = copy_pac_routes (first, target, cancel, error);
          CFRelease (list);
          list = routes;
        }
    }
  CFRelease (target);
  if (list == NULL)
    return NULL;
  g_autoptr (GPtrArray) routes = g_ptr_array_new_with_free_func (g_free);
  for (CFIndex i = 0; i < CFArrayGetCount (list); i++)
    {
      gchar *route = route_uri (CFArrayGetValueAtIndex (list, i));
      if (route != NULL)
        g_ptr_array_add (routes, route);
    }
  CFRelease (list);
  if (routes->len == 0)
    return NULL;
  g_ptr_array_add (routes, NULL);
  return (gchar **) g_ptr_array_free (g_steal_pointer (&routes), FALSE);
}
#endif

typedef GObject RouteResolver;
typedef GObjectClass RouteResolverClass;
typedef struct
{
  gboolean system;
} RouteResolverPrivate;

static void init_iface (GProxyResolverInterface *iface);

G_DEFINE_TYPE_WITH_CODE (RouteResolver, route_resolver, G_TYPE_OBJECT,
                         G_ADD_PRIVATE (RouteResolver)
                         G_IMPLEMENT_INTERFACE (G_TYPE_PROXY_RESOLVER,
                                                init_iface))

static gchar **
resolve (GProxyResolver  *resolver G_GNUC_UNUSED,
         const gchar     *uri G_GNUC_UNUSED,
         GCancellable    *cancel,
         GError         **error)
{
  if (g_cancellable_set_error_if_cancelled (cancel, error))
    return NULL;
#ifdef __APPLE__
  RouteResolverPrivate *priv =
      route_resolver_get_instance_private (G_OBJECT (resolver));
  if (priv->system)
    {
      CFDictionaryRef config = CFNetworkCopySystemProxySettings ();
      if (config != NULL)
        {
          gchar **routes = proxy_mac_routes (config, uri, cancel, error);
          CFRelease (config);
          if (routes != NULL || (error != NULL && *error != NULL))
            return routes;
        }
    }
#endif
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       _ ("Cannot resolve proxy configuration"));
  return NULL;
}

static void
worker (GTask        *task,
        gpointer      source,
        gpointer      data,
        GCancellable *cancel)
{
  GError *error = NULL;
  gchar **routes = resolve (source, data, cancel, &error);
  if (routes != NULL)
    g_task_return_pointer (task, routes, (GDestroyNotify) g_strfreev);
  else
    g_task_return_error (task, error);
}

static void
lookup (GProxyResolver      *resolver,
        const gchar         *uri,
        GCancellable        *cancel,
        GAsyncReadyCallback  callback,
        gpointer             data)
{
  g_autoptr (GTask) task = g_task_new (resolver, cancel, callback, data);
  g_task_set_task_data (task, g_strdup (uri), g_free);
  g_task_run_in_thread (task, worker);
}

static gchar **
finish (GProxyResolver  *resolver G_GNUC_UNUSED,
        GAsyncResult    *result,
        GError         **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

static gboolean
supported (GProxyResolver *resolver G_GNUC_UNUSED)
{
  return TRUE;
}

static void
init_iface (GProxyResolverInterface *iface)
{
  iface->is_supported = supported;
  iface->lookup = resolve;
  iface->lookup_async = lookup;
  iface->lookup_finish = finish;
}

static void
route_resolver_init (RouteResolver *self G_GNUC_UNUSED)
{
}

static void
route_resolver_class_init (RouteResolverClass *klass G_GNUC_UNUSED)
{
}

gboolean
proxy_uses_system_mode (const gchar *mode)
{
  return mode == NULL || g_str_equal (mode, "system");
}

/* A pooled connection would bypass changes to the system proxy or PAC. */
static void
fresh_connection (SoupSession *session G_GNUC_UNUSED,
                  SoupMessage *message,
                  gpointer     data G_GNUC_UNUSED)
{
  soup_message_add_flags (message, SOUP_MESSAGE_NEW_CONNECTION);
}

SoupSession *
proxy_session_new (const gchar *mode,
                   const gchar *url)
{
  SoupSession *session = soup_session_new_with_options (
      "user-agent", "gchat/" GCHAT_VERSION, NULL);
  gboolean system = proxy_uses_system_mode (mode);
  if (system)
    {
      g_signal_connect (session, "request-queued",
                        G_CALLBACK (fresh_connection), NULL);
#ifndef __APPLE__
      return session;
#endif
    }
  g_autoptr (GProxyResolver) resolver = NULL;
  if (g_strcmp0 (mode, "manual") == 0)
    {
      g_autofree gchar *uri = proxy_parse (url);
      if (uri != NULL)
        resolver = g_simple_proxy_resolver_new (uri, NULL);
    }
  if (resolver == NULL && g_strcmp0 (mode, "disabled") != 0)
    {
      /* Invalid configuration must never silently select direct access. */
      resolver = g_object_new (route_resolver_get_type (), NULL);
      RouteResolverPrivate *priv =
          route_resolver_get_instance_private (G_OBJECT (resolver));
      priv->system = system;
    }
  soup_session_set_proxy_resolver (session, resolver);
  return session;
}
