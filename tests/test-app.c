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
stream_smooth_scroll (void)
{
  if (!setup_ui ())
    return;

  gtk_adjustment_configure (app->scroll.chat.adj, 100.0, 0.0, 400.0, 10.0,
                            100.0, 200.0);
  app->scroll.chat.follow = TRUE;
  app->scroll.chat.smooth_time = 1000000;

  /* Exponential damping eases toward the bottom (upper - page_size = 200). */
  g_assert_true (stick_smooth_step (&app->scroll.chat, 1016667));
  gdouble mid = gtk_adjustment_get_value (app->scroll.chat.adj);
  g_assert_cmpfloat (mid, >, 100.0);
  g_assert_cmpfloat (mid, <, 200.0);
  g_assert_true (app->scroll.chat.follow);

  /* Keep stepping until it snaps cleanly to the bottom. */
  gint64 now = 1016667;
  gboolean more = TRUE;
  for (guint i = 0; i < 60 && more; i++)
    {
      now += 16667;
      more = stick_smooth_step (&app->scroll.chat, now);
    }
  g_assert_false (more);
  g_assert_cmpfloat_with_epsilon (
      gtk_adjustment_get_value (app->scroll.chat.adj), 200.0, 1e-6);

  /* Streaming auto-follow must not reveal a faded scrollbar. */
  app->request.phase = REQUEST_STREAMING;
  gtk_widget_add_css_class (app->chat_bar, "faded");
  gtk_adjustment_set_upper (app->scroll.chat.adj, 500.0);
  g_assert_true (gtk_widget_has_css_class (app->chat_bar, "faded"));

  /* A user scroll immediately cancels follow and reveals the scrollbar. */
  gtk_adjustment_set_value (app->scroll.chat.adj, 150.0);
  g_assert_false (app->scroll.chat.follow);
  g_assert_false (gtk_widget_has_css_class (app->chat_bar, "faded"));
  app->request.phase = REQUEST_IDLE;
  teardown ();
}

static void
stream_append_preserves_history (void)
{
  if (!setup_ui ())
    return;
  render_chat ();

  GtkWidget *first = gtk_widget_get_first_child (app->messages);
  GtkWidget *second = gtk_widget_get_next_sibling (first);
  g_assert_nonnull (first);
  g_assert_nonnull (second);

  g_autoptr (Message) extra = message_new (MESSAGE_ROLE_USER,
                                           "follow-up question");
  g_assert_true (commit_turn (extra, (ContextPrefix){ 0 }));
  prepare_reply_ui (app->chat->messages->len, FALSE);
  request_begin (REQUEST_STREAMING);

  /* Existing bubbles must remain the exact same widgets without rebuilding. */
  g_assert_true (gtk_widget_get_first_child (app->messages) == first);
  g_assert_true (gtk_widget_get_next_sibling (first) == second);
  GtkWidget *third = gtk_widget_get_next_sibling (second);
  g_assert_nonnull (third);
  g_assert_cmpuint (bubble_index (third), ==, 2);
  g_assert_true (gtk_widget_get_next_sibling (third) == app->reply.bubble);

  /* The prior assistant bubble must no longer have a regenerate button. */
  g_assert_null (bubble_state (second)->regenerate);

  drop_reply ();
  teardown ();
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
assert_web_citations (GtkWidget *body)
{
  GtkWidget *root = gtk_widget_get_last_child (body);
  g_assert_true (GTK_IS_BOX (root));
  g_assert_true (gtk_widget_has_css_class (root, "citations-box"));

  GtkWidget *toggle = gtk_widget_get_first_child (root);
  GtkWidget *revealer = gtk_widget_get_last_child (root);
  g_assert_true (GTK_IS_BUTTON (toggle));
  g_assert_true (GTK_IS_REVEALER (revealer));
  g_assert_false (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));

  GtkWidget *header = gtk_button_get_child (GTK_BUTTON (toggle));
  GtkWidget *title = gtk_widget_get_first_child (header);
  g_autofree gchar *expected_title = g_strdup_printf (_ ("Sources (%u)"), 2u);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (title)), ==, expected_title);

  /* Clicking the disclosure header expands and collapses the source list. */
  g_signal_emit_by_name (toggle, "clicked");
  g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));

  GtkWidget *content = gtk_revealer_get_child (GTK_REVEALER (revealer));
  GtkWidget *list = gtk_widget_get_last_child (content);
  GtkWidget *first = gtk_widget_get_first_child (list);
  GtkWidget *second = gtk_widget_get_next_sibling (first);
  g_assert_true (GTK_IS_LABEL (first));
  g_assert_true (GTK_IS_LABEL (second));
  g_assert_null (gtk_widget_get_next_sibling (second));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (first)), ==,
                   "A < B & C example.com");
  g_assert_nonnull (strstr (gtk_label_get_label (GTK_LABEL (first)),
                            "href=\"https://example.com/?a=1&amp;b=2\""));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (second)), ==,
                   "http://example.org/");
  g_assert_nonnull (strstr (gtk_label_get_label (GTK_LABEL (second)),
                            "href=\"http://example.org/\""));

  g_signal_emit_by_name (toggle, "clicked");
  g_assert_false (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));
}

static void
web_stream (void)
{
  if (!setup_ui ())
    return;
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle), TRUE);
  begin_reply (FALSE);
  g_assert_false (gtk_widget_get_sensitive (app->web_toggle));
  GtkWidget *body_widget = app->reply.body;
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
  g_assert_true (request_busy ());
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching the web…"));
  while (request_busy () && app->reply.web_reads == 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (request_busy ());
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Reading links…"));
  while (request_busy () && app->reply.web_reads > 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (request_busy ());
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching the web…"));
  while (request_busy () && app->reply.answer->len == 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (request_busy ());
  g_assert_null (app->reply.msg->server_tool_calls);
  while (request_busy ())
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (app->reply.web_searches, ==, 0);
  g_assert_cmpuint (app->reply.web_reads, ==, 0);
  assert_web_citations (body_widget);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle), FALSE);
  add_message ("user", "What did the link say?");
  gsize len;
  g_autoptr (GError) error = NULL;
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

static gint fake_fail_once;
static gint fake_auto_fail_once;

static GdkPixbuf *
fake_image_loader (const gchar  *url,
                   GCancellable *cancel G_GNUC_UNUSED)
{
  if (g_strcmp0 (url, "https://127.0.0.1:1/a.png") == 0)
    {
      if (g_atomic_int_compare_and_exchange (&fake_fail_once, 1, 0))
        return NULL;
      return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 320, 240);
    }
  if (g_strcmp0 (url, "https://127.0.0.1:1/b.png") == 0)
    return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 180, 320);
  if (g_strcmp0 (url, "https://127.0.0.1:1/auto.png") == 0)
    {
      if (g_atomic_int_compare_and_exchange (&fake_auto_fail_once, 1, 0))
        return NULL;
      return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 320, 240);
    }
  return NULL;
}

static gboolean
wait_timed_out (gpointer data)
{
  gboolean *timed_out = data;
  *timed_out = TRUE;
  g_main_context_wakeup (NULL);
  return G_SOURCE_REMOVE;
}

static void
wait_for_thumb (GtkWidget *thumb,
                GType      expected_type,
                gboolean   require_sensitive)
{
  gboolean timed_out = FALSE;
  guint timeout = g_timeout_add (2000, wait_timed_out, &timed_out);
  while (!timed_out)
    {
      GtkWidget *child = gtk_widget_get_first_child (thumb);
      if (child != NULL &&
          G_TYPE_CHECK_INSTANCE_TYPE (child, expected_type) &&
          (!require_sensitive || gtk_widget_get_sensitive (child)))
        {
          g_source_remove (timeout);
          return;
        }
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_not_reached ();
}

static void
assert_thumb_size_fixed (GtkWidget *thumb)
{
  gint min_w, nat_w, min_h, nat_h;
  gtk_widget_measure (thumb, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w,
                      NULL, NULL);
  gtk_widget_measure (thumb, GTK_ORIENTATION_VERTICAL, -1, &min_h, &nat_h, NULL,
                      NULL);
  g_assert_cmpint (min_w, ==, 120);
  g_assert_cmpint (nat_w, ==, 120);
  g_assert_cmpint (min_h, ==, 96);
  g_assert_cmpint (nat_h, ==, 96);
}

static void
web_image_search (void)
{
  if (!setup_ui ())
    return;
  g_atomic_int_set (&fake_fail_once, 1);
  g_atomic_int_set (&fake_auto_fail_once, 1);
  md_set_image_loader (fake_image_loader);
  md_set_auto_load_images (FALSE);
  begin_reply (FALSE);
  GtkWidget *body = app->reply.body;
  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"image_search\","
      "\"action\":{\"type\":\"search\",\"queries\":[]}}}}]}");
  g_assert_cmpuint (app->reply.web_image_searches, ==, 1);
  g_assert_cmpuint (app->reply.web_searches, ==, 0);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching by image…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"search\","
      "\"action\":{\"type\":\"search\",\"queries\":[\"cat\"]}}}}]}");
  g_assert_cmpuint (app->reply.web_searches, ==, 1);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching by image…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"deep_search\","
      "\"action\":{\"type\":\"open_page\","
      "\"url\":\"https://example.com\"}}}}]}");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Reading links…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"deep_search\","
      "\"status\":\"completed\",\"action\":{\"type\":\"open_page\","
      "\"url\":\"https://example.com\"}}}}]}");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching by image…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"image_search\","
      "\"status\":\"completed\","
      "\"action\":{\"type\":\"search\",\"queries\":[]}}}}]}");
  g_assert_cmpuint (app->reply.web_image_searches, ==, 0);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching the web…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\",\"kind\":\"search\","
      "\"status\":\"completed\","
      "\"action\":{\"type\":\"search\",\"queries\":[\"cat\"]}}}}]}");
  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_started\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"kind\":\"deep_image_search\","
      "\"action\":{\"type\":\"search\",\"queries\":[]}}}}]}");
  g_assert_cmpuint (app->reply.web_image_searches, ==, 1);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->reply.label)), ==,
                   _ ("Searching by image…"));

  process_sse_event (
      "{\"choices\":[{\"server_tool_event\":{\"type\":\"call_completed\","
      "\"call\":{\"type\":\"deepseek_web_search\","
      "\"kind\":\"deep_image_search\",\"status\":\"completed\","
      "\"action\":{\"type\":\"search\",\"queries\":[]}}}}]}");
  g_assert_cmpuint (app->reply.web_image_searches, ==, 0);

  process_sse_event (
      "{\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{"
      "\"content\":\"Done\",\"server_tool_calls\":["
      "{\"index\":0,\"calls\":["
      "{\"kind\":\"search\",\"type\":\"deepseek_web_search\",\"sources\":["
      "{\"url\":\"https://ignored.example/\",\"title\":\"Ignored\"}]},"
      "{\"kind\":\"image_search\",\"type\":\"deepseek_web_search\","
      "\"sources\":["
      "{\"url\":\"https://example.com/a?x=1&y=2\",\"title\":\"A < B\","
      "\"site_name\":\"Example Site\","
      "\"image_url\":\"https://127.0.0.1:1/a.png\"},"
      "{\"url\":\"https://example.com/a?x=1&y=2\",\"title\":\"Dup\","
      "\"image_url\":\"https://127.0.0.1:1/a.png\"},"
      "{\"url\":\"https://example.com/a?x=1&y=2\",\"title\":\"Second\","
      "\"image_url\":\"https://127.0.0.1:1/b.png\"},"
      "{\"url\":\"http://example.org/page\","
      "\"image_url\":\"http://example.org/bad.png\"},"
      "{\"url\":\"file:///tmp/bad\","
      "\"image_url\":\"https://127.0.0.1:1/only-img.png\"},"
      "{\"url\":\"file:///tmp/bad\"}]}]},"
      "{\"index\":1,\"calls\":["
      "{\"kind\":\"deep_image_search\",\"type\":\"deepseek_web_search\","
      "\"sources\":[{\"url\":\"https://example.net/deep\","
      "\"title\":\"Deep\"}]}]}]}}]}");
  end_stream ();

  GtkWidget *root = gtk_widget_get_last_child (body);
  g_assert_true (GTK_IS_BOX (root));
  g_assert_true (gtk_widget_has_css_class (root, "citations-box"));
  GtkWidget *toggle = gtk_widget_get_first_child (root);
  GtkWidget *revealer = gtk_widget_get_last_child (root);
  GtkWidget *header = gtk_button_get_child (GTK_BUTTON (toggle));
  GtkWidget *title = gtk_widget_get_first_child (header);
  g_autofree gchar *expected = g_strdup_printf (_ ("Image results (%u)"), 5u);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (title)), ==, expected);
  GtkWidget *grid = gtk_revealer_get_child (GTK_REVEALER (revealer));
  g_assert_true (GTK_IS_FLOW_BOX (grid));
  g_assert_true (gtk_flow_box_get_homogeneous (GTK_FLOW_BOX (grid)));
  g_assert_cmpint (gtk_widget_get_halign (grid), ==, GTK_ALIGN_FILL);
  g_assert_null (gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 0));

  g_signal_emit_by_name (toggle, "clicked");
  g_assert_true (gtk_revealer_get_reveal_child (GTK_REVEALER (revealer)));
  GtkFlowBoxChild *c0 =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 0);
  GtkFlowBoxChild *c1 =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 1);
  GtkFlowBoxChild *c2 =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 2);
  GtkFlowBoxChild *c3 =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 3);
  GtkFlowBoxChild *c4 =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 4);
  g_assert_nonnull (c4);
  g_assert_null (gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 5));

  GtkWidget *card0 = gtk_flow_box_child_get_child (c0);
  GtkWidget *thumb0 = gtk_widget_get_first_child (card0);
  GtkWidget *foot0 = gtk_widget_get_next_sibling (thumb0);
  g_assert_cmpstr (
      gtk_widget_get_tooltip_text (gtk_widget_get_first_child (thumb0)), ==,
      "https://127.0.0.1:1/a.png");
  g_assert_true (GTK_IS_BUTTON (foot0));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (foot0), ==,
                   "https://example.com/a?x=1&y=2");
  GtkWidget *meta0 = gtk_button_get_child (GTK_BUTTON (foot0));
  GtkWidget *t0 = gtk_widget_get_first_child (meta0);
  GtkWidget *s0 = gtk_widget_get_next_sibling (t0);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (t0)), ==, "A < B");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (s0)), ==, "Example Site");

  GtkWidget *card1 = gtk_flow_box_child_get_child (c1);
  GtkWidget *thumb1 = gtk_widget_get_first_child (card1);
  g_assert_cmpstr (
      gtk_widget_get_tooltip_text (gtk_widget_get_first_child (thumb1)), ==,
      "https://127.0.0.1:1/b.png");

  GtkWidget *card2 = gtk_flow_box_child_get_child (c2);
  GtkWidget *thumb2 = gtk_widget_get_first_child (card2);
  g_assert_true (GTK_IS_IMAGE (gtk_widget_get_first_child (thumb2)));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (thumb2), ==,
                   _ ("Image preview unavailable"));
  GtkWidget *foot2 = gtk_widget_get_next_sibling (thumb2);
  GtkWidget *t2 = gtk_widget_get_first_child (
      gtk_button_get_child (GTK_BUTTON (foot2)));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (t2)), ==,
                   "http://example.org/page");

  GtkWidget *card3 = gtk_flow_box_child_get_child (c3);
  GtkWidget *thumb3 = gtk_widget_get_first_child (card3);
  g_assert_null (gtk_widget_get_next_sibling (thumb3));
  g_assert_cmpstr (
      gtk_widget_get_tooltip_text (gtk_widget_get_first_child (thumb3)), ==,
      "https://127.0.0.1:1/only-img.png");

  GtkWidget *card4 = gtk_flow_box_child_get_child (c4);
  GtkWidget *thumb4 = gtk_widget_get_first_child (card4);
  g_assert_true (GTK_IS_IMAGE (gtk_widget_get_first_child (thumb4)));
  g_assert_null (gtk_widget_get_tooltip_text (thumb4));
  GtkWidget *foot4 = gtk_widget_get_next_sibling (thumb4);
  GtkWidget *meta4 = gtk_button_get_child (GTK_BUTTON (foot4));
  g_assert_cmpstr (
      gtk_label_get_text (GTK_LABEL (gtk_widget_get_first_child (meta4))), ==,
      "Deep");
  g_assert_cmpstr (
      gtk_label_get_text (GTK_LABEL (gtk_widget_get_last_child (meta4))), ==,
      "example.net");

  g_signal_emit_by_name (toggle, "clicked");
  g_signal_emit_by_name (toggle, "clicked");
  g_assert_null (gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (grid), 5));

  /* Manual load failure keeps a retry button; 320x240 and portrait images do
     not change thumb or card measurements. */
  gint card0_min_w, card0_nat_w, card0_min_h, card0_nat_h;
  gint card1_min_w, card1_nat_w, card1_min_h, card1_nat_h;
  gtk_widget_measure (card0, GTK_ORIENTATION_HORIZONTAL, -1, &card0_min_w,
                      &card0_nat_w, NULL, NULL);
  gtk_widget_measure (card0, GTK_ORIENTATION_VERTICAL, -1, &card0_min_h,
                      &card0_nat_h, NULL, NULL);
  gtk_widget_measure (card1, GTK_ORIENTATION_HORIZONTAL, -1, &card1_min_w,
                      &card1_nat_w, NULL, NULL);
  gtk_widget_measure (card1, GTK_ORIENTATION_VERTICAL, -1, &card1_min_h,
                      &card1_nat_h, NULL, NULL);
  assert_thumb_size_fixed (thumb0);
  assert_thumb_size_fixed (thumb1);

  GtkWidget *btn0 = gtk_widget_get_first_child (thumb0);
  g_signal_emit_by_name (btn0, "clicked");
  wait_for_thumb (thumb0, GTK_TYPE_BUTTON, TRUE);
  btn0 = gtk_widget_get_first_child (thumb0);
  g_assert_true (GTK_IS_BUTTON (btn0));
  g_assert_true (gtk_widget_get_sensitive (btn0));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (btn0), ==,
                   _ ("Image unavailable"));

  g_signal_emit_by_name (btn0, "clicked");
  wait_for_thumb (thumb0, GTK_TYPE_PICTURE, FALSE);
  GtkWidget *pic0 = gtk_widget_get_first_child (thumb0);
  g_assert_cmpint (gtk_picture_get_content_fit (GTK_PICTURE (pic0)), ==,
                   GTK_CONTENT_FIT_SCALE_DOWN);
  assert_thumb_size_fixed (thumb0);
  gint after_min_w, after_nat_w, after_min_h, after_nat_h;
  gtk_widget_measure (card0, GTK_ORIENTATION_HORIZONTAL, -1, &after_min_w,
                      &after_nat_w, NULL, NULL);
  gtk_widget_measure (card0, GTK_ORIENTATION_VERTICAL, -1, &after_min_h,
                      &after_nat_h, NULL, NULL);
  g_assert_cmpint (after_min_w, ==, card0_min_w);
  g_assert_cmpint (after_nat_w, ==, card0_nat_w);
  g_assert_cmpint (after_min_h, ==, card0_min_h);
  g_assert_cmpint (after_nat_h, ==, card0_nat_h);

  g_signal_emit_by_name (gtk_widget_get_first_child (thumb1), "clicked");
  wait_for_thumb (thumb1, GTK_TYPE_PICTURE, FALSE);
  assert_thumb_size_fixed (thumb1);
  gtk_widget_measure (card1, GTK_ORIENTATION_HORIZONTAL, -1, &after_min_w,
                      &after_nat_w, NULL, NULL);
  gtk_widget_measure (card1, GTK_ORIENTATION_VERTICAL, -1, &after_min_h,
                      &after_nat_h, NULL, NULL);
  g_assert_cmpint (after_min_w, ==, card1_min_w);
  g_assert_cmpint (after_nat_w, ==, card1_nat_w);
  g_assert_cmpint (after_min_h, ==, card1_min_h);
  g_assert_cmpint (after_nat_h, ==, card1_nat_h);

  /* Auto-loaded previews stay idle until expanded, offer retry on failure, and
     succeed through the real async loader on retry. */
  md_set_auto_load_images (TRUE);
  add_message ("user", "Another image");
  begin_reply (FALSE);
  GtkWidget *auto_body = app->reply.body;
  process_sse_event (
      "{\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{"
      "\"content\":\"More\",\"server_tool_calls\":["
      "{\"index\":0,\"calls\":[{\"kind\":\"image_search\","
      "\"type\":\"deepseek_web_search\",\"sources\":["
      "{\"image_url\":\"https://127.0.0.1:1/auto.png\"}]}]}]}}]}");
  end_stream ();
  GtkWidget *auto_root = gtk_widget_get_last_child (auto_body);
  GtkWidget *auto_toggle = gtk_widget_get_first_child (auto_root);
  GtkWidget *auto_revealer = gtk_widget_get_last_child (auto_root);
  GtkWidget *auto_grid = gtk_revealer_get_child (GTK_REVEALER (auto_revealer));
  g_assert_null (gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (auto_grid), 0));
  g_signal_emit_by_name (auto_toggle, "clicked");
  GtkFlowBoxChild *auto_child =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (auto_grid), 0);
  GtkWidget *auto_thumb =
      gtk_widget_get_first_child (gtk_flow_box_child_get_child (auto_child));
  g_assert_nonnull (g_object_get_data (G_OBJECT (auto_thumb), "image-cancel"));
  wait_for_thumb (auto_thumb, GTK_TYPE_BUTTON, TRUE);
  GtkWidget *retry_btn = gtk_widget_get_first_child (auto_thumb);
  g_assert_true (GTK_IS_BUTTON (retry_btn));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (retry_btn), ==,
                   _ ("Image unavailable"));
  g_signal_emit_by_name (retry_btn, "clicked");
  wait_for_thumb (auto_thumb, GTK_TYPE_PICTURE, FALSE);
  assert_thumb_size_fixed (auto_thumb);
  md_set_image_loader (NULL);
  md_set_auto_load_images (FALSE);
  teardown ();
}

static void
web_toggle (void)
{
  if (!have_display)
    {
      g_test_skip ("需要 GTK 显示后端");
      return;
    }
  g_assert_true (config_set ("web_enabled", NULL));
  if (!setup_ui ())
    return;
  g_assert_true (gtk_widget_get_visible (app->web_toggle));
  g_assert_false (gtk_toggle_button_get_active (
      GTK_TOGGLE_BUTTON (app->web_toggle)));

  for (guint i = 0; i < 3; i++)
    {
      if (i == 1)
        {
          gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (app->web_toggle),
                                        TRUE);
          g_assert_true (app->web_enabled);
          g_autofree gchar *saved = config_get ("web_enabled");
          g_assert_cmpstr (saved, ==, "true");
        }
      if (i == 2)
        {
          on_model_choice (NULL, "deepseek-v4-pro");
          g_assert_false (gtk_widget_get_visible (app->web_toggle));
        }
      gsize len;
      g_autofree gchar *body = request_body (2, NULL, FALSE, &len, NULL);
      g_autoptr (JsonObject) root = parse_response (body, len);
      g_assert_nonnull (root);
      if (i != 1)
        {
          g_assert_false (json_object_has_member (root, "tools"));
          continue;
        }
      JsonArray *tools = member_array (root, "tools");
      g_assert_nonnull (tools);
      g_assert_cmpuint (json_array_get_length (tools), ==, 2);
      JsonObject *search = json_array_get_object_element (tools, 0);
      JsonObject *read = json_array_get_object_element (tools, 1);
      g_assert_cmpstr (member_string (search, "type"), ==,
                       "deepseek_web_search");
      g_assert_cmpstr (member_string (read, "type"), ==, "deepseek_read_url");
    }
  g_assert_true (config_set ("web_enabled", "false"));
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

  g_autofree gchar *without_title =
      request_body (1, NULL, FALSE, &len, &error);
  g_assert_no_error (error);
  g_clear_pointer (&root, json_object_unref);
  root = parse_response (without_title, len);
  g_assert_false (json_object_has_member (root, "title"));

  begin_reply (FALSE);
  app->reply.request_title = TRUE;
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
context_ui (void)
{
  if (!setup_ui ())
    return;
  g_autofree gchar *small = format_token_count (999);
  g_autofree gchar *thousands = format_token_count (11000);
  g_autofree gchar *rounded = format_token_count (6058);
  g_assert_cmpstr (small, ==, "999");
  g_assert_cmpstr (thousands, ==, "11K");
  g_assert_cmpstr (rounded, ==, "6K");

  g_assert_cmpint (estimate_prompt ((ContextPrefix){ 0 }, 0, NULL), ==, 0);
  on_context_popover_show (NULL, NULL);
  g_assert_false (gtk_widget_get_sensitive (app->compress_button));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (app->compress_button), ==,
                   "Needs more than 2 active turns to compress");
  ContextUsage initial = context_usage (FALSE);
  g_assert_cmpuint (initial.messages, ==, 2);
  g_assert_cmpuint (initial.turns, ==, 1);
  g_assert_cmpint (calibrated_prompt (initial.estimate), ==, initial.estimate);
  GtkTextBuffer *input = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  gtk_text_buffer_set_text (input, " \n  ", -1);
  g_assert_cmpint (context_usage (FALSE).estimate, ==, initial.estimate);
  gtk_text_buffer_set_text (input, "A longer draft in the input", -1);
  ContextUsage draft = context_usage (FALSE);
  ContextUsage cached_draft = context_usage (TRUE);
  g_assert_cmpint (cached_draft.estimate, ==, draft.estimate);
  g_assert_cmpuint (cached_draft.messages, ==, draft.messages);
  g_assert_cmpuint (cached_draft.turns, ==, draft.turns);
  g_assert_cmpint (draft.estimate, >, initial.estimate);
  g_assert_cmpfloat (app->context_fraction, ==,
                     (gdouble) draft.estimate / CONTEXT_DEFAULT_THRESHOLD);
  app->chat->draft_images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (app->chat->draft_images, g_strdup ("test-image"));
  refresh_context ();
  ContextUsage with_image = context_usage (FALSE);
  g_assert_cmpint (with_image.estimate, ==, draft.estimate + 1024);
  g_assert_cmpfloat (app->context_fraction, ==,
                     (gdouble) with_image.estimate /
                         CONTEXT_DEFAULT_THRESHOLD);
  g_clear_pointer (&app->chat->draft_images, g_ptr_array_unref);

  app->chat->usage_model = g_strdup (app->model);
  app->chat->prompt_tokens = 500;
  app->chat->estimated_tokens = draft.estimate;
  ContextUsage calibrated = context_usage (FALSE);
  g_assert_cmpint (calibrated.estimate, ==, 500);
  app->chat->edit_from = 1;
  refresh_context ();
  g_assert_cmpint (calibrated_prompt (100), ==, 100);
  g_assert_cmpuint (context_usage (FALSE).messages, ==, 1);
  g_assert_cmpstr (gtk_widget_get_tooltip_text (app->compress_button), ==,
                   "Finish or cancel editing before compressing");
  app->chat->edit_from = G_MAXUINT;
  g_free (app->model);
  app->model = g_strdup ("deepseek-v4-pro");
  g_assert_cmpint (calibrated_prompt (100), ==, 100);
  g_free (app->model);
  app->model = g_strdup ("deepseek-flash");
  app->context_threshold = 625;
  refresh_context ();
  g_assert_true (gtk_widget_has_css_class (app->context_ring, "warning"));
  g_assert_true (gtk_widget_has_css_class (app->context_progress, "warning"));
  app->context_threshold = 400;
  refresh_context ();
  g_assert_true (gtk_widget_has_css_class (app->context_ring, "danger"));
  g_assert_true (gtk_widget_has_css_class (app->context_progress, "danger"));
  cairo_surface_t *surface = cairo_recording_surface_create (
      CAIRO_CONTENT_COLOR_ALPHA, NULL);
  cairo_t *cr = cairo_create (surface);
  draw_context_ring (GTK_DRAWING_AREA (app->context_ring), cr, 40, 40, NULL);
  gdouble x, y, width, height;
  cairo_recording_surface_ink_extents (surface, &x, &y, &width, &height);
  g_assert_cmpfloat (width, <=, 18);
  g_assert_cmpfloat (height, <=, 18);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  g_assert_cmpfloat (gtk_progress_bar_get_fraction (
                         GTK_PROGRESS_BAR (app->context_progress)),
                     ==, 1);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_percent)), ==,
                   "500/400 (125%)");
  app->chat->prompt_tokens = 11000;
  app->context_threshold = 123000;
  refresh_context ();
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_percent)), ==,
                   "11K/123K (9%)");
  set_summary (app->chat, g_strdup ("Earlier facts"), 2, 2);
  refresh_context ();
  ContextUsage summarized = context_usage (FALSE);
  g_assert_cmpint (calibrated_prompt (100), ==, 100);
  g_assert_cmpuint (summarized.summarized, ==, 2);
  g_assert_cmpuint (summarized.messages, ==, 0);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_summary_info)),
                   ==, "2 messages compressed");
  g_assert_cmpstr (gtk_widget_get_tooltip_text (app->compress_button), ==,
                   "No earlier messages to compress");
  app->auto_compact = TRUE;
  refresh_context ();
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_auto_info)),
                   ==, "On · keep 2 turns");
  on_prompt_clicked (NULL, NULL);
  AdwAlertDialog *editor = ADW_ALERT_DIALOG (
      adw_application_window_get_visible_dialog (
          ADW_APPLICATION_WINDOW (app->window)));
  g_assert_nonnull (editor);
  PromptEditorState *pstate = prompt_editor_state (editor);
  GtkWidget *mode = pstate->mode;
  GtkTextView *view = pstate->view;
  GtkTextBuffer *buffer = pstate->buffer;
  GtkLabel *tokens = pstate->tokens_label;
  g_assert_cmpuint (selected_prompt_mode (editor), ==, PROMPT_INHERIT);
  g_assert_false (gtk_text_view_get_editable (view));
  g_assert_cmpstr (gtk_label_get_text (tokens), ==, "0 tokens");
  GtkWidget *inherit_btn = gtk_widget_get_first_child (mode);
  GtkWidget *custom_btn = gtk_widget_get_next_sibling (inherit_btn);
  GtkWidget *omit_btn = gtk_widget_get_next_sibling (custom_btn);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (custom_btn), TRUE);
  g_assert_cmpuint (selected_prompt_mode (editor), ==, PROMPT_CUSTOM);
  g_assert_true (gtk_text_view_get_editable (view));
  g_assert_false (adw_alert_dialog_get_response_enabled (editor, "save"));
  gtk_text_buffer_set_text (buffer, " \n\t ", -1);
  g_assert_false (adw_alert_dialog_get_response_enabled (editor, "save"));
  g_assert_cmpstr (gtk_label_get_text (tokens), ==, "0 tokens");
  gtk_text_buffer_set_text (buffer, "第一行\n第二行", -1);
  g_assert_true (adw_alert_dialog_get_response_enabled (editor, "save"));
  g_assert_cmpstr (gtk_label_get_text (tokens), ==,
                   "Approximately 11 tokens");
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (omit_btn), TRUE);
  g_assert_cmpuint (selected_prompt_mode (editor), ==, PROMPT_OMIT);
  g_assert_false (gtk_text_view_get_editable (view));
  g_assert_cmpstr (gtk_label_get_text (tokens), ==, "0 tokens");
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (custom_btn), TRUE);
  g_assert_true (gtk_text_view_get_buffer (view) == buffer);
  g_signal_emit_by_name (editor, "response::save", "save");
  g_assert_cmpstr (app->chat->system_prompt, ==, "第一行\n第二行");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_prompt_info)),
                   ==, "Custom prompt");
  adw_dialog_close (ADW_DIALOG (editor));
  on_prompt_clicked (NULL, GINT_TO_POINTER (TRUE));
  editor = ADW_ALERT_DIALOG (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  g_assert_nonnull (editor);
  adw_dialog_close (ADW_DIALOG (editor));

  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwActionRow *prompt_row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "default_prompt_row"));
  refresh_default_prompt_row (prompt_row);
  g_assert_cmpstr (adw_action_row_get_subtitle (prompt_row), ==, "Not set");
  app->default_system_prompt = g_strdup ("默认第一行\n默认第二行");
  refresh_default_prompt_row (prompt_row);
  g_assert_cmpstr (adw_action_row_get_subtitle (prompt_row), ==,
                   "默认第一行 默认第二行");
  g_clear_pointer (&app->default_system_prompt, g_free);
  setup_uint_preference (builder, "context_keep_turns",
                         &app->context_keep_turns);
  AdwSpinRow *row = ADW_SPIN_ROW (
      gtk_builder_get_object (builder, "context_keep_turns"));
  g_assert_cmpfloat (adw_spin_row_get_value (row), ==, 2);
  adw_spin_row_set_value (row, 0);
  g_assert_cmpuint (app->context_keep_turns, ==, 0);
  g_assert_cmpuint (load_context_keep_turns (), ==, 0);
  g_assert_true (config_set ("context_keep_turns", NULL));
  g_clear_object (&builder);
  teardown ();
}

static guint
visible_bubble_actions (GtkWidget *bubble)
{
  GtkWidget *actions = bubble_state (bubble)->actions;
  guint count = 0;
  for (GtkWidget *button = gtk_widget_get_first_child (actions);
       button != NULL; button = gtk_widget_get_next_sibling (button))
    {
      if (gtk_widget_get_visible (button))
        count++;
    }
  return count;
}

static void
allocate_scroller (int width,
                   int height)
{
  gtk_widget_measure (app->scroller, GTK_ORIENTATION_HORIZONTAL, -1,
                      NULL, NULL, NULL, NULL);
  gtk_widget_measure (app->scroller, GTK_ORIENTATION_VERTICAL, width,
                      NULL, NULL, NULL, NULL);
  gtk_widget_allocate (app->scroller, width, height, -1, NULL);
}

static void
allocate_input (int width)
{
  gtk_widget_allocate (app->input_frame, width, INPUT_MIN_HEIGHT, -1, NULL);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
}

static void
input_height_reflow (void)
{
  if (!setup_ui ())
    return;

  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  g_autofree gchar *text = g_strnfill (160, 'x');
  gtk_text_buffer_set_text (buffer, text, -1);
  allocate_input (240);
  int narrow = app->layout.height_request;
  allocate_input (1000);
  g_assert_cmpint (app->layout.height_request, <, narrow);
  allocate_input (240);
  g_assert_cmpint (app->layout.height_request, ==, narrow);

  gtk_text_buffer_set_text (buffer, "a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\nl", -1);
  allocate_input (240);
  g_assert_cmpint (app->layout.height_request, ==, INPUT_MAX_HEIGHT);
  gtk_text_buffer_set_text (buffer, "", -1);
  allocate_input (240);
  g_assert_cmpint (app->layout.height_request, ==, INPUT_MIN_HEIGHT);
  teardown ();
}

static void
context_marker (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "question two");
  add_message ("assistant", "answer two");
  add_message ("user", "question three");
  add_message ("assistant", "answer three");
  render_chat ();

  GtkWidget *first = gtk_widget_get_first_child (app->messages);
  GtkWidget *before = gtk_widget_get_next_sibling (first);
  GtkWidget *after = gtk_widget_get_next_sibling (before);
  GtkWidget *last = last_message_bubble (app->messages);
  g_assert_null (app->summary_marker);
  g_assert_cmpuint (visible_bubble_actions (first), ==, 4);
  g_assert_cmpuint (visible_bubble_actions (last), ==, 4);
  Compression compression = { .turns = 6, .until = 2 };
  allocate_scroller (600, 180);
  g_assert_cmpfloat (stick_bottom (&app->scroll.chat), >, 0);
  gtk_adjustment_set_value (app->scroll.chat.adj, 0);
  app->scroll.chat.follow = FALSE;
  apply_compression (&compression, g_strdup ("Saved facts.\nMore details."));

  GtkWidget *marker = app->summary_marker;
  g_assert_true (GTK_IS_BOX (marker));
  g_assert_cmpuint (app->chat->summary_until, ==, 2);
  g_assert_cmpuint (app->chat->summary_position, ==, 6);
  g_assert_cmpuint (visible_bubble_actions (first), ==, 2);
  g_assert_cmpuint (visible_bubble_actions (last), ==, 2);
  g_assert_true (gtk_widget_get_next_sibling (before) == after);
  g_assert_true (gtk_widget_get_next_sibling (last) == marker);
  g_assert_null (gtk_widget_get_next_sibling (marker));
  g_assert_true (app->scroll.chat.follow);
  allocate_scroller (600, 180);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  gdouble offset = gtk_adjustment_get_value (app->scroll.chat.adj);
  g_assert_cmpfloat (offset, ==, stick_bottom (&app->scroll.chat));
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (marker, content, &bounds));
  g_assert_cmpfloat (bounds.origin.y - offset, >=, 0);
  g_assert_cmpfloat (bounds.origin.y - offset, <,
                     gtk_widget_get_height (viewport));
  g_assert_cmpuint (bubble_index (after), ==, 2);
  GtkListBox *nav = GTK_LIST_BOX (app->message_nav_list);
  GtkListBoxRow *row = gtk_list_box_get_row_at_index (nav, 1);
  g_assert_true (nav_row_state (GTK_WIDGET (row))->bubble == after);
  g_assert_null (gtk_list_box_get_row_at_index (nav, 3));

  on_edit_message (NULL, first);
  g_assert_cmpuint (app->chat->edit_from, ==, G_MAXUINT);
  regenerate ();
  app->chat->edit_from = 0;
  send_message ();
  g_assert_cmpuint (app->chat->edit_from, ==, 0);
  app->chat->edit_from = G_MAXUINT;
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  g_assert_cmpuint (app->chat->messages->len, ==, 6);

  GtkWidget *toggle = gtk_widget_get_first_child (marker);
  g_assert_true (GTK_IS_BUTTON (toggle));
  GtkWidget *header = gtk_button_get_child (GTK_BUTTON (toggle));
  GtkWidget *title = gtk_widget_get_first_child (header);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (title)), ==,
                   "Context compressed · 2 messages");
  GtkWidget *text_view = gtk_widget_get_next_sibling (toggle);
  g_assert_false (gtk_widget_get_visible (text_view));
  g_signal_emit_by_name (toggle, "clicked");
  g_assert_true (gtk_widget_get_visible (text_view));
  GtkTextView *view = GTK_TEXT_VIEW (text_view);
  g_assert_false (gtk_text_view_get_editable (view));
  g_autofree gchar *text = text_buffer_string (gtk_text_view_get_buffer (view));
  g_assert_cmpstr (text, ==, "Saved facts.\nMore details.");
  refresh_message_fonts ();
  g_signal_emit_by_name (toggle, "clicked");
  g_assert_false (gtk_widget_get_visible (text_view));

  add_message ("user", "question four");
  render_chat ();
  marker = app->summary_marker;
  GtkWidget *anchor = gtk_widget_get_prev_sibling (marker);
  g_assert_cmpuint (bubble_index (anchor), ==, 5);
  g_assert_cmpuint (bubble_index (gtk_widget_get_next_sibling (marker)), ==, 6);

  on_delete_message (NULL, anchor);
  g_assert_cmpuint (app->chat->summary_until, ==, 2);
  g_assert_cmpuint (app->chat->summary_position, ==, 6);
  g_assert_true (app->summary_marker == marker);
  g_assert_cmpuint (app->chat->messages->len, ==, 7);

  on_delete_message (NULL, gtk_widget_get_next_sibling (marker));
  g_assert_cmpuint (app->chat->messages->len, ==, 6);
  g_assert_cmpuint (app->chat->summary_position, ==, 6);
  g_assert_true (app->summary_marker ==
                 gtk_widget_get_last_child (app->messages));

  Chat *source = app->chat;
  on_fork_message (NULL, last_message_bubble (app->messages));
  g_assert_true (app->chat != source);
  g_assert_cmpuint (app->chat->summary_position, ==, 6);
  g_assert_cmpuint (source->summary_position, ==, 6);
  teardown ();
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
  if (have_display)
    {
      g_autoptr (GtkWidget) box = g_object_ref_sink (image_widget (id, FALSE));
      g_assert_true (GTK_IS_BOX (box));
      g_autoptr (GtkWidget) pending =
          g_object_ref (gtk_widget_get_first_child (box));
      while (gtk_widget_get_first_child (box) == pending)
        g_main_context_iteration (NULL, TRUE);
      g_assert_true (GTK_IS_PICTURE (gtk_widget_get_first_child (box)));
      g_autoptr (GtkWidget) hit = g_object_ref_sink (image_widget (id, FALSE));
      g_assert_true (GTK_IS_PICTURE (hit));
    }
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
  if (have_display)
    {
      /* Missing and undecodable files share the same thumbnail geometry. */
      g_autoptr (GtkWidget) missing =
          g_object_ref_sink (image_widget (id, TRUE));
      g_assert_true (GTK_IS_IMAGE (missing));
      g_assert_true (g_file_set_contents (path, "invalid", -1, NULL));
      g_autoptr (GtkWidget) failed =
          g_object_ref_sink (image_widget (id, TRUE));
      while (GTK_IS_LABEL (gtk_widget_get_first_child (failed)))
        g_main_context_iteration (NULL, TRUE);
      GtkWidget *icon = gtk_widget_get_first_child (failed);
      g_assert_true (GTK_IS_IMAGE (icon));
      gint width, height;
      gtk_widget_get_size_request (icon, &width, &height);
      g_assert_cmpint (width, ==, ATTACHMENT_THUMB_SIZE);
      g_assert_cmpint (height, ==, ATTACHMENT_THUMB_SIZE);
      g_assert_cmpint (g_unlink (path), ==, 0);
    }
  g_autofree gchar *dir = g_path_get_dirname (path);
  g_rmdir (dir);
  teardown ();
}

static void
message_whitespace (void)
{
  if (!setup_ui ())
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->input));
  g_assert_null (input_message ());
  gtk_text_buffer_set_text (buffer, " \t\n", -1);
  g_assert_null (input_message ());
  const gchar *code = "    indented code  \n\n";
  gtk_text_buffer_set_text (buffer, code, -1);
  g_autofree gchar *text = input_message ();
  g_assert_cmpstr (text, ==, code);
  g_autoptr (Message) user_msg = new_user_message (text);
  commit_turn (user_msg, (ContextPrefix){ 0 });
  const Message *msg = g_ptr_array_index (app->chat->messages, 2);
  g_assert_cmpstr (msg->content, ==, code);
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
new_chat_reuse (void)
{
  if (!setup_ui ())
    return;
  Chat *existing = app->chat;
  rebuild_sidebar ();
  render_chat ();

  on_new_chat ();
  Chat *blank = app->chat;
  g_assert_true (blank != existing);
  g_assert_cmpuint (app->chats->len, ==, 2);

  /* Calling New chat while already on the blank session keeps it in place. */
  on_new_chat ();
  g_assert_true (app->chat == blank);
  g_assert_cmpuint (app->chats->len, ==, 2);

  /* Switching to another session and requesting New chat reuses the existing
     blank session instead of creating a duplicate. */
  blank->created = 1000;
  GtkListBoxRow *existing_row = sidebar_row_for_chat (existing);
  g_assert_nonnull (existing_row);
  on_row_selected (GTK_LIST_BOX (app->sidebar_list), existing_row, NULL);
  g_assert_true (app->chat == existing);

  gtk_editable_set_text (GTK_EDITABLE (app->search), "测试");
  on_new_chat ();
  g_assert_true (app->chat == blank);
  g_assert_cmpuint (app->chats->len, ==, 2);
  g_assert_cmpint (blank->created, >=, existing->created);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (app->search)), ==, "");
  GtkListBoxRow *selected =
      gtk_list_box_get_selected_row (GTK_LIST_BOX (app->sidebar_list));
  g_assert_nonnull (selected);
  g_assert_true (g_object_get_data (G_OBJECT (selected), "chat") == blank);

  /* Customized empty sessions are preserved rather than reused. */
  g_free (blank->title);
  blank->title = g_strdup ("Notes");
  on_new_chat ();
  Chat *pinned_empty = app->chat;
  g_assert_true (pinned_empty != blank);
  g_assert_cmpuint (app->chats->len, ==, 3);

  pinned_empty->pinned = TRUE;
  on_new_chat ();
  Chat *draft_empty = app->chat;
  g_assert_true (draft_empty != pinned_empty);
  g_assert_cmpuint (app->chats->len, ==, 4);

  g_free (draft_empty->draft);
  draft_empty->draft = g_strdup ("draft");
  on_new_chat ();
  Chat *prompt_empty = app->chat;
  g_assert_true (prompt_empty != draft_empty);
  g_assert_cmpuint (app->chats->len, ==, 5);

  prompt_empty->system_prompt = g_strdup ("");
  on_new_chat ();
  Chat *fresh = app->chat;
  g_assert_true (fresh != prompt_empty);
  g_assert_cmpuint (app->chats->len, ==, 6);

  /* Switching away and back reuses only the remaining blank session. */
  existing_row = sidebar_row_for_chat (existing);
  g_assert_nonnull (existing_row);
  on_row_selected (GTK_LIST_BOX (app->sidebar_list), existing_row, NULL);
  g_assert_true (app->chat == existing);
  on_new_chat ();
  g_assert_true (app->chat == fresh);
  g_assert_cmpuint (app->chats->len, ==, 6);
  teardown ();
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

static void
message_navigation_rows (void)
{
  if (!setup_ui ())
    return;

  GtkListBox *list = GTK_LIST_BOX (app->message_nav_list);
  g_autoptr (GtkWidget) placeholder = g_object_ref (app->message_nav_empty);
  g_autoptr (GString) question = g_string_new ("  例子｜导航\n");
  for (guint i = 0; i < 120; i++)
    g_string_append (question, "正文");
  g_string_append (question, "Needle [a.*]");
  add_message ("user", question->str);
  add_message ("assistant", "reply-only term");
  add_message ("user", "");
  render_chat ();

  GtkEditable *search = GTK_EDITABLE (app->message_nav_search);
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (app->message_nav_scroller);
  GtkPolicyType hpolicy = GTK_POLICY_ALWAYS, vpolicy = GTK_POLICY_ALWAYS;
  int list_nat = 0, scroller_nat = 0;
  GtkListBoxRow *first = gtk_list_box_get_row_at_index (list, 0);
  GtkListBoxRow *second = gtk_list_box_get_row_at_index (list, 1);
  GtkListBoxRow *third = gtk_list_box_get_row_at_index (list, 2);
  g_assert_true (gtk_widget_get_visible (app->message_nav));
  g_assert_nonnull (first);
  g_assert_nonnull (second);
  g_assert_nonnull (third);
  g_assert_null (gtk_list_box_get_row_at_index (list, 3));
  g_assert_false (gtk_widget_get_visible (placeholder));
  gtk_scrolled_window_get_policy (scroller, &hpolicy, &vpolicy);
  g_assert_cmpint (vpolicy, ==, GTK_POLICY_AUTOMATIC);
  GtkLabel *label = GTK_LABEL (gtk_list_box_row_get_child (second));
  const gchar *preview = gtk_label_get_text (label);
  g_assert_true (g_utf8_validate (preview, -1, NULL));
  g_assert_true (g_str_has_prefix (preview, "2. 例子｜导航 正文"));
#ifdef __APPLE__
  PangoLayout *layout = gtk_label_get_layout (label);
  g_assert_cmpint (pango_layout_get_unknown_glyphs_count (layout), ==, 0);
#endif
  g_assert_true (g_str_has_suffix (preview, "…"));
  label = GTK_LABEL (gtk_list_box_row_get_child (third));
  g_assert_cmpstr (gtk_label_get_text (label), ==, "3. No text");

  gtk_editable_set_text (search, "needle [a.*]");
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (first)));
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (second)));
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (third)));
  g_assert_false (gtk_widget_get_visible (placeholder));
  gtk_scrolled_window_get_policy (scroller, &hpolicy, &vpolicy);
  g_assert_cmpint (vpolicy, ==, GTK_POLICY_NEVER);
  gtk_widget_measure (app->message_nav_list, GTK_ORIENTATION_VERTICAL, -1, NULL,
                      &list_nat, NULL, NULL);
  gtk_widget_measure (app->message_nav_scroller, GTK_ORIENTATION_VERTICAL, -1,
                      NULL, &scroller_nat, NULL, NULL);
  g_assert_cmpint (scroller_nat, ==, list_nat);
  gtk_editable_set_text (search, "reply-only term");
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (second)));
  g_assert_true (gtk_widget_get_parent (placeholder) == GTK_WIDGET (list));
  g_assert_true (gtk_widget_get_visible (placeholder));
  g_assert_true (gtk_widget_get_child_visible (placeholder));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (placeholder)), ==,
                   "No matching messages");
  gtk_widget_measure (app->message_nav_list, GTK_ORIENTATION_VERTICAL, -1, NULL,
                      &list_nat, NULL, NULL);
  gtk_widget_measure (app->message_nav_scroller, GTK_ORIENTATION_VERTICAL, -1,
                      NULL, &scroller_nat, NULL, NULL);
  g_assert_cmpint (scroller_nat, ==, list_nat);

  app->chat->edit_from = 2;
  render_chat ();
  first = gtk_list_box_get_row_at_index (list, 0);
  g_assert_nonnull (first);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (first)));
  g_assert_false (gtk_widget_get_visible (placeholder));
  g_assert_null (gtk_list_box_get_row_at_index (list, 1));
  g_assert_cmpstr (gtk_editable_get_text (search), ==, "");
  gtk_scrolled_window_get_policy (scroller, &hpolicy, &vpolicy);
  g_assert_cmpint (vpolicy, ==, GTK_POLICY_NEVER);
  gtk_widget_measure (app->message_nav_list, GTK_ORIENTATION_VERTICAL, -1, NULL,
                      &list_nat, NULL, NULL);
  gtk_widget_measure (app->message_nav_scroller, GTK_ORIENTATION_VERTICAL, -1,
                      NULL, &scroller_nat, NULL, NULL);
  g_assert_cmpint (scroller_nat, ==, list_nat);

  app->chat = chat_new ("43", "New chat");
  g_ptr_array_add (app->chats, app->chat);
  render_chat ();
  g_assert_false (gtk_widget_get_visible (app->message_nav));
  g_assert_null (gtk_list_box_get_row_at_index (list, 0));
  teardown ();
}

static void
wide_table_spacing (void)
{
  if (!setup_ui ())
    return;
  g_autoptr (GString) table = g_string_new ("Before\n\n|");
  for (int i = 0; i < 12; i++)
    g_string_append (table, i == 9 ? "时间计划与里程碑安排说明|"
                                   : "适用场景与目标用户说明|");
  g_string_append (table, "\n|");
  for (int i = 0; i < 12; i++)
    g_string_append (table, "---|");
  g_string_append (table, "\n|");
  for (int i = 0; i < 12; i++)
    g_string_append (table, i == 9
                                ? "第20行时间计划里程碑安排说明|"
                                : "第20行适用场景目标用户说明|");
  g_string_append (table, "\n\nAfter");
  add_message ("assistant", table->str);
  render_chat ();
  gtk_widget_realize (app->window);
  allocate_scroller (600, 450);
  GtkWidget *body = bubble_state (last_message_bubble (app->messages))->body;
  GtkWidget *before = gtk_widget_get_first_child (body);
  GtkWidget *area = gtk_widget_get_next_sibling (before);
  GtkWidget *card = gtk_widget_get_first_child (area);
  GtkGrid *grid = GTK_GRID (gtk_widget_get_first_child (card));
  /* An offscreen column used to wrap to a third line and leave an extra
     line of blank space below every visible cell. */
  GtkWidget *first = gtk_grid_get_child_at (grid, 0, 2);
  GtkWidget *tenth = gtk_grid_get_child_at (grid, 9, 2);
  g_assert_cmpint (gtk_widget_get_height (first), >, 0);
  g_assert_cmpint (gtk_widget_get_height (first), ==,
                   gtk_widget_get_height (tenth));
  graphene_rect_t rect;
  g_assert_true (gtk_widget_compute_bounds (first, area, &rect));
  float bottom = gtk_widget_get_height (area) - rect.origin.y -
                 rect.size.height;
  g_assert_cmpfloat (bottom, ==, gtk_widget_get_margin_bottom (first));
  teardown ();
}

static void
message_navigation_jump (void)
{
  if (!setup_ui ())
    return;

  add_message ("user", "Jump target");
  add_message ("assistant", "target answer");
  for (guint i = 0; i < 24; i++)
    {
      add_message ("user", "Later question");
      add_message ("assistant", "Later answer");
    }
  set_summary (app->chat, g_strdup ("Earlier conversation"), 2, 2);
  render_chat ();
  GtkScrolledWindow *nav_scroller =
      GTK_SCROLLED_WINDOW (app->message_nav_scroller);
  GtkPolicyType hpolicy = GTK_POLICY_ALWAYS, vpolicy = GTK_POLICY_ALWAYS;
  int scroller_nat = 0;
  gtk_scrolled_window_get_policy (nav_scroller, &hpolicy, &vpolicy);
  g_assert_cmpint (vpolicy, ==, GTK_POLICY_AUTOMATIC);
  gtk_widget_measure (app->message_nav_scroller, GTK_ORIENTATION_VERTICAL, -1,
                      NULL, &scroller_nat, NULL, NULL);
  g_assert_cmpint (scroller_nat, ==,
                   gtk_scrolled_window_get_max_content_height (nav_scroller));
  /* Allocate the viewport without waiting for a native compositor frame. */
  allocate_scroller (600, 450);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_cmpfloat (stick_bottom (&app->scroll.chat), >, 0);
  g_assert_cmpfloat (gtk_adjustment_get_value (app->scroll.chat.adj), ==,
                     stick_bottom (&app->scroll.chat));

  gtk_editable_set_text (GTK_EDITABLE (app->message_nav_search), "jump target");
  g_signal_emit_by_name (app->message_nav_search, "activate");
  allocate_scroller (600, 450);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_false (app->scroll.chat.follow);
  GtkWidget *marker = app->summary_marker;
  g_assert_true (GTK_IS_BOX (marker));
  GtkWidget *bubble = gtk_widget_get_next_sibling (marker);
  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (bubble, content, &bounds));
  g_assert_cmpfloat (bounds.origin.y, >, 12);
  g_assert_cmpfloat (gtk_adjustment_get_value (app->scroll.chat.adj), ==,
                     bounds.origin.y - 12);

  /* Manual scrolling wins even if a navigation update is pending. */
  scroll_to_message (bubble);
  gtk_adjustment_set_value (app->scroll.chat.adj, 1);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_null (app->history.anchor);
  g_assert_cmpfloat (gtk_adjustment_get_value (app->scroll.chat.adj), ==, 1);

  on_message_nav_latest (NULL, NULL);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_true (app->scroll.chat.follow);
  g_assert_cmpfloat (gtk_adjustment_get_value (app->scroll.chat.adj), ==,
                     stick_bottom (&app->scroll.chat));

  teardown ();
}

static void
model_chip_hit_area (void)
{
  if (!setup_ui ())
    return;

  int width = 0, height = 0;
  gtk_widget_measure (app->model_chip, GTK_ORIENTATION_HORIZONTAL, -1, NULL,
                      &width, NULL, NULL);
  gtk_widget_measure (app->model_chip, GTK_ORIENTATION_VERTICAL, width, NULL,
                      &height, NULL, NULL);
  g_assert_cmpint (width, >, 0);
  g_assert_cmpint (height, >, 0);
  gtk_widget_allocate (app->model_chip, width, height, -1, NULL);

  GtkWidget *button = gtk_widget_get_first_child (app->model_chip);
  g_assert_true (GTK_IS_TOGGLE_BUTTON (button));
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (button, app->model_chip, &bounds));
  g_assert_cmpfloat_with_epsilon (bounds.origin.x, 0.0, 0.5);
  g_assert_cmpfloat_with_epsilon (bounds.origin.y, 0.0, 0.5);
  g_assert_cmpfloat_with_epsilon (bounds.size.width, width, 0.5);
  g_assert_cmpfloat_with_epsilon (bounds.size.height, height, 0.5);

  teardown ();
}

static gchar *
selected_text_view_string (GtkTextView *view)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter start, end;
  if (!gtk_text_buffer_get_selection_bounds (buffer, &start, &end))
    return NULL;
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static void
layout_chat_scroller (int width,
                      int height)
{
  /* Allow deferred text measurement and then the bottom scroll to settle. */
  for (guint i = 0; i < 2; i++)
    {
      allocate_scroller (width, height);
      while (g_main_context_iteration (NULL, FALSE))
        {
        }
    }
  allocate_scroller (width, height);
}

static void
session_layout (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  layout_chat_scroller (700, 350);

  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  app->chat = chat_new ("code", "Code");
  g_ptr_array_add (app->chats, app->chat);
  for (guint i = 0; i < 3; i++)
    {
      add_message ("user", "Example configuration");
      add_message ("assistant", "```yaml\nhosts:\n  example.org:\n"
                                "    user: foo\n    name: bar\n```");
    }
  render_chat ();

  /* The adjustment alone can report the bottom while the viewport still
     displays the top of the session. Check the actual child position. */
  layout_chat_scroller (700, 350);
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (content, viewport, &bounds));
  g_assert_cmpfloat (stick_bottom (&app->scroll.chat), >, 0);
  g_assert_cmpfloat (-bounds.origin.y, ==, stick_bottom (&app->scroll.chat));
  teardown ();
}

static void
check_reflow_frame (GdkFrameClock *clock G_GNUC_UNUSED,
                    GtkWidget     *viewport)
{
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (content, viewport, &bounds));
  g_assert_cmpfloat (-bounds.origin.y, ==, stick_bottom (&app->scroll.chat));

  for (GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
       bubble != NULL; bubble = gtk_widget_get_next_sibling (bubble))
    {
      GtkWidget *body = bubble_state (bubble)->body;
      GtkWidget *view = gtk_widget_get_first_child (body);
      GtkTextView *text = GTK_TEXT_VIEW (view);
      GtkTextIter end;
      int y, height;
      gtk_text_buffer_get_end_iter (gtk_text_view_get_buffer (text), &end);
      gtk_text_view_get_line_yrange (text, &end, &y, &height);
      g_assert_cmpint (gtk_widget_get_height (view), ==, y + height);
    }
}

static void
sidebar_reflow (void)
{
  if (!setup_ui ())
    return;
  app->chat = chat_new ("reflow", "Reflow");
  g_ptr_array_add (app->chats, app->chat);
  g_autoptr (GString) paragraph = g_string_new (NULL);
  for (int i = 0; i < 5; i++)
    {
      for (int j = 0; j < (i == 0 ? 62 : 7); j++)
        g_string_append (paragraph, "word ");
      add_message ("assistant", paragraph->str);
    }
  render_chat ();
  gtk_window_set_default_size (GTK_WINDOW (app->window), 940, 600);
  gtk_window_present (GTK_WINDOW (app->window));

  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  GdkFrameClock *clock = gtk_widget_get_frame_clock (viewport);
  AdwOverlaySplitView *split = ADW_OVERLAY_SPLIT_VIEW (app->split);
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (stick_bottom (&app->scroll.chat) <= 0 ||
         app->scroll.chat.scroll_source != 0)
    {
      g_assert_true (g_get_monotonic_time () < deadline);
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
    }

  /* Reverse as soon as a line unwraps. Check both directions before idle
     callbacks have a chance to hide a stale allocation or scroll offset. */
  double bottom = stick_bottom (&app->scroll.chat);
  gulong handler = g_signal_connect (clock, "after-paint",
                                     G_CALLBACK (check_reflow_frame), viewport);
  for (int show = 0; show <= 1; show++)
    {
      adw_overlay_split_view_set_show_sidebar (split, show);
      while ((stick_bottom (&app->scroll.chat) == bottom) != show)
        {
          g_assert_true (g_get_monotonic_time () < deadline);
          if (!g_main_context_iteration (NULL, FALSE))
            g_usleep (1000);
        }
      if (!show)
        g_assert_cmpfloat (stick_bottom (&app->scroll.chat), <, bottom);
    }
  g_signal_handler_disconnect (clock, handler);
  teardown ();
}

static void
chat_blank_selection (void)
{
  if (!setup_ui ())
    return;

  app->chat = chat_new ("blank-sel", "Selection");
  g_ptr_array_add (app->chats, app->chat);
  add_message ("user", "Hello question");
  add_message ("assistant",
               "First line of answer\n\n"
               "Second line of answer\n\n"
               "Third line of answer\n\n"
               "```c\nint value = 42;\n```\n\n"
               "| Left | Right |\n| --- | --- |\n| alpha | omega |");
  render_chat ();
  layout_chat_scroller (1000, 900);

  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  ChatSelection *state =
      g_object_get_data (G_OBJECT (viewport), "chat-blank-selection");
  g_assert_nonnull (state);

  GtkWidget *user_bubble = gtk_widget_get_first_child (app->messages);
  GtkWidget *reply_bubble = gtk_widget_get_next_sibling (user_bubble);
  GtkWidget *user_body = bubble_state (user_bubble)->body;
  GtkWidget *reply_body = bubble_state (reply_bubble)->body;
  GtkWidget *user_view = gtk_widget_get_first_child (user_body);
  GtkWidget *prose_view = gtk_widget_get_first_child (reply_body);
  GtkWidget *code_card = gtk_widget_get_next_sibling (prose_view);
  GtkWidget *table_card = gtk_widget_get_next_sibling (code_card);
  GtkWidget *copy_btn =
      gtk_widget_get_first_child (bubble_state (reply_bubble)->actions);
  g_assert_true (GTK_IS_BUTTON (copy_btn));
  g_assert_true (GTK_IS_TEXT_VIEW (user_view));
  g_assert_true (GTK_IS_TEXT_VIEW (prose_view));

  graphene_rect_t user_bounds, prose_bounds, table_bounds, omega_bounds;
  g_assert_true (gtk_widget_compute_bounds (user_view, viewport, &user_bounds));
  g_assert_true (
      gtk_widget_compute_bounds (prose_view, viewport, &prose_bounds));
  g_assert_true (
      gtk_widget_compute_bounds (table_card, viewport, &table_bounds));
  /* Wide window guarantees empty margins on both sides of the chat column. */
  g_assert_cmpfloat (prose_bounds.origin.x, >, 40);
  g_assert_cmpfloat (prose_bounds.origin.x + prose_bounds.size.width, <, 960);

  /* Direct presses on interactive widgets are left to those widgets. */
  GtkWidget *code_area = gtk_widget_get_last_child (code_card);
  GtkWidget *code_scroll = gtk_widget_get_first_child (code_area);
  GtkWidget *code_view =
      gtk_scrolled_window_get_child (GTK_SCROLLED_WINDOW (code_scroll));
  GtkWidget *table_box = gtk_widget_get_first_child (table_card);
  GtkWidget *grid = gtk_widget_get_first_child (table_box);
  GtkWidget *omega_cell = gtk_grid_get_child_at (GTK_GRID (grid), 1, 2);
  g_assert_true (GTK_IS_TEXT_VIEW (code_view));
  g_assert_true (GTK_IS_LABEL (omega_cell));
  g_assert_true (widget_blocks_blank_selection (prose_view, viewport));
  g_assert_true (widget_blocks_blank_selection (copy_btn, viewport));
  g_assert_true (widget_blocks_blank_selection (code_view, viewport));
  g_assert_true (widget_blocks_blank_selection (omega_cell, viewport));
  g_assert_false (widget_blocks_blank_selection (viewport, viewport));
  g_assert_false (widget_blocks_blank_selection (app->messages, viewport));
  g_assert_false (widget_blocks_blank_selection (reply_bubble, viewport));
  g_assert_false (widget_blocks_blank_selection (code_card, viewport));

  /* Dragging straight down in the left margin selects across prose lines. */
  g_assert_true (
      chat_selection_begin (state, 10, prose_bounds.origin.y + 5, 0));
  chat_selection_update (state, 10,
                         prose_bounds.origin.y + prose_bounds.size.height - 4);
  chat_selection_reset (state);
  g_autofree gchar *left_sel =
      selected_text_view_string (GTK_TEXT_VIEW (prose_view));
  g_assert_nonnull (left_sel);
  g_assert_true (g_str_has_prefix (left_sel, "First line of answer"));
  g_assert_true (strstr (left_sel, "Second line of answer") != NULL);

  /* Shift+click in the right margin extends the focused text view selection. */
  gtk_window_set_focus (GTK_WINDOW (app->window), prose_view);
  g_assert_true (chat_selection_begin (
      state, 990, prose_bounds.origin.y + prose_bounds.size.height - 4,
      GDK_SHIFT_MASK));
  chat_selection_reset (state);
  g_autofree gchar *shift_sel =
      selected_text_view_string (GTK_TEXT_VIEW (prose_view));
  g_assert_nonnull (shift_sel);
  g_assert_true (g_str_has_prefix (shift_sel, "First line of answer"));
  g_assert_true (g_str_has_suffix (shift_sel, "Third line of answer"));

  /* Clicking empty margin with sub-threshold jitter across a line boundary
     still clears the existing selection instead of selecting a full line. */
  GtkTextBuffer *prose_buf =
      gtk_text_view_get_buffer (GTK_TEXT_VIEW (prose_view));
  GtkTextIter line0;
  gtk_text_buffer_get_start_iter (prose_buf, &line0);
  int line0_y = 0, line0_h = 0;
  gtk_text_view_get_line_yrange (GTK_TEXT_VIEW (prose_view), &line0, &line0_y,
                                 &line0_h);
  int boundary_y = 0;
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (prose_view),
                                         GTK_TEXT_WINDOW_WIDGET, 0,
                                         line0_y + line0_h, NULL, &boundary_y);
  double click_y = prose_bounds.origin.y + boundary_y - 1.0;
  g_assert_true (chat_selection_begin (state, 10, click_y, 0));
  chat_selection_drag_update (state, 10, click_y, 0.0, 2.0);
  chat_selection_reset (state);
  g_assert_null (selected_text_view_string (GTK_TEXT_VIEW (prose_view)));

  /* Dragging down from the left margin inside a paragraph gap starts cleanly
     on the next paragraph instead of the previous line's end. */
  double gap_start_y = prose_bounds.origin.y + boundary_y - 4.0;
  g_assert_true (chat_selection_begin (state, 10, gap_start_y, 0));
  chat_selection_update (state, prose_bounds.origin.x + prose_bounds.size.width,
                         prose_bounds.origin.y + boundary_y + 4.0);
  chat_selection_reset (state);
  g_autofree gchar *gap_sel =
      selected_text_view_string (GTK_TEXT_VIEW (prose_view));
  g_assert_nonnull (gap_sel);
  g_assert_true (g_str_has_prefix (gap_sel, "Second line of answer"));
  clear_widget_selection (prose_view);

  /* Dragging from the right margin selects backward from line end. */
  g_assert_true (chat_selection_begin (state, 990, prose_bounds.origin.y + 5,
                                       0));
  chat_selection_update (state, prose_bounds.origin.x + 1,
                         prose_bounds.origin.y + 5);
  chat_selection_reset (state);
  g_autofree gchar *right_sel =
      selected_text_view_string (GTK_TEXT_VIEW (prose_view));
  g_assert_nonnull (right_sel);
  g_assert_true (g_str_has_suffix (right_sel, "First line of answer"));

  /* Dragging in the gap between messages picks the widget in drag direction
     and switches cleanly if the drag reverses across the anchor. */
  float gap_y =
      (user_bounds.origin.y + user_bounds.size.height + prose_bounds.origin.y) *
      0.5f;
  g_assert_true (chat_selection_begin (state, 10, gap_y, 0));
  chat_selection_update (state, user_bounds.origin.x + 1,
                         user_bounds.origin.y + 5);
  g_autofree gchar *up_sel =
      selected_text_view_string (GTK_TEXT_VIEW (user_view));
  g_assert_nonnull (up_sel);
  g_assert_true (g_str_has_suffix (up_sel, "Hello question"));

  chat_selection_update (state, prose_bounds.origin.x + prose_bounds.size.width,
                         prose_bounds.origin.y + 5);
  chat_selection_reset (state);
  g_assert_null (selected_text_view_string (GTK_TEXT_VIEW (user_view)));
  g_autofree gchar *down_sel =
      selected_text_view_string (GTK_TEXT_VIEW (prose_view));
  g_assert_nonnull (down_sel);
  g_assert_true (g_str_has_prefix (down_sel, "First line of answer"));

  /* Dragging from the left margin of a code block selects its source view. */
  graphene_rect_t cv_bounds;
  g_assert_true (gtk_widget_compute_bounds (code_view, viewport, &cv_bounds));
  g_assert_true (chat_selection_begin (
      state, 10, cv_bounds.origin.y + cv_bounds.size.height * 0.5f, 0));
  chat_selection_update (state, 990,
                         cv_bounds.origin.y + cv_bounds.size.height * 0.5f);
  chat_selection_reset (state);
  g_autofree gchar *code_sel =
      selected_text_view_string (GTK_TEXT_VIEW (code_view));
  g_assert_cmpstr (code_sel, ==, "int value = 42;");

  /* Dragging up from empty space below the table selects its rightmost cell. */
  g_assert_true (
      gtk_widget_compute_bounds (omega_cell, viewport, &omega_bounds));
  g_assert_true (chat_selection_begin (
      state, 990, table_bounds.origin.y + table_bounds.size.height + 40, 0));
  chat_selection_update (state, omega_bounds.origin.x + 2,
                         omega_bounds.origin.y +
                             omega_bounds.size.height * 0.5f);
  chat_selection_reset (state);
  gint start_off = 0, end_off = 0;
  g_assert_true (gtk_label_get_selection_bounds (GTK_LABEL (omega_cell),
                                                 &start_off, &end_off));
  g_assert_cmpint (end_off, >, start_off);

  teardown ();
}

static void
chat_blank_selection_scroll (void)
{
  if (!setup_ui ())
    return;

  app->chat = chat_new ("blank-scroll", "Scroll");
  g_ptr_array_add (app->chats, app->chat);
  g_autoptr (GString) reply = g_string_new (NULL);
  for (guint i = 0; i < 50; i++)
    g_string_append_printf (reply, "- Line item %u in a long reply\n", i);
  add_message ("assistant", reply->str);
  render_chat ();
  layout_chat_scroller (1000, 240);

  GtkWidget *viewport = gtk_scrolled_window_get_child (
      GTK_SCROLLED_WINDOW (app->scroller));
  ChatSelection *state =
      g_object_get_data (G_OBJECT (viewport), "chat-blank-selection");
  g_assert_nonnull (state);
  GtkAdjustment *adj =
      gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (viewport));
  gtk_adjustment_set_value (adj, 0);
  layout_chat_scroller (1000, 240);

  GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
  GtkWidget *body = bubble_state (bubble)->body;
  GtkWidget *view = gtk_widget_get_first_child (body);
  g_assert_true (GTK_IS_TEXT_VIEW (view));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));

  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (view, viewport, &bounds));
  g_assert_true (chat_selection_begin (state, 10, bounds.origin.y + 5, 0));
  chat_selection_update (state, 10, 250);
  GtkTextIter start, end;
  g_assert_true (gtk_text_buffer_get_selection_bounds (buffer, &start, &end));
  gint before_end = gtk_text_iter_get_offset (&end);

  g_assert_true (chat_selection_scroll (state, 80));
  g_assert_cmpfloat (gtk_adjustment_get_value (adj), ==, 80);
  g_assert_true (gtk_text_buffer_get_selection_bounds (buffer, &start, &end));
  g_assert_cmpint (gtk_text_iter_get_offset (&start), ==, 0);
  g_assert_cmpint (gtk_text_iter_get_offset (&end), >, before_end);

  layout_chat_scroller (1000, 240);
  chat_selection_update (state, 10, -10);
  g_assert_true (chat_selection_scroll (state, 100));
  g_assert_cmpfloat (gtk_adjustment_get_value (adj), ==, 0);
  chat_selection_reset (state);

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

static void
deferred_window_toasts (void)
{
  if (!setup_ui ())
    return;
  AdwDialog *settings = adw_preferences_dialog_new ();
  adw_dialog_present (settings, app->window);
  AdwDialog *alert = adw_alert_dialog_new ("Alert", "Details");
  adw_dialog_present (alert, app->window);

  app_toast ("Background notice");
  app_toast_retry ("Background failure");
  g_assert_cmpuint (g_queue_get_length (&app->pending_toasts), ==, 2);
  g_assert_false (widget_contains_label (app->toasts, "Background notice"));
  AdwToast *retry = g_queue_peek_nth (&app->pending_toasts, 1);
  g_assert_cmpstr (adw_toast_get_button_label (retry), ==, "Retry");
  g_assert_true (retry == app->retry_toast);
  adw_dialog_close (alert);
  g_assert_cmpuint (g_queue_get_length (&app->pending_toasts), ==, 2);
  adw_dialog_close (settings);
  g_assert_true (g_queue_is_empty (&app->pending_toasts));
  g_assert_true (widget_contains_label (app->toasts, "Background notice"));

  /* Closing the window discards deferred toasts without flushing them. */
  AdwDialog *dialog = adw_preferences_dialog_new ();
  adw_dialog_present (dialog, app->window);
  app_toast_retry ("Background failure");
  g_assert_cmpuint (g_queue_get_length (&app->pending_toasts), ==, 1);
  g_assert_false (on_close (NULL, NULL));
  g_assert_true (app->closing);
  g_assert_true (g_queue_is_empty (&app->pending_toasts));
  teardown ();
}

static void
assert_dialog_toast (AdwDialog   *dialog,
                     const gchar *message)
{
  g_assert_true (widget_contains_label (GTK_WIDGET (dialog), message));
  g_assert_false (widget_contains_label (app->toasts, message));
  g_assert_true (g_queue_is_empty (&app->pending_toasts));
}

static GtkBuilder *
open_settings_dialog (AdwDialog **dialog_out)
{
  GtkBuilder *builder =
      gtk_builder_new_from_resource ("/io/github/fanenr/gchat/settings.ui");
  AdwDialog *dialog = ADW_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  setup_switch_preference (builder, "auto_compact", &app->auto_compact);
  setup_switch_preference (builder, "latest_reminder", &app->latest_reminder);
  setup_switch_preference (builder, "auto_load_images", &app->auto_load_images);
  setup_switch_preference (builder, "check_updates", &app->check_updates);
  setup_uint_preference (builder, "context_keep_turns",
                         &app->context_keep_turns);
  setup_combo_preference (builder, "language", LANGUAGES,
                          G_N_ELEMENTS (LANGUAGES),
                          G_CALLBACK (on_language_selected));
  setup_font_settings (builder, &FONT_SETTINGS[0]);
  adw_dialog_present (dialog, app->window);
  *dialog_out = dialog;
  return builder;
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
proxy_preferences (void)
{
  if (!setup_ui ())
    return;
  g_assert_true (config_set_pair ("proxy_mode", NULL, "proxy_url", NULL));
  AdwDialog *dialog = NULL;
  g_autoptr (GtkBuilder) builder = open_settings_dialog (&dialog);
  setup_proxy_settings (builder);
  AdwActionRow *nav = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "proxy_nav_row"));
  AdwComboRow *mode = ADW_COMBO_ROW (
      gtk_builder_get_object (builder, "proxy_mode"));
  GtkWidget *host = GTK_WIDGET (gtk_builder_get_object (builder, "proxy_host"));
  GtkWidget *apply =
      GTK_WIDGET (gtk_builder_get_object (builder, "proxy_apply"));
  g_assert_cmpuint (adw_combo_row_get_selected (mode), ==, 1);
  g_assert_cmpstr (adw_action_row_get_subtitle (nav), ==, "System");
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_false (gtk_widget_has_css_class (apply, "suggested-action"));
  g_assert_false (gtk_widget_get_visible (host));
  g_signal_emit_by_name (nav, "activated");
  g_assert_true (adw_preferences_dialog_pop_subpage (
      ADW_PREFERENCES_DIALOG (dialog)));
  adw_combo_row_set_selected (mode, 2);
  g_assert_true (gtk_widget_get_visible (host));
  g_assert_true (gtk_widget_get_sensitive (apply));
  g_assert_true (gtk_widget_has_css_class (apply, "suggested-action"));
  adw_combo_row_set_selected (mode, 1);
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_false (gtk_widget_has_css_class (apply, "suggested-action"));
  adw_combo_row_set_selected (mode, 2);
  gtk_editable_set_text (GTK_EDITABLE (host), "user@host");
  g_signal_emit_by_name (apply, "clicked");
  g_assert_null (config_get ("proxy_mode"));
  gtk_editable_set_text (GTK_EDITABLE (host), "localhost");
  g_signal_emit_by_name (apply, "clicked");
  g_autofree gchar *manual = config_get ("proxy_mode");
  g_assert_cmpstr (manual, ==, "manual");
  g_assert_cmpstr (adw_action_row_get_subtitle (nav), ==,
                   "HTTP · localhost:7890");
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_false (gtk_widget_has_css_class (apply, "suggested-action"));
  GtkEditable *port = GTK_EDITABLE (
      gtk_builder_get_object (builder, "proxy_port"));
  gtk_editable_set_text (port, "8080");
  g_assert_true (gtk_widget_get_sensitive (apply));
  gtk_editable_set_text (port, "7890");
  g_assert_false (gtk_widget_get_sensitive (apply));
  gtk_editable_set_text (port, "8080");
  g_signal_emit_by_name (apply, "clicked");
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_cmpstr (adw_action_row_get_subtitle (nav), ==,
                   "HTTP · localhost:8080");
  g_autoptr (SoupSession) old = g_object_ref (app->session);
  adw_combo_row_set_selected (mode, 0);
  g_signal_emit_by_name (apply, "clicked");
  g_assert_true (old != app->session);
  g_assert_null (soup_session_get_proxy_resolver (app->session));
  g_assert_nonnull (soup_session_get_proxy_resolver (old));
  g_assert_cmpstr (adw_action_row_get_subtitle (nav), ==, "Disabled");
  g_autofree gchar *saved = config_get ("proxy_url");
  g_assert_cmpstr (saved, ==, "http://localhost:8080");
  g_assert_true (config_set_pair ("proxy_mode", NULL, "proxy_url", NULL));
  adw_dialog_close (dialog);
  teardown ();
}

static void
settings_preferences_and_feedback (void)
{
  if (!setup_ui ())
    return;
  g_assert_true (config_set ("language", NULL));
  g_assert_true (config_set ("latest_reminder", NULL));
  g_autofree gchar *path = store_config_path ();

  /* Switch toggle, language change toast, empty key, and valid key save. */
  AdwDialog *dialog = NULL;
  g_autoptr (GtkBuilder) builder = open_settings_dialog (&dialog);
  AdwSwitchRow *reminder = ADW_SWITCH_ROW (
      gtk_builder_get_object (builder, "latest_reminder"));
  g_assert_false (adw_switch_row_get_active (reminder));
  adw_switch_row_set_active (reminder, TRUE);
  g_assert_true (app->latest_reminder);
  g_assert_true (load_bool_preference ("latest_reminder", FALSE));
  adw_switch_row_set_active (reminder, FALSE);
  g_assert_false (app->latest_reminder);
  g_assert_false (load_bool_preference ("latest_reminder", FALSE));
  AdwSwitchRow *images = ADW_SWITCH_ROW (
      gtk_builder_get_object (builder, "auto_load_images"));
  g_assert_false (adw_switch_row_get_active (images));
  adw_switch_row_set_active (images, TRUE);
  g_assert_true (load_bool_preference ("auto_load_images", FALSE));
  adw_switch_row_set_active (images, FALSE);
  g_assert_false (load_bool_preference ("auto_load_images", FALSE));
  g_assert_true (load_bool_preference ("check_updates", TRUE));
  AdwSwitchRow *updates = ADW_SWITCH_ROW (
      gtk_builder_get_object (builder, "check_updates"));
  g_assert_false (adw_switch_row_get_active (updates));
  adw_switch_row_set_active (updates, TRUE);
  g_assert_true (app->check_updates);
  g_assert_true (load_bool_preference ("check_updates", FALSE));
  adw_switch_row_set_active (updates, FALSE);
  g_assert_false (app->check_updates);
  g_assert_false (load_bool_preference ("check_updates", TRUE));

  AdwComboRow *lang = ADW_COMBO_ROW (
      gtk_builder_get_object (builder, "language"));
  adw_combo_row_set_selected (lang, 1);
  g_autofree gchar *saved_lang = config_get ("language");
  g_assert_cmpstr (saved_lang, ==, "en");
  assert_dialog_toast (dialog, "Restart the app to apply language changes");
  adw_dialog_close (dialog);
  g_clear_object (&builder);

  builder = open_settings_dialog (&dialog);
  AdwEntryRow *key = ADW_ENTRY_ROW (
      gtk_builder_get_object (builder, "key_row"));
  on_settings_key_apply (key, NULL);
  assert_dialog_toast (dialog, "API key cannot be empty");
  adw_dialog_close (dialog);
  g_clear_object (&builder);

  builder = open_settings_dialog (&dialog);
  key = ADW_ENTRY_ROW (gtk_builder_get_object (builder, "key_row"));
  gtk_editable_set_text (GTK_EDITABLE (key), "test-key");
  on_settings_key_apply (key, NULL);
  assert_dialog_toast (dialog, "API key saved");
  adw_dialog_close (dialog);
  g_clear_object (&builder);

  /* Corrupt config.json after opening each dialog so writes fail and revert. */
  g_autofree gchar *contents = NULL;
  g_assert_true (g_file_get_contents (path, &contents, NULL, NULL));

  for (guint kind = 0; kind < 7; kind++)
    {
      builder = open_settings_dialog (&dialog);
      g_assert_true (g_file_set_contents (path, "invalid json", -1, NULL));
      AdwSwitchRow *toggle = ADW_SWITCH_ROW (
          gtk_builder_get_object (builder, "auto_compact"));
      AdwSpinRow *spin = ADW_SPIN_ROW (
          gtk_builder_get_object (builder, "context_keep_turns"));
      lang = ADW_COMBO_ROW (gtk_builder_get_object (builder, "language"));
      key = ADW_ENTRY_ROW (gtk_builder_get_object (builder, "key_row"));
      GtkFontDialogButton *font = GTK_FONT_DIALOG_BUTTON (
          gtk_builder_get_object (builder, "message_font"));
      AdwSpinRow *font_size_row = ADW_SPIN_ROW (
          gtk_builder_get_object (builder, "message_font_size"));
      const gchar *message = "Failed to save setting";
      g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*cannot write*");
      if (kind < 2)
        {
          AdwNavigationPage *context_page = ADW_NAVIGATION_PAGE (
              gtk_builder_get_object (builder, "context_subpage"));
          adw_preferences_dialog_push_subpage (ADW_PREFERENCES_DIALOG (dialog),
                                               context_page);
        }
      switch (kind)
        {
        case 0:
          adw_switch_row_set_active (toggle, TRUE);
          break;
        case 1:
          adw_spin_row_set_value (spin, 3);
          break;
        case 2:
          message = "Failed to save language";
          adw_combo_row_set_selected (lang, 2);
          break;
        case 3:
          message = "Failed to save API key";
          gtk_editable_set_text (GTK_EDITABLE (key), "test-key");
          on_settings_key_apply (key, NULL);
          break;
        case 4:
          message = "Failed to save font";
          on_font_reset (NULL, font);
          break;
        case 5:
          message = "Failed to save font size";
          adw_spin_row_set_value (font_size_row, 17);
          break;
        default:
          {
            GtkButton *edit = GTK_BUTTON (
                gtk_builder_get_object (builder, "default_system_prompt"));
            on_prompt_clicked (edit, GINT_TO_POINTER (TRUE));
            AdwAlertDialog *alert = ADW_ALERT_DIALOG (
                adw_application_window_get_visible_dialog (
                    ADW_APPLICATION_WINDOW (app->window)));
            g_assert_true (ADW_IS_ALERT_DIALOG (alert));
            on_prompt_response (alert, "save", GINT_TO_POINTER (TRUE));
            adw_dialog_close (ADW_DIALOG (alert));
            break;
          }
        }
      g_test_assert_expected_messages ();
      assert_dialog_toast (dialog, message);
      if (kind == 0)
        g_assert_false (adw_switch_row_get_active (toggle));
      else if (kind == 1)
        g_assert_cmpfloat (adw_spin_row_get_value (spin), ==, 2);
      else if (kind == 2)
        g_assert_cmpuint (adw_combo_row_get_selected (lang), ==, 1);
      adw_dialog_close (dialog);
      g_clear_object (&builder);
      g_assert_true (g_file_set_contents (path, contents, -1, NULL));
    }

  g_assert_true (config_set ("language", NULL));
  teardown ();
}

static void
startup_focus (void)
{
  if (!setup_ui ())
    return;

  GtkWindow *window = GTK_WINDOW (app->window);
  rebuild_sidebar ();
  render_chat ();
  g_assert_true (gtk_window_get_focus (window) == app->input);
  gtk_window_present (window);
  g_assert_true (gtk_window_get_focus (window) == app->input);

  /* Startup must not take focus back from the first-run dialog. */
  prompt_api_key ();
  AdwDialog *dialog = adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (window));
  g_assert_nonnull (dialog);
  GtkWidget *entry =
      adw_alert_dialog_get_extra_child (ADW_ALERT_DIALOG (dialog));
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (gtk_window_get_focus (window) == NULL &&
         g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
    }
  GtkWidget *focus = gtk_window_get_focus (window);
  g_assert_nonnull (focus);
  g_assert_true (focus == entry || gtk_widget_is_ancestor (focus, entry));
  adw_dialog_force_close (dialog);
  g_assert_true (gtk_window_get_focus (window) == app->input);
  teardown ();
}

static void
mapped_font_reflow (void)
{
  if (!setup_ui ())
    return;
  render_chat ();
  gtk_window_present (GTK_WINDOW (app->window));
  GtkWidget *first = gtk_widget_get_first_child (app->messages);
  GtkWidget *body = bubble_state (first)->body;
  int initial = 0;
  gtk_widget_get_size_request (body, &initial, NULL);
  g_assert_cmpint (initial, >, 0);

  g_autoptr (GtkBuilder) builder =
      gtk_builder_new_from_resource ("/io/github/fanenr/gchat/settings.ui");
  setup_font_settings (builder, &FONT_SETTINGS[0]);
  AdwSpinRow *size = ADW_SPIN_ROW (
      gtk_builder_get_object (builder, "message_font_size"));
  double saved = adw_spin_row_get_value (size);
  adw_spin_row_set_value (size, 18);
  adw_spin_row_set_value (size, 24);
  int width = initial;
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (width == initial && g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
      gtk_widget_get_size_request (body, &width, NULL);
    }
  g_assert_cmpint (width, >, initial);
  adw_spin_row_set_value (size, saved);
  teardown ();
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
usage_stream_and_ui (void)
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

  GtkWidget *last = last_message_bubble (app->messages);
  GtkWidget *usage_btn = bubble_state (last)->usage_button;
  /* A reply following another reply has no prompt to regenerate. */
  g_assert_null (bubble_state (last)->regenerate);
  g_assert_nonnull (usage_btn);
  GtkWidget *btn_label =
      gtk_menu_button_get_child (GTK_MENU_BUTTON (usage_btn));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (btn_label)), ==,
                   "↑12.5K ↓250");
  g_assert_null (gtk_menu_button_get_popover (GTK_MENU_BUTTON (usage_btn)));
  create_message_usage_popover (GTK_MENU_BUTTON (usage_btn),
                                bubble_state (last));
  GtkPopover *msg_pop =
      gtk_menu_button_get_popover (GTK_MENU_BUTTON (usage_btn));
  g_assert_nonnull (msg_pop);
  g_assert_true (widget_contains_label (gtk_popover_get_child (msg_pop),
                                        "10,000 (80%)"));

  /* Re-rendering preserves the per-message usage indicator. */
  render_chat ();
  last = last_message_bubble (app->messages);
  g_assert_nonnull (bubble_state (last)->usage_button);
  g_assert_null (bubble_state (last)->regenerate);

  /* Record an earlier compression event in the same chat and an older event
     for another model. */
  g_autoptr (GError) error = NULL;
  gint64 now_ms = g_get_real_time () / 1000;
  UsageRecord comp = { now_ms, app->chat->id, "deepseek-flash", "summary",
                       1500, 0, 1500, 200, 0 };
  g_assert_true (store_record_usage (app->db, &comp, &error));
  g_assert_no_error (error);
  UsageRecord old_pro = { now_ms - (gint64) 40 * 86400 * 1000, "other-chat",
                          "deepseek-v4-pro", "chat", 20000, 16000, 4000, 1000,
                          400 };
  g_assert_true (store_record_usage (app->db, &old_pro, &error));
  g_assert_no_error (error);

  /* Context popover displays conversation cumulative usage. */
  on_context_popover_show (NULL, NULL);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_usage_requests)),
                   ==, "2 requests · 1 compression");
  g_assert_true (gtk_widget_get_visible (app->context_usage_tokens_row));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_usage_tokens)),
                   ==, "↑14K · ↓450");
  g_assert_true (gtk_widget_get_visible (app->context_usage_cache_row));
  g_assert_true (gtk_widget_get_visible (app->context_usage_reasoning_row));

  /* Settings Usage page displays global totals, range filter, and clear. */
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  UsagePageState *page = setup_usage_page (builder, dialog);
  adw_dialog_present (ADW_DIALOG (dialog), app->window);
  g_assert_cmpstr (gtk_label_get_text (page->usage_requests_value), ==, "3");
  g_assert_cmpstr (gtk_label_get_text (page->usage_total_value), ==, "35,450");
  g_assert_cmpstr (gtk_label_get_text (page->usage_cache_value), ==, "76%");
  g_assert_cmpstr (gtk_label_get_text (page->usage_hit_value), ==, "26,000");
  g_assert_cmpstr (gtk_label_get_text (page->usage_miss_value), ==, "8,000");
  g_assert_cmpstr (gtk_label_get_text (page->usage_out_value), ==, "970");
  g_assert_cmpstr (gtk_label_get_text (page->usage_reason_value), ==, "480");
  g_assert_cmpuint (page->model_rows->len, ==, 2);
  g_assert_true (gtk_widget_get_sensitive (page->clear_usage));

  /* Switch range to Today: excludes the 40-day-old deepseek-v4-pro event. */
  GtkWidget *all_btn = gtk_widget_get_first_child (page->usage_range_box);
  GtkWidget *today_btn = gtk_widget_get_next_sibling (all_btn);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (today_btn), TRUE);
  g_assert_cmpstr (gtk_label_get_text (page->usage_requests_value), ==, "2");
  g_assert_cmpstr (gtk_label_get_text (page->usage_total_value), ==, "14,450");
  g_assert_cmpstr (gtk_label_get_text (page->usage_cache_value), ==, "71%");
  g_assert_cmpuint (page->model_rows->len, ==, 1);

  /* Record an API event whose cache_miss_tokens differs from prompt - hit to
     ensure the page displays stored counts verbatim. */
  UsageRecord mismatch = { now_ms, "other-chat", "deepseek-v4-pro", "chat",
                           1000, 600, 350, 100, 20 };
  g_assert_true (store_record_usage (app->db, &mismatch, &error));
  g_assert_no_error (error);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (all_btn), TRUE);
  g_assert_cmpstr (gtk_label_get_text (page->usage_hit_value), ==, "26,600");
  g_assert_cmpstr (gtk_label_get_text (page->usage_miss_value), ==, "8,350");

  /* Clear usage history and verify both Settings and context update. */
  queue_usage (&comp);
  on_clear_usage_response (NULL, "clear", dialog);
  g_assert_cmpuint (app->usage.pending->len, ==, 0);
  g_assert_true (save_session ());
  g_assert_cmpstr (gtk_label_get_text (page->usage_requests_value), ==, "0");
  g_assert_cmpstr (gtk_label_get_text (page->usage_total_value), ==, "0");
  g_assert_cmpstr (gtk_label_get_text (page->usage_cache_value), ==, "—");
  g_assert_false (gtk_widget_get_sensitive (page->clear_usage));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->context_usage_requests)),
                   ==, "No usage yet");
  g_assert_false (gtk_widget_get_visible (app->context_usage_tokens_row));
  g_assert_true (widget_contains_label (GTK_WIDGET (dialog),
                                        "Usage history cleared"));
  adw_dialog_close (ADW_DIALOG (dialog));
  g_clear_object (&builder);
  teardown ();
}

static void
deferred_thought_and_copy (void)
{
  if (!setup_ui ())
    return;
  add_message ("user", "explain");
  add_message ("assistant", "final answer");
  guint len = app->chat->messages->len;
  Message *reply = g_ptr_array_index (app->chat->messages, len - 1);
  g_free (reply->reasoning);
  reply->reasoning = g_strdup ("deep chain of thought");
  reply->duration = 2.5;
  render_chat ();

  GtkWidget *bubble = last_message_bubble (app->messages);
  g_assert_nonnull (bubble);
  GtkWidget *body = bubble_state (bubble)->body;
  GtkWidget *thought = gtk_widget_get_first_child (body);
  GtkWidget *revealer = gtk_widget_get_last_child (thought);
  GtkWidget *view = thought_state (revealer)->view;
  g_assert_nonnull (view);
  GtkTextBuffer *buf = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  g_assert_cmpint (gtk_text_buffer_get_char_count (buf), ==, 0);

  set_disclosure_expanded (thought, TRUE);
  g_autofree gchar *text = text_buffer_string (buf);
  g_assert_cmpstr (text, ==, "deep chain of thought");

  g_assert_true (bubble_state (bubble)->message == reply);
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

static gboolean
widget_has_css_class_deep (GtkWidget   *widget,
                           const gchar *css_class)
{
  if (widget == NULL)
    return FALSE;
  if (gtk_widget_has_css_class (widget, css_class))
    return TRUE;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (widget_has_css_class_deep (child, css_class))
        return TRUE;
    }
  return FALSE;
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
  g_assert_cmpuint (visible_bubble_actions (reply), ==, 4);
  render_chat ();
  reply = last_message_bubble (app->messages);
  g_assert_nonnull (bubble_state (reply)->regenerate);
  g_assert_cmpuint (visible_bubble_actions (reply), ==, 4);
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
  GtkWidget *last = last_message_bubble (app->messages);
  g_assert_true (widget_has_css_class_deep (last, "truncated-notice"));
  g_assert_true (widget_contains_label (
      last, "Output limit reached. The response was truncated"));

  /* The truncation flag persists in SQLite and re-renders on reload. */
  g_autoptr (Chat) reloaded = reload_first_chat ();
  const Message *saved = g_ptr_array_index (reloaded->messages, 2);
  g_assert_true (saved->truncated);
  render_chat ();
  last = last_message_bubble (app->messages);
  g_assert_true (widget_has_css_class_deep (last, "truncated-notice"));

  /* A normal stop reply must not display the truncation notice. */
  begin_reply (FALSE);
  run_sse_stream (
      "data: {\"choices\":[{\"delta\":{\"content\":\"done\"}}]}\n\n"
      "data: {\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{}}]}\n\n"
      "data: [DONE]\n\n");
  const Message *ok_msg = g_ptr_array_index (app->chat->messages, 3);
  g_assert_false (ok_msg->truncated);
  last = last_message_bubble (app->messages);
  g_assert_false (widget_has_css_class_deep (last, "truncated-notice"));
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
preserve_scroll_nav_and_meta_lru (void)
{
  if (!setup_ui ())
    return;

  render_chat ();
  /* Manual scrolling and jumping to the bottom release the anchor. */
  preserve_scroll_position ();
  on_value_changed (app->scroll.chat.adj);
  g_assert_null (app->history.anchor);

  preserve_scroll_position ();
  scroll_bottom ();
  g_assert_null (app->history.anchor);

  /* sync_message_nav must respect an active search filter on append. */
  render_chat ();
  gtk_editable_set_text (GTK_EDITABLE (app->message_nav_search),
                         "no-match-xyz");
  sync_message_nav (1);
  g_assert_true (gtk_widget_get_visible (app->message_nav_empty));
  for (GtkWidget *row = gtk_widget_get_first_child (app->message_nav_list);
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      if (GTK_IS_LIST_BOX_ROW (row))
        g_assert_false (gtk_widget_get_visible (row));
    }

  /* Prepend content growth shifts an active blank-area selection anchor. */
  GtkWidget *viewport =
      gtk_scrolled_window_get_child (GTK_SCROLLED_WINDOW (app->scroller));
  ChatSelection *sel =
      g_object_get_data (G_OBJECT (viewport), "chat-blank-selection");
  g_assert_nonnull (sel);
  GtkWidget *tail = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (tail, -1, 500);
  gtk_box_append (GTK_BOX (app->messages), tail);
  allocate_scroller (600, 180);
  GtkAdjustment *adj = app->scroll.chat.adj;
  gtk_adjustment_set_value (adj, 10.0);
  sel->active = TRUE;
  sel->anchor.y = 40.0f;
  preserve_scroll_position ();
  g_assert_nonnull (app->history.anchor);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (head, -1, 150);
  gtk_box_prepend (GTK_BOX (app->messages), head);
  allocate_scroller (600, 180);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  double offset = gtk_adjustment_get_value (adj);
  g_assert_cmpfloat (offset, >=, 160);
  g_assert_cmpfloat_with_epsilon (sel->anchor.y, offset + 30, 0.5f);

  /* Growth below the anchor must not move the viewport or the selection. */
  gtk_widget_set_size_request (tail, -1, 650);
  allocate_scroller (600, 180);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_cmpfloat (gtk_adjustment_get_value (adj), ==, offset);
  g_assert_cmpfloat_with_epsilon (sel->anchor.y, offset + 30, 0.5f);
  sel->active = FALSE;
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
balance_render_and_wrap (void)
{
  if (!setup_ui ())
    return;
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  UsagePageState *page = setup_usage_page (builder, dialog);
  adw_dialog_present (ADW_DIALOG (dialog), app->window);
  g_assert_true (GTK_IS_FLOW_BOX (page->balance_items));

  /* Non-zero balance sorts ahead of zero, which is dimmed. */
  static const gchar mixed_json[] =
      "{\"is_available\":true,\"balance_infos\":["
      "{\"currency\":\"USD\",\"total_balance\":\"0.00\","
      "\"topped_up_balance\":\"0.00\",\"granted_balance\":\"0.00\"},"
      "{\"currency\":\"CNY\",\"total_balance\":\"42.60\","
      "\"topped_up_balance\":\"42.60\",\"granted_balance\":\"0.00\"}]}";
  g_autoptr (GBytes) mixed =
      g_bytes_new_static (mixed_json, sizeof mixed_json - 1);
  g_autoptr (BalanceData) mixed_data = parse_balance_data (mixed);
  g_assert_nonnull (mixed_data);
  render_balance_data (page, mixed_data);
  g_assert_false (gtk_widget_get_visible (page->balance_badge));
  g_assert_false (gtk_widget_get_visible (page->balance_status));
  g_assert_true (gtk_widget_get_visible (page->balance_items));

  GtkFlowBoxChild *first =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (page->balance_items), 0);
  GtkFlowBoxChild *second =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (page->balance_items), 1);
  g_assert_nonnull (first);
  g_assert_nonnull (second);
  GtkWidget *first_col = gtk_flow_box_child_get_child (first);
  GtkWidget *second_col = gtk_flow_box_child_get_child (second);
  GtkWidget *first_amt = gtk_widget_get_first_child (first_col);
  GtkWidget *first_sub = gtk_widget_get_next_sibling (first_amt);
  GtkWidget *second_amt = gtk_widget_get_first_child (second_col);
  GtkWidget *second_sub = gtk_widget_get_next_sibling (second_amt);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (first_amt)), ==, "¥42.60");
  g_assert_false (gtk_widget_has_css_class (first_amt, "zero"));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (first_sub)), ==,
                   "Topped up ¥42.60 · Granted ¥0.00");
  g_assert_true (gtk_label_get_wrap (GTK_LABEL (first_amt)));
  g_assert_true (gtk_label_get_wrap (GTK_LABEL (first_sub)));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (second_amt)), ==, "$0.00");
  g_assert_true (gtk_widget_has_css_class (second_amt, "zero"));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (second_sub)), ==,
                   "Topped up $0.00 · Granted $0.00");
  g_assert_true (gtk_label_get_wrap (GTK_LABEL (second_sub)));

  /* All-zero unavailable balance keeps full contrast and shows the badge. */
  static const gchar zero_unavail_json[] =
      "{\"is_available\":false,\"balance_infos\":["
      "{\"currency\":\"USD\",\"total_balance\":\"0.00\","
      "\"topped_up_balance\":\"0.00\",\"granted_balance\":\"0.00\"}]}";
  g_autoptr (GBytes) zero_unavail =
      g_bytes_new_static (zero_unavail_json, sizeof zero_unavail_json - 1);
  g_autoptr (BalanceData) zero_data = parse_balance_data (zero_unavail);
  g_assert_nonnull (zero_data);
  render_balance_data (page, zero_data);
  g_assert_true (gtk_widget_get_visible (page->balance_badge));
  GtkFlowBoxChild *only =
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (page->balance_items), 0);
  GtkWidget *only_amt =
      gtk_widget_get_first_child (gtk_flow_box_child_get_child (only));
  g_assert_false (gtk_widget_has_css_class (only_amt, "zero"));

  /* Empty balance list hides the grid and shows a status message. */
  static const gchar empty_json[] =
      "{\"is_available\":false,\"balance_infos\":[]}";
  g_autoptr (GBytes) empty =
      g_bytes_new_static (empty_json, sizeof empty_json - 1);
  g_autoptr (BalanceData) empty_data = parse_balance_data (empty);
  g_assert_nonnull (empty_data);
  render_balance_data (page, empty_data);
  g_assert_true (gtk_widget_get_visible (page->balance_badge));
  g_assert_true (gtk_widget_get_visible (page->balance_status));
  g_assert_false (gtk_widget_get_visible (page->balance_items));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (page->balance_status)), ==,
                   "No balance data");

  /* Long dual-currency balances stay wrappable without widening the dialog. */
  static const gchar long_json[] =
      "{\"is_available\":true,\"balance_infos\":["
      "{\"currency\":\"USD\",\"total_balance\":\"123456.78\","
      "\"topped_up_balance\":\"100000.00\",\"granted_balance\":\"23456.78\"},"
      "{\"currency\":\"CNY\",\"total_balance\":\"987654.32\","
      "\"topped_up_balance\":\"888888.00\",\"granted_balance\":\"98766.32\"}]}";
  g_autoptr (GBytes) long_bal =
      g_bytes_new_static (long_json, sizeof long_json - 1);
  g_autoptr (BalanceData) long_data = parse_balance_data (long_bal);
  g_assert_nonnull (long_data);
  render_balance_data (page, long_data);
  int min_w = 0, nat_w = 0;
  gtk_widget_measure (page->balance_items, GTK_ORIENTATION_HORIZONTAL, -1,
                      &min_w, &nat_w, NULL, NULL);
  g_assert_cmpint (min_w, <=, 300);

  adw_dialog_close (ADW_DIALOG (dialog));
  g_clear_object (&builder);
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

  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  AdwActionRow *version = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "version"));
  GtkWidget *action =
      GTK_WIDGET (gtk_builder_get_object (builder, "update_action"));
  GtkWidget *check =
      GTK_WIDGET (gtk_builder_get_object (builder, "update_check"));
  setup_update_ui (builder, dialog);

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
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · GTK 4 + libadwaita");
  g_assert_false (gtk_widget_get_visible (action));

  /* Manual failure updates the About row without showing a toast. */
  check_updates_url (url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_FAILED);
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · Update check failed");
  g_assert_false (widget_contains_label (app->toasts, "Update check failed"));

  /* Non-HTTPS redirect cancels the request, clears state, and allows retry. */
  app->update.status = UPDATE_IDLE;
  check_updates_url (redirect_url, FALSE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (state.target_requests, ==, 0);
  g_assert_cmpint (app->update.status, ==, UPDATE_IDLE);
  g_assert_true (gtk_widget_get_sensitive (check));

  check_updates_url (redirect_url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (state.target_requests, ==, 0);
  g_assert_cmpint (app->update.status, ==, UPDATE_FAILED);
  g_assert_true (gtk_widget_get_sensitive (check));
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · Update check failed");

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
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · Up to date");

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
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · No releases yet");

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
  g_assert_cmpstr (adw_action_row_get_subtitle (version), ==,
                   GCHAT_VERSION " · Update available: 99.0.0");
  g_assert_true (gtk_widget_get_visible (action));
  g_assert_true (widget_contains_label (app->toasts,
                                        "gchat 99.0.0 is available"));

  /* A later failure keeps the already-discovered update intact. */
  state.status = SOUP_STATUS_FORBIDDEN;
  state.body = "{}";
  check_updates_url (url, TRUE);
  while (app->update.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (app->update.status, ==, UPDATE_AVAILABLE);
  g_assert_nonnull (app->update.available);
  g_assert_true (gtk_widget_get_visible (action));

  /* Closing the dialog detaches its widgets cleanly before teardown. */
  adw_dialog_present (ADW_DIALOG (dialog), app->window);
  adw_dialog_close (ADW_DIALOG (dialog));
  g_clear_object (&builder);
  g_assert_null (app->update.widgets);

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
  render_chat ();
  g_assert_true (widget_contains_label (
      last_message_bubble (app->messages),
      "The response was interrupted and may be incomplete"));
  begin_reply (FALSE);
  run_sse_stream ("data: not json\n\ndata: [DONE]\n\n");
  g_assert_cmpuint (app->chat->messages->len, ==, 3);
  g_assert_nonnull (app->retry_toast);
  teardown ();
}

static void
input_key_capture (void)
{
  if (!setup_ui ())
    return;

  g_autoptr (GListModel) controllers =
      gtk_widget_observe_controllers (app->input);
  gboolean found = FALSE;
  for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr (GtkEventController) key =
          g_list_model_get_item (controllers, i);
      if (!GTK_IS_EVENT_CONTROLLER_KEY (key) ||
          gtk_event_controller_get_propagation_phase (key) != GTK_PHASE_CAPTURE)
        {
          continue;
        }
      gboolean handled = FALSE;
      g_signal_emit_by_name (app->input, "preedit-changed", "ni");
      g_signal_emit_by_name (key, "key-pressed", GDK_KEY_Return, 0, 0,
                             &handled);
      g_assert_false (handled);
      g_signal_emit_by_name (app->input, "preedit-changed", "");
      g_signal_emit_by_name (key, "key-pressed", GDK_KEY_Return, 0,
                             GDK_SHIFT_MASK, &handled);
      g_assert_false (handled);
      g_signal_emit_by_name (key, "key-pressed", GDK_KEY_Return, 0, 0,
                             &handled);
      g_assert_true (handled);
      found = TRUE;
    }
  g_assert_true (found);
  teardown ();
}

static void
choice_shortcuts (void)
{
  if (!setup_ui ())
    return;
  g_autoptr (AdwApplication) gtk_app = adw_application_new (
      "io.github.fanenr.gchat.Test", G_APPLICATION_NON_UNIQUE);
  g_autoptr (GError) error = NULL;
  g_assert_true (g_application_register (G_APPLICATION (gtk_app), NULL,
                                         &error));
  g_assert_no_error (error);
  register_actions (GTK_APPLICATION (gtk_app));

  GdkModifierType expected_mod =
      (uses_macos_display () ? GDK_META_MASK : GDK_CONTROL_MASK) |
      GDK_SHIFT_MASK;
  g_auto (GStrv) model_accels = gtk_application_get_accels_for_action (
      GTK_APPLICATION (gtk_app), "win.cycle-model");
  g_auto (GStrv) effort_accels = gtk_application_get_accels_for_action (
      GTK_APPLICATION (gtk_app), "win.cycle-effort");
  g_assert_cmpuint (g_strv_length (model_accels), ==, 1);
  g_assert_cmpuint (g_strv_length (effort_accels), ==, 1);
  guint keyval = 0;
  GdkModifierType mods = 0;
  g_assert_true (gtk_accelerator_parse (model_accels[0], &keyval, &mods));
  g_assert_cmpuint (keyval, ==, GDK_KEY_m);
  g_assert_cmpuint (mods, ==, expected_mod);
  g_assert_true (gtk_accelerator_parse (effort_accels[0], &keyval, &mods));
  g_assert_cmpuint (keyval, ==, GDK_KEY_t);
  g_assert_cmpuint (mods, ==, expected_mod);

  const gchar *label_mod = uses_macos_display () ? "Cmd" : "Ctrl";
  const gchar *tooltip = gtk_widget_get_tooltip_text (app->model_chip);
  g_autofree gchar *model_hint = g_strdup_printf ("%s+Shift+M", label_mod);
  g_autofree gchar *effort_hint = g_strdup_printf ("%s+Shift+T", label_mod);
  g_assert_nonnull (tooltip);
  g_assert_nonnull (strstr (tooltip, model_hint));
  g_assert_nonnull (strstr (tooltip, effort_hint));

  GActionGroup *win_actions = G_ACTION_GROUP (app->window);
  g_assert_cmpstr (app->model, ==, "deepseek-flash");
  g_assert_true (gtk_widget_get_visible (app->web_toggle));

  g_action_group_activate_action (win_actions, "cycle-model", NULL);
  g_assert_cmpstr (app->model, ==, "deepseek-v4-pro");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->chip_model)), ==,
                   "DeepSeek-V4-Pro");
  g_assert_false (gtk_widget_get_visible (app->web_toggle));

  g_action_group_activate_action (win_actions, "cycle-model", NULL);
  g_assert_cmpstr (app->model, ==, "deepseek-flash");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (app->chip_model)), ==,
                   "DeepSeek-Flash");
  g_assert_true (gtk_widget_get_visible (app->web_toggle));

  const gchar *expected_efforts[] = { "max", "none", "low", "high" };
  for (guint i = 0; i < G_N_ELEMENTS (expected_efforts); i++)
    {
      g_action_group_activate_action (win_actions, "cycle-effort", NULL);
      g_assert_cmpstr (app->effort, ==, expected_efforts[i]);
    }

  /* Busy requests block both shortcuts. */
  request_begin (REQUEST_COMPRESSING);
  g_action_group_activate_action (win_actions, "cycle-model", NULL);
  g_action_group_activate_action (win_actions, "cycle-effort", NULL);
  g_assert_cmpstr (app->model, ==, "deepseek-flash");
  g_assert_cmpstr (app->effort, ==, "high");
  request_clear ();

  /* Open dialogs block both shortcuts. */
  AdwDialog *dialog = adw_preferences_dialog_new ();
  adw_dialog_present (dialog, app->window);
  g_action_group_activate_action (win_actions, "cycle-model", NULL);
  g_action_group_activate_action (win_actions, "cycle-effort", NULL);
  g_assert_cmpstr (app->model, ==, "deepseek-flash");
  g_assert_cmpstr (app->effort, ==, "high");
  adw_dialog_close (dialog);

  teardown ();
}

static void
model_calibration_reset (void)
{
  if (!setup_ui ())
    return;
  app->chat->usage_model = g_strdup (app->model);
  app->chat->estimated_tokens = 1000;
  app->chat->prompt_tokens = 1500;
  on_model_choice (NULL, "deepseek-flash");
  g_assert_cmpint (calibrated_prompt (1000), ==, 1500);
  on_model_choice (NULL, "deepseek-v4-pro");
  on_model_choice (NULL, "deepseek-flash");
  g_assert_cmpint (calibrated_prompt (1000), ==, 1000);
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

static void
user_image_layout (void)
{
  if (!setup_ui ())
    return;
  g_clear_pointer (&app->chat->messages, g_ptr_array_unref);
  app->chat->messages = g_ptr_array_new_with_free_func (
      (GDestroyNotify) message_unref);

  g_autofree gchar *square_id = g_uuid_string_random ();
  g_autofree gchar *square_path = image_path (square_id);
  g_autofree gchar *wide_id = g_uuid_string_random ();
  g_autofree gchar *wide_path = image_path (wide_id);
  g_autofree gchar *dir = g_path_get_dirname (square_path);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_autoptr (GdkPixbuf) square_px =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 240, 240);
  gdk_pixbuf_fill (square_px, 0x336699ff);
  g_autoptr (GError) error = NULL;
  g_assert_true (gdk_pixbuf_save (square_px, square_path, "png", &error, NULL));
  g_assert_no_error (error);
  g_autoptr (GdkPixbuf) wide_px =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 320, 180);
  gdk_pixbuf_fill (wide_px, 0x996633ff);
  g_assert_true (gdk_pixbuf_save (wide_px, wide_path, "png", &error, NULL));
  g_assert_no_error (error);

  Message *with_text = message_new (MESSAGE_ROLE_USER, "Caption");
  with_text->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (with_text->images, g_strdup (square_id));
  g_ptr_array_add (app->chat->messages, with_text);

  Message *only_img = message_new (MESSAGE_ROLE_USER, "");
  only_img->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (only_img->images, g_strdup (wide_id));
  g_ptr_array_add (app->chat->messages, only_img);

  render_chat ();

  GtkWidget *first = gtk_widget_get_first_child (app->messages);
  GtkWidget *strip1 = gtk_widget_get_first_child (first);
  GtkWidget *surface1 = gtk_widget_get_next_sibling (strip1);
  g_assert_true (GTK_IS_FLOW_BOX (strip1));
  g_assert_true (gtk_widget_has_css_class (strip1, "user-images"));
  g_assert_cmpint (gtk_widget_get_halign (strip1), ==, GTK_ALIGN_END);
  g_assert_true (gtk_widget_has_css_class (surface1, "user-bubble"));
  g_assert_true (gtk_widget_get_visible (surface1));
  GtkWidget *body1 = bubble_state (first)->body;
  for (GtkWidget *child = gtk_widget_get_first_child (body1); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    g_assert_false (gtk_widget_has_css_class (child, "user-image-tile"));
  GtkWidget *tile1 = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip1), 0));
  wait_for_thumb (tile1, GTK_TYPE_PICTURE, FALSE);
  gint min_w, nat_w, min_h, nat_h;
  gtk_widget_measure (tile1, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w,
                      NULL, NULL);
  gtk_widget_measure (tile1, GTK_ORIENTATION_VERTICAL, -1, &min_h, &nat_h, NULL,
                      NULL);
  g_assert_cmpint (min_w, ==, 96);
  g_assert_cmpint (nat_w, ==, 96);
  g_assert_cmpint (min_h, ==, 96);
  g_assert_cmpint (nat_h, ==, 96);

  GtkWidget *second = gtk_widget_get_next_sibling (first);
  GtkWidget *strip2 = gtk_widget_get_first_child (second);
  GtkWidget *surface2 = gtk_widget_get_next_sibling (strip2);
  g_assert_true (gtk_widget_has_css_class (strip2, "user-images"));
  g_assert_true (gtk_widget_has_css_class (surface2, "user-bubble"));
  g_assert_false (gtk_widget_get_visible (surface2));
  GtkWidget *tile2 = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip2), 0));
  wait_for_thumb (tile2, GTK_TYPE_PICTURE, FALSE);
  gtk_widget_measure (tile2, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w,
                      NULL, NULL);
  gtk_widget_measure (tile2, GTK_ORIENTATION_VERTICAL, -1, &min_h, &nat_h, NULL,
                      NULL);
  g_assert_cmpint (min_w, ==, 128);
  g_assert_cmpint (nat_w, ==, 128);
  g_assert_cmpint (min_h, ==, 72);
  g_assert_cmpint (nat_h, ==, 72);

  /* 1-5 images must leave zero trailing gap on the right and emit no GTK
     warnings during measurement/allocation. */
  for (guint count = 1; count <= 5; count++)
    {
      Message *msg = message_new (MESSAGE_ROLE_USER, "Grid");
      msg->images = g_ptr_array_new_with_free_func (g_free);
      for (guint j = 0; j < count; j++)
        g_ptr_array_add (msg->images, g_strdup (square_id));
      g_ptr_array_add (app->chat->messages, msg);
    }
  Message *mixed = message_new (MESSAGE_ROLE_USER, "Mixed");
  mixed->images = g_ptr_array_new_with_free_func (g_free);
  for (guint j = 0; j < 4; j++)
    g_ptr_array_add (mixed->images, g_strdup (square_id));
  g_ptr_array_add (mixed->images, g_strdup (wide_id));
  g_ptr_array_add (app->chat->messages, mixed);
  Message *missing = message_new (MESSAGE_ROLE_USER, "");
  missing->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (missing->images, g_uuid_string_random ());
  g_ptr_array_add (app->chat->messages, missing);
  render_chat ();

  GtkWidget *cursor = gtk_widget_get_next_sibling (
      gtk_widget_get_next_sibling (gtk_widget_get_first_child (app->messages)));
  for (guint count = 1; count <= 5; count++)
    {
      GtkWidget *strip = gtk_widget_get_first_child (cursor);
      guint cols = MIN (count, 4u);
      gint expected_w = (gint) (cols * 96 + (cols - 1) * 6);
      gint strip_min_w, strip_nat_w, strip_min_h, strip_nat_h;
      gtk_widget_measure (strip, GTK_ORIENTATION_HORIZONTAL, -1, &strip_min_w,
                          &strip_nat_w, NULL, NULL);
      g_assert_cmpint (strip_nat_w, ==, expected_w);
      gtk_widget_measure (strip, GTK_ORIENTATION_VERTICAL, expected_w,
                          &strip_min_h, &strip_nat_h, NULL, NULL);
      gtk_widget_allocate (strip, expected_w, strip_nat_h, -1, NULL);
      GtkWidget *edge_tile = gtk_flow_box_child_get_child (
          gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip),
                                           (gint) count - 1));
      graphene_rect_t bounds;
      g_assert_true (gtk_widget_compute_bounds (edge_tile, strip, &bounds));
      g_assert_cmpfloat_with_epsilon (bounds.origin.x + bounds.size.width,
                                      (float) expected_w, 0.5f);
      cursor = gtk_widget_get_next_sibling (cursor);
    }

  GtkWidget *mixed_strip = gtk_widget_get_first_child (cursor);
  gint mixed_min_w, mixed_nat_w, mixed_min_h, mixed_nat_h;
  gint mixed_expected_w = 4 * 128 + 3 * 6;
  gtk_widget_measure (mixed_strip, GTK_ORIENTATION_HORIZONTAL, -1, &mixed_min_w,
                      &mixed_nat_w, NULL, NULL);
  g_assert_cmpint (mixed_nat_w, ==, mixed_expected_w);
  gtk_widget_measure (mixed_strip, GTK_ORIENTATION_VERTICAL, mixed_expected_w,
                      &mixed_min_h, &mixed_nat_h, NULL, NULL);
  gtk_widget_allocate (mixed_strip, mixed_expected_w, mixed_nat_h, -1, NULL);
  GtkWidget *mixed_last = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (mixed_strip), 4));
  graphene_rect_t mixed_bounds;
  g_assert_true (
      gtk_widget_compute_bounds (mixed_last, mixed_strip, &mixed_bounds));
  g_assert_cmpfloat_with_epsilon (
      mixed_bounds.origin.x + mixed_bounds.size.width,
      (float) mixed_expected_w, 0.5f);
  cursor = gtk_widget_get_next_sibling (cursor);

  GtkWidget *missing_strip = gtk_widget_get_first_child (cursor);
  GtkWidget *missing_tile = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (missing_strip), 0));
  GtkWidget *missing_icon = gtk_widget_get_first_child (missing_tile);
  g_assert_true (GTK_IS_IMAGE (missing_icon));
  g_assert_cmpstr (gtk_image_get_icon_name (GTK_IMAGE (missing_icon)), ==,
                   "image-missing-symbolic");
  g_assert_cmpstr (gtk_widget_get_tooltip_text (missing_tile), ==,
                   _ ("Image unavailable"));

  g_assert_cmpint (g_unlink (square_path), ==, 0);
  g_assert_cmpint (g_unlink (wide_path), ==, 0);
  teardown ();
}

static GMutex stale_lock;
static GCond stale_cond;
static gboolean stale_entered;
static gboolean stale_release;
static gboolean stale_done;
static gboolean fast_block;
static gboolean fast_entered;
static gboolean fast_release;

static void
on_object_finalized (gpointer  data,
                     GObject  *where_the_object_was G_GNUC_UNUSED)
{
  g_atomic_int_set ((gint *) data, 1);
  g_main_context_wakeup (NULL);
}

static GdkPixbuf *
viewer_fake_loader (const gchar  *url,
                    GCancellable *cancel G_GNUC_UNUSED)
{
  if (g_strcmp0 (url, "https://127.0.0.1:1/viewer.png") == 0)
    return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 500, 300);
  if (g_strcmp0 (url, "https://127.0.0.1:1/fast.png") == 0)
    {
      gboolean block;
      g_mutex_lock (&stale_lock);
      block = fast_block;
      if (block)
        {
          fast_entered = TRUE;
          g_cond_broadcast (&stale_cond);
          gint64 end = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
          while (!fast_release)
            g_assert_true (g_cond_wait_until (&stale_cond, &stale_lock, end));
        }
      g_mutex_unlock (&stale_lock);
      return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, block ? 500 : 320,
                             block ? 300 : 200);
    }
  if (g_strcmp0 (url, "https://127.0.0.1:1/slow.png") == 0)
    {
      g_mutex_lock (&stale_lock);
      stale_entered = TRUE;
      g_cond_broadcast (&stale_cond);
      gint64 end = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
      while (!stale_release)
        g_assert_true (g_cond_wait_until (&stale_cond, &stale_lock, end));
      stale_done = TRUE;
      g_cond_broadcast (&stale_cond);
      g_mutex_unlock (&stale_lock);
      return gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 900, 700);
    }
  return NULL;
}

static GtkEventController *
find_key_controller (GtkWidget *widget)
{
  g_autoptr (GListModel) controllers =
      gtk_widget_observe_controllers (widget);
  guint n = g_list_model_get_n_items (controllers);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (GtkEventController) ctrl =
          g_list_model_get_item (controllers, i);
      if (GTK_IS_EVENT_CONTROLLER_KEY (ctrl))
        return ctrl;
    }
  return NULL;
}

static GtkGesture *
find_click_gesture (GtkWidget *widget,
                    guint      button)
{
  g_autoptr (GListModel) controllers =
      gtk_widget_observe_controllers (widget);
  guint n = g_list_model_get_n_items (controllers);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (GtkEventController) ctrl =
          g_list_model_get_item (controllers, i);
      if (GTK_IS_GESTURE_CLICK (ctrl) &&
          gtk_gesture_single_get_button (GTK_GESTURE_SINGLE (ctrl)) == button)
        {
          return GTK_GESTURE (ctrl);
        }
    }
  return NULL;
}

static void
wait_for_picture_size (GtkPicture *picture,
                       gint        width,
                       gint        height)
{
  gboolean timed_out = FALSE;
  guint timeout = g_timeout_add (2000, wait_timed_out, &timed_out);
  while (!timed_out)
    {
      GdkPaintable *paintable = gtk_picture_get_paintable (picture);
      if (GDK_IS_TEXTURE (paintable) &&
          gdk_texture_get_width (GDK_TEXTURE (paintable)) == width &&
          gdk_texture_get_height (GDK_TEXTURE (paintable)) == height)
        {
          g_source_remove (timeout);
          return;
        }
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_not_reached ();
}

static void
image_viewer_test (void)
{
  if (!setup_ui ())
    return;
  g_clear_pointer (&app->chat->messages, g_ptr_array_unref);
  app->chat->messages = g_ptr_array_new_with_free_func (
      (GDestroyNotify) message_unref);

  g_autofree gchar *id1 = g_uuid_string_random ();
  g_autofree gchar *path1 = image_path (id1);
  g_autofree gchar *id2 = g_uuid_string_random ();
  g_autofree gchar *path2 = image_path (id2);
  g_autofree gchar *dir = g_path_get_dirname (path1);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkPixbuf) px1 =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 600, 400);
  gdk_pixbuf_fill (px1, 0x224488ff);
  g_assert_true (gdk_pixbuf_save (px1, path1, "png", &error, NULL));
  g_assert_no_error (error);
  g_autoptr (GdkPixbuf) px2 =
      gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 400, 600);
  gdk_pixbuf_fill (px2, 0x884422ff);
  g_assert_true (gdk_pixbuf_save (px2, path2, "png", &error, NULL));
  g_assert_no_error (error);

  Message *msg = message_new (MESSAGE_ROLE_USER, "Two photos");
  msg->images = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (msg->images, g_strdup (id1));
  g_ptr_array_add (msg->images, g_strdup (id2));
  g_ptr_array_add (app->chat->messages, msg);
  render_chat ();

  GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
  GtkWidget *strip = gtk_widget_get_first_child (bubble);
  GtkWidget *tile0 = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip), 0));
  wait_for_thumb (tile0, GTK_TYPE_PICTURE, FALSE);
  GtkWidget *pic0 = gtk_widget_get_first_child (tile0);
  GtkWidget *viewport =
      gtk_widget_get_ancestor (app->messages, GTK_TYPE_VIEWPORT);
  g_assert_true (widget_blocks_blank_selection (pic0, viewport));
  GtkGesture *menu_gesture = find_click_gesture (pic0, GDK_BUTTON_SECONDARY);
  g_assert_nonnull (menu_gesture);
  g_signal_emit_by_name (menu_gesture, "pressed", 1, 10.0, 10.0);
  GtkWidget *popover =
      g_object_get_data (G_OBJECT (app->shell_overlay), "image-menu");
  g_assert_nonnull (popover);
  g_assert_true (gtk_widget_has_css_class (popover, "row-menu"));
  GtkWidget *menu_box = gtk_popover_get_child (GTK_POPOVER (popover));
  GtkWidget *copy_item = gtk_widget_get_first_child (menu_box);
  GtkWidget *save_item = gtk_widget_get_next_sibling (copy_item);
  g_assert_nonnull (copy_item);
  g_assert_nonnull (save_item);
  g_assert_null (gtk_widget_get_next_sibling (save_item));
  g_signal_emit_by_name (popover, "closed");
  g_assert_null (g_object_get_data (G_OBJECT (app->shell_overlay),
                                    "image-menu"));

  GtkGesture *click = find_click_gesture (pic0, GDK_BUTTON_PRIMARY);
  g_assert_nonnull (click);
  g_signal_emit_by_name (click, "released", 1, 10.0, 10.0);

  GtkWidget *scrim = app->viewer;
  g_assert_nonnull (scrim);
  g_assert_true (gtk_widget_has_css_class (scrim, "image-viewer-scrim"));
  GtkPicture *viewer_pic =
      GTK_PICTURE (gtk_overlay_get_child (GTK_OVERLAY (scrim)));
  GtkWidget *bar = gtk_widget_get_next_sibling (GTK_WIDGET (viewer_pic));
  GtkWidget *counter = gtk_widget_get_next_sibling (bar);
  GtkWidget *prev = gtk_widget_get_next_sibling (counter);
  GtkWidget *next = gtk_widget_get_next_sibling (prev);
  GtkWidget *open_link = gtk_widget_get_first_child (bar);
  GtkWidget *copy_btn = gtk_widget_get_next_sibling (open_link);
  GtkWidget *save_btn = gtk_widget_get_next_sibling (copy_btn);
  g_assert_false (gtk_widget_get_sensitive (app->split));
  g_assert_true (gtk_widget_get_visible (counter));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (counter)), ==, "1 / 2");
  g_assert_false (gtk_widget_get_sensitive (prev));
  g_assert_true (gtk_widget_get_sensitive (next));
  g_assert_false (gtk_widget_get_visible (open_link));
  g_assert_false (gtk_widget_get_sensitive (copy_btn));
  g_assert_true (gtk_widget_get_sensitive (save_btn));
  wait_for_picture_size (viewer_pic, 600, 400);
  g_assert_true (gtk_widget_get_sensitive (copy_btn));

  g_signal_emit_by_name (next, "clicked");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (counter)), ==, "2 / 2");
  g_assert_true (gtk_widget_get_sensitive (prev));
  g_assert_false (gtk_widget_get_sensitive (next));
  wait_for_picture_size (viewer_pic, 400, 600);

  GtkEventController *keys = find_key_controller (scrim);
  g_assert_nonnull (keys);
  gboolean handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Left, 0u, 0, &handled);
  g_assert_true (handled);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (counter)), ==, "1 / 2");
  handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Right, 0u, 0, &handled);
  g_assert_true (handled);
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (counter)), ==, "2 / 2");
  handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Escape, 0u, 0, &handled);
  g_assert_true (handled);
  g_assert_null (app->viewer);
  g_assert_true (gtk_widget_get_sensitive (app->split));

  /* Remote viewer upgrades the texture via md_load_image_full_into (). */
  md_set_image_loader (viewer_fake_loader);
  app_open_image_url ("https://127.0.0.1:1/viewer.png", NULL);
  GtkWidget *remote = app->viewer;
  g_assert_nonnull (remote);
  g_assert_false (gtk_widget_get_sensitive (app->split));
  GtkPicture *remote_pic =
      GTK_PICTURE (gtk_overlay_get_child (GTK_OVERLAY (remote)));
  GtkWidget *remote_bar = gtk_widget_get_next_sibling (GTK_WIDGET (remote_pic));
  GtkWidget *remote_copy = gtk_widget_get_next_sibling (
      gtk_widget_get_first_child (remote_bar));
  GtkWidget *remote_save = gtk_widget_get_next_sibling (remote_copy);
  GtkWidget *remote_counter = gtk_widget_get_next_sibling (remote_bar);
  g_assert_false (gtk_widget_get_visible (remote_counter));
  g_assert_false (gtk_widget_get_sensitive (remote_copy));
  g_assert_false (gtk_widget_get_sensitive (remote_save));
  wait_for_picture_size (remote_pic, 500, 300);
  g_assert_true (gtk_widget_get_sensitive (remote_copy));
  g_assert_true (gtk_widget_get_sensitive (remote_save));
  g_signal_emit_by_name (gtk_widget_get_last_child (remote_bar), "clicked");
  g_assert_null (app->viewer);
  g_assert_true (gtk_widget_get_sensitive (app->split));

  /* Stale slow remote load must not overwrite the current image after step. */
  g_mutex_lock (&stale_lock);
  stale_entered = FALSE;
  stale_release = FALSE;
  stale_done = FALSE;
  fast_block = FALSE;
  fast_entered = FALSE;
  fast_release = FALSE;
  g_mutex_unlock (&stale_lock);
  md_set_auto_load_images (TRUE);
  add_message ("user", "Search");
  begin_reply (FALSE);
  GtkWidget *search_body = app->reply.body;
  process_sse_event (
      "{\"choices\":[{\"finish_reason\":\"stop\",\"delta\":{"
      "\"content\":\"Done\",\"server_tool_calls\":["
      "{\"index\":0,\"calls\":[{\"kind\":\"image_search\","
      "\"type\":\"deepseek_web_search\",\"sources\":["
      "{\"image_url\":\"https://127.0.0.1:1/fast.png\"},"
      "{\"image_url\":\"https://127.0.0.1:1/slow.png\"}]}]}]}}]}");
  end_stream ();
  GtkWidget *sroot = gtk_widget_get_last_child (search_body);
  g_signal_emit_by_name (gtk_widget_get_first_child (sroot), "clicked");
  GtkWidget *sgrid = gtk_revealer_get_child (
      GTK_REVEALER (gtk_widget_get_last_child (sroot)));
  GtkWidget *sthumb0 = gtk_widget_get_first_child (
      gtk_flow_box_child_get_child (
          gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (sgrid), 0)));
  GtkWidget *sthumb1 = gtk_widget_get_first_child (
      gtk_flow_box_child_get_child (
          gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (sgrid), 1)));
  wait_for_thumb (sthumb0, GTK_TYPE_PICTURE, FALSE);
  g_mutex_lock (&stale_lock);
  stale_release = TRUE;
  g_cond_broadcast (&stale_cond);
  g_mutex_unlock (&stale_lock);
  wait_for_thumb (sthumb1, GTK_TYPE_PICTURE, FALSE);
  g_mutex_lock (&stale_lock);
  stale_entered = FALSE;
  stale_release = FALSE;
  stale_done = FALSE;
  fast_block = TRUE;
  fast_entered = FALSE;
  fast_release = FALSE;
  g_mutex_unlock (&stale_lock);

  GtkGesture *sclick =
      find_click_gesture (gtk_widget_get_first_child (sthumb1),
                          GDK_BUTTON_PRIMARY);
  g_assert_nonnull (sclick);
  g_signal_emit_by_name (sclick, "released", 1, 10.0, 10.0);
  g_mutex_lock (&stale_lock);
  gint64 deadline = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
  while (!stale_entered)
    g_assert_true (g_cond_wait_until (&stale_cond, &stale_lock, deadline));
  g_mutex_unlock (&stale_lock);
  GtkWidget *stale_scrim = app->viewer;
  GtkPicture *stale_pic =
      GTK_PICTURE (gtk_overlay_get_child (GTK_OVERLAY (stale_scrim)));
  GObject *slow_cancel = g_object_get_data (G_OBJECT (stale_pic),
                                            "image-cancel");
  g_assert_nonnull (slow_cancel);
  gint stale_finalized = 0;
  g_object_weak_ref (slow_cancel, on_object_finalized, &stale_finalized);
  GtkWidget *stale_bar = gtk_widget_get_next_sibling (GTK_WIDGET (stale_pic));
  GtkWidget *stale_copy = gtk_widget_get_next_sibling (
      gtk_widget_get_first_child (stale_bar));
  GtkWidget *stale_save = gtk_widget_get_next_sibling (stale_copy);
  GtkWidget *stale_prev = gtk_widget_get_next_sibling (
      gtk_widget_get_next_sibling (stale_bar));
  g_signal_emit_by_name (stale_prev, "clicked");
  g_mutex_lock (&stale_lock);
  deadline = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
  while (!fast_entered)
    g_assert_true (g_cond_wait_until (&stale_cond, &stale_lock, deadline));
  g_mutex_unlock (&stale_lock);
  g_assert_false (gtk_widget_get_sensitive (stale_copy));
  g_assert_false (gtk_widget_get_sensitive (stale_save));

  /* Release the cancelled slow load while fast full-res is still blocked; its
     completion must not clear full_loading or re-enable copy/save. */
  g_mutex_lock (&stale_lock);
  stale_release = TRUE;
  g_cond_broadcast (&stale_cond);
  deadline = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
  while (!stale_done)
    g_assert_true (g_cond_wait_until (&stale_cond, &stale_lock, deadline));
  g_mutex_unlock (&stale_lock);
  gboolean stale_timed_out = FALSE;
  guint stale_timeout = g_timeout_add (2000, wait_timed_out, &stale_timed_out);
  while (!g_atomic_int_get (&stale_finalized) && !stale_timed_out)
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (stale_timed_out);
  g_source_remove (stale_timeout);
  g_assert_false (gtk_widget_get_sensitive (stale_copy));
  g_assert_false (gtk_widget_get_sensitive (stale_save));

  g_mutex_lock (&stale_lock);
  fast_release = TRUE;
  g_cond_broadcast (&stale_cond);
  g_mutex_unlock (&stale_lock);
  wait_for_picture_size (stale_pic, 500, 300);
  g_assert_true (gtk_widget_get_sensitive (stale_copy));
  g_assert_true (gtk_widget_get_sensitive (stale_save));
  g_signal_emit_by_name (gtk_widget_get_last_child (stale_bar), "clicked");
  g_assert_null (app->viewer);
  g_assert_true (gtk_widget_get_sensitive (app->split));
  md_set_auto_load_images (FALSE);
  md_set_image_loader (NULL);

  /* Local full-res failure keeps Copy disabled instead of copying a preview. */
  g_assert_cmpint (g_unlink (path1), ==, 0);
  g_assert_cmpint (g_unlink (path2), ==, 0);
  bubble = gtk_widget_get_first_child (app->messages);
  strip = gtk_widget_get_first_child (bubble);
  tile0 = gtk_flow_box_child_get_child (
      gtk_flow_box_get_child_at_index (GTK_FLOW_BOX (strip), 0));
  pic0 = gtk_widget_get_first_child (tile0);
  click = find_click_gesture (pic0, GDK_BUTTON_PRIMARY);
  g_assert_nonnull (click);
  g_signal_emit_by_name (click, "released", 1, 10.0, 10.0);
  GtkWidget *missing_scrim = app->viewer;
  g_assert_nonnull (missing_scrim);
  GtkWidget *missing_bar = gtk_widget_get_next_sibling (
      gtk_overlay_get_child (GTK_OVERLAY (missing_scrim)));
  GtkWidget *missing_copy = gtk_widget_get_next_sibling (
      gtk_widget_get_first_child (missing_bar));
  g_assert_false (gtk_widget_get_sensitive (missing_copy));

  /* Teardown with the viewer still open must not touch disposed app->split. */
  teardown ();
}

static GtkEventController *
find_controller (GtkWidget *widget,
                 GType      type)
{
  g_autoptr (GListModel) controllers =
      gtk_widget_observe_controllers (widget);
  guint n = g_list_model_get_n_items (controllers);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (GtkEventController) ctrl =
          g_list_model_get_item (controllers, i);
      if (G_TYPE_CHECK_INSTANCE_TYPE (ctrl, type))
        return ctrl;
    }
  return NULL;
}

static void
sidebar_inline_rename (void)
{
  if (!setup_ui ())
    return;
  Chat *first = app->chat;
  g_free (first->title);
  first->title = g_strdup ("");
  Chat *second = chat_new_empty ();
  g_free (second->title);
  second->title = g_strdup ("Second title");
  second->created = first->created - 1000;
  g_ptr_array_add (app->chats, second);
  rebuild_sidebar ();
  render_chat ();

  GtkListBoxRow *row1 = sidebar_row_for_chat (first);
  GtkListBoxRow *row2 = sidebar_row_for_chat (second);
  g_assert_nonnull (row1);
  g_assert_nonnull (row2);

  /* Right-click menu Rename opens inline entry without a modal dialog. */
  GtkGesture *menu_gesture =
      find_click_gesture (GTK_WIDGET (row1), GDK_BUTTON_SECONDARY);
  g_assert_nonnull (menu_gesture);
  g_signal_emit_by_name (menu_gesture, "pressed", 1, 10.0, 10.0);
  GtkWidget *popover = g_object_get_data (G_OBJECT (row1), "context-menu");
  g_assert_nonnull (popover);
  GtkWidget *menu_box = gtk_popover_get_child (GTK_POPOVER (popover));
  GtkWidget *rename_item = gtk_widget_get_first_child (menu_box);
  for (guint i = 0; i < 2; i++)
    rename_item = gtk_widget_get_next_sibling (rename_item);
  g_assert_nonnull (rename_item);
  g_signal_emit_by_name (rename_item, "clicked");
  g_assert_null (adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window)));
  g_assert_true (app->rename.row == GTK_WIDGET (row1));
  GtkWidget *entry = app->rename.entry;
  GtkWidget *del1 = g_object_get_data (G_OBJECT (row1), "row-del");
  GtkWidget *title1 = g_object_get_data (G_OBJECT (row1), "title-label");
  g_assert_nonnull (entry);
  g_assert_false (gtk_widget_get_visible (del1));
  g_assert_cmpstr (gtk_entry_get_placeholder_text (GTK_ENTRY (entry)), ==,
                   _ ("New chat"));

  /* Context menu is suppressed on the row being renamed. */
  g_signal_emit_by_name (menu_gesture, "pressed", 1, 10.0, 10.0);
  g_assert_null (g_object_get_data (G_OBJECT (row1), "context-menu"));

  /* Whitespace-only commit keeps the chat blank and restores the row. */
  gtk_editable_set_text (GTK_EDITABLE (entry), "   ");
  g_signal_emit_by_name (entry, "activate");
  g_assert_null (app->rename.row);
  g_assert_true (gtk_widget_get_visible (del1));
  g_assert_cmpstr (first->title, ==, "");

  /* Single-click does not enter rename; double-click on title does. */
  GtkGesture *dbl = find_click_gesture (title1, GDK_BUTTON_PRIMARY);
  g_assert_nonnull (dbl);
  g_signal_emit_by_name (dbl, "pressed", 1, 10.0, 10.0);
  g_assert_null (app->rename.row);
  g_signal_emit_by_name (dbl, "pressed", 2, 10.0, 10.0);
  g_assert_true (app->rename.row == GTK_WIDGET (row1));

  /* Activate trims whitespace and updates the row and header title in place. */
  entry = app->rename.entry;
  gtk_editable_set_text (GTK_EDITABLE (entry), "  Renamed inline  ");
  g_signal_emit_by_name (entry, "activate");
  g_assert_null (app->rename.row);
  g_assert_true (sidebar_row_for_chat (first) == row1);
  g_assert_cmpstr (first->title, ==, "Renamed inline");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (title1)), ==,
                   "Renamed inline");
  g_assert_cmpstr (
      adw_window_title_get_title (ADW_WINDOW_TITLE (app->title_label)), ==,
      "Renamed inline");

  /* Unchanged title leaves dirty clear. */
  first->dirty = FALSE;
  g_signal_emit_by_name (dbl, "pressed", 2, 10.0, 10.0);
  g_signal_emit_by_name (app->rename.entry, "activate");
  g_assert_false (first->dirty);

  /* Existing text is fully selected, and Escape respects active IME preedit. */
  GtkWidget *title2 = g_object_get_data (G_OBJECT (row2), "title-label");
  GtkGesture *dbl2 = find_click_gesture (title2, GDK_BUTTON_PRIMARY);
  g_assert_nonnull (dbl2);
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  entry = app->rename.entry;
  int sel_start = 0, sel_end = 0;
  g_assert_true (gtk_editable_get_selection_bounds (GTK_EDITABLE (entry),
                                                    &sel_start, &sel_end));
  g_assert_cmpint (sel_start, ==, 0);
  g_assert_cmpint (sel_end, ==, (int) g_utf8_strlen ("Second title", -1));
  GtkEditable *delegate = gtk_editable_get_delegate (GTK_EDITABLE (entry));
  GtkEventController *keys =
      find_controller (entry, GTK_TYPE_EVENT_CONTROLLER_KEY);
  g_assert_nonnull (delegate);
  g_assert_nonnull (keys);
  gtk_editable_set_text (GTK_EDITABLE (entry), "Discard me");
  g_signal_emit_by_name (delegate, "preedit-changed", "pin");
  gboolean handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Escape, 0u, 0, &handled);
  g_assert_false (handled);
  g_assert_true (app->rename.row == GTK_WIDGET (row2));
  g_signal_emit_by_name (delegate, "preedit-changed", "");
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Escape, 0u, 0, &handled);
  g_assert_true (handled);
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Second title");

  /* Real window focus transfer commits without removing the entry inside
     GTK's focus-crossing walk, and starting on another row commits first. */
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Blurred title");
  gtk_window_set_focus (GTK_WINDOW (app->window), app->input);
  while (app->rename.finish_source != 0)
    g_main_context_iteration (NULL, FALSE);
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Blurred title");
  g_assert_true (gtk_window_get_focus (GTK_WINDOW (app->window)) == app->input);

  g_signal_emit_by_name (dbl, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "First committed");
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  g_assert_cmpstr (first->title, ==, "First committed");
  g_assert_true (app->rename.row == GTK_WIDGET (row2));

  /* A sidebar rebuild before the deferred blur commit still keeps the edit. */
  row2 = sidebar_row_for_chat (second);
  title2 = g_object_get_data (G_OBJECT (row2), "title-label");
  dbl2 = find_click_gesture (title2, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Blur then rebuild");
  gtk_window_set_focus (GTK_WINDOW (app->window), app->input);
  g_assert_cmpuint (app->rename.finish_source, !=, 0);
  rebuild_sidebar ();
  g_assert_cmpuint (app->rename.finish_source, ==, 0);
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Blur then rebuild");

  /* Clicking outside on a non-focusable area also commits the rename and
     excludes popovers via GTK_LIMIT_SAME_NATIVE. */
  GtkEventController *dismiss = NULL;
  g_autoptr (GListModel) win_ctrls =
      gtk_widget_observe_controllers (app->window);
  for (guint i = 0; i < g_list_model_get_n_items (win_ctrls); i++)
    {
      g_autoptr (GtkEventController) ctrl =
          g_list_model_get_item (win_ctrls, i);
      if (g_strcmp0 (gtk_event_controller_get_name (ctrl),
                     "gchat-rename-dismiss") == 0)
        {
          dismiss = ctrl;
          break;
        }
    }
  g_assert_nonnull (dismiss);
  g_assert_cmpint (gtk_event_controller_get_propagation_limit (dismiss), ==,
                   GTK_LIMIT_SAME_NATIVE);
  row2 = sidebar_row_for_chat (second);
  title2 = g_object_get_data (G_OBJECT (row2), "title-label");
  dbl2 = find_click_gesture (title2, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Clicked outside");
  g_signal_emit_by_name (dismiss, "pressed", 1, 500.0, 300.0);
  g_assert_cmpuint (app->rename.finish_source, !=, 0);
  while (app->rename.finish_source != 0)
    g_main_context_iteration (NULL, FALSE);
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Clicked outside");

  /* Rebuilding the sidebar cancels an active rename cleanly. */
  row2 = sidebar_row_for_chat (second);
  title2 = g_object_get_data (G_OBJECT (row2), "title-label");
  dbl2 = find_click_gesture (title2, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Unsaved rebuild");
  rebuild_sidebar ();
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Clicked outside");

  /* Becoming busy cancels an active rename cleanly. */
  row2 = sidebar_row_for_chat (second);
  title2 = g_object_get_data (G_OBJECT (row2), "title-label");
  dbl2 = find_click_gesture (title2, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  g_assert_true (app->rename.row == GTK_WIDGET (row2));
  app->request.phase = REQUEST_STREAMING;
  update_request_ui ();
  g_assert_null (app->rename.row);
  app->request.phase = REQUEST_IDLE;
  update_request_ui ();

  /* Closing the window commits an active rename before saving. */
  g_signal_emit_by_name (dbl2, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Saved on close");
  g_assert_false (on_close (NULL, NULL));
  g_assert_null (app->rename.row);
  g_assert_cmpstr (second->title, ==, "Saved on close");
  teardown ();
}

static void
sidebar_rename_search (void)
{
  if (!setup_ui ())
    return;
  Chat *title_only = app->chat;
  g_free (title_only->title);
  title_only->title = g_strdup ("foo");
  Chat *body_match = chat_new ("body-match", "foo other");
  g_ptr_array_add (body_match->messages,
                   message_new (MESSAGE_ROLE_USER, "contains foo here"));
  Chat *cold = chat_new ("cold-match", "archived");
  g_ptr_array_add (cold->messages,
                   message_new (MESSAGE_ROLE_USER, "foo in disk"));
  g_ptr_array_add (app->chats, body_match);
  g_ptr_array_add (app->chats, cold);
  g_assert_true (save_session ());
  chat_unload_messages (cold);

  /* Renaming a title-only match during search refreshes results via idle. */
  gtk_editable_set_text (GTK_EDITABLE (app->search), "foo");
  rebuild_sidebar ();
  while (app->sidebar_search.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  GtkListBoxRow *row_title = sidebar_row_for_chat (title_only);
  GtkListBoxRow *row_body = sidebar_row_for_chat (body_match);
  g_assert_nonnull (row_title);
  g_assert_nonnull (row_body);
  g_assert_nonnull (sidebar_row_for_chat (cold));

  GtkWidget *title_lbl = g_object_get_data (G_OBJECT (row_title),
                                            "title-label");
  GtkGesture *dbl_title = find_click_gesture (title_lbl, GDK_BUTTON_PRIMARY);
  g_assert_nonnull (dbl_title);
  g_signal_emit_by_name (dbl_title, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "bar");
  g_signal_emit_by_name (app->rename.entry, "activate");
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_null (sidebar_row_for_chat (title_only));
  g_assert_nonnull (sidebar_row_for_chat (body_match));
  g_assert_nonnull (sidebar_row_for_chat (cold));

  /* Switching rename to another row while search is active keeps the second
     row valid and defers search refresh until the second edit completes. */
  row_body = sidebar_row_for_chat (body_match);
  GtkListBoxRow *row_cold = sidebar_row_for_chat (cold);
  GtkWidget *body_lbl = g_object_get_data (G_OBJECT (row_body), "title-label");
  GtkWidget *cold_lbl = g_object_get_data (G_OBJECT (row_cold), "title-label");
  GtkGesture *dbl_body = find_click_gesture (body_lbl, GDK_BUTTON_PRIMARY);
  GtkGesture *dbl_cold = find_click_gesture (cold_lbl, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl_body, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "renamed body");
  g_signal_emit_by_name (dbl_cold, "pressed", 2, 10.0, 10.0);
  g_assert_cmpstr (body_match->title, ==, "renamed body");
  g_assert_true (app->rename.row == GTK_WIDGET (row_cold));
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_true (app->sidebar_search.pending);
  g_assert_true (app->rename.row == GTK_WIDGET (row_cold));
  GtkEventController *keys =
      find_controller (app->rename.entry, GTK_TYPE_EVENT_CONTROLLER_KEY);
  gboolean handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Escape, 0u, 0, &handled);
  g_assert_true (handled);
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_false (app->sidebar_search.pending);
  g_assert_nonnull (sidebar_row_for_chat (body_match));

  /* Async search_done completing during active rename defers refresh without
     discarding typed text, then runs once rename finishes. */
  rebuild_sidebar ();
  g_assert_nonnull (app->sidebar_search.cancel);
  row_body = sidebar_row_for_chat (body_match);
  g_assert_nonnull (row_body);
  body_lbl = g_object_get_data (G_OBJECT (row_body), "title-label");
  dbl_body = find_click_gesture (body_lbl, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl_body, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Keep typing");
  while (app->sidebar_search.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (app->sidebar_search.pending);
  g_assert_true (app->rename.row == GTK_WIDGET (row_body));
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (app->rename.entry)),
                   ==, "Keep typing");
  g_signal_emit_by_name (app->rename.entry, "activate");
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_false (app->sidebar_search.pending);
  g_assert_cmpstr (body_match->title, ==, "Keep typing");
  g_assert_nonnull (sidebar_row_for_chat (body_match));
  g_assert_nonnull (sidebar_row_for_chat (cold));

  /* pause_search_for_write during active rename also defers restart_search. */
  rebuild_sidebar ();
  g_assert_nonnull (app->sidebar_search.cancel);
  row_body = sidebar_row_for_chat (body_match);
  g_assert_nonnull (row_body);
  body_lbl = g_object_get_data (G_OBJECT (row_body), "title-label");
  dbl_body = find_click_gesture (body_lbl, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl_body, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Still editing");
  pause_search_for_write ();
  while (app->sidebar_search.restart_source != 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (app->sidebar_search.pending);
  g_assert_true (app->rename.row == GTK_WIDGET (row_body));
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (app->rename.entry)),
                   ==, "Still editing");
  keys = find_controller (app->rename.entry, GTK_TYPE_EVENT_CONTROLLER_KEY);
  handled = FALSE;
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Escape, 0u, 0, &handled);
  g_assert_true (handled);
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_false (app->sidebar_search.pending);
  g_assert_cmpstr (body_match->title, ==, "Keep typing");
  g_assert_nonnull (sidebar_row_for_chat (cold));

  /* A delayed search-changed signal firing during active rename defers refresh
     until rename finishes. */
  row_body = sidebar_row_for_chat (body_match);
  g_assert_nonnull (row_body);
  body_lbl = g_object_get_data (G_OBJECT (row_body), "title-label");
  dbl_body = find_click_gesture (body_lbl, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl_body, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "Wait for search");
  gtk_editable_set_text (GTK_EDITABLE (app->search), "Wait for search");
  g_signal_emit_by_name (app->search, "search-changed");
  g_assert_true (app->sidebar_search.pending);
  g_assert_true (app->rename.row == GTK_WIDGET (row_body));
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (app->rename.entry)),
                   ==, "Wait for search");
  g_signal_emit_by_name (app->rename.entry, "activate");
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_false (app->sidebar_search.pending);
  g_assert_nonnull (sidebar_row_for_chat (body_match));
  g_assert_null (sidebar_row_for_chat (cold));

  /* Right-clicking another row while renaming commits the first edit and
     keeps the new context menu open until it closes. */
  row_body = sidebar_row_for_chat (body_match);
  GtkWidget *other_row = NULL;
  Chat *extra = chat_new ("extra-match", "Wait for search extra");
  g_ptr_array_add (app->chats, extra);
  rebuild_sidebar ();
  while (app->sidebar_search.cancel != NULL)
    g_main_context_iteration (NULL, TRUE);
  row_body = sidebar_row_for_chat (body_match);
  other_row = GTK_WIDGET (sidebar_row_for_chat (extra));
  g_assert_nonnull (row_body);
  g_assert_nonnull (other_row);
  body_lbl = g_object_get_data (G_OBJECT (row_body), "title-label");
  dbl_body = find_click_gesture (body_lbl, GDK_BUTTON_PRIMARY);
  g_signal_emit_by_name (dbl_body, "pressed", 2, 10.0, 10.0);
  gtk_editable_set_text (GTK_EDITABLE (app->rename.entry), "renamed extra");
  GtkGesture *other_menu =
      find_click_gesture (GTK_WIDGET (other_row), GDK_BUTTON_SECONDARY);
  g_assert_nonnull (other_menu);
  g_signal_emit_by_name (other_menu, "pressed", 1, 10.0, 10.0);
  g_assert_cmpstr (body_match->title, ==, "renamed extra");
  GtkWidget *popover = g_object_get_data (G_OBJECT (other_row), "context-menu");
  g_assert_nonnull (popover);
  while (g_main_context_iteration (NULL, FALSE))
    {
    }
  g_assert_true (app->sidebar_search.pending);
  g_assert_true (g_object_get_data (G_OBJECT (other_row), "context-menu") ==
                 popover);
  gtk_popover_popdown (GTK_POPOVER (popover));
  while (app->sidebar_search.restart_source != 0 ||
         app->sidebar_search.cancel != NULL)
    {
      g_main_context_iteration (NULL, TRUE);
    }
  g_assert_false (app->sidebar_search.pending);
  g_assert_null (sidebar_row_for_chat (body_match));
  g_assert_nonnull (sidebar_row_for_chat (extra));
  teardown ();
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
  g_test_add_func ("/app/stream/smooth-scroll", stream_smooth_scroll);
  g_test_add_func ("/app/stream/append-preserves-history",
                   stream_append_preserves_history);
  g_test_add_func ("/app/reasoning-lifecycle", reasoning_lifecycle);
  g_test_add_func ("/app/web/stream", web_stream);
  g_test_add_func ("/app/web/stop", web_stop);
  g_test_add_func ("/app/web/image-search", web_image_search);
  g_test_add_func ("/app/web/toggle", web_toggle);
  g_test_add_func ("/app/title-generation", title_generation);
  g_test_add_func ("/app/payload-filters-reasoning", payload_filters_reasoning);
  g_test_add_func ("/app/context/payload", context_payload);
  g_test_add_func ("/app/context/compression-rules", compression_rules);
  g_test_add_func ("/app/context/retention", compression_retention);
  g_test_add_func ("/app/context/summary-response", summary_response);
  g_test_add_func ("/app/context/ui", context_ui);
  g_test_add_func ("/app/context/marker", context_marker);
  g_test_add_func ("/app/session-layout", session_layout);
  g_test_add_func ("/app/sidebar-reflow", sidebar_reflow);
  g_test_add_func ("/app/sidebar-inline-rename", sidebar_inline_rename);
  g_test_add_func ("/app/sidebar-rename-search", sidebar_rename_search);
  g_test_add_func ("/app/latest-reminder", latest_reminder_payload);
  g_test_add_func ("/app/image-payload", image_payload);
  g_test_add_func ("/app/image-encoding-failure", image_encoding_failure);
  g_test_add_func ("/app/stop-preparation-for-close",
                   stop_preparation_for_close);
  g_test_add_func ("/app/image-payload-limits", image_payload_limits);
  g_test_add_func ("/app/user-image-layout", user_image_layout);
  g_test_add_func ("/app/image-viewer", image_viewer_test);
  g_test_add_func ("/app/image-import", image_import);
  g_test_add_func ("/app/message-whitespace", message_whitespace);
  g_test_add_func ("/app/new-chat-reuse", new_chat_reuse);
  g_test_add_func ("/app/draft-isolation", draft_isolation);
  g_test_add_func ("/app/input/height-reflow", input_height_reflow);
  g_test_add_func ("/app/quit-save-failure", quit_save_failure);
  g_test_add_func ("/app/edit-and-fork", edit_and_fork);
  g_test_add_func ("/app/history-search", history_search);
  g_test_add_func ("/app/message-navigation/rows", message_navigation_rows);
  g_test_add_func ("/app/wide-table-spacing", wide_table_spacing);
  g_test_add_func ("/app/message-navigation/jump", message_navigation_jump);
  g_test_add_func ("/app/model-chip-hit-area", model_chip_hit_area);
  g_test_add_func ("/app/blank-selection/margins-and-gaps",
                   chat_blank_selection);
  g_test_add_func ("/app/blank-selection/edge-scroll",
                   chat_blank_selection_scroll);
  g_test_add_func ("/app/settings/deferred-toasts", deferred_window_toasts);
  g_test_add_func ("/app/proxy/routes", proxy_routes);
#ifdef __APPLE__
  g_test_add_func ("/app/proxy/inline-pac", proxy_inline_pac);
#endif
  g_test_add_func ("/app/proxy/connections", proxy_connections);
  g_test_add_func ("/app/proxy/preferences", proxy_preferences);
  g_test_add_func ("/app/settings/preferences-and-feedback",
                   settings_preferences_and_feedback);
  g_test_add_func ("/app/config-and-font-helpers", config_and_font_helpers);
  if (g_test_slow ())
    {
      g_test_add_func ("/app/startup-focus", startup_focus);
      g_test_add_func ("/app/mapped-font-reflow", mapped_font_reflow);
    }
  g_test_add_func ("/app/usage/parse-and-format", usage_parse_and_format);
  g_test_add_func ("/app/usage/stream-and-ui", usage_stream_and_ui);
  g_test_add_func ("/app/usage/lock-retry", usage_lock_retry);
  g_test_add_func ("/app/search-during-save", search_during_save);
  g_test_add_func ("/app/deferred-thought-and-copy", deferred_thought_and_copy);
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
  g_test_add_func ("/app/balance/render-and-wrap", balance_render_and_wrap);
  g_test_add_func ("/app/update/version-compare", update_version_compare);
  g_test_add_func ("/app/update/parse-release", update_parse_release_cases);
  g_test_add_func ("/app/update/check-due", update_check_throttle);
  g_test_add_func ("/app/update/http-behavior", update_http_behavior);
  g_test_add_func ("/app/sse-stream/malformed", malformed_stream);
  g_test_add_func ("/app/input-key-capture", input_key_capture);
  g_test_add_func ("/app/choice-shortcuts", choice_shortcuts);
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
  g_test_add_func ("/app/preserve-scroll-nav-and-meta-lru",
                   preserve_scroll_nav_and_meta_lru);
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
