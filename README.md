# gchat

**English** | [简体中文](README.zh-CN.md)

`gchat` is a native DeepSeek desktop client written in C with GTK4 and libadwaita.

## Features

- **Chat**: Choose `deepseek-flash` or `deepseek-v4-pro` and a reasoning level (`none`, `low`, `high`, or `max`).
- **Web search and images**: With `deepseek-flash`, search the web, search by image, inspect citations and image search results, and attach multiple images from files or the clipboard.
- **Proxy**: In **Settings → General → Network proxy**, choose **Disabled**, **System** (default), or **Manual** (HTTP or SOCKS5 without authentication). **Test connection** checks DeepSeek without sending your API key. Click **Apply** to use the settings for new requests. macOS supports system PAC scripts, both inline and by URL. Linux support depends on the desktop proxy resolver.
- **Reading**: Native GTK widgets display Markdown, tables, and syntax-highlighted code. By default, **Load image** shows the image description, if available. Click it to download the remote image. Enable automatic loading in **Settings → General**. Click loaded images or attachments to open a larger preview with copy, save, and arrow-key navigation.
- **Sessions**: Each session has its own draft and title. Search, pin, rename inline (double-click the title or use the context menu), duplicate, or delete sessions in the sidebar. Use the header navigator to search your questions, jump to a message, or return to the latest reply.
- **Editing and forking**: Edit and resend a question or regenerate the last reply. To keep the original session intact, fork a new session from any message.
- **Context**: Set a default or per-session system prompt. Summarize earlier messages manually or automatically without deleting the originals or attachments. See [Context management](docs/DETAILS.md#context-management).
- **Usage**: Inspect token counts per reply and totals per session. **Settings → Usage** shows statistics by time range and model, along with your account balance.
- **Appearance and language**: Follow the system theme or choose light or dark. Set separate fonts and sizes for prose and code. Restart after switching between English and Simplified Chinese.
- **Updates**: Checks GitHub Releases for newer versions automatically on startup (configurable in **Settings → Other → About**) and lets you open the release page when a new version is available.

## Download

Prebuilt packages (macOS DMG, Linux AppImage, and Linux Flatpak) are published on [GitHub Releases](https://github.com/fanenr/gchat/releases/latest) along with `SHA256SUMS.txt`.

- **macOS (`.dmg`)**: Drag `gchat.app` to `/Applications`. Releases without a Developer ID signature trigger macOS Gatekeeper after downloading from a browser; clear the quarantine attribute with:

  ```sh
  xattr -dr com.apple.quarantine /Applications/gchat.app
  ```

- **Linux AppImage (`.AppImage`)**: Mark the file executable (`chmod +x`) and run it. Without FUSE, pass `--appimage-extract-and-run`.
- **Linux Flatpak (`.flatpak`)**: Install and run with:

  ```sh
  flatpak install --user ./gchat-<version>-x86_64.flatpak
  flatpak run io.github.fanenr.gchat
  ```

## Build and run

Dependencies:

- Meson, Ninja, and Blueprint Compiler
- GLib 2.76 or later
- GTK 4.14 or later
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

To try a dependency patch without creating a DMG, use the same tools and cache:

```sh
meson compile -C build macos-arm64-dev
./build/macos-arm64-dev/gchat
```

This leaves `build/gchat` unchanged. Run the `macos-arm64-dev` target again after editing a patch. If you have no Meson build directory yet, `python3 packaging/macos/dmg.py --dev` builds the same debug executable directly.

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

To install a standalone `.flatpak` bundle, run:

```sh
flatpak install --user ./gchat-<version>-x86_64.flatpak
flatpak run io.github.fanenr.gchat
```

The bundle uses the GNOME runtime from Flathub and shares [Storage](docs/STORAGE.md) paths with native builds.

**Known issue:** If the GNOME runtime lacks the [GTK selection fix](docs/DETAILS.md#flatpak), some text may remain highlighted after you clear a multiline selection. The AppImage includes the fix.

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
version=$(sed -n "s/^project('gchat',.*version: '\([^']*\)'.*/\1/p" meson.build)
flatpak build-bundle \
  --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
  build-flatpak/repo "build-flatpak/gchat-${version}-$(flatpak --default-arch).flatpak" \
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
| `Cmd+Shift+M` | `Ctrl+Shift+M` | Switch model |
| `Cmd+Shift+T` | `Ctrl+Shift+T` | Switch reasoning level |
| `Cmd+W` | `Ctrl+W` | Close window |
| `Cmd+Q` | `Ctrl+Q` | Quit `gchat` |
| `Enter` | `Enter` | Send message |
| `Shift+Enter` | `Shift+Enter` | Insert newline |
| `Esc` | `Esc` | Cancel edit or clear search |

On macOS, the message input also supports Emacs-style cursor keys (`Ctrl+F/B`, `Ctrl+P/N`, `Ctrl+A/E`) and kill/yank (`Ctrl+K`, `Ctrl+Y`) with an internal kill buffer.

## Data and privacy

Sessions and attachments live in `~/.local/share/gchat/`. To back them up, quit `gchat` and copy `session.db` and `attachments/` together.

The API key and preferences live separately in `~/.config/gchat/config.json`. You can also set `DEEPSEEK_API_KEY` to override the saved key.

**Share user metadata** is off by default. When enabled, `gchat` sends the local date, weekday, app platform, and interface language with new messages. It does not send your location.

**Check for updates automatically** is on by default. When at least 24 hours have passed since the last successful check (including `404` when no release exists), `gchat` queries the GitHub Releases API on startup without sending your DeepSeek API key. Failed automatic checks stay silent.

## Tests

```sh
meson test -C build --print-errorlogs
```

In a headless environment, run `xvfb-run -a meson test -C build`.

## More

- [Storage](docs/STORAGE.md): file paths, backups, settings, and database schema.
- [Details](docs/DETAILS.md): code structure, core mechanisms, packaging, and known limits.
