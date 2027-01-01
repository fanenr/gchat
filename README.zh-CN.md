# gchat

[English](README.md) | **简体中文**

`gchat` 是使用 C、GTK4 和 libadwaita 编写的原生桌面客户端，支持 DeepSeek 官方 API 及兼容 OpenAI Chat Completions 的服务商。

## 功能

- **对话**：在内置 DeepSeek 与自定义 OpenAI 兼容模型间切换，并按模型配置推理级别（`none`、`low`、`medium`、`high`、`xhigh`、`max`）。
- **联网与图片**：`deepseek-flash` 支持联网搜索、以图搜图与引用来源；启用图片输入的模型支持从文件或剪贴板添加多张图片。
- **阅读**：原生 GTK 控件渲染 Markdown、表格与语法高亮代码块，远程图片默认按需加载，支持全窗口大图预览。
- **会话**：支持独立草稿、侧栏搜索、置顶、行内重命名、复制、删除、编辑重发、重新生成、分叉与消息导航。
- **上下文**：支持默认与单会话系统提示词、手动或自动压缩（保留本地原文），以及为标题生成和压缩单独指定模型与推理级别。
- **用量**：查看单条回复 token 明细、会话累计用量、按时间与模型汇总统计及 DeepSeek 账户余额。
- **网络与外观**：支持禁用/系统/手动 HTTP 或 SOCKS5 代理、浅色/深色/跟随系统主题、自定义正文与代码字体、英/简中界面以及 GitHub Releases 自动检查更新。

## 配置服务商

在「设置 → 常规」填写 DeepSeek 密钥，或在「设置 → 模型」添加兼容 OpenAI 的服务商（基础地址不含 `/chat/completions`，如 `https://api.openai.com/v1` 或 `http://localhost:11434/v1`）。支持自动获取或手动填写模型，并按需设置显示名称、图片输入、上下文窗口（单位 K，1K = 1,000 token；未知填 `0`）及支持的推理级别。标题生成和上下文压缩可分别指定模型与推理级别。

## 下载

预编译安装包（macOS DMG、Linux AppImage、Linux Flatpak）及 `SHA256SUMS.txt` 发布在 [GitHub Releases](https://github.com/fanenr/gchat/releases/latest)。

- **macOS（`.dmg`）**：将 `gchat.app` 拖入 `/Applications`。未使用 Developer ID 签名的构建在浏览器下载后需清除 Gatekeeper 隔离属性：

  ```sh
  xattr -dr com.apple.quarantine /Applications/gchat.app
  ```

- **Linux AppImage（`.AppImage`）**：执行 `chmod +x` 后运行（无 FUSE 时加 `--appimage-extract-and-run`）。
- **Linux Flatpak（`.flatpak`）**：

  ```sh
  flatpak install --user ./gchat-<版本>-x86_64.flatpak
  flatpak run io.github.fanenr.gchat
  ```

## 构建与运行

依赖项：Meson、Ninja、Blueprint Compiler、GLib 2.76+、GTK 4.14+、libadwaita 1.5+、libsoup 3、JSON-GLib 1.6+、SQLite 3.37+、md4c、GtkSourceView 5、gettext。

在 macOS 上安装依赖：

```sh
brew install meson ninja blueprint-compiler gtk4 libadwaita libsoup json-glib sqlite md4c gtksourceview5 gettext
export PKG_CONFIG_PATH="$(brew --prefix sqlite)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
```

配置、编译并运行：

```sh
meson setup build && meson compile -C build
./build/gchat
```

运行测试：`meson test -C build --print-errorlogs`（无桌面环境加 `xvfb-run -a`）。macOS DMG、Linux AppImage 与 Flatpak 打包见[实现细节](docs/DETAILS.zh-CN.md#打包)。

## 快捷键

| macOS | Linux | 操作 |
| --- | --- | --- |
| `Cmd+N` | `Ctrl+N` | 新建会话 |
| `Cmd+L` | `Ctrl+L` | 聚焦输入框 |
| `Cmd+F` | `Ctrl+F` | 聚焦搜索 |
| `Cmd+,` | `Ctrl+,` | 打开设置 |
| `Cmd+.` | `Ctrl+.` | 停止生成或压缩 |
| `Cmd+Shift+M` | `Ctrl+Shift+M` | 切换模型 |
| `Cmd+Shift+T` | `Ctrl+Shift+T` | 切换推理级别 |
| `Cmd+W` | `Ctrl+W` | 关闭窗口 |
| `Cmd+Q` | `Ctrl+Q` | 退出 `gchat` |
| `Enter` | `Enter` | 发送消息 |
| `Shift+Enter` | `Shift+Enter` | 换行 |
| `Esc` | `Esc` | 取消编辑或清空搜索 |

在 macOS 上，输入框还支持 Emacs 风格光标移动（`Ctrl+F/B`、`Ctrl+P/N`、`Ctrl+A/E`）与剪切/粘回（`Ctrl+K`、`Ctrl+Y`）。

## 数据与隐私

- **会话与附件**：保存在 `~/.local/share/gchat/`。备份时先退出 `gchat`，再同时复制 `session.db` 与 `attachments/`。
- **API 密钥与设置**：保存在 `~/.config/gchat/config.json`。环境变量 `DEEPSEEK_API_KEY` 只覆盖内置 DeepSeek 服务的密钥。
- **服务商数据范围**：切换模型后，下次请求向新服务商发送系统提示词、摘要、未压缩正文与图片（此前的推理内容、工具调用与引用仅留本地）。独立的标题或压缩任务会将首轮文本，或早期历史、图片与已有摘要发送给所选模型。
- **可选网络请求**：「分享用户元信息」（默认关闭）仅随 DeepSeek 官方接口的新消息发送本地日期、星期、平台和界面语言，不含位置；「自动检查更新」（默认开启）每日静默请求 GitHub Releases，不发送 API 密钥。

## 文档

- [存储](docs/STORAGE.zh-CN.md)：文件路径、配置项与 SQLite 表结构。
- [实现细节](docs/DETAILS.zh-CN.md)：代码结构、核心机制、打包方式与已知限制。
- [编码风格](docs/CODING-STYLE.zh-CN.md)：C 代码格式与复核规范。
