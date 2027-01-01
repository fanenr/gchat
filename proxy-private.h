/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#ifdef __APPLE__
#include <CFNetwork/CFNetwork.h>
#endif
#include <libsoup/soup.h>

/* Return a normalized owned URI, or NULL for invalid manual settings. */
gchar       *proxy_uri              (const gchar *scheme,
                                     const gchar *host,
                                     gint         port);
gchar       *proxy_parse            (const gchar *url);
gboolean     proxy_uses_system_mode (const gchar *mode);

/* Return an owned session. Invalid manual settings block network access. */
SoupSession *proxy_session_new      (const gchar *mode,
                                     const gchar *url);

#ifdef __APPLE__
/* Borrow config and return an owned, NULL-terminated list of routes. */
gchar **proxy_mac_routes (CFDictionaryRef   config,
                          const gchar      *uri,
                          GCancellable     *cancel,
                          GError          **error);
#endif
