/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"
#include "proxy-private.h"

#include <string.h>

static void show_settings (gboolean providers);

/* ---------- API key ---------- */

/* Share API key saving between the first-run dialog and the settings panel. */
gboolean
save_api_key (const gchar *key)
{
  if (key == NULL || !*key)
    return FALSE;
  if (!config_set ("api_key", key))
    return FALSE;
  const gchar *env_key = g_getenv ("DEEPSEEK_API_KEY");
  g_free (app->api_key);
  app->api_key = g_strdup (env_key != NULL && *env_key ? env_key : key);
  return TRUE;
}

gboolean
save_deepseek_url (const gchar *url,
                   gboolean    *invalid)
{
  if (invalid != NULL)
    *invalid = FALSE;
  g_autofree gchar *trimmed = g_strdup (url != NULL ? url : "");
  g_strstrip (trimmed);
  gboolean is_default = !*trimmed ||
                        g_str_equal (trimmed, DEEPSEEK_URL) ||
                        g_str_equal (trimmed, DEEPSEEK_URL "/");
  if (!is_default && !provider_valid (trimmed, NULL))
    {
      if (invalid != NULL)
        *invalid = TRUE;
      return FALSE;
    }
  const gchar *stored = is_default ? "" : trimmed;
  if (!config_set ("deepseek_url", stored))
    return FALSE;
  g_free (app->deepseek_url);
  app->deepseek_url = is_default ? NULL : g_steal_pointer (&trimmed);
  return TRUE;
}

static void
on_key_response (AdwAlertDialog *dialog G_GNUC_UNUSED,
                 const gchar    *response,
                 gpointer        data)
{
  if (g_str_equal (response, "providers"))
    {
      show_settings (TRUE);
      return;
    }
  if (!g_str_equal (response, "save"))
    return;
  if (save_api_key (gtk_editable_get_text (GTK_EDITABLE (data))))
    app_toast (_ ("API key saved"));
  else
    app_toast (_ ("Failed to save API key"));
}

void
prompt_api_key (void)
{
  g_autofree gchar *path = store_config_path ();
  g_autofree gchar *body =
      g_strdup_printf (_ ("Your key is saved in %s for future use"), path);
  AdwDialog *dialog =
      adw_alert_dialog_new (_ ("DeepSeek API key required"), body);
  GtkWidget *entry = gtk_password_entry_new ();
  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (entry), TRUE);
  gtk_widget_set_size_request (entry, 320, -1);
  adw_alert_dialog_set_extra_child (ADW_ALERT_DIALOG (dialog), entry);
  adw_dialog_set_focus (dialog, entry);
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel",
                                  _ ("Later"), "providers", _ ("Models"),
                                  "save", _ ("Save"), NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "save",
                                            ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "save");
  g_signal_connect (dialog, "response", G_CALLBACK (on_key_response), entry);
  adw_dialog_present (dialog, app->window);
}

static gboolean
text_has_nonspace (const gchar *text)
{
  if (text == NULL)
    return FALSE;
  while (g_ascii_isspace (*text))
    text++;
  return *text != '\0';
}

/* Return a floating scroller and the borrowed text view it contains. */
static GtkWidget *
prompt_scroller (const gchar *text,
                 GtkWidget  **view)
{
  GtkWidget *scroller = gtk_scrolled_window_new ();
  gtk_widget_add_css_class (scroller, "prompt-scroll");
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_min_content_width (GTK_SCROLLED_WINDOW (scroller),
                                             340);
  gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroller),
                                              160);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroller),
                                              260);
  gtk_scrolled_window_set_propagate_natural_height (
      GTK_SCROLLED_WINDOW (scroller), TRUE);
  gtk_scrolled_window_set_has_frame (GTK_SCROLLED_WINDOW (scroller), TRUE);
  *view = gtk_text_view_new ();
  gtk_widget_add_css_class (*view, "prompt-editor");
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (*view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (*view), 10);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (*view), 10);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (*view), 10);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (*view), 10);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (*view));
  gtk_text_buffer_set_text (buffer, text != NULL ? text : "", -1);
  md_attach_paragraph_selection (GTK_TEXT_VIEW (*view));
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller), *view);
  return scroller;
}

static void
prompt_editor_state_free (gpointer data)
{
  PromptEditorState *state = data;
  g_clear_object (&state->buffer);
  g_clear_object (&state->preview);
  g_clear_object (&state->settings_parent);
  g_free (state);
}

PromptEditorState *
prompt_editor_state (AdwAlertDialog *dialog)
{
  return g_object_get_data (G_OBJECT (dialog), "prompt-editor");
}

PromptMode
selected_prompt_mode (AdwAlertDialog *dialog)
{
  PromptEditorState *state = prompt_editor_state (dialog);
  if (state == NULL || state->mode == NULL)
    return PROMPT_CUSTOM;
  guint index = 0;
  for (GtkWidget *child = gtk_widget_get_first_child (state->mode);
       child != NULL; child = gtk_widget_get_next_sibling (child), index++)
    {
      if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (child)))
        return (PromptMode) index;
    }
  return PROMPT_INHERIT;
}

static void
update_prompt_editor (AdwAlertDialog *dialog)
{
  PromptEditorState *state = prompt_editor_state (dialog);
  PromptMode selected = selected_prompt_mode (dialog);
  gboolean custom = selected == PROMPT_CUSTOM;

  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (state->buffer, &start, &end);
  g_autofree gchar *custom_text =
      gtk_text_buffer_get_text (state->buffer, &start, &end, FALSE);
  gboolean has_custom = text_has_nonspace (custom_text);

  const gchar *effective = NULL;
  if (custom)
    {
      gtk_text_view_set_buffer (state->view, state->buffer);
      if (has_custom)
        effective = custom_text;
    }
  else
    {
      const gchar *fallback = app->default_system_prompt;
      gboolean has_default = text_has_nonspace (fallback);
      const gchar *shown =
          selected == PROMPT_OMIT
              ? _ ("No system prompt will be sent for this chat")
              : (has_default ? fallback : _ ("No default system prompt set"));
      gtk_text_buffer_set_text (state->preview, shown, -1);
      gtk_text_view_set_buffer (state->view, state->preview);
      if (selected == PROMPT_INHERIT && has_default)
        effective = fallback;
    }

  gtk_text_view_set_editable (state->view, custom);
  gtk_text_view_set_cursor_visible (state->view, custom);
  if (custom)
    gtk_widget_remove_css_class (GTK_WIDGET (state->view), "dimmed");
  else
    gtk_widget_add_css_class (GTK_WIDGET (state->view), "dimmed");

  guint tokens = effective != NULL ? (guint) (4 + estimate_text (effective))
                                   : 0;
  g_autofree gchar *token_info =
      tokens > 0
          ? g_strdup_printf (ngettext ("Approximately %u token",
                                       "Approximately %u tokens", tokens),
                             tokens)
          : g_strdup (_ ("0 tokens"));
  gtk_label_set_text (state->tokens_label, token_info);

  adw_alert_dialog_set_response_enabled (
      dialog, "save", state->mode == NULL || !custom || has_custom);
}

static void
on_prompt_mode_toggled (GtkToggleButton *button,
                        AdwAlertDialog  *dialog)
{
  if (!gtk_toggle_button_get_active (button))
    return;
  update_prompt_editor (dialog);
  if (selected_prompt_mode (dialog) == PROMPT_CUSTOM)
    {
      PromptEditorState *state = prompt_editor_state (dialog);
      gtk_widget_grab_focus (GTK_WIDGET (state->view));
    }
}

static void
on_prompt_text_changed (GtkTextBuffer  *buffer G_GNUC_UNUSED,
                        AdwAlertDialog *dialog)
{
  update_prompt_editor (dialog);
}

void
refresh_default_prompt_row (AdwActionRow *row)
{
  if (row == NULL)
    return;
  if (!text_has_nonspace (app->default_system_prompt))
    {
      adw_action_row_set_subtitle (row, _ ("Not set"));
      return;
    }
  g_autofree gchar *preview = g_strdup (app->default_system_prompt);
  g_strdelimit (preview, "\r\n\t", ' ');
  g_strstrip (preview);
  adw_action_row_set_subtitle (row, preview);
}

void
on_prompt_response (AdwAlertDialog *dialog,
                    const gchar    *response,
                    gpointer        data)
{
  if (!g_str_equal (response, "save") ||
      app->request.phase == REQUEST_COMPRESSING)
    {
      return;
    }
  PromptEditorState *state = prompt_editor_state (dialog);
  gboolean global = GPOINTER_TO_INT (data);
  PromptMode selected = global ? PROMPT_CUSTOM : selected_prompt_mode (dialog);
  g_autofree gchar *prompt = NULL;
  if (selected == PROMPT_CUSTOM)
    {
      GtkTextIter start, end;
      gtk_text_buffer_get_bounds (state->buffer, &start, &end);
      prompt = gtk_text_buffer_get_text (state->buffer, &start, &end, FALSE);
    }
  else if (selected == PROMPT_OMIT)
    {
      prompt = g_strdup ("");
    }

  if (global)
    {
      if (!text_has_nonspace (prompt))
        g_clear_pointer (&prompt, g_free);
      GtkWidget *settings = state->settings_parent;
      if (!config_set ("default_system_prompt", prompt))
        {
          if (settings != NULL)
            settings_toast (settings, _ ("Failed to save setting"));
          else
            app_toast (_ ("Failed to save setting"));
          return;
        }
      g_free (app->default_system_prompt);
      app->default_system_prompt = g_steal_pointer (&prompt);
      invalidate_context_cache ();
      if (settings != NULL)
        {
          refresh_default_prompt_row (
              g_object_get_data (G_OBJECT (settings), "default-prompt-row"));
        }
    }
  else
    {
      g_free (app->chat->system_prompt);
      app->chat->system_prompt = g_steal_pointer (&prompt);
      app->chat->dirty = TRUE;
      invalidate_context_cache ();
      save_session ();
    }
  refresh_context ();
}

static void
present_prompt_editor (gboolean global)
{
  const gchar *value = global ? app->default_system_prompt
                              : app->chat->system_prompt;
  const gchar *title = global ? _ ("Default system prompt")
                              : _ ("Conversation system prompt");
  const gchar *body = global ? _ ("Leave blank to omit the default prompt")
                             : _ ("Applies to future replies in this chat");
  AdwDialog *alert = adw_alert_dialog_new (title, body);
  gtk_widget_add_css_class (GTK_WIDGET (alert), "prompt-dialog");
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (alert);
  PromptEditorState *state = g_new0 (PromptEditorState, 1);
  AdwDialog *visible = adw_application_window_get_visible_dialog (
      ADW_APPLICATION_WINDOW (app->window));
  if (global && ADW_IS_PREFERENCES_DIALOG (visible))
    state->settings_parent = g_object_ref (GTK_WIDGET (visible));
  GtkWidget *view;
  GtkWidget *scroll = prompt_scroller (value, &view);
  gtk_accessible_update_property (GTK_ACCESSIBLE (view),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  state->scroll = scroll;
  state->view = GTK_TEXT_VIEW (view);
  state->buffer = g_object_ref (buffer);
  state->preview = gtk_text_buffer_new (NULL);
  g_object_set_data_full (G_OBJECT (dialog), "prompt-editor", state,
                          prompt_editor_state_free);
  adw_alert_dialog_add_responses (dialog, "cancel", _ ("Cancel"), "save",
                                  _ ("Save"), NULL);
  adw_alert_dialog_set_close_response (dialog, "cancel");
  adw_alert_dialog_set_response_appearance (dialog, "save",
                                            ADW_RESPONSE_SUGGESTED);
  if (!global)
    {
      const gchar *options[] = { _ ("Inherit default"), _ ("Custom prompt"),
                                 _ ("No system prompt") };
      GtkWidget *mode = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_box_set_homogeneous (GTK_BOX (mode), TRUE);
      gtk_widget_set_margin_bottom (mode, 8);
      gtk_widget_add_css_class (mode, "linked");
      PromptMode initial = PROMPT_INHERIT;
      if (value != NULL)
        initial = *value ? PROMPT_CUSTOM : PROMPT_OMIT;
      GtkToggleButton *group = NULL;
      for (guint i = 0; i < G_N_ELEMENTS (options); i++)
        {
          GtkWidget *button = gtk_toggle_button_new_with_label (options[i]);
          if (group != NULL)
            gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (button), group);
          else
            group = GTK_TOGGLE_BUTTON (button);
          if (i == (guint) initial)
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
          g_signal_connect_object (button, "toggled",
                                   G_CALLBACK (on_prompt_mode_toggled), dialog,
                                   0);
          gtk_box_append (GTK_BOX (mode), button);
        }
      gtk_accessible_update_property (GTK_ACCESSIBLE (mode),
                                      GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      _ ("System prompt mode"), -1);
      gtk_box_append (GTK_BOX (box), mode);
      state->mode = mode;
    }
  gtk_box_append (GTK_BOX (box), scroll);
  GtkWidget *tokens_label = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (tokens_label), 1);
  gtk_widget_add_css_class (tokens_label, "caption");
  gtk_widget_add_css_class (tokens_label, "dimmed");
  gtk_widget_add_css_class (tokens_label, "numeric");
  gtk_box_append (GTK_BOX (box), tokens_label);
  state->tokens_label = GTK_LABEL (tokens_label);
  g_signal_connect_object (buffer, "changed",
                           G_CALLBACK (on_prompt_text_changed), dialog, 0);
  update_prompt_editor (dialog);
  adw_alert_dialog_set_extra_child (dialog, box);
  g_signal_connect (dialog, "response", G_CALLBACK (on_prompt_response),
                    GINT_TO_POINTER (global));
  adw_dialog_present (alert, app->window);
  if (selected_prompt_mode (dialog) == PROMPT_CUSTOM)
    gtk_widget_grab_focus (view);
}

void
on_prompt_clicked (GtkButton *button G_GNUC_UNUSED,
                   gpointer   data)
{
  gboolean global = GPOINTER_TO_INT (data);
  if (app->request.phase == REQUEST_COMPRESSING || (!global && request_busy ()))
    return;
  if (!global)
    gtk_menu_button_popdown (GTK_MENU_BUTTON (app->context_menu));
  present_prompt_editor (global);
}

const FontSetting FONT_SETTINGS[2] = {
  { "message_font", "message_font_size",
    ".msg-text, .user-bubble, .user-bubble label",
    "PingFang SC,Noto Sans CJK SC,sans-serif", "sans-serif", 14 },
  { "code_font", "code_font_size", ".source-code", "monospace", "monospace",
    13 },
};

/* The display providers and dark-mode signal last for the process lifetime. */
static GtkCssProvider *dark_css;
static GtkCssProvider *font_css;

gboolean
font_family_valid (const gchar *family)
{
  if (family == NULL || !*family || !g_utf8_validate (family, -1, NULL))
    return FALSE;
  for (const gchar *p = family; *p; p++)
    {
      if (g_ascii_iscntrl (*p))
        return FALSE;
    }
  return TRUE;
}

double
font_size (const FontSetting *setting)
{
  g_autofree gchar *saved = config_get (setting->size_key);
  if (saved == NULL)
    return setting->default_size;
  gchar *end;
  double size = g_ascii_strtod (saved, &end);
  return end != saved && !*end && size >= 6 && size <= 72
             ? size
             : setting->default_size;
}

static void
refresh_font_css (void)
{
  if (font_css == NULL)
    return;
  g_autoptr (GString) css = g_string_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (FONT_SETTINGS); i++)
    {
      const FontSetting *setting = &FONT_SETTINGS[i];
      g_string_append_printf (css, "%s {", setting->selector);
      g_autofree gchar *family = config_get (setting->key);
      if (font_family_valid (family))
        {
          g_string_append (css, "font-family: \"");
          for (const gchar *p = family; *p; p++)
            {
              if (*p == '\\' || *p == '"')
                g_string_append_c (css, '\\');
              g_string_append_c (css, *p);
            }
          g_string_append_printf (css, "\", %s;", setting->fallback);
        }
      else
        {
          g_string_append_printf (css, "font-family: %s;",
                                  setting->default_family);
        }
      gchar size[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_dtostr (size, sizeof size, font_size (setting));
      g_string_append_printf (css, "font-size: %spx; }", size);
    }
  gtk_css_provider_load_from_string (font_css, css->str);
}

void
refresh_message_fonts (void)
{
  if (app == NULL || app->messages == NULL)
    return;
  for (GtkWidget *bubble = gtk_widget_get_first_child (app->messages);
       bubble != NULL; bubble = gtk_widget_get_next_sibling (bubble))
    {
      /* The marker and live reply use CSS and do not need to be rerendered. */
      if (bubble == app->summary_marker || bubble == app->reply.bubble)
        continue;
      BubbleState *state = bubble_state (bubble);
      if (state == NULL)
        continue;
      const Message *msg =
          g_ptr_array_index (app->chat->messages, state->index);
      GtkWidget *body = state->body;
      md_refresh_fonts (GTK_BOX (body));
      if (msg->role == MESSAGE_ROLE_USER)
        layout_user_bubble (body, msg->content);
    }
}

/* Raise contrast in the dark theme: the bubble background and the input box are
   too close to the background color. */
static void
refresh_dark_css (void)
{
  gboolean dark = adw_style_manager_get_dark (adw_style_manager_get_default ());
  if (dark_css == NULL)
    dark_css = gtk_css_provider_new ();
  gtk_css_provider_load_from_string (
      dark_css, dark ? ".user-bubble {"
                       " background: alpha(@accent_bg_color, .32); }"

                       ".input-frame {"
                       " background: alpha(@window_fg_color, .075); }"

                       ".usage-hit {"
                       " color: #3db884; background-color: #3db884; }"

                       ".usage-miss {"
                       " color: #589df0; background-color: #589df0; }"

                       ".usage-out {"
                       " color: #9a88e0; background-color: #9a88e0; }"

                       ".usage-reason {"
                       " color: #e3a23c; background-color: #e3a23c; }"

                       ".usage-model-bar { color: #589df0; }"
                     : "");
}

static void
on_dark_changed (GObject    *manager G_GNUC_UNUSED,
                 GParamSpec *pspec G_GNUC_UNUSED,
                 gpointer    data G_GNUC_UNUSED)
{
  refresh_dark_css ();
}

void
load_css (void)
{
  if (dark_css != NULL)
    return;
  g_autoptr (GtkCssProvider) css = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
      css, "/io/github/fanenr/gchat/style.css");
  gtk_style_context_add_provider_for_display (
      gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

  refresh_dark_css ();
  gtk_style_context_add_provider_for_display (
      gdk_display_get_default (), GTK_STYLE_PROVIDER (dark_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_signal_connect (adw_style_manager_get_default (), "notify::dark",
                    G_CALLBACK (on_dark_changed), NULL);

  font_css = gtk_css_provider_new ();
  refresh_font_css ();
  gtk_style_context_add_provider_for_display (
      gdk_display_get_default (), GTK_STYLE_PROVIDER (font_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

/* ---------- settings ---------- */

static const Choice THEMES[] = { { "system", N_ ("System default") },
                                 { "light", N_ ("Light") },
                                 { "dark", N_ ("Dark") } };
const Choice LANGUAGES[3] = { { "system", N_ ("System language") },
                              { "en", "English" },
                              { "zh_CN", "简体中文" } };
typedef struct
{
  const gchar *value;
  const gchar *label;
  const gchar *tooltip;
} RangeChoice;

static const RangeChoice USAGE_RANGES[] = {
  { "all", N_ ("All"), N_ ("All time") },
  { "today", N_ ("Today"), N_ ("Today") },
  { "7d", N_ ("7d"), N_ ("Last 7 days") },
  { "30d", N_ ("30d"), N_ ("Last 30 days") },
};

void
apply_theme (const gchar *name)
{
  AdwColorScheme scheme = ADW_COLOR_SCHEME_DEFAULT;
  if (g_strcmp0 (name, "light") == 0)
    scheme = ADW_COLOR_SCHEME_FORCE_LIGHT;
  else if (g_strcmp0 (name, "dark") == 0)
    scheme = ADW_COLOR_SCHEME_FORCE_DARK;
  adw_style_manager_set_color_scheme (adw_style_manager_get_default (), scheme);
}

void
settings_toast (GtkWidget   *source,
                const gchar *message)
{
  GtkWidget *dialog = ADW_IS_PREFERENCES_DIALOG (source)
                          ? source
                          : gtk_widget_get_ancestor (
                                source, ADW_TYPE_PREFERENCES_DIALOG);
  if (dialog == NULL)
    {
      app_toast (message);
      return;
    }
  g_autoptr (AdwToast) toast = adw_toast_new (message);
  adw_toast_set_use_markup (toast, FALSE);
  adw_preferences_dialog_add_toast (ADW_PREFERENCES_DIALOG (dialog),
                                    g_steal_pointer (&toast));
}

static void
on_subpage_row_activated (AdwActionRow *row G_GNUC_UNUSED,
                          gpointer      data)
{
  AdwNavigationPage *page = ADW_NAVIGATION_PAGE (data);
  AdwPreferencesDialog *dialog =
      g_object_get_data (G_OBJECT (page), "preferences-dialog");
  if (dialog != NULL)
    adw_preferences_dialog_push_subpage (dialog, page);
}

static void
bind_subpage_row (GtkBuilder           *builder,
                  AdwPreferencesDialog *dialog,
                  const gchar          *row_id,
                  const gchar          *page_id)
{
  AdwActionRow *row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, row_id));
  AdwNavigationPage *page = ADW_NAVIGATION_PAGE (
      gtk_builder_get_object (builder, page_id));
  g_object_set_data (G_OBJECT (page), "preferences-dialog", dialog);
  g_object_set_data_full (G_OBJECT (dialog), page_id, g_object_ref_sink (page),
                          g_object_unref);
  g_signal_connect (row, "activated", G_CALLBACK (on_subpage_row_activated),
                    page);
}

static void
refresh_context_nav_row (AdwActionRow *row)
{
  if (row == NULL)
    return;
  g_autofree gchar *threshold = format_int64_grouped (app->context_threshold);
  g_autofree gchar *turns = g_strdup_printf (
      ngettext ("keep %u turn", "keep %u turns", app->context_keep_turns),
      app->context_keep_turns);
  const gchar *mode = app->auto_compact ? _ ("Auto") : _ ("Manual");
  g_autofree gchar *subtitle =
      g_strdup_printf (_ ("%s · %s tokens · %s"), mode, threshold, turns);
  adw_action_row_set_subtitle (row, subtitle);
}

static void
refresh_dialog_context_nav (GtkWidget *row)
{
  GtkWidget *dialog =
      gtk_widget_get_ancestor (row, ADW_TYPE_PREFERENCES_DIALOG);
  if (dialog != NULL)
    {
      refresh_context_nav_row (
          g_object_get_data (G_OBJECT (dialog), "context-nav-row"));
    }
}

typedef struct
{
  AdwActionRow *nav_row;
  AdwComboRow  *mode;
  AdwComboRow  *type;
  GtkEditable  *host;
  AdwSpinRow   *port;
  GtkWidget    *apply;
  GtkWidget    *test;
  GCancellable *cancel;

  guint         saved_mode;
  guint         saved_type;
  gchar        *saved_host;
  gint          saved_port;
  gboolean      saved_invalid;
} ProxySettings;

static const gchar *const proxy_modes[] = { "disabled", "system", "manual" };

static void
proxy_settings_free (gpointer data)
{
  ProxySettings *settings = data;
  g_cancellable_cancel (settings->cancel);
  g_clear_object (&settings->cancel);
  g_free (settings->saved_host);
  g_free (settings);
}

static gboolean
proxy_is_dirty (const ProxySettings *settings)
{
  if (settings->saved_invalid)
    return TRUE;
  guint mode = adw_combo_row_get_selected (settings->mode);
  if (mode != settings->saved_mode)
    return TRUE;
  if (mode != 2)
    return FALSE;
  /* The spin row commits typed text only on activation or focus loss. */
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (settings->port));
  guint64 port;
  return adw_combo_row_get_selected (settings->type) != settings->saved_type ||
         g_strcmp0 (gtk_editable_get_text (settings->host),
                    settings->saved_host) != 0 ||
         !g_ascii_string_to_unsigned (text, 10, 1, 65535, &port, NULL) ||
         (gint) port != settings->saved_port;
}

static void
set_proxy_apply_state (ProxySettings *settings,
                       gboolean       dirty)
{
  gtk_widget_set_sensitive (settings->apply, dirty);
  if (dirty)
    gtk_widget_add_css_class (settings->apply, "suggested-action");
  else
    gtk_widget_remove_css_class (settings->apply, "suggested-action");
}

static void
refresh_proxy_nav_row (AdwActionRow *row,
                       guint         mode,
                       const gchar  *url)
{
  if (row == NULL)
    return;
  if (mode == 0)
    {
      adw_action_row_set_subtitle (row, _ ("Disabled"));
      return;
    }
  if (mode == 1)
    {
      adw_action_row_set_subtitle (row, _ ("System"));
      return;
    }
  g_autoptr (GUri) uri = url != NULL ? g_uri_parse (url, 0, NULL) : NULL;
  if (uri == NULL)
    {
      adw_action_row_set_subtitle (row, _ ("Invalid configuration"));
      return;
    }
  const gchar *proto =
      g_str_equal (g_uri_get_scheme (uri), "socks5") ? "SOCKS5" : "HTTP";
  const gchar *host = g_uri_get_host (uri);
  gint port = g_uri_get_port (uri);
  gboolean bracket =
      host != NULL && host[0] != '[' && strchr (host, ':') != NULL;
  g_autofree gchar *subtitle =
      bracket ? g_strdup_printf ("%s · [%s]:%d", proto, host, port)
              : g_strdup_printf ("%s · %s:%d", proto, host, port);
  adw_action_row_set_subtitle (row, subtitle);
}

static void
proxy_changed (GObject    *object G_GNUC_UNUSED,
               GParamSpec *pspec G_GNUC_UNUSED,
               gpointer    data)
{
  ProxySettings *settings = data;
  gboolean manual = adw_combo_row_get_selected (settings->mode) == 2;
  gtk_widget_set_visible (GTK_WIDGET (settings->type), manual);
  gtk_widget_set_visible (GTK_WIDGET (settings->host), manual);
  gtk_widget_set_visible (GTK_WIDGET (settings->port), manual);
  g_cancellable_cancel (settings->cancel);
  g_clear_object (&settings->cancel);
  gtk_widget_set_sensitive (settings->test, TRUE);
  set_proxy_apply_state (settings, proxy_is_dirty (settings));
}

typedef struct
{
  SoupMessage   *message;
  GCancellable  *cancel;
  ProxySettings *settings; /* Valid until cancellation on edit or close. */
  guint          timeout;
} ProxyTest;

static gboolean
proxy_timeout (gpointer data)
{
  ProxyTest *test = data;
  test->timeout = 0;
  if (!g_cancellable_is_cancelled (test->cancel))
    {
      gtk_widget_set_sensitive (test->settings->test, TRUE);
      settings_toast (test->settings->test, _ ("Connection timed out"));
      g_cancellable_cancel (test->cancel);
    }
  return G_SOURCE_REMOVE;
}

static void
proxy_test_done (GObject      *source,
                 GAsyncResult *result,
                 gpointer      data)
{
  ProxyTest *test = data;
  g_clear_handle_id (&test->timeout, g_source_remove);
  g_autoptr (GError) error = NULL;
  g_autoptr (GInputStream) stream =
      soup_session_send_finish (SOUP_SESSION (source), result, &error);
  if (!g_cancellable_is_cancelled (test->cancel))
    {
      GtkWidget *button = test->settings->test;
      gtk_widget_set_sensitive (button, TRUE);
      guint status = soup_message_get_status (test->message);
      if (error != NULL)
        {
          settings_toast (button, error->message);
        }
      else if (status == SOUP_STATUS_UNAUTHORIZED ||
               SOUP_STATUS_IS_SUCCESSFUL (status))
        {
          settings_toast (button, _ ("Connection successful"));
        }
      else
        {
          g_autofree gchar *message =
              g_strdup_printf (_ ("Connection failed (HTTP %u)"), status);
          settings_toast (button, message);
        }
    }
  g_object_unref (test->message);
  g_object_unref (test->cancel);
  g_free (test);
}

static void
proxy_clicked (GtkButton *button,
               gpointer   data)
{
  ProxySettings *settings = data;
  guint selected = adw_combo_row_get_selected (settings->mode);
  const gchar *mode = proxy_modes[selected];
  g_autofree gchar *url = NULL;
  if (selected == 2)
    {
      adw_spin_row_update (settings->port);
      gboolean socks = adw_combo_row_get_selected (settings->type) == 1;
      const gchar *scheme = socks ? "socks5" : "http";
      url = proxy_uri (scheme, gtk_editable_get_text (settings->host),
                       adw_spin_row_get_value (settings->port));
      if (url == NULL)
        {
          settings_toast (GTK_WIDGET (button), _ ("Invalid proxy address"));
          return;
        }
    }
  g_autoptr (SoupSession) session = proxy_session_new (mode, url);
  if (GTK_WIDGET (button) == settings->apply)
    {
      const gchar *key = url != NULL ? "proxy_url" : NULL;
      if (!config_set_pair ("proxy_mode", mode, key, url))
        {
          settings_toast (settings->apply, _ ("Failed to save setting"));
          return;
        }
      g_set_object (&app->session, session);
      md_set_proxy_resolver (soup_session_get_proxy_resolver (session),
                             proxy_uses_system_mode (mode));
      settings->saved_mode = selected;
      settings->saved_invalid = FALSE;
      if (selected == 2)
        {
          settings->saved_type = adw_combo_row_get_selected (settings->type);
          g_free (settings->saved_host);
          settings->saved_host =
              g_strdup (gtk_editable_get_text (settings->host));
          settings->saved_port = (gint) adw_spin_row_get_value (settings->port);
        }
      refresh_proxy_nav_row (settings->nav_row, selected, url);
      set_proxy_apply_state (settings, FALSE);
      settings_toast (settings->apply, _ ("Proxy settings applied"));
      return;
    }

  gtk_widget_set_sensitive (settings->test, FALSE);
  g_clear_object (&settings->cancel);
  settings->cancel = g_cancellable_new ();
  ProxyTest *test = g_new0 (ProxyTest, 1);
  test->settings = settings;
  test->cancel = g_object_ref (settings->cancel);
  test->timeout = g_timeout_add_seconds (15, proxy_timeout, test);
  g_autofree gchar *balance_url = deepseek_balance_url ();
  test->message = soup_message_new (SOUP_METHOD_GET, balance_url);
  soup_message_add_flags (test->message, SOUP_MESSAGE_NO_REDIRECT);
  soup_session_send_async (session, test->message, G_PRIORITY_DEFAULT,
                           test->cancel, proxy_test_done, test);
}

void
setup_proxy_settings (GtkBuilder *builder)
{
  ProxySettings *settings = g_new0 (ProxySettings, 1);
  GObject *dialog = gtk_builder_get_object (builder, "settings_dialog");
  g_object_set_data_full (dialog, "proxy-settings", settings,
                          proxy_settings_free);
  settings->nav_row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "proxy_nav_row"));
  settings->mode =
      ADW_COMBO_ROW (gtk_builder_get_object (builder, "proxy_mode"));
  settings->type =
      ADW_COMBO_ROW (gtk_builder_get_object (builder, "proxy_type"));
  settings->host = GTK_EDITABLE (
      gtk_builder_get_object (builder, "proxy_host"));
  settings->port = ADW_SPIN_ROW (
      gtk_builder_get_object (builder, "proxy_port"));
  settings->apply = GTK_WIDGET (
      gtk_builder_get_object (builder, "proxy_apply"));
  settings->test = GTK_WIDGET (gtk_builder_get_object (builder, "proxy_test"));
  bind_subpage_row (builder, ADW_PREFERENCES_DIALOG (dialog), "proxy_nav_row",
                    "proxy_subpage");

  const gchar *modes[] = { _ ("Disabled"), _ ("System"), _ ("Manual"), NULL };
  const gchar *types[] = { "HTTP", "SOCKS5", NULL };
  g_autoptr (GtkStringList) labels = gtk_string_list_new (modes);
  g_autoptr (GtkStringList) protocols = gtk_string_list_new (types);
  adw_combo_row_set_model (settings->mode, G_LIST_MODEL (labels));
  adw_combo_row_set_model (settings->type, G_LIST_MODEL (protocols));
  g_autofree gchar *mode = config_get ("proxy_mode");
  g_autofree gchar *saved = config_get ("proxy_url");
  g_autofree gchar *url = proxy_parse (saved);
  g_autoptr (GUri) uri = url != NULL ? g_uri_parse (url, 0, NULL) : NULL;
  guint selected = 1;
  for (guint i = 0; i < G_N_ELEMENTS (proxy_modes); i++)
    {
      if (g_strcmp0 (mode, proxy_modes[i]) == 0)
        selected = i;
    }
  adw_combo_row_set_selected (settings->mode, selected);
  gboolean socks =
      uri != NULL && g_str_equal (g_uri_get_scheme (uri), "socks5");
  adw_combo_row_set_selected (settings->type, socks);
  const gchar *host = uri != NULL ? g_uri_get_host (uri) : "127.0.0.1";
  gint port = uri != NULL ? g_uri_get_port (uri) : 7890;
  gtk_editable_set_text (settings->host, host);
  adw_spin_row_set_value (settings->port, port);
  gboolean invalid =
      (selected == 2 && uri == NULL) ||
      (mode != NULL && !g_str_equal (mode, proxy_modes[selected]));
  settings->saved_mode = selected;
  settings->saved_type = socks;
  settings->saved_host = g_strdup (host);
  settings->saved_port = port;
  settings->saved_invalid = invalid;
  refresh_proxy_nav_row (settings->nav_row, selected, url);
  proxy_changed (NULL, NULL, settings);
  g_signal_connect (settings->mode, "notify::selected",
                    G_CALLBACK (proxy_changed), settings);
  g_signal_connect (settings->type, "notify::selected",
                    G_CALLBACK (proxy_changed), settings);
  g_signal_connect (settings->host, "notify::text",
                    G_CALLBACK (proxy_changed), settings);
  g_signal_connect (settings->port, "notify::text",
                    G_CALLBACK (proxy_changed), settings);
  g_signal_connect (settings->apply, "clicked", G_CALLBACK (proxy_clicked),
                    settings);
  g_signal_connect (settings->test, "clicked", G_CALLBACK (proxy_clicked),
                    settings);
}

static gboolean
save_selected_choice (AdwComboRow  *row,
                      const gchar  *key,
                      const Choice *choices,
                      guint         count,
                      const gchar  *failure)
{
  guint selected = adw_combo_row_get_selected (row);
  guint saved =
      GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "saved-choice"));
  if (selected >= count || selected == saved)
    return FALSE;
  if (!config_set (key, choices[selected].value))
    {
      adw_combo_row_set_selected (row, saved);
      settings_toast (GTK_WIDGET (row), failure);
      return FALSE;
    }
  g_object_set_data (G_OBJECT (row), "saved-choice",
                     GUINT_TO_POINTER (selected));
  return TRUE;
}

static void
on_theme_selected (GObject    *combo,
                   GParamSpec *pspec G_GNUC_UNUSED,
                   gpointer    data G_GNUC_UNUSED)
{
  AdwComboRow *row = ADW_COMBO_ROW (combo);
  if (save_selected_choice (row, "theme", THEMES, G_N_ELEMENTS (THEMES),
                            _ ("Failed to save theme")))
    {
      apply_theme (THEMES[adw_combo_row_get_selected (row)].value);
    }
}

void
on_language_selected (GObject    *combo,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer    data G_GNUC_UNUSED)
{
  if (save_selected_choice (ADW_COMBO_ROW (combo), "language", LANGUAGES,
                            G_N_ELEMENTS (LANGUAGES),
                            _ ("Failed to save language")))
    {
      settings_toast (GTK_WIDGET (combo),
                      _ ("Restart the app to apply language changes"));
    }
}

void
setup_combo_preference (GtkBuilder   *builder,
                        const gchar  *key,
                        const Choice *choices,
                        guint         count,
                        GCallback     callback)
{
  AdwComboRow *row = ADW_COMBO_ROW (gtk_builder_get_object (builder, key));
  g_autoptr (GtkStringList) model = gtk_string_list_new (NULL);
  g_autofree gchar *saved = config_get (key);
  guint selected = 0;
  for (guint i = 0; i < count; i++)
    {
      gtk_string_list_append (model, _ (choices[i].label));
      if (g_strcmp0 (saved, choices[i].value) == 0)
        selected = i;
    }
  adw_combo_row_set_model (row, G_LIST_MODEL (model));
  adw_combo_row_set_selected (row, selected);
  g_object_set_data (G_OBJECT (row), "saved-choice",
                     GUINT_TO_POINTER (selected));
  g_signal_connect (row, "notify::selected", callback, NULL);
}

gboolean
load_bool_preference (const gchar *key,
                      gboolean     fallback)
{
  g_autofree gchar *saved = config_get (key);
  if (g_strcmp0 (saved, "true") == 0)
    return TRUE;
  if (g_strcmp0 (saved, "false") == 0)
    return FALSE;
  return fallback;
}

static void
on_switch_preference_changed (AdwSwitchRow *row,
                              GParamSpec   *pspec G_GNUC_UNUSED,
                              gpointer      data)
{
  gboolean *saved = data;
  gboolean active = adw_switch_row_get_active (row);
  if (active == *saved)
    return;
  const gchar *key = g_object_get_data (G_OBJECT (row), "config-key");
  if (!config_set (key, active ? "true" : "false"))
    {
      adw_switch_row_set_active (row, *saved);
      settings_toast (GTK_WIDGET (row), _ ("Failed to save setting"));
      return;
    }
  *saved = active;
  if (saved == &app->auto_load_images)
    md_set_auto_load_images (active);
  if (saved == &app->auto_compact)
    refresh_dialog_context_nav (GTK_WIDGET (row));
  refresh_context ();
}

/* The key is static and the setting belongs to the app. */
void
setup_switch_preference (GtkBuilder  *builder,
                         const gchar *key,
                         gboolean    *saved)
{
  AdwSwitchRow *row = ADW_SWITCH_ROW (gtk_builder_get_object (builder, key));
  g_object_set_data (G_OBJECT (row), "config-key", (gpointer) key);
  adw_switch_row_set_active (row, *saved);
  g_signal_connect (row, "notify::active",
                    G_CALLBACK (on_switch_preference_changed), saved);
}

static guint
load_uint_preference (const gchar *key,
                      guint        lower,
                      guint        upper,
                      guint        fallback)
{
  g_autofree gchar *saved = config_get (key);
  guint64 value;
  if (saved == NULL ||
      !g_ascii_string_to_unsigned (saved, 10, lower, upper, &value, NULL))
    {
      return fallback;
    }
  return (guint) value;
}

guint
load_context_threshold (void)
{
  return load_uint_preference (
      "context_threshold", CONTEXT_MIN_THRESHOLD, CONTEXT_MAX_THRESHOLD,
      CONTEXT_DEFAULT_THRESHOLD);
}

guint
load_context_keep_turns (void)
{
  return load_uint_preference ("context_keep_turns", 0, CONTEXT_MAX_KEEP_TURNS,
                               CONTEXT_DEFAULT_KEEP_TURNS);
}

static void
on_uint_preference_changed (AdwSpinRow *row,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer    data)
{
  guint *saved = data;
  guint value = (guint) adw_spin_row_get_value (row);
  if (value == *saved)
    return;
  const gchar *key = g_object_get_data (G_OBJECT (row), "config-key");
  g_autofree gchar *text = g_strdup_printf ("%u", value);
  if (!config_set (key, text))
    {
      adw_spin_row_set_value (row, *saved);
      settings_toast (GTK_WIDGET (row), _ ("Failed to save setting"));
      return;
    }
  *saved = value;
  if (saved == &app->context_threshold || saved == &app->context_keep_turns)
    refresh_dialog_context_nav (GTK_WIDGET (row));
  refresh_context ();
}

/* The key is static and the setting belongs to the app. */
void
setup_uint_preference (GtkBuilder  *builder,
                       const gchar *key,
                       guint       *saved)
{
  AdwSpinRow *row = ADW_SPIN_ROW (gtk_builder_get_object (builder, key));
  g_object_set_data (G_OBJECT (row), "config-key", (gpointer) key);
  adw_spin_row_set_value (row, *saved);
  g_signal_connect (row, "notify::value",
                    G_CALLBACK (on_uint_preference_changed), saved);
}

typedef struct
{
  SoupMessage    *message;
  GCancellable   *cancel;
  UsagePageState *page; /* Borrowed; valid only while cancel is active. */
} BalanceRequest;

/* Cancel before replacing the request or releasing its borrowed page. */
static void
cancel_balance (UsagePageState *page)
{
  g_cancellable_cancel (page->balance_cancel);
  g_clear_object (&page->balance_cancel);
}

static void
usage_page_state_free (gpointer data)
{
  UsagePageState *page = data;
  cancel_balance (page);
  g_clear_pointer (&page->model_rows, g_ptr_array_unref);
  g_free (page);
}

static void
balance_request_free (BalanceRequest *request)
{
  g_clear_object (&request->message);
  g_clear_object (&request->cancel);
  g_free (request);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (BalanceRequest, balance_request_free)

gint64
usage_range_since (const gchar *range,
                   GDateTime   *now)
{
  if (range == NULL || g_str_equal (range, "all") || now == NULL)
    return 0;
  gint days = 0;
  if (g_str_equal (range, "today"))
    days = 0;
  else if (g_str_equal (range, "7d"))
    days = -6;
  else if (g_str_equal (range, "30d"))
    days = -29;
  else
    return 0;

  GTimeZone *tz = g_date_time_get_timezone (now);
  g_autoptr (GDateTime) start = g_date_time_new (
      tz, g_date_time_get_year (now), g_date_time_get_month (now),
      g_date_time_get_day_of_month (now), 0, 0, 0);
  if (start == NULL)
    return 0;
  if (days != 0)
    {
      g_autoptr (GDateTime) shifted = g_date_time_add_days (start, days);
      g_clear_pointer (&start, g_date_time_unref);
      start = g_steal_pointer (&shifted);
    }
  gint64 unix_sec = start != NULL ? g_date_time_to_unix (start) : 0;
  return unix_sec > 0 ? unix_sec * 1000 : 0;
}

static void
balance_info_free (gpointer data)
{
  BalanceInfo *info = data;
  g_free (info->currency);
  g_free (info->total);
  g_free (info->topped_up);
  g_free (info->granted);
  g_free (info);
}

void
balance_data_free (BalanceData *data)
{
  if (data == NULL)
    return;
  g_clear_pointer (&data->items, g_ptr_array_unref);
  g_free (data);
}

static gboolean
balance_amount_nonzero (const gchar *amount)
{
  if (amount == NULL || !*amount)
    return FALSE;
  gchar *end = NULL;
  gdouble value = g_ascii_strtod (amount, &end);
  return end != amount && *end == '\0' ? value != 0.0 : TRUE;
}

static gchar *
format_currency_amount (const gchar *currency,
                        const gchar *amount)
{
  if (g_strcmp0 (currency, "CNY") == 0)
    return g_strdup_printf ("¥%s", amount);
  if (g_strcmp0 (currency, "USD") == 0)
    return g_strdup_printf ("$%s", amount);
  return g_strdup_printf ("%s %s", amount, currency);
}

/* Return owned parsed balance details, or NULL on invalid payload. */
BalanceData *
parse_balance_data (GBytes *bytes)
{
  gsize len;
  const gchar *raw = g_bytes_get_data (bytes, &len);
  if (len == 0 || len > BALANCE_MAX_BYTES || memchr (raw, '\0', len) != NULL)
    return NULL;
  g_autoptr (JsonObject) root = parse_response (raw, len);
  if (root == NULL)
    return NULL;
  JsonNode *avail_node = json_object_get_member (root, "is_available");
  if (avail_node == NULL || !JSON_NODE_HOLDS_VALUE (avail_node) ||
      json_node_get_value_type (avail_node) != G_TYPE_BOOLEAN)
    {
      return NULL;
    }
  JsonArray *infos = member_array (root, "balance_infos");
  if (infos == NULL)
    return NULL;

  g_autoptr (BalanceData) data = g_new0 (BalanceData, 1);
  data->available = json_node_get_boolean (avail_node);
  data->items = g_ptr_array_new_with_free_func (balance_info_free);

  guint count = json_array_get_length (infos);
  for (guint i = 0; i < count; i++)
    {
      JsonNode *item = json_array_get_element (infos, i);
      if (!JSON_NODE_HOLDS_OBJECT (item))
        return NULL;
      JsonObject *obj = json_node_get_object (item);
      const gchar *currency = member_string (obj, "currency");
      const gchar *total = member_string (obj, "total_balance");
      if (currency == NULL || !*currency || total == NULL || !*total)
        return NULL;
      const gchar *topped = member_string (obj, "topped_up_balance");
      const gchar *granted = member_string (obj, "granted_balance");
      BalanceInfo *info = g_new0 (BalanceInfo, 1);
      info->currency = g_strdup (currency);
      info->total = g_strdup (total);
      if (topped != NULL && *topped && granted != NULL && *granted)
        {
          info->topped_up = g_strdup (topped);
          info->granted = g_strdup (granted);
        }
      info->non_zero = balance_amount_nonzero (total);
      g_ptr_array_add (data->items, info);
    }
  return g_steal_pointer (&data);
}

static void
set_balance_status (UsagePageState *page,
                    const gchar    *message,
                    gboolean        is_error)
{
  gtk_flow_box_remove_all (GTK_FLOW_BOX (page->balance_items));
  gtk_widget_set_visible (page->balance_items, FALSE);
  gtk_widget_set_visible (page->balance_badge, FALSE);
  gtk_label_set_text (GTK_LABEL (page->balance_status), message);
  if (is_error)
    {
      gtk_widget_remove_css_class (page->balance_status, "dimmed");
      gtk_widget_add_css_class (page->balance_status, "error");
    }
  else
    {
      gtk_widget_remove_css_class (page->balance_status, "error");
      gtk_widget_add_css_class (page->balance_status, "dimmed");
    }
  gtk_widget_set_visible (page->balance_status, TRUE);
}

void
render_balance_data (UsagePageState    *page,
                     const BalanceData *data)
{
  gtk_flow_box_remove_all (GTK_FLOW_BOX (page->balance_items));
  gtk_widget_set_visible (page->balance_badge, !data->available);
  if (data->items->len == 0)
    {
      gtk_label_set_text (GTK_LABEL (page->balance_status),
                          _ ("No balance data"));
      gtk_widget_remove_css_class (page->balance_status, "error");
      gtk_widget_add_css_class (page->balance_status, "dimmed");
      gtk_widget_set_visible (page->balance_status, TRUE);
      gtk_widget_set_visible (page->balance_items, FALSE);
      return;
    }

  gtk_widget_set_visible (page->balance_status, FALSE);
  gtk_widget_set_visible (page->balance_items, TRUE);

  gboolean has_nonzero = FALSE;
  for (guint i = 0; i < data->items->len; i++)
    {
      const BalanceInfo *info = g_ptr_array_index (data->items, i);
      if (info->non_zero)
        {
          has_nonzero = TRUE;
          break;
        }
    }

  /* Place non-zero balances first while preserving API order in each group. */
  for (guint pass = 0; pass < 2; pass++)
    {
      gboolean want_nonzero = pass == 0;
      for (guint i = 0; i < data->items->len; i++)
        {
          const BalanceInfo *info = g_ptr_array_index (data->items, i);
          if (info->non_zero != want_nonzero)
            continue;
          GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
          gtk_widget_set_valign (col, GTK_ALIGN_START);
          gtk_widget_set_halign (col, GTK_ALIGN_START);

          g_autofree gchar *total_fmt =
              format_currency_amount (info->currency, info->total);
          GtkWidget *amount = gtk_label_new (total_fmt);
          gtk_label_set_xalign (GTK_LABEL (amount), 0);
          gtk_label_set_wrap (GTK_LABEL (amount), TRUE);
          gtk_label_set_wrap_mode (GTK_LABEL (amount), PANGO_WRAP_WORD_CHAR);
          gtk_widget_add_css_class (amount, "usage-balance-amount");
          gtk_widget_add_css_class (amount, "numeric");
          if (has_nonzero && !info->non_zero)
            gtk_widget_add_css_class (amount, "zero");
          gtk_box_append (GTK_BOX (col), amount);

          if (info->topped_up != NULL && info->granted != NULL)
            {
              g_autofree gchar *top_fmt =
                  format_currency_amount (info->currency, info->topped_up);
              g_autofree gchar *grant_fmt =
                  format_currency_amount (info->currency, info->granted);
              g_autofree gchar *detail = g_strdup_printf (
                  _ ("Topped up %s · Granted %s"), top_fmt, grant_fmt);
              GtkWidget *sub = gtk_label_new (detail);
              gtk_label_set_xalign (GTK_LABEL (sub), 0);
              gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
              gtk_label_set_wrap_mode (GTK_LABEL (sub), PANGO_WRAP_WORD_CHAR);
              gtk_widget_add_css_class (sub, "caption");
              gtk_widget_add_css_class (sub, "dimmed");
              gtk_widget_add_css_class (sub, "numeric");
              gtk_box_append (GTK_BOX (col), sub);
            }

          GtkWidget *child = gtk_flow_box_child_new ();
          gtk_widget_set_can_focus (child, FALSE);
          gtk_widget_set_focusable (child, FALSE);
          gtk_flow_box_child_set_child (GTK_FLOW_BOX_CHILD (child), col);
          gtk_flow_box_append (GTK_FLOW_BOX (page->balance_items), child);
        }
    }
}

static void
set_balance_loading (UsagePageState *page,
                     gboolean        loading)
{
  gtk_widget_set_visible (page->balance_spinner, loading);
  if (loading)
    gtk_spinner_start (GTK_SPINNER (page->balance_spinner));
  else
    gtk_spinner_stop (GTK_SPINNER (page->balance_spinner));
  gtk_widget_set_sensitive (page->balance_refresh, !loading);
}

static void
reset_balance_state (UsagePageState *page)
{
  cancel_balance (page);
  page->balance_loaded = FALSE;
  set_balance_loading (page, FALSE);
  set_balance_status (page,
                      app->api_key != NULL ? _ ("Click refresh to check")
                                           : _ ("API key not configured"),
                      FALSE);
}

static void
balance_done (GObject      *source,
              GAsyncResult *result,
              gpointer      data)
{
  g_autoptr (BalanceRequest) request = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = soup_send_bounded_finish (
      SOUP_SESSION (source), result, &error);
  if (g_cancellable_is_cancelled (request->cancel) || app == NULL ||
      app->closing)
    {
      return;
    }

  UsagePageState *page = request->page;
  g_clear_object (&page->balance_cancel);
  set_balance_loading (page, FALSE);

  if (bytes == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE))
        {
          set_balance_status (page,
                              _ ("Failed to check balance: invalid response"),
                              TRUE);
          return;
        }
      g_autofree gchar *msg = g_strdup_printf (
          _ ("Failed to check balance: %s"),
          error != NULL ? error->message : _ ("Request failed"));
      set_balance_status (page, msg, TRUE);
      return;
    }
  guint status = soup_message_get_status (request->message);
  if (status != SOUP_STATUS_OK)
    {
      const gchar *phrase = soup_status_get_phrase (status);
      g_autofree gchar *msg = g_strdup_printf (
          _ ("Failed to check balance: HTTP %u %s"), status,
          phrase != NULL ? phrase : "");
      set_balance_status (page, msg, TRUE);
      return;
    }
  g_autoptr (BalanceData) parsed = parse_balance_data (bytes);
  if (parsed == NULL)
    {
      set_balance_status (page,
                          _ ("Failed to check balance: invalid response"),
                          TRUE);
      return;
    }
  page->balance_loaded = TRUE;
  render_balance_data (page, parsed);
}

void
fetch_balance_url (UsagePageState *page,
                   const gchar    *url)
{
  if (app == NULL || app->api_key == NULL)
    {
      set_balance_status (page, _ ("API key not configured"), FALSE);
      return;
    }
  if (app->session == NULL)
    return;

  cancel_balance (page);

  g_autoptr (BalanceRequest) request = g_new0 (BalanceRequest, 1);
  request->message = soup_message_new (SOUP_METHOD_GET, url);
  soup_message_add_flags (request->message, SOUP_MESSAGE_NO_REDIRECT);
  g_autofree gchar *auth = g_strdup_printf ("Bearer %s", app->api_key);
  SoupMessageHeaders *headers =
      soup_message_get_request_headers (request->message);
  soup_message_headers_append (headers, "Authorization", auth);
  soup_message_headers_append (headers, "Accept", "application/json");
  request->cancel = g_cancellable_new ();
  request->page = page;
  page->balance_cancel = g_object_ref (request->cancel);

  set_balance_loading (page, TRUE);
  set_balance_status (page, _ ("Checking balance…"), FALSE);
  SoupMessage *message = request->message;
  GCancellable *cancel = request->cancel;
  soup_send_bounded_async (app->session, message, BALANCE_MAX_BYTES, cancel,
                           balance_done, g_steal_pointer (&request));
}

static void
cairo_rounded_pill (cairo_t *cr,
                    gdouble  x,
                    gdouble  y,
                    gdouble  width,
                    gdouble  height,
                    gdouble  radius)
{
  if (width <= 0 || height <= 0)
    return;
  gdouble r = MIN (radius, MIN (width, height) / 2.0);
  cairo_new_sub_path (cr);
  cairo_arc (cr, x + width - r, y + r, r, -G_PI / 2, 0);
  cairo_arc (cr, x + width - r, y + height - r, r, 0, G_PI / 2);
  cairo_arc (cr, x + r, y + height - r, r, G_PI / 2, G_PI);
  cairo_arc (cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path (cr);
}

static void
draw_usage_comp_bar (GtkDrawingArea *area,
                     cairo_t        *cr,
                     int             width,
                     int             height,
                     gpointer        data)
{
  UsagePageState *page = data;
  if (width <= 0 || height <= 0)
    return;

  GdkRGBA fg;
  gtk_widget_get_color (GTK_WIDGET (area), &fg);
  cairo_rounded_pill (cr, 0, 0, width, height, height / 2.0);
  cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, fg.alpha * 0.08);
  cairo_fill (cr);

  gint64 values[4] = { page->comp_hit, page->comp_miss, page->comp_out,
                       page->comp_reason };
  GtkWidget *swatches[4] = { page->usage_swatch_hit, page->usage_swatch_miss,
                             page->usage_swatch_out,
                             page->usage_swatch_reason };
  gint64 total = 0;
  guint non_zero = 0;
  for (guint i = 0; i < 4; i++)
    {
      if (values[i] > 0)
        {
          total += values[i];
          non_zero++;
        }
    }
  if (total <= 0)
    return;

  const gdouble gap = 2.0;
  gdouble avail = width - gap * (non_zero - 1);
  if (avail <= 0)
    return;

  gdouble widths[4] = { 0 };
  for (guint i = 0; i < 4; i++)
    {
      if (values[i] > 0)
        widths[i] = avail * ((gdouble) values[i] / (gdouble) total);
    }

  /* Keep tiny non-zero slices visible while preserving total bar width. */
  const gdouble min_seg = 4.0;
  if (avail >= min_seg * non_zero)
    {
      gdouble deficit = 0.0;
      gdouble spare = 0.0;
      for (guint i = 0; i < 4; i++)
        {
          if (values[i] <= 0)
            continue;
          if (widths[i] < min_seg)
            {
              deficit += min_seg - widths[i];
              widths[i] = min_seg;
            }
          else
            {
              spare += widths[i] - min_seg;
            }
        }
      if (deficit > 0 && spare > 0)
        {
          for (guint i = 0; i < 4; i++)
            {
              if (values[i] > 0 && widths[i] > min_seg)
                widths[i] -= deficit * ((widths[i] - min_seg) / spare);
            }
        }
    }

  cairo_save (cr);
  cairo_rounded_pill (cr, 0, 0, width, height, height / 2.0);
  cairo_clip (cr);

  gdouble x = 0.0;
  for (guint i = 0; i < 4; i++)
    {
      if (values[i] <= 0)
        continue;
      GdkRGBA seg_color;
      gtk_widget_get_color (swatches[i], &seg_color);
      gdk_cairo_set_source_rgba (cr, &seg_color);
      cairo_rectangle (cr, x, 0, widths[i], height);
      cairo_fill (cr);
      x += widths[i] + gap;
    }
  cairo_restore (cr);
}

static void
draw_model_share_bar (GtkDrawingArea *area,
                      cairo_t        *cr,
                      int             width,
                      int             height,
                      gpointer        data)
{
  if (width <= 0 || height <= 0)
    return;
  gdouble fraction = *(const gdouble *) data;

  GdkRGBA fg;
  gtk_widget_get_color (gtk_widget_get_parent (GTK_WIDGET (area)), &fg);
  cairo_rounded_pill (cr, 0, 0, width, height, height / 2.0);
  cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, fg.alpha * 0.08);
  cairo_fill (cr);

  if (fraction <= 0.0)
    return;
  gdouble fill_w = CLAMP (width * fraction, 4.0, (gdouble) width);
  GdkRGBA accent;
  gtk_widget_get_color (GTK_WIDGET (area), &accent);
  cairo_rounded_pill (cr, 0, 0, fill_w, height, height / 2.0);
  gdk_cairo_set_source_rgba (cr, &accent);
  cairo_fill (cr);
}

static void
add_model_metric (GtkFlowBox  *metrics,
                  const gchar *label_text,
                  const gchar *value_text)
{
  GtkWidget *pair = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_can_focus (pair, FALSE);
  gtk_widget_set_can_target (pair, FALSE);

  GtkWidget *label = gtk_label_new (label_text);
  gtk_widget_add_css_class (label, "usage-metric-label");
  gtk_box_append (GTK_BOX (pair), label);

  GtkWidget *value = gtk_label_new (value_text);
  gtk_widget_add_css_class (value, "usage-metric-value");
  gtk_widget_add_css_class (value, "numeric");
  gtk_box_append (GTK_BOX (pair), value);

  GtkWidget *child = gtk_flow_box_child_new ();
  gtk_widget_set_can_focus (child, FALSE);
  gtk_widget_set_focusable (child, FALSE);
  gtk_flow_box_child_set_child (GTK_FLOW_BOX_CHILD (child), pair);
  gtk_flow_box_append (metrics, child);
}

static GtkWidget *
build_model_usage_row (const ModelUsage *entry,
                       gint64            grand_total)
{
  const UsageSummary *m = &entry->totals;
  gint64 m_total = m->prompt_tokens + m->completion_tokens;

  GtkWidget *row = gtk_list_box_row_new ();
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_widget_set_focusable (row, FALSE);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (box, "usage-model-row");

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *name = gtk_label_new (model_display_name (entry->model));
  gtk_label_set_xalign (GTK_LABEL (name), 0);
  gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (name, TRUE);
  gtk_widget_add_css_class (name, "heading");
  gtk_box_append (GTK_BOX (top), name);

  GtkWidget *right = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_valign (right, GTK_ALIGN_CENTER);

  g_autofree gchar *m_total_str = format_int64_grouped (m_total);
  GtkWidget *total_label = gtk_label_new (m_total_str);
  gtk_widget_add_css_class (total_label, "usage-model-total");
  gtk_widget_add_css_class (total_label, "numeric");
  gtk_box_append (GTK_BOX (right), total_label);

  if (grand_total > 0)
    {
      g_autofree gchar *share_str =
          g_strdup_printf ("%u%%", usage_percent (m_total, grand_total));
      GtkWidget *badge = gtk_label_new (share_str);
      gtk_widget_add_css_class (badge, "usage-share-badge");
      gtk_widget_add_css_class (badge, "numeric");
      gtk_box_append (GTK_BOX (right), badge);
    }
  gtk_box_append (GTK_BOX (top), right);
  gtk_box_append (GTK_BOX (box), top);

  gdouble *fraction = g_new0 (gdouble, 1);
  if (grand_total > 0 && m_total > 0)
    *fraction = (gdouble) m_total / (gdouble) grand_total;
  GtkWidget *bar = gtk_drawing_area_new ();
  gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (bar), 5);
  gtk_widget_set_hexpand (bar, TRUE);
  gtk_widget_set_can_focus (bar, FALSE);
  gtk_widget_set_can_target (bar, FALSE);
  gtk_widget_add_css_class (bar, "usage-model-bar");
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (bar), draw_model_share_bar,
                                  fraction, g_free);
  gtk_box_append (GTK_BOX (box), bar);

  GtkWidget *metrics = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (metrics), GTK_SELECTION_NONE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (metrics), 1);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (metrics), 5);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (metrics), 11);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (metrics), 4);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (metrics), FALSE);
  gtk_widget_add_css_class (metrics, "usage-model-metrics");

  g_autofree gchar *m_req = format_int64_grouped (m->requests);
  add_model_metric (GTK_FLOW_BOX (metrics), C_ ("usage-metric", "Requests"),
                    m_req);

  g_autofree gchar *m_in = format_int64_grouped (m->prompt_tokens);
  add_model_metric (GTK_FLOW_BOX (metrics), _ ("Input"), m_in);

  if (m->prompt_tokens > 0)
    {
      g_autofree gchar *m_cache = g_strdup_printf (
          "%u%%", usage_percent (m->cache_hit_tokens, m->prompt_tokens));
      add_model_metric (GTK_FLOW_BOX (metrics), _ ("Cached"), m_cache);
    }

  g_autofree gchar *m_out = format_int64_grouped (m->completion_tokens);
  add_model_metric (GTK_FLOW_BOX (metrics), _ ("Output"), m_out);

  if (m->reasoning_tokens > 0)
    {
      g_autofree gchar *m_reason = format_int64_grouped (m->reasoning_tokens);
      add_model_metric (GTK_FLOW_BOX (metrics), _ ("Reasoning"), m_reason);
    }

  gtk_box_append (GTK_BOX (box), metrics);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
  return row;
}

static void
refresh_usage_page (UsagePageState *page)
{
  if (app == NULL || app->db == NULL || page == NULL)
    return;
  guint selected = page->usage_range_index;
  const gchar *range =
      selected < G_N_ELEMENTS (USAGE_RANGES) ? USAGE_RANGES[selected].value
                                             : "all";
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  gint64 since = usage_range_since (range, now);

  UsageSummary totals = { 0 };
  g_autoptr (GPtrArray) models = NULL;
  g_autoptr (GError) error = NULL;
  if (!store_query_usage (app->db, since, NULL, &totals, &models, &error))
    {
      g_warning ("cannot query usage: %s", error->message);
      return;
    }

  gint64 grand_total = totals.prompt_tokens + totals.completion_tokens;
  g_autofree gchar *total_val = format_int64_grouped (grand_total);
  gtk_label_set_text (page->usage_total_value, total_val);
  if (grand_total > 0)
    {
      guint in_pct = usage_percent (totals.prompt_tokens, grand_total);
      g_autofree gchar *sub =
          g_strdup_printf (_ ("In %u%% · Out %u%%"), in_pct, 100 - in_pct);
      gtk_label_set_text (page->usage_total_sub, sub);
    }
  else
    {
      gtk_label_set_text (page->usage_total_sub, _ ("No usage yet"));
    }

  g_autofree gchar *req_val = format_int64_grouped (totals.requests);
  gtk_label_set_text (page->usage_requests_value, req_val);
  if (totals.requests > 0)
    {
      g_autofree gchar *chat_num = format_int64_grouped (totals.chat_requests);
      g_autofree gchar *sum_num =
          format_int64_grouped (totals.summary_requests);
      g_autofree gchar *titles = format_int64_grouped (
          totals.requests - totals.chat_requests - totals.summary_requests);
      g_autofree gchar *sub = g_strdup_printf (
          _ ("%s chat · %s comp. · %s title"), chat_num, sum_num, titles);
      gtk_label_set_text (page->usage_requests_sub, sub);
    }
  else
    {
      gtk_label_set_text (page->usage_requests_sub, _ ("No requests"));
    }

  gint64 hit = totals.cache_hit_tokens;
  gint64 miss = totals.cache_miss_tokens;
  gint64 reason = totals.reasoning_tokens;
  gint64 reason_clamped = CLAMP (reason, 0, totals.completion_tokens);
  gint64 reg_out = MAX (0, totals.completion_tokens - reason_clamped);

  if (totals.prompt_tokens > 0)
    {
      g_autofree gchar *rate = g_strdup_printf (
          "%u%%", usage_percent (hit, totals.prompt_tokens));
      g_autofree gchar *hit_str = format_int64_grouped (hit);
      g_autofree gchar *sub = g_strdup_printf (_ ("%s cached"), hit_str);
      gtk_label_set_text (page->usage_cache_value, rate);
      gtk_label_set_text (page->usage_cache_sub, sub);
    }
  else
    {
      gtk_label_set_text (page->usage_cache_value, "—");
      gtk_label_set_text (page->usage_cache_sub, _ ("No input"));
    }

  g_autofree gchar *in_str = format_int64_grouped (totals.prompt_tokens);
  g_autofree gchar *out_str = format_int64_grouped (totals.completion_tokens);
  g_autofree gchar *summary =
      g_strdup_printf (_ ("Input %s · Output %s"), in_str, out_str);
  gtk_label_set_text (page->usage_comp_summary, summary);

  g_autofree gchar *hit_val = format_int64_grouped (hit);
  g_autofree gchar *miss_val = format_int64_grouped (miss);
  g_autofree gchar *reg_val = format_int64_grouped (reg_out);
  g_autofree gchar *reason_val = format_int64_grouped (reason);
  gtk_label_set_text (page->usage_hit_value, hit_val);
  gtk_label_set_text (page->usage_miss_value, miss_val);
  gtk_label_set_text (page->usage_out_value, reg_val);
  gtk_label_set_text (page->usage_reason_value, reason_val);

  page->comp_hit = MAX (0, hit);
  page->comp_miss = MAX (0, miss);
  page->comp_out = MAX (0, reg_out);
  page->comp_reason = MAX (0, reason);
  gtk_widget_queue_draw (page->usage_comp_bar);

  for (guint i = 0; i < page->model_rows->len; i++)
    {
      adw_preferences_group_remove (page->models_group,
                                    g_ptr_array_index (page->model_rows, i));
    }
  g_ptr_array_set_size (page->model_rows, 0);

  if (models->len == 0)
    {
      GtkWidget *empty = adw_action_row_new ();
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (empty),
                                     _ ("No usage recorded"));
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (empty), FALSE);
      gtk_widget_set_sensitive (empty, FALSE);
      adw_preferences_group_add (page->models_group, empty);
      g_ptr_array_add (page->model_rows, empty);
    }
  else
    {
      for (guint i = 0; i < models->len; i++)
        {
          const ModelUsage *entry = g_ptr_array_index (models, i);
          GtkWidget *row = build_model_usage_row (entry, grand_total);
          adw_preferences_group_add (page->models_group, row);
          g_ptr_array_add (page->model_rows, row);
        }
    }

  gint64 all_requests = totals.requests;
  if (since > 0)
    {
      UsageSummary all_totals = { 0 };
      if (store_query_usage (app->db, 0, NULL, &all_totals, NULL, NULL))
        all_requests = all_totals.requests;
    }
  gboolean pending = app->usage.pending != NULL && app->usage.pending->len > 0;
  gtk_widget_set_sensitive (page->clear_usage, all_requests > 0 || pending);
}

static void
on_usage_range_toggled (GtkToggleButton *button,
                        gpointer         data)
{
  if (!gtk_toggle_button_get_active (button))
    return;
  UsagePageState *page = data;
  guint index =
      GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "range-index"));
  if (index == page->usage_range_index)
    return;
  page->usage_range_index = index;
  refresh_usage_page (page);
}

static void
on_balance_refresh_clicked (GtkButton *button G_GNUC_UNUSED,
                            gpointer   data)
{
  UsagePageState *page = data;
  if (app->api_key == NULL)
    {
      settings_toast (GTK_WIDGET (page->dialog),
                      _ ("DeepSeek API key required"));
      set_balance_status (page, _ ("API key not configured"), FALSE);
      return;
    }
  g_autofree gchar *balance_url = deepseek_balance_url ();
  fetch_balance_url (page, balance_url);
}

void
on_clear_usage_response (AdwAlertDialog *alert G_GNUC_UNUSED,
                         const gchar    *response,
                         gpointer        data)
{
  if (!g_str_equal (response, "clear"))
    return;
  UsagePageState *page = g_object_get_data (G_OBJECT (data), "usage-page");
  if (page == NULL)
    return;
  pause_search_for_write ();
  g_autoptr (GError) error = NULL;
  if (!store_clear_usage (app->db, &error))
    {
      g_warning ("cannot clear usage: %s", error->message);
      settings_toast (GTK_WIDGET (page->dialog),
                      _ ("Failed to clear usage history"));
      return;
    }
  if (app->usage.pending != NULL)
    g_ptr_array_set_size (app->usage.pending, 0);
  g_clear_handle_id (&app->usage.retry_source, g_source_remove);
  refresh_usage_page (page);
  refresh_chat_usage ();
  settings_toast (GTK_WIDGET (page->dialog), _ ("Usage history cleared"));
}

static void
on_clear_usage_clicked (GtkButton *button G_GNUC_UNUSED,
                        gpointer   data)
{
  UsagePageState *page = data;
  AdwDialog *alert = adw_alert_dialog_new (
      _ ("Clear usage history?"),
      _ ("Recorded request and token statistics will be permanently removed. "
         "Conversations will not be deleted."));
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (alert), "cancel",
                                  _ ("Cancel"), "clear", _ ("Clear"), NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (alert), "clear",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "cancel");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (alert), "cancel");
  g_signal_connect_object (alert, "response",
                           G_CALLBACK (on_clear_usage_response), page->dialog,
                           0);
  adw_dialog_present (alert, GTK_WIDGET (page->dialog));
}

static void
on_settings_page_changed (GObject    *dialog,
                          GParamSpec *pspec G_GNUC_UNUSED,
                          gpointer    data)
{
  UsagePageState *page = data;
  const gchar *name =
      adw_preferences_dialog_get_visible_page_name (
          ADW_PREFERENCES_DIALOG (dialog));
  if (g_strcmp0 (name, "usage") != 0)
    return;
  refresh_usage_page (page);
  if (!page->balance_loaded && page->balance_cancel == NULL &&
      app->api_key != NULL)
    {
      g_autofree gchar *balance_url = deepseek_balance_url ();
      fetch_balance_url (page, balance_url);
    }
}

UsagePageState *
setup_usage_page (GtkBuilder           *builder,
                  AdwPreferencesDialog *dialog)
{
  UsagePageState *page = g_new0 (UsagePageState, 1);
  page->dialog = dialog;
  page->balance_badge =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_badge"));
  page->balance_status =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_status"));
  page->balance_items =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_items"));
  page->balance_spinner =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_spinner"));
  page->balance_refresh =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_refresh"));
  page->usage_range_box =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_range_box"));
  page->usage_total_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_total_value"));
  page->usage_total_sub = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_total_sub"));
  page->usage_requests_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_requests_value"));
  page->usage_requests_sub = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_requests_sub"));
  page->usage_cache_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_cache_value"));
  page->usage_cache_sub = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_cache_sub"));
  page->usage_comp_summary = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_comp_summary"));
  page->usage_comp_bar =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_comp_bar"));
  page->usage_swatch_hit =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_swatch_hit"));
  page->usage_swatch_miss =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_swatch_miss"));
  page->usage_swatch_out =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_swatch_out"));
  page->usage_swatch_reason =
      GTK_WIDGET (gtk_builder_get_object (builder, "usage_swatch_reason"));
  page->usage_hit_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_hit_value"));
  page->usage_miss_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_miss_value"));
  page->usage_out_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_out_value"));
  page->usage_reason_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_reason_value"));
  page->models_group = ADW_PREFERENCES_GROUP (
      gtk_builder_get_object (builder, "usage_models_group"));
  page->clear_usage =
      GTK_WIDGET (gtk_builder_get_object (builder, "clear_usage"));
  page->model_rows = g_ptr_array_new ();

  GtkToggleButton *group = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (USAGE_RANGES); i++)
    {
      GtkWidget *button =
          gtk_toggle_button_new_with_label (_ (USAGE_RANGES[i].label));
      gtk_widget_set_tooltip_text (button, _ (USAGE_RANGES[i].tooltip));
      gtk_widget_add_css_class (button, "usage-range-btn");
      g_object_set_data (G_OBJECT (button), "range-index",
                         GUINT_TO_POINTER (i));
      if (group != NULL)
        gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (button), group);
      else
        group = GTK_TOGGLE_BUTTON (button);
      if (i == 0)
        gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
      g_signal_connect (button, "toggled",
                        G_CALLBACK (on_usage_range_toggled), page);
      gtk_box_append (GTK_BOX (page->usage_range_box), button);
    }

  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (page->usage_comp_bar),
                                  draw_usage_comp_bar, page, NULL);
  reset_balance_state (page);

  g_object_set_data_full (G_OBJECT (dialog), "usage-page", page,
                          usage_page_state_free);
  g_signal_connect (page->balance_refresh, "clicked",
                    G_CALLBACK (on_balance_refresh_clicked), page);
  g_signal_connect (page->clear_usage, "clicked",
                    G_CALLBACK (on_clear_usage_clicked), page);
  g_signal_connect (dialog, "notify::visible-page-name",
                    G_CALLBACK (on_settings_page_changed), page);
  g_signal_connect_swapped (dialog, "closed", G_CALLBACK (cancel_balance),
                            page);

  refresh_usage_page (page);
  return page;
}

void
on_settings_key_apply (AdwEntryRow *row,
                       gpointer     data G_GNUC_UNUSED)
{
  if (!*gtk_editable_get_text (GTK_EDITABLE (row)))
    {
      settings_toast (GTK_WIDGET (row), _ ("API key cannot be empty"));
      return;
    }
  g_autofree gchar *previous_key = g_strdup (app->api_key);
  if (save_api_key (gtk_editable_get_text (GTK_EDITABLE (row))))
    {
      GtkWidget *dialog = gtk_widget_get_ancestor (
          GTK_WIDGET (row), ADW_TYPE_PREFERENCES_DIALOG);
      UsagePageState *page =
          dialog != NULL ? g_object_get_data (G_OBJECT (dialog), "usage-page")
                         : NULL;
      if (page != NULL && g_strcmp0 (previous_key, app->api_key) != 0)
        reset_balance_state (page);
      settings_toast (GTK_WIDGET (row), _ ("API key saved"));
    }
  else
    {
      settings_toast (GTK_WIDGET (row), _ ("Failed to save API key"));
    }
}

static void
on_settings_deepseek_url_apply (AdwEntryRow *row,
                                gpointer     data G_GNUC_UNUSED)
{
  g_autofree gchar *previous_url = g_strdup (deepseek_base_url ());
  gboolean invalid = FALSE;
  if (save_deepseek_url (gtk_editable_get_text (GTK_EDITABLE (row)), &invalid))
    {
      const gchar *active = deepseek_base_url ();
      if (!g_str_equal (gtk_editable_get_text (GTK_EDITABLE (row)), active))
        gtk_editable_set_text (GTK_EDITABLE (row), active);
      GtkWidget *dialog = gtk_widget_get_ancestor (
          GTK_WIDGET (row), ADW_TYPE_PREFERENCES_DIALOG);
      UsagePageState *page =
          dialog != NULL ? g_object_get_data (G_OBJECT (dialog), "usage-page")
                         : NULL;
      if (page != NULL && g_strcmp0 (previous_url, active) != 0)
        reset_balance_state (page);
      settings_toast (GTK_WIDGET (row), _ ("Base URL saved"));
    }
  else if (invalid)
    {
      settings_toast (GTK_WIDGET (row),
                      _ ("Use HTTPS or a local HTTP address"));
    }
  else
    {
      settings_toast (GTK_WIDGET (row), _ ("Failed to save settings"));
    }
}

static PangoFontDescription *
default_font (GtkWidget         *widget,
              const FontSetting *setting)
{
  g_autoptr (PangoFontDescription) desc =
      pango_font_description_from_string (setting->default_family);
  g_autoptr (PangoFont) font =
      pango_context_load_font (gtk_widget_get_pango_context (widget), desc);
  if (font != NULL)
    {
      g_clear_pointer (&desc, pango_font_description_free);
      desc = pango_font_describe (font);
    }
  return g_steal_pointer (&desc);
}

static gboolean
font_reset_visible (GBinding     *binding,
                    const GValue *value,
                    GValue       *visible,
                    gpointer      data)
{
  const FontSetting *setting = data;
  g_autoptr (GObject) source = g_binding_dup_source (binding);
  if (source == NULL)
    return FALSE;
  g_autoptr (PangoFontDescription) fallback =
      default_font (GTK_WIDGET (source), setting);
  const PangoFontDescription *font = g_value_get_boxed (value);
  const gchar *family =
      font != NULL ? pango_font_description_get_family (font) : NULL;
  const gchar *default_family = pango_font_description_get_family (fallback);
  g_value_set_boolean (visible,
                       family != NULL &&
                           g_ascii_strcasecmp (family, default_family) != 0);
  return TRUE;
}

static gboolean
font_size_reset_visible (GBinding     *binding G_GNUC_UNUSED,
                         const GValue *value,
                         GValue       *visible,
                         gpointer      data)
{
  const FontSetting *setting = data;
  g_value_set_boolean (visible,
                       g_value_get_double (value) != setting->default_size);
  return TRUE;
}

static gboolean
reflow_fonts (gpointer window)
{
  if (app != NULL && app->window == window && !app->closing)
    refresh_message_fonts ();
  return G_SOURCE_REMOVE;
}

static gboolean
on_font_tick (GtkWidget     *window,
              GdkFrameClock *clock G_GNUC_UNUSED,
              gpointer       data G_GNUC_UNUSED)
{
  /* The tick precedes GTK's layout pass. Measure in the following idle
     so Pango sees the new font even when the window was previously hidden. */
  g_object_set_data (G_OBJECT (window), "font-tick-pending", NULL);
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, reflow_fonts,
                   g_object_ref (window), g_object_unref);
  return G_SOURCE_REMOVE;
}

static void
apply_font_setting (const FontSetting *setting)
{
  refresh_font_css ();
  if (setting == &FONT_SETTINGS[0] && app != NULL && app->window != NULL &&
      g_object_get_data (G_OBJECT (app->window), "font-tick-pending") == NULL)
    {
      g_object_set_data (G_OBJECT (app->window), "font-tick-pending",
                         GINT_TO_POINTER (1));
      gtk_widget_add_tick_callback (app->window, on_font_tick, NULL, NULL);
    }
}

static void
on_font_selected (GObject    *object,
                  GParamSpec *pspec G_GNUC_UNUSED,
                  gpointer    data)
{
  const FontSetting *setting = data;
  GtkFontDialogButton *button = GTK_FONT_DIALOG_BUTTON (object);
  const PangoFontDescription *desc =
      gtk_font_dialog_button_get_font_desc (button);
  const gchar *family =
      desc != NULL ? pango_font_description_get_family (desc) : NULL;
  const gchar *saved = g_object_get_data (object, "saved-family");
  if (g_strcmp0 (family, saved) == 0)
    return;
  if (!font_family_valid (family) || !config_set (setting->key, family))
    {
      g_autoptr (PangoFontDescription) previous =
          pango_font_description_new ();
      pango_font_description_set_family (previous, saved);
      gtk_font_dialog_button_set_font_desc (button, previous);
      settings_toast (GTK_WIDGET (button), _ ("Failed to save font"));
      return;
    }
  g_object_set_data_full (object, "saved-family", g_strdup (family), g_free);
  apply_font_setting (setting);
}

static void
on_font_size_changed (GObject    *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer    data)
{
  const FontSetting *setting = data;
  AdwSpinRow *row = ADW_SPIN_ROW (object);
  gchar size[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_dtostr (size, sizeof size, adw_spin_row_get_value (row));
  const gchar *saved = g_object_get_data (object, "saved-size");
  if (g_strcmp0 (size, saved) == 0)
    return;
  if (!config_set (setting->size_key, size))
    {
      adw_spin_row_set_value (row, g_ascii_strtod (saved, NULL));
      settings_toast (GTK_WIDGET (row), _ ("Failed to save font size"));
      return;
    }
  g_object_set_data_full (object, "saved-size", g_strdup (size), g_free);
  apply_font_setting (setting);
}

void
on_font_reset (GtkButton *reset G_GNUC_UNUSED,
               gpointer   data)
{
  GtkFontDialogButton *button = data;
  const FontSetting *setting =
      g_object_get_data (G_OBJECT (button), "font-setting");
  if (!config_set (setting->key, ""))
    {
      settings_toast (GTK_WIDGET (button), _ ("Failed to save font"));
      return;
    }
  g_autoptr (PangoFontDescription) desc =
      default_font (GTK_WIDGET (button), setting);
  g_object_set_data_full (G_OBJECT (button), "saved-family",
                          g_strdup (pango_font_description_get_family (desc)),
                          g_free);
  gtk_font_dialog_button_set_font_desc (button, desc);
  apply_font_setting (setting);
}

static void
on_font_size_reset (GtkButton *reset G_GNUC_UNUSED,
                    gpointer   data)
{
  AdwSpinRow *row = data;
  const FontSetting *setting =
      g_object_get_data (G_OBJECT (row), "font-setting");
  adw_spin_row_set_value (row, setting->default_size);
}

void
setup_font_settings (GtkBuilder        *builder,
                     const FontSetting *setting)
{
  GtkFontDialogButton *button = GTK_FONT_DIALOG_BUTTON (
      gtk_builder_get_object (builder, setting->key));
  g_autofree gchar *family = config_get (setting->key);
  g_autoptr (PangoFontDescription) desc =
      default_font (GTK_WIDGET (button), setting);
  if (font_family_valid (family))
    pango_font_description_set_family (desc, family);
  gtk_font_dialog_button_set_font_desc (button, desc);
  g_object_set_data_full (G_OBJECT (button), "saved-family",
                          g_strdup (pango_font_description_get_family (desc)),
                          g_free);
  g_object_set_data (G_OBJECT (button), "font-setting", (gpointer) setting);
  g_signal_connect (button, "notify::font-desc", G_CALLBACK (on_font_selected),
                    (gpointer) setting);

  AdwSpinRow *row = ADW_SPIN_ROW (
      gtk_builder_get_object (builder, setting->size_key));
  double value = font_size (setting);
  adw_spin_row_set_value (row, value);
  gchar size[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_dtostr (size, sizeof size, value);
  g_object_set_data_full (G_OBJECT (row), "saved-size", g_strdup (size),
                          g_free);
  g_object_set_data (G_OBJECT (row), "font-setting", (gpointer) setting);
  g_signal_connect (row, "notify::value", G_CALLBACK (on_font_size_changed),
                    (gpointer) setting);

  g_autofree gchar *reset_id = g_strconcat (setting->key, "_reset", NULL);
  GtkButton *reset = GTK_BUTTON (gtk_builder_get_object (builder, reset_id));
  g_signal_connect_object (reset, "clicked", G_CALLBACK (on_font_reset),
                           button, 0);
  g_object_bind_property_full (button, "font-desc", reset, "visible",
                               G_BINDING_SYNC_CREATE, font_reset_visible,
                               NULL, (gpointer) setting, NULL);

  g_autofree gchar *size_reset_id =
      g_strconcat (setting->size_key, "_reset", NULL);
  GtkButton *size_reset =
      GTK_BUTTON (gtk_builder_get_object (builder, size_reset_id));
  g_signal_connect_object (size_reset, "clicked",
                           G_CALLBACK (on_font_size_reset), row, 0);
  g_object_bind_property_full (row, "value", size_reset, "visible",
                               G_BINDING_SYNC_CREATE, font_size_reset_visible,
                               NULL, (gpointer) setting, NULL);
}

void
on_settings_clicked (GtkButton *button G_GNUC_UNUSED,
                     gpointer   data G_GNUC_UNUSED)
{
  show_settings (FALSE);
}

static void
show_settings (gboolean providers)
{
  if (request_locks_input ())
    return;
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/io/github/fanenr/gchat/settings.ui");
  AdwDialog *dialog = ADW_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  AdwPreferencesGroup *api_group = ADW_PREFERENCES_GROUP (
      gtk_builder_get_object (builder, "api_group"));
  AdwEntryRow *key_row = ADW_ENTRY_ROW (
      gtk_builder_get_object (builder, "key_row"));
  AdwEntryRow *deepseek_url_row = ADW_ENTRY_ROW (
      gtk_builder_get_object (builder, "deepseek_url_row"));
  AdwActionRow *session = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "session_path"));
  AdwActionRow *config = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "config_path"));

  if (app->api_key != NULL)
    gtk_editable_set_text (GTK_EDITABLE (key_row), app->api_key);
  g_signal_connect (key_row, "apply", G_CALLBACK (on_settings_key_apply), NULL);
  gtk_editable_set_text (GTK_EDITABLE (deepseek_url_row),
                         deepseek_base_url ());
  g_signal_connect (deepseek_url_row, "apply",
                    G_CALLBACK (on_settings_deepseek_url_apply), NULL);

  const gchar *env = g_getenv ("DEEPSEEK_API_KEY");
  if (env != NULL && *env)
    {
      g_autofree gchar *source = g_markup_escape_text (
          _ ("DEEPSEEK_API_KEY environment variable (overrides this setting)"),
          -1);
      adw_preferences_group_set_description (api_group, source);
    }
  setup_proxy_settings (builder);
  setup_providers (builder);

  setup_combo_preference (builder, "theme", THEMES, G_N_ELEMENTS (THEMES),
                          G_CALLBACK (on_theme_selected));
  setup_combo_preference (builder, "language", LANGUAGES,
                          G_N_ELEMENTS (LANGUAGES),
                          G_CALLBACK (on_language_selected));

  setup_switch_preference (builder, "auto_title", &app->auto_title);
  setup_switch_preference (builder, "latest_reminder", &app->latest_reminder);
  setup_switch_preference (builder, "auto_load_images", &app->auto_load_images);
  setup_switch_preference (builder, "check_updates", &app->check_updates);
  setup_switch_preference (builder, "confirm_delete_chat",
                           &app->confirm_delete_chat);
  setup_switch_preference (builder, "auto_compact", &app->auto_compact);
  setup_uint_preference (builder, "context_threshold", &app->context_threshold);
  setup_uint_preference (builder, "context_keep_turns",
                         &app->context_keep_turns);
  AdwActionRow *context_nav_row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "context_nav_row"));
  g_object_set_data (G_OBJECT (dialog), "context-nav-row", context_nav_row);
  refresh_context_nav_row (context_nav_row);
  bind_subpage_row (builder, ADW_PREFERENCES_DIALOG (dialog),
                    "context_nav_row", "context_subpage");
  AdwActionRow *default_prompt_row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "default_prompt_row"));
  refresh_default_prompt_row (default_prompt_row);
  g_object_set_data (G_OBJECT (dialog), "default-prompt-row",
                     default_prompt_row);
  g_signal_connect (gtk_builder_get_object (builder, "default_system_prompt"),
                    "clicked", G_CALLBACK (on_prompt_clicked),
                    GINT_TO_POINTER (TRUE));

  for (guint i = 0; i < G_N_ELEMENTS (FONT_SETTINGS); i++)
    setup_font_settings (builder, &FONT_SETTINGS[i]);
  setup_usage_page (builder, ADW_PREFERENCES_DIALOG (dialog));
  setup_update_ui (builder, ADW_PREFERENCES_DIALOG (dialog));

  g_autofree gchar *session_path = store_session_path ();
  adw_action_row_set_subtitle (session, session_path);
  g_autofree gchar *config_path = store_config_path ();
  adw_action_row_set_subtitle (config, config_path);
  if (providers)
    {
      adw_preferences_dialog_set_visible_page_name (
          ADW_PREFERENCES_DIALOG (dialog), "providers");
    }
  adw_dialog_present (dialog, app->window);
}
