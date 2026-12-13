/* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include "md-private.h"

#include <string.h>

/* ---------- incremental streaming ---------- */

struct _MdStream
{
  GtkBox          *box;    /* Borrowed target container. */
  GtkWidget       *anchor; /* Borrowed last child before stream content. */

  gsize            committed;
  int              committed_last_block;
  gboolean         continuing_list;

  GtkTextView     *tail_view;      /* Borrowed child of box. */
  GtkTextMark     *tail_mark;      /* Owned by tail_view's buffer. */
  GtkTextView     *cursor_view;    /* Borrowed child showing the live caret. */
  GPtrArray       *tail_widgets;   /* Borrowed extra tail widgets. */
  GPtrArray       *tail_link_tags; /* Borrowed link tags created for tail. */

  GtkWidget       *live_code_card;
  GtkSourceBuffer *live_code_buffer;
  GtkWidget       *live_code_copy;
  gsize            live_code_start;
  gsize            live_code_scanned;
  gsize            live_code_inserted;
  gboolean         live_code_trailing_nl;
  gchar            live_fence_char;
  guint            live_fence_len;
  guint            live_fence_indent;
};

static gboolean
line_is_blank (const gchar *line,
               gsize        len)
{
  for (gsize i = 0; i < len; i++)
    {
      if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
    }
  return TRUE;
}

/* Match a CommonMark top-level fenced code opener (0-3 leading spaces). */
static gboolean
parse_fence_open (const gchar  *line,
                  gsize         len,
                  gboolean      require_zero_indent,
                  gchar        *fence_char_out,
                  guint        *fence_len_out,
                  guint        *indent_out,
                  const gchar **lang_out,
                  gsize        *lang_len_out)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  gsize indent = i;
  if (require_zero_indent && i > 0)
    return FALSE;
  if (i >= len || (line[i] != '`' && line[i] != '~'))
    return FALSE;

  gchar ch = line[i];
  gsize start = i;
  while (i < len && line[i] == ch)
    i++;
  guint count = (guint) (i - start);
  if (count < 3)
    return FALSE;

  if (ch == '`')
    {
      for (gsize j = i; j < len; j++)
        {
          if (line[j] == '`')
            return FALSE;
        }
    }

  while (i < len && (line[i] == ' ' || line[i] == '\t'))
    i++;
  gsize lang_start = i;
  while (i < len && line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
    i++;

  if (fence_char_out != NULL)
    *fence_char_out = ch;
  if (fence_len_out != NULL)
    *fence_len_out = count;
  if (indent_out != NULL)
    *indent_out = (guint) indent;
  if (lang_out != NULL)
    *lang_out = line + lang_start;
  if (lang_len_out != NULL)
    *lang_len_out = i - lang_start;
  return TRUE;
}

static gboolean
is_fence_close (const gchar *line,
                gsize        len,
                gchar        fence_char,
                guint        fence_len)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  gsize start = i;
  while (i < len && line[i] == fence_char)
    i++;
  if (i - start < fence_len)
    return FALSE;
  while (i < len)
    {
      if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
      i++;
    }
  return TRUE;
}

/* Return TRUE if a partial trailing line could become a closing fence. */
static gboolean
is_potential_fence_close (const gchar *line,
                          gsize        len,
                          gchar        fence_char)
{
  gsize i = 0;
  while (i < len && line[i] == ' ' && i < 3)
    i++;
  gsize start = i;
  while (i < len && line[i] == fence_char)
    i++;
  if (i == start)
    return FALSE;
  while (i < len)
    {
      if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
      i++;
    }
  return TRUE;
}

static gboolean
line_continues_container (const gchar *line,
                          gsize        len)
{
  if (len == 0)
    return FALSE;
  if (line[0] == ' ' || line[0] == '\t' || line[0] == '>' || line[0] == '[')
    return TRUE;
  if ((line[0] == '-' || line[0] == '*' || line[0] == '+') &&
      (len == 1 || line[1] == ' ' || line[1] == '\t' || line[1] == '\r'))
    {
      return TRUE;
    }
  if (g_ascii_isdigit (line[0]))
    {
      gsize i = 0;
      while (i < len && i < 9 && g_ascii_isdigit (line[i]))
        i++;
      if (i < len && (line[i] == '.' || line[i] == ')') &&
          (i + 1 == len || line[i + 1] == ' ' || line[i + 1] == '\t' ||
           line[i + 1] == '\r'))
        {
          return TRUE;
        }
    }
  return FALSE;
}

gboolean
md_is_thematic_break (const gchar *line,
                      gsize        len)
{
  gsize i = 0;
  while (i < len && i < 3 && line[i] == ' ')
    i++;
  if (i >= len || (line[i] != '-' && line[i] != '*' && line[i] != '_'))
    return FALSE;
  gchar marker = line[i];
  guint count = 0;
  for (; i < len; i++)
    {
      if (line[i] == marker)
        count++;
      else if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        return FALSE;
    }
  return count >= 3;
}

gboolean
md_parse_top_list_item (const gchar *line,
                        gsize        len,
                        gchar       *kind_out,
                        gint64      *num_out)
{
  if (len < 2 || md_is_thematic_break (line, len))
    return FALSE;
  if ((line[0] == '-' || line[0] == '*' || line[0] == '+') &&
      (line[1] == ' ' || line[1] == '\t'))
    {
      *kind_out = line[0];
      *num_out = -1;
      return TRUE;
    }
  if (g_ascii_isdigit (line[0]))
    {
      gsize i = 0;
      gint64 value = 0;
      while (i < len && i < 9 && g_ascii_isdigit (line[i]))
        {
          value = value * 10 + (line[i] - '0');
          i++;
        }
      if (i + 1 < len && (line[i] == '.' || line[i] == ')') &&
          (line[i + 1] == ' ' || line[i + 1] == '\t'))
        {
          *kind_out = line[i];
          *num_out = value;
          return TRUE;
        }
    }
  return FALSE;
}

/* Skip nested blockquote, indentation, and list-item prefixes on one line. */
static gsize
strip_container_prefix (const gchar *line,
                        gsize        len)
{
  gsize i = 0;
  for (;;)
    {
      while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
      if (i < len && line[i] == '>')
        {
          i++;
          if (i < len && line[i] == ' ')
            i++;
          continue;
        }
      gchar kind = 0;
      gint64 num = -1;
      if (i < len &&
          md_parse_top_list_item (line + i, len - i, &kind, &num))
        {
          if (num < 0)
            {
              i += 2;
            }
          else
            {
              while (i < len && g_ascii_isdigit (line[i]))
                i++;
              i += 2;
            }
          continue;
        }
      break;
    }
  return i;
}

/* Use the renderer's dialect for raw HTML. Only md4c knows where an
   enclosing list or quote ends and whether indentation starts code. */
typedef struct
{
  gsize    start, end;
  gboolean top_level;
} HtmlRange;

typedef struct
{
  const gchar *text;
  gsize        len;
  GArray      *ranges;
  guint        depth;
  gboolean     in_html;
  HtmlRange    block;
} HtmlScan;

static int
scan_enter_block (MD_BLOCKTYPE  type,
                  void         *detail G_GNUC_UNUSED,
                  void         *data)
{
  HtmlScan *scan = data;
  if (type == MD_BLOCK_HTML)
    {
      scan->in_html = TRUE;
      scan->block = (HtmlRange){ G_MAXSIZE, 0, scan->depth == 1 };
    }
  scan->depth++;
  return 0;
}

static int
scan_leave_block (MD_BLOCKTYPE  type,
                  void         *detail G_GNUC_UNUSED,
                  void         *data)
{
  HtmlScan *scan = data;
  scan->depth--;
  if (type == MD_BLOCK_HTML)
    {
      if (scan->block.start == G_MAXSIZE ||
          scan->block.end <= scan->block.start)
        {
          return 1;
        }
      g_array_append_val (scan->ranges, scan->block);
      scan->in_html = FALSE;
    }
  return 0;
}

static int
scan_span (MD_SPANTYPE  type G_GNUC_UNUSED,
           void        *detail G_GNUC_UNUSED,
           void        *data G_GNUC_UNUSED)
{
  return 0;
}

static int
scan_html_text (MD_TEXTTYPE     type,
                const MD_CHAR  *text,
                MD_SIZE         size,
                void           *data)
{
  HtmlScan *scan = data;
  if (!scan->in_html || type != MD_TEXT_HTML || size == 0)
    return 0;

  /* md4c emits source slices plus synthetic indentation and one LF per
     verbatim line. Only a source slice can locate the opening tag. */
  HtmlRange *block = &scan->block;
  if (block->start == G_MAXSIZE && text[0] == '<')
    {
      guintptr offset = (guintptr) text - (guintptr) scan->text;
      if (offset >= scan->len)
        return 1;
      while (offset > 0 && scan->text[offset - 1] != '\n')
        offset--;
      block->start = block->end = offset;
    }
  if (size == 1 && text[0] == '\n' && block->start != G_MAXSIZE)
    {
      const gchar *nl = memchr (scan->text + block->end, '\n',
                                scan->len - block->end);
      block->end = nl != NULL ? (gsize) (nl - scan->text) + 1 : scan->len;
    }
  return 0;
}

static const MD_PARSER HTML_SCAN_PARSER = {
  .flags = MD_RENDER_FLAGS,
  .enter_block = scan_enter_block,
  .leave_block = scan_leave_block,
  .enter_span = scan_span,
  .leave_span = scan_span,
  .text = scan_html_text,
};

/* Scan markdown[start..len) for the latest safe top-level block boundary. */
static gsize
find_commit_boundary (const gchar *text,
                      gsize        start,
                      gsize        len,
                      gboolean    *list_cont_out,
                      gboolean    *html_tail)
{
  g_autoptr (GArray) ranges = NULL;
  guint range_index = 0;
  if (memchr (text + start, '<', len - start) != NULL)
    {
      ranges = g_array_new (FALSE, FALSE, sizeof (HtmlRange));
      HtmlScan scan = { .text = text, .len = len, .ranges = ranges };
      if (md_parse (text + start, (MD_SIZE) (len - start),
                    &HTML_SCAN_PARSER, &scan) != 0)
        {
          /* If source positions are unavailable, keep the tail reparsable. */
          *html_tail = TRUE;
          return start;
        }
      if (ranges->len > 0)
        {
          HtmlRange last = g_array_index (ranges, HtmlRange, ranges->len - 1);
          *html_tail = last.end == len;
        }
    }
  gboolean in_fence = FALSE;
  gchar fence_char = 0;
  guint fence_len = 0;
  gboolean seen_content = FALSE;
  gboolean seen_blank = FALSE;
  gboolean in_container = FALSE;
  gboolean in_top_list = FALSE;
  gchar list_kind = 0;
  gint64 list_num = -1;
  gsize blank_end = start;
  gsize best = start;
  gboolean best_list_cont = FALSE;
  gsize pos = start;

  while (pos < len)
    {
      const gchar *nl = memchr (text + pos, '\n', len - pos);
      gboolean complete = nl != NULL;
      gsize line_len = complete ? (gsize) (nl - (text + pos)) : len - pos;
      gsize next = complete ? pos + line_len + 1 : len;
      const gchar *line = text + pos;

      if (in_fence)
        {
          if (complete &&
              is_fence_close (line, line_len, fence_char, fence_len))
            {
              in_fence = FALSE;
              seen_content = FALSE;
              seen_blank = FALSE;
              in_container = FALSE;
              in_top_list = FALSE;
              best = next;
              best_list_cont = FALSE;
            }
          pos = next;
          continue;
        }

      if (ranges != NULL && range_index < ranges->len)
        {
          HtmlRange block = g_array_index (ranges, HtmlRange, range_index);
          if (block.start == pos)
            {
              if (seen_blank && block.top_level)
                {
                  best = blank_end;
                  best_list_cont = FALSE;
                }
              in_container = !block.top_level;
              seen_content = TRUE;
              seen_blank = FALSE;
              in_top_list = FALSE;
              pos = block.end;
              range_index++;
              continue;
            }
        }

      if (!complete)
        {
          /* Commit blocks before a blank line as soon as a new top-level block
             starts on the partial line. */
          if (seen_blank && !line_is_blank (line, line_len) &&
              !line_continues_container (line, line_len))
            {
              best = blank_end;
              best_list_cont = FALSE;
            }
          else if (!seen_blank && in_top_list)
            {
              gchar item_kind = 0;
              gint64 item_num = -1;
              if (md_parse_top_list_item (line, line_len, &item_kind,
                                          &item_num) &&
                  item_kind == list_kind &&
                  (list_num < 0 || item_num == list_num + 1))
                {
                  best = pos;
                  best_list_cont = TRUE;
                }
            }
          break;
        }

      if (line_is_blank (line, line_len))
        {
          if (seen_content)
            {
              seen_blank = TRUE;
              blank_end = next;
            }
          in_top_list = FALSE;
          pos = next;
          continue;
        }

      gchar opened_char = 0;
      guint opened_len = 0;
      if (parse_fence_open (line, line_len, in_container, &opened_char,
                            &opened_len, NULL, NULL, NULL))
        {
          if (seen_blank)
            {
              best = blank_end;
              best_list_cont = FALSE;
            }
          else if (seen_content && !in_container)
            {
              best = pos;
              best_list_cont = FALSE;
            }
          in_fence = TRUE;
          fence_char = opened_char;
          fence_len = opened_len;
          seen_content = TRUE;
          seen_blank = FALSE;
          in_container = FALSE;
          in_top_list = FALSE;
          pos = next;
          continue;
        }

      gchar item_kind = 0;
      gint64 item_num = -1;
      if (!seen_blank &&
          md_parse_top_list_item (line, line_len, &item_kind, &item_num) &&
          (!seen_content || item_num < 0 || item_num == 1 ||
           (in_top_list && list_num >= 0 && item_kind == list_kind)))
        {
          if (in_top_list && item_kind == list_kind &&
              (list_num < 0 || item_num == list_num + 1))
            {
              best = pos;
              best_list_cont = TRUE;
            }
          if (in_top_list && item_kind == list_kind && list_num >= 0)
            list_num++;
          else
            list_num = item_num;
          in_top_list = TRUE;
          list_kind = item_kind;
          in_container = TRUE;
          seen_content = TRUE;
          seen_blank = FALSE;
          pos = next;
          continue;
        }

      in_top_list = FALSE;
      gboolean container = line_continues_container (line, line_len);
      if (seen_blank && !container)
        {
          best = blank_end;
          best_list_cont = FALSE;
          in_container = FALSE;
        }
      else if (container)
        {
          in_container = TRUE;
        }
      else if (line[0] == '#')
        {
          in_container = FALSE;
        }

      seen_content = TRUE;
      seen_blank = FALSE;
      pos = next;
    }

  if (list_cont_out != NULL)
    *list_cont_out = best_list_cont;
  return best;
}

static gboolean
has_link_reference_def (const gchar *text,
                        gsize        len)
{
  gboolean in_fence = FALSE;
  gchar fence_char = 0;
  guint fence_len = 0;
  gsize pos = 0;

  while (pos < len)
    {
      const gchar *nl = memchr (text + pos, '\n', len - pos);
      gsize line_len = nl != NULL ? (gsize) (nl - (text + pos)) : len - pos;
      gsize next = nl != NULL ? pos + line_len + 1 : len;
      const gchar *line = text + pos;

      if (in_fence)
        {
          if (is_fence_close (line, line_len, fence_char, fence_len))
            in_fence = FALSE;
          pos = next;
          continue;
        }

      if (parse_fence_open (line, line_len, FALSE, &fence_char, &fence_len,
                            NULL, NULL, NULL))
        {
          in_fence = TRUE;
          pos = next;
          continue;
        }

      gsize i = 0;
      while (i < line_len && line[i] == ' ' && i < 3)
        i++;
      if (i < line_len && line[i] == '[')
        {
          gsize close = i + 1;
          while (close < line_len && line[close] != ']')
            {
              if (line[close] == '\\' && close + 1 < line_len)
                close++;
              close++;
            }
          if (close > i + 1 && close + 1 < line_len && line[close] == ']' &&
              line[close + 1] == ':')
            {
              return TRUE;
            }
        }
      pos = next;
    }
  return FALSE;
}

/* Return TRUE if a trailing partial line looks like a fence opener being typed
   (e.g. "``" or "```py" without a newline yet). */
static gboolean
trailing_line_is_fence_prefix (const gchar *text,
                               gsize        len)
{
  gsize line_start = len;
  while (line_start > 0 && text[line_start - 1] != '\n')
    line_start--;
  const gchar *line = text + line_start;
  gsize line_len = len - line_start;

  gsize i = strip_container_prefix (line, line_len);
  if (i >= line_len || (line[i] != '`' && line[i] != '~'))
    return FALSE;
  gchar ch = line[i];
  gsize start = i;
  while (i < line_len && line[i] == ch)
    i++;
  gsize count = i - start;
  /* Two ticks alone at line start or three+ ticks with an info string. */
  if (count >= 3)
    return TRUE;
  return count >= 1 && i == line_len;
}

typedef struct
{
  const gchar *marker;
  gsize        content;
} InlineDelim;

static int
find_delim (const InlineDelim *delims,
            guint              count,
            const gchar       *marker)
{
  for (guint i = count; i > 0; i--)
    {
      if (g_str_equal (delims[i - 1].marker, marker))
        return (int) (i - 1);
    }
  return -1;
}

static void
pop_delim (InlineDelim *delims,
           guint       *count,
           int          index)
{
  if (index < 0 || (guint) index >= *count)
    return;
  for (guint i = (guint) index; i + 1 < *count; i++)
    delims[i] = delims[i + 1];
  (*count)--;
}

static void
push_delim (InlineDelim *delims,
            guint       *count,
            guint        capacity,
            const gchar *marker)
{
  if (*count >= capacity)
    return;
  delims[*count].marker = marker;
  delims[*count].content = 0;
  (*count)++;
}

static void
bump_delim_content (InlineDelim *delims,
                    guint        count)
{
  for (guint i = 0; i < count; i++)
    delims[i].content++;
}

/* Return an owned copy of tail with unclosed inline markers temporarily closed,
   or NULL when tail can be parsed as-is. */
gchar *
md_close_incomplete_tail (const gchar *tail,
                          gsize        len)
{
  if (len == 0 || trailing_line_is_fence_prefix (tail, len))
    return NULL;

  /* Track nested fenced code blocks (e.g. inside lists or quotes) so unclosed
     fences are left for md4c as-is and closed fences do not leak markers. */
  gboolean in_fence = FALSE;
  gchar fence_char = 0;
  guint fence_len = 0;
  gsize scan = 0;
  for (gsize pos = 0; pos < len;)
    {
      const gchar *nl = memchr (tail + pos, '\n', len - pos);
      gboolean complete = nl != NULL;
      gsize line_len = complete ? (gsize) (nl - (tail + pos)) : len - pos;
      gsize next = complete ? pos + line_len + 1 : len;
      const gchar *line = tail + pos;
      gsize off = strip_container_prefix (line, line_len);
      const gchar *sub = line + off;
      gsize sub_len = line_len - off;

      if (in_fence)
        {
          if (complete &&
              is_fence_close (sub, sub_len, fence_char, fence_len))
            {
              in_fence = FALSE;
              scan = next;
            }
        }
      else
        {
          gchar opened_char = 0;
          guint opened_len = 0;
          if (parse_fence_open (sub, sub_len, FALSE, &opened_char, &opened_len,
                                NULL, NULL, NULL))
            {
              if (!complete)
                return NULL;
              in_fence = TRUE;
              fence_char = opened_char;
              fence_len = opened_len;
            }
          else if (complete && line_is_blank (sub, sub_len))
            {
              scan = next;
            }
        }
      pos = next;
    }
  if (in_fence)
    return NULL;

  gsize code_ticks = 0;
  gsize code_content = 0;
  InlineDelim delims[8];
  guint delim_len = 0;
  gboolean in_link_url = FALSE;

  for (gsize i = scan; i < len;)
    {
      if (code_ticks > 0)
        {
          if (tail[i] == '`')
            {
              gsize run = 0;
              while (i + run < len && tail[i + run] == '`')
                run++;
              if (run == code_ticks)
                {
                  code_ticks = 0;
                  code_content = 0;
                }
              else
                {
                  code_content += run;
                }
              i += run;
              continue;
            }
          code_content++;
          i++;
          continue;
        }

      if (in_link_url)
        {
          if (tail[i] == ')' || tail[i] == '\n')
            in_link_url = FALSE;
          i++;
          continue;
        }

      if (tail[i] == '\\' && i + 1 < len)
        {
          bump_delim_content (delims, delim_len);
          i += 2;
          continue;
        }

      if (tail[i] == '`')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '`')
            run++;
          code_ticks = run;
          code_content = 0;
          i += run;
          continue;
        }

      if (tail[i] == ']' && i + 1 < len && tail[i + 1] == '(')
        {
          in_link_url = TRUE;
          i += 2;
          continue;
        }

      if (tail[i] == '~' && i + 1 < len && tail[i + 1] == '~')
        {
          int idx = find_delim (delims, delim_len, "~~");
          if (idx >= 0)
            pop_delim (delims, &delim_len, idx);
          else if (i + 2 < len && !g_ascii_isspace (tail[i + 2]))
            push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "~~");
          i += 2;
          continue;
        }

      if (tail[i] == '*')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '*')
            run++;
          if (run == 3)
            {
              int bold_idx = find_delim (delims, delim_len, "**");
              int em_idx = find_delim (delims, delim_len, "*");
              if (bold_idx >= 0 && em_idx >= 0)
                {
                  if (bold_idx > em_idx)
                    {
                      pop_delim (delims, &delim_len, bold_idx);
                      pop_delim (delims, &delim_len, em_idx);
                    }
                  else
                    {
                      pop_delim (delims, &delim_len, em_idx);
                      pop_delim (delims, &delim_len, bold_idx);
                    }
                }
              else if (i + 3 < len && !g_ascii_isspace (tail[i + 3]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "**");
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "*");
                }
            }
          else if (run == 2)
            {
              int idx = find_delim (delims, delim_len, "**");
              if (idx >= 0)
                pop_delim (delims, &delim_len, idx);
              else if (i + 2 < len && !g_ascii_isspace (tail[i + 2]))
                push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "**");
            }
          else if (run == 1)
            {
              int idx = find_delim (delims, delim_len, "*");
              if (idx >= 0 && i > scan && !g_ascii_isspace (tail[i - 1]))
                pop_delim (delims, &delim_len, idx);
              else if (i + 1 < len && !g_ascii_isspace (tail[i + 1]))
                push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "*");
            }
          i += run;
          continue;
        }

      if (tail[i] == '_')
        {
          gsize run = 0;
          while (i + run < len && tail[i + run] == '_')
            run++;
          gboolean prev_alnum = i > scan && g_ascii_isalnum (tail[i - 1]);
          gboolean next_alnum =
              i + run < len && g_ascii_isalnum (tail[i + run]);
          if (run == 2)
            {
              int idx = find_delim (delims, delim_len, "__");
              if (idx >= 0 && !next_alnum)
                {
                  pop_delim (delims, &delim_len, idx);
                }
              else if (!prev_alnum && i + 2 < len &&
                       !g_ascii_isspace (tail[i + 2]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "__");
                }
            }
          else if (run == 1)
            {
              int idx = find_delim (delims, delim_len, "_");
              if (idx >= 0 && !next_alnum && i > scan &&
                  !g_ascii_isspace (tail[i - 1]))
                {
                  pop_delim (delims, &delim_len, idx);
                }
              else if (!prev_alnum && i + 1 < len &&
                       !g_ascii_isspace (tail[i + 1]))
                {
                  push_delim (delims, &delim_len, G_N_ELEMENTS (delims), "_");
                }
            }
          i += run;
          continue;
        }

      if (!g_ascii_isspace (tail[i]))
        bump_delim_content (delims, delim_len);
      i++;
    }

  gboolean close_code = code_ticks > 0 && code_content > 0;
  gboolean close_link = !close_code && in_link_url;
  gboolean close_delims = FALSE;
  if (!close_code)
    {
      for (guint i = 0; i < delim_len; i++)
        {
          if (delims[i].content > 0)
            close_delims = TRUE;
        }
    }

  if (!close_code && !close_delims && !close_link)
    return NULL;

  g_autoptr (GString) out = g_string_new_len (tail, (gssize) len);
  if (close_code)
    {
      for (gsize k = 0; k < code_ticks; k++)
        g_string_append_c (out, '`');
    }
  else
    {
      if (close_link)
        g_string_append_c (out, ')');
      for (guint i = delim_len; i > 0; i--)
        {
          if (delims[i - 1].content == 0)
            continue;
          const gchar *marker = delims[i - 1].marker;
          if (i == delim_len && !close_link && strlen (marker) == 2 &&
              len >= 2 && tail[len - 1] == marker[0] &&
              tail[len - 2] != marker[0])
            {
              g_string_append_c (out, marker[1]);
            }
          else
            {
              g_string_append (out, marker);
            }
        }
    }
  return g_string_free (g_steal_pointer (&out), FALSE);
}

static void
clear_line_gap_tags (GtkTextBuffer     *buffer,
                     const GtkTextIter *mark_iter)
{
  GtkTextIter line_start = *mark_iter;
  gtk_text_iter_set_line_offset (&line_start, 0);
  GQuark gap_q = md_gap_quark ();
  g_autoptr (GSList) tags = gtk_text_iter_get_tags (&line_start);
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      GtkTextTag *tag = l->data;
      if (g_object_get_qdata (G_OBJECT (tag), gap_q) != NULL)
        gtk_text_buffer_remove_tag (buffer, tag, &line_start, mark_iter);
    }
}

static void
stream_set_cursor_view (MdStream    *stream,
                        GtkTextView *view)
{
  if (stream->cursor_view == view)
    return;
  if (stream->cursor_view != NULL)
    md_text_view_set_cursor (stream->cursor_view, FALSE);
  stream->cursor_view = view;
  if (stream->cursor_view != NULL)
    md_text_view_set_cursor (stream->cursor_view, TRUE);
}

static void
stream_detach_tail_widgets (MdStream  *stream,
                            GPtrArray *reuse_code_cards,
                            GPtrArray *reuse_tables)
{
  for (guint i = 0; i < stream->tail_widgets->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (stream->tail_widgets, i);
      if (widget == (GtkWidget *) stream->cursor_view)
        stream->cursor_view = NULL;
      gboolean saved = FALSE;
      if (reuse_code_cards != NULL &&
          g_object_get_data (G_OBJECT (widget), "code-state") != NULL)
        {
          g_ptr_array_add (reuse_code_cards, g_object_ref (widget));
          saved = TRUE;
        }
      else if (reuse_tables != NULL &&
               g_object_get_data (G_OBJECT (widget), "table-state") != NULL)
        {
          g_ptr_array_add (reuse_tables, g_object_ref (widget));
          saved = TRUE;
        }
      GtkWidget *parent = gtk_widget_get_parent (widget);
      if (parent != NULL && GTK_IS_BOX (parent))
        gtk_box_remove (GTK_BOX (parent), widget);
      if (saved &&
          g_object_get_data (G_OBJECT (widget), "table-state") != NULL)
        {
          /* Drop any trailing separator attached below the grid. */
          GtkWidget *card = gtk_widget_get_first_child (widget);
          TableCardState *state =
              g_object_get_data (G_OBJECT (widget), "table-state");
          if (card != NULL && GTK_IS_BOX (card) && state != NULL)
            {
              GtkWidget *child = gtk_widget_get_first_child (card);
              while (child != NULL)
                {
                  GtkWidget *next = gtk_widget_get_next_sibling (child);
                  if (child != GTK_WIDGET (state->grid))
                    gtk_box_remove (GTK_BOX (card), child);
                  child = next;
                }
            }
        }
    }
  g_ptr_array_set_size (stream->tail_widgets, 0);
}

static void
stream_clear_tail_widgets (MdStream *stream)
{
  stream_detach_tail_widgets (stream, NULL, NULL);
}

static void
stream_clear_tail_link_tags (MdStream *stream)
{
  if (stream->tail_link_tags == NULL || stream->tail_link_tags->len == 0)
    return;
  if (stream->tail_view != NULL)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
      GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
      MdTextViewPrivate *priv =
          md_text_view_get_private ((MdTextView *) stream->tail_view);
      for (guint i = 0; i < stream->tail_link_tags->len; i++)
        {
          GtkTextTag *tag = g_ptr_array_index (stream->tail_link_tags, i);
          const gchar *href = g_object_get_data (G_OBJECT (tag), "href");
          if (href != NULL && priv->link_tags != NULL)
            g_hash_table_remove (priv->link_tags, href);
          gtk_text_tag_table_remove (table, tag);
        }
    }
  g_ptr_array_set_size (stream->tail_link_tags, 0);
}

static void
stream_reset_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL || stream->tail_mark == NULL)
    {
      if (stream->tail_link_tags != NULL)
        g_ptr_array_set_size (stream->tail_link_tags, 0);
      return;
    }
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  GtkTextIter from, end;
  gtk_text_buffer_get_iter_at_mark (buffer, &from, stream->tail_mark);
  gtk_text_buffer_get_end_iter (buffer, &end);
  if (!gtk_text_iter_equal (&from, &end))
    gtk_text_buffer_delete (buffer, &from, &end);
  stream_clear_tail_link_tags (stream);
  gtk_text_buffer_get_iter_at_mark (buffer, &from, stream->tail_mark);
  if (!gtk_text_iter_is_start (&from))
    clear_line_gap_tags (buffer, &from);
}

static void
stream_drop_empty_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL)
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  if (gtk_text_buffer_get_char_count (buffer) > 0)
    return;
  if (stream->cursor_view == stream->tail_view)
    stream->cursor_view = NULL;
  if (stream->tail_mark != NULL)
    {
      gtk_text_buffer_delete_mark (buffer, stream->tail_mark);
      stream->tail_mark = NULL;
    }
  GtkWidget *widget = GTK_WIDGET (stream->tail_view);
  stream->tail_view = NULL;
  GtkWidget *parent = gtk_widget_get_parent (widget);
  if (parent != NULL && GTK_IS_BOX (parent))
    gtk_box_remove (GTK_BOX (parent), widget);
}

static void
stream_detach_tail_view (MdStream *stream)
{
  if (stream->tail_view == NULL)
    return;
  if (stream->cursor_view == stream->tail_view)
    stream_set_cursor_view (stream, NULL);
  if (stream->tail_mark != NULL)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
      gtk_text_buffer_delete_mark (buffer, stream->tail_mark);
      stream->tail_mark = NULL;
    }
  stream->tail_view = NULL;
}

static GString *
normalize_live_code (const gchar *code,
                     gsize        len,
                     guint        indent,
                     gboolean     final)
{
  GString *out = g_string_sized_new (len);
  gboolean at_line_start = TRUE;
  guint stripped = 0;
  for (gsize i = 0; i < len; i++)
    {
      gchar ch = code[i];
      if (ch == '\r')
        {
          if (i + 1 < len && code[i + 1] == '\n')
            continue;
          if (!final && i + 1 == len)
            break;
        }
      if (at_line_start && ch == ' ' && stripped < indent)
        {
          stripped++;
          continue;
        }
      at_line_start = (ch == '\n');
      if (at_line_start)
        stripped = 0;
      g_string_append_c (out, ch);
    }
  return out;
}

static void
stream_live_code_set_text (MdStream    *stream,
                           const gchar *code,
                           gsize        len,
                           gboolean     final)
{
  if (stream->live_fence_indent > 0 || memchr (code, '\r', len) != NULL)
    {
      if (stream->live_code_inserted > 0 &&
          stream->live_code_inserted != G_MAXSIZE)
        {
          gtk_text_buffer_set_text (GTK_TEXT_BUFFER (stream->live_code_buffer),
                                    "", 0);
          stream->live_code_trailing_nl = FALSE;
          if (stream->live_code_copy != NULL)
            {
              g_object_set_data (G_OBJECT (stream->live_code_copy),
                                 "trailing-nl", GINT_TO_POINTER (FALSE));
            }
        }
      g_autoptr (GString) normalized =
          normalize_live_code (code, len, stream->live_fence_indent, final);
      md_code_card_set_text (stream->live_code_card, normalized->str,
                             normalized->len);
      stream->live_code_inserted = G_MAXSIZE;
      return;
    }

  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (stream->live_code_buffer);
  if (len == stream->live_code_inserted)
    return;

  if (len < stream->live_code_inserted)
    {
      gsize display = len;
      stream->live_code_trailing_nl = display > 0 && code[display - 1] == '\n';
      if (stream->live_code_trailing_nl)
        display--;
      gtk_text_buffer_set_text (buffer, code, (gint) display);
      stream->live_code_inserted = len;
    }
  else
    {
      const gchar *delta = code + stream->live_code_inserted;
      gsize delta_len = len - stream->live_code_inserted;
      GtkTextIter end;
      gtk_text_buffer_get_end_iter (buffer, &end);
      if (stream->live_code_trailing_nl)
        {
          gtk_text_buffer_insert (buffer, &end, "\n", 1);
          stream->live_code_trailing_nl = FALSE;
        }
      if (delta_len > 0 && delta[delta_len - 1] == '\n')
        {
          delta_len--;
          stream->live_code_trailing_nl = TRUE;
        }
      if (delta_len > 0)
        gtk_text_buffer_insert (buffer, &end, delta, (gint) delta_len);
      stream->live_code_inserted = len;
    }

  if (stream->live_code_copy != NULL)
    {
      g_object_set_data (G_OBJECT (stream->live_code_copy), "trailing-nl",
                         GINT_TO_POINTER (stream->live_code_trailing_nl));
    }
}

static void
stream_start_live_code (MdStream    *stream,
                        const gchar *lang,
                        gsize        lang_len,
                        gsize        code_start,
                        gchar        fence_char,
                        guint        fence_len,
                        guint        fence_indent)
{
  stream_clear_tail_widgets (stream);
  stream_reset_tail_view (stream);
  stream_drop_empty_tail_view (stream);
  stream_detach_tail_view (stream);

  g_autofree gchar *lang_copy =
      lang_len > 0 ? g_strndup (lang, lang_len) : NULL;
  GtkWidget *card =
      md_code_card_create (lang_copy, "", &stream->live_code_buffer,
                           &stream->live_code_copy);
  gtk_box_append (stream->box, card);
  stream->live_code_card = card;
  stream->live_code_start = code_start;
  stream->live_code_scanned = code_start;
  stream->live_code_inserted = 0;
  stream->live_code_trailing_nl = FALSE;
  stream->live_fence_char = fence_char;
  stream->live_fence_len = fence_len;
  stream->live_fence_indent = fence_indent;
  md_defer_resize (GTK_WIDGET (stream->box));
}

static void
stream_finish_live_code (MdStream    *stream,
                         const gchar *code,
                         gsize        len,
                         gsize        commit_end)
{
  /* md4c supplies the final LF for an unterminated line at EOF. */
  if (len > 0 && code[len - 1] != '\n')
    {
      g_autoptr (GString) final = g_string_new_len (code, len);
      g_string_append_c (final, '\n');
      stream_live_code_set_text (stream, final->str, final->len, TRUE);
    }
  else
    {
      stream_live_code_set_text (stream, code, len, TRUE);
    }
  stream->live_code_card = NULL;
  stream->live_code_buffer = NULL;
  stream->live_code_copy = NULL;
  stream->live_code_start = 0;
  stream->live_code_scanned = 0;
  stream->live_code_inserted = 0;
  stream->live_code_trailing_nl = FALSE;
  stream->live_fence_char = 0;
  stream->live_fence_len = 0;
  stream->live_fence_indent = 0;
  stream->committed = commit_end;
  stream->committed_last_block = MD_BLOCK_CODE;
  stream->continuing_list = FALSE;
}

typedef struct
{
  gboolean active;
  gint     insert_offset;
  gint     bound_offset;
} SavedSelection;

static SavedSelection
save_committed_selection (MdStream *stream)
{
  SavedSelection saved = { 0 };
  if (stream->tail_view == NULL || stream->tail_mark == NULL)
    return saved;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (stream->tail_view);
  GtkTextIter sel_start, sel_end, limit;
  if (!gtk_text_buffer_get_selection_bounds (buffer, &sel_start, &sel_end))
    return saved;
  gtk_text_buffer_get_iter_at_mark (buffer, &limit, stream->tail_mark);
  if (gtk_text_iter_compare (&sel_end, &limit) > 0)
    return saved;

  GtkTextIter ins, bnd;
  gtk_text_buffer_get_iter_at_mark (buffer, &ins,
                                    gtk_text_buffer_get_insert (buffer));
  gtk_text_buffer_get_iter_at_mark (
      buffer, &bnd, gtk_text_buffer_get_selection_bound (buffer));
  saved.active = TRUE;
  saved.insert_offset = gtk_text_iter_get_offset (&ins);
  saved.bound_offset = gtk_text_iter_get_offset (&bnd);
  return saved;
}

static void
restore_committed_selection (GtkTextView          *view,
                             const SavedSelection *saved)
{
  if (!saved->active || view == NULL)
    return;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter ins, bnd;
  gtk_text_buffer_get_iter_at_offset (buffer, &ins, saved->insert_offset);
  gtk_text_buffer_get_iter_at_offset (buffer, &bnd, saved->bound_offset);
  gtk_text_buffer_select_range (buffer, &ins, &bnd);
}

static void
stream_commit_range (MdStream    *stream,
                     const gchar *text,
                     gsize        end,
                     gboolean     next_list_cont)
{
  if (end <= stream->committed)
    return;

  GtkTextView *prev_view = stream->tail_view;
  SavedSelection saved = save_committed_selection (stream);

  g_autoptr (GPtrArray) reuse_code =
      g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GPtrArray) reuse_tables =
      g_ptr_array_new_with_free_func (g_object_unref);
  stream_detach_tail_widgets (stream, reuse_code, reuse_tables);
  stream_reset_tail_view (stream);

  gboolean had_empty_tail = FALSE;
  if (stream->tail_view != NULL)
    {
      GtkTextBuffer *buf = gtk_text_view_get_buffer (stream->tail_view);
      had_empty_tail = gtk_text_buffer_get_char_count (buf) == 0;
    }

  g_auto (MdCtx) ctx = {
    .box = stream->box,
    .view = stream->tail_view,
    .buffer = stream->tail_view != NULL
                  ? gtk_text_view_get_buffer (stream->tail_view)
                  : NULL,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .last_block = stream->committed_last_block,
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
    .reuse_code_cards = reuse_code,
    .reuse_tables = reuse_tables,
    .continuing_list = stream->continuing_list,
  };

  md_parse_into_ctx (&ctx, text + stream->committed, end - stream->committed);

  /* Drop an unused empty prose view if the committed block was a card. */
  if (had_empty_tail && ctx.view != stream->tail_view)
    stream_drop_empty_tail_view (stream);

  if (ctx.view != NULL)
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (ctx.view);
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter (buffer, &iter);
      if (stream->tail_view != ctx.view)
        {
          stream_detach_tail_view (stream);
          stream->tail_view = ctx.view;
          stream->tail_mark =
              gtk_text_buffer_create_mark (buffer, NULL, &iter, TRUE);
        }
      else if (stream->tail_mark != NULL)
        {
          gtk_text_buffer_move_mark (buffer, stream->tail_mark, &iter);
        }
      else
        {
          stream->tail_mark =
              gtk_text_buffer_create_mark (buffer, NULL, &iter, TRUE);
        }
    }
  else
    {
      stream_detach_tail_view (stream);
    }

  if (prev_view != NULL && (!had_empty_tail || ctx.view == prev_view))
    restore_committed_selection (prev_view, &saved);

  stream->committed = end;
  stream->committed_last_block = ctx.last_block;
  stream->continuing_list = next_list_cont;
  md_defer_resize (GTK_WIDGET (stream->box));
}

static void
stream_render_tail (MdStream    *stream,
                    const gchar *tail,
                    gsize        len,
                    gboolean     show_cursor,
                    gboolean     html_tail)
{
  SavedSelection saved = save_committed_selection (stream);

  g_autoptr (GPtrArray) reuse_code =
      g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GPtrArray) reuse_tables =
      g_ptr_array_new_with_free_func (g_object_unref);
  stream_detach_tail_widgets (stream, reuse_code, reuse_tables);
  stream_reset_tail_view (stream);

  if (len == 0)
    {
      restore_committed_selection (stream->tail_view, &saved);
      stream_set_cursor_view (stream,
                              show_cursor ? stream->tail_view : NULL);
      return;
    }

  g_autofree gchar *closed =
      html_tail ? NULL : md_close_incomplete_tail (tail, len);
  const gchar *render_text = closed != NULL ? closed : tail;
  gsize render_len = closed != NULL ? strlen (closed) : len;

  gboolean reusing_view = stream->tail_view != NULL;
  g_auto (MdCtx) ctx = {
    .box = stream->box,
    .view = stream->tail_view,
    .buffer = stream->tail_view != NULL
                  ? gtk_text_view_get_buffer (stream->tail_view)
                  : NULL,
    .spans = g_ptr_array_new (),
    .scopes = g_array_new (FALSE, FALSE, sizeof (Scope)),
    .ol_numbers = g_array_new (FALSE, FALSE, sizeof (gint64)),
    .last_block = stream->committed_last_block,
    .cell = g_string_new (NULL),
    .code = g_string_new (NULL),
    .record_widgets = stream->tail_widgets,
    .record_link_tags = stream->tail_link_tags,
    .reuse_code_cards = reuse_code,
    .reuse_tables = reuse_tables,
    .continuing_list = stream->continuing_list,
    .defer_images = TRUE,
  };

  md_parse_into_ctx (&ctx, render_text, render_len);

  /* Promote a freshly created first prose view into tail_view so subsequent
     frames update its buffer in place instead of recreating the widget. */
  if (!reusing_view && ctx.view != NULL && stream->tail_widgets->len == 1 &&
      g_ptr_array_index (stream->tail_widgets, 0) == GTK_WIDGET (ctx.view))
    {
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (ctx.view);
      GtkTextIter start;
      gtk_text_buffer_get_start_iter (buffer, &start);
      stream->tail_view = ctx.view;
      stream->tail_mark =
          gtk_text_buffer_create_mark (buffer, NULL, &start, TRUE);
      g_ptr_array_set_size (stream->tail_widgets, 0);
      md_defer_resize (GTK_WIDGET (stream->box));
    }
  else if (stream->tail_widgets->len > 0)
    {
      if (reusing_view)
        {
          GtkTextView *prev = stream->tail_view;
          stream_drop_empty_tail_view (stream);
          if (stream->tail_view == NULL && ctx.view == prev)
            ctx.view = NULL;
        }
      md_defer_resize (GTK_WIDGET (stream->box));
    }

  restore_committed_selection (stream->tail_view, &saved);
  stream_set_cursor_view (stream, show_cursor ? ctx.view : NULL);
  if (ctx.view != NULL && show_cursor)
    gtk_widget_queue_draw (GTK_WIDGET (ctx.view));
}

static gsize
find_last_line_start (const gchar *text,
                      gsize        start,
                      gsize        end)
{
  gsize i = end;
  while (i > start)
    {
      i--;
      if (text[i] == '\n')
        return i + 1;
    }
  return start;
}

MdStream *
md_stream_new (GtkBox *box)
{
  MdStream *stream = g_new0 (MdStream, 1);
  stream->box = box;
  stream->anchor = gtk_widget_get_last_child (GTK_WIDGET (box));
  stream->tail_widgets = g_ptr_array_new ();
  stream->tail_link_tags = g_ptr_array_new ();
  return stream;
}

gsize
md_stream_committed (const MdStream *stream)
{
  return stream->committed;
}

static void
stream_clear_rendered (MdStream *stream)
{
  stream_set_cursor_view (stream, NULL);
  stream_detach_tail_view (stream);
  g_ptr_array_set_size (stream->tail_widgets, 0);
  g_ptr_array_set_size (stream->tail_link_tags, 0);
  stream->live_code_card = NULL;
  stream->live_code_buffer = NULL;
  stream->live_code_copy = NULL;
  stream->live_code_start = 0;
  stream->live_code_scanned = 0;
  stream->live_code_inserted = 0;
  stream->live_code_trailing_nl = FALSE;
  stream->live_fence_char = 0;
  stream->live_fence_len = 0;
  stream->live_fence_indent = 0;
  stream->committed = 0;
  stream->committed_last_block = 0;
  stream->continuing_list = FALSE;

  GtkWidget *box_widget = GTK_WIDGET (stream->box);
  GtkWidget *child = stream->anchor != NULL
                         ? gtk_widget_get_next_sibling (stream->anchor)
                         : gtk_widget_get_first_child (box_widget);
  while (child != NULL)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (child);
      gtk_box_remove (stream->box, child);
      child = next;
    }
}

static void
stream_advance (MdStream    *stream,
                const gchar *markdown,
                gsize        len,
                gboolean     show_cursor,
                gboolean     render_tail)
{
  if (stream == NULL || markdown == NULL)
    return;

  if (len < stream->committed ||
      (stream->live_code_card != NULL && len < stream->live_code_start))
    {
      stream_clear_rendered (stream);
    }

  /* If a live fenced code block is active, check whether its closing fence has
     arrived before advancing the rest of the document. */
  if (stream->live_code_card != NULL)
    {
      gsize pos = MAX (stream->live_code_start, stream->live_code_scanned);
      gboolean closed = FALSE;
      gsize close_start = 0;
      gsize close_end = 0;

      while (pos < len)
        {
          const gchar *nl = memchr (markdown + pos, '\n', len - pos);
          if (nl == NULL)
            break;
          gsize line_len = (gsize) (nl - (markdown + pos));
          if (is_fence_close (markdown + pos, line_len,
                              stream->live_fence_char, stream->live_fence_len))
            {
              closed = TRUE;
              close_start = pos;
              close_end = pos + line_len + 1;
              break;
            }
          pos += line_len + 1;
        }

      if (!closed)
        {
          stream->live_code_scanned = pos;
          if (!render_tail)
            return;

          /* Hide a partial line that could become the closing fence. */
          gsize display_end = len;
          gsize last_line =
              find_last_line_start (markdown, stream->live_code_start, len);
          if (last_line < len &&
              is_potential_fence_close (markdown + last_line, len - last_line,
                                        stream->live_fence_char))
            {
              display_end = last_line;
            }

          stream_live_code_set_text (stream, markdown + stream->live_code_start,
                                     display_end - stream->live_code_start,
                                     FALSE);
          stream_set_cursor_view (stream, NULL);
          return;
        }

      stream_finish_live_code (stream, markdown + stream->live_code_start,
                               close_start - stream->live_code_start,
                               close_end);
    }

  gboolean next_list_cont = FALSE;
  gboolean html_tail = FALSE;
  gsize boundary = find_commit_boundary (markdown, stream->committed, len,
                                         &next_list_cont, &html_tail);
  if (boundary > stream->committed)
    stream_commit_range (stream, markdown, boundary, next_list_cont);

  gsize tail_start = stream->committed;
  gsize tail_len = len - tail_start;

  /* Start a live code card as soon as a top-level fence opener finishes its
     header line. */
  const gchar *nl =
      tail_len > 0 ? memchr (markdown + tail_start, '\n', tail_len) : NULL;
  if (nl != NULL)
    {
      gsize header_len = (gsize) (nl - (markdown + tail_start));
      gchar fence_char = 0;
      guint fence_len = 0;
      guint fence_indent = 0;
      const gchar *lang = NULL;
      gsize lang_len = 0;
      if (parse_fence_open (markdown + tail_start, header_len, FALSE,
                            &fence_char, &fence_len, &fence_indent, &lang,
                            &lang_len))
        {
          gsize code_start = tail_start + header_len + 1;
          stream_start_live_code (stream, lang, lang_len, code_start,
                                  fence_char, fence_len, fence_indent);
          stream_advance (stream, markdown, len, show_cursor, render_tail);
          return;
        }
    }

  if (render_tail)
    {
      stream_render_tail (stream, markdown + tail_start, tail_len, show_cursor,
                          html_tail);
    }
}

void
md_stream_update (MdStream    *stream,
                  const gchar *markdown,
                  gsize        len,
                  gboolean     show_cursor)
{
  stream_advance (stream, markdown, len, show_cursor, TRUE);
}

void
md_stream_finish (MdStream    *stream,
                  const gchar *markdown)
{
  if (stream == NULL)
    return;

  const gchar *input = markdown != NULL ? markdown : "";
  gsize len = strlen (input);

  /* Reference link definitions can apply across blocks that incremental
     commits split apart; fall back to a full render in that uncommon case. */
  if (has_link_reference_def (input, len))
    {
      stream_clear_rendered (stream);
      md_render (stream->box, input);
      md_stream_free (stream);
      return;
    }

  stream_advance (stream, input, len, FALSE, FALSE);

  if (stream->live_code_card != NULL)
    {
      /* Drop a trailing closing fence without a terminating newline if one is
         present at the end of the stream. */
      gsize code_end = len;
      gsize last_line =
          find_last_line_start (input, stream->live_code_start, len);
      if (last_line < len &&
          is_fence_close (input + last_line, len - last_line,
                          stream->live_fence_char, stream->live_fence_len))
        {
          code_end = last_line;
        }

      stream_finish_live_code (stream, input + stream->live_code_start,
                               code_end - stream->live_code_start, len);
    }
  else if (len > stream->committed)
    {
      stream_commit_range (stream, input, len, FALSE);
    }

  stream_drop_empty_tail_view (stream);
  stream_set_cursor_view (stream, NULL);
  md_stream_free (stream);
}

void
md_stream_free (MdStream *stream)
{
  if (stream == NULL)
    return;
  stream_set_cursor_view (stream, NULL);
  stream_detach_tail_view (stream);
  g_clear_pointer (&stream->tail_widgets, g_ptr_array_unref);
  g_clear_pointer (&stream->tail_link_tags, g_ptr_array_unref);
  g_free (stream);
}
