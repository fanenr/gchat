/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"
#include "i18n.h"
#include "md-private.h"
#include "proxy-private.h"

#include <glib/gstdio.h>
#include <string.h>

static gboolean have_display;
static gchar *test_dir;

static gchar *
request_body (guint          turns,
              const Message *extra,
              gboolean       request_title,
              gsize         *len,
              GError       **error)
{
  return chat_request_body (context_prefix (app->chat, turns), turns, extra,
                            request_title, len, error);
}

static void
add_message (const gchar *role,
             const gchar *content)
{
  guint idx = app->chat->messages->len;
  MessageRole r = g_str_equal (role, "user") ? MESSAGE_ROLE_USER
                                             : MESSAGE_ROLE_ASSISTANT;
  g_ptr_array_add (app->chat->messages, message_new (r, content));
  chat_dirty_messages (app->chat, idx);
}

static void
setup (void)
{
  app = g_new0 (App, 1);
  g_autofree gchar *path = store_session_path ();
  g_autoptr (GError) error = NULL;
  app->db = store_open (path, &error);
  g_assert_no_error (error);
  g_assert_nonnull (app->db);
  app->deleted_chat_ids = g_ptr_array_new_with_free_func (g_free);
  app->model = g_strdup ("deepseek-flash");
  app->effort = g_strdup ("high");
  app->auto_title = load_bool_preference ("auto_title", TRUE);
  app->confirm_delete_chat = load_bool_preference ("confirm_delete_chat", TRUE);
  app->web_enabled = load_bool_preference ("web_enabled", FALSE);
  app->latest_reminder = load_bool_preference ("latest_reminder", FALSE);
  app->context_keep_turns = CONTEXT_DEFAULT_KEEP_TURNS;
  app->chats = g_ptr_array_new_with_free_func ((GDestroyNotify) chat_free);
  app->chat = chat_new ("42", "测试");
  g_ptr_array_add (app->chats, app->chat);
  add_message ("user", "question one");
  add_message ("assistant", "answer one");
}

static void
teardown (void)
{
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  app_clear ();
  g_autofree gchar *path = store_session_path ();
  g_unlink (path);
}

static gboolean
setup_ui (void)
{
  if (!have_display)
    {
      g_test_skip ("需要 GTK 显示后端");
      return FALSE;
    }
  setup ();
  app->window = adw_application_window_new (NULL);
  g_object_ref (app->window);
  build_shell ();
  return TRUE;
}

static void
begin_reply (gboolean reasoning)
{
  prepare_reply_ui (app->chat->messages->len, TRUE);
  app->reply.started = g_get_monotonic_time () - G_USEC_PER_SEC;
  request_begin (REQUEST_STREAMING);
  if (reasoning)
    {
      g_string_append (app->reply.reasoning, "已收到的推理");
      app->reply.reason_box = thought_widget (
          app->reply.reasoning->str, 0, &app->reply.reason_view,
          &app->reply.reason_title);
      app->reply.reasoning_shown = app->reply.reasoning->len;
      gtk_box_prepend (GTK_BOX (app->reply.body), app->reply.reason_box);
    }
}

static GDataInputStream *
start_sse_stream (const gchar *events)
{
  g_autoptr (GInputStream) input =
      g_memory_input_stream_new_from_data (events, -1, NULL);
  GDataInputStream *lines = g_data_input_stream_new (input);
  g_data_input_stream_set_newline_type (lines, G_DATA_STREAM_NEWLINE_TYPE_ANY);
  g_data_input_stream_read_line_async (g_object_ref (lines), G_PRIORITY_DEFAULT,
                                       app->request.cancel, stream_line_cb,
                                       g_object_ref (app->request.cancel));
  return lines;
}

static void
run_sse_stream (const gchar *events)
{
  g_autoptr (GDataInputStream) lines = start_sse_stream (events);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
}

static Chat *
reload_first_chat (void)
{
  Chat *current = NULL;
  g_autofree gchar *model = NULL;
  g_autofree gchar *effort = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chats =
      store_load (app->db, &current, &model, &effort, &error);
  g_assert_no_error (error);
  g_assert_nonnull (chats);
  g_assert_cmpuint (chats->len, >=, 1);
  return g_ptr_array_steal_index (chats, 0);
}

static gchar *
text_buffer_string (GtkTextBuffer *buffer)
{
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static void
sse_parser (void)
{
  g_assert_null (sse_data (": keep-alive"));
  g_assert_null (sse_data ("datax: ignored"));
  g_assert_cmpstr (sse_data ("data"), ==, "");
  g_assert_cmpstr (sse_data ("data:"), ==, "");
  g_assert_cmpstr (sse_data ("data:  value"), ==, " value");

  static const gchar *invalid[] = {
    "[DONE]",
    "not json",
    "null",
    "[]",
    "{}",
    "{\"choices\":null}",
    "{\"choices\":{}}",
    "{\"choices\":[]}",
    "{\"choices\":[null]}",
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autoptr (JsonObject) response = parse_response (invalid[i], -1);
      g_assert_null (first_choice (response));
    }

  g_autoptr (JsonObject) response = parse_response (
      "{\"choices\":\n[{\"delta\":{\"reasoning_content\":\"think\","
      "\"content\":\"hi\"}}]}",
      -1);
  JsonObject *choice = first_choice (response);
  g_assert_nonnull (choice);
  JsonObject *delta = member_object (choice, "delta");
  g_assert_cmpstr (member_string (delta, "content"), ==, "hi");
  g_assert_cmpstr (member_string (delta, "reasoning_content"), ==, "think");
  g_assert_null (member_string (delta, "role"));

  g_clear_pointer (&response, json_object_unref);
  response = parse_response ("{\"choices\":[{\"delta\":42}]}", -1);
  choice = first_choice (response);
  g_assert_nonnull (choice);
  g_assert_null (member_object (choice, "delta"));
}

static void
sse_stream (gconstpointer data)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);

  const gchar *events = GPOINTER_TO_INT (data) == 0
      ? ": keep-alive\r\nevent: message\r\n"
        "data: {\"choices\":\r\ndata\r\n"
        "data:[{\"delta\":{\"content\":\"你好\"}}]}\r\n\r\n"
        "data:   \r\n\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"!\"}}]}\r\n\r\n"
        "data: [DONE]\r\n\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"late\"}}]}\r\n\r\n"
      : "data: {\"choices\":[{\"delta\":{\"content\":\"kept\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"unfinished\"}}]}\n";
  g_autoptr (GDataInputStream) lines = start_sse_stream (events);
  if (GPOINTER_TO_INT (data) == 0)
    {
      GString *event = NULL;
      while (event == NULL)
        {
          g_main_context_iteration (NULL, TRUE);
          event = g_object_get_data (G_OBJECT (lines), "sse-data");
        }
      g_assert_cmpstr (event->str, ==, "{\"choices\":\n");
      g_assert_cmpuint (app->reply.answer->len, ==, 0);
    }
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);

  const Message *reply = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (reply->content, ==,
                   GPOINTER_TO_INT (data) == 0 ? "你好!" : "kept");
  g_assert_cmpint (reply->interrupted, ==, GPOINTER_TO_INT (data) != 0);
  teardown ();
}

static void
sse_cancel_pending (void)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);

  const gchar *events =
      "data: {\"choices\":[{\"delta\":{\"content\":\"pending\"}}]}\n";
  g_autoptr (GDataInputStream) lines = start_sse_stream (events);
  while (g_object_get_data (G_OBJECT (lines), "sse-data") == NULL)
    g_main_context_iteration (NULL, TRUE);
  g_cancellable_cancel (app->request.cancel);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->chat->messages->len, ==, 2);

  GDataInputStream *weak_lines = lines;
  g_object_add_weak_pointer (G_OBJECT (lines), (gpointer *) &weak_lines);
  g_clear_object (&lines);
  g_assert_null (weak_lines);
  teardown ();
}

static void
stale_stream_after_close (void)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);
  g_autoptr (GDataInputStream) lines = start_sse_stream ("data: [DONE]\n\n");
  GDataInputStream *pending = lines;
  g_object_add_weak_pointer (G_OBJECT (lines), (gpointer *) &pending);
  g_clear_object (&lines);

  /* A failed close can leave the window open for another request before the
     cancelled read completes. Wait for the old callback to drop its ref. */
  request_stop_for_close ();
  begin_reply (FALSE);
  g_string_assign (app->reply.answer, "new reply");
  while (pending != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->request.phase, ==, REQUEST_STREAMING);
  g_assert_cmpstr (app->reply.answer->str, ==, "new reply");
  request_stop_for_close ();
  request_stop_for_close ();
  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  teardown ();
}

static void
stream_frame_batch (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  begin_reply (FALSE);

  process_sse_event ("{\"choices\":[{\"delta\":{"
                     "\"reasoning_content\":\"甲\"}}]}");
  guint tick = app->reply.tick;
  g_assert_cmpuint (tick, !=, 0);
  process_sse_event ("{\"choices\":[{\"delta\":{"
                     "\"reasoning_content\":\"乙\"}}]}");
  g_assert_cmpuint (app->reply.tick, ==, tick);
  GtkTextBuffer *reason = gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (app->reply.reason_view));
  g_assert_false (gtk_text_buffer_get_enable_undo (reason));
  GtkTextBuffer *input = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  g_assert_true (gtk_text_buffer_get_enable_undo (input));
  g_assert_cmpint (gtk_text_buffer_get_char_count (reason), ==, 0);
  gtk_widget_remove_tick_callback (app->window, app->reply.tick);
  update_stream_frame (app->window, NULL, NULL);
  g_assert_cmpuint (app->reply.tick, ==, 0);
  g_assert_cmpint (gtk_text_buffer_get_char_count (reason), ==, 2);

  process_sse_event ("{\"choices\":[{\"delta\":{\"content\":\"one\"}}]}");
  tick = app->reply.tick;
  g_assert_cmpuint (tick, !=, 0);
  process_sse_event ("{\"choices\":[{\"delta\":{\"content\":\" **two\"}}]}");
  g_assert_cmpuint (app->reply.tick, ==, tick);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Thinking…"));
  gtk_widget_remove_tick_callback (app->window, app->reply.tick);
  update_stream_frame (app->window, NULL, NULL);
  g_assert_null (app->reply.label);
  g_assert_nonnull (app->reply.stream);
  GtkWidget *reply_view = gtk_widget_get_last_child (app->reply.body);
  g_assert_true (GTK_IS_TEXT_VIEW (reply_view));
  GtkTextBuffer *reply_buf =
      gtk_text_view_get_buffer (GTK_TEXT_VIEW (reply_view));
  g_autofree gchar *live = text_buffer_string (reply_buf);
  g_assert_cmpstr (live, ==, "one two");

  /* An end event can arrive before the frame that would display the tail. */
  process_sse_event ("{\"choices\":[{\"delta\":{\"reasoning_content\":\"丙\","
                     "\"content\":\"** three\"}}]}");
  g_assert_cmpuint (app->reply.tick, !=, 0);
  end_stream ();
  g_assert_cmpuint (app->reply.tick, ==, 0);
  g_assert_null (app->reply.stream);
  const Message *reply = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (reply->content, ==, "one **two** three");
  g_assert_cmpstr (reply->reasoning, ==, "甲乙丙");
  g_autofree gchar *shown = text_buffer_string (reason);
  g_assert_cmpstr (shown, ==, "甲乙丙");
  teardown ();
}

static void
stream_pacing (void)
{
  g_autoptr (GString) text =
      g_string_new ("你好世界，这是一段测试流式平滑吐字的文本");
  gdouble carry = 0.0;
  gsize shown = 0;

  /* A large burst advances smoothly along UTF-8 boundaries across frames. */
  gsize step1 = advance_utf8_paced (text, shown, &carry, 1.0 / 60.0);
  g_assert_cmpuint (step1, >, 0);
  g_assert_cmpuint (step1, <, text->len);
  g_assert_true (g_utf8_validate (text->str, (gssize) step1, NULL));

  guint frames = 1;
  shown = step1;
  while (shown < text->len && frames < 120)
    {
      gsize next = advance_utf8_paced (text, shown, &carry, 1.0 / 60.0);
      g_assert_cmpuint (next, >=, shown);
      g_assert_true (g_utf8_validate (text->str, (gssize) next, NULL));
      shown = next;
      frames++;
    }
  g_assert_cmpuint (shown, ==, text->len);
  g_assert_cmpuint (frames, >, 2);

  /* Very small dt still reveals the first character immediately. */
  carry = 0.0;
  gsize first = advance_utf8_paced (text, 0, &carry, 1.0 / 240.0);
  g_assert_cmpuint (first, >, 0);
  g_assert_true (g_utf8_validate (text->str, (gssize) first, NULL));

  /* Zero dt flushes immediately for deterministic test ticks. */
  g_assert_cmpuint (advance_utf8_paced (text, first, &carry, 0.0), ==,
                    text->len);
}

static void
assert_reasoning_saved (void)
{
  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  const Message *msg = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (msg->content, ==, "");
  g_assert_cmpstr (msg->reasoning, ==, "已收到的推理");
  g_assert_cmpfloat (msg->duration, >=, 1);
  g_assert_false (request_busy ());

  g_autoptr (Chat) chat = reload_first_chat ();
  msg = g_ptr_array_index (chat->messages, 2);
  g_assert_cmpstr (msg->reasoning, ==, "已收到的推理");
}

static void
reasoning_lifecycle (void)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);

  const gchar *events =
      "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"first\"}}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"content\":\"answer\"}}]}\n\n"
      "data: [DONE]\n\n";
  g_autoptr (GDataInputStream) lines = start_sse_stream (events);
  while (app->reply.reason_box == NULL)
    g_main_context_iteration (NULL, TRUE);
  GtkWidget *revealer = gtk_widget_get_last_child (app->reply.reason_box);
  g_assert_true (GTK_IS_REVEALER (revealer));
  g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));
  teardown ();

  if (!setup_ui ())
    return;
  begin_reply (TRUE);
  fail_stream ("模拟断网");
  assert_reasoning_saved ();
  teardown ();

  if (!setup_ui ())
    return;
  begin_reply (TRUE);
  on_close (NULL, NULL);
  assert_reasoning_saved ();
  teardown ();
}

static void
web_stream (void)
{
  if (!setup_ui ())
    return;
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle), TRUE);
  g_assert_true (app->web_enabled);
  gsize len;
  g_autoptr (GError) error = NULL;
  g_autofree gchar *enabled_body = request_body (2, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_autoptr (JsonObject) enabled_root = parse_response (enabled_body, len);
  JsonArray *tools = member_array (enabled_root, "tools");
  g_assert_nonnull (tools);
  g_assert_cmpuint (json_array_get_length (tools), ==, 2);

  begin_reply (FALSE);
  g_assert_false (gtk_widget_get_sensitive (app->web_toggle));
  const gchar *events =
      "data: {\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\"}}}]}\n\n"
      "data: {\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_read_url\"}}}]}\n\n"
      "data: {\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_read_url\","
      "\"status\":\"completed\"}}}]}\n\n"
      "data: {\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"status\":\"completed\"}}}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"content\":\"Answer\","
      "\"server_tool_calls\":[{\"ignored\":true}]}}]}\n\n"
      "data: {\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{"
      "\"server_tool_calls\":[{\"index\":0,\"reasoning_content\":\"\","
      "\"calls\":[{\"index\":0,\"id\":\"srvtoolu_rl_0\",\"kind\":\"read_link\","
      "\"type\":\"deepseek_read_url\",\"status\":\"completed\","
      "\"action\":{\"type\":\"read_link\",\"url\":\"https://example.com/\"},"
      "\"signature\":\"test-signature\"}]}],\n"
      "data: \"annotations\":[null,{\"type\":\"url_citation\","
      "\"url_citation\":{\"title\":\"A < B & C\","
      "\"url\":\"https://example.com/?a=1&b=2\"}},"
      "{\"type\":\"url_citation\",\"url_citation\":{\"title\":\"Duplicate\","
      "\"url\":\"https://example.com/?a=1&b=2\"}},"
      "{\"type\":\"url_citation\",\"url_citation\":{"
      "\"url\":\"file:///tmp/a\"}},"
      "{\"type\":\"url_citation\",\"url_citation\":{"
      "\"url\":\"http://example.org/\"}}"
      "]}}]}\n\n"
      "data: [DONE]\n\n";
  g_autoptr (GDataInputStream) lines = start_sse_stream (events);

  while (request_busy () && app->reply.web_searches == 0)
    g_main_context_iteration (NULL, TRUE);
  while (request_busy () && app->reply.web_reads == 0)
    g_main_context_iteration (NULL, TRUE);
  while (request_busy () && app->reply.web_reads > 0)
    g_main_context_iteration (NULL, TRUE);
  while (request_busy () && app->reply.answer->len == 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_null (app->reply.msg->server_tool_calls);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->reply.web_searches, ==, 0);
  g_assert_cmpuint (app->reply.web_reads, ==, 0);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle), FALSE);
  add_message ("user", "What did the link say?");
  g_autofree gchar *body = request_body (4, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_autoptr (JsonObject) root = parse_response (body, len);
  g_assert_nonnull (root);
  g_assert_false (json_object_has_member (root, "tools"));
  JsonObject *sent = json_array_get_object_element (
      json_object_get_array_member (root, "messages"), 2);
  g_assert_false (json_object_has_member (sent, "annotations"));
  g_assert_cmpstr (json_object_get_string_member (sent, "content"), ==,
                   "Answer");
  const Message *saved = g_ptr_array_index (app->chat->messages, 2);
  g_assert_nonnull (saved->annotations);
  g_assert_nonnull (saved->server_tool_calls);
  JsonNode *replayed = json_object_get_member (sent, "server_tool_calls");
  g_assert_nonnull (replayed);
  g_autoptr (JsonParser) saved_parser = json_parser_new ();
  g_assert_true (json_parser_load_from_data (saved_parser,
                                             saved->server_tool_calls, -1,
                                             NULL));
  g_assert_true (json_node_equal (replayed,
                                  json_parser_get_root (saved_parser)));
  g_assert_nonnull (strstr (body, "test-signature"));
  g_assert_true (config_set ("web_enabled", "false"));
  teardown ();
}

static void
web_stop (void)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);
  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"action\":{\"type\":\"search\",\"queries\":[\"gchat\"]}}}}]}");
  g_assert_cmpuint (app->reply.web_searches, ==, 1);
  g_assert_cmpuint (app->reply.web_reads, ==, 0);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching the web…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"status\":\"completed\","
      "\"action\":{\"type\":\"search\",\"queries\":[\"gchat\"]}}}}]}");
  g_assert_cmpuint (app->reply.web_searches, ==, 0);

  /* Deep thinking search opens and scans pages under deepseek_web_search. */
  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"action\":{\"type\":\"open_page\","
      "\"url\":\"https://example.com\"}}}}]}");
  g_assert_cmpuint (app->reply.web_searches, ==, 0);
  g_assert_cmpuint (app->reply.web_reads, ==, 1);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Reading links…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"action\":{\"type\":\"find_in_page\",\"url\":\"https://example.com\","
      "\"pattern\":\"gtk\"}}}}]}");
  g_assert_cmpuint (app->reply.web_reads, ==, 2);

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"status\":\"completed\","
      "\"action\":{\"type\":\"open_page\","
      "\"url\":\"https://example.com\"}}}}]}");
  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"status\":\"completed\","
      "\"action\":{\"type\":\"find_in_page\",\"url\":\"https://example.com\","
      "\"pattern\":\"gtk\"}}}}]}");
  g_assert_cmpuint (app->reply.web_reads, ==, 0);

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_read_url\"}},"
      "\"delta\":{\"content\":\"partial answer\"}}]}");
  end_stream ();
  const Message *msg = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (msg->content, ==, "partial answer");
  g_assert_null (msg->annotations);
  g_assert_null (msg->server_tool_calls);
  g_assert_cmpuint (app->reply.web_reads, ==, 0);
  teardown ();
}

static void
provider_handler (SoupServer        *server G_GNUC_UNUSED,
                  SoupServerMessage *msg,
                  const gchar       *path,
                  GHashTable        *query G_GNUC_UNUSED,
                  gpointer           data G_GNUC_UNUSED)
{
  SoupMessageHeaders *headers = soup_server_message_get_request_headers (msg);
  const gchar *auth = soup_message_headers_get_one (headers, "Authorization");
  SoupMessageBody *body = soup_server_message_get_request_body (msg);
  g_autoptr (JsonObject) root = parse_response (body->data, body->length);
  g_assert_nonnull (root);
  g_assert_false (json_object_has_member (root, "thinking"));
  g_assert_false (json_object_has_member (root, "title"));
  g_assert_false (json_object_has_member (root, "tools"));
  g_assert_false (json_object_has_member (root, "stream_options"));
  if (g_str_equal (member_string (root, "model"), "summary"))
    g_assert_cmpstr (member_string (root, "reasoning_effort"), ==, "medium");
  else if (g_str_equal (member_string (root, "model"), "title"))
    g_assert_cmpstr (member_string (root, "reasoning_effort"), ==, "low");
  else
    g_assert_false (json_object_has_member (root, "reasoning_effort"));
  if (g_strstr_len (body->data, body->length, "Question") == NULL)
    {
      g_assert_nonnull (g_strstr_len (body->data, body->length, "Answer"));
      g_assert_nonnull (g_strstr_len (body->data, body->length,
                                      "Prior summary"));
    }
  g_assert_null (g_strstr_len (body->data, body->length, "private"));
  g_assert_null (g_strstr_len (body->data, body->length, "latest_reminder"));
  soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
  if (g_str_equal (path, "/v1/chat/completions"))
    {
      g_assert_null (auth);
      g_assert_cmpstr (member_string (root, "model"), ==, "org/model");
      g_assert_true (json_object_get_boolean_member (root, "stream"));
      const gchar *sse =
          "data: {\"choices\":[{\"delta\":{\"reasoning\":\"private\"}}]}\n\n"
          "data: {\"choices\":[{\"delta\":{\"content\":\"Answer\"}}]}\n\n"
          "data: [DONE]\n\n";
      soup_server_message_set_response (msg, "text/event-stream",
                                        SOUP_MEMORY_COPY, sse, strlen (sse));
      return;
    }
  g_assert_cmpstr (path, ==, "/aux/chat/completions");
  g_assert_cmpstr (auth, ==, "Bearer auxiliary");
  g_assert_false (json_object_get_boolean_member (root, "stream"));
  const gchar *model = member_string (root, "model");
  g_assert_true (g_str_equal (model, "title") ||
                 g_str_equal (model, "summary"));
  g_autofree gchar *json = g_strdup_printf (
      "{\"usage\":{\"prompt_tokens\":10},\"choices\":[{"
      "\"finish_reason\":\"stop\","
      "\"message\":{\"content\":\"%s\"}}]}", model);
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                    json, strlen (json));
}

static void
provider_routing (void)
{
  g_assert_false (provider_valid ("http://example.com/v1", NULL));
  g_assert_false (provider_valid ("https://user@host/v1", NULL));
  g_assert_false (provider_valid ("https://host/v1?key=test", NULL));
  g_assert_false (provider_valid ("https://host/v1", "a\rb"));
  g_autoptr (SoupMessage) list = provider_request ("http://localhost/v1/",
                                                   NULL, TRUE);
  g_assert_cmpstr (g_uri_get_path (soup_message_get_uri (list)), ==,
                   "/v1/models");
  g_assert_true (soup_message_get_flags (list) & SOUP_MESSAGE_NO_REDIRECT);
  if (!setup_ui ())
    return;
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, provider_handler, NULL, NULL);
  if (!soup_server_listen_local (server, 0, 0, NULL))
    {
      g_test_skip ("localhost listen failed");
      teardown ();
      return;
    }
  GSList *uris = soup_server_get_uris (server);
  g_autofree gchar *base = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_autofree gchar *json = g_strdup_printf (
      "{\"providers\":[{\"id\":\"36c2f455-f999-4251-99fc-373b337ac241\","
      "\"name\":\"Chat\",\"base_url\":\"%sv1/\","
      "\"models\":[{\"id\":\"org/model\",\"name\":\"Short\"}]},"
      "{\"id\":\"8746aeb0-4fe8-46a9-b1ef-a346cc294748\",\"name\":\"Aux\","
      "\"api_key\":\"auxiliary\",\"base_url\":\"%saux\","
      "\"models\":[{\"id\":\"title\",\"reasoning_efforts\":[\"none\",\"low\"]},"
      "{\"id\":\"summary\",\"context\":185,"
      "\"reasoning_efforts\":[\"medium\",\"medium\",\"unknown\"]},"
      "{\"id\":\"adjustable\",\"context\":1,"
      "\"reasoning_efforts\":[\"low\",\"xhigh\"]}]},"
      "{\"id\":\"75c47aec-6940-4450-a2be-a0067180852b\",\"name\":\"Router\","
      "\"base_url\":\"https://openrouter.ai/api/v1\","
      "\"models\":[{\"id\":\"fixed\",\"reasoning_efforts\":[\"max\"]},"
      "{\"id\":\"off\",\"reasoning_efforts\":[\"none\"]}]}]}",
      base, base);
  g_autoptr (JsonObject) root = parse_response (json, -1);
  g_autoptr (JsonArray) previous = config_providers ();
  g_assert_true (config_set_providers (member_array (root, "providers")));
  load_providers ();
  g_assert_cmpuint (model_count (), ==, 8);
  g_assert_cmpstr (model_label (model_at (2)), ==, "Short");
  g_assert_cmpstr (model_label (model_at (3)), ==, "title");
  g_assert_true (model_matches_query (model_at (2), "short"));
  g_assert_true (model_matches_query (model_at (2), "org/model"));
  g_assert_null (model_effort (model_at (2), "high"));
  g_assert_false (model_can_cycle_effort (model_at (4)));
  g_assert_true (model_can_cycle_effort (model_at (5)));
  g_assert_cmpstr (model_effort (model_at (5), "high")->value, ==, "low");
  g_assert_cmpstr (model_effort (model_at (5), "xhigh")->value, ==, "xhigh");
  g_assert_cmpstr (model_effort (model_at (0), "xhigh")->value, ==, "high");
  gsize len;
  on_model_choice (NULL, (gpointer) model_at (5)->ref);
  ContextPrefix prefix = { 0 };
  app->auto_compact = TRUE;
  app->context_keep_turns = 0;
  g_assert_cmpuint (automatic_compression_boundary (prefix, 2, 0), ==, 0);
  g_assert_cmpuint (automatic_compression_boundary (prefix, 2, 1), ==, 2);
  app->auto_compact = FALSE;
  g_autofree gchar *body = request_body (2, NULL, FALSE, &len, NULL);
  g_autoptr (JsonObject) payload = parse_response (body, len);
  g_assert_cmpstr (member_string (payload, "reasoning_effort"), ==, "low");
  app->summary_effort = g_strdup ("high");
  g_autofree gchar *fallback = summary_request_body (prefix, 2, &len, NULL);
  g_assert_nonnull (fallback);
  g_assert_null (strstr (fallback, "reasoning_effort"));
  g_free (app->summary_effort);
  app->summary_effort = g_strdup ("xhigh");
  g_autofree gchar *selected = summary_request_body (prefix, 2, &len, NULL);
  g_autoptr (JsonObject) summary = parse_response (selected, len);
  g_assert_cmpstr (member_string (summary, "reasoning_effort"), ==, "xhigh");
  on_model_choice (NULL, (gpointer) model_at (6)->ref);
  g_autofree gchar *router = request_body (2, NULL, FALSE, &len, NULL);
  g_autoptr (JsonObject) routed = parse_response (router, len);
  JsonObject *reasoning = member_object (routed, "reasoning");
  g_assert_cmpstr (member_string (reasoning, "effort"), ==, "max");
  g_assert_false (json_object_has_member (routed, "reasoning_effort"));
  on_model_choice (NULL, (gpointer) model_at (7)->ref);
  g_autofree gchar *fixed = request_body (2, NULL, FALSE, &len, NULL);
  g_autoptr (JsonObject) off = parse_response (fixed, len);
  reasoning = member_object (off, "reasoning");
  g_assert_cmpstr (member_string (reasoning, "effort"), ==, "none");
  on_model_choice (NULL, (gpointer) model_at (3)->ref);
  g_assert_true (model_can_cycle_effort (model_at (3)));
  g_free (app->summary_effort);
  app->summary_effort = g_strdup ("none");
  g_autofree gchar *disabled = summary_request_body (prefix, 2, &len, NULL);
  g_autoptr (JsonObject) explicit_off = parse_response (disabled, len);
  g_assert_cmpstr (member_string (explicit_off, "reasoning_effort"), ==,
                   "none");
  g_assert_cmpstr (app->effort, ==, "high");
  app->session = soup_session_new ();
  app->api_key = g_strdup ("deepseek-only");
  app->title_model = g_strdup (model_at (3)->ref);
  app->title_effort = g_strdup ("low");
  app->summary_model = g_strdup (model_at (4)->ref);
  app->latest_reminder = app->web_enabled = app->auto_title = TRUE;
  g_ptr_array_set_size (app->chat->messages, 0);
  g_free (app->chat->title);
  app->chat->title = g_strdup ("");
  on_model_choice (NULL, (gpointer) model_at (2)->ref);
  render_chat ();
  GtkTextView *view = GTK_TEXT_VIEW (app->input);
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (view), "Question", -1);
  send_message ();
  gint64 limit = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (!g_str_equal (app->chat->title, "title") &&
         g_get_monotonic_time () < limit)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpstr (app->chat->title, ==, "title");
  Message *reply = g_ptr_array_index (app->chat->messages, 1);
  g_assert_cmpstr (reply->reasoning, ==, "private");
  app->context_keep_turns = 0;
  on_compress_clicked (NULL, NULL);
  while (request_busy () && g_get_monotonic_time () < limit)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpstr (app->chat->summary, ==, "summary");
  UsageSummary totals;
  g_assert_true (store_query_usage (app->db, 0, NULL, &totals, NULL, NULL));
  g_assert_cmpint (totals.requests, ==, 3);
  g_assert_cmpint (totals.summary_requests, ==, 2);

  /* Finish each stream before dispatching its separate title response. */
  for (guint i = 0; i < 2; i++)
    {
      Chat *chat = chat_new_empty ();
      activate_new_chat (chat);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
      gtk_text_buffer_set_text (buffer, "Question", -1);
      send_message ();
      limit = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
      while (request_busy () && g_get_monotonic_time () < limit)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_false (request_busy ());
      g_assert_cmpstr (chat->title, ==, "Question");
      if (i == 0)
        {
          activate_new_chat (chat_new_empty ());
          chat_unload_messages (chat);
          g_assert_null (chat->messages);
        }
      else
        {
          prepare_reply_ui (1, TRUE);
          request_begin (REQUEST_STREAMING);
          g_string_append (app->reply.answer, "Replacement");
          end_stream ();
        }
      /* A discarded title still records usage. */
      do
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
          g_assert_true (store_query_usage (app->db, 0, chat->id, &totals,
                                            NULL, NULL));
        }
      while (totals.requests == 0 && g_get_monotonic_time () < limit);
      g_assert_cmpint (totals.requests, ==, 1);
      g_assert_cmpstr (chat->title, ==, i == 0 ? "title" : "Question");
    }
  g_assert_true (config_set_providers (previous));
  soup_server_disconnect (server);
  teardown ();
}

static void
title_generation (void)
{
  g_autofree gchar *short_line = short_title ("  第一行标题\n第二行  ");
  g_assert_cmpstr (short_line, ==, "第一行标题");
  g_assert_null (short_title ("   \n\t  "));

  if (!setup_ui ())
    return;
  gsize len;
  g_autoptr (GError) error = NULL;
  g_autofree gchar *with_title =
      request_body (1, NULL, TRUE, &len, &error);
  g_assert_no_error (error);
  g_autoptr (JsonObject) root = parse_response (with_title, len);
  JsonObject *title_obj = member_object (root, "title");
  g_assert_nonnull (title_obj);
  g_assert_true (json_object_get_boolean_member (title_obj, "enabled"));

  app->title_effort = g_strdup ("none");
  g_autofree gchar *separate = request_body (1, NULL, TRUE, &len, &error);
  g_assert_no_error (error);
  g_autoptr (JsonObject) chat = parse_response (separate, len);
  g_assert_false (json_object_has_member (chat, "title"));
  g_assert_cmpstr (member_string (chat, "reasoning_effort"), ==, "high");
  g_clear_pointer (&app->title_effort, g_free);

  g_autofree gchar *without_title =
      request_body (1, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_clear_pointer (&root, json_object_unref);
  root = parse_response (without_title, len);
  g_assert_false (json_object_has_member (root, "title"));

  begin_reply (FALSE);
  app->reply.request_title = TRUE;
  app->reply.initial_title = g_strdup (app->chat->title);
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"Answer\"}}]}\n\n"
      "data: {\"choices\":[{\"finish_reason\":\"stop\","
      "\"delta\":{\"title\":\"  自动标题\\n忽略次行  \"}}]}\n\n"
      "data: [DONE]\n\n");
  g_assert_cmpstr (app->chat->title, ==, "自动标题");
  teardown ();
}

static void
payload_filters_reasoning (void)
{
  setup ();
  add_message ("assistant", "");
  Message *reason = g_ptr_array_index (app->chat->messages, 2);
  reason->reasoning = g_strdup ("仅推理");
  add_message ("user", "next");
  gsize len;
  g_autofree gchar *body = request_body (4, NULL, FALSE, &len, NULL);
  g_autoptr (JsonObject) root = parse_response (body, len);
  JsonArray *messages = json_object_get_array_member (root, "messages");
  g_assert_cmpuint (json_array_get_length (messages), ==, 3);
  g_assert_cmpstr (json_object_get_string_member (
                       json_array_get_object_element (messages, 2), "content"),
                   ==, "next");
  g_assert_false (json_object_has_member (
      json_array_get_object_element (messages, 1), "reasoning"));
  teardown ();
}

static void
set_summary (Chat  *chat,
             gchar *summary,
             guint  until,
             guint  position)
{
  g_free (chat->summary);
  chat->summary = summary;
  chat->summary_until = until;
  chat->summary_position = position;
  chat->dirty = TRUE;
  reset_token_estimate (chat);
  invalidate_context_cache ();
}

static void
context_payload (void)
{
  setup ();
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  app->default_system_prompt = g_strdup ("Use plain English.\nBe concise.");
  set_summary (app->chat, g_strdup ("Saved facts"), 2, 4);
  g_autoptr (Message) extra = new_user_message ("next question");
  gsize len;
  g_autofree gchar *body = request_body (4, extra, FALSE, &len, NULL);
  g_assert_nonnull (body);
  g_autoptr (JsonObject) root = parse_response (body, len);
  JsonArray *messages = member_array (root, "messages");
  g_assert_cmpuint (json_array_get_length (messages), ==, 5);
  JsonObject *first = json_array_get_object_element (messages, 0);
  g_assert_cmpstr (member_string (first, "role"), ==, "system");
  g_assert_cmpstr (member_string (first, "content"), ==,
                   app->default_system_prompt);
  JsonObject *summary = json_array_get_object_element (messages, 1);
  g_assert_cmpstr (member_string (summary, "role"), ==, "user");
  g_assert_true (g_str_has_suffix (member_string (summary, "content"),
                                   "Saved facts"));
  g_assert_cmpstr (member_string (json_array_get_object_element (messages, 2),
                                  "content"),
                   ==, "question two");
  g_assert_cmpstr (member_string (json_array_get_object_element (messages, 4),
                                  "content"),
                   ==, "next question");
  g_assert_null (strstr (body, "question one"));
  g_assert_true (json_object_get_boolean_member (
      member_object (root, "stream_options"), "include_usage"));

  app->chat->system_prompt = g_strdup ("Override");
  g_clear_pointer (&body, g_free);
  body = request_body (4, extra, FALSE, &len, NULL);
  g_assert_nonnull (strstr (body, "Override"));
  g_assert_null (strstr (body, "Use plain English."));

  g_free (app->chat->system_prompt);
  app->chat->system_prompt = g_strdup ("");
  g_clear_pointer (&body, g_free);
  body = request_body (1, extra, FALSE, &len, NULL);
  g_assert_null (strstr (body, "\"system\""));
  g_assert_null (strstr (body, "Saved facts"));
  g_assert_nonnull (strstr (body, "question one"));

  g_autoptr (Chat) fork = chat_new_empty ();
  copy_messages (fork->messages, app->chat->messages, 1);
  copy_context (fork, app->chat);
  g_assert_null (fork->summary);
  g_assert_cmpstr (fork->system_prompt, ==, "");

  g_autoptr (Chat) covered_fork = chat_new_empty ();
  copy_messages (covered_fork->messages, app->chat->messages, 2);
  copy_context (covered_fork, app->chat);
  g_assert_cmpstr (covered_fork->summary, ==, "Saved facts");
  g_assert_cmpuint (covered_fork->summary_position, ==, 2);

  g_free (app->chat->draft);
  app->chat->draft = g_strdup ("draft with reminder and image");
  app->chat->draft_images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (app->chat->draft_images, g_uuid_string_random ());
  app->latest_reminder = TRUE;
  g_autoptr (Message) draft_msg = new_user_message (app->chat->draft);
  ContextUsage measured = context_usage (FALSE);
  gint64 expected_est = estimate_prompt (
      context_prefix (app->chat, app->chat->messages->len),
      app->chat->messages->len, draft_msg);
  g_assert_cmpint (measured.estimate, ==, expected_est);
  app->latest_reminder = FALSE;
  g_clear_pointer (&app->chat->draft_images, g_ptr_array_unref);
  g_free (app->chat->draft);
  app->chat->draft = g_strdup ("");

  app->chat->edit_from = 0;
  g_assert_false (commit_turn (extra, (ContextPrefix){ 0 }));
  g_assert_cmpuint (app->chat->messages->len, ==, 4);
  g_assert_cmpuint (app->chat->edit_from, ==, 0);
  g_assert_nonnull (app->chat->summary);
  teardown ();
}

static void
compression_rules (void)
{
  setup ();
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  add_message ("user", "question three");
  add_message ("assistant", "answer three");
  g_autoptr (Message) extra = new_user_message ("next question");
  ContextPrefix prefix = context_prefix (app->chat, 6);
  gint64 estimate = estimate_prompt (prefix, 6, extra);
  app->context_threshold = 2000;
  g_assert_cmpuint (manual_compression_boundary (), ==, 2);
  g_assert_cmpuint (automatic_compression_boundary (prefix, 6, 2000), ==, 0);
  app->auto_compact = TRUE;
  g_assert_cmpuint (automatic_compression_boundary (prefix, 6, estimate),
                    ==, 0);
  g_assert_cmpuint (automatic_compression_boundary (prefix, 6, 2000), ==, 2);

  app->reply.token_estimate = estimate - 5;
  process_sse_event ("{\"choices\":[],\"usage\":{\"prompt_tokens\":1.5}}");
  g_assert_cmpint (app->chat->prompt_tokens, ==, 0);
  process_sse_event ("{\"choices\":[],\"usage\":{\"prompt_tokens\":1995}}");
  g_assert_cmpint (app->chat->prompt_tokens, ==, 1995);
  g_assert_cmpuint (automatic_compression_boundary (prefix, 6, estimate),
                    ==, 2);
  g_free (app->model);
  app->model = g_strdup ("deepseek-v4-pro");
  g_assert_cmpuint (automatic_compression_boundary (prefix, 6, estimate),
                    ==, 0);
  g_assert_cmpuint (compression_boundary (prefix, 4), ==, 0);

  Compression compression = { .turns = 6, .until = 2 };
  apply_compression (&compression, g_strdup ("Remember the first turn."));
  g_assert_cmpuint (manual_compression_boundary (), ==, 0);
  g_assert_cmpuint (app->chat->messages->len, ==, 6);
  g_assert_cmpuint (app->chat->summary_until, ==, 2);
  g_assert_cmpstr (app->chat->summary, ==, "Remember the first turn.");
  g_assert_null (app->chat->usage_model);
  g_assert_false (app->chat->dirty);

  add_message ("user", "question four");
  g_assert_cmpuint (manual_compression_boundary (), ==, 4);
  prefix = context_prefix (app->chat, 7);
  gsize len;
  g_autofree gchar *body = summary_request_body (prefix, 4, &len, NULL);
  g_assert_nonnull (body);
  g_assert_nonnull (strstr (body, "Remember the first turn."));
  g_assert_nonnull (strstr (body, "question two"));
  g_assert_null (strstr (body, "question one"));
  g_assert_null (strstr (body, "question three"));
  g_autoptr (JsonObject) defaults = parse_response (body, len);
  g_assert_cmpstr (member_string (member_object (defaults, "thinking"), "type"),
                   ==, "disabled");
  app->summary_effort = g_strdup ("low");
  g_autofree gchar *custom = summary_request_body (prefix, 4, &len, NULL);
  g_autoptr (JsonObject) request = parse_response (custom, len);
  g_assert_cmpstr (member_string (member_object (request, "thinking"), "type"),
                   ==, "enabled");
  g_assert_cmpstr (member_string (request, "reasoning_effort"), ==, "low");

  g_free (app->chat->draft);
  app->chat->draft = g_strdup ("not sent");
  g_autofree gchar *id = g_uuid_string_random ();
  extra->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (extra->images, g_strdup (id));
  Compression blocked = { .extra = extra, .turns = 7, .until = 4 };
  apply_compression (&blocked, g_strdup ("Do not install this summary."));
  g_assert_cmpstr (app->chat->summary, ==, "Remember the first turn.");
  g_assert_cmpuint (app->chat->summary_until, ==, 2);
  g_assert_cmpstr (app->chat->draft, ==, "not sent");
  g_assert_cmpuint (app->chat->messages->len, ==, 7);
  teardown ();
}

static void
stop_preparation_for_close (void)
{
  if (!setup_ui ())
    return;
  const RequestPhase phases[] = { REQUEST_ENCODING, REQUEST_COMPRESSING };
  for (guint i = 0; i < G_N_ELEMENTS (phases); i++)
    {
      request_begin (phases[i]);
      g_autoptr (GCancellable) cancel = g_object_ref (app->request.cancel);
      g_assert_false (gtk_text_view_get_editable (GTK_TEXT_VIEW (app->input)));
      request_stop_for_close ();
      g_assert_true (g_cancellable_is_cancelled (cancel));
      g_assert_cmpint (app->request.phase, ==, REQUEST_IDLE);
      g_assert_null (app->request.cancel);
      g_assert_true (gtk_text_view_get_editable (GTK_TEXT_VIEW (app->input)));
      g_assert_true (gtk_widget_get_sensitive (app->image_bar));
      g_assert_false (gtk_widget_get_visible (app->context_status));
      g_assert_cmpuint (app->chat->messages->len, ==, 2);
    }
  teardown ();
}

static void
image_encoding_failure (void)
{
  if (!setup_ui ())
    return;
  app->api_key = g_strdup ("test");
  app->context_keep_turns = 0;
  Message *question = g_ptr_array_index (app->chat->messages, 0);
  question->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (question->images, g_uuid_string_random ());

  on_compress_clicked (NULL, NULL);
  g_assert_true (app->request.phase == REQUEST_COMPRESSING);
  g_cancellable_cancel (app->request.cancel);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (app->request.phase == REQUEST_COMPRESSING);
  g_assert_null (app->chat->summary);

  /* A missing image must not replace the previous reply. */
  regenerate ();
  g_assert_true (app->request.phase == REQUEST_ENCODING);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (app->request.phase == REQUEST_ENCODING);
  g_assert_null (app->request.cancel);
  g_assert_true (gtk_text_view_get_editable (GTK_TEXT_VIEW (app->input)));
  g_assert_cmpuint (app->chat->messages->len, ==, 2);
  Message *reply = g_ptr_array_index (app->chat->messages, 1);
  g_assert_cmpstr (reply->content, ==, "answer one");
  teardown ();
}

static void
compression_retention (void)
{
  setup ();
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  add_message ("user", "question three");
  add_message ("assistant", "answer three");
  ContextPrefix prefix = context_prefix (app->chat, 6);
  app->auto_compact = TRUE;
  app->context_threshold = 1024;
  static const struct
  {
    guint keep;
    guint boundary;
  } cases[] = { { 0, 6 }, { 1, 4 }, { 2, 2 }, { 3, 0 }, { 100, 0 } };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      app->context_keep_turns = cases[i].keep;
      g_assert_cmpuint (manual_compression_boundary (), ==, cases[i].boundary);
      g_assert_cmpuint (automatic_compression_boundary (prefix, 6, 1024),
                        ==, cases[i].boundary);
    }

  set_summary (app->chat, g_strdup ("Existing summary"), 2, 6);
  g_assert_cmpuint (manual_compression_boundary (), ==, 0);
  g_assert_cmpuint (app->chat->summary_until, ==, 2);
  app->context_keep_turns = 0;
  g_assert_cmpuint (manual_compression_boundary (), ==, 6);
  set_summary (app->chat, g_strdup ("All earlier history"), 6, 6);
  g_assert_cmpuint (manual_compression_boundary (), ==, 0);
  teardown ();
}

static void
summary_response (void)
{
  static const gchar *invalid[] = {
    "",
    "<html>error</html>",
    "{\"choices\":[]}",
    "{\"choices\":[{\"finish_reason\":\"length\","
    "\"message\":{\"content\":\"a\"}}]}",
    "{\"choices\":[{\"finish_reason\":\"stop\","
    "\"message\":{\"content\":\" \\n\"}}]}",
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autoptr (GBytes) bytes = g_bytes_new_static (invalid[i],
                                                     strlen (invalid[i]));
      g_assert_null (parse_summary_response (bytes, NULL, NULL));
    }
  static const gchar valid[] =
      "{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{"
      "\"content\":\" \\n摘要 \\t\"}}],"
      "\"usage\":{\"prompt_tokens\":900,\"prompt_cache_hit_tokens\":300,"
      "\"prompt_cache_miss_tokens\":600,\"completion_tokens\":120}}";
  g_autoptr (GBytes) bytes = g_bytes_new_static (valid, sizeof valid - 1);
  UsageRecord usage = { 0 };
  gboolean has_usage = FALSE;
  g_autofree gchar *parsed = parse_summary_response (bytes, &usage, &has_usage);
  g_assert_cmpstr (parsed, ==, "摘要");
  g_assert_true (has_usage);
  g_assert_cmpint (usage.prompt_tokens, ==, 900);
  g_assert_cmpint (usage.cache_hit_tokens, ==, 300);
  g_assert_cmpint (usage.cache_miss_tokens, ==, 600);
  g_assert_cmpint (usage.completion_tokens, ==, 120);

  /* Truncated summary still extracts billed usage. */
  static const gchar truncated[] =
      "{\"choices\":[{\"finish_reason\":\"length\",\"message\":{"
      "\"content\":\"partial\"}}],"
      "\"usage\":{\"prompt_tokens\":400,\"completion_tokens\":80}}";
  g_autoptr (GBytes) trunc_bytes =
      g_bytes_new_static (truncated, sizeof truncated - 1);
  has_usage = FALSE;
  g_assert_null (parse_summary_response (trunc_bytes, &usage, &has_usage));
  g_assert_true (has_usage);
  g_assert_cmpint (usage.prompt_tokens, ==, 400);
  g_assert_cmpint (usage.completion_tokens, ==, 80);
}

static void
latest_reminder_payload (void)
{
  g_autoptr (GDateTime) date = g_date_time_new_utc (2026, 11, 9, 12, 0, 0);
  g_autofree gchar *en = format_latest_reminder (date, "en");
  g_autofree gchar *zh = format_latest_reminder (date, "zh_CN");
  g_assert_cmpstr (en, ==, "2026-11-09,Monday,,App,English");
  g_assert_cmpstr (zh, ==, "2026-11-09,星期一,,App,中文");

  g_assert_true (config_set ("latest_reminder", NULL));
  setup ();
  g_assert_false (app->latest_reminder);
  app->latest_reminder = TRUE;
  g_autoptr (Message) user = new_user_message ("new question");
  g_free (user->latest_reminder);
  user->latest_reminder = g_strdup (en);
  gsize len;
  g_autofree gchar *body = request_body (2, user, FALSE, &len, NULL);
  g_autoptr (JsonObject) root = parse_response (body, len);
  JsonArray *messages = json_object_get_array_member (root, "messages");
  g_assert_cmpuint (json_array_get_length (messages), ==, 4);
  JsonObject *marker = json_array_get_object_element (messages, 2);
  g_assert_cmpstr (member_string (marker, "role"), ==, "latest_reminder");
  g_assert_cmpstr (member_string (marker, "content"), ==, en);
  g_assert_cmpstr (member_string (json_array_get_object_element (messages, 3),
                                  "role"), ==, "user");
  g_assert_true (commit_turn (user, (ContextPrefix){ 0 }));
  g_autoptr (Chat) chat = reload_first_chat ();
  const Message *saved = g_ptr_array_index (chat->messages, 2);
  g_assert_cmpstr (saved->latest_reminder, ==, en);

  g_clear_pointer (&body, g_free);
  g_clear_pointer (&root, json_object_unref);
  body = request_body (3, NULL, FALSE, &len, NULL);
  root = parse_response (body, len);
  messages = json_object_get_array_member (root, "messages");
  marker = json_array_get_object_element (messages, 2);
  g_assert_cmpstr (member_string (marker, "content"), ==, en);

  app->latest_reminder = FALSE;
  g_clear_pointer (&body, g_free);
  g_clear_pointer (&root, json_object_unref);
  body = request_body (3, NULL, FALSE, &len, NULL);
  root = parse_response (body, len);
  messages = json_object_get_array_member (root, "messages");
  g_assert_cmpuint (json_array_get_length (messages), ==, 3);
  g_assert_false (json_object_has_member (
      json_array_get_object_element (messages, 2), "latest_reminder"));
  teardown ();
}

static GPtrArray *
image_ids (const gchar *first,
           const gchar *second)
{
  GPtrArray *ids = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (ids, g_strdup (first));
  if (second != NULL)
    g_ptr_array_add (ids, g_strdup (second));
  return ids;
}

static void
image_payload (void)
{
  setup ();
  g_autofree gchar *id = g_uuid_string_random ();
  g_autofree gchar *path = image_path (id);
  g_autofree gchar *dir = g_path_get_dirname (path);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_autoptr (GdkPixbuf) pixbuf =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 2, 2);
  gdk_pixbuf_fill (pixbuf, 0xff0000ff);
  g_autoptr (GError) error = NULL;
  g_assert_true (gdk_pixbuf_save (pixbuf, path, "png", &error, NULL));
  g_assert_no_error (error);
  g_autofree gchar *second = g_uuid_string_random ();
  g_autofree gchar *second_path = image_path (second);
  gdk_pixbuf_fill (pixbuf, 0x22ff11ff);
  g_assert_true (gdk_pixbuf_save (pixbuf, second_path, "png", &error, NULL));
  g_assert_no_error (error);
  Message *msg = g_ptr_array_index (app->chat->messages, 0);
  msg->images = image_ids (id, second);
  gsize len;
  g_autofree gchar *body = request_body (2, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (body);
  g_autoptr (JsonObject) root = parse_response (body, len);
  g_assert_nonnull (root);
  JsonArray *messages = json_object_get_array_member (root, "messages");
  JsonArray *parts = json_object_get_array_member (
      json_array_get_object_element (messages, 0), "content");
  g_assert_cmpuint (json_array_get_length (parts), ==, 3);
  JsonObject *text = json_array_get_object_element (parts, 0);
  g_assert_cmpstr (json_object_get_string_member (text, "text"), ==,
                   "question one");
  const gchar *paths[] = { path, second_path };
  for (guint i = 0; i < G_N_ELEMENTS (paths); i++)
    {
      JsonObject *part = json_array_get_object_element (parts, i + 1);
      JsonObject *image_url = json_object_get_object_member (part, "image_url");
      const gchar *url = json_object_get_string_member (image_url, "url");
      const gchar *prefix = "data:image/png;base64,";
      g_assert_true (g_str_has_prefix (url, prefix));
      gsize decoded_len, image_len;
      g_autofree guchar *decoded = g_base64_decode (url + strlen (prefix),
                                                    &decoded_len);
      g_autofree gchar *bytes = NULL;
      g_assert_true (g_file_get_contents (paths[i], &bytes, &image_len, NULL));
      g_assert_cmpmem (decoded, decoded_len, bytes, image_len);
    }
  g_autoptr (Message) extra = message_new (MESSAGE_ROLE_USER, "");
  extra->images = image_ids (id, second);
  g_autofree gchar *image_only =
      request_body (0, extra, FALSE, &len, &error);
  g_assert_no_error (error);
  g_clear_pointer (&root, json_object_unref);
  root = parse_response (image_only, len);
  g_assert_nonnull (root);
  messages = json_object_get_array_member (root, "messages");
  parts = json_object_get_array_member (
      json_array_get_object_element (messages, 0), "content");
  g_assert_cmpuint (json_array_get_length (parts), ==, 2);
  g_free (app->model);
  app->model = g_strdup ("deepseek-v4-pro");
  g_autofree gchar *unsupported =
      request_body (2, NULL, FALSE, &len, &error);
  g_assert_null (unsupported);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_clear_error (&error);

  app->summary_model = g_strdup ("deepseek-flash");
  ContextPrefix prefix = { 0 };
  g_autofree gchar *compaction = summary_request_body (prefix, 2, &len, &error);
  g_assert_no_error (error);
  g_autoptr (JsonObject) summary = parse_response (compaction, len);
  g_assert_cmpstr (member_string (summary, "model"), ==, "deepseek-flash");
  messages = member_array (summary, "messages");
  parts = member_array (json_array_get_object_element (messages, 1),
                        "content");
  g_assert_cmpuint (json_array_get_length (parts), ==, 4);
  g_assert_cmpstr (member_string (json_array_get_object_element (parts, 1),
                                  "type"),
                   ==, "image_url");
  set_summary (app->chat, g_strdup ("Red and green squares"), 2, 2);
  g_autofree gchar *summarized = request_body (2, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (strstr (summarized, "Red and green squares"));
  g_assert_null (strstr (summarized, "data:image"));
  g_assert_nonnull (msg->images);

  g_free (app->model);
  app->model = g_strdup ("deepseek-flash");
  g_assert_cmpint (g_unlink (path), ==, 0);
  g_autofree gchar *missing = request_body (1, NULL, FALSE, &len, &error);
  g_assert_null (missing);
  g_assert_nonnull (error);
  g_assert_cmpint (g_unlink (second_path), ==, 0);
  g_rmdir (dir);
  teardown ();
}

static void
image_payload_limits (void)
{
  setup ();
  g_autofree gchar *edge_id = g_uuid_string_random ();
  g_autofree gchar *wide_id = g_uuid_string_random ();
  g_autofree gchar *edge_path = image_path (edge_id);
  g_autofree gchar *wide_path = image_path (wide_id);
  g_autofree gchar *dir = g_path_get_dirname (edge_path);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_autoptr (GdkPixbuf) wide =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 4097, 1);
  gdk_pixbuf_fill (wide, 0x336699ff);
  g_autoptr (GdkPixbuf) edge = gdk_pixbuf_new_subpixbuf (wide, 0, 0, 4096, 1);
  g_assert_true (gdk_pixbuf_save (wide, wide_path, "png", NULL, NULL));
  g_assert_true (gdk_pixbuf_save (edge, edge_path, "png", NULL, NULL));

  GPtrArray *messages = app->chat->messages;
  guint text_turns = messages->len;
  g_autoptr (Message) extra = message_new (MESSAGE_ROLE_USER, "");
  extra->images = image_ids (edge_id, NULL);
  for (guint i = 0; i < 600; i++)
    g_ptr_array_add (messages, message_copy (extra));
  Message *first = g_ptr_array_index (messages, text_turns);
  g_clear_pointer (&first->images, g_ptr_array_unref);
  first->images = image_ids (wide_id, NULL);
  g_clear_pointer (&extra->images, g_ptr_array_unref);
  extra->images = image_ids (edge_id, edge_id);

  gsize len;
  g_autoptr (GError) error = NULL;
  g_autofree gchar *below_threshold =
      request_body (text_turns + 12, extra, FALSE, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (below_threshold);
  g_autofree gchar *too_wide =
      request_body (text_turns + 13, extra, FALSE, &len, &error);
  g_assert_null (too_wide);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);

  g_clear_pointer (&first->images, g_ptr_array_unref);
  first->images = image_ids (edge_id, NULL);
  g_autofree gchar *at_limit =
      request_body (text_turns + 600, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (at_limit);
  g_autofree gchar *too_many =
      request_body (text_turns + 599, extra, FALSE, &len, &error);
  g_assert_null (too_many);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE);

  g_assert_cmpint (g_unlink (wide_path), ==, 0);
  g_assert_cmpint (g_unlink (edge_path), ==, 0);
  g_rmdir (dir);
  teardown ();
}

static void
image_import (void)
{
  setup ();
  g_autofree gchar *input = g_build_filename (test_dir, "input.png", NULL);
  g_autoptr (GdkPixbuf) pixbuf =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 2, 2);
  gdk_pixbuf_fill (pixbuf, 0x123456ff);
  g_autoptr (GError) error = NULL;
  g_assert_true (gdk_pixbuf_save (pixbuf, input, "png", &error, NULL));
  g_autoptr (GFile) file = g_file_new_for_path (input);
  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  g_autoptr (GPtrArray) thumbs =
      g_ptr_array_new_with_free_func (g_object_unref);
  g_autofree gchar *id = import_image (file, cancel, thumbs, &error);
  g_assert_no_error (error);
  g_assert_nonnull (id);
  g_assert_cmpuint (thumbs->len, ==, 1);
  GdkTexture *thumb = g_ptr_array_index (thumbs, 0);
  g_assert_cmpint (gdk_texture_get_width (thumb), ==, ATTACHMENT_THUMB_SIZE);
  g_autofree gchar *path = image_path (id);
  g_autofree gchar *original = NULL;
  g_autofree gchar *copied = NULL;
  gsize original_len, copied_len;
  g_assert_true (g_file_get_contents (input, &original, &original_len, NULL));
  g_assert_true (g_file_get_contents (path, &copied, &copied_len, NULL));
  g_assert_cmpmem (original, original_len, copied, copied_len);
  GStatBuf statbuf;
  g_assert_cmpint (g_stat (path, &statbuf), ==, 0);
  g_assert_cmpint (statbuf.st_mode & 0777, ==, 0600);
  g_cancellable_cancel (cancel);
  g_autofree gchar *cancelled = import_image (file, cancel, NULL, &error);
  g_assert_null (cancelled);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_true (g_file_set_contents (input, "not an image", -1, NULL));
  g_autofree gchar *invalid = import_image (file, NULL, NULL, &error);
  g_assert_null (invalid);
  g_assert_nonnull (error);
  g_clear_error (&error);
  const gchar broken_png[] = "\x89PNG\r\n\x1a\n";
  g_assert_true (g_file_set_contents (input, broken_png, 8, NULL));
  g_autofree gchar *broken = import_image (file, NULL, NULL, &error);
  g_assert_null (broken);
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_autoptr (GdkPixbuf) wide =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 8193, 1);
  gdk_pixbuf_fill (wide, 0xffffffff);
  g_assert_true (gdk_pixbuf_save (wide, input, "png", &error, NULL));
  g_autofree gchar *dimensions = import_image (file, NULL, NULL, &error);
  g_assert_null (dimensions);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);
  g_autofree gchar *large = g_malloc0 (IMAGE_MAX_SIZE + 1);
  g_assert_true (g_file_set_contents (input, large, IMAGE_MAX_SIZE + 1, NULL));
  g_autofree gchar *oversize = import_image (file, NULL, NULL, &error);
  g_assert_null (oversize);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
  g_clear_error (&error);
  g_autoptr (GBytes) large_bytes =
      g_bytes_new_static (large, IMAGE_MAX_SIZE + 1);
  g_autofree gchar *large_clipboard =
      save_image_bytes (large_bytes, NULL, NULL, &error);
  g_assert_null (large_clipboard);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
  g_assert_cmpint (g_unlink (input), ==, 0);
  g_assert_cmpint (g_unlink (path), ==, 0);
  g_autofree gchar *dir = g_path_get_dirname (path);
  g_rmdir (dir);
  teardown ();
}

static GtkListBoxRow *
sidebar_row_for_chat (const Chat *chat)
{
  for (GtkWidget *child = gtk_widget_get_first_child (app->sidebar_list);
       child != NULL; child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LIST_BOX_ROW (child) &&
          g_object_get_data (G_OBJECT (child), "chat") == chat)
        {
          return GTK_LIST_BOX_ROW (child);
        }
    }
  return NULL;
}

static void
draft_isolation (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "question two");
  render_chat ();
  GtkTextView *view = GTK_TEXT_VIEW (app->input);
  g_autoptr (GtkTextBuffer) normal =
      g_object_ref (gtk_text_view_get_buffer (view));
  gtk_text_buffer_set_text (normal, "normal", -1);
  on_edit_message (NULL, last_message_bubble (app->messages));
  g_autoptr (GtkTextBuffer) edit =
      g_object_ref (gtk_text_view_get_buffer (view));
  gtk_text_buffer_set_text (edit, "changed two", -1);

  /* Simulate a paste completing on the buffer retained by GTK. */
  gtk_text_buffer_insert_at_cursor (normal, "late", -1);
  g_assert_true (save_session ());
  on_edit_message (NULL, gtk_widget_get_first_child (app->messages));
  g_assert_cmpuint (app->chat->edit_from, ==, 2);
  g_autoptr (Chat) saved = reload_first_chat ();
  g_assert_cmpstr (saved->edit_text, ==, "changed two");
  g_assert_cmpstr (saved->draft, ==, "normal");

  activate_new_chat (chat_new_empty ());
  gtk_text_buffer_insert_at_cursor (edit, "late", -1);
  g_assert_cmpstr (app->chat->draft, ==, "");
  g_assert_null (input_message ());
  teardown ();
}

static void
quit_save_failure (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  g_assert_true (save_session ());
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  gtk_text_buffer_set_text (buffer, "pending", -1);
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=ON", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*");
  on_quit_action (NULL, NULL, NULL);
  g_test_assert_expected_messages ();
  g_assert_false (app->closing);
  g_assert_true (app->chat->dirty);
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=OFF", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  on_quit_action (NULL, NULL, NULL);
  g_assert_true (app->closing);
  g_autoptr (Chat) saved = reload_first_chat ();
  g_assert_cmpstr (saved->draft, ==, "pending");
  teardown ();
}

static void
edit_and_fork (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  Chat *source = app->chat;
  source->system_prompt = g_strdup ("Keep responses short.");
  set_summary (source, g_strdup ("Earlier conversation"), 2, 2);
  g_free (source->draft);
  source->draft = g_strdup ("original draft");
  render_chat ();

  GtkListBox *nav = GTK_LIST_BOX (app->message_nav_list);
  GtkListBoxRow *row = gtk_list_box_get_row_at_index (nav, 1);
  GtkWidget *next = nav_row_state (GTK_WIDGET (row))->bubble;
  on_edit_message (NULL, next);
  g_assert_cmpuint (source->edit_from, ==, 2);
  g_assert_cmpstr (source->edit_text, ==, "question two");
  g_assert_cmpstr (source->draft, ==, "original draft");
  g_assert_nonnull (app->summary_marker);
  g_assert_true (gtk_widget_get_last_child (app->messages) ==
                 app->summary_marker);
  GtkWidget *last = last_message_bubble (app->messages);
  g_assert_cmpuint (bubble_index (last), ==, 1);

  regenerate ();
  g_assert_cmpuint (source->messages->len, ==, 4);
  g_assert_cmpuint (source->edit_from, ==, 2);

  GtkWidget *first = gtk_widget_get_first_child (app->messages);
  on_delete_message (NULL, first);
  g_assert_cmpuint (source->edit_from, ==, 2);
  g_assert_cmpuint (source->messages->len, ==, 4);
  g_assert_nonnull (source->summary);
  g_assert_nonnull (app->summary_marker);

  g_autoptr (Message) edited = new_user_message ("edited question two");
  g_assert_true (commit_turn (edited, (ContextPrefix){ 0 }));
  g_assert_cmpuint (source->messages->len, ==, 3);
  const Message *edited_msg = g_ptr_array_index (source->messages, 2);
  g_assert_cmpstr (edited_msg->content, ==, "edited question two");
  g_assert_cmpuint (source->edit_from, ==, G_MAXUINT);

  render_chat ();
  on_fork_message (NULL, last_message_bubble (app->messages));
  Chat *fork = app->chat;
  g_assert_true (fork != source);
  g_assert_cmpuint (app->chats->len, ==, 2);
  g_assert_cmpuint (fork->messages->len, ==, 2);
  g_assert_cmpstr (fork->draft, ==, "edited question two");
  g_assert_cmpstr (fork->system_prompt, ==, "Keep responses short.");

  delete_chat (fork->id);
  g_assert_cmpuint (app->chats->len, ==, 1);
  g_assert_true (app->chat == source);
  teardown ();
}

static void
history_search (void)
{
  setup ();
  g_autoptr (GString) long_text = g_string_new (NULL);
  for (guint i = 0; i < 200; i++)
    g_string_append (long_text, "很长的前文 ");
  g_string_append (long_text, "Needle [a.*] 中文\n后文");
  Message *msg = g_ptr_array_index (app->chat->messages, 1);
  g_free (msg->content);
  msg->content = g_strdup (long_text->str);
  g_free (msg->reasoning);
  msg->reasoning = g_strdup ("not-in-body");

  g_autoptr (GRegex) title_re =
      g_regex_new ("测试", G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
  g_autofree gchar *title_hit = search_preview (app->chat, title_re);
  g_assert_cmpstr (title_hit, ==, "");

  g_autofree gchar *escaped = g_regex_escape_string ("[a.*]", -1);
  g_autoptr (GRegex) body_re =
      g_regex_new (escaped, G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
  g_autofree gchar *body_hit = search_preview (app->chat, body_re);
  g_assert_nonnull (body_hit);
  g_assert_true (g_str_has_prefix (body_hit, "…[a.*] 中文 后文"));

  g_autoptr (GRegex) miss_re =
      g_regex_new ("not-in-body", G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0,
                   NULL);
  g_assert_null (search_preview (app->chat, miss_re));
  teardown ();
}

static gboolean
widget_contains_label (GtkWidget   *widget,
                       const gchar *text)
{
  if (GTK_IS_LABEL (widget) &&
      g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
    {
      return TRUE;
    }
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (widget_contains_label (child, text))
        return TRUE;
    }
  return FALSE;
}

#ifdef __APPLE__
static gchar **
inline_pac_routes (CFStringRef script)
{
  const void *keys[] = { kCFNetworkProxiesProxyAutoConfigEnable,
                         kCFNetworkProxiesProxyAutoConfigJavaScript };
  const void *values[] = { kCFBooleanTrue, script };
  CFDictionaryRef config = CFDictionaryCreate (
      NULL, keys, values, G_N_ELEMENTS (keys), &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  g_autoptr (GError) error = NULL;
  gchar **routes = proxy_mac_routes (config, API_URL, NULL, &error);
  CFRelease (config);
  g_assert_no_error (error);
  return routes;
}

static void
proxy_inline_pac (void)
{
  g_auto (GStrv) routes = inline_pac_routes (
      CFSTR ("function FindProxyForURL(url, host) {"
             "  return 'PROXY localhost:8080';"
             "}"));
  g_assert_nonnull (routes);
  g_assert_cmpstr (routes[0], ==, "http://localhost:8080");
  g_assert_null (routes[1]);
  g_auto (GStrv) failed = inline_pac_routes (
      CFSTR ("function FindProxyForURL(url, host) { throw 'failed'; }"));
  g_assert_null (failed);
}
#endif

static void
proxy_routes (void)
{
  const gchar *invalid[] = {
    NULL, "", "http://host", "http://host:0", "http://host:65536",
    "ftp://host:80", "http://user:pass@host:80", "http://host:80/path",
    "socks5://host:1080?test", "http://host:80#name", "http://bad host:123"
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autoptr (SoupSession) session =
          proxy_session_new ("manual", invalid[i]);
      GProxyResolver *resolver = soup_session_get_proxy_resolver (session);
      g_assert_nonnull (resolver);
      g_autoptr (GError) error = NULL;
      g_auto (GStrv) routes =
          g_proxy_resolver_lookup (resolver, API_URL, NULL, &error);
      g_assert_null (routes);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
    }
  g_autoptr (SoupSession) direct = proxy_session_new ("disabled", NULL);
  g_assert_null (soup_session_get_proxy_resolver (direct));
  g_autoptr (SoupSession) system = proxy_session_new (NULL, NULL);
  g_assert_nonnull (soup_session_get_proxy_resolver (system));
  g_autofree gchar *ipv6 = proxy_uri ("socks5", "::1", 1080);
  g_assert_cmpstr (ipv6, ==, "socks5://[::1]:1080");
  const gchar *valid[] = { "http://localhost:7890", ipv6 };
  for (guint i = 0; i < G_N_ELEMENTS (valid); i++)
    {
      g_autoptr (SoupSession) session = proxy_session_new ("manual", valid[i]);
      GProxyResolver *resolver = soup_session_get_proxy_resolver (session);
      g_auto (GStrv) routes =
          g_proxy_resolver_lookup (resolver, API_URL, NULL, NULL);
      g_assert_nonnull (routes);
      g_assert_cmpstr (routes[0], ==, valid[i]);
      g_assert_null (routes[1]);
    }
}

/* Respond locally without ever resolving or contacting the target host. */
static gpointer
proxy_server (gpointer data)
{
  g_autoptr (GSocket) socket = g_socket_accept (data, NULL, NULL);
  g_assert_nonnull (socket);
  g_socket_set_timeout (socket, 5);
  g_autoptr (GSocketConnection) connection =
      g_socket_connection_factory_create_connection (socket);
  GIOStream *stream = G_IO_STREAM (connection);
  g_autoptr (GDataInputStream) input =
      g_data_input_stream_new (g_io_stream_get_input_stream (stream));
  GOutputStream *out = g_io_stream_get_output_stream (stream);
  GBufferedInputStream *buffer = G_BUFFERED_INPUT_STREAM (input);
  g_assert_cmpint (g_buffered_input_stream_fill (buffer, 1, NULL, NULL), ==, 1);
  guint8 version;
  gsize peeked = g_buffered_input_stream_peek (buffer, &version, 0, 1);
  g_assert_cmpuint (peeked, ==, 1);
  gboolean socks = version == 5;
  if (socks)
    {
      g_data_input_stream_read_byte (input, NULL, NULL);
      guint8 methods = g_data_input_stream_read_byte (input, NULL, NULL);
      g_assert_cmpint (methods, >, 0);
      for (guint i = 0; i < methods; i++)
        g_data_input_stream_read_byte (input, NULL, NULL);
      g_assert_true (g_output_stream_write_all (out, "\5\0", 2, NULL, NULL,
                                                NULL));
      /* SOCKS5 CONNECT with a 12-byte domain name and port 80. */
      const gchar request[] = "\x05\x01\x00\x03\x0ctest.invalid\x00\x50";
      gchar bytes[sizeof request - 1];
      gsize count;
      g_assert_true (g_input_stream_read_all (
          G_INPUT_STREAM (input), bytes, sizeof bytes, &count, NULL, NULL));
      g_assert_cmpmem (bytes, count, request, sizeof bytes);
      const gchar reply[] = "\5\0\0\1\177\0\0\1\0\120";
      g_assert_true (g_output_stream_write_all (out, reply, sizeof reply - 1,
                                                NULL, NULL, NULL));
    }
  g_data_input_stream_set_newline_type (input,
                                        G_DATA_STREAM_NEWLINE_TYPE_CR_LF);
  g_autofree gchar *line = g_data_input_stream_read_line (input, NULL, NULL,
                                                         NULL);
  const gchar *expected =
      socks ? "GET / HTTP/1.1" : "GET http://test.invalid/ HTTP/1.1";
  g_assert_cmpstr (line, ==, expected);
  do
    {
      g_clear_pointer (&line, g_free);
      line = g_data_input_stream_read_line (input, NULL, NULL, NULL);
      g_assert_nonnull (line);
    }
  while (*line != '\0');
  const gchar response[] =
      "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n";
  g_assert_true (g_output_stream_write_all (out, response, sizeof response - 1,
                                            NULL, NULL, NULL));
  return GINT_TO_POINTER (socks);
}

static void
proxy_connections (void)
{
  g_autoptr (GSocket) listener = g_socket_new (
      G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
  g_autoptr (GSocketAddress) local =
      g_inet_socket_address_new_from_string ("127.0.0.1", 0);
  if (listener == NULL || !g_socket_bind (listener, local, FALSE, NULL) ||
      !g_socket_listen (listener, NULL))
    {
      g_test_skip ("Cannot listen on loopback");
      return;
    }
  g_socket_set_timeout (listener, 5);
  g_autoptr (GSocketAddress) addr = g_socket_get_local_address (listener, NULL);
  guint port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (addr));
  const gchar *schemes[] = { "http", "socks5" };
  for (guint i = 0; i < G_N_ELEMENTS (schemes); i++)
    {
      g_autofree gchar *url = proxy_uri (schemes[i], "127.0.0.1", port);
      g_autoptr (SoupSession) session = proxy_session_new ("manual", url);
      soup_session_set_timeout (session, 5);
      g_autoptr (SoupMessage) msg =
          soup_message_new (SOUP_METHOD_GET, "http://test.invalid/");
      GThread *thread = g_thread_new ("proxy", proxy_server, listener);
      g_autoptr (GError) error = NULL;
      g_autoptr (GBytes) body =
          soup_session_send_and_read (session, msg, NULL, &error);
      g_assert_no_error (error);
      g_assert_cmpuint (soup_message_get_status (msg), ==, 204);
      g_assert_cmpuint (GPOINTER_TO_UINT (g_thread_join (thread)), ==, i);
    }
}

static void
config_and_font_helpers (void)
{
  g_autofree gchar *previous_env = g_strdup (g_getenv ("DEEPSEEK_API_KEY"));
  g_setenv ("DEEPSEEK_API_KEY", "env-key", TRUE);
  setup ();
  g_assert_true (save_api_key ("local-key"));
  g_assert_cmpstr (app->api_key, ==, "env-key");
  g_autofree gchar *saved = config_get ("api_key");
  g_assert_cmpstr (saved, ==, "local-key");
  g_unsetenv ("DEEPSEEK_API_KEY");
  g_assert_true (save_api_key ("second-key"));
  g_assert_cmpstr (app->api_key, ==, "second-key");
  gboolean invalid_url = FALSE;
  g_assert_cmpstr (deepseek_base_url (), ==, DEEPSEEK_URL);
  g_autofree gchar *default_balance = deepseek_balance_url ();
  g_assert_cmpstr (default_balance, ==, DEEPSEEK_URL "/user/balance");
  g_assert_false (save_deepseek_url ("http://example.com", &invalid_url));
  g_assert_true (invalid_url);
  g_assert_false (save_deepseek_url ("https://user:pass@example.com",
                                     &invalid_url));
  g_assert_true (invalid_url);
  g_assert_cmpstr (deepseek_base_url (), ==, DEEPSEEK_URL);
  g_assert_true (save_deepseek_url (" https://proxy.example.com/v1/ ",
                                    &invalid_url));
  g_assert_false (invalid_url);
  g_assert_cmpstr (deepseek_base_url (), ==, "https://proxy.example.com/v1/");
  g_autofree gchar *custom_balance = deepseek_balance_url ();
  g_assert_cmpstr (custom_balance, ==,
                   "https://proxy.example.com/v1/user/balance");
  g_autofree gchar *saved_url = config_get ("deepseek_url");
  g_assert_cmpstr (saved_url, ==, "https://proxy.example.com/v1/");
  g_assert_true (save_deepseek_url ("http://127.0.0.1:8080", &invalid_url));
  g_assert_cmpstr (deepseek_base_url (), ==, "http://127.0.0.1:8080");
  g_assert_true (save_deepseek_url (DEEPSEEK_URL "/", &invalid_url));
  g_assert_null (app->deepseek_url);
  g_autofree gchar *cleared_url = config_get ("deepseek_url");
  g_assert_null (cleared_url);
  g_assert_true (save_deepseek_url ("http://localhost:8080", NULL));
  g_assert_true (save_deepseek_url ("   ", NULL));
  g_assert_null (app->deepseek_url);
  teardown ();
  if (previous_env != NULL)
    g_setenv ("DEEPSEEK_API_KEY", previous_env, TRUE);

  g_assert_true (config_set ("context_threshold", NULL));
  g_assert_cmpuint (load_context_threshold (), ==, 64000);
  g_assert_true (config_set ("context_threshold", "32000"));
  g_assert_cmpuint (load_context_threshold (), ==, 32000);
  g_assert_true (config_set ("context_threshold", "1000001"));
  g_assert_cmpuint (load_context_threshold (), ==, 64000);
  g_assert_true (config_set ("context_threshold", NULL));

  g_assert_true (config_set ("context_keep_turns", NULL));
  g_assert_cmpuint (load_context_keep_turns (), ==, 2);
  g_assert_true (config_set ("context_keep_turns", "100"));
  g_assert_cmpuint (load_context_keep_turns (), ==, 100);
  g_assert_true (config_set ("context_keep_turns", "101"));
  g_assert_cmpuint (load_context_keep_turns (), ==, 2);
  g_assert_true (config_set ("context_keep_turns", "-1"));
  g_assert_cmpuint (load_context_keep_turns (), ==, 2);
  g_assert_true (config_set ("context_keep_turns", NULL));

  g_assert_false (font_family_valid (NULL));
  g_assert_false (font_family_valid (""));
  g_assert_false (font_family_valid ("font\nname"));
  g_assert_false (font_family_valid ("\xff"));
  g_assert_true (font_family_valid ("苹方-简"));
  static const gchar *invalid[] = { "0", "73", "nan", "inf", "15,5",
                                    "15px", "15 trailing" };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_assert_true (config_set ("message_font_size", invalid[i]));
      g_assert_cmpfloat (font_size (&FONT_SETTINGS[0]), ==, 14);
    }
  g_assert_true (config_set ("message_font_size", "15.5"));
  g_assert_cmpfloat (font_size (&FONT_SETTINGS[0]), ==, 15.5);
  g_autofree gchar *path = store_config_path ();
  g_unlink (path);
}

static void
usage_parse_and_format (void)
{
  g_autofree gchar *g0 = format_int64_grouped (0);
  g_autofree gchar *g1 = format_int64_grouped (999);
  g_autofree gchar *g2 = format_int64_grouped (12500);
  g_autofree gchar *g3 = format_int64_grouped (1234567);
  g_assert_cmpstr (g0, ==, "0");
  g_assert_cmpstr (g1, ==, "999");
  g_assert_cmpstr (g2, ==, "12,500");
  g_assert_cmpstr (g3, ==, "1,234,567");

  g_autofree gchar *c0 = format_tokens_compact (250);
  g_autofree gchar *c1 = format_tokens_compact (12000);
  g_autofree gchar *c2 = format_tokens_compact (12500);
  g_autofree gchar *c3 = format_tokens_compact (125400);
  g_autofree gchar *c4 = format_tokens_compact (1250000);
  g_assert_cmpstr (c0, ==, "250");
  g_assert_cmpstr (c1, ==, "12K");
  g_assert_cmpstr (c2, ==, "12.5K");
  g_assert_cmpstr (c3, ==, "125K");
  g_assert_cmpstr (c4, ==, "1.2M");

  g_assert_cmpuint (usage_percent (0, 100), ==, 0);
  g_assert_cmpuint (usage_percent (88, 100), ==, 88);
  g_assert_cmpuint (usage_percent (150, 100), ==, 100);

  g_autoptr (GTimeZone) utc = g_time_zone_new_utc ();
  g_autoptr (GDateTime) now = g_date_time_new (utc, 2026, 11, 30, 15, 30, 0);
  g_autoptr (GDateTime) start_day =
      g_date_time_new (utc, 2026, 11, 30, 0, 0, 0);
  g_autoptr (GDateTime) start_7d = g_date_time_new (utc, 2026, 11, 24, 0, 0, 0);
  g_autoptr (GDateTime) start_30d = g_date_time_new (utc, 2026, 11, 1, 0, 0, 0);
  g_assert_cmpint (usage_range_since ("all", now), ==, 0);
  g_assert_cmpint (usage_range_since ("today", now), ==,
                   g_date_time_to_unix (start_day) * 1000);
  g_assert_cmpint (usage_range_since ("7d", now), ==,
                   g_date_time_to_unix (start_7d) * 1000);
  g_assert_cmpint (usage_range_since ("30d", now), ==,
                   g_date_time_to_unix (start_30d) * 1000);

  UsageRecord usage = { 0 };
  g_autoptr (JsonObject) deepseek = parse_response (
      "{\"usage\":{\"prompt_tokens\":12500,\"prompt_cache_hit_tokens\":11000,"
      "\"prompt_cache_miss_tokens\":1500,\"completion_tokens\":250,"
      "\"completion_tokens_details\":{\"reasoning_tokens\":80}}}",
      -1);
  g_assert_true (parse_usage_object (deepseek, &usage));
  g_assert_cmpint (usage.prompt_tokens, ==, 12500);
  g_assert_cmpint (usage.cache_hit_tokens, ==, 11000);
  g_assert_cmpint (usage.cache_miss_tokens, ==, 1500);
  g_assert_cmpint (usage.completion_tokens, ==, 250);
  g_assert_cmpint (usage.reasoning_tokens, ==, 80);

  g_autoptr (JsonObject) openai = parse_response (
      "{\"usage\":{\"prompt_tokens\":1000,"
      "\"prompt_tokens_details\":{\"cached_tokens\":700},"
      "\"completion_tokens\":100}}",
      -1);
  g_assert_true (parse_usage_object (openai, &usage));
  g_assert_cmpint (usage.cache_hit_tokens, ==, 700);
  g_assert_cmpint (usage.cache_miss_tokens, ==, 300);
  g_assert_cmpint (usage.reasoning_tokens, ==, 0);

  g_autoptr (JsonObject) zero =
      parse_response ("{\"usage\":{\"prompt_tokens\":0}}", -1);
  g_assert_false (parse_usage_object (zero, &usage));

  static const gchar cny_json[] =
      "{\"is_available\":true,\"balance_infos\":[{\"currency\":\"CNY\","
      "\"total_balance\":\"110.00\",\"granted_balance\":\"10.00\","
      "\"topped_up_balance\":\"100.00\"}]}";
  g_autoptr (GBytes) cny = g_bytes_new_static (cny_json, sizeof cny_json - 1);
  g_autoptr (BalanceData) cny_data = parse_balance_data (cny);
  g_assert_nonnull (cny_data);
  g_assert_true (cny_data->available);
  g_assert_cmpuint (cny_data->items->len, ==, 1);
  const BalanceInfo *cny_info = g_ptr_array_index (cny_data->items, 0);
  g_assert_cmpstr (cny_info->currency, ==, "CNY");
  g_assert_cmpstr (cny_info->total, ==, "110.00");
  g_assert_cmpstr (cny_info->topped_up, ==, "100.00");
  g_assert_cmpstr (cny_info->granted, ==, "10.00");
  g_assert_true (cny_info->non_zero);

  static const gchar usd_json[] =
      "{\"is_available\":false,\"balance_infos\":[{\"currency\":\"USD\","
      "\"total_balance\":\"0.00\",\"granted_balance\":\"0.00\","
      "\"topped_up_balance\":\"0.00\"}]}";
  g_autoptr (GBytes) usd = g_bytes_new_static (usd_json, sizeof usd_json - 1);
  g_autoptr (BalanceData) usd_data = parse_balance_data (usd);
  g_assert_nonnull (usd_data);
  g_assert_false (usd_data->available);
  g_assert_cmpuint (usd_data->items->len, ==, 1);
  const BalanceInfo *usd_info = g_ptr_array_index (usd_data->items, 0);
  g_assert_cmpstr (usd_info->currency, ==, "USD");
  g_assert_cmpstr (usd_info->total, ==, "0.00");
  g_assert_false (usd_info->non_zero);

  static const gchar empty_json[] =
      "{\"is_available\":false,\"balance_infos\":[]}";
  g_autoptr (GBytes) empty_bal =
      g_bytes_new_static (empty_json, sizeof empty_json - 1);
  g_autoptr (BalanceData) empty_data = parse_balance_data (empty_bal);
  g_assert_nonnull (empty_data);
  g_assert_false (empty_data->available);
  g_assert_cmpuint (empty_data->items->len, ==, 0);

  static const gchar bad_json[] = "{\"balance_infos\":[]}";
  g_autoptr (GBytes) bad = g_bytes_new_static (bad_json, sizeof bad_json - 1);
  g_assert_null (parse_balance_data (bad));
}

static void
usage_lock_retry (void)
{
  if (!setup_ui ())
    return;
  render_chat ();

  g_assert_true (save_session ());
  const gchar *path = sqlite3_db_filename (app->db, "main");
  g_autoptr (sqlite3) reader = store_open_reader (path, NULL);
  g_assert_nonnull (reader);
  g_assert_cmpint (sqlite3_exec (reader, "DELETE FROM messages", NULL, NULL,
                                 NULL), ==, SQLITE_READONLY);
  g_assert_cmpint (sqlite3_exec (reader, "BEGIN; SELECT content FROM messages",
                                 NULL, NULL, NULL), ==, SQLITE_OK);

  /* The read lock prevents COMMIT after both inserts have run. */
  g_autofree gchar *original_id = g_strdup (app->chat->id);
  UsageRecord summary = { 1000, original_id, "deepseek-flash", "summary",
                          11, 0, 11, 2, 0 };
  queue_usage (&summary);
  g_clear_pointer (&original_id, g_free);
  begin_reply (FALSE);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*locked*");
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"partial\"}}]}\n\n"
      "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":17,"
      "\"completion_tokens\":3}}\n\n"
      "data: [DONE]\n\n");
  g_test_assert_expected_messages ();
  g_assert_cmpuint (app->usage.pending->len, ==, 2);
  g_assert_cmpuint (app->usage.retry_source, !=, 0);
  UsageSummary totals = { 0 };
  g_assert_true (store_query_usage (app->db, 0, NULL, &totals, NULL, NULL));
  g_assert_cmpint (totals.requests, ==, 0);
  g_assert_cmpint (sqlite3_exec (reader, "COMMIT", NULL, NULL, NULL), ==,
                   SQLITE_OK);
  g_clear_pointer (&reader, sqlite3_close);
  while (app->usage.retry_source != 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->usage.pending->len, ==, 0);
  g_assert_true (save_session ());
  g_assert_true (store_query_usage (app->db, 0, app->chat->id, &totals, NULL,
                                    NULL));
  g_assert_cmpint (totals.chat_requests, ==, 1);
  g_assert_cmpint (totals.summary_requests, ==, 1);
  g_assert_cmpint (totals.prompt_tokens, ==, 28);
  g_autoptr (Chat) saved = reload_first_chat ();
  Message *last = g_ptr_array_index (saved->messages, 2);
  g_assert_cmpint (last->usage.prompt_tokens, ==, 17);

  /* Regenerating replaces the reply, not the prior billable request. */
  prepare_reply_ui (2, TRUE);
  request_begin (REQUEST_STREAMING);
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"new\"}}]}\n\n"
      "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":20}}\n\n"
      "data: [DONE]\n\n");
  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  g_assert_true (store_query_usage (app->db, 0, NULL, &totals, NULL, NULL));
  g_assert_cmpint (totals.chat_requests, ==, 2);
  g_assert_cmpint (totals.prompt_tokens, ==, 48);
  teardown ();
}

static void
usage_stream_and_clear (void)
{
  if (!setup_ui ())
    return;
  begin_reply (FALSE);
  g_free (app->reply.usage_model);
  app->reply.usage_model = g_strdup ("deepseek-flash");

  process_sse_event (
      "{\"choices\":[{\"delta\":{\"content\":\"Hello\"}}]}");
  process_sse_event (
      "{\"choices\":[],\"usage\":{\"prompt_tokens\":12500,"
      "\"prompt_cache_hit_tokens\":10000,\"prompt_cache_miss_tokens\":2500,"
      "\"completion_tokens\":250,"
      "\"completion_tokens_details\":{\"reasoning_tokens\":80}}}");
  end_stream ();

  const Message *saved_reply = g_ptr_array_index (app->chat->messages, 2);
  g_assert_true (saved_reply->has_usage);
  g_assert_cmpstr (saved_reply->usage.model, ==, "deepseek-flash");
  g_assert_cmpint (saved_reply->usage.prompt_tokens, ==, 12500);
  g_assert_cmpint (saved_reply->usage.reasoning_tokens, ==, 80);

  g_autoptr (GError) error = NULL;
  gint64 now_ms = g_get_real_time () / 1000;
  UsageRecord comp = { now_ms, app->chat->id, "deepseek-flash", "summary",
                       1500, 0, 1500, 200, 0 };
  g_assert_true (store_record_usage (app->db, &comp, &error));
  g_assert_no_error (error);
  UsageSummary totals = { 0 };
  g_assert_true (store_query_usage (app->db, 0, app->chat->id, &totals, NULL,
                                    &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 2);
  g_assert_cmpint (totals.prompt_tokens, ==, 14000);
  g_assert_cmpint (totals.completion_tokens, ==, 450);

  /* Clearing usage history drops queued entries and wipes stored events. */
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  setup_usage_page (builder, dialog);
  adw_dialog_present (ADW_DIALOG (dialog), app->window);
  queue_usage (&comp);
  on_clear_usage_response (NULL, "clear", dialog);
  g_assert_cmpuint (app->usage.pending->len, ==, 0);
  g_assert_true (save_session ());
  g_assert_true (store_query_usage (app->db, 0, NULL, &totals, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpint (totals.requests, ==, 0);
  adw_dialog_close (ADW_DIALOG (dialog));
  g_clear_object (&builder);
  teardown ();
}

static void
windowed_and_lru (void)
{
  if (!setup_ui ())
    return;
  for (guint i = 0; i < 30; i++)
    {
      g_autofree gchar *q = g_strdup_printf ("Question %u", i);
      g_autofree gchar *a = g_strdup_printf ("Answer %u", i);
      add_message ("user", q);
      add_message ("assistant", a);
    }
  guint total = app->chat->messages->len;
  g_assert_cmpuint (total, >=, 60);
  render_chat ();
  g_assert_cmpuint (app->history.rendered_from, ==, total - CHAT_RENDER_WINDOW);

  guint visible_bubbles = 0;
  for (GtkWidget *b = gtk_widget_get_first_child (app->messages); b != NULL;
       b = gtk_widget_get_next_sibling (b))
    {
      visible_bubbles++;
    }
  g_assert_cmpuint (visible_bubbles, ==, CHAT_RENDER_WINDOW);

  /* Loading at the top prepends at most one history window per idle. */
  queue_earlier_messages ();
  while (app->history.earlier_load_source != 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->history.rendered_from, ==,
                    total - 2 * CHAT_RENDER_WINDOW);
  g_assert_nonnull (app->history.anchor);
  queue_earlier_messages ();
  while (app->history.earlier_load_source != 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->history.rendered_from, ==, 0);
  guint expected = 0;
  for (GtkWidget *b = gtk_widget_get_first_child (app->messages); b != NULL;
       b = gtk_widget_get_next_sibling (b))
    {
      g_assert_cmpuint (bubble_index (b), ==, expected);
      expected++;
    }
  g_assert_cmpuint (expected, ==, total);

  /* Create 8 persisted chats and verify LRU eviction + unloaded search. */
  g_assert_true (save_session ());
  Chat *first = NULL;
  for (guint i = 0; i < 8; i++)
    {
      g_autofree gchar *id = g_strdup_printf ("lru-%u", i);
      g_autofree gchar *title = g_strdup_printf ("Chat %u", i);
      Chat *c = chat_new (id, title);
      g_autofree gchar *body = g_strdup_printf ("needle-keyword-%u", i);
      g_ptr_array_add (c->messages, message_new (MESSAGE_ROLE_USER, body));
      g_ptr_array_add (app->chats, c);
      if (first == NULL)
        first = c;
    }
  g_assert_true (save_session ());
  for (guint i = 0; i < app->chats->len; i++)
    {
      app->chat = g_ptr_array_index (app->chats, i);
      render_chat ();
    }

  guint loaded_inactive = 0;
  for (guint i = 0; i < app->chats->len; i++)
    {
      Chat *c = g_ptr_array_index (app->chats, i);
      if (c != app->chat && c->messages != NULL)
        loaded_inactive++;
    }
  g_assert_cmpuint (loaded_inactive, <=, CHAT_RESIDENT_LIMIT);
  g_assert_null (first->messages);

  gtk_editable_set_text (GTK_EDITABLE (app->search), "needle-keyword-1");
  rebuild_sidebar ();
  g_assert_nonnull (app->sidebar_search.cancel);
  gtk_editable_set_text (GTK_EDITABLE (app->search), "needle-keyword-0");
  rebuild_sidebar ();
  while (app->sidebar_search.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_nonnull (sidebar_row_for_chat (first));
  g_assert_null (sidebar_row_for_chat (g_ptr_array_index (app->chats, 2)));
  g_assert_null (first->messages);

  /* Without an on-disk path, use the original connection for cold rows. */
  g_autoptr (sqlite3) disk = g_steal_pointer (&app->db);
  rebuild_sidebar ();
  g_assert_null (app->sidebar_search.cancel);
  g_assert_cmpint (sqlite3_open (":memory:", &app->db), ==, SQLITE_OK);
  sqlite3_backup *backup = sqlite3_backup_init (app->db, "main", disk, "main");
  g_assert_nonnull (backup);
  g_assert_cmpint (sqlite3_backup_step (backup, -1), ==, SQLITE_DONE);
  g_assert_cmpint (sqlite3_backup_finish (backup), ==, SQLITE_OK);
  rebuild_sidebar ();
  g_assert_null (app->sidebar_search.cancel);
  g_assert_nonnull (sidebar_row_for_chat (first));
  g_clear_pointer (&disk, sqlite3_close);
  teardown ();
}

static gint
check_close_commit (gpointer data)
{
  gboolean *observed = data;
  *observed = TRUE;
  g_assert_null (app->sidebar_search.cancel);
  g_assert_cmpuint (app->sidebar_search.restart_source, ==, 0);
  return 0;
}

static void
search_during_save (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  Chat *cold = chat_new ("cold", "archived");
  g_ptr_array_add (app->chats, cold);
  g_ptr_array_add (cold->messages, message_new (MESSAGE_ROLE_USER, "match"));
  g_assert_true (save_session ());
  chat_unload_messages (cold);
  gtk_editable_set_text (GTK_EDITABLE (app->search), "match");
  rebuild_sidebar ();
  g_assert_nonnull (app->sidebar_search.cancel);
  g_autoptr (GCancellable) first = g_object_ref (app->sidebar_search.cancel);
  g_assert_true (save_session ());
  g_assert_true (g_cancellable_is_cancelled (first));
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_nonnull (sidebar_row_for_chat (cold));

  rebuild_sidebar ();
  g_autoptr (GCancellable) second = g_object_ref (app->sidebar_search.cancel);
  begin_reply (FALSE);
  g_autoptr (GCancellable) stream = g_object_ref (app->request.cancel);
  guint before = app->chat->messages->len;
  g_string_assign (app->reply.answer, "partial");
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=ON", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*");
  g_assert_true (on_close (NULL, NULL));
  g_test_assert_expected_messages ();
  g_assert_true (g_cancellable_is_cancelled (stream));
  g_assert_false (request_busy ());
  g_assert_null (app->request.cancel);
  g_assert_null (app->reply.msg);
  g_assert_null (app->reply.stream);
  g_assert_null (app->reply.answer);
  g_assert_null (app->reply.reasoning);
  g_assert_cmpuint (app->reply.tick, ==, 0);
  g_assert_cmpuint (app->chat->messages->len, ==, before + 1);
  Message *partial = g_ptr_array_index (app->chat->messages, before);
  g_assert_cmpstr (partial->content, ==, "partial");
  g_assert_true (g_cancellable_is_cancelled (second));
  g_assert_nonnull (app->sidebar_search.cancel);
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=OFF", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  sqlite3_busy_timeout (app->db, 250);
  gboolean observed = FALSE;
  sqlite3_commit_hook (app->db, check_close_commit, &observed);
  begin_reply (FALSE);
  g_string_assign (app->reply.answer, "another reply");
  g_assert_false (on_close (NULL, NULL));
  g_assert_true (observed);
  g_assert_cmpuint (app->chat->messages->len, ==, before + 2);
  g_assert_cmpstr (partial->content, ==, "partial");
  sqlite3_commit_hook (app->db, NULL, NULL);
  teardown ();
}

static void
nav_jump_and_load_failure (void)
{
  if (!setup_ui ())
    return;
  for (guint i = 0; i < 30; i++)
    {
      g_autofree gchar *q = g_strdup_printf ("Nav question %u", i);
      g_autofree gchar *a = g_strdup_printf ("Nav answer %u", i);
      add_message ("user", q);
      add_message ("assistant", a);
    }
  render_chat ();
  g_assert_cmpuint (app->history.rendered_from, >, 0);
  app->scroll.chat.follow = TRUE;

  /* Jumping to an unrendered turn must drop follow even before allocation. */
  GtkListBoxRow *row0 =
      gtk_list_box_get_row_at_index (GTK_LIST_BOX (app->message_nav_list), 0);
  g_assert_nonnull (row0);
  g_assert_null (nav_row_state (GTK_WIDGET (row0))->bubble);
  queue_earlier_messages ();
  g_assert_cmpuint (app->history.earlier_load_source, !=, 0);
  on_message_nav_activate (GTK_LIST_BOX (app->message_nav_list), row0, NULL);
  g_assert_cmpuint (app->history.earlier_load_source, ==, 0);
  g_assert_false (app->scroll.chat.follow);
  g_assert_nonnull (nav_row_state (GTK_WIDGET (row0))->bubble);

  /* Context cache invalidates on summary change and on chat deletion. */
  context_usage (TRUE);
  g_assert_true (app->context_cache.valid);
  set_summary (app->chat, g_strdup ("brief summary"), 4, 4);
  g_assert_false (app->context_cache.valid);

  /* Failed lazy load must preserve app->chat and its sidebar selection. */
  Chat *active = app->chat;
  Chat *other = chat_new ("other-load-fail", "Other");
  g_ptr_array_add (other->messages,
                   message_new (MESSAGE_ROLE_USER, "stored message"));
  g_ptr_array_add (app->chats, other);
  g_assert_true (save_session ());
  chat_unload_messages (other);
  g_assert_null (other->messages);
  rebuild_sidebar ();

  GtkListBoxRow *other_row = sidebar_row_for_chat (other);
  g_assert_nonnull (other_row);

  sqlite3 *saved_db = app->db;
  app->db = NULL;
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
                         "*cannot load conversation messages*");
  on_row_selected (GTK_LIST_BOX (app->sidebar_list), other_row, NULL);
  g_test_assert_expected_messages ();
  app->db = saved_db;

  g_assert_true (app->chat == active);
  g_assert_nonnull (app->chat->messages);
  GtkListBoxRow *selected =
      gtk_list_box_get_selected_row (GTK_LIST_BOX (app->sidebar_list));
  g_assert_nonnull (selected);
  g_assert_true (g_object_get_data (G_OBJECT (selected), "chat") == active);

  /* Deleting the cached chat must never leave context_cache.chat dangling. */
  context_usage (TRUE);
  g_assert_true (app->context_cache.chat == active);
  delete_chat (active->id);
  g_assert_true (app->chat == other);
  g_assert_nonnull (app->chat->messages);
  g_assert_true (app->context_cache.chat != active);
  teardown ();
}

static void
corrupt_startup (void)
{
  g_autofree gchar *path = store_session_path ();
  g_autofree gchar *dir = g_path_get_dirname (path);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (path, "not a database", -1, NULL));
  gchar *argv[] = { "gchat", NULL };
  g_assert_cmpint (gchat_main (1, argv), ==, 1);
  g_assert_null (app);
  g_autofree gchar *contents = NULL;
  g_assert_true (g_file_get_contents (path, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "not a database");
  g_unlink (path);
}

static void
locked_startup (void)
{
  g_autofree gchar *path = store_session_path ();
  g_autoptr (GError) error = NULL;
  gint lock = store_lock (path, &error);
  g_assert_no_error (error);
  g_assert_cmpint (lock, >=, 0);
  g_assert_true (g_file_set_contents (path, "do not overwrite", -1, NULL));
  gchar *argv[] = { "gchat", NULL };
  g_assert_cmpint (gchat_main (1, argv), ==, 1);
  g_assert_null (app);
  g_autofree gchar *text = NULL;
  g_assert_true (g_file_get_contents (path, &text, NULL, NULL));
  g_assert_cmpstr (text, ==, "do not overwrite");
  g_unlink (path);
  close (lock);
}

static void
regenerate_preserves_reply (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  g_assert_true (save_session ());

  /* Failing before the first token during regeneration must keep the prior
     reply in memory, in the UI, and in SQLite. */
  prepare_reply_ui (1, TRUE);
  request_begin (REQUEST_STREAMING);
  fail_stream ("模拟断网");
  g_assert_false (request_busy ());
  g_assert_cmpuint (app->chat->messages->len, ==, 2);
  const Message *kept = g_ptr_array_index (app->chat->messages, 1);
  g_assert_cmpstr (kept->content, ==, "answer one");
  g_assert_nonnull (app->retry_toast);
  GtkWidget *last = last_message_bubble (app->messages);
  g_assert_nonnull (last);
  g_assert_cmpuint (bubble_index (last), ==, 1);
  g_assert_true (bubble_state (last)->message == kept);

  /* Retry must work even after the prior assistant reply was restored. */
  g_clear_pointer (&app->api_key, g_free);
  g_signal_emit_by_name (app->retry_toast, "button-clicked");
  AdwDialog *key_dialog = adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window));
  g_assert_nonnull (key_dialog);
  adw_dialog_close (key_dialog);
  app->api_key = g_strdup ("test-key");

  g_autoptr (Chat) reloaded = reload_first_chat ();
  g_assert_cmpuint (reloaded->messages->len, ==, 2);
  g_assert_cmpstr (
      ((Message *) g_ptr_array_index (reloaded->messages, 1))->content, ==,
      "answer one");
  g_clear_pointer (&reloaded, chat_free);

  /* Cancelling before the first token must also restore the original reply. */
  prepare_reply_ui (1, TRUE);
  request_begin (REQUEST_STREAMING);
  end_stream ();
  g_assert_cmpuint (app->chat->messages->len, ==, 2);
  g_assert_cmpstr (
      ((Message *) g_ptr_array_index (app->chat->messages, 1))->content, ==,
      "answer one");

  /* Once the regenerated stream produces output, it replaces the old reply. */
  prepare_reply_ui (1, TRUE);
  request_begin (REQUEST_STREAMING);
  process_sse_event (
      "{\"choices\":[{\"delta\":{\"content\":\"answer two\"}}]}");
  end_stream ();
  g_assert_cmpuint (app->chat->messages->len, ==, 2);
  g_assert_cmpstr (
      ((Message *) g_ptr_array_index (app->chat->messages, 1))->content, ==,
      "answer two");
  GtkWidget *reply = last_message_bubble (app->messages);
  g_assert_nonnull (bubble_state (reply)->regenerate);
  reloaded = reload_first_chat ();
  g_assert_cmpuint (reloaded->messages->len, ==, 2);
  g_assert_cmpstr (
      ((Message *) g_ptr_array_index (reloaded->messages, 1))->content, ==,
      "answer two");
  teardown ();
}

static void
send_no_empty_placeholder (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  g_autoptr (Message) extra = message_new (MESSAGE_ROLE_USER, "question two");
  g_assert_true (commit_turn (extra, (ContextPrefix){ 0 }));
  g_assert_true (save_session ());

  prepare_reply_ui (app->chat->messages->len, FALSE);
  request_begin (REQUEST_STREAMING);
  /* Even if save_session runs before any token arrives, SQLite must only
     contain the committed user turn and no empty assistant placeholder. */
  g_assert_true (save_session ());

  g_autoptr (Chat) reloaded = reload_first_chat ();
  g_assert_cmpuint (reloaded->messages->len, ==, 3);
  const Message *last = g_ptr_array_index (reloaded->messages, 2);
  g_assert_cmpint (last->role, ==, MESSAGE_ROLE_USER);
  g_assert_cmpstr (last->content, ==, "question two");

  drop_reply ();
  teardown ();
}

static void
stream_length_truncation (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  begin_reply (FALSE);

  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"cut off\"}}]}\n\n"
      "data: {\"choices\":[{\"finish_reason\":\"length\",\"delta\":{}}]}\n\n"
      "data: [DONE]\n\n");

  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  const Message *msg = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (msg->content, ==, "cut off");
  g_assert_true (msg->truncated);

  /* The truncation flag persists in SQLite. */
  g_autoptr (Chat) reloaded = reload_first_chat ();
  const Message *saved = g_ptr_array_index (reloaded->messages, 2);
  g_assert_true (saved->truncated);

  /* A normal stop reply must not mark the message as truncated. */
  begin_reply (FALSE);
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"done\"}}]}\n\n"
      "data: {\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{}}]}\n\n"
      "data: [DONE]\n\n");
  const Message *ok_msg = g_ptr_array_index (app->chat->messages, 3);
  g_assert_false (ok_msg->truncated);
  teardown ();
}

static void
image_filter_matches_loaders (void)
{
  g_autoptr (GtkFileFilter) filter = image_file_filter_new ();
  static const struct
  {
    const gchar *name;
    const gchar *mime;
  } cases[] = {
    { "png", "image/png" },
    { "jpeg", "image/jpeg" },
    { "gif", "image/gif" },
    { "webp", "image/webp" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (GFileInfo) info = g_file_info_new ();
      g_autofree gchar *content_type =
          g_content_type_from_mime_type (cases[i].mime);
      g_assert_nonnull (content_type);
      g_file_info_set_content_type (info, content_type);
      gboolean matched = gtk_filter_match (GTK_FILTER (filter), info);
      g_assert_cmpint (matched, ==, image_format_available (cases[i].name));
    }

  if (!image_format_available ("webp"))
    {
      static const guint8 webp_header[] = "RIFF\x14\x00\x00\x00WEBPVP8 ";
      g_autoptr (GBytes) bytes =
          g_bytes_new_static (webp_header, sizeof webp_header - 1);
      g_autoptr (GError) error = NULL;
      g_autoptr (GdkPixbuf) pixbuf =
          decode_image (bytes, IMAGE_ATTACHMENT, NULL, NULL, &error);
      g_assert_null (pixbuf);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    }
}

static void
flush_stream_keeps_ui_consistent (void)
{
  if (!setup_ui ())
    return;

  /* Empty reply flushed on close (e.g. when save_session later fails) must
     remove both the placeholder message and its bubble. */
  render_chat ();
  guint base_count = app->chat->messages->len;
  prepare_reply_ui (base_count, FALSE);
  request_begin (REQUEST_STREAMING);
  request_stop_for_close ();
  g_assert_false (request_busy ());
  g_assert_cmpuint (app->chat->messages->len, ==, base_count);
  guint bubbles = 0;
  for (GtkWidget *c = gtk_widget_get_first_child (app->messages); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    {
      if (bubble_state (c) != NULL)
        bubbles++;
    }
  g_assert_cmpuint (bubbles, ==, base_count);

  /* A partial reply flushed on close gets an index and a copy action. */
  prepare_reply_ui (base_count, FALSE);
  Message *partial = app->reply.msg;
  request_begin (REQUEST_STREAMING);
  g_string_assign (app->reply.answer, "partial answer");
  request_stop_for_close ();
  g_assert_false (request_busy ());
  g_assert_cmpuint (app->chat->messages->len, ==, base_count + 1);
  GtkWidget *last = last_message_bubble (app->messages);
  g_assert_nonnull (last);
  BubbleState *state = bubble_state (last);
  g_assert_nonnull (state);
  g_assert_cmpuint (state->index, ==, base_count);
  g_assert_true (state->message == partial);
  g_assert_null (app->reply.label);
  teardown ();
}

static void
image_caches_lru (void)
{
  /* image_meta_cache_lookup must promote hit entries in the LRU queue. */
  clear_image_caches ();
  image_meta_cache_put ("/tmp/hot.png", "image/png", 100, 100, 1);
  for (guint i = 0; i < 255; i++)
    {
      g_autofree gchar *p = g_strdup_printf ("/tmp/cold-%u.png", i);
      image_meta_cache_put (p, "image/png", 100, 100, 1);
    }
  const gchar *mime = NULL;
  gint side = 0;
  goffset size = 0;
  gint64 mtime = 0;
  g_assert_true (
      image_meta_cache_lookup ("/tmp/hot.png", &mime, &side, &size, &mtime));
  image_meta_cache_put ("/tmp/new.png", "image/png", 100, 100, 1);
  g_assert_true (
      image_meta_cache_lookup ("/tmp/hot.png", &mime, &side, &size, &mtime));
  g_assert_false (
      image_meta_cache_lookup ("/tmp/cold-0.png", &mime, &side, &size, &mtime));

  /* Replacing a key at capacity must not evict another entry. */
  image_meta_cache_put ("/tmp/hot.png", "image/jpeg", 320, 200, 2);
  g_assert_true (
      image_meta_cache_lookup ("/tmp/hot.png", &mime, &side, &size, &mtime));
  g_assert_cmpstr (mime, ==, "image/jpeg");
  g_assert_cmpint (side, ==, 320);
  g_assert_cmpint (size, ==, 200);
  g_assert_cmpint (mtime, ==, 2);
  g_assert_true (
      image_meta_cache_lookup ("/tmp/cold-1.png", &mime, &side, &size, &mtime));

  /* image_texture_cache promotes hits, evicts LRU, and checks size/mtime. */
  static const guchar pixel[4] = { 255, 0, 0, 255 };
  g_autoptr (GBytes) bytes = g_bytes_new_static (pixel, sizeof pixel);
  g_autoptr (GdkTexture) tex =
      gdk_memory_texture_new (1, 1, GDK_MEMORY_R8G8B8A8, bytes, 4);
  image_texture_cache_put ("/tmp/tex-hot.png:t", tex, 10, 100);
  for (guint i = 0; i < 63; i++)
    {
      g_autofree gchar *k = g_strdup_printf ("/tmp/tex-cold-%u.png:t", i);
      image_texture_cache_put (k, tex, 10, 100);
    }
  g_autoptr (GdkTexture) hit =
      image_texture_cache_get ("/tmp/tex-hot.png:t", 10, 100);
  g_assert_nonnull (hit);
  image_texture_cache_put ("/tmp/tex-new.png:t", tex, 10, 100);
  g_autoptr (GdkTexture) still_hot =
      image_texture_cache_get ("/tmp/tex-hot.png:t", 10, 100);
  g_assert_nonnull (still_hot);
  g_autoptr (GdkTexture) evicted =
      image_texture_cache_get ("/tmp/tex-cold-0.png:t", 10, 100);
  g_assert_null (evicted);
  g_autoptr (GdkTexture) stale =
      image_texture_cache_get ("/tmp/tex-hot.png:t", 10, 101);
  g_assert_null (stale);
  g_assert_null (image_texture_cache_get ("/tmp/tex-hot.png:t", 10, 100));
  g_assert_null (image_texture_cache_get (NULL, 0, 0));
  clear_image_caches ();
}

static void
regenerate_after_deleted_user_prompt (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  render_chat ();
  g_assert_true (save_session ());

  /* Deleting question two leaves two trailing assistant replies; answer two has
     no preceding prompt and must not regenerate or truncate answer one. */
  GtkWidget *q1 = gtk_widget_get_first_child (app->messages);
  GtkWidget *a1 = gtk_widget_get_next_sibling (q1);
  GtkWidget *q2 = gtk_widget_get_next_sibling (a1);
  g_assert_nonnull (q2);
  on_delete_message (NULL, q2);

  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  g_assert_cmpuint (last_user_count (app->chat), ==, 0);
  GtkWidget *tail = last_message_bubble (app->messages);
  g_assert_nonnull (tail);
  g_assert_null (bubble_state (tail)->regenerate);

  g_clear_pointer (&app->api_key, g_free);
  regenerate ();
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  g_assert_false (request_busy ());

  /* Reloading SQLite must still contain answer one and answer two. */
  g_autoptr (Chat) reloaded = reload_first_chat ();
  g_assert_cmpuint (reloaded->messages->len, ==, 3);
  g_assert_cmpstr (((Message *) g_ptr_array_index (reloaded->messages, 1))
                       ->content,
                   ==, "answer one");
  g_assert_cmpstr (((Message *) g_ptr_array_index (reloaded->messages, 2))
                       ->content,
                   ==, "answer two");

  /* Deleting answer two restores a normal pair so answer one can regenerate. */
  on_delete_message (NULL, tail);
  g_assert_cmpuint (app->chat->messages->len, ==, 2);
  g_assert_cmpuint (last_user_count (app->chat), ==, 1);
  tail = last_message_bubble (app->messages);
  g_assert_nonnull (bubble_state (tail)->regenerate);
  g_assert_true (gtk_widget_get_visible (bubble_state (tail)->regenerate));
  teardown ();
}

static void
stale_retry_toast_ignored (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "first prompt");
  render_chat ();

  app_toast_retry ("First failure");
  g_autoptr (AdwToast) first = g_object_ref (app->retry_toast);

  /* A fork with identical history must not accept the original retry. */
  Chat *original = app->chat;
  g_autoptr (Chat) fork = chat_new_empty ();
  copy_messages (fork->messages, original->messages, original->messages->len);
  app->chat = fork;
  g_signal_emit_by_name (first, "button-clicked");
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  app->chat = original;

  /* Sending another user prompt invalidates the old toast even though the
     session still ends with a user message. */
  g_autoptr (Message) second = message_new (MESSAGE_ROLE_USER, "second prompt");
  g_assert_true (commit_turn (second, (ContextPrefix){ 0 }));
  render_chat ();
  g_clear_pointer (&app->api_key, g_free);
  g_signal_emit_by_name (first, "button-clicked");
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));

  /* Only the newest retry for the same message is valid. */
  app_toast_retry ("Second failure");
  g_autoptr (AdwToast) older = g_object_ref (app->retry_toast);
  app_toast_retry ("Latest failure");
  g_autoptr (AdwToast) latest = g_object_ref (app->retry_toast);
  g_signal_emit_by_name (older, "button-clicked");
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));

  /* Deleting the failed prompt leaves an earlier user prompt at the tail; the
     latest toast must not retry that earlier prompt either. */
  GtkWidget *tail = last_message_bubble (app->messages);
  on_delete_message (NULL, tail);
  g_signal_emit_by_name (latest, "button-clicked");
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  teardown ();
}

typedef struct
{
  SoupServer        *server;
  SoupServerMessage *paused_old;
  guint              requests;
} BalanceServerState;

static void
balance_server_handler (SoupServer        *server G_GNUC_UNUSED,
                        SoupServerMessage *msg,
                        const char        *path G_GNUC_UNUSED,
                        GHashTable        *query G_GNUC_UNUSED,
                        gpointer           user_data)
{
  BalanceServerState *state = user_data;
  state->requests++;
  SoupMessageHeaders *headers = soup_server_message_get_request_headers (msg);
  const gchar *auth = soup_message_headers_get_one (headers, "Authorization");
  if (g_strcmp0 (auth, "Bearer key-old") == 0)
    {
      const gchar *body =
          "{\"is_available\":true,\"balance_infos\":[{\"currency\":\"CNY\","
          "\"total_balance\":\"10.00\"}]}";
      soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
      soup_server_message_set_response (msg, "application/json",
                                        SOUP_MEMORY_COPY, body, strlen (body));
      state->paused_old = g_object_ref (msg);
      soup_server_message_pause (msg);
      return;
    }
  const gchar *body =
      "{\"is_available\":true,\"balance_infos\":[{\"currency\":\"CNY\","
      "\"total_balance\":\"99.00\"}]}";
  soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                    body, strlen (body));
}

static void
balance_key_change_cancels_stale_fetch (void)
{
  if (!setup_ui ())
    return;
  app->session = soup_session_new ();
  g_free (app->api_key);
  app->api_key = g_strdup ("key-old");

  BalanceServerState state = { 0 };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  state.server = server;
  soup_server_add_handler (server, "/user/balance", balance_server_handler,
                           &state, NULL);
  g_autoptr (GError) error = NULL;
  if (!soup_server_listen_local (server, 0, 0, &error))
    {
      g_test_skip (error != NULL ? error->message : "localhost listen failed");
      teardown ();
      return;
    }
  GSList *uris = soup_server_get_uris (server);
  g_assert_nonnull (uris);
  g_autofree gchar *base = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_autofree gchar *url = g_strconcat (base, "user/balance", NULL);

  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  UsagePageState *page = setup_usage_page (builder, dialog);
  AdwEntryRow *key_row =
      ADW_ENTRY_ROW (gtk_builder_get_object (builder, "key_row"));
  adw_dialog_present (ADW_DIALOG (dialog), app->window);

  /* Start fetching balance for key-old and wait until the server holds it. */
  fetch_balance_url (page, url);
  g_assert_nonnull (page->balance_cancel);
  while (state.paused_old == NULL)
    g_main_context_iteration (NULL, TRUE);

  /* Switch to key-new while the old balance request is still in flight. */
  gtk_editable_set_text (GTK_EDITABLE (key_row), "key-new");
  on_settings_key_apply (key_row, NULL);
  g_assert_null (page->balance_cancel);
  g_assert_false (page->balance_loaded);
  g_assert_true (gtk_widget_get_visible (page->balance_status));
  g_assert_false (gtk_widget_get_visible (page->balance_items));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (page->balance_status)), ==,
                   "Click refresh to check");

  /* Release the stale response; it must neither overwrite the UI nor mark
     balance_loaded TRUE. */
  soup_server_message_unpause (state.paused_old);
  g_clear_object (&state.paused_old);
  for (int i = 0; i < 20; i++)
    g_main_context_iteration (NULL, FALSE);
  g_assert_false (page->balance_loaded);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (page->balance_status)), ==,
                   "Click refresh to check");

  /* Fetching again uses key-new and populates the new balance. */
  fetch_balance_url (page, url);
  while (page->balance_cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (page->balance_loaded);
  g_assert_false (gtk_widget_get_visible (page->balance_status));
  g_assert_true (gtk_widget_get_visible (page->balance_items));
  g_assert_true (widget_contains_label (page->balance_items, "¥99.00"));

  adw_dialog_close (ADW_DIALOG (dialog));
  g_clear_object (&builder);
  soup_server_disconnect (server);
  teardown ();
}

static void
update_version_compare (void)
{
  guint parts[3];
  g_assert_true (update_parse_version ("0.1.0", parts));
  g_assert_cmpuint (parts[0], ==, 0);
  g_assert_cmpuint (parts[1], ==, 1);
  g_assert_cmpuint (parts[2], ==, 0);

  g_assert_true (update_parse_version ("v1.2", parts));
  g_assert_cmpuint (parts[0], ==, 1);
  g_assert_cmpuint (parts[1], ==, 2);
  g_assert_cmpuint (parts[2], ==, 0);

  g_assert_true (update_parse_version ("V2.10.3", parts));
  g_assert_cmpuint (parts[0], ==, 2);
  g_assert_cmpuint (parts[1], ==, 10);
  g_assert_cmpuint (parts[2], ==, 3);

  g_assert_false (update_parse_version (NULL, parts));
  g_assert_false (update_parse_version ("", parts));
  g_assert_false (update_parse_version ("v", parts));
  g_assert_false (update_parse_version ("1", parts));
  g_assert_false (update_parse_version ("1.2.3.4", parts));
  g_assert_false (update_parse_version ("0.2.0-rc.1", parts));
  g_assert_false (update_parse_version ("0.2.a", parts));
  g_assert_false (update_parse_version ("999999999999.0.0", parts));

  g_assert_true (update_is_newer ("0.1.0", "v0.2.0"));
  g_assert_true (update_is_newer ("0.2.0", "0.10.0"));
  g_assert_true (update_is_newer ("0.1.0", "1.0"));
  g_assert_false (update_is_newer ("0.1.0", "v0.1.0"));
  g_assert_false (update_is_newer ("0.2.0", "0.1.9"));
  g_assert_false (update_is_newer ("0.1.0", "0.2.0-beta.1"));
}

static void
update_parse_release_cases (void)
{
  static const gchar valid_json[] =
      "{\"tag_name\":\"v0.2.0\",\"draft\":false,\"prerelease\":false,"
      "\"html_url\":\"https://github.com/fanenr/gchat/releases/tag/v0.2.0\"}";
  g_autoptr (GBytes) valid = g_bytes_new_static (valid_json,
                                                 sizeof valid_json - 1);
  g_autoptr (UpdateInfo) info = parse_update_release (valid);
  g_assert_nonnull (info);
  g_assert_cmpstr (info->version, ==, "0.2.0");
  g_assert_cmpstr (info->url, ==,
                   "https://github.com/fanenr/gchat/releases/tag/v0.2.0");

  static const gchar draft_json[] =
      "{\"tag_name\":\"v0.2.0\",\"draft\":true,\"prerelease\":false,"
      "\"html_url\":\"https://github.com/fanenr/gchat/releases/tag/v0.2.0\"}";
  g_autoptr (GBytes) draft = g_bytes_new_static (draft_json,
                                                 sizeof draft_json - 1);
  g_assert_null (parse_update_release (draft));

  static const gchar pre_json[] =
      "{\"tag_name\":\"v0.2.0\",\"draft\":false,\"prerelease\":true,"
      "\"html_url\":\"https://github.com/fanenr/gchat/releases/tag/v0.2.0\"}";
  g_autoptr (GBytes) pre = g_bytes_new_static (pre_json, sizeof pre_json - 1);
  g_assert_null (parse_update_release (pre));

  static const gchar http_json[] =
      "{\"tag_name\":\"v0.2.0\",\"html_url\":"
      "\"http://github.com/fanenr/gchat/releases/tag/v0.2.0\"}";
  g_autoptr (GBytes) http = g_bytes_new_static (http_json,
                                                sizeof http_json - 1);
  g_assert_null (parse_update_release (http));

  static const gchar foreign_json[] =
      "{\"tag_name\":\"v0.2.0\",\"html_url\":"
      "\"https://example.com/fanenr/gchat/releases/tag/v0.2.0\"}";
  g_autoptr (GBytes) foreign = g_bytes_new_static (foreign_json,
                                                   sizeof foreign_json - 1);
  g_assert_null (parse_update_release (foreign));

  g_assert_false (update_url_valid (
      "https://user@github.com/fanenr/gchat/releases/tag/v0.2.0"));
  g_assert_false (update_url_valid (
      "https://github.com:8443/fanenr/gchat/releases/tag/v0.2.0"));
}

static void
update_check_throttle (void)
{
  g_assert_true (config_set ("last_update_check", NULL));
  g_assert_true (update_check_due (100000));

  g_assert_true (config_set ("last_update_check", "not-a-number"));
  g_assert_true (update_check_due (100000));

  g_assert_true (config_set ("last_update_check", "100000"));
  g_assert_false (update_check_due (100000 + UPDATE_CHECK_INTERVAL_SEC - 1));
  g_assert_true (update_check_due (100000 + UPDATE_CHECK_INTERVAL_SEC));
  /* Clock moving backward allows a check instead of stalling indefinitely. */
  g_assert_true (update_check_due (99999));
  g_assert_true (config_set ("last_update_check", NULL));
}

typedef struct
{
  guint              status;
  const gchar       *body;
  gboolean           saw_auth;
  guint              target_requests;
  SoupServerMessage *paused_slow;
  const gchar       *target_url;
} UpdateServerState;

static void
update_server_handler (SoupServer        *server G_GNUC_UNUSED,
                       SoupServerMessage *msg,
                       const char        *path,
                       GHashTable        *query G_GNUC_UNUSED,
                       gpointer           user_data)
{
  UpdateServerState *state = user_data;
  if (g_str_equal (path, "/redirect-http"))
    {
      SoupMessageHeaders *headers =
          soup_server_message_get_response_headers (msg);
      soup_server_message_set_status (msg, SOUP_STATUS_FOUND, NULL);
      soup_message_headers_append (headers, "Location", state->target_url);
      return;
    }
  if (g_str_equal (path, "/target"))
    {
      state->target_requests++;
      soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
      soup_server_message_set_response (msg, "application/json",
                                        SOUP_MEMORY_COPY, "{}", 2);
      return;
    }
  if (g_str_equal (path, "/slow"))
    {
      static const gchar stale_body[] =
          "{\"tag_name\":\"v88.0.0\",\"draft\":false,\"prerelease\":false,"
          "\"html_url\":"
          "\"https://github.com/fanenr/gchat/releases/tag/v88.0.0\"}";
      soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
      soup_server_message_set_response (msg, "application/json",
                                        SOUP_MEMORY_COPY, stale_body,
                                        strlen (stale_body));
      state->paused_slow = g_object_ref (msg);
      soup_server_message_pause (msg);
      return;
    }
  SoupMessageHeaders *headers = soup_server_message_get_request_headers (msg);
  if (soup_message_headers_get_one (headers, "Authorization") != NULL)
    state->saw_auth = TRUE;
  soup_server_message_set_status (msg, state->status, NULL);
  const gchar *body = state->body != NULL ? state->body : "";
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                    body, strlen (body));
}

static void
update_http_behavior (void)
{
  if (!setup_ui ())
    return;
  app->session = soup_session_new ();
  g_free (app->api_key);
  app->api_key = g_strdup ("secret-key");
  g_assert_true (config_set ("last_update_check", NULL));

  UpdateServerState state = { 0 };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, "/releases/latest", update_server_handler,
                           &state, NULL);
  soup_server_add_handler (server, "/redirect-http", update_server_handler,
                           &state, NULL);
  soup_server_add_handler (server, "/target", update_server_handler,
                           &state, NULL);
  soup_server_add_handler (server, "/slow", update_server_handler,
                           &state, NULL);
  g_autoptr (GError) error = NULL;
  if (!soup_server_listen_local (server, 0, 0, &error))
    {
      g_test_skip (error != NULL ? error->message : "localhost listen failed");
      teardown ();
      return;
    }
  GSList *uris = soup_server_get_uris (server);
  g_assert_nonnull (uris);
  g_autofree gchar *base = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_autofree gchar *url = g_strconcat (base, "releases/latest", NULL);
  g_autofree gchar *redirect_url = g_strconcat (base, "redirect-http", NULL);
  g_autofree gchar *target_url = g_strconcat (base, "target", NULL);
  g_autofree gchar *slow_url = g_strconcat (base, "slow", NULL);
  state.target_url = target_url;

  /* Automatic failure stays silent and does not record last_update_check. */
  state.status = SOUP_STATUS_INTERNAL_SERVER_ERROR;
  state.body = "{}";
  check_updates_url (url, FALSE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (state.saw_auth);
  g_assert_cmpint (app->update.status, ==, UPDATE_IDLE);
  g_assert_null (app->update.available);
  g_autofree gchar *saved_time = config_get ("last_update_check");
  g_assert_null (saved_time);

  /* Manual failure marks status failed without leaking a toast. */
  check_updates_url (url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_FAILED);

  /* Non-HTTPS redirect cancels the request without following the target. */
  app->update.status = UPDATE_IDLE;
  check_updates_url (redirect_url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (state.target_requests, ==, 0);
  g_assert_cmpint (app->update.status, ==, UPDATE_FAILED);

  /* Matching the current version reports up to date and records the check. */
  state.status = SOUP_STATUS_OK;
  state.body =
      "{\"tag_name\":\"v" GCHAT_VERSION "\","
      "\"draft\":false,\"prerelease\":false,\"html_url\":"
      "\"https://github.com/fanenr/gchat/releases/tag/v" GCHAT_VERSION "\"}";
  check_updates_url (url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_UP_TO_DATE);
  g_assert_null (app->update.available);
  saved_time = config_get ("last_update_check");
  g_assert_nonnull (saved_time);
  g_clear_pointer (&saved_time, g_free);

  /* 404 is treated as no releases yet and records last_update_check. */
  g_assert_true (config_set ("last_update_check", NULL));
  state.status = SOUP_STATUS_NOT_FOUND;
  state.body = "{\"message\":\"Not Found\"}";
  check_updates_url (url, FALSE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_NO_RELEASES);
  saved_time = config_get ("last_update_check");
  g_assert_nonnull (saved_time);
  g_clear_pointer (&saved_time, g_free);

  /* Replacing a slow request ignores the stale callback once released. */
  state.status = SOUP_STATUS_OK;
  state.body =
      "{\"tag_name\":\"v99.0.0\",\"draft\":false,\"prerelease\":false,"
      "\"html_url\":\"https://github.com/fanenr/gchat/releases/tag/v99.0.0\"}";
  check_updates_url (slow_url, FALSE);
  while (state.paused_slow == NULL)
    g_main_context_iteration (NULL, TRUE);
  GCancellable *stale_cancel = app->update.cancel;
  g_object_add_weak_pointer (G_OBJECT (stale_cancel),
                             (gpointer *) &stale_cancel);
  check_updates_url (url, FALSE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  soup_server_message_unpause (state.paused_slow);
  g_clear_object (&state.paused_slow);
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (stale_cancel != NULL && g_get_monotonic_time () < deadline)
    g_main_context_iteration (NULL, TRUE);
  g_assert_null (stale_cancel);
  g_assert_false (state.saw_auth);
  g_assert_cmpint (app->update.status, ==, UPDATE_AVAILABLE);
  g_assert_nonnull (app->update.available);
  g_assert_cmpstr (app->update.available->version, ==, "99.0.0");

  /* A later failure keeps the already-discovered update intact. */
  state.status = SOUP_STATUS_FORBIDDEN;
  state.body = "{}";
  check_updates_url (url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_AVAILABLE);
  g_assert_nonnull (app->update.available);

  /* Disabling automatic checks prevents scheduling the startup timer. */
  g_clear_pointer (&app->update.available, update_info_free);
  app->update.status = UPDATE_IDLE;
  g_assert_true (config_set ("last_update_check", NULL));
  app->check_updates = FALSE;
  schedule_update_check ();
  g_assert_cmpuint (app->update.timer, ==, 0);
  app->check_updates = TRUE;
  schedule_update_check ();
  g_assert_cmpuint (app->update.timer, !=, 0);
  cancel_update_check ();
  g_assert_cmpuint (app->update.timer, ==, 0);

  soup_server_disconnect (server);
  g_assert_true (config_set ("last_update_check", NULL));
  teardown ();
}

static void
malformed_stream (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  begin_reply (FALSE);
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"A\"}}]}\n\n"
      "data: {invalid\n\n"
      "data: {\"choices\":[{\"delta\":{\"content\":\"C\"}}]}\n\n"
      "data: [DONE]\n\n");
  g_autoptr (Chat) saved = reload_first_chat ();
  Message *reply = g_ptr_array_index (saved->messages, 2);
  g_assert_cmpstr (reply->content, ==, "A");
  g_assert_true (reply->interrupted);
  g_assert_false (reply->truncated);
  begin_reply (FALSE);
  run_sse_stream ("data: not json\n\ndata: [DONE]\n\n");
  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  g_assert_nonnull (app->retry_toast);
  teardown ();
}

static void
model_calibration_reset (void)
{
  if (!setup_ui ())
    return;
  Message *reply = g_ptr_array_index (app->chat->messages, 1);
  reply->server_tool_calls = g_strdup ("[{}]");
  reply->reasoning = g_strdup ("private reasoning");
  app->chat->usage_model = g_strdup (app->model);
  app->chat->estimated_tokens = 1000;
  app->chat->prompt_tokens = 1500;
  on_model_choice (NULL, "deepseek-flash");
  g_assert_cmpint (calibrated_prompt (1000), ==, 1500);
  on_model_choice (NULL, "deepseek-v4-pro");
  on_model_choice (NULL, "deepseek-flash");
  g_assert_cmpint (calibrated_prompt (1000), ==, 1000);
  g_assert_cmpuint (app->chat->extension_start, ==, 2);
  gsize len;
  g_autofree gchar *body = request_body (2, NULL, FALSE, &len, NULL);
  g_assert_nonnull (strstr (body, "answer one"));
  g_assert_null (strstr (body, "server_tool_calls"));
  g_assert_null (strstr (body, "private reasoning"));
  g_assert_nonnull (reply->server_tool_calls);
  g_assert_nonnull (reply->reasoning);
  teardown ();
}

static void
send_save_failure (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  render_chat ();
  GtkTextView *view = GTK_TEXT_VIEW (app->input);
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (view), "draft", -1);
  app->api_key = g_strdup ("test-key");
  g_free (app->chat->title);
  app->chat->title = g_strdup ("");
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=ON", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*");
  send_message ();
  g_test_assert_expected_messages ();
  g_assert_false (request_busy ());
  g_assert_cmpuint (app->chat->messages->len, ==, 4);
  g_assert_cmpstr (app->chat->title, ==, "");
  g_assert_cmpstr (app->chat->draft, ==, "draft");
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=OFF", NULL, NULL,
                                 NULL), ==, SQLITE_OK);

  GtkWidget *tail = last_message_bubble (app->messages);
  on_edit_message (NULL, gtk_widget_get_prev_sibling (tail));
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (view), "revision", -1);
  g_assert_true (save_session ());
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=ON", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*");
  send_message ();
  g_test_assert_expected_messages ();
  g_assert_false (request_busy ());
  g_assert_cmpuint (app->chat->messages->len, ==, 4);
  g_assert_cmpuint (app->chat->edit_from, ==, 2);
  g_assert_cmpstr (app->chat->edit_text, ==, "revision");
  g_assert_cmpstr (app->chat->draft, ==, "draft");
  g_autoptr (Message) extra = new_user_message ("revision");
  ContextPrefix prefix = { "new summary", 2 };
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot save*");
  g_assert_false (commit_turn (extra, prefix));
  g_test_assert_expected_messages ();
  g_assert_null (app->chat->summary);
  g_assert_cmpint (sqlite3_exec (app->db, "PRAGMA query_only=OFF", NULL, NULL,
                                 NULL), ==, SQLITE_OK);
  g_assert_true (commit_turn (extra, prefix));
  g_autoptr (Chat) saved = reload_first_chat ();
  g_assert_cmpuint (saved->messages->len, ==, 3);
  g_assert_cmpuint (saved->summary_position, ==, 2);
  g_assert_cmpstr (saved->draft, ==, "draft");
  teardown ();
}

static void
sse_stream_error_event (gconstpointer data)
{
  if (!setup_ui ())
    return;
  gboolean with_partial = GPOINTER_TO_INT (data) != 0;
  begin_reply (FALSE);

  const gchar *events = with_partial
      ? "data: {\"choices\":[{\"delta\":{\"content\":\"partial text\"}}]}\n\n"
        "data: {\"error\":{\"message\":\"upstream overload\"}}\n\n"
        "data: [DONE]\n\n"
      : "data: {\"error\":{\"message\":\"rate limited\"}}\n\n"
        "data: [DONE]\n\n";
  run_sse_stream (events);

  if (with_partial)
    {
      g_assert_cmpuint (app->chat->messages->len, ==, 3);
      const Message *reply = g_ptr_array_index (app->chat->messages, 2);
      g_assert_cmpstr (reply->content, ==, "partial text");
      g_assert_true (widget_contains_label (app->toasts, "upstream overload"));
    }
  else
    {
      g_assert_cmpuint (app->chat->messages->len, ==, 2);
      g_assert_nonnull (app->retry_toast);
      g_assert_true (widget_contains_label (app->toasts, "rate limited"));
      g_assert_false (
          widget_contains_label (app->toasts, "No response received"));
    }
  teardown ();
}

typedef struct
{
  gboolean  done;
  GBytes   *bytes;
  GError   *error;
} BoundedTestResult;

static void
bounded_test_cb (GObject      *source,
                 GAsyncResult *result,
                 gpointer      data)
{
  BoundedTestResult *out = data;
  out->bytes = read_stream_bounded_finish (G_INPUT_STREAM (source), result,
                                           &out->error);
  out->done = TRUE;
}

static void
bounded_stream_read_limit (void)
{
  /* Exact-limit payload succeeds. */
  gsize exact_len = 64 * 1024;
  g_autofree gchar *exact_buf = g_malloc (exact_len);
  memset (exact_buf, 'a', exact_len);
  g_autoptr (GInputStream) exact_stream =
      g_memory_input_stream_new_from_data (exact_buf, (gssize) exact_len, NULL);
  BoundedTestResult ok = { 0 };
  read_stream_bounded_async (exact_stream, exact_len, NULL, bounded_test_cb,
                             &ok);
  while (!ok.done)
    g_main_context_iteration (NULL, TRUE);
  g_assert_no_error (ok.error);
  g_assert_nonnull (ok.bytes);
  g_assert_cmpuint (g_bytes_get_size (ok.bytes), ==, exact_len);
  g_clear_pointer (&ok.bytes, g_bytes_unref);

  /* Oversized payload aborts as soon as it crosses the limit without draining
     the full stream into memory. */
  gsize over_len = 256 * 1024;
  g_autofree gchar *over_buf = g_malloc (over_len);
  memset (over_buf, 'b', over_len);
  g_autoptr (GInputStream) over_stream =
      g_memory_input_stream_new_from_data (over_buf, (gssize) over_len, NULL);
  BoundedTestResult fail = { 0 };
  read_stream_bounded_async (over_stream, exact_len, NULL, bounded_test_cb,
                             &fail);
  while (!fail.done)
    g_main_context_iteration (NULL, TRUE);
  g_assert_null (fail.bytes);
  g_assert_error (fail.error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE);
  g_assert_cmpint (g_seekable_tell (G_SEEKABLE (over_stream)), <=,
                   (goffset) (exact_len + 1));
  g_clear_error (&fail.error);
}

int
main (int    argc,
      char **argv)
{
  g_autoptr (GError) error = NULL;
  test_dir = g_dir_make_tmp ("gchat-app-test-XXXXXX", &error);
  g_assert_no_error (error);
  g_unsetenv ("FLATPAK_ID");
  g_setenv ("XDG_DATA_HOME", test_dir, TRUE);
  g_setenv ("XDG_CONFIG_HOME", test_dir, TRUE);
  g_test_init (&argc, &argv, NULL);
  i18n_init (NULL);
  gtk_disable_setlocale ();
  have_display = gtk_init_check ();
  if (have_display)
    {
      adw_init ();
      load_css ();
    }
  g_test_add_func ("/app/sse-parse", sse_parser);
  g_test_add_data_func ("/app/sse-stream/multiline", GINT_TO_POINTER (0),
                        sse_stream);
  g_test_add_data_func ("/app/sse-stream/incomplete", GINT_TO_POINTER (1),
                        sse_stream);
  g_test_add_func ("/app/sse-stream/cancel-pending", sse_cancel_pending);
  g_test_add_func ("/app/sse-stream/stale-after-close",
                   stale_stream_after_close);
  g_test_add_func ("/app/stream/frame-batch", stream_frame_batch);
  g_test_add_func ("/app/stream/pacing", stream_pacing);
  g_test_add_func ("/app/reasoning-lifecycle", reasoning_lifecycle);
  g_test_add_func ("/app/web/stream", web_stream);
  g_test_add_func ("/app/web/stop", web_stop);
  g_test_add_func ("/app/title-generation", title_generation);
  g_test_add_func ("/app/provider-routing", provider_routing);
  g_test_add_func ("/app/payload-filters-reasoning", payload_filters_reasoning);
  g_test_add_func ("/app/context/payload", context_payload);
  g_test_add_func ("/app/context/compression-rules", compression_rules);
  g_test_add_func ("/app/context/retention", compression_retention);
  g_test_add_func ("/app/context/summary-response", summary_response);
  g_test_add_func ("/app/latest-reminder", latest_reminder_payload);
  g_test_add_func ("/app/image-payload", image_payload);
  g_test_add_func ("/app/image-encoding-failure", image_encoding_failure);
  g_test_add_func ("/app/stop-preparation-for-close",
                   stop_preparation_for_close);
  g_test_add_func ("/app/image-payload-limits", image_payload_limits);
  g_test_add_func ("/app/image-import", image_import);
  g_test_add_func ("/app/draft-isolation", draft_isolation);
  g_test_add_func ("/app/quit-save-failure", quit_save_failure);
  g_test_add_func ("/app/edit-and-fork", edit_and_fork);
  g_test_add_func ("/app/history-search", history_search);
  g_test_add_func ("/app/proxy/routes", proxy_routes);
#ifdef __APPLE__
  g_test_add_func ("/app/proxy/inline-pac", proxy_inline_pac);
#endif
  g_test_add_func ("/app/proxy/connections", proxy_connections);
  g_test_add_func ("/app/config-and-font-helpers", config_and_font_helpers);
  g_test_add_func ("/app/usage/parse-and-format", usage_parse_and_format);
  g_test_add_func ("/app/usage/stream-and-clear", usage_stream_and_clear);
  g_test_add_func ("/app/usage/lock-retry", usage_lock_retry);
  g_test_add_func ("/app/search-during-save", search_during_save);
  g_test_add_func ("/app/windowed-and-lru", windowed_and_lru);
  g_test_add_func ("/app/nav-jump-and-load-failure", nav_jump_and_load_failure);
  g_test_add_func ("/app/flush-stream-ui-consistency",
                   flush_stream_keeps_ui_consistent);
  g_test_add_func ("/app/regenerate-preserves-reply",
                   regenerate_preserves_reply);
  g_test_add_func ("/app/regenerate-after-deleted-user-prompt",
                   regenerate_after_deleted_user_prompt);
  g_test_add_func ("/app/stale-retry-toast-ignored", stale_retry_toast_ignored);
  g_test_add_func ("/app/balance/key-change-cancels-stale-fetch",
                   balance_key_change_cancels_stale_fetch);
  g_test_add_func ("/app/update/version-compare", update_version_compare);
  g_test_add_func ("/app/update/parse-release", update_parse_release_cases);
  g_test_add_func ("/app/update/check-due", update_check_throttle);
  g_test_add_func ("/app/update/http-behavior", update_http_behavior);
  g_test_add_func ("/app/sse-stream/malformed", malformed_stream);
  g_test_add_func ("/app/model-calibration-reset", model_calibration_reset);
  g_test_add_func ("/app/send-save-failure", send_save_failure);
  g_test_add_data_func ("/app/sse-stream/error-empty", GINT_TO_POINTER (0),
                        sse_stream_error_event);
  g_test_add_data_func ("/app/sse-stream/error-partial", GINT_TO_POINTER (1),
                        sse_stream_error_event);
  g_test_add_func ("/app/bounded-stream-read-limit", bounded_stream_read_limit);
  g_test_add_func ("/app/send-no-empty-placeholder", send_no_empty_placeholder);
  g_test_add_func ("/app/stream/length-truncation", stream_length_truncation);
  g_test_add_func ("/app/image-filter-matches-loaders",
                   image_filter_matches_loaders);
  g_test_add_func ("/app/image-caches-lru", image_caches_lru);
  g_test_add_func ("/app/corrupt-startup", corrupt_startup);
  g_test_add_func ("/app/locked-startup", locked_startup);
  int status = g_test_run ();
  g_autofree gchar *lock =
      g_build_filename (test_dir, "gchat", "session.db.lock", NULL);
  g_unlink (lock);
  g_autofree gchar *dir = g_build_filename (test_dir, "gchat", NULL);
  g_rmdir (dir);
  g_rmdir (test_dir);
  g_free (test_dir);
  return status;
}
