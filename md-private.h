/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "md.h"

#include <gtksourceview/gtksource.h>
#include <md4c.h>

#define QUOTE_INDENT 14
#define MD_RENDER_FLAGS (MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | \
                         MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEAUTOLINKS)

typedef struct
{
  GtkWidget parent_instance;
} MdHScroll;

typedef GtkWidgetClass MdHScrollClass;

typedef struct
{
  GtkWidget     *child;
  GtkAdjustment *hadjustment;

  int            min_content_width;
  gboolean       allocating;
} MdHScrollPrivate;

typedef struct
{
  GWeakRef      widget;
  gchar        *url;
  GCancellable *cancel;
  guint         timeout;
} ImageRequest;

typedef struct
{
  GtkWidget *label;  /* Borrowed child of the table grid. */
  gchar     *markup; /* Owned last markup written to label. */
  MD_ALIGN   align;
  gboolean   header;
} TableCellState;

typedef struct
{
  GtkWidget *sep;   /* Borrowed separator above this row, or NULL. */
  GPtrArray *cells; /* Owned TableCellState elements. */
} TableRowState;

typedef struct
{
  GtkGrid   *grid; /* Borrowed child of the table card box. */
  guint      cols;
  GPtrArray *rows; /* Owned TableRowState elements. */
} TableCardState;

typedef struct
{
  GtkTextView parent_instance;
} MdTextView;

typedef GtkTextViewClass MdTextViewClass;

typedef struct
{
  gboolean         selecting;
  graphene_point_t pointer;

  guint            scroll_tick;
  gint64           scroll_time;

  gboolean         streaming_cursor;
  gboolean         has_quotes;
  gboolean         has_links;
  gboolean         hover_link;
  gchar           *hover_href;

  GHashTable      *link_tags;      /* Owned; maps href to borrowed tag. */
  GtkTextTag      *empty_link_tag; /* Borrowed from the view's buffer. */
  GHashTable      *marker_widths;  /* Owned; caches marker prefix widths. */

  gboolean         had_selection;
  int              sel_start_line;
  int              sel_end_line;
  GtkTextTag      *invalidate_tag; /* Borrowed from the view's buffer. */
} MdTextViewPrivate;

typedef struct
{
  gchar       *name;
  GtkTextMark *mark;
} Scope;

typedef struct
{
  GtkBox         *box;
  GtkTextView    *view;
  GtkTextBuffer  *buffer;

  GPtrArray      *spans;  /* Track open inline tags. */
  GArray         *scopes; /* Track open paragraph scopes for list items,
                             headings, and quotes. */
  GArray         *ol_numbers;
  GArray         *li_quote_depths;
  int             list_depth;
  int             quote_depth;
  gboolean        p_quoted;
  gboolean        h_quoted;
  int             last_block;

  gboolean        in_code;
  gboolean        in_cell;
  GString        *cell;
  GString        *image_alt;
  gchar          *image_src;
  guint           image_depth;
  GString        *code;
  gchar          *code_lang;
  MD_ALIGN        cell_align;
  gboolean        cell_header;

  GtkGrid        *grid;
  TableCardState *table_state;
  guint           table_row;
  unsigned        col_count;
  int             row_slot;
  int             col;

  GPtrArray      *record_widgets;   /* Borrowed; tracks newly created tail
                                       widgets during streaming. */
  GPtrArray      *record_link_tags; /* Borrowed; tracks newly created tail
                                       link tags during streaming. */
  GPtrArray      *reuse_code_cards; /* Borrowed owned-ref pool of tail code
                                       cards for in-place reuse. */
  GPtrArray      *reuse_tables;     /* Borrowed owned-ref pool of tail table
                                       cards for incremental row updates. */
  gboolean        continuing_list;
  gboolean        defer_images;
} MdCtx;

/* Theme & registry helpers (md-widgets.c). */
gboolean           md_current_dark             (void);
GdkRGBA            md_link_foreground          (gboolean          dark);
GdkRGBA            md_inline_code_background   (gboolean          dark);
void               md_register_text_view       (GtkTextView      *view);
guint              md_code_buffer_count        (void);
guint              md_text_view_count          (void);

/* Horizontal scroll container & layout helpers (md-widgets.c). */
GType              md_hscroll_get_type         (void);
MdHScrollPrivate  *md_hscroll_get_private      (MdHScroll        *self);
/* Return a floating GtkWidget taking ownership of child. */
GtkWidget         *md_hscroll_new              (GtkWidget        *child,
                                                int               min_width);
void               md_defer_resize             (GtkWidget        *widget);

/* Code cards (md-widgets.c). */
/* Return a borrowed GtkSourceLanguage, or NULL. */
GtkSourceLanguage *md_lookup_language          (const gchar      *lang);
/* Return an owned copy of the code card's text, or NULL. */
gchar             *md_code_card_copy_text      (GtkWidget        *button);
void               md_code_card_set_text       (GtkWidget        *card,
                                                const gchar      *code,
                                                gsize             len);
/* Return a floating code card; buffer_out and copy_out are borrowed. */
GtkWidget         *md_code_card_create         (const gchar      *lang,
                                                const gchar      *code,
                                                GtkSourceBuffer **buffer_out,
                                                GtkWidget       **copy_out);
/* Return a floating code card widget. */
GtkWidget         *md_code_card                (const gchar      *lang,
                                                const gchar      *code);
/* Return an owned (non-floating) widget removed from pool, or NULL. */
GtkWidget         *md_take_reusable_code_card  (GPtrArray        *pool,
                                                const gchar      *lang);

/* Remote images (md-widgets.c). */
gboolean           md_image_url_allowed        (const gchar      *url);
void               md_image_size_prepared      (GdkPixbufLoader  *loader,
                                                gint              width,
                                                gint              height,
                                                gpointer          data);
/* Return an owned thumbnail GdkPixbuf. */
GdkPixbuf         *md_image_thumbnail          (GdkPixbuf        *pixbuf);
gboolean           md_image_timed_out          (gpointer          data);
void               md_start_image_request      (GtkWidget        *box,
                                                const gchar      *url);
/* Return a floating image container widget. */
GtkWidget         *md_image_widget             (const gchar      *url,
                                                const gchar      *alt,
                                                gboolean          fetch);

/* Table cards (md-widgets.c). */
void               md_table_cell_state_free    (gpointer          data);
void               md_table_row_state_free     (gpointer          data);
void               md_table_card_state_free    (gpointer          data);
void               md_cell_set_markup          (GtkLabel         *label,
                                                const gchar      *markup,
                                                gboolean          header);
/* Return a floating table cell GtkLabel. */
GtkWidget         *md_cell_label               (const gchar      *markup,
                                                MD_ALIGN          align,
                                                gboolean          header);
/* Return an owned (non-floating) table card removed from pool, or NULL. */
GtkWidget         *md_take_reusable_table_card (GPtrArray        *pool,
                                                guint             cols);

/* MdTextView & rendering context (md-view.c). */
GType              md_text_view_get_type       (void);
MdTextViewPrivate *md_text_view_get_private    (MdTextView       *view);
void               md_text_view_set_cursor     (GtkTextView      *view,
                                                gboolean          active);
GQuark             md_gap_quark                (void);
void               md_line_quote_info          (const GtkTextIter *line_start,
                                                int               *depth_out,
                                                int               *base_out);
void               md_push_scope               (MdCtx            *ctx,
                                                const gchar      *name);
void               md_ctx_clear                (MdCtx            *ctx);
void               md_parse_into_ctx           (MdCtx            *ctx,
                                                const gchar      *text,
                                                gsize             len);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (MdCtx, md_ctx_clear)

/* Streaming scanners (md-stream.c). */
gsize              md_stream_committed         (const MdStream   *stream);
gboolean           md_is_thematic_break        (const gchar      *line,
                                                gsize             len);
gboolean           md_parse_top_list_item      (const gchar      *line,
                                                gsize             len,
                                                gchar            *kind_out,
                                                gint64           *num_out);
/* Return an owned string with unclosed inline tail markers closed, or NULL. */
gchar             *md_close_incomplete_tail    (const gchar      *tail,
                                                gsize             len);
