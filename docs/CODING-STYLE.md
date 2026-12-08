# gchat C coding style

**English** | [简体中文](CODING-STYLE.zh-CN.md)

`gchat` follows GTK C style with the project conventions below. Treat [`.clang-format`](../.clang-format) as a formatting hint only; this document is authoritative whenever the two conflict.

## File headers and includes

- Start every `.c` and `.h` file with the two-line SPDX header matching existing files, using the current year:

  ```c
  /* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
   * SPDX-License-Identifier: GPL-3.0-or-later
   */
  ```

- Use `#pragma once` in headers.
- Order `#include` directives in `.c` files as: `"config.h"`, the matching header (`"foo.h"`, `"app-private.h"`, or `"md-private.h"`), other project headers alphabetically, then system and library headers alphabetically.

## Line width, indentation, and whitespace

- Wrap lines manually at 80 columns (`.clang-format` sets `ColumnLimit: 0` so it preserves manual wraps).
- Indent with 2 spaces per level; expand all tabs to spaces.
- Omit trailing whitespace and leading or trailing blank lines.
- Put one space before `(` and no space inside parentheses: `if (cond)`, `foo (a, b)`.
- Place `&&` and `||` at the end of the line in multi-line conditions.

## Braces and control flow

- Use GNU brace placement: put `{` on a new line indented 2 spaces under `if`, `for`, `while`, and `switch`, and put function body `{` at column 0.
- Omit braces on single-statement bodies, except for:
  1. Multi-line single statements (for example, wrapped calls) or multi-line conditions.
  2. Nested `if` statements (brace the outer `if`).
  3. Matched `if`/`else` chains where either branch uses braces.
- Align `case` labels with the `switch`'s `{` and indent case bodies 2 spaces further.
- Test booleans directly (`if (flag)`) and pointers explicitly against `NULL` (`if (ptr == NULL)` / `if (ptr != NULL)`).

## Functions, headers, and structs

- Put the return type on its own line in function definitions. Place each parameter on its own line with parameter names right-aligned (accounting for `*`):

  ```c
  static void
  example_fn (GtkWidget   *widget,
              const gchar *label)
  {
  }
  ```

- Align header declarations into three columns — return type, function name, and parameter list — with multi-line parameter names right-aligned (takes precedence over `clang-format`):

  ```c
  void         example_set_label (GtkWidget   *widget,
                                  const gchar *label);
  const gchar *example_get_label (GtkWidget   *widget);
  ```

- Align `struct` members by type column and separate logical groups with blank lines (takes precedence over `clang-format`).
- Mark file-private helpers `static`; declare cross-file internal APIs in `*-private.h`.

## GLib, GObject, and resource ownership

- Prefer GLib types and helpers: `gboolean`, `TRUE`/`FALSE`, `g_new0`, `g_strdup`, `g_clear_pointer`, and `g_clear_object`.
- Define custom GObject types with `G_DEFINE_TYPE` or `G_DEFINE_TYPE_WITH_PRIVATE`, storing instance state in a private struct accessed via `*_get_instance_private ()`.
- Use `g_autofree`, `g_autoptr`, or `g_auto` for locally owned resources; transfer ownership with `g_steal_pointer ()`.
- Keep borrowed resources and resources requiring explicit teardown order or custom cleanup under manual management, mutually exclusive with automatic cleanup.
- Document parameter or return ownership (borrowed, acquired, or transferred) on declarations whenever it is not obvious from GLib/GTK conventions.

## Comments

- Write comments with `/* */` as complete English sentences; align continuation lines with the opening text (no leading `*`):

  ```c
  /* First sentence explaining intent or invariant.
     Second line aligned with the first word. */
  ```

- Every workaround for a platform quirk or upstream library defect must include a comment explaining the cause.

## Style review

Run this check when writing, editing, or reviewing C code:

1. Define the review scope (all modified or target `.c`, `.h`, and test files).
2. Read `clang-format --style=file` hints and verify every rule in this document across the scope, preferring this document where `clang-format` diverges.
3. Run `git diff --check` to confirm zero whitespace errors.
4. Report the checked scope, any violations, and any unchecked items; mark the scope compliant only when every rule passes.
