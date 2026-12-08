# gchat C 编码风格

[English](CODING-STYLE.md) | **简体中文**

`gchat` 沿用 GTK C 风格并叠加下列项目约定。[`.clang-format`](../.clang-format) 仅作格式提示，与本文冲突时以本文为准。

## 文件首部与头文件包含

- 每个 `.c` 与 `.h` 文件顶部写两行 SPDX 声明，沿用现有格式，年份取当年：

  ```c
  /* SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
   * SPDX-License-Identifier: GPL-3.0-or-later
   */
  ```

- 头文件使用 `#pragma once`。
- `.c` 文件的 `#include` 顺序：`config.h`、匹配的头文件（`"foo.h"`、`"app-private.h"` 或 `"md-private.h"`）、其他项目头（字母序）、系统与依赖库头（字母序）。

## 行宽、缩进与空白

- 每行 ≤ 80 列，手工折行（`.clang-format` 设 `ColumnLimit: 0` 以保留手工换行）。
- 每级缩进 2 个空格，全部制表符展开为空格。
- 不留行尾空白，文件首尾不留空行。
- 左括号 `(` 前保留一个空格，括号内不留空格：`if (cond)`、`foo (a, b)`。
- 跨行布尔条件将 `&&`、`||` 放在行尾。

## 花括号与控制流

- 采用 GNU 花括号风格：`if`、`for`、`while`、`switch` 的 `{` 另起一行并缩进 2 格；函数体 `{` 顶格。
- 单条语句省略花括号，以下情况除外：
  1. 跨行的单条语句（如折行调用）或跨行条件表达式。
  2. 嵌套 `if`（外层 `if` 加花括号）。
  3. 成对的 `if`/`else` 中任一分支使用了花括号。
- `switch` 的 `case` 标签与 `{` 同列，分支体再缩进 2 格。
- 布尔值直接判断（`if (flag)`），指针显式与 `NULL` 比较（`if (ptr == NULL)` / `if (ptr != NULL)`）。

## 函数、头文件与结构体

- 函数定义将返回类型单独置行；每个参数各占一行，参数名（含 `*`）右对齐：

  ```c
  static void
  example_fn (GtkWidget   *widget,
              const gchar *label)
  {
  }
  ```

- 头文件函数声明按返回类型、函数名、参数列表三列对齐，跨行参数名右对齐（优先于 `clang-format` 建议）：

  ```c
  void         example_set_label (GtkWidget   *widget,
                                  const gchar *label);
  const gchar *example_get_label (GtkWidget   *widget);
  ```

- 结构体成员按类型列对齐，逻辑分组之间留空行（优先于 `clang-format` 建议）。
- 文件内部函数声明为 `static`；跨文件内部接口声明在 `*-private.h`。

## GLib、GObject 与资源所有权

- 优先使用 GLib 类型与工具：`gboolean`、`TRUE`/`FALSE`、`g_new0`、`g_strdup`、`g_clear_pointer`、`g_clear_object`。
- 自定义 GObject 类型使用 `G_DEFINE_TYPE` 或 `G_DEFINE_TYPE_WITH_PRIVATE`，实例状态放在私有结构体中并通过 `*_get_instance_private ()` 访问。
- 局部拥有的资源使用 `g_autofree`、`g_autoptr` 或 `g_auto`；转移所有权时使用 `g_steal_pointer ()`。
- 借用资源或需显式控制释放顺序/方式的资源保留手动管理，与自动清理保持互斥。
- 函数参数或返回值的所有权无法从 GLib/GTK 惯例直接判断时，在声明处写注释注明借用、取得或转移。

## 注释

- 使用 `/* */` 写英文完整句，续行与首行文字对齐（续行不加前导 `*`）：

  ```c
  /* First sentence explaining intent or invariant.
     Second line aligned with the first word. */
  ```

- 规避平台差异或上游库缺陷的 workaround 必须写注释说明原因。

## 风格复核

编写、修改或审查 C 代码时执行以下复核：

1. 明确检查范围（包含涉及的 `.c`、`.h` 与测试文件）。
2. 使用 `clang-format --style=file` 获取格式提示，并逐条对照本文规则复核；冲突时以本文为准。
3. 运行 `git diff --check`，确认无空白错误。
4. 汇报检查范围、违规位置与未检查项；范围内全部规则通过才判定合规。
