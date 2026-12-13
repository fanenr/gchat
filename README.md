# gchat

**English** | [简体中文](README.zh-CN.md)

`gchat` is a native DeepSeek desktop client written in C with GTK4 and libadwaita.

## Features

- **Models and reasoning**: Supports `deepseek-flash` and `deepseek-v4-pro`, four reasoning levels (`none`, `low`, `high`, `max`), and collapsible reasoning blocks.
- **Web search and images**: On `deepseek-flash`, supports optional web search with source citations and multi-image input from files or the clipboard.
- **Native Markdown**: Renders headings, lists, blockquotes, tables, syntax-highlighted code blocks, and HTTPS images as GTK widgets without a WebView.
- **Sessions**: Search, pin, rename, duplicate, and delete sessions. Copy, edit and resend, regenerate, or fork messages into a new session. Supports automatic titles and per-session drafts.
- **Context management**: Set a default or per-session system prompt, and compress older history into a summary manually or automatically without deleting original messages (see [Details](docs/DETAILS.md#context-management)).
- **Usage statistics**: Inspect per-reply token breakdowns (input, cache hit/miss, output, and reasoning), cumulative per-session totals in **Conversation context**, and global statistics by time range and model in **Settings → Usage**, plus live DeepSeek account balance lookup.
- **User metadata**: Optionally send the local date, weekday, app platform, and interface language to DeepSeek. This option is off by default and excludes location.
- **Message navigation**: Open the numbered list in the header to search your messages, jump to an earlier turn, or return to the latest message.
- **Appearance and language**: Choose system, light, or dark theme, plus separate fonts and sizes for prose and code blocks. Supports English and Simplified Chinese; restart `gchat` after changing the language.

## Build and run

Dependencies:

- Meson, Ninja, and Blueprint Compiler
- GLib 2.66 or later
- GTK 4.12 or later
- libadwaita 1.5 or later
- libsoup 3
- JSON-GLib 1.6 or later
- SQLite 3.37 or later
- md4c
- GtkSourceView 5
- gettext

1. Install the dependencies. On macOS, run:

   ```sh
   brew install meson ninja blueprint-compiler gtk4 libadwaita libsoup json-glib sqlite md4c gtksourceview5 gettext
   export PKG_CONFIG_PATH="$(brew --prefix sqlite)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
   ```

2. Configure and build:

   ```sh
   meson setup build && meson compile -C build
   ```

3. Start `gchat`:

   ```sh
   ./build/gchat
   ```

### Native package dependencies

The DMG and AppImage builders share a [source manifest](packaging/deps/manifest.py), [build options](packaging/deps/options.py) and SHA256-verified archives in `.cache/deps/downloads/`. Each builder fetches sources automatically and compiles its own runtime. Run `python3 packaging/deps/check.py --target shared` to check shared versions. See [Details](docs/DETAILS.md#native-dependencies) for prefetching and build caches.

### Apple Silicon DMG

On an Apple Silicon Mac with Xcode Command Line Tools and Python 3.9 or later, install the build-time tools and run:

```sh
brew install meson ninja cmake pkgconf blueprint-compiler gettext
python3 packaging/macos/dmg.py
```

If you already configured a Meson build directory, you can also run `meson compile -C build macos-arm64`.

The script builds an isolated macOS 13.0+ runtime in `.cache/macos/`, compiles and tests `gchat`, and writes `build/gchat-<version>-arm64.dmg` (no Homebrew required on the target Mac; see [Details](docs/DETAILS.md#macos-app-bundle)).

By default, the build applies an ad-hoc signature. To sign and notarize with a Developer ID Application certificate and a `notarytool` keychain profile, run:

```sh
GCHAT_CODESIGN_IDENTITY='Developer ID Application: Example (TEAMID)' \
GCHAT_NOTARY_PROFILE='gchat' python3 packaging/macos/dmg.py
```

### Linux AppImage

The x86_64 AppImage bundles the desktop libraries. It needs a glibc-based Linux desktop with glibc 2.34 or newer, system fonts, CA certificates and graphics drivers. You do not need Pixi to run it. Without FUSE, pass `--appimage-extract-and-run`.

To build on x86_64 Linux, install [Pixi](https://pixi.sh/) and [appimagetool](https://github.com/AppImage/appimagetool/releases) on `PATH`. Use a checkout without spaces in its path. On Fedora, install the host tools and build in a graphical session:

```sh
sudo dnf install meson ninja-build cmake make pkgconf-pkg-config blueprint-compiler \
  gettext python3 perl-core bison flex gperf nasm patch patchelf binutils curl \
  tar gzip bzip2 xz util-linux libdrm-devel libglvnd-devel shared-mime-info \
  libxslt gawk
python3 packaging/linux/appimage.py
./build-appimage/gchat-*-x86_64.AppImage
```

The first build downloads and compiles the runtime libraries from verified sources. Later builds reuse `.cache/appimage/`. The script runs the tests before packaging; use `xvfb-run -a python3 packaging/linux/appimage.py` when headless. See [Details](docs/DETAILS.md#appimage) for cache and tool settings.

### Linux Flatpak

To install a standalone `.flatpak` bundle for your architecture, run:

```sh
flatpak install --user ./gchat-x86_64.flatpak
flatpak run io.github.fanenr.gchat
```

The bundle uses the GNOME runtime from Flathub and shares [Storage](docs/STORAGE.md) paths with native builds.

To build a `.flatpak` bundle from source, run:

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
flatpak build-bundle \
  --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
  build-flatpak/repo "build-flatpak/gchat-$(flatpak --default-arch).flatpak" \
  io.github.fanenr.gchat stable
```

## Shortcuts

| macOS | Linux | Action |
| --- | --- | --- |
| `Cmd+N` | `Ctrl+N` | New session |
| `Cmd+L` | `Ctrl+L` | Focus input box |
| `Cmd+F` | `Ctrl+F` | Focus search |
| `Cmd+,` | `Ctrl+,` | Open settings |
| `Cmd+.` | `Ctrl+.` | Stop generation or compression |
| `Cmd+W` | `Ctrl+W` | Close window |
| `Cmd+Q` | `Ctrl+Q` | Quit `gchat` |
| `Enter` | `Enter` | Send message |
| `Shift+Enter` | `Shift+Enter` | Insert newline |
| `Esc` | `Esc` | Cancel edit or clear search |

On macOS, the message input also supports Emacs-style cursor keys (`Ctrl+F/B`, `Ctrl+P/N`, `Ctrl+A/E`) and kill/yank (`Ctrl+K`, `Ctrl+Y`) with an internal kill buffer.

## Data

- Sessions and attachments live in `~/.local/share/gchat/`; configuration lives in `~/.config/gchat/config.json`.
- If `DEEPSEEK_API_KEY` is set, it overrides the stored API key. For permissions, backups, and schema details, see [Storage](docs/STORAGE.md).

## Tests

```sh
meson test -C build --print-errorlogs
```

In a headless environment, run `xvfb-run -a meson test -C build`.

## More

- [Storage](docs/STORAGE.md): file paths, backups, database schema, and migrations.
- [Details](docs/DETAILS.md): code structure, core mechanisms, packaging, and known limits.
