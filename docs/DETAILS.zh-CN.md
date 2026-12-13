# gchat 实现细节

[English](DETAILS.md) | **简体中文**

本文说明 `gchat` 的代码结构、核心机制、打包方式、测试套件和已知限制。数据路径、数据库结构与格式升级见[存储](STORAGE.zh-CN.md)。

## 代码结构

| 路径 | 职责 |
| --- | --- |
| `meson.build` | 项目版本、构建目标与依赖声明 |
| `main.c`、`app.c`、`app-private.h` | 程序入口、主窗口壳层、侧栏、搜索、输入区与退出流程 |
| `chat-view.c` | 消息气泡、引用来源、懒加载用量弹层、窗口化渲染与消息导航 |
| `selection.c` | 平滑滚底、滚动条淡出、macOS 滚动与点击保护、空白区拖拽选区与输入框自适应高度 |
| `image-cache.c` | 附件图片解码与校验、有界 LRU 纹理/元数据缓存以及图片导入与粘贴 |
| `net.c` | `libsoup3` HTTP/SSE 流式读取、工作线程请求编码、上下文估算与压缩 |
| `settings.c` | 设置弹窗、API 密钥与提示词编辑、主题/字体 CSS 与用量统计/余额页 |
| `md.h`、`md-private.h`、`md-widgets.c`、`md-view.c`、`md-stream.c` | `md4c` Markdown 渲染器、代码块卡片、表格、远程图片与增量流式引擎 |
| `store.c` / `store.h` | 原子引用计数 `Message` 领域模型、SQLite 存储与格式升级、进程锁与带缓存的 `config.json` 读写 |
| `i18n.c` / `i18n.h` | 启动时的语言环境匹配与 `gettext` 初始化 |
| `macos-bundle.c` / `macos-bundle.h` | macOS `.app` 包内的 `XDG_DATA_DIRS`、`GIO_MODULE_DIR`、gettext 词典与 TLS 信任库初始化 |
| `ui/` | Blueprint 界面定义、CSS 样式与 `GResource` 清单 |
| `po/` | `gettext` 源文件清单（`POTFILES`）、翻译模板（`gchat.pot`）与简体中文词典（`zh_CN.po`） |
| `packaging/` | macOS DMG 和 Linux AppImage 打包脚本、Flatpak 清单、桌面元数据及依赖版本检查脚本（`deps/check.py`） |
| `tests/` | 应用、存储、Markdown、翻译、依赖检查和 AppImage 打包的回归测试 |

## 核心机制

### 请求与流式输出

- **SSE 流式读取与增量渲染**：`net.c` 使用 `libsoup3` 异步读取 SSE，合并多行 `data:` 字段并在空行处分发事件。在每个 GTK 帧时钟周期内，`gchat` 按 UTF-8 字符边界平滑推进已缓冲的推理内容和正文增量，并通过 `md-stream.c` 增量渲染 Markdown：已提交的顶层块保持冻结，活跃尾部就地更新并临时闭合未完成的行内标记、绘制柔和尾部光标，未闭合的围栏代码块直接流式追加到带实时语法高亮的 `GtkSourceView` 卡片中。常规发送直接追加新气泡而不重建历史消息，推理区通过 `GtkRevealer` 平滑收起，自动滚底在流式增长期间做阻尼跟随且不唤醒已淡出的滚动条。在收到首段正文或推理内容前，`gchat` 不将待生成的助手消息写入会话历史，因此普通发送只先落盘用户消息，重新生成失败或取消时自动恢复原回复。当 DeepSeek 以 `finish_reason = "length"` 结束流时，`gchat` 保留已收到内容、持久化截断标记，并在回复下方显示截断提示与 toast 通知。
- **历史消息回传**：请求按顺序发送生效的系统提示词、摘要以及摘要未覆盖的用户与助手消息（含图片附件）。无摘要时，`gchat` 发送截至当前轮次的完整历史。请求不包含未发送草稿和已保存的 `reasoning_content`。请求包含图片附件时，`gchat` 从线程独占快照出发，在 `GTask` 工作线程中完成请求体编码。
- **用户元信息**：该开关默认关闭。开启时，`gchat` 为每条新用户消息保存 `latest_reminder` 并在该消息前发送。其内容包含本地日期、星期、`App` 和当前界面语言，位置为空。关闭时，`gchat` 不发送任何 `latest_reminder`。没有该字段的旧消息保持为空，重新生成时也不补填。
- **联网搜索与网页阅读**：仅支持 `deepseek-flash`。开启时，DeepSeek 服务端可以调用搜索与网页读取工具。流式输出期间，`gchat` 显示工具进度，并在回复下方以默认折叠的来源面板渲染去重后的 HTTP/HTTPS 引用来源。后续 `deepseek-flash` 请求回传 `server_tool_calls`，保留已读网页上下文。
- **自动标题**：未命名的 `deepseek-flash` 会话首次发送时，`gchat` 取用户首行文本作为临时标题。流式响应结束并返回服务端标题时，`gchat` 替换该临时标题。
- **用量统计与余额查询**：流式聊天请求（`stream_options.include_usage`）和非流式上下文压缩请求均解析 DeepSeek 返回的 `usage` 字段（`prompt_tokens`、`prompt_cache_hit_tokens` / `prompt_tokens_details.cached_tokens`、`prompt_cache_miss_tokens`、`completion_tokens` 与 `completion_tokens_details.reasoning_tokens`）。`gchat` 将单次回复用量保存在助手消息对象中以展示单条回复明细，同时将每次请求（含压缩请求）独立写入 `usage_events`，用于「会话上下文」中的单会话累计统计以及「设置 → 用量」中按时间范围（全部时间、今天、最近 7 天、最近 30 天）与模型分组的全局统计。打开「设置 → 用量」或点击刷新时，`gchat` 使用当前 API 密钥异步请求 `GET /user/balance` 显示账户余额。清空用量记录仅删除 `usage_events`，不修改会话内容。

### 上下文管理

- **系统提示词**：会话默认继承全局系统提示词，也可以自定义或明确省略。生效提示词非空时，`gchat` 将其作为第一条 `system` 消息发送，重新生成时同样生效。
- **压缩范围**：手动与自动压缩均按配置保留最近若干轮用户原文（默认 2 轮）。自动压缩时，待发送的新消息不计入保留轮数，按原文发送。修改该设置不改变已有摘要。
- **摘要请求**：`gchat` 发起一次独立的非流式 `deepseek-flash` 请求，将早期消息、图片附件和已有摘要压缩为新摘要。该请求关闭推理与联网工具，不包含会话的系统提示词、推理内容和 `server_tool_calls`。
- **保存与回传**：`gchat` 保存摘要文本及其覆盖的原始消息数。后续请求将摘要作为历史上下文发送，不作为系统提示词。原始消息和附件保持不变。分叉会话包含摘要覆盖的全部消息时，才继承该摘要。
- **压缩标记与只读范围**：默认折叠的「上下文已压缩」标记记录压缩发生的位置，与摘要覆盖的消息数相互独立。手动压缩把标记加到消息末尾并滚到底部。自动压缩把标记插在待发送的新消息之前。点击标记可以展开或收起摘要。即使没有被摘要覆盖，标记之前的所有消息均为只读：`gchat` 隐藏这些消息的编辑、删除和重新生成操作，并阻止重试标记前的轮次。用户仍可以复制或分叉这些消息。
- **自动触发与估算校准**：自动压缩默认关闭。开启时，`gchat` 在发送前比较输入 token 估算值与配置阈值。流式聊天请求通过 `stream_options.include_usage` 获取用量。DeepSeek 返回 `usage.prompt_tokens` 后，`gchat` 用同一会话、同一模型最近一次的实测值在内存中校准估算。编辑模式不使用校准数据；切换模型后，必须等新模型返回用量才恢复校准。压缩阈值不是模型上下文上限。
- **上下文圆环**：圆环及弹出层估算下一次请求大小，涵盖生效的系统提示词、摘要、活跃历史、当前草稿和附件图片（每张按 1,024 token 计算）。编辑消息时，只统计该消息之前的历史。即使自动压缩关闭，圆环仍以压缩阈值为基准。圆环弧线在 100% 封顶，百分比文字可以超过 100%。达到 80% 时圆环变橙色，达到 100% 时变红色。
- **失败与取消**：压缩失败或取消时，`gchat` 保持原有摘要、历史消息和草稿不变。每次发送最多尝试一次压缩。最终发出的聊天请求仍受请求体大小与模型上限约束。

### Markdown 与媒体

- **原生控件树**：`md-view.c` 与 `md-widgets.c` 通过 `md4c` 解析 CommonMark 与 GFM 扩展，生成原生 GTK4 控件（正文用 `GtkTextView`，表格用 `GtkGrid`，代码块用带 `GtkSourceView` 的卡片）。在消息区空白边距或间隙中拖动可直接开始选择对应文本控件中的内容，单击空白区域则清除已有选区。
- **远程图片**：`gchat` 异步加载表格外的 HTTPS 图片，不附带 API 凭据，也不跟随重定向。外部链接仅打开 `http`、`https` 和 `mailto` 协议。
- **图片输入**：在 `deepseek-flash` 下，可以通过文件选择器或剪贴板添加 PNG、JPEG、GIF 以及（当运行时存在 `gdk-pixbuf` WebP 加载器时）WebP 图片；文件选择器仅列出当前可用加载器支持的格式。`gchat` 按 UUID 将图片复制到 `attachments/`，并在启动成功加载数据库后删除未引用的文件。

| 范围 | 限制 |
| --- | --- |
| 远程图片 | 总超时 20 秒、单图上限 8 MiB、总像素上限 1,600 万、显示上限 320 × 240 逻辑像素 |
| 单张上传图片 | 单图上限 8 MiB、单边上限 8,192 像素（单次请求达 15 张及以上时为 4,096 像素）、总像素上限 1,600 万 |
| 单次请求 | 最多 600 张图片、含 Base64 历史图片在内的请求体上限 48 MiB |

### 会话与草稿

- 每个会话独立保存消息列表、推理内容、普通草稿和编辑草稿。
- 新建会话时，若已存在空白会话（无标题、未置顶、无消息、草稿、图片附件或自定义系统提示词），`gchat` 会复用该会话，而不是重复创建。
- 输入停顿 750 ms 后触发自动保存。切换会话、发送消息或关闭窗口时，`gchat` 立即在单个 SQLite 事务内落盘（增量写入规则见[存储](STORAGE.zh-CN.md#生命周期与事务)）。
- 启动时仅加载全部会话的元数据与当前会话的消息。长会话默认仅渲染最近一个窗口的消息，向上滚动或通过消息导航跳转时按需前插更早轮次；已落盘的非活跃会话超出 LRU 常驻上限后卸载内存中的消息列表，再次访问时按需重载，未加载会话的侧栏搜索直接查询 SQLite 的 `messages.content`。
- 编辑或分叉消息保留图片引用。在发送编辑后的消息前，`gchat` 不修改原有历史。
- 消息导航按顺序列出当前会话中显示的用户消息，搜索匹配消息全文。跳到历史消息会暂停自动跟随，点击「跳到最新消息」恢复跟随。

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

两端均对 `gchat`、GLib、HarfBuzz、GTK、libadwaita 和 GtkSourceView 启用链接时优化（LTO）。`gtk-runtime.patch` 移除 GDK 的 TIFF 编解码和 GSK 导出渲染节点时的系统字体子集功能；文字排版仍使用 HarfBuzz。浮点纹理节点改以 PNG 导出。OpenSSL 关闭 QUIC、SSL 跟踪、TLS 压缩和旧式 ENGINE 接口。共享编译选项变化时，两个平台都会重建依赖。

`packaging/deps/` 默认将源码归档下载到 `.cache/deps/downloads/` 并校验。它解压源码、应用 GTK 补丁、按平台指定的顺序执行编译配方，并收集许可证。每项依赖在构建和许可证收集均成功后才标记为完成。构建中断后，从首个未完成的依赖继续。两个平台只共享源码归档，不共享编译产物。

运行 `python3 packaging/deps dmg` 或 `python3 packaging/deps appimage` 可只下载对应平台的源码，不执行编译。使用 `--cache DIR` 可指定其他归档目录。

### macOS 应用包

`packaging/macos/recipes.py` 在 `.cache/macos/` 中构建面向 macOS 13.0（可通过 `--deployment-target` 或 `GCHAT_MACOS_DEPLOYMENT_TARGET` 覆盖）的独立 `arm64` 依赖前缀。该前缀直接链接 macOS 系统库（`libsqlite3`、`libz`、`libiconv`、`libffi`、`libxml2`、`libicucore`），启用原生 Quartz 与 CoreText 后端而不引入 X11 或 Fontconfig，将 PNG/JPEG/GIF 的 `gdk-pixbuf` 加载器编译为内置模块（不含 WebP），使用 GTK4 内置 `GtkSvg` 替代运行时 `librsvg`，并启用 `glib-networking` 的 OpenSSL TLS 模块。

`packaging/macos/dmg.py`（同时绑定为 `macos-arm64` 构建目标）基于该前缀编译并测试 `gchat`，在临时目录组装不含 Adwaita X11 光标的 `gchat.app`，将依赖版本、源码校验和与许可证声明写入 `Contents/Resources/Licenses`，将 Mach-O 加载路径改写为包内相对路径，在签名前校验依赖闭包与最低部署版本，最终生成经校验的 `ULMO` 格式 DMG。

macOS 构建使用 `-Oz` 和 `-dead_strip`。打包脚本保留图标主题，仅在签名前从暂存的 Mach-O 文件中剥离本地符号，并使用 HFS+ 制作镜像。

### AppImage

`python3 packaging/linux/appimage.py` 构建 x86_64 AppImage。Pixi 安装锁定版本的 C/C++ 工具链、glibc 2.34 sysroot 和协议定义。`recipes.py` 使用 GCC 的 `-Oz` 从源码构建运行库。Meson 保留 `optimization=s`，使 GTK 仍采用发布配置。GTK 使用共享补丁，启用 X11、Wayland 和 OpenGL，不启用 Vulkan。GdkPixbuf 内置 PNG、JPEG 和 GIF 加载器，GIO 使用 OpenSSL 处理 TLS。

脚本使用 `-Dappimage=true` 构建并测试 `gchat`。`appimage.py` 从可执行文件和 GIO 模块分别追踪 ELF 依赖。除系统 glibc 组件外，它拒绝源码构建目录之外的库，设置相对搜索路径，并检查导入的 glibc 符号版本。镜像包含许可证、源码校验和、GTK 设置 schema、Adwaita 图标、GtkSourceView 数据、键盘布局与翻译。`AppRun` 是根据镜像位置解析路径的 Shell 启动器，运行时不需要 Python。应用不使用沙箱，沿用原生版的存储路径。

可用 `PIXI` 和 `APPIMAGETOOL` 指定工具路径。`--jobs` 可覆盖 `JOBS` 设置的并行度，默认为 8。`--output` 指定输出目录。将 `APPIMAGE_RUNTIME_FILE` 指向本地 x86_64 Type 2 runtime，可跳过 appimagetool 的运行时下载。`.cache/appimage/` 保存 SDK、构建目录和各依赖的日志。源码版本、构建配方、补丁或 Pixi 锁文件改变时，脚本启用新的构建目录。删除该缓存可强制从头构建，同时保留共享归档。

### Flatpak

[Flatpak 清单](../packaging/flatpak/io.github.fanenr.gchat.yml)基于 GNOME SDK 51 构建，传入 `-Dflatpak=true` 与 `/app` 前缀，并从带校验和的归档编译 `md4c`。沙箱开放网络访问、Wayland/X11 显示、文件选择与链接打开门户，以及宿主机目录 `xdg-data/gchat` 与 `xdg-config/gchat`。因此，Flatpak 版与原生构建共用同一份数据库和配置文件。

### 依赖版本检查

`packaging/deps/check.py --target shared` 检查共享依赖，每项只检查一次。`--target macos` 和 `--target appimage` 包含共享依赖与所选平台的专用依赖。Linux 专用条目标为 `MANUAL`，需人工检查。默认的 `all` 还会检查 Flatpak 清单（`gnome-runtime` 与 `md4c`）。

`--update` 将新归档下载到 `.cache/deps/downloads/`，核对上游发布的校验和（如有），再更新清单。更新共享条目会同时影响两个原生安装包。用 `--dry-run` 预览变更。脚本默认跟踪稳定分支，使用 `--include-mainline` 和 `--include-runtime` 可分别允许跨主线和 Flatpak 运行时升级。

## 测试

`tests/` 下的回归测试在临时目录运行，不访问外部网络（`meson test -C build --print-errorlogs`，无桌面环境使用 `xvfb-run -a meson test -C build`）。

## 已知限制

- 表格单元格支持行内样式与行内代码，不支持多行代码块或内嵌图片（图片显示为 `[alt 文本]`）。
- LaTeX 公式（`$…$`）按源码文本显示。
- 文本选区限于单个 GTK 文本控件内，不能跨越代码块、表格或多条消息。
- 语法高亮按 `GtkSourceView` 语言 ID 及固定别名表（如 `javascript` → `js`、`csharp` → `c-sharp`）匹配，未知语言按纯文本显示。
- SSE 解析器面向 DeepSeek 的 JSON 数据流与 `[DONE]` 结束标记，不适用于任意 SSE 流。
- HTML 实体解码仅支持数字实体与常见命名实体表。
- 暂不支持拖放导入图片。
- 草稿自动保存有 750 ms 防抖延迟，进程崩溃或收到 `SIGKILL` 时会丢失未提交的草稿与未完成的流式输出。
