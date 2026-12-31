# gchat 实现细节

[English](DETAILS.md) | **简体中文**

本文概述 `gchat` 的代码结构、核心机制、打包入口与已知限制。文件路径、配置项和数据库结构见[存储](STORAGE.zh-CN.md)。

## 代码结构

| 路径 | 职责 |
| --- | --- |
| `meson.build` | 项目版本、构建目标与依赖声明 |
| `main.c`、`app.c`、`app-private.h` | 程序入口、主窗口、侧栏、搜索、输入框与退出流程 |
| `chat-view.c` | 消息气泡、引用来源、用量弹层、窗口化渲染与消息导航 |
| `selection.c` | 自动跟随滚动、空白区选区与输入框自适应高度 |
| `image-decode.c`、`image-cache.c`、`image-private.h` | 限量图片解码、LRU 缓存、文件/剪贴板导入与预览 |
| `net.c` | HTTP/SSE 流式读取、工作线程请求编码、上下文估算与压缩 |
| `proxy.c`、`proxy-private.h` | `SoupSession` 管理、代理模式、macOS CFNetwork PAC 解析与连接测试 |
| `settings.c` | 设置弹窗、API 密钥与提示词编辑、主题/字体 CSS 与用量/余额页 |
| `update.c` | GitHub Releases 更新检查、版本比较与节流 |
| `md.h`、`md-private.h`、`md-widgets.c`、`md-view.c`、`md-stream.c` | `md4c` Markdown 渲染器、代码卡片、表格、远程图片与增量流式引擎 |
| `store.c`、`store.h` | `Message` 所有权管理、SQLite 表结构与持久化、进程锁与配置缓存 |
| `i18n.c`、`i18n.h` | 语言环境匹配、`gettext` 初始化与打包依赖库翻译域绑定 |
| `macos-bundle.c`、`macos-bundle.h` | macOS `.app` 运行环境（`XDG_DATA_DIRS`、`GIO_MODULE_DIR`、TLS 信任库） |
| `ui/`、`po/` | Blueprint 界面、CSS、`GResource` 清单与 `gettext` 翻译词典 |
| `packaging/` | macOS DMG、Linux AppImage、Flatpak 清单、桌面元数据与依赖脚本 |
| `tests/` | 应用、存储、Markdown、翻译、依赖与 AppImage 回归测试 |

## 核心机制

### 网络、流式输出与代理

- **请求生命周期**：`net.c` 用单一阶段状态（空闲、编码、压缩、流式输出）配合独立 `GCancellable` 管理当前请求；侧栏搜索和图片导入各自使用独立取消令牌。关闭窗口时取消进行中的请求、保留已收到内容并保存会话（保存失败时保持窗口打开）。
- **请求组装与持久化**：请求按系统提示词、摘要、未覆盖历史和当前提问的顺序组装；未发送草稿与已保存推理内容仅留本地。发出请求前先提交用户消息与新摘要；重新生成在收到首段输出后才替换原回复。含图片的请求由 `GTask` 工作线程基于消息快照编码。
- **SSE 流式读取**：`libsoup3` 解析 DeepSeek 的 `data:` JSON 事件直至 `[DONE]`。输出截断（`finish_reason = "length"`）、异常中断与用户停止均保留已收内容；无输出时报错提供重试。
- **可选接口特性**：开启 `latest_reminder` 后随新消息发送本地日期、星期、平台与界面语言（不含位置）。`deepseek-flash` 支持服务端联网/搜图（回传 `server_tool_calls` 并展示引用）及首轮自动标题。`update.c` 每 24 小时静默检查一次 GitHub Releases，不发送 API 密钥，拒绝非 HTTPS 重定向。
- **代理路由**：`proxy.c` 按已应用的代理配置（`disabled`、`system` 或不回退直连的 `manual` HTTP/SOCKS5）创建 `SoupSession`，进行中的请求沿用原会话。macOS 通过 CFNetwork 在工作线程执行内联或 URL 形式的系统 PAC（GIO 仅提供协议、主机与端口，不含路径）；Linux 使用 GIO 默认解析器。

### 上下文管理与用量

- **系统提示词**：会话可继承默认提示词、自定义或省略；非空提示词始终作为首条 `system` 消息。
- **估算与压缩**：输入估算涵盖提示词、摘要、有效历史、草稿与图片（每张按 1,024 token 计），并按当前会话和模型最近一次 `usage.prompt_tokens` 校准。圆环反映相对压缩阈值的进度，而非模型上限。手动或自动压缩通过独立非流式 `deepseek-flash` 请求（关闭推理与联网）汇总早期消息、图片和旧摘要，保留最近轮次原文。
- **摘要边界**：`summary_until` 记录摘要替代的消息数，`summary_position` 决定「上下文已压缩」标记位置。标记之前的消息仅可复制和分叉；分叉会话须包含摘要覆盖的全部消息才继承摘要。
- **用量与余额**：聊天请求开启 `stream_options.include_usage`。助手消息保存单条用量快照，`usage_events` 独立记录每次请求以汇总会话与「设置 → 用量」统计，并异步查询 `GET /user/balance`。

### Markdown 与媒体

- **渲染与流式更新**：`md4c` 将 CommonMark 与 GFM 渲染为 `GtkTextView` 正文、`GtkGrid` 表格与 `GtkSourceView` 代码卡片。流式输出按 GTK 帧时钟以 UTF-8 字符边界推进，仅更新末尾块并复用兼容控件。
- **远程图片与链接**：表格外的 HTTPS 图片默认按需加载，开启自动加载后直接获取；请求不带 API 密钥且不跟随重定向。外部链接仅允许 `http`、`https` 与 `mailto`。
- **本地附件与预览**：`deepseek-flash` 支持 PNG、JPEG、GIF（安装对应 `gdk-pixbuf` 加载器后支持 WebP）。导入以 UUID 保存原图，工作线程解码缩略图并存入有界 LRU 缓存；全窗口预览按需异步加载高清版本（长边上限 2,048 像素）。

| 范围 | 限制 |
| --- | --- |
| 远程图片 | 超时 20 秒、单图上限 8 MiB、1,600 万像素、显示上限 320 × 240 逻辑像素 |
| 单张上传图片 | 上限 8 MiB、单边上限 8,192 像素（单次 ≥ 15 张时为 4,096 像素）、1,600 万像素 |
| 单次请求 | 最多 600 张图片、含 Base64 历史图片在内的请求体上限 48 MiB |

### 会话、草稿与国际化

- **窗口化加载**：启动仅加载全部会话元数据与当前会话消息；内存中最多保留四个非活跃会话，长会话先显示最近 30 条并按需加载更早历史。
- **草稿与搜索**：普通草稿与编辑草稿分缓冲区存储。自动保存防抖 750 ms；切会话、发送、关闭窗口或退出时立即保存。侧栏搜索在内存匹配标题与已加载消息，并由后台只读 SQLite 连接检索未加载消息。
- **国际化**：`i18n.c` 将 `zh_CN`、`zh_SG`、`zh-Hans` 和 `zh` 映射为简体中文，其余回退英语。修改文案后刷新词典：

  ```sh
  meson compile -C build gchat-update-po
  ```

## 打包

### 共享原生依赖

DMG 与 AppImage 共用 `packaging/deps/manifest.py`（版本与 SHA256）、`packaging/deps/options.py`（公共编译选项）、`packaging/deps/graph.py`（按包增量缓存依赖图）及 `.cache/deps/downloads/`。上游补丁位于 `packaging/deps/patches/<包名>/`，按文件名顺序应用（用途见各补丁文件头）。双端核心库均启用 LTO。

- 检查依赖版本：`python3 packaging/deps/check.py --target shared`（按需传 `all`、`--update`、`--dry-run`、`--include-mainline` 或 `--include-runtime`；固定提交的包显示 `PINNED`）。
- 仅预下载源码：`python3 packaging/deps dmg` 或 `python3 packaging/deps appimage`。

### macOS DMG

在 `.cache/macos/` 中构建面向 macOS 13.0+ 的独立 `arm64` 运行时（Quartz/CoreText、内置 PNG/JPEG/GIF 加载器、OpenSSL TLS），生成 `build/gchat-<版本>-arm64.dmg`：

```sh
brew install meson ninja cmake pkgconf blueprint-compiler gettext
python3 packaging/macos/dmg.py        # 或：meson compile -C build macos-arm64
```

- **补丁调试（跳过 DMG）**：`meson compile -C build macos-arm64-dev`（或 `python3 packaging/macos/dmg.py --dev`）复用缓存前缀生成无优化调试版 `build/macos-arm64-dev/gchat`。
- **签名与公证**：默认临时签名；设置 `GCHAT_CODESIGN_IDENTITY` 和 `GCHAT_NOTARY_PROFILE` 可使用 Developer ID 证书签名并公证。

### Linux AppImage

使用 `PATH` 中的 [Pixi](https://pixi.sh/)（锁定工具链与 sysroot）和 [appimagetool](https://github.com/AppImage/appimagetool/releases) 构建面向 glibc 2.34+ 的 x86_64 AppImage，缓存位于 `.cache/appimage/`（源码路径不能含空格）：

```sh
python3 packaging/linux/appimage.py
```

无图形会话时前加 `xvfb-run -a`。可通过 `PIXI`、`APPIMAGETOOL`、`APPIMAGE_RUNTIME_FILE`、`--jobs` 与 `--output` 覆盖默认配置；宿主构建工具和打包依赖见 `packaging/linux/appimage.py` 与 `recipes.py`。

### Flatpak

[`packaging/flatpak/io.github.fanenr.gchat.yml`](../packaging/flatpak/io.github.fanenr.gchat.yml) 基于 GNOME SDK 编译 `md4c` 与 `gchat`，并开放宿主机 `xdg-data/gchat` 与 `xdg-config/gchat` 以复用原生存储。Flatpak 使用运行时自带的未打补丁 GTK，若尚未包含 [GTK 文本行缓存修复](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10778)，取消多行选区后可能残留高亮。

从源码构建 `.flatpak` 安装包：

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.flatpak.Builder
mkdir -p build-flatpak
flatpak_dir="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}"
flatpak run --env=FLATPAK_USER_DIR="$flatpak_dir" \
  --command=flatpak-builder org.flatpak.Builder \
  --user --install-deps-from=flathub --force-clean \
  --state-dir=build-flatpak/state --repo=build-flatpak/repo \
  build-flatpak/app packaging/flatpak/io.github.fanenr.gchat.yml
version=$(sed -n "s/^project('gchat',.*version: '\([^']*\)'.*/\1/p" meson.build)
flatpak build-bundle \
  --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
  build-flatpak/repo "build-flatpak/gchat-${version}-$(flatpak --default-arch).flatpak" \
  io.github.fanenr.gchat stable
```

## 测试

- 运行离线回归测试：`meson test -C build --print-errorlogs`（无桌面环境加 `xvfb-run -a`）。
- 原生打包测试设置 `GCHAT_TEST_BUNDLED_GTK=1` 以验证额外的选区用例。

## 已知限制

- 表格单元格支持行内样式与行内代码，不支持代码块或内嵌图片（显示为 `[alt 文本]`）。
- LaTeX 公式（`$…$`）按源码文本显示。
- 文本选区限于单个 GTK 文本控件内，不能跨越代码块、表格或多条消息。
- 语法高亮按 `GtkSourceView` 语言 ID 及固定别名表匹配，未知语言按纯文本显示。
- SSE 解析器面向 DeepSeek 的 JSON 数据流与 `[DONE]` 结束标记。
- HTML 实体解码仅支持数字实体与常见命名实体表。
- 暂不支持拖放导入图片。
- 草稿自动保存有 750 ms 防抖，崩溃或 `SIGKILL` 会丢失未提交草稿与未完成的流式输出。
