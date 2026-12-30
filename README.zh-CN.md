# gchat

[English](README.md) | **简体中文**

`gchat` 是使用 C、GTK4 和 libadwaita 编写的 DeepSeek 原生桌面客户端。

## 功能

- **对话**：使用 `deepseek-flash` 或 `deepseek-v4-pro`，选择推理级别（`none`、`low`、`high`、`max`）。
- **联网与图片**：在 `deepseek-flash` 下，可以联网搜索、以图搜图、查看引用来源和搜图结果，也可以从文件或剪贴板添加多张图片。
- **代理**：在「设置 → 常规 → 网络代理」选择「禁用」「系统」（默认）或「手动」（无需认证的 HTTP 或 SOCKS5）。「测试连接」访问 DeepSeek，不发送 API 密钥。点击「应用」后，新请求使用新设置。macOS 支持系统配置的内联和 URL 形式的 PAC 脚本。Linux 的支持取决于桌面代理解析器。
- **阅读**：原生 GTK 控件显示 Markdown、表格和带语法高亮的代码块。远程图片默认点击「加载图片」后才下载。图片有说明时，按钮会显示说明。可在「设置 → 常规」中开启自动加载。点击已加载的图片或附件可查看大图预览，支持复制、保存以及多图切换。
- **会话**：每个会话有独立的草稿和标题。侧栏可搜索、置顶、行内重命名（双击标题或通过右键菜单）、复制或删除会话。标题栏的消息导航可搜索提问、跳到历史消息或返回最新消息。
- **编辑与分叉**：编辑问题后重新发送，或重新生成上一条回复。要保留原会话，可以从任意消息分叉出新会话。
- **上下文**：设置默认或单个会话的系统提示词。手动或自动将早期消息压缩成摘要，保留原文和附件。详见[上下文管理](docs/DETAILS.zh-CN.md#上下文管理)。
- **用量**：查看单条回复的 token 明细和会话累计用量。「设置 → 用量」提供按时间和模型汇总的统计及账户余额。
- **外观与语言**：主题可跟随系统，也可选择浅色或深色。正文与代码块可分别设置字体和字号。界面支持英语和简体中文，切换语言后需重启。
- **更新**：启动时自动检查 GitHub Releases 是否有新版本（可在「设置 → 其他 → 关于」中开关），发现新版本后可跳转到发布页。

## 下载

预编译安装包（macOS DMG、Linux AppImage 与 Linux Flatpak）及 `SHA256SUMS.txt` 发布在 [GitHub Releases](https://github.com/fanenr/gchat/releases/latest)。

- **macOS（`.dmg`）**：将 `gchat.app` 拖入 `/Applications`。未使用 Developer ID 签名的发布包在浏览器下载后会触发 macOS Gatekeeper 拦截，运行以下命令清除隔离属性：

  ```sh
  xattr -dr com.apple.quarantine /Applications/gchat.app
  ```

- **Linux AppImage（`.AppImage`）**：赋予执行权限（`chmod +x`）后运行。没有 FUSE 时可加 `--appimage-extract-and-run`。
- **Linux Flatpak（`.flatpak`）**：安装并运行：

  ```sh
  flatpak install --user ./gchat-<版本>-x86_64.flatpak
  flatpak run io.github.fanenr.gchat
  ```

## 构建与运行

依赖项：

- Meson、Ninja 和 Blueprint Compiler
- GLib 2.76 或更高版本
- GTK 4.14 或更高版本
- libadwaita 1.5 或更高版本
- libsoup 3
- JSON-GLib 1.6 或更高版本
- SQLite 3.37 或更高版本
- md4c
- GtkSourceView 5
- gettext

1. 安装依赖。在 macOS 上运行：

   ```sh
   brew install meson ninja blueprint-compiler gtk4 libadwaita libsoup json-glib sqlite md4c gtksourceview5 gettext
   export PKG_CONFIG_PATH="$(brew --prefix sqlite)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
   ```

2. 配置并编译：

   ```sh
   meson setup build && meson compile -C build
   ```

3. 启动 `gchat`：

   ```sh
   ./build/gchat
   ```

### 原生安装包依赖

DMG 和 AppImage 共用[源码清单](packaging/deps/manifest.py)、[编译选项](packaging/deps/options.py)和通过 SHA256 校验的归档缓存（`.cache/deps/downloads/`）。两个打包入口自动下载源码，分别编译运行库。运行 `python3 packaging/deps/check.py --target shared` 检查共享版本。预下载与构建缓存见[实现细节](docs/DETAILS.zh-CN.md#原生安装包依赖)。

### Apple Silicon DMG

在装有 Xcode Command Line Tools 和 Python 3.9 或更高版本的 Apple Silicon Mac 上，安装构建期工具并运行：

```sh
brew install meson ninja cmake pkgconf blueprint-compiler gettext
python3 packaging/macos/dmg.py
```

如果已配置 Meson 构建目录，也可以运行 `meson compile -C build macos-arm64`。

调试依赖补丁时，可以复用同一套工具和缓存，跳过 DMG 打包：

```sh
meson compile -C build macos-arm64-dev
./build/macos-arm64-dev/gchat
```

这不会替换 `build/gchat`。修改补丁后重新运行 `macos-arm64-dev` 目标即可。没有配置 Meson 构建目录时，也可以用 `python3 packaging/macos/dmg.py --dev` 直接构建同一个调试版程序。

脚本在 `.cache/macos/` 中从带校验和的源码构建面向 macOS 13.0+ 的隔离运行时，编译测试 `gchat` 并生成 `build/gchat-<版本>-arm64.dmg`（目标 Mac 无需安装 Homebrew；详见[实现细节](docs/DETAILS.zh-CN.md#macos-应用包)）。

默认使用临时签名。使用 Developer ID Application 证书和 `notarytool` 钥匙串配置签名并公证时，运行：

```sh
GCHAT_CODESIGN_IDENTITY='Developer ID Application: Example (TEAMID)' \
GCHAT_NOTARY_PROFILE='gchat' python3 packaging/macos/dmg.py
```

### Linux AppImage

x86_64 AppImage 已包含桌面运行库。运行时需要使用 glibc 2.34 或更高版本的 Linux 桌面系统，以及系统字体、CA 证书和显卡驱动，无须安装 Pixi。没有 FUSE 时，可加 `--appimage-extract-and-run` 启动。

在 x86_64 Linux 上构建时，请将 [Pixi](https://pixi.sh/) 和 [appimagetool](https://github.com/AppImage/appimagetool/releases) 加入 `PATH`，并使用路径不含空格的源码目录。在 Fedora 上安装宿主工具后，在图形会话中运行：

```sh
sudo dnf install meson ninja-build cmake make pkgconf-pkg-config blueprint-compiler \
  gettext python3 perl-core bison flex gperf nasm patch patchelf binutils curl \
  tar gzip bzip2 xz util-linux libdrm-devel libglvnd-devel shared-mime-info \
  libxslt gawk
python3 packaging/linux/appimage.py
./build-appimage/gchat-*-x86_64.AppImage
```

首次构建下载并校验源码，编译运行库。后续构建复用 `.cache/appimage/`。脚本在打包前运行测试，无图形会话时可用 `xvfb-run -a python3 packaging/linux/appimage.py`。缓存与工具设置见[实现细节](docs/DETAILS.zh-CN.md#appimage)。

### Linux Flatpak

安装独立 `.flatpak` 安装包时，运行：

```sh
flatpak install --user ./gchat-<版本>-x86_64.flatpak
flatpak run io.github.fanenr.gchat
```

安装包使用 Flathub 的 GNOME 运行时，并与原生构建共用[存储](docs/STORAGE.zh-CN.md)路径。

**已知问题：** 如果 GNOME 运行时尚未包含 [GTK 选区修复](docs/DETAILS.zh-CN.md#flatpak)，取消多行文本选区后可能残留高亮。AppImage 已包含修复。

从源码构建 `.flatpak` 安装包时，运行：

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

在 macOS 上，消息输入框还支持 Emacs 风格光标移动（`Ctrl+F/B`、`Ctrl+P/N`、`Ctrl+A/E`）和基于内部缓冲区的剪切与粘回（`Ctrl+K`、`Ctrl+Y`）。

## 数据与隐私

会话和附件保存在 `~/.local/share/gchat/`。备份时先退出 `gchat`，再一起复制 `session.db` 和 `attachments/`。

API 密钥和偏好设置单独保存在 `~/.config/gchat/config.json`。也可以通过环境变量 `DEEPSEEK_API_KEY` 提供密钥，环境变量优先。

「分享用户元信息」默认关闭。开启后，`gchat` 随新消息发送本地日期、星期、应用平台和界面语言，不发送位置。

「自动检查更新」默认开启。距上次成功检查（含无可用发布时的 `404` 响应）满 24 小时后，`gchat` 会在启动时请求 GitHub Releases API，不发送 DeepSeek API 密钥。自动检查失败时保持静默。

## 测试

```sh
meson test -C build --print-errorlogs
```

在无桌面环境中，可以运行 `xvfb-run -a meson test -C build`。

## 更多

- [存储](docs/STORAGE.zh-CN.md)：文件路径、备份、配置项与数据库结构。
- [实现细节](docs/DETAILS.zh-CN.md)：代码结构、核心机制、打包方式与已知限制。
