# gchat 实现细节

[English](DETAILS.md) | **简体中文**

本文介绍 `gchat` 的代码结构、会话处理和打包方式。文件路径、配置项和数据库结构见[存储](STORAGE.zh-CN.md)。

## 代码结构

| 路径 | 职责 |
| --- | --- |
| `meson.build` | 项目版本、构建目标与依赖声明 |
| `main.c`、`app.c`、`app-private.h` | 程序入口、主窗口壳层、侧栏、搜索、输入区与退出流程 |
| `chat-view.c` | 消息气泡、引用来源、懒加载用量弹层、窗口化渲染与消息导航 |
| `selection.c` | 平滑滚底、滚动条淡出、空白区拖拽选区与输入框自适应高度 |
| `image-decode.c`、`image-private.h` | 附件和远程图片共用的限量读取、格式与尺寸校验、预览解码和纹理创建 |
| `image-cache.c` | 附件预览、有界 LRU 纹理和元数据缓存、文件导入与剪贴板粘贴 |
| `net.c` | `libsoup3` HTTP/SSE 流式读取、工作线程请求编码、上下文估算与压缩 |
| `settings.c` | 设置弹窗、API 密钥与提示词编辑、主题/字体 CSS 与用量统计/余额页 |
| `update.c` | GitHub Releases 检查更新、版本比较、节流与发布页跳转 |
| `md.h`、`md-private.h`、`md-widgets.c`、`md-view.c`、`md-stream.c` | `md4c` Markdown 渲染器、代码块卡片、表格、远程图片与增量流式引擎 |
| `store.c` / `store.h` | `Message` 引用管理、SQLite 表结构与读写、进程锁和配置文件缓存 |
| `i18n.c` / `i18n.h` | 启动时的语言环境匹配、`gettext` 初始化与打包依赖库翻译域绑定 |
| `macos-bundle.c` / `macos-bundle.h` | macOS `.app` 包内的 `XDG_DATA_DIRS`、`GIO_MODULE_DIR` 与 TLS 信任库初始化 |
| `ui/` | Blueprint 界面定义、CSS 样式与 `GResource` 清单 |
| `po/` | `gettext` 源文件清单（`POTFILES`）、翻译模板（`gchat.pot`）与简体中文词典（`zh_CN.po`） |
| `packaging/` | macOS DMG 和 Linux AppImage 打包脚本、Flatpak 清单、桌面元数据及依赖版本检查脚本（`deps/check.py`） |
| `tests/` | 应用、存储、Markdown、翻译、依赖检查和 AppImage 打包的回归测试 |

## 核心机制

### 资源生命周期

`net.c` 用一个字段表示请求阶段：空闲、编码、压缩或流式输出。每次进入非空闲阶段时，`net.c` 都会新建一个 `GCancellable`。回调只在取消令牌与当前请求一致时更新状态。侧栏搜索和图片导入各自使用独立的取消令牌。

`ReplyState` 持有待提交的消息、文本缓冲区和 Markdown 流，借用回复控件。关闭窗口时，`net.c` 取消请求并保留已收到的回复，随后由 `app.c` 保存会话。保存失败时，窗口保持打开，用户可以再次发起请求。最终清理只释放请求资源，不再保存会话或更新控件。

各模块负责移除自己的定时器和帧回调。`app.c` 在销毁窗口前协调清理，销毁后再次清理，移除销毁过程中新增的回调。

### 代理路由

`proxy.c` 为聊天、压缩、余额和更新检查创建 `SoupSession`。应用代理设置后，新请求使用新的 `SoupSession`，进行中的请求保留原实例。每个远程图片任务在启动工作线程前保存代理解析器引用。「测试连接」使用独立的 `SoupSession` 和尚未保存的设置。测试访问余额接口，不发送凭据，不跟随重定向。HTTP 401 或 2xx 表示连接成功。

禁用模式跳过代理解析。手动模式通过 `GSimpleProxyResolver` 指定一个 HTTP 或 SOCKS5 代理，不回退直连。手动配置无效时阻止请求。系统模式每次请求都新建连接，避免复用旧连接而跳过代理解析。

在 macOS 上，CFNetwork 读取系统设置，在工作线程执行内联或通过 URL 加载的 PAC 脚本。解析支持取消，超时为 10 秒。只有脚本返回直连时才允许直连。脚本执行失败时，请求失败。解析器按原顺序将支持的候选路线交给 GIO。GIO 只提供目标协议、主机和端口，不提供请求路径，因此依赖路径的 PAC 规则无法区分同源请求。Linux 使用 GIO 默认解析器。AppImage 默认启用桌面门户。系统代理和 PAC 支持取决于已安装的后端。

### 请求与流式输出

`net.c` 按顺序组装系统提示词、历史摘要、摘要未覆盖的消息和本次提问。没有摘要时，请求包含完整历史。未发送的草稿和已保存的推理内容不参与后续请求。请求含图片时，`GTask` 工作线程使用独立的消息快照编码请求体。

聊天请求发出前，`gchat` 先在同一事务中保存用户消息和本次生成的摘要。保存失败时不发送请求，原有历史、摘要和草稿保持不变。重新生成时，只有收到第一段正文或推理内容后，新回复才会替换原回复。

流式回复结束和加载历史回复时，`chat-view.c` 使用同一套逻辑添加引用来源、提示和操作按钮。只有会话末尾的回复可以重新生成，且上一条消息必须是可编辑的用户提问。

`libsoup3` 异步读取 SSE 数据流。`net.c` 合并同一事件的多行 `data:`，遇到空行时解析 JSON，忽略空心跳。`[DONE]` 表示流结束。

| 响应状态 | 会话中的结果 |
| --- | --- |
| `finish_reason = "length"` | 保留回复，提示已达到输出上限 |
| 网络或服务端错误、无效 JSON、缺少 `[DONE]` | 保留已收到的内容并标记中断；尚无内容时提供重试 |
| 用户停止生成 | 保留已收到的内容，不写入空回复 |

#### 请求选项

- **用户元信息**：开启时，`gchat` 在每条新用户消息前发送 `latest_reminder`，并随消息保存。字段包括本地日期、星期、`App` 和界面语言，位置留空。关闭时不回传元信息。重新生成不会补填缺失的字段。
- **联网搜索**：`deepseek-flash` 可在服务端搜索网页、以图搜图和阅读网页。界面显示工具进度，将去重后的 HTTP/HTTPS 引用收在回复下方，并在独立的折叠卡片网格中展示搜图结果（展开时再创建卡片和预览）。后续 `deepseek-flash` 请求回传 `server_tool_calls` 以保留网页上下文。
- **会话标题**：未命名会话使用提问的首行文本作为标题。开启自动标题后，`deepseek-flash` 首轮回复返回的标题会替换临时标题。

### 上下文管理

会话可以继承默认系统提示词、自定义提示词或省略提示词。发送和重新生成时，非空提示词始终是第一条 `system` 消息。

**估算输入**。输入框旁的圆环显示下一次请求的估算用量，包括提示词、摘要、有效历史和当前草稿，每张图片按 1,024 token 计。编辑时，历史只算到被编辑消息之前。`gchat` 用同一会话和模型最近一次的 `usage.prompt_tokens` 校准估算。编辑时不使用校准值，切换模型会清空校准值。

圆环以压缩阈值为基准，不代表模型的上下文上限。达到 80% 时显示橙色，达到 100% 时显示红色。弧线最多填满一圈，文字显示实际百分比。

**生成摘要**。可以手动压缩，也可以开启自动压缩，在发送前达到阈值时触发。默认保留最近两轮原文，待发送的消息不计入保留轮数。每次发送最多压缩一次，最终请求仍受请求体大小和模型上限约束。

压缩使用独立的非流式 `deepseek-flash` 请求，输入为早期消息、图片和已有摘要。请求关闭推理和联网工具，不包含会话系统提示词、推理内容或 `server_tool_calls`。失败或取消不会改变会话。后续聊天请求把摘要作为历史上下文发送，原文和附件仍保存在本地。

**摘要范围与只读范围**。`summary_until` 表示摘要替代的消息数，`summary_position` 表示「上下文已压缩」标记的位置。手动压缩时标记位于会话末尾，自动压缩时位于新提问之前。点击标记可查看摘要。

例如，已有五轮问答，每轮两条消息。保留最近两轮时，摘要覆盖前六条消息，标记位于第十条之后。标记之前的消息都可复制和分叉，但不能编辑、删除、重试或重新生成。分叉会话只有包含摘要覆盖的全部消息时才继承摘要。

### 用量与余额

聊天请求通过 `stream_options.include_usage` 获取用量。聊天和压缩请求都从 `usage` 读取输入、缓存命中与未命中、输出和推理 token 数。缓存命中数优先使用 `prompt_cache_hit_tokens`，缺失时读取 `prompt_tokens_details.cached_tokens`。

助手消息保存单条回复的用量快照。`usage_events` 独立记录请求用量，供会话累计统计和「设置 → 用量」按时间、模型汇总。清空用量记录不影响消息或快照。打开用量页或点击刷新时，`gchat` 使用当前 API 密钥异步请求 `GET /user/balance`。

### 检查更新

开启「自动检查更新」（默认开启）时，如果距上次成功检查（含无可用发布的 `404` 响应）已满 24 小时，`gchat` 会在启动 3 秒后请求 `GET https://api.github.com/repos/fanenr/gchat/releases/latest`。该请求不携带 DeepSeek API 密钥，并取消任何非 HTTPS 重定向。

`update.c` 忽略草稿和预发布版本，接受可选 `v`/`V` 前缀的两段或三段数字版本号，且只接受 `https://github.com/...` 发布页链接。发现新版本时，自动检查显示带「查看」按钮的通知条，「设置 → 其他 → 关于」也会显示版本号和该按钮。自动检查失败时保持静默，且不更新 `last_update_check`。手动检查跳过节流，并直接更新版本行状态。

### Markdown 与媒体

`md4c` 解析 CommonMark 和 GFM 扩展。正文使用 `GtkTextView`，表格使用 `GtkGrid`，代码卡片使用 `GtkSourceView`。在消息边距或间隙拖动可选择相邻控件中的文字，单击空白处可清除选区。

GTK 负责新增和更新 Markdown 控件时的布局。文本视图的内容高度变化时，`gchat` 合并同一视图的通知，在当前布局结束后请求重新测量。表格的横向滚动容器按实际可用宽度测量换行后的高度。正文字体变化后，`gchat` 在 GTK 更新字体上下文后重新测量列表标记和用户消息气泡。

`gchat` 按每列 136 个逻辑像素估算宽表格的最小宽度，最多计入 32 列，不超过表格的自然宽度。默认字号下，每列可容纳约 8 个全角字符和左右边距。每行的高度取决于最高的单元格，包括可视区域外的单元格。

在宽表格上连续横滑时，`gchat` 将滚动方向锁定到手势结束。左右换向或滑到边缘时，轻微的纵向偏移不会带动会话。离散滚轮事件仍逐次判断方向。

流式显示按 GTK 帧时钟推进，每次只追加完整的 UTF-8 字符。`md-stream.c` 保留已确定的块，只更新末尾的正文或代码卡片。`md4c` 按最终渲染时的缩进、列表和引用规则识别原始 HTML 块的边界。正文会临时补齐未闭合的行内标记并显示光标。新消息直接追加到历史末尾，推理内容通过 `GtkRevealer` 收起，视口平滑跟随输出。

流式渲染和完整渲染共用代码卡片。卡片显示时隐藏末尾的一个换行符，复制时保留。重新解析末尾的块时，`gchat` 按语言复用代码卡片，按列数复用表格。

**远程图片**。表格外的 HTTPS 图片默认点击「加载图片」后才下载。按钮显示图片的替代文本（如有），悬停时显示网址。自动加载选项只影响随后渲染的图片，与联网搜索独立。图片请求不带 API 密钥，不跟随重定向。外部链接仅允许 `http`、`https` 和 `mailto`。

**本地附件**。`deepseek-flash` 支持通过文件选择器或剪贴板添加 PNG、JPEG 和 GIF。安装相应的 `gdk-pixbuf` 加载器后也可使用 WebP。导入时，`gchat` 以 UUID 保存原图，并用解码结果生成缩略图。预览缓存未命中时，工作线程读取和解码图片；控件销毁时取消任务。已发送消息中的图片显示在文字气泡上方（上限 128 × 96 逻辑像素，等比不裁切），纯图片消息隐藏空文字气泡。

**图片预览**。点击已发送附件、输入区缩略图、已加载的搜图缩略图或已加载的 Markdown 远程图片，会打开覆盖整个窗口的深色大图预览。右键点击这些缩略图可打开菜单，提供「复制」和「保存」。预览立即显示已有纹理，再异步加载更清晰的版本（长边上限 2,048 像素，不写入缩略图缓存）。预览页同样提供复制与保存按钮（本地附件保留原格式和原文件字节，远程图片保存为 PNG）。多图消息和搜图结果支持方向键与按钮切换，并显示页码；点击图片外空白处或按 `Escape` 关闭。

| 范围 | 限制 |
| --- | --- |
| 远程图片 | 总超时 20 秒、单图上限 8 MiB、总像素上限 1,600 万、显示上限 320 × 240 逻辑像素 |
| 单张上传图片 | 单图上限 8 MiB、单边上限 8,192 像素（单次请求达 15 张及以上时为 4,096 像素）、总像素上限 1,600 万 |
| 单次请求 | 最多 600 张图片、含 Base64 历史图片在内的请求体上限 48 MiB |

### 会话与草稿

每个会话分别保存普通草稿和编辑草稿。编辑时只显示目标消息之前的历史，发送后才替换该消息及后续内容。发送或取消编辑后，输入框恢复普通草稿。切换草稿时更换文本缓冲区，异步粘贴只作用于原缓冲区。

切换会话时，`gchat` 等待 `GtkViewport` 完成子控件定位后再滚到底部，确保可见内容与滚动条位置一致。

侧边栏动画或窗口缩放期间，`GtkTextView` 可能按新宽度换行，却仍保留原来的高度。允许换行的文本视图在自身可用宽度变化时登记。`md-widgets.c` 按 `GdkSurface` 汇总这些视图，在布局后检查末行位置。只有文本高度与分配高度不符时，才请求重新测量。消息列宽度变化时，`selection.c` 在这一帧的每次布局结束后、绘制前执行待处理的滚动校正。

加载更早的消息时，`gchat` 记录原首条消息相对视口的位置。消息导航也用目标消息作为锚点。内容高度变化后，`gchat` 在布局完成后按锚点位置修正滚动偏移。手动滚动或跳到最新消息会解除锚定。

`gchat` 在显示窗口前将初始焦点设为消息输入框。API 密钥对话框将初始焦点设为密码输入框。关闭对话框后，libadwaita 恢复原来的焦点。

输入框在文本、可视宽度或内容高度变化后合并测量请求，在 GTK 完成当前布局后按实际宽度重算高度。高度限制为 92 到 210 个逻辑像素，超过上限后在框内滚动。

输入停顿 750 ms 后自动保存。切换会话、发送消息、关闭窗口或退出时立即保存。若保存失败，窗口保持打开。事务和附件清理规则见[存储](STORAGE.zh-CN.md#生命周期与事务)。

启动时只加载所有会话的元数据和当前会话的消息。新建会话会优先复用未命名、未置顶且没有消息、草稿、附件或自定义提示词的空白会话。

- **侧栏搜索**：在内存中匹配标题和已加载的消息。后台任务通过只读 SQLite 连接搜索未加载的消息。保存前，`gchat` 取消未完成的搜索，写入后恢复当前查询。关闭窗口时暂停搜索。如果保存失败，窗口保持打开并恢复查询。
- **历史加载**：最多保留四个已保存的非活跃会话的消息列表。长会话先显示最近 30 条消息，向上滚动或跳转时再加载更早的内容。
- **消息导航**：按顺序列出当前会话的提问，支持全文搜索。跳到早期消息会暂停自动跟随，点击「跳到最新消息」恢复跟随。

### 国际化

- `gchat` 支持 English 与简体中文（通过 `config.json` 的 `language` 字段配置为 `system`、`en` 或 `zh_CN`，重启后生效）。
- `i18n.c` 将 `zh_CN`、`zh_SG`、`zh-Hans` 和通用 `zh` 匹配为简体中文，其余语言环境（含繁体中文）回退到英语。
- 修改界面文案后，运行以下命令更新翻译词典：

  ```sh
  meson compile -C build gchat-update-po
  ```

## 打包

### 原生安装包依赖

`packaging/deps/manifest.py` 记录名称、版本、下载地址和 SHA256 校验和。`packaging/deps/options.py` 为共享源码指定构建系统与公共编译选项。两个平台分别维护工具链、构建顺序、安装前缀和平台专用选项。DMG 额外需要 gettext 和 CA 证书包。AppImage 还需要 Linux 桌面库，并自行构建部分 macOS 由系统提供的库。

DMG 和 AppImage 固定 [GTK `9fae511e77`](https://github.com/GNOME/gtk/commit/9fae511e7704325280fa6e5a3ad2d48a6bb5ed52)、[Pango 1.59.0](https://github.com/GNOME/pango/commit/a9c6ec8cdd188a2cfecd7f2144fb0b4e6c02425e)、[GtkSourceView 5.23.0](https://github.com/GNOME/gtksourceview/commit/bbd128dae3338c1285dbf02c5f5c0bce31bdfb0f) 和 [glib-networking `28d3e4be11`](https://github.com/GNOME/glib-networking/commit/28d3e4be115c70a897335c8ba2d8a75370b11072) 的完整提交号与归档校验和。GTK 快照已包含文本选区、工具提示和 macOS 剪贴板刷新修复。GtkSourceView 在 GTK 校验可见文本行之前应用语法高亮，避免代码卡片首帧空白。glib-networking 已包含 [macOS OpenSSL 编译修复](https://gitlab.gnome.org/GNOME/glib-networking/-/merge_requests/293)，无需放宽编译检查。两个平台从源码构建 LibSass 和 `sassc`，将 GTK 主题从 SCSS 编译为 CSS。安装包运行时不需要这些工具。

两端均对 `gchat`、GLib、HarfBuzz、GTK、libadwaita 和 GtkSourceView 启用链接时优化（LTO）。OpenSSL 关闭 QUIC、SSL 跟踪、TLS 压缩和旧式 ENGINE 接口。

`packaging/deps/` 默认在 `.cache/deps/downloads/` 下载并校验源码归档，按文件名顺序应用 `packaging/deps/patches/<包名>/*.patch`。两个平台共享归档，分别缓存编译产物。

`packaging/deps/graph.py` 声明各平台的构建依赖，包括构建工具。新增依赖或调整配方时，同步维护依赖关系，确保每个包排在其依赖之后。版本、归档地址、校验和、补丁名称或内容、单包共享编译选项发生变化时，只重编该包及直接或间接依赖它的包。例如，更新 GtkSourceView 只重编它自身，修改 GTK 补丁还会重编 libadwaita 和 GtkSourceView。

每个包只保留一份缓存，路径为 `installed/<包名>/<输入摘要>/`。脚本在安装、收集许可证和复制文件全部完成后才启用该缓存。所有包的缓存均匹配且安装目录完整时，脚本直接复用安装目录。否则，脚本在干净的安装目录中按配方顺序恢复缓存并构建缺失的包，避免打包旧版文件或未安装完整的文件。包列表、构建配方或工具链锁文件变化时，脚本启用新的构建目录。

运行 `python3 packaging/deps dmg` 或 `python3 packaging/deps appimage` 可只下载对应平台的源码，不执行编译。使用 `--cache DIR` 可指定其他归档目录。

### GTK 补丁

| 补丁 | 生效平台 | 作用 |
|---|---|---|
| [`01-remove-tiff-dependency.patch`](../packaging/deps/patches/gtk4/01-remove-tiff-dependency.patch) | macOS, Linux | 移除 GDK 的 TIFF 编解码和 `libtiff` 依赖。GSK 改用 PNG 导出浮点纹理节点。 |
| [`02-remove-harfbuzz-subset-dependency.patch`](../packaging/deps/patches/gtk4/02-remove-harfbuzz-subset-dependency.patch) | macOS, Linux | 移除 GSK 导出渲染节点时的系统字体子集功能，不再依赖 `harfbuzz-subset`。文字排版仍使用 HarfBuzz。 |
| [`03-macos-keep-gl-shaders-cached.patch`](../packaging/deps/patches/gtk4/03-macos-keep-gl-shaders-cached.patch) | macOS | 保留已编译的 GL 着色器程序，避免 OpenGL-on-Metal 驱动在反复重编译后累积管线变体。 |
| [`04-macos-fix-ime-candidate-position.patch`](../packaging/deps/patches/gtk4/04-macos-fix-ime-candidate-position.patch) | macOS | 仅允许当前聚焦的输入上下文更新 Quartz 输入法光标位置，避免切换焦点后候选框错位。 |
| [`05-macos-fix-missed-clicks.patch`](../packaging/deps/patches/gtk4/05-macos-fix-missed-clicks.patch) | macOS | 按事件顺序跟踪按键状态，避免触控板或鼠标快速点击时，GTK 提前读到松开状态而取消点击。 |
| [`06-macos-preserve-scroll-stops.patch`](../packaging/deps/patches/gtk4/06-macos-preserve-scroll-stops.patch) | macOS | GDK 在合并连续滚动事件时单独保留停止事件，避免跨手势合并位移。 |
| [`07-macos-trackpad-scale.patch`](../packaging/deps/patches/gtk4/07-macos-trackpad-scale.patch) | macOS | GtkScrolledWindow 按 1:1 使用 AppKit 提供的精确滚动增量和惯性初速度。离散滚轮步长不变。 |
| [`08-macos-fix-ime-commit-order.patch`](../packaging/deps/patches/gtk4/08-macos-fix-ime-commit-order.patch) | macOS | Quartz 在提交输入法文本前先通知控件清空预编辑状态，避免搜索框插入文本时仍使用旧的预编辑光标位置。 |
| [`10-fix-gl-staging-buffer.patch`](../packaging/deps/patches/gtk4/10-fix-gl-staging-buffer.patch) | macOS, Linux | 仅在缓冲区有有效的 OpenGL 目标时调用绑定和分配函数，避免 CPU 暂存缓冲区触发 `GL_INVALID_ENUM` 并导致黑屏。 |
| [`11-fix-css-current-color-refcount.patch`](../packaging/deps/patches/gtk4/11-fix-css-current-color-refcount.patch) | macOS, Linux | 移除 `currentColor` 构造函数的 `G_GNUC_PURE` 标注，防止 LTO 优化掉引用计数递增操作，导致切换主题时错误释放共享颜色对象。 |
| [`12-fix-gl-damage-region-leak.patch`](../packaging/deps/patches/gtk4/12-fix-gl-damage-region-leak.patch) | macOS, Linux | 在 `gdk_gl_context_real_begin_frame()` 中释放 `get_damage()` 返回的临时损坏区域，避免 OpenGL 每帧泄漏一个 `cairo_region_t`。 |
| [`13-fix-egl-missing-damage.patch`](../packaging/deps/patches/gtk4/13-fix-egl-missing-damage.patch) | Linux | 当 EGL 缓冲区年龄所需的历史损坏区域缺失时，将整个缓冲区标记为需要重绘，避免泄漏临时区域。 |
| [`14-macos-fix-surface-thaw.patch`](../packaging/deps/patches/gtk4/14-macos-fix-surface-thaw.patch) | macOS | 仅在首次显示时解除创建表面时的冻结，避免重新打开弹窗或再次显示窗口时触发 `gdk_surface_thaw_updates()` 断言。 [GTK !10917](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10917) |

### Pango 补丁

| 补丁 | 生效平台 | 作用 |
|---|---|---|
| [`01-macos-fix-coretext-font-leak.patch`](../packaging/deps/patches/pango/01-macos-fix-coretext-font-leak.patch) | macOS | 移除新建 `PangoCoreTextFont` 时多余的引用计数，在销毁时从 `font_hash` 移除并释放 `CTFontRef` 与临时 `CGFontRef`，避免动画缩放产生的字体在整个进程生命周期内持续累积。 |

### Cairo 补丁

| 补丁 | 生效平台 | 作用 |
|---|---|---|
| [`01-macos-fix-quartz-ctfont-leak.patch`](../packaging/deps/patches/cairo/01-macos-fix-quartz-ctfont-leak.patch) | macOS | 移除 `cairo-quartz-font.c` 中对 `CTFontCreateWithGraphicsFont()` 结果多余的 `CFRetain()`，确保销毁缩放字体时释放其 `CTFontRef`。 |

### Adwaita 图标主题补丁

| 补丁 | 生效平台 | 作用 |
|---|---|---|
| [`01-remove-appearance-icon-raster-masks.patch`](../packaging/deps/patches/adwaita-icon-theme/01-remove-appearance-icon-raster-masks.patch) | macOS, Linux | 清理 `preferences-desktop-appearance-symbolic.svg` 中 9 个越界的 `1024×800` base64 PNG 遮罩，避免 `GtkSvg` 加载该 16×16 图标时解码 28 MiB 无用 RGBA 纹理。 |

### macOS 应用包

`packaging/macos/recipes.py` 在 `.cache/macos/` 中构建面向 macOS 13.0（可通过 `--deployment-target` 或 `GCHAT_MACOS_DEPLOYMENT_TARGET` 覆盖）的独立 `arm64` 依赖前缀。该前缀直接链接 macOS 系统库（`libsqlite3`、`libz`、`libiconv`、`libffi`、`libxml2`、`libicucore`），启用原生 Quartz 与 CoreText 后端而不引入 X11 或 Fontconfig，将 PNG/JPEG/GIF 的 `gdk-pixbuf` 加载器编译为内置模块（不含 WebP），使用 GTK4 内置 `GtkSvg` 替代运行时 `librsvg`，并启用 `glib-networking` 的 OpenSSL TLS 模块。

`packaging/macos/dmg.py` 对应 Meson 的 `macos-arm64` 目标。它使用独立依赖编译并测试 `gchat`，在暂存目录组装 `gchat.app`。包内保留 Adwaita 图标主题，不含 X11 光标。`GtkSvg` 将应用图标渲染为多种尺寸，输入无效或输出全透明时打包失败。依赖版本、校验和与许可证位于 `Contents/Resources/Licenses`。

DMG 构建使用 `-Oz` 和 `-dead_strip`。签名前，打包脚本将 Mach-O 加载路径改为包内相对路径，仅剥离暂存文件的本地符号，并校验依赖和最低系统版本。磁盘镜像采用 `ULMO` 格式；系统支持时使用 `diskutil image create`（APFS），否则回退到 `hdiutil create`（HFS+）。

`meson compile -C build macos-arm64-dev` 在 `build/macos-arm64-dev/` 下生成带调试符号、关闭优化和 LTO 的 `gchat`，直接链接缓存中经过优化的 DMG 依赖库。运行时需要保留缓存。每次构建都会检查依赖补丁，重建依赖前缀后会刷新 Meson 的依赖信息。此目标不组装应用包、不签名，也不运行测试。可用 `lldb ./build/macos-arm64-dev/gchat` 调试，用 `GCHAT_TEST_BUNDLED_GTK=1 meson test -C build/macos-arm64-dev --print-errorlogs` 测试。

### AppImage

`python3 packaging/linux/appimage.py` 构建 x86_64 AppImage。Pixi 安装锁定版本的 C/C++ 工具链、glibc 2.34 sysroot 和协议定义。`recipes.py` 使用 GCC 的 `-Oz` 从源码构建运行库。Meson 保留 `optimization=s`，使 GTK 仍采用发布配置。GTK 使用共享补丁，启用 X11、Wayland 和 OpenGL，不启用 Vulkan。GdkPixbuf 内置 PNG、JPEG 和 GIF 加载器，GIO 使用 OpenSSL 处理 TLS。

脚本使用 `-Dappimage=true` 构建并测试 `gchat`。`appimage.py` 从可执行文件和 GIO 模块分别追踪 ELF 依赖。除系统 glibc 组件外，它拒绝源码构建目录之外的库，设置相对搜索路径，并检查导入的 glibc 符号版本。镜像包含许可证、源码校验和、GTK 设置 schema、Adwaita 图标、GtkSourceView 数据、键盘布局与翻译（含所打包语言的 `glib20`、`gtk40`、`libadwaita` 与 `gtksourceview-5` 词典）。`AppRun` 是根据镜像位置解析路径的 Shell 启动器，运行时不需要 Python。应用不使用沙箱，沿用原生版的存储路径。

可用 `PIXI` 和 `APPIMAGETOOL` 指定工具路径。`--jobs` 可覆盖 `JOBS` 设置的并行度，默认为 8。`--output` 指定输出目录。将 `APPIMAGE_RUNTIME_FILE` 指向本地 x86_64 Type 2 runtime，可跳过 appimagetool 的运行时下载。`.cache/appimage/` 保存 SDK、构建目录和各依赖的日志。删除该缓存可强制从头构建，同时保留共享归档。

### Flatpak

[Flatpak 清单](../packaging/flatpak/io.github.fanenr.gchat.yml)基于 GNOME SDK 51 构建，传入 `-Dflatpak=true` 与 `/app` 前缀，并从带校验和的归档编译 `md4c`。沙箱开放网络访问、Wayland/X11 显示、文件选择与链接打开门户，以及宿主机目录 `xdg-data/gchat` 与 `xdg-config/gchat`。因此，Flatpak 版与原生构建共用同一份数据库和配置文件。

Flatpak 使用 GNOME 运行时提供的 GTK，不应用 DMG 和 AppImage 的 GTK 补丁。若运行时尚未包含 [GTK 的文本行缓存修复](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10778)，取消跨行选区后，部分文字可能仍显示高亮。

### 依赖版本检查

`packaging/deps/check.py --target shared` 检查共享依赖，每项只检查一次。`--target macos` 和 `--target appimage` 包含共享依赖与所选平台的专用依赖。Linux 专用条目标为 `MANUAL`，需人工检查。默认的 `all` 还会检查 Flatpak 清单（`gnome-runtime` 与 `md4c`）。

固定到提交的 GTK、Pango、GtkSourceView 和 glib-networking 显示为 `PINNED`，不参与自动更新。运行 `python3 packaging/deps/check.py --package gtk4 pango gtksourceview5 glib-networking --include-mainline`，通过 Git 查询最新稳定标签和主线提交号（GTK 和 Pango 使用 `main`，GtkSourceView 和 glib-networking 使用 `master`）。升级时手动更新清单中的版本、提交归档 URL 和 SHA256，并核对补丁是否仍需保留。

`--update` 将新归档下载到 `.cache/deps/downloads/`，核对上游发布的校验和（如有），再更新清单。更新共享条目会同时影响两个原生安装包。用 `--dry-run` 预览变更。脚本默认跟踪稳定分支，使用 `--include-mainline` 和 `--include-runtime` 可分别允许跨主线和 Flatpak 运行时升级。

## 测试

`tests/` 下的回归测试在临时目录运行，不访问外部网络（`meson test -C build --print-errorlogs`，无桌面环境使用 `xvfb-run -a meson test -C build`）。在使用 GTK 4.22 或更高版本的 Apple 芯片 Mac 上，图标测试检查全部十个 PNG 文件的尺寸，并验证渲染器拒绝空 SVG 文件。

DMG 和 AppImage 打包脚本在测试时设置 `GCHAT_TEST_BUNDLED_GTK=1`，额外验证标题后的多行选区能否完整清除高亮。

以下测试会显示窗口，需要显示后端持续提供帧。可在活动桌面或独立的虚拟显示器上运行：

```sh
build/test-md -m slow -p /markdown/mapped-reply-layout
build/test-app -m slow -p /app/mapped-font-reflow
build/test-app -m slow -p /app/startup-focus
```

## 已知限制

- 表格单元格支持行内样式与行内代码，不支持多行代码块或内嵌图片（图片显示为 `[alt 文本]`）。
- LaTeX 公式（`$…$`）按源码文本显示。
- 文本选区限于单个 GTK 文本控件内，不能跨越代码块、表格或多条消息。
- 语法高亮按 `GtkSourceView` 语言 ID 及固定别名表（如 `javascript` → `js`、`csharp` → `c-sharp`）匹配，未知语言按纯文本显示。
- SSE 解析器面向 DeepSeek 的 JSON 数据流与 `[DONE]` 结束标记，不适用于任意 SSE 流。
- HTML 实体解码仅支持数字实体与常见命名实体表。
- 暂不支持拖放导入图片。
- 草稿自动保存有 750 ms 防抖延迟，进程崩溃或收到 `SIGKILL` 时会丢失未提交的草稿与未完成的流式输出。
