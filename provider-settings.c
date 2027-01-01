/* SPDX-FileCopyrightText: 2027 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "app-private.h"

#include "i18n.h"

#include <string.h>

typedef struct
{
  AdwPreferencesPage  *page;
  AdwPreferencesGroup *providers;
  AdwPreferencesGroup *title;
  AdwPreferencesGroup *summary;
} ProviderPage;

typedef struct
{
  GtkEditable     *id, *alias;
  AdwSwitchRow    *vision;
  AdwSpinRow      *context;
  GtkToggleButton *efforts[EFFORT_COUNT];
  AdwExpanderRow  *row;
} ModelRow;

typedef struct
{
  ProviderPage        *parent;
  AdwNavigationPage   *nav;
  GtkEditable         *name, *url, *key;
  AdwSwitchRow        *usage;
  AdwPreferencesGroup *models;
  GtkWidget           *empty;
  GtkWidget           *fetch;
  GtkWidget           *fetch_spinner;
  GCancellable        *fetch_cancel;
  GPtrArray           *rows;
  guint                index;
  gboolean             editing;
} Editor;

typedef struct
{
  gchar          *id;
  gchar          *folded;
  GtkWidget      *row;
  GtkCheckButton *check;
} RemoteItem;

typedef struct
{
  GWeakRef   editor_nav;
  GtkWidget *search;
  GtkWidget *scroll;
  GtkWidget *list;
  GtkWidget *apply;
  gchar     *query;
  GPtrArray *items;
} RemotePicker;

typedef struct
{
  gchar               *ref;
  const Model         *model; /* Borrowed from catalog for subpage life. */
  GtkWidget           *row;
  AdwPreferencesGroup *group;
} TaskItem;

typedef struct
{
  ProviderPage *parent;
  gchar       **target;
  GtkWidget    *search;
  GtkWidget    *list;
  GtkWidget    *follow_group;
  GtkWidget    *empty;
  GPtrArray    *groups;
  GPtrArray    *items;
  const gchar  *first_ref;
} TaskPicker;

static GWeakRef open_providers_page;

static void populate_page (ProviderPage *page);

static gboolean
ref_in_provider (const gchar *ref,
                 const gchar *uuid)
{
  if (ref == NULL || uuid == NULL)
    return FALSE;
  gsize len = strlen (uuid);
  return g_str_has_prefix (ref, uuid) && ref[len] == '/';
}

static AdwPreferencesDialog *
preferences_dialog (GtkWidget *widget)
{
  GtkWidget *dialog = gtk_widget_get_ancestor (
      widget, ADW_TYPE_PREFERENCES_DIALOG);
  return dialog != NULL ? ADW_PREFERENCES_DIALOG (dialog) : NULL;
}

static GtkWidget *
action_button (const gchar *label,
               GCallback    callback,
               gpointer     data)
{
  GtkWidget *button = gtk_button_new_with_label (label);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  g_signal_connect (button, "clicked", callback, data);
  return button;
}

static GtkWidget *
icon_label_button (const gchar *icon_name,
                   const gchar *label,
                   GCallback    callback,
                   gpointer     data)
{
  GtkWidget *button = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_append (GTK_BOX (box), gtk_image_new_from_icon_name (icon_name));
  gtk_box_append (GTK_BOX (box), gtk_label_new (label));
  gtk_button_set_child (GTK_BUTTON (button), box);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  g_signal_connect (button, "clicked", callback, data);
  return button;
}

static GtkWidget *
clamped_search_entry (GtkWidget **out_entry)
{
  GtkWidget *search = gtk_search_entry_new ();
  g_object_set (search, "placeholder-text", _ ("Search models"), "hexpand",
                TRUE, NULL);
  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 600);
  adw_clamp_set_tightening_threshold (clamp, 400);
  g_object_set (clamp, "margin-start", 12, "margin-end", 12, "margin-top", 12,
                "margin-bottom", 6, NULL);
  adw_clamp_set_child (clamp, search);
  *out_entry = search;
  return GTK_WIDGET (clamp);
}

static void
on_page_shown_focus (AdwNavigationPage *page G_GNUC_UNUSED,
                     gpointer           widget)
{
  gtk_widget_grab_focus (GTK_WIDGET (widget));
}

static void
on_search_stop_pop (GtkSearchEntry *entry G_GNUC_UNUSED,
                    gpointer        widget)
{
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (widget));
  if (dialog != NULL)
    adw_preferences_dialog_pop_subpage (dialog);
}

static GtkWidget *
active_check_icon (void)
{
  GtkWidget *icon = gtk_image_new_from_icon_name ("object-select-symbolic");
  gtk_widget_add_css_class (icon, "accent");
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  return icon;
}

static void
editor_free (gpointer data)
{
  Editor *editor = data;
  if (editor->fetch_cancel != NULL)
    g_cancellable_cancel (editor->fetch_cancel);
  g_clear_object (&editor->fetch_cancel);
  g_ptr_array_unref (editor->rows);
  g_free (editor);
}

static void
remote_item_free (gpointer data)
{
  RemoteItem *item = data;
  g_free (item->id);
  g_free (item->folded);
  g_free (item);
}

static void
remote_picker_free (gpointer data)
{
  RemotePicker *picker = data;
  g_weak_ref_clear (&picker->editor_nav);
  g_free (picker->query);
  g_ptr_array_unref (picker->items);
  g_free (picker);
}

static void
task_item_free (gpointer data)
{
  TaskItem *item = data;
  g_free (item->ref);
  g_free (item);
}

static void
task_picker_free (gpointer data)
{
  TaskPicker *picker = data;
  g_ptr_array_unref (picker->groups);
  g_ptr_array_unref (picker->items);
  g_free (picker);
}

static void
notice (Editor      *editor,
        const gchar *text)
{
  settings_toast (GTK_WIDGET (editor->nav), text);
}

static void
set_fetching (Editor   *editor,
              gboolean  busy)
{
  gtk_widget_set_sensitive (editor->fetch, !busy);
  gtk_widget_set_visible (editor->fetch_spinner, busy);
  gtk_spinner_set_spinning (GTK_SPINNER (editor->fetch_spinner), busy);
}

static void
update_models_empty (Editor *editor)
{
  gtk_widget_set_visible (editor->empty, editor->rows->len == 0);
}

/* Keep single-token precision when converting the displayed K value. */
static guint
context_tokens (AdwSpinRow *row)
{
  return (guint) (adw_spin_row_get_value (row) * 1000.0 + 0.5);
}

static gchar *
format_context_k (guint tokens)
{
  /* Ten significant digits cover the entire range without trailing zeros. */
  return g_strdup_printf ("%.10g", tokens / 1000.0);
}

static gboolean
context_output (AdwSpinRow *row,
                gpointer    data G_GNUC_UNUSED)
{
  g_autofree gchar *text = format_context_k (context_tokens (row));
  gtk_editable_set_text (GTK_EDITABLE (row), text);
  return TRUE;
}

static guint
model_effort_mask (ModelRow *model)
{
  guint mask = 0;
  for (guint i = EFFORT_OFF; i < EFFORT_COUNT; i++)
    {
      if (gtk_toggle_button_get_active (model->efforts[i]))
        mask |= 1u << i;
    }
  return mask;
}

static void
update_model_row_summary (ModelRow *model)
{
  const gchar *id = gtk_editable_get_text (model->id);
  const gchar *alias = gtk_editable_get_text (model->alias);
  const gchar *label = *alias ? alias : id;
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (model->row),
                                 *label ? label : _ ("New model"));
  gtk_widget_set_tooltip_text (GTK_WIDGET (model->row), *alias ? id : NULL);
  gboolean vision = adw_switch_row_get_active (model->vision);
  guint context = context_tokens (model->context);
  guint mask = model_effort_mask (model);
  g_autoptr (GPtrArray) parts = g_ptr_array_new_with_free_func (g_free);
  if (vision)
    g_ptr_array_add (parts, g_strdup (_ ("Image input")));
  if (context > 0)
    {
      g_autofree gchar *value = format_context_k (context);
      g_ptr_array_add (parts, g_strconcat (value, "K", NULL));
    }
  if (mask != 0)
    {
      g_autoptr (GString) levels = g_string_new (NULL);
      for (guint i = EFFORT_OFF; i < EFFORT_COUNT; i++)
        {
          if ((mask & (1u << i)) == 0)
            continue;
          if (levels->len > 0)
            g_string_append (levels, ", ");
          g_string_append (levels, EFFORTS[i].value);
        }
      g_ptr_array_add (parts, g_string_free (g_steal_pointer (&levels), FALSE));
    }
  g_ptr_array_add (parts, NULL);
  g_autofree gchar *subtitle = g_strjoinv (" · ", (gchar **) parts->pdata);
  adw_expander_row_set_subtitle (model->row, subtitle);
}

static void
on_model_field_changed (GObject    *object G_GNUC_UNUSED,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer    data)
{
  update_model_row_summary (data);
}

static void
on_model_text_changed (GtkEditable *editable G_GNUC_UNUSED,
                       gpointer     data)
{
  update_model_row_summary (data);
}

static void
remove_model (GtkButton *button,
              gpointer   data)
{
  Editor *editor = data;
  ModelRow *model = g_object_get_data (G_OBJECT (button), "model");
  adw_preferences_group_remove (editor->models, GTK_WIDGET (model->row));
  g_ptr_array_remove (editor->rows, model);
  update_models_empty (editor);
}

static void
on_effort_toggled (GtkToggleButton *button G_GNUC_UNUSED,
                   gpointer         data)
{
  update_model_row_summary (data);
}

static GtkWidget *
effort_row (ModelRow *model,
            guint     mask)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                 _ ("Reasoning levels"));
  gtk_widget_set_tooltip_text (
      GTK_WIDGET (row),
      _ ("Leave all unchecked to omit the parameter. Select “none” to turn "
         "reasoning off. One level is fixed; multiple levels are switchable."));
  GtkWidget *track = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_widget_set_valign (track, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (track, "choice-segment-track");
  for (guint i = EFFORT_OFF; i < EFFORT_COUNT; i++)
    {
      GtkWidget *toggle = gtk_toggle_button_new_with_label (EFFORTS[i].value);
      gtk_widget_add_css_class (toggle, "flat");
      gtk_widget_add_css_class (toggle, "choice-segment");
      gtk_widget_add_css_class (toggle, "effort-toggle");
      model->efforts[i] = GTK_TOGGLE_BUTTON (toggle);
      gtk_toggle_button_set_active (model->efforts[i],
                                    (mask & (1u << i)) != 0);
      g_signal_connect (toggle, "toggled", G_CALLBACK (on_effort_toggled),
                        model);
      gtk_box_append (GTK_BOX (track), toggle);
    }
  adw_action_row_add_suffix (row, track);
  return GTK_WIDGET (row);
}

static void
add_model (Editor      *editor,
           const gchar *id,
           const gchar *alias,
           gboolean     vision,
           guint        context,
           guint        efforts)
{
  ModelRow *model = g_new0 (ModelRow, 1);
  g_ptr_array_add (editor->rows, model);
  model->row = ADW_EXPANDER_ROW (adw_expander_row_new ());
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (model->row), FALSE);
  model->id = GTK_EDITABLE (adw_entry_row_new ());
  g_object_set (model->id, "title", _ ("Model ID"), "text", id, NULL);
  model->alias = GTK_EDITABLE (adw_entry_row_new ());
  g_object_set (model->alias, "title", _ ("Display name"),
                "text", alias != NULL ? alias : "", NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (model->alias), _ ("Optional"));
  model->vision = ADW_SWITCH_ROW (adw_switch_row_new ());
  g_object_set (model->vision, "title", _ ("Image input"), "active", vision,
                NULL);
  model->context = ADW_SPIN_ROW (
      adw_spin_row_new_with_range (0, G_MAXINT / 1000.0, 1));
  g_signal_connect (model->context, "output", G_CALLBACK (context_output),
                    NULL);
  g_object_set (model->context, "title", _ ("Context window (K)"), "numeric",
                TRUE, "digits", 3u, "value", context / 1000.0, NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (model->context),
                               _ ("1K = 1,000 tokens (0 if unknown)"));
  adw_expander_row_add_row (model->row, GTK_WIDGET (model->id));
  adw_expander_row_add_row (model->row, GTK_WIDGET (model->alias));
  adw_expander_row_add_row (model->row, GTK_WIDGET (model->vision));
  adw_expander_row_add_row (model->row, GTK_WIDGET (model->context));
  adw_expander_row_add_row (model->row, effort_row (model, efforts));
  update_model_row_summary (model);
  g_signal_connect (model->id, "changed", G_CALLBACK (on_model_text_changed),
                    model);
  g_signal_connect (model->alias, "changed", G_CALLBACK (on_model_text_changed),
                    model);
  g_signal_connect (model->vision, "notify::active",
                    G_CALLBACK (on_model_field_changed), model);
  g_signal_connect (model->context, "notify::value",
                    G_CALLBACK (on_model_field_changed), model);
  GtkWidget *remove = gtk_button_new_from_icon_name ("user-trash-symbolic");
  gtk_widget_set_tooltip_text (remove, _ ("Remove model"));
  gtk_widget_add_css_class (remove, "flat");
  gtk_widget_set_valign (remove, GTK_ALIGN_CENTER);
  g_object_set_data (G_OBJECT (remove), "model", model);
  g_signal_connect (remove, "clicked", G_CALLBACK (remove_model), editor);
  adw_expander_row_add_suffix (model->row, remove);
  adw_preferences_group_add (editor->models, GTK_WIDGET (model->row));
  update_models_empty (editor);
  if (!*id)
    {
      adw_expander_row_set_expanded (model->row, TRUE);
      gtk_widget_grab_focus (GTK_WIDGET (model->id));
    }
}

static void
add_clicked (GtkButton *button G_GNUC_UNUSED,
             gpointer   data)
{
  add_model (data, "", NULL, FALSE, 0, 0);
}

static gint
compare_model_ids (gconstpointer a,
                   gconstpointer b)
{
  const gchar *left = *(const gchar *const *) a;
  const gchar *right = *(const gchar *const *) b;
  gint cmp = g_ascii_strcasecmp (left, right);
  return cmp != 0 ? cmp : g_strcmp0 (left, right);
}

static void
update_remote_apply_label (RemotePicker *picker)
{
  guint selected = 0;
  for (guint i = 0; i < picker->items->len; i++)
    {
      RemoteItem *item = g_ptr_array_index (picker->items, i);
      if (gtk_check_button_get_active (item->check))
        selected++;
    }
  g_autofree gchar *label =
      selected > 0 ? g_strdup_printf (_ ("Apply (%u)"), selected)
                   : g_strdup (_ ("Apply"));
  gtk_button_set_label (GTK_BUTTON (picker->apply), label);
}

static void
on_remote_check_toggled (GtkCheckButton *button G_GNUC_UNUSED,
                         gpointer        data)
{
  update_remote_apply_label (data);
}

static gboolean
filter_remote_row (GtkListBoxRow *row,
                   gpointer       data)
{
  RemotePicker *picker = data;
  if (picker->query == NULL || !*picker->query)
    return TRUE;
  RemoteItem *item = g_object_get_data (G_OBJECT (row), "remote-item");
  return item != NULL && strstr (item->folded, picker->query) != NULL;
}

static void
on_remote_search_changed (GtkEditable *editable,
                          gpointer     data)
{
  RemotePicker *picker = data;
  const gchar *text = gtk_editable_get_text (editable);
  g_free (picker->query);
  picker->query = g_utf8_casefold (text, -1);
  g_strstrip (picker->query);
  gtk_list_box_invalidate_filter (GTK_LIST_BOX (picker->list));
  GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment (
      GTK_SCROLLED_WINDOW (picker->scroll));
  gtk_adjustment_set_value (vadj, 0);
}

static void
apply_remote_picker (GtkButton *button G_GNUC_UNUSED,
                     gpointer   data)
{
  RemotePicker *picker = data;
  g_autoptr (AdwNavigationPage) nav = g_weak_ref_get (&picker->editor_nav);
  if (nav == NULL)
    return;
  Editor *editor = g_object_get_data (G_OBJECT (nav), "editor");
  g_autoptr (GHashTable) checked = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GHashTable) offered = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < picker->items->len; i++)
    {
      RemoteItem *item = g_ptr_array_index (picker->items, i);
      g_hash_table_add (offered, item->id);
      if (gtk_check_button_get_active (item->check))
        g_hash_table_add (checked, item->id);
    }

  /* Keep manual models and preserve settings on unchanged models. */
  for (gint i = (gint) editor->rows->len - 1; i >= 0; i--)
    {
      ModelRow *row = g_ptr_array_index (editor->rows, i);
      const gchar *id = gtk_editable_get_text (row->id);
      if (g_hash_table_contains (offered, id) &&
          !g_hash_table_contains (checked, id))
        {
          adw_preferences_group_remove (editor->models, GTK_WIDGET (row->row));
          g_ptr_array_remove_index (editor->rows, i);
        }
    }
  g_autoptr (GHashTable) kept = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < editor->rows->len; i++)
    {
      ModelRow *row = g_ptr_array_index (editor->rows, i);
      g_hash_table_add (kept, (gpointer) gtk_editable_get_text (row->id));
    }
  for (guint i = 0; i < picker->items->len; i++)
    {
      RemoteItem *item = g_ptr_array_index (picker->items, i);
      if (gtk_check_button_get_active (item->check) &&
          !g_hash_table_contains (kept, item->id))
        {
          add_model (editor, item->id, NULL, FALSE, 0, 0);
        }
    }
  update_models_empty (editor);
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (nav));
  if (dialog != NULL)
    adw_preferences_dialog_pop_subpage (dialog);
}

static void
open_remote_picker (Editor    *editor,
                    GPtrArray *ids)
{
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (editor->nav));
  if (dialog == NULL)
    return;
  RemotePicker *picker = g_new0 (RemotePicker, 1);
  g_weak_ref_init (&picker->editor_nav, editor->nav);
  picker->items = g_ptr_array_new_with_free_func (remote_item_free);

  g_autoptr (GHashTable) existing = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < editor->rows->len; i++)
    {
      ModelRow *row = g_ptr_array_index (editor->rows, i);
      const gchar *id = gtk_editable_get_text (row->id);
      if (*id)
        g_hash_table_add (existing, (gpointer) id);
    }

  AdwToolbarView *view = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *bar = ADW_HEADER_BAR (adw_header_bar_new ());
  picker->apply = action_button (_ ("Apply"),
                                 G_CALLBACK (apply_remote_picker), picker);
  gtk_widget_add_css_class (picker->apply, "suggested-action");
  adw_header_bar_pack_end (bar, picker->apply);
  adw_toolbar_view_add_top_bar (view, GTK_WIDGET (bar));

  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *search_box = clamped_search_entry (&picker->search);
  gtk_box_append (GTK_BOX (body), search_box);

  picker->scroll = gtk_scrolled_window_new ();
  g_object_set (picker->scroll, "hscrollbar-policy", GTK_POLICY_NEVER,
                "vexpand", TRUE, NULL);
  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 600);
  adw_clamp_set_tightening_threshold (clamp, 400);
  g_object_set (clamp, "margin-start", 12, "margin-end", 12, "margin-top", 6,
                "margin-bottom", 24, NULL);
  picker->list = gtk_list_box_new ();
  gtk_list_box_set_selection_mode (GTK_LIST_BOX (picker->list),
                                   GTK_SELECTION_NONE);
  gtk_widget_set_valign (picker->list, GTK_ALIGN_START);
  gtk_widget_add_css_class (picker->list, "boxed-list");
  GtkWidget *empty = gtk_label_new (_ ("No matching models"));
  gtk_widget_add_css_class (empty, "dimmed");
  g_object_set (empty, "margin-top", 24, "margin-bottom", 24, NULL);
  gtk_list_box_set_placeholder (GTK_LIST_BOX (picker->list), empty);
  gtk_list_box_set_filter_func (GTK_LIST_BOX (picker->list), filter_remote_row,
                                picker, NULL);

  for (guint i = 0; i < ids->len; i++)
    {
      const gchar *id = g_ptr_array_index (ids, i);
      RemoteItem *item = g_new0 (RemoteItem, 1);
      item->id = g_strdup (id);
      item->folded = g_utf8_casefold (id, -1);
      AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), id);
      GtkWidget *check = gtk_check_button_new ();
      gtk_widget_set_valign (check, GTK_ALIGN_CENTER);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (check),
                                   g_hash_table_contains (existing, id));
      g_signal_connect (check, "toggled", G_CALLBACK (on_remote_check_toggled),
                        picker);
      adw_action_row_add_prefix (row, check);
      adw_action_row_set_activatable_widget (row, check);
      item->row = GTK_WIDGET (row);
      item->check = GTK_CHECK_BUTTON (check);
      g_object_set_data (G_OBJECT (row), "remote-item", item);
      g_ptr_array_add (picker->items, item);
      gtk_list_box_append (GTK_LIST_BOX (picker->list), item->row);
    }

  update_remote_apply_label (picker);
  adw_clamp_set_child (clamp, picker->list);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (picker->scroll),
                                 GTK_WIDGET (clamp));
  gtk_box_append (GTK_BOX (body), picker->scroll);
  adw_toolbar_view_set_content (view, body);

  AdwNavigationPage *nav = adw_navigation_page_new (GTK_WIDGET (view),
                                                    _ ("Select models"));
  g_object_set_data_full (G_OBJECT (nav), "picker", picker, remote_picker_free);
  g_signal_connect (picker->search, "changed",
                    G_CALLBACK (on_remote_search_changed), picker);
  g_signal_connect (picker->search, "stop-search",
                    G_CALLBACK (on_search_stop_pop), nav);
  g_signal_connect (nav, "shown", G_CALLBACK (on_page_shown_focus),
                    picker->search);
  adw_preferences_dialog_push_subpage (dialog, nav);
}

typedef struct
{
  GWeakRef      nav;
  SoupMessage  *request;
  GCancellable *cancel;
} ModelFetch;

static void
fetch_done (GObject      *source,
            GAsyncResult *result,
            gpointer      data)
{
  g_autofree ModelFetch *fetch = data;
  g_autoptr (GCancellable) cancel = fetch->cancel;
  g_autoptr (AdwNavigationPage) nav = g_weak_ref_get (&fetch->nav);
  g_weak_ref_clear (&fetch->nav);
  g_autoptr (SoupMessage) request = fetch->request;
  g_autoptr (GBytes) bytes = soup_send_bounded_finish (
      SOUP_SESSION (source), result, NULL);
  if (g_cancellable_is_cancelled (cancel) || nav == NULL ||
      gtk_widget_get_root (GTK_WIDGET (nav)) == NULL)
    {
      return;
    }
  Editor *editor = g_object_get_data (G_OBJECT (nav), "editor");
  if (editor == NULL || editor->fetch_cancel != cancel)
    return;
  g_clear_object (&editor->fetch_cancel);
  set_fetching (editor, FALSE);
  g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  if (bytes != NULL && soup_message_get_status (request) == SOUP_STATUS_OK)
    {
      gsize len;
      const gchar *body = g_bytes_get_data (bytes, &len);
      g_autoptr (JsonObject) root = len > 0 ? parse_response (body, len) : NULL;
      JsonArray *items = member_array (root, "data");
      guint n = items != NULL ? json_array_get_length (items) : 0;
      for (guint i = 0; i < n; i++)
        {
          JsonNode *node = json_array_get_element (items, i);
          if (!JSON_NODE_HOLDS_OBJECT (node))
            continue;
          const gchar *id = member_string (json_node_get_object (node), "id");
          if (id != NULL && *id && !g_hash_table_contains (seen, id))
            {
              gchar *copy = g_strdup (id);
              g_hash_table_add (seen, copy);
              g_ptr_array_add (ids, copy);
            }
        }
    }
  if (ids->len == 0)
    {
      notice (editor, _ ("No models returned. Check the URL and API key."));
      return;
    }
  g_ptr_array_sort (ids, compare_model_ids);
  open_remote_picker (editor, ids);
}

static gboolean
valid_connection (Editor *editor)
{
  const gchar *url = gtk_editable_get_text (editor->url);
  const gchar *key = gtk_editable_get_text (editor->key);
  if (!provider_valid (url, key))
    {
      notice (editor, _ ("Use HTTPS or a local HTTP address"));
      return FALSE;
    }
  return TRUE;
}

static void
fetch_models (GtkButton *button G_GNUC_UNUSED,
              gpointer   data)
{
  Editor *editor = data;
  if (!valid_connection (editor))
    return;
  SoupMessage *request = provider_request (gtk_editable_get_text (editor->url),
                                           gtk_editable_get_text (editor->key),
                                           TRUE);
  if (request == NULL)
    return;
  if (editor->fetch_cancel != NULL)
    g_cancellable_cancel (editor->fetch_cancel);
  g_clear_object (&editor->fetch_cancel);
  editor->fetch_cancel = g_cancellable_new ();
  set_fetching (editor, TRUE);
  ModelFetch *fetch = g_new0 (ModelFetch, 1);
  g_weak_ref_init (&fetch->nav, editor->nav);
  fetch->request = request;
  fetch->cancel = g_object_ref (editor->fetch_cancel);
  soup_send_bounded_async (app->session, request, 8 * 1024 * 1024,
                           fetch->cancel, fetch_done, fetch);
}

static JsonObject *
read_editor (Editor      *editor,
             const gchar *uuid,
             GHashTable  *refs)
{
  if (!valid_connection (editor))
    return NULL;
  const gchar *name = gtk_editable_get_text (editor->name);
  if (!*name || editor->rows->len == 0)
    {
      notice (editor, _ ("Enter a provider name and add a model"));
      return NULL;
    }
  g_autoptr (JsonArray) models = json_array_new ();
  for (guint i = 0; i < editor->rows->len; i++)
    {
      ModelRow *row = g_ptr_array_index (editor->rows, i);
      const gchar *id = gtk_editable_get_text (row->id);
      if (!*id || !g_hash_table_add (refs, g_strconcat (uuid, "/", id, NULL)))
        {
          notice (editor, _ ("Model IDs must be unique and nonempty"));
          return NULL;
        }
      JsonObject *item = json_object_new ();
      json_object_set_string_member (item, "id", id);
      g_autofree gchar *alias = g_strdup (gtk_editable_get_text (row->alias));
      if (*g_strstrip (alias))
        json_object_set_string_member (item, "name", alias);
      json_object_set_boolean_member (item, "vision",
                                      adw_switch_row_get_active (row->vision));
      adw_spin_row_update (row->context);
      guint context = context_tokens (row->context);
      json_object_set_int_member (item, "context", context);
      guint mask = model_effort_mask (row);
      if (mask != 0)
        {
          g_autoptr (JsonArray) levels = json_array_new ();
          for (guint j = EFFORT_OFF; j < EFFORT_COUNT; j++)
            {
              if ((mask & (1u << j)) != 0)
                json_array_add_string_element (levels, EFFORTS[j].value);
            }
          json_object_set_array_member (item, "reasoning_efforts",
                                        g_steal_pointer (&levels));
        }
      json_array_add_object_element (models, item);
    }
  JsonObject *obj = json_object_new ();
  json_object_set_string_member (obj, "id", uuid);
  json_object_set_string_member (obj, "name", name);
  json_object_set_string_member (obj, "base_url",
                                 gtk_editable_get_text (editor->url));
  json_object_set_string_member (obj, "api_key",
                                 gtk_editable_get_text (editor->key));
  json_object_set_boolean_member (obj, "include_usage",
                                  adw_switch_row_get_active (editor->usage));
  json_object_set_array_member (obj, "models", g_steal_pointer (&models));
  return obj;
}

static guint
provider_model_count (JsonObject *obj)
{
  JsonArray *models = obj != NULL ? member_array (obj, "models") : NULL;
  guint count = 0;
  if (models == NULL)
    return 0;
  guint n = json_array_get_length (models);
  for (guint i = 0; i < n; i++)
    {
      JsonNode *node = json_array_get_element (models, i);
      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      const gchar *id = member_string (json_node_get_object (node), "id");
      if (id != NULL && *id)
        count++;
    }
  return count;
}

static gboolean
provider_in_use (const gchar *uuid,
                 GHashTable  *refs)
{
  const gchar *used[] = { app->model, app->title_model, app->summary_model };
  for (guint i = 0; i < G_N_ELEMENTS (used); i++)
    {
      if (ref_in_provider (used[i], uuid) &&
          (refs == NULL || !g_hash_table_contains (refs, used[i])))
        {
          return TRUE;
        }
    }
  return FALSE;
}

static void
apply_provider_change (Editor   *editor,
                       gboolean  remove)
{
  guint count = json_array_get_length (app->providers);
  g_autofree gchar *uuid = NULL;
  if (editor->index < count)
    {
      JsonObject *old = json_array_get_object_element (app->providers,
                                                       editor->index);
      uuid = g_strdup (member_string (old, "id"));
    }
  else
    {
      uuid = g_uuid_string_random ();
    }
  g_autoptr (GHashTable) refs = g_hash_table_new_full (
      g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (JsonObject) obj = NULL;
  if (!remove)
    {
      obj = read_editor (editor, uuid, refs);
      if (obj == NULL)
        return;
    }
  if (provider_in_use (uuid, refs))
    {
      notice (editor, _ ("Select another model before removing this one"));
      return;
    }
  g_autoptr (JsonArray) next = json_array_new ();
  for (guint i = 0; i < count; i++)
    {
      if (i != editor->index)
        {
          JsonNode *node = json_array_get_element (app->providers, i);
          json_array_add_element (next, json_node_copy (node));
        }
      else if (!remove)
        {
          json_array_add_object_element (next, g_steal_pointer (&obj));
        }
    }
  if (obj != NULL)
    json_array_add_object_element (next, g_steal_pointer (&obj));
  if (!config_set_providers (next))
    {
      notice (editor, _ ("Failed to save settings"));
      return;
    }
  load_providers ();
  refresh_choices ();
  refresh_context ();
  populate_page (editor->parent);
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (editor->nav));
  if (dialog != NULL)
    adw_preferences_dialog_pop_subpage (dialog);
}

static void
save_provider (GtkButton *button G_GNUC_UNUSED,
               gpointer   data)
{
  apply_provider_change (data, FALSE);
}

typedef struct
{
  GWeakRef nav;
} DeleteConfirm;

static void
on_delete_provider_response (AdwAlertDialog *alert G_GNUC_UNUSED,
                             const gchar    *response,
                             gpointer        data)
{
  g_autofree DeleteConfirm *confirm = data;
  g_autoptr (AdwNavigationPage) nav = g_weak_ref_get (&confirm->nav);
  g_weak_ref_clear (&confirm->nav);
  if (!g_str_equal (response, "delete") || nav == NULL ||
      gtk_widget_get_root (GTK_WIDGET (nav)) == NULL)
    {
      return;
    }
  Editor *editor = g_object_get_data (G_OBJECT (nav), "editor");
  if (editor != NULL)
    apply_provider_change (editor, TRUE);
}

static void
confirm_delete_provider (GtkButton *button G_GNUC_UNUSED,
                         gpointer   data)
{
  Editor *editor = data;
  if (editor->index >= json_array_get_length (app->providers))
    return;
  JsonObject *old = json_array_get_object_element (app->providers,
                                                   editor->index);
  const gchar *uuid = member_string (old, "id");
  if (provider_in_use (uuid, NULL))
    {
      notice (editor, _ ("Select another model before removing this one"));
      return;
    }
  const gchar *name = member_string (old, "name");
  g_autofree gchar *heading =
      name != NULL && *name ? g_strdup_printf (_ ("Delete “%s”?"), name)
                            : g_strdup (_ ("Delete provider?"));
  guint models = provider_model_count (old);
  g_autofree gchar *body = g_strdup_printf (
      ngettext ("This removes the API key and %u model. Existing "
                "conversations and usage history are kept.",
                "This removes the API key and %u models. Existing "
                "conversations and usage history are kept.",
                models),
      models);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
      adw_alert_dialog_new (heading, body));
  adw_alert_dialog_add_responses (alert, "cancel", _ ("Cancel"), "delete",
                                  _ ("Delete"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "delete",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  DeleteConfirm *confirm = g_new0 (DeleteConfirm, 1);
  g_weak_ref_init (&confirm->nav, editor->nav);
  g_signal_connect (alert, "response",
                    G_CALLBACK (on_delete_provider_response), confirm);
  adw_dialog_present (ADW_DIALOG (alert), GTK_WIDGET (editor->nav));
}

static GtkEditable *
entry (AdwPreferencesGroup *group,
       const gchar         *title,
       const gchar         *value,
       gboolean             password)
{
  GtkWidget *row = password ? adw_password_entry_row_new ()
                            : adw_entry_row_new ();
  g_object_set (row, "title", title, "text", value != NULL ? value : "", NULL);
  adw_preferences_group_add (group, row);
  return GTK_EDITABLE (row);
}

static void
update_editor_title (Editor *editor)
{
  const gchar *name = gtk_editable_get_text (editor->name);
  const gchar *fallback = editor->editing ? _ ("Edit provider")
                                          : _ ("Add provider");
  adw_navigation_page_set_title (editor->nav, name[0] ? name : fallback);
}

static void
name_changed (GtkEditable *name G_GNUC_UNUSED,
              gpointer     data)
{
  update_editor_title (data);
}

static void
cancel_fetch (Editor *editor)
{
  if (editor->fetch_cancel == NULL)
    return;
  g_cancellable_cancel (editor->fetch_cancel);
  g_clear_object (&editor->fetch_cancel);
  set_fetching (editor, FALSE);
}

static void
on_editor_hiding (AdwNavigationPage *nav G_GNUC_UNUSED,
                  gpointer           data)
{
  cancel_fetch (data);
}

static void
key_changed (GtkEditable *key G_GNUC_UNUSED,
             gpointer     data)
{
  cancel_fetch (data);
}

/* Never carry a saved key over to a different endpoint. */
static void
url_changed (GtkEditable *url G_GNUC_UNUSED,
             gpointer     data)
{
  Editor *editor = data;
  cancel_fetch (editor);
  gtk_editable_set_text (editor->key, "");
}

static void
open_editor (AdwActionRow *row,
             gpointer      data)
{
  ProviderPage *page = data;
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (page->page));
  if (dialog == NULL)
    return;
  Editor *editor = g_new0 (Editor, 1);
  editor->parent = page;
  editor->index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "idx"));
  editor->rows = g_ptr_array_new_with_free_func (g_free);

  JsonObject *obj = NULL;
  if (editor->index < json_array_get_length (app->providers))
    {
      obj = json_array_get_object_element (app->providers, editor->index);
      editor->editing = TRUE;
    }

  AdwToolbarView *view = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *bar = ADW_HEADER_BAR (adw_header_bar_new ());
  GtkWidget *save = action_button (_ ("Save"), G_CALLBACK (save_provider),
                                   editor);
  gtk_widget_add_css_class (save, "suggested-action");
  adw_header_bar_pack_end (bar, save);
  adw_toolbar_view_add_top_bar (view, GTK_WIDGET (bar));
  AdwPreferencesPage *form = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  adw_toolbar_view_set_content (view, GTK_WIDGET (form));

  editor->nav = adw_navigation_page_new (GTK_WIDGET (view),
                                         _ ("Add provider"));
  g_object_set_data_full (G_OBJECT (editor->nav), "editor", editor,
                          editor_free);
  g_signal_connect (editor->nav, "hiding", G_CALLBACK (on_editor_hiding),
                    editor);

  AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP (
      adw_preferences_group_new ());
  adw_preferences_page_add (form, group);
  editor->name = entry (group, _ ("Name"), member_string (obj, "name"), FALSE);
  editor->url = entry (group, _ ("Base URL"), member_string (obj, "base_url"),
                       FALSE);
  adw_entry_row_set_input_purpose (ADW_ENTRY_ROW (editor->url),
                                   GTK_INPUT_PURPOSE_URL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (editor->url),
                               "https://api.openai.com/v1");
  editor->key = entry (group, _ ("API key"), member_string (obj, "api_key"),
                       TRUE);
  gtk_widget_set_tooltip_text (GTK_WIDGET (editor->key), _ ("Optional"));
  editor->usage = ADW_SWITCH_ROW (adw_switch_row_new ());
  JsonNode *usage = obj != NULL ? json_object_get_member (obj, "include_usage")
                                : NULL;
  gboolean active = usage != NULL &&
                    json_node_get_value_type (usage) == G_TYPE_BOOLEAN &&
                    json_node_get_boolean (usage);
  g_object_set (editor->usage, "title", _ ("Request streaming token usage"),
                "active", active, NULL);
  adw_preferences_group_add (group, GTK_WIDGET (editor->usage));
  update_editor_title (editor);
  g_signal_connect (editor->name, "changed", G_CALLBACK (name_changed), editor);
  g_signal_connect (editor->url, "changed", G_CALLBACK (url_changed), editor);
  g_signal_connect (editor->key, "changed", G_CALLBACK (key_changed), editor);

  editor->models = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (editor->models, _ ("Models"));
  adw_preferences_page_add (form, editor->models);

  GtkWidget *actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_valign (actions, GTK_ALIGN_CENTER);
  editor->fetch = gtk_button_new ();
  GtkWidget *fetch_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  editor->fetch_spinner = gtk_spinner_new ();
  gtk_widget_set_visible (editor->fetch_spinner, FALSE);
  gtk_box_append (GTK_BOX (fetch_box), editor->fetch_spinner);
  gtk_box_append (GTK_BOX (fetch_box), gtk_label_new (_ ("Fetch models")));
  gtk_button_set_child (GTK_BUTTON (editor->fetch), fetch_box);
  gtk_widget_set_valign (editor->fetch, GTK_ALIGN_CENTER);
  g_signal_connect (editor->fetch, "clicked", G_CALLBACK (fetch_models),
                    editor);
  GtkWidget *add = icon_label_button ("list-add-symbolic", _ ("Add"),
                                      G_CALLBACK (add_clicked), editor);
  gtk_box_append (GTK_BOX (actions), editor->fetch);
  gtk_box_append (GTK_BOX (actions), add);
  adw_preferences_group_set_header_suffix (editor->models, actions);

  AdwActionRow *empty = ADW_ACTION_ROW (adw_action_row_new ());
  g_object_set (empty, "title", _ ("No models added"), "activatable", TRUE,
                NULL);
  gtk_widget_add_css_class (GTK_WIDGET (empty), "dimmed");
  adw_action_row_add_suffix (
      empty, gtk_image_new_from_icon_name ("list-add-symbolic"));
  g_signal_connect (empty, "activated", G_CALLBACK (add_clicked), editor);
  editor->empty = GTK_WIDGET (empty);
  adw_preferences_group_add (editor->models, editor->empty);

  if (obj != NULL)
    {
      const gchar *uuid = member_string (obj, "id");
      for (guint i = 0; i < model_count (); i++)
        {
          const Model *model = model_at (i);
          if (ref_in_provider (model->ref, uuid))
            {
              add_model (editor, model->id, model->alias, model->vision,
                         model->context, model->efforts);
            }
        }
      AdwPreferencesGroup *danger = ADW_PREFERENCES_GROUP (
          adw_preferences_group_new ());
      AdwActionRow *remove_row = ADW_ACTION_ROW (adw_action_row_new ());
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (remove_row),
                                     _ ("Delete provider"));
      GtkWidget *remove = action_button (_ ("Delete"),
                                         G_CALLBACK (confirm_delete_provider),
                                         editor);
      gtk_widget_add_css_class (remove, "destructive-action");
      adw_action_row_add_suffix (remove_row, remove);
      adw_preferences_group_add (danger, GTK_WIDGET (remove_row));
      adw_preferences_page_add (form, danger);
    }
  update_models_empty (editor);
  adw_preferences_dialog_push_subpage (dialog, editor->nav);
}

static gchar *
task_row_subtitle (const gchar *ref,
                   gboolean     is_title)
{
  if (ref == NULL || !*ref)
    return g_strdup (_ ("Follow chat model"));
  const Model *model = model_lookup (ref);
  if (model == NULL)
    return g_strdup (_ ("Unavailable model"));
  const gchar *fmt =
      is_title ? _ ("%s\nFirst-turn text is sent to %s")
               : _ ("%s\nHistory, images and summaries are sent to %s");
  return g_strdup_printf (fmt, model->name, model->provider);
}

static void
select_task_model (TaskPicker  *picker,
                   const gchar *ref)
{
  const gchar *key = picker->target == &app->title_model ? "title_model"
                                                         : "summary_model";
  if (!config_set (key, ref))
    {
      settings_toast (picker->search, _ ("Failed to save settings"));
      return;
    }
  g_free (*picker->target);
  *picker->target = g_strdup (ref);
  populate_page (picker->parent);
  AdwPreferencesDialog *dialog = preferences_dialog (picker->search);
  if (dialog != NULL)
    adw_preferences_dialog_pop_subpage (dialog);
}

static void
on_task_item_activated (AdwActionRow *row,
                        gpointer      data)
{
  TaskPicker *picker = data;
  const gchar *ref = g_object_get_data (G_OBJECT (row), "model-ref");
  select_task_model (picker, ref);
}

static void
filter_task_picker (TaskPicker *picker)
{
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (picker->search));
  g_autofree gchar *query = g_utf8_casefold (text, -1);
  g_strstrip (query);
  gboolean searching = *query != '\0';
  gtk_widget_set_visible (picker->follow_group, !searching);

  g_autoptr (GHashTable) visible = g_hash_table_new (g_direct_hash,
                                                     g_direct_equal);
  picker->first_ref = NULL;
  for (guint i = 0; i < picker->items->len; i++)
    {
      TaskItem *item = g_ptr_array_index (picker->items, i);
      gboolean match = !searching || model_matches_query (item->model, query);
      gtk_widget_set_visible (item->row, match);
      if (match)
        {
          g_hash_table_add (visible, item->group);
          if (searching && picker->first_ref == NULL)
            picker->first_ref = item->ref;
        }
    }
  for (guint i = 0; i < picker->groups->len; i++)
    {
      GtkWidget *group = g_ptr_array_index (picker->groups, i);
      gtk_widget_set_visible (group, g_hash_table_contains (visible, group));
    }
  gtk_widget_set_visible (picker->empty,
                          searching && picker->first_ref == NULL);
  adw_preferences_page_scroll_to_top (ADW_PREFERENCES_PAGE (picker->list));
}

static void
on_task_search_changed (GtkEditable *editable G_GNUC_UNUSED,
                        gpointer     data)
{
  filter_task_picker (data);
}

static void
on_task_search_activate (GtkSearchEntry *entry G_GNUC_UNUSED,
                         gpointer        data)
{
  TaskPicker *picker = data;
  if (picker->first_ref != NULL)
    select_task_model (picker, picker->first_ref);
}

static void
open_task_picker (AdwActionRow *source,
                  gpointer      data)
{
  ProviderPage *page = data;
  AdwPreferencesDialog *dialog = preferences_dialog (GTK_WIDGET (page->page));
  if (dialog == NULL)
    return;
  gchar **target = g_object_get_data (G_OBJECT (source), "target");
  const gchar *title = target == &app->title_model ? _ ("Title model")
                                                   : _ ("Compression model");
  const gchar *current = *target;

  TaskPicker *picker = g_new0 (TaskPicker, 1);
  picker->parent = page;
  picker->target = target;
  picker->groups = g_ptr_array_new ();
  picker->items = g_ptr_array_new_with_free_func (task_item_free);

  AdwToolbarView *view = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *bar = ADW_HEADER_BAR (adw_header_bar_new ());
  adw_toolbar_view_add_top_bar (view, GTK_WIDGET (bar));

  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (body), clamped_search_entry (&picker->search));

  AdwPreferencesPage *list = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (list), TRUE);
  picker->list = GTK_WIDGET (list);

  AdwPreferencesGroup *follow_group = ADW_PREFERENCES_GROUP (
      adw_preferences_group_new ());
  AdwActionRow *follow = ADW_ACTION_ROW (adw_action_row_new ());
  g_object_set (follow, "use-markup", FALSE, "title", _ ("Follow chat model"),
                "activatable", TRUE, NULL);
  if (current == NULL || !*current)
    adw_action_row_add_suffix (follow, active_check_icon ());
  g_signal_connect (follow, "activated", G_CALLBACK (on_task_item_activated),
                    picker);
  adw_preferences_group_add (follow_group, GTK_WIDGET (follow));
  adw_preferences_page_add (list, follow_group);
  picker->follow_group = GTK_WIDGET (follow_group);

  const gchar *provider_id = NULL;
  AdwPreferencesGroup *group = NULL;
  for (guint i = 0; i < model_count (); i++)
    {
      const Model *model = model_at (i);
      if (g_strcmp0 (provider_id, model->provider_id) != 0)
        {
          provider_id = model->provider_id;
          group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
          g_autofree gchar *escaped = g_markup_escape_text (model->provider,
                                                            -1);
          adw_preferences_group_set_title (group, escaped);
          adw_preferences_page_add (list, group);
          g_ptr_array_add (picker->groups, group);
        }
      AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
      g_object_set (row, "use-markup", FALSE, "title", model_label (model),
                    "activatable", TRUE, NULL);
      if (model->alias != NULL)
        gtk_widget_set_tooltip_text (GTK_WIDGET (row), model->id);
      if (g_strcmp0 (current, model->ref) == 0)
        adw_action_row_add_suffix (row, active_check_icon ());
      g_object_set_data_full (G_OBJECT (row), "model-ref",
                              g_strdup (model->ref), g_free);
      g_signal_connect (row, "activated", G_CALLBACK (on_task_item_activated),
                        picker);
      adw_preferences_group_add (group, GTK_WIDGET (row));

      TaskItem *item = g_new0 (TaskItem, 1);
      item->ref = g_strdup (model->ref);
      item->model = model;
      item->row = GTK_WIDGET (row);
      item->group = group;
      g_ptr_array_add (picker->items, item);
    }

  AdwPreferencesGroup *empty_group = ADW_PREFERENCES_GROUP (
      adw_preferences_group_new ());
  GtkWidget *empty = gtk_label_new (_ ("No matching models"));
  gtk_widget_add_css_class (empty, "dimmed");
  g_object_set (empty, "margin-top", 24, "margin-bottom", 24, NULL);
  adw_preferences_group_add (empty_group, empty);
  gtk_widget_set_visible (GTK_WIDGET (empty_group), FALSE);
  adw_preferences_page_add (list, empty_group);
  picker->empty = GTK_WIDGET (empty_group);

  gtk_box_append (GTK_BOX (body), GTK_WIDGET (list));
  adw_toolbar_view_set_content (view, body);

  AdwNavigationPage *nav = adw_navigation_page_new (GTK_WIDGET (view), title);
  g_object_set_data_full (G_OBJECT (nav), "task-picker", picker,
                          task_picker_free);
  g_signal_connect (picker->search, "changed",
                    G_CALLBACK (on_task_search_changed), picker);
  g_signal_connect (picker->search, "activate",
                    G_CALLBACK (on_task_search_activate), picker);
  g_signal_connect (picker->search, "stop-search",
                    G_CALLBACK (on_search_stop_pop), nav);
  g_signal_connect (nav, "shown", G_CALLBACK (on_page_shown_focus),
                    picker->search);
  adw_preferences_dialog_push_subpage (dialog, nav);
}

typedef struct
{
  gchar       **target;
  const gchar  *values[EFFORT_COUNT + 1];
  guint         saved;
} TaskEffort;

static void
on_task_effort (AdwComboRow *row,
                GParamSpec  *pspec G_GNUC_UNUSED,
                gpointer     data)
{
  TaskEffort *choice = data;
  guint index = adw_combo_row_get_selected (row);
  if (index == choice->saved || index == GTK_INVALID_LIST_POSITION)
    return;
  const gchar *key = choice->target == &app->title_effort ? "title_effort"
                                                         : "summary_effort";
  if (!config_set (key, choice->values[index]))
    {
      adw_combo_row_set_selected (row, choice->saved);
      settings_toast (GTK_WIDGET (row), _ ("Failed to save settings"));
      return;
    }
  choice->saved = index;
  g_free (*choice->target);
  *choice->target = g_strdup (choice->values[index]);
}

static AdwPreferencesGroup *
task_group (ProviderPage *page,
            const gchar  *title,
            gchar       **target)
{
  gboolean is_title = target == &app->title_model;
  AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP (
      adw_preferences_group_new ());
  adw_preferences_group_set_title (group, title);
  g_autofree gchar *subtitle = task_row_subtitle (*target, is_title);
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  g_object_set (row, "use-markup", FALSE, "title", _ ("Model"), "subtitle",
                subtitle, "subtitle-lines", 0, "activatable", TRUE, NULL);
  adw_action_row_add_suffix (
      row, gtk_image_new_from_icon_name ("go-next-symbolic"));
  g_object_set_data (G_OBJECT (row), "target", target);
  g_signal_connect (row, "activated", G_CALLBACK (open_task_picker), page);
  adw_preferences_group_add (group, GTK_WIDGET (row));

  const gchar *active_ref = (*target != NULL && **target) ? *target
                                                          : app->model;
  const Model *model = model_lookup (active_ref);
  if (!model_can_cycle_effort (model))
    return group;
  TaskEffort *choice = g_new0 (TaskEffort, 1);
  choice->target = is_title ? &app->title_effort : &app->summary_effort;
  g_autoptr (GtkStringList) labels = gtk_string_list_new (NULL);
  gtk_string_list_append (labels, _ ("Default"));
  guint index = 0;
  for (guint i = 0; i < EFFORT_COUNT; i++)
    {
      if (!(model->efforts & (1u << i)))
        continue;
      gtk_string_list_append (labels, _ (EFFORTS[i].label));
      choice->values[++index] = EFFORTS[i].value;
      if (g_strcmp0 (*choice->target, EFFORTS[i].value) == 0)
        choice->saved = index;
    }
  AdwComboRow *combo = ADW_COMBO_ROW (adw_combo_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (combo),
                                 _ ("Reasoning level"));
  if (is_title && model->native_title && g_str_equal (app->model, model->ref))
    {
      adw_action_row_set_subtitle (
          ADW_ACTION_ROW (combo),
          _ ("Choosing a level sends a separate title request"));
    }
  adw_combo_row_set_model (combo, G_LIST_MODEL (labels));
  adw_combo_row_set_selected (combo, choice->saved);
  g_object_set_data_full (G_OBJECT (combo), "task-effort", choice, g_free);
  g_signal_connect (combo, "notify::selected", G_CALLBACK (on_task_effort),
                    choice);
  adw_preferences_group_add (group, GTK_WIDGET (combo));
  return group;
}

static gchar *
provider_row_subtitle (JsonObject *obj)
{
  const gchar *url = member_string (obj, "base_url");
  g_autofree gchar *display = NULL;
  if (url != NULL && *url)
    {
      const gchar *rest = url;
      if (g_str_has_prefix (rest, "https://"))
        rest += strlen ("https://");
      else if (g_str_has_prefix (rest, "http://"))
        rest += strlen ("http://");
      gsize len = strlen (rest);
      while (len > 0 && rest[len - 1] == '/')
        len--;
      if (len > 0)
        display = g_strndup (rest, len);
    }
  guint count = provider_model_count (obj);
  g_autofree gchar *models_text = g_strdup_printf (
      ngettext ("%u model", "%u models", count), count);
  if (display != NULL)
    return g_strdup_printf ("%s · %s", display, models_text);
  return g_steal_pointer (&models_text);
}

static void
populate_page (ProviderPage *page)
{
  if (page->providers != NULL)
    {
      adw_preferences_page_remove (page->page, page->providers);
      adw_preferences_page_remove (page->page, page->title);
      adw_preferences_page_remove (page->page, page->summary);
    }
  page->providers = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (page->providers, _ ("OpenAI compatible"));
  adw_preferences_page_add (page->page, page->providers);
  guint count = app->providers != NULL ? json_array_get_length (app->providers)
                                       : 0;
  for (guint i = 0; i <= count; i++)
    {
      const gchar *title = _ ("Add provider");
      g_autofree gchar *subtitle = NULL;
      if (i < count)
        {
          JsonNode *node = json_array_get_element (app->providers, i);
          if (!JSON_NODE_HOLDS_OBJECT (node))
            continue;
          JsonObject *obj = json_node_get_object (node);
          const gchar *uuid = member_string (obj, "id");
          title = member_string (obj, "name");
          if (uuid == NULL || !g_uuid_string_is_valid (uuid) || title == NULL)
            continue;
          subtitle = provider_row_subtitle (obj);
        }
      GtkWidget *row = adw_action_row_new ();
      g_object_set (row, "use-markup", FALSE, "title", title, "activatable",
                    TRUE, NULL);
      if (subtitle != NULL)
        g_object_set (row, "subtitle", subtitle, "subtitle-lines", 1, NULL);
      g_object_set_data (G_OBJECT (row), "idx", GUINT_TO_POINTER (i));
      g_signal_connect (row, "activated", G_CALLBACK (open_editor), page);
      const gchar *icon = i == count ? "list-add-symbolic" : "go-next-symbolic";
      adw_action_row_add_suffix (ADW_ACTION_ROW (row),
                                 gtk_image_new_from_icon_name (icon));
      adw_preferences_group_add (page->providers, row);
    }
  page->title = task_group (page, _ ("Title generation"), &app->title_model);
  adw_preferences_page_add (page->page, page->title);
  page->summary = task_group (page, _ ("Context compression"),
                              &app->summary_model);
  adw_preferences_page_add (page->page, page->summary);
  gtk_widget_set_sensitive (GTK_WIDGET (page->page), !request_busy ());
}

void
refresh_providers_ui (void)
{
  g_autoptr (AdwPreferencesPage) page = g_weak_ref_get (&open_providers_page);
  if (page != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (page), !request_busy ());
}

void
setup_providers (GtkBuilder *builder)
{
  ProviderPage *page = g_new0 (ProviderPage, 1);
  page->page = ADW_PREFERENCES_PAGE (
      gtk_builder_get_object (builder, "providers_page"));
  g_object_set_data_full (G_OBJECT (page->page), "providers", page, g_free);
  g_weak_ref_set (&open_providers_page, page->page);
  populate_page (page);
}
