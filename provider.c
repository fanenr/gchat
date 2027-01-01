/* SPDX-FileCopyrightText: 2027 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <string.h>

const Choice EFFORTS[EFFORT_COUNT] = {
  [EFFORT_OFF] = { "none", N_ ("Off") },
  [EFFORT_LOW] = { "low", N_ ("Low") },
  [EFFORT_MEDIUM] = { "medium", N_ ("Medium") },
  [EFFORT_HIGH] = { "high", N_ ("High") },
  [EFFORT_XHIGH] = { "xhigh", N_ ("Extra high") },
  [EFFORT_MAX] = { "max", N_ ("Max") }
};

#define DEEPSEEK_EFFORTS ((1u << EFFORT_OFF) | (1u << EFFORT_LOW) | \
                          (1u << EFFORT_HIGH) | (1u << EFFORT_MAX))

/* Bare model IDs keep existing DeepSeek settings and usage rows valid. */
static const Model builtin[] = {
  { "deepseek-flash", "deepseek-flash", NULL, "DeepSeek-Flash", "DeepSeek",
    "deepseek", NULL, NULL, TRUE, TRUE, TRUE, TRUE, 0, DEEPSEEK_EFFORTS },
  { "deepseek-v4-pro", "deepseek-v4-pro", NULL, "DeepSeek-V4-Pro", "DeepSeek",
    "deepseek", NULL, NULL, FALSE, TRUE, FALSE, FALSE, 0, DEEPSEEK_EFFORTS }
};

gboolean
model_can_cycle_effort (const Model *model)
{
  return model != NULL && (model->efforts & (model->efforts - 1)) != 0;
}

/* A fixed level never overwrites the user's preference for other models. */
const Choice *
model_effort (const Model *model,
              const gchar *preferred)
{
  if (model == NULL || model->efforts == 0)
    return NULL;
  const Choice *fallback = model->url == NULL ? &EFFORTS[EFFORT_HIGH] : NULL;
  for (guint i = 0; i < EFFORT_COUNT; i++)
    {
      if (!(model->efforts & (1u << i)))
        continue;
      if (g_strcmp0 (preferred, EFFORTS[i].value) == 0)
        return &EFFORTS[i];
      if (fallback == NULL)
        fallback = &EFFORTS[i];
    }
  return fallback;
}

static guint
parse_efforts (JsonArray *levels)
{
  guint mask = 0;
  if (levels == NULL)
    return 0;
  for (guint i = 0; i < json_array_get_length (levels); i++)
    {
      JsonNode *node = json_array_get_element (levels, i);
      if (json_node_get_value_type (node) != G_TYPE_STRING)
        continue;
      const Choice *level = find_choice (EFFORTS, EFFORT_COUNT,
                                         json_node_get_string (node));
      if (level != NULL)
        mask |= 1u << (level - EFFORTS);
    }
  return mask;
}

guint
model_count (void)
{
  return G_N_ELEMENTS (builtin) + (app->models != NULL ? app->models->len : 0);
}

const Model *
model_at (guint index)
{
  if (index < G_N_ELEMENTS (builtin))
    return &builtin[index];
  return g_ptr_array_index (app->models, index - G_N_ELEMENTS (builtin));
}

const Model *
model_lookup (const gchar *ref)
{
  for (guint i = 0; i < model_count (); i++)
    {
      const Model *model = model_at (i);
      if (g_strcmp0 (ref, model->ref) == 0)
        return model;
    }
  return NULL;
}

const gchar *
model_label (const Model *model)
{
  if (model->url == NULL)
    return model->name;
  return model->alias != NULL ? model->alias : model->id;
}

gboolean
model_matches_query (const Model *model,
                     const gchar *query)
{
  if (query == NULL || !*query)
    return TRUE;
  g_autofree gchar *name = g_utf8_casefold (model->name, -1);
  if (strstr (name, query) != NULL)
    return TRUE;
  g_autofree gchar *id = g_utf8_casefold (model->id, -1);
  if (strstr (id, query) != NULL)
    return TRUE;
  g_autofree gchar *provider = g_utf8_casefold (model->provider, -1);
  return strstr (provider, query) != NULL;
}

gboolean
provider_valid (const gchar *url,
                const gchar *key)
{
  if (url == NULL || strpbrk (url, " \r\n\t\\") != NULL ||
      (key != NULL && strpbrk (key, "\r\n") != NULL))
    {
      return FALSE;
    }
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  if (uri == NULL || g_uri_get_userinfo (uri) != NULL ||
      g_uri_get_query (uri) != NULL || g_uri_get_fragment (uri) != NULL)
    {
      return FALSE;
    }
  const gchar *host = g_uri_get_host (uri);
  if (host == NULL || !*host)
    return FALSE;
  if (g_str_equal (g_uri_get_scheme (uri), "https"))
    return TRUE;
  if (!g_str_equal (g_uri_get_scheme (uri), "http"))
    return FALSE;
  g_autoptr (GInetAddress) addr = g_inet_address_new_from_string (host);
  return g_ascii_strcasecmp (host, "localhost") == 0 ||
         (addr != NULL && g_inet_address_get_is_loopback (addr));
}

static gchar *
endpoint_url (const gchar *base,
              const gchar *suffix)
{
  return g_strconcat (base, g_str_has_suffix (base, "/") ? "" : "/",
                      suffix, NULL);
}

const gchar *
deepseek_base_url (void)
{
  return (app != NULL && app->deepseek_url != NULL && *app->deepseek_url)
             ? app->deepseek_url
             : DEEPSEEK_URL;
}

gchar *
deepseek_balance_url (void)
{
  return endpoint_url (deepseek_base_url (), "user/balance");
}

SoupMessage *
provider_request (const gchar *url,
                  const gchar *key,
                  gboolean     list)
{
  if (!provider_valid (url, key))
    return NULL;
  g_autofree gchar *endpoint =
      endpoint_url (url, list ? "models" : "chat/completions");
  const gchar *method = list ? SOUP_METHOD_GET : SOUP_METHOD_POST;
  SoupMessage *msg = soup_message_new (method, endpoint);
  if (msg == NULL)
    return NULL;
  soup_message_add_flags (msg, SOUP_MESSAGE_NO_REDIRECT);
  if (key != NULL && *key)
    {
      g_autofree gchar *auth = g_strdup_printf ("Bearer %s", key);
      soup_message_headers_append (soup_message_get_request_headers (msg),
                                   "Authorization", auth);
    }
  return msg;
}

static void
model_free (gpointer data)
{
  Model *model = data;
  g_free ((gchar *) model->ref);
  g_free ((gchar *) model->name);
  g_free (model);
}

static gboolean
flag (JsonObject  *obj,
      const gchar *name)
{
  JsonNode *node = json_object_get_member (obj, name);
  return node != NULL && json_node_get_value_type (node) == G_TYPE_BOOLEAN &&
         json_node_get_boolean (node);
}

/* Only the qualified ID and label are allocated. The catalog owns all
   other strings for the lifetime of the model list. */
static void
load_provider (JsonObject *obj)
{
  const gchar *uuid = member_string (obj, "id");
  const gchar *name = member_string (obj, "name");
  const gchar *url = member_string (obj, "base_url");
  const gchar *key = member_string (obj, "api_key");
  JsonArray *models = member_array (obj, "models");
  if (uuid == NULL || !g_uuid_string_is_valid (uuid) || name == NULL ||
      !*name || !provider_valid (url, key) || models == NULL)
    {
      return;
    }
  for (guint i = 0; i < json_array_get_length (models); i++)
    {
      JsonNode *node = json_array_get_element (models, i);
      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      JsonObject *item = json_node_get_object (node);
      const gchar *id = member_string (item, "id");
      if (id == NULL || !*id)
        continue;
      g_autofree gchar *ref = g_strconcat (uuid, "/", id, NULL);
      if (model_lookup (ref) != NULL)
        continue;
      Model *model = g_new0 (Model, 1);
      model->ref = g_steal_pointer (&ref);
      model->id = id;
      model->provider = name;
      model->provider_id = uuid;
      model->url = url;
      const gchar *alias = member_string (item, "name");
      if (alias != NULL && *alias)
        model->alias = alias;
      model->name = g_strdup_printf ("%s / %s", name, model_label (model));
      model->key = key;
      model->include_usage = flag (obj, "include_usage");
      model->vision = flag (item, "vision");
      model->efforts = parse_efforts (member_array (item, "reasoning_efforts"));
      JsonNode *limit = json_object_get_member (item, "context");
      if (limit != NULL && json_node_get_value_type (limit) == G_TYPE_INT64)
        model->context = CLAMP (json_node_get_int (limit), 0, G_MAXINT);
      g_ptr_array_add (app->models, model);
    }
}

void
load_providers (void)
{
  g_clear_pointer (&app->models, g_ptr_array_unref);
  g_clear_pointer (&app->providers, json_array_unref);
  app->models = g_ptr_array_new_with_free_func (model_free);
  app->providers = config_providers ();
  for (guint i = 0; i < json_array_get_length (app->providers); i++)
    {
      JsonNode *node = json_array_get_element (app->providers, i);
      if (JSON_NODE_HOLDS_OBJECT (node))
        load_provider (json_node_get_object (node));
    }
}
