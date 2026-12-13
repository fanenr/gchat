/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <string.h>

static void settings_toast (GtkWidget   *source,
                            const gchar *message);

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

static void
on_key_response (AdwAlertDialog *dialog G_GNUC_UNUSED,
                 const gchar    *response,
                 gpointer        data)
{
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
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel",
                                  _ ("Later"), "save", _ ("Save"), NULL);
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
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller), *view);
  attach_macos_surface_scroll (GTK_SCROLLED_WINDOW (scroller));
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
  if (!g_str_equal (response, "save") || app->compacting)
    return;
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
  if (app->compacting || (!global && app->busy))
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
      if (bubble == app->summary_marker || bubble == app->reply_bubble)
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
  schedule_geometry_sync ();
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
  gtk_css_provider_load_from_resource (css, "/cc/arthur63/gchat/style.css");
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
static const Choice USAGE_RANGES[] = { { "all", N_ ("All time") },
                                       { "today", N_ ("Today") },
                                       { "7d", N_ ("Last 7 days") },
                                       { "30d", N_ ("Last 30 days") } };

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

static void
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
load_enabled_preference (const gchar *key)
{
  g_autofree gchar *saved = config_get (key);
  return g_strcmp0 (saved, "false") != 0;
}

gboolean
load_disabled_preference (const gchar *key)
{
  g_autofree gchar *saved = config_get (key);
  return g_strcmp0 (saved, "true") == 0;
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
  guint64         seq;
} BalanceRequest;

static void
usage_page_state_free (gpointer data)
{
  UsagePageState *page = data;
  if (page->balance_cancel != NULL)
    g_cancellable_cancel (page->balance_cancel);
  g_clear_object (&page->balance_cancel);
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

/* Return an owned formatted balance summary, or NULL on invalid payload. */
gchar *
parse_balance_response (GBytes *bytes)
{
  gsize len;
  const gchar *data = g_bytes_get_data (bytes, &len);
  if (len == 0 || len > BALANCE_MAX_BYTES || memchr (data, '\0', len) != NULL)
    return NULL;
  g_autoptr (JsonObject) root = parse_response (data, len);
  if (root == NULL)
    return NULL;
  JsonNode *avail_node = json_object_get_member (root, "is_available");
  if (avail_node == NULL || !JSON_NODE_HOLDS_VALUE (avail_node) ||
      json_node_get_value_type (avail_node) != G_TYPE_BOOLEAN)
    {
      return NULL;
    }
  gboolean available = json_node_get_boolean (avail_node);
  JsonArray *infos = member_array (root, "balance_infos");
  if (infos == NULL)
    return NULL;

  g_autoptr (GString) out = g_string_new (NULL);
  guint count = json_array_get_length (infos);
  for (guint i = 0; i < count; i++)
    {
      JsonNode *item = json_array_get_element (infos, i);
      if (!JSON_NODE_HOLDS_OBJECT (item))
        return NULL;
      JsonObject *info = json_node_get_object (item);
      const gchar *currency = member_string (info, "currency");
      const gchar *total = member_string (info, "total_balance");
      if (currency == NULL || !*currency || total == NULL || !*total)
        return NULL;
      const gchar *topped = member_string (info, "topped_up_balance");
      const gchar *granted = member_string (info, "granted_balance");
      if (out->len > 0)
        g_string_append (out, " · ");
      g_autofree gchar *total_fmt = format_currency_amount (currency, total);
      if (topped != NULL && *topped && granted != NULL && *granted)
        {
          g_autofree gchar *top_fmt = format_currency_amount (currency, topped);
          g_autofree gchar *grant_fmt =
              format_currency_amount (currency, granted);
          g_string_append_printf (out, _ ("%s (Topped up %s · Granted %s)"),
                                  total_fmt, top_fmt, grant_fmt);
        }
      else
        {
          g_string_append (out, total_fmt);
        }
    }

  if (out->len == 0)
    g_string_append (out, _ ("No balance data"));
  if (!available)
    {
      g_string_append (out, " · ");
      g_string_append (out, _ ("Unavailable"));
    }
  return g_string_free (g_steal_pointer (&out), FALSE);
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
  page->balance_seq++;
  if (page->balance_cancel != NULL)
    g_cancellable_cancel (page->balance_cancel);
  g_clear_object (&page->balance_cancel);
  page->balance_loaded = FALSE;
  set_balance_loading (page, FALSE);
  adw_action_row_set_subtitle (
      page->balance_row,
      app->api_key != NULL ? _ ("Click refresh to check")
                           : _ ("API key not configured"));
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
  if (page->balance_seq != request->seq ||
      page->balance_cancel != request->cancel)
    {
      return;
    }
  g_clear_object (&page->balance_cancel);
  set_balance_loading (page, FALSE);

  if (bytes == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE))
        {
          adw_action_row_set_subtitle (
              page->balance_row,
              _ ("Failed to check balance: invalid response"));
          return;
        }
      g_autofree gchar *msg = g_strdup_printf (
          _ ("Failed to check balance: %s"),
          error != NULL ? error->message : _ ("Request failed"));
      adw_action_row_set_subtitle (page->balance_row, msg);
      return;
    }
  guint status = soup_message_get_status (request->message);
  if (status != SOUP_STATUS_OK)
    {
      const gchar *phrase = soup_status_get_phrase (status);
      g_autofree gchar *msg = g_strdup_printf (
          _ ("Failed to check balance: HTTP %u %s"), status,
          phrase != NULL ? phrase : "");
      adw_action_row_set_subtitle (page->balance_row, msg);
      return;
    }
  g_autofree gchar *summary = parse_balance_response (bytes);
  if (summary == NULL)
    {
      adw_action_row_set_subtitle (
          page->balance_row,
          _ ("Failed to check balance: invalid response"));
      return;
    }
  page->balance_loaded = TRUE;
  adw_action_row_set_subtitle (page->balance_row, summary);
}

void
fetch_balance_url (UsagePageState *page,
                   const gchar    *url)
{
  if (app == NULL || app->api_key == NULL)
    {
      adw_action_row_set_subtitle (page->balance_row,
                                   _ ("API key not configured"));
      return;
    }
  if (app->session == NULL)
    return;

  if (page->balance_cancel != NULL)
    g_cancellable_cancel (page->balance_cancel);
  g_clear_object (&page->balance_cancel);
  page->balance_seq++;

  g_autoptr (BalanceRequest) request = g_new0 (BalanceRequest, 1);
  request->message = soup_message_new (SOUP_METHOD_GET, url);
  g_autofree gchar *auth = g_strdup_printf ("Bearer %s", app->api_key);
  SoupMessageHeaders *headers =
      soup_message_get_request_headers (request->message);
  soup_message_headers_append (headers, "Authorization", auth);
  soup_message_headers_append (headers, "Accept", "application/json");
  request->cancel = g_cancellable_new ();
  request->page = page;
  request->seq = page->balance_seq;
  page->balance_cancel = g_object_ref (request->cancel);

  set_balance_loading (page, TRUE);
  adw_action_row_set_subtitle (page->balance_row, _ ("Checking balance…"));
  SoupMessage *message = request->message;
  GCancellable *cancel = request->cancel;
  soup_send_bounded_async (app->session, message, BALANCE_MAX_BYTES, cancel,
                           balance_done, g_steal_pointer (&request));
}

static void
fetch_balance (UsagePageState *page)
{
  fetch_balance_url (page, BALANCE_URL);
}

static void
refresh_usage_page (UsagePageState *page)
{
  if (app == NULL || app->db == NULL || page == NULL)
    return;
  guint selected = adw_combo_row_get_selected (page->usage_range);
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

  g_autofree gchar *req_val = format_int64_grouped (totals.requests);
  gtk_label_set_text (page->usage_requests_value, req_val);
  if (totals.requests > 0)
    {
      g_autofree gchar *chat_num = format_int64_grouped (totals.chat_requests);
      g_autofree gchar *sum_num =
          format_int64_grouped (totals.summary_requests);
      g_autofree gchar *sub = g_strdup_printf (
          _ ("%s chat · %s compressions"), chat_num, sum_num);
      adw_action_row_set_subtitle (page->usage_requests, sub);
    }
  else
    {
      adw_action_row_set_subtitle (page->usage_requests, "");
    }

  g_autofree gchar *in_val = format_int64_grouped (totals.prompt_tokens);
  gtk_label_set_text (page->usage_input_value, in_val);
  if (totals.prompt_tokens > 0)
    {
      g_autofree gchar *hit = format_int64_grouped (totals.cache_hit_tokens);
      g_autofree gchar *miss = format_int64_grouped (totals.cache_miss_tokens);
      g_autofree gchar *sub = g_strdup_printf (
          _ ("Cache hit %s (%u%%) · Cache miss %s"), hit,
          usage_percent (totals.cache_hit_tokens, totals.prompt_tokens), miss);
      adw_action_row_set_subtitle (page->usage_input, sub);
    }
  else
    {
      adw_action_row_set_subtitle (page->usage_input, "");
    }

  g_autofree gchar *out_val = format_int64_grouped (totals.completion_tokens);
  gtk_label_set_text (page->usage_output_value, out_val);
  if (totals.reasoning_tokens > 0)
    {
      g_autofree gchar *reason = format_int64_grouped (totals.reasoning_tokens);
      g_autofree gchar *sub = g_strdup_printf (
          _ ("Includes %s reasoning tokens"), reason);
      adw_action_row_set_subtitle (page->usage_output, sub);
    }
  else
    {
      adw_action_row_set_subtitle (page->usage_output, "");
    }

  g_autofree gchar *total_val =
      format_int64_grouped (totals.prompt_tokens + totals.completion_tokens);
  gtk_label_set_text (page->usage_total_value, total_val);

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
          const UsageSummary *m = &entry->totals;
          GtkWidget *row = adw_action_row_new ();
          adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
          adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                         model_display_name (entry->model));
          g_autofree gchar *m_req_num = format_int64_grouped (m->requests);
          g_autofree gchar *m_req = g_strdup_printf (
              ngettext ("%s request", "%s requests",
                        m->requests == 1 ? 1 : 2),
              m_req_num);
          g_autofree gchar *m_in = format_int64_grouped (m->prompt_tokens);
          g_autofree gchar *m_out = format_int64_grouped (m->completion_tokens);
          g_autoptr (GString) sub = g_string_new (NULL);
          if (m->prompt_tokens > 0)
            {
              g_string_append_printf (
                  sub, _ ("%s · Input %s (%u%% cached) · Output %s"), m_req,
                  m_in, usage_percent (m->cache_hit_tokens, m->prompt_tokens),
                  m_out);
            }
          else
            {
              g_string_append_printf (sub, _ ("%s · Input %s · Output %s"),
                                      m_req, m_in, m_out);
            }
          if (m->reasoning_tokens > 0)
            {
              g_autofree gchar *m_reason =
                  format_int64_grouped (m->reasoning_tokens);
              g_string_append_printf (sub, _ (" · Reasoning %s"), m_reason);
            }
          adw_action_row_set_subtitle (ADW_ACTION_ROW (row), sub->str);

          g_autofree gchar *m_total =
              format_int64_grouped (m->prompt_tokens + m->completion_tokens);
          GtkWidget *suffix = gtk_label_new (m_total);
          gtk_widget_set_valign (suffix, GTK_ALIGN_CENTER);
          gtk_widget_add_css_class (suffix, "numeric");
          adw_action_row_add_suffix (ADW_ACTION_ROW (row), suffix);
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
  gboolean pending = app->pending_usage != NULL && app->pending_usage->len > 0;
  gtk_widget_set_sensitive (page->clear_usage, all_requests > 0 || pending);
}

static void
on_usage_range_selected (GObject    *combo G_GNUC_UNUSED,
                         GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer    data)
{
  refresh_usage_page (data);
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
      adw_action_row_set_subtitle (page->balance_row,
                                   _ ("API key not configured"));
      return;
    }
  fetch_balance (page);
}

static void
on_usage_dialog_closed (AdwDialog *dialog G_GNUC_UNUSED,
                        gpointer   data)
{
  UsagePageState *page = data;
  if (page->balance_cancel != NULL)
    g_cancellable_cancel (page->balance_cancel);
  g_clear_object (&page->balance_cancel);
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
  if (app->pending_usage != NULL)
    g_ptr_array_set_size (app->pending_usage, 0);
  g_clear_handle_id (&app->usage_retry_source, g_source_remove);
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
      fetch_balance (page);
    }
}

UsagePageState *
setup_usage_page (GtkBuilder           *builder,
                  AdwPreferencesDialog *dialog)
{
  UsagePageState *page = g_new0 (UsagePageState, 1);
  page->dialog = dialog;
  page->balance_row = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "balance_row"));
  page->balance_spinner =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_spinner"));
  page->balance_refresh =
      GTK_WIDGET (gtk_builder_get_object (builder, "balance_refresh"));
  page->usage_range = ADW_COMBO_ROW (
      gtk_builder_get_object (builder, "usage_range"));
  page->usage_requests = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "usage_requests"));
  page->usage_requests_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_requests_value"));
  page->usage_input = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "usage_input"));
  page->usage_input_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_input_value"));
  page->usage_output = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "usage_output"));
  page->usage_output_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_output_value"));
  page->usage_total = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "usage_total"));
  page->usage_total_value = GTK_LABEL (
      gtk_builder_get_object (builder, "usage_total_value"));
  page->models_group = ADW_PREFERENCES_GROUP (
      gtk_builder_get_object (builder, "usage_models_group"));
  page->clear_usage =
      GTK_WIDGET (gtk_builder_get_object (builder, "clear_usage"));
  page->model_rows = g_ptr_array_new ();

  g_autoptr (GtkStringList) range_model = gtk_string_list_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (USAGE_RANGES); i++)
    gtk_string_list_append (range_model, _ (USAGE_RANGES[i].label));
  adw_combo_row_set_model (page->usage_range, G_LIST_MODEL (range_model));
  adw_combo_row_set_selected (page->usage_range, 0);

  adw_action_row_set_subtitle (
      page->balance_row,
      app->api_key != NULL ? _ ("Click refresh to check")
                           : _ ("API key not configured"));

  g_object_set_data_full (G_OBJECT (dialog), "usage-page", page,
                          usage_page_state_free);
  g_signal_connect (page->usage_range, "notify::selected",
                    G_CALLBACK (on_usage_range_selected), page);
  g_signal_connect (page->balance_refresh, "clicked",
                    G_CALLBACK (on_balance_refresh_clicked), page);
  g_signal_connect (page->clear_usage, "clicked",
                    G_CALLBACK (on_clear_usage_clicked), page);
  g_signal_connect (dialog, "notify::visible-page-name",
                    G_CALLBACK (on_settings_page_changed), page);
  g_signal_connect (dialog, "closed", G_CALLBACK (on_usage_dialog_closed),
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
on_font_reflow (GtkWidget     *widget,
                GdkFrameClock *clock G_GNUC_UNUSED,
                gpointer       data)
{
  guint *frames = data;
  if (--*frames)
    return G_SOURCE_CONTINUE;
  if (app != NULL && app->window == widget && !app->closing)
    refresh_message_fonts ();
  return G_SOURCE_REMOVE;
}

static void
apply_font_setting (const FontSetting *setting)
{
  refresh_font_css ();
  if (setting == &FONT_SETTINGS[0] && app != NULL && app->window != NULL)
    {
      /* Wait for GTK to update font contexts before measuring list markers. */
      g_autofree guint *frames = g_new (guint, 1);
      *frames = 2;
      gtk_widget_add_tick_callback (app->window, on_font_reflow,
                                    g_steal_pointer (&frames), g_free);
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
  if (app->compacting || app->encoding)
    return;
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
      "/cc/arthur63/gchat/settings.ui");
  AdwDialog *dialog = ADW_DIALOG (
      gtk_builder_get_object (builder, "settings_dialog"));
  AdwEntryRow *key_row = ADW_ENTRY_ROW (
      gtk_builder_get_object (builder, "key_row"));
  AdwActionRow *key_source = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "key_source"));
  AdwActionRow *version = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "version"));
  AdwActionRow *session = ADW_ACTION_ROW (
      gtk_builder_get_object (builder, "session_path"));

  if (app->api_key != NULL)
    gtk_editable_set_text (GTK_EDITABLE (key_row), app->api_key);
  g_signal_connect (key_row, "apply", G_CALLBACK (on_settings_key_apply), NULL);

  const gchar *env = g_getenv ("DEEPSEEK_API_KEY");
  g_autofree gchar *config_file = store_config_path ();
  g_autofree gchar *source =
      (env != NULL && *env)
          ? g_strdup (_ ("DEEPSEEK_API_KEY environment variable (overrides "
                         "this setting)"))
          : g_strdup_printf (_ ("Local configuration file: %s"), config_file);
  adw_action_row_set_subtitle (key_source, source);

  setup_combo_preference (builder, "theme", THEMES, G_N_ELEMENTS (THEMES),
                          G_CALLBACK (on_theme_selected));
  setup_combo_preference (builder, "language", LANGUAGES,
                          G_N_ELEMENTS (LANGUAGES),
                          G_CALLBACK (on_language_selected));

  setup_switch_preference (builder, "auto_title", &app->auto_title);
  setup_switch_preference (builder, "latest_reminder", &app->latest_reminder);
  setup_switch_preference (builder, "auto_load_images", &app->auto_load_images);
  setup_switch_preference (builder, "confirm_delete_chat",
                           &app->confirm_delete_chat);
  setup_switch_preference (builder, "auto_compact", &app->auto_compact);
  setup_uint_preference (builder, "context_threshold", &app->context_threshold);
  setup_uint_preference (builder, "context_keep_turns",
                         &app->context_keep_turns);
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

  adw_action_row_set_subtitle (version, GCHAT_VERSION " · GTK 4 + libadwaita");
  g_autofree gchar *session_path = store_session_path ();
  adw_action_row_set_subtitle (session, session_path);
  adw_dialog_present (dialog, app->window);
}
