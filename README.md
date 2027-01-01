# gchat

**English** | [简体中文](README.zh-CN.md)

`gchat` is a native desktop client for DeepSeek and OpenAI-compatible Chat Completions APIs, written in C with GTK4 and libadwaita.

## Features

- **Chat**: Switch between built-in DeepSeek and custom OpenAI-compatible models, with configurable per-model reasoning levels (`none`, `low`, `medium`, `high`, `xhigh`, `max`).
- **Web search and images**: Web search, image search, and citations with `deepseek-flash`; multi-image input (files or clipboard) on vision-enabled models.
- **Reading**: Native GTK Markdown rendering with tables, syntax-highlighted code, on-demand remote image loading, and a full-window image viewer.
- **Sessions**: Per-session drafts, search, pinning, inline rename, duplicate, delete, edit-and-resend, reply regeneration, forking, and message navigation.
- **Context**: Default and per-session system prompts, manual or automatic summarization keeping originals locally, and separate model/reasoning settings for titles and compression.
- **Usage**: Per-reply token details, session totals, statistics by time range and model, and DeepSeek account balance.
- **Network and appearance**: Disabled, system, or manual HTTP/SOCKS5 proxy; system, light, or dark theme; custom prose and code fonts; English and Simplified Chinese UI; automatic update checks via GitHub Releases.

## Providers

Configure the DeepSeek key under **Settings → General**, or add OpenAI-compatible endpoints under **Settings → Models** using a base URL without `/chat/completions` (for example, `https://api.openai.com/v1` or `http://localhost:11434/v1`). Fetch models automatically or enter IDs manually, then set optional display names, image input, context windows (in K, 1K = 1,000 tokens; `0` if unknown), and supported reasoning levels. Title generation and context compression can each use a separate model and reasoning level.

## Download

Prebuilt packages (macOS DMG, Linux AppImage, Linux Flatpak) and `SHA256SUMS.txt` are available on [GitHub Releases](https://github.com/fanenr/gchat/releases/latest).

- **macOS (`.dmg`)**: Drag `gchat.app` into `/Applications`. For builds without a Developer ID signature, clear Gatekeeper quarantine after downloading:

  ```sh
  xattr -dr com.apple.quarantine /Applications/gchat.app
  ```

- **Linux AppImage (`.AppImage`)**: Run `chmod +x` and launch (pass `--appimage-extract-and-run` without FUSE).
- **Linux Flatpak (`.flatpak`)**:

  ```sh
  flatpak install --user ./gchat-<version>-x86_64.flatpak
  flatpak run io.github.fanenr.gchat
  ```

## Build and run

Dependencies: Meson, Ninja, Blueprint Compiler, GLib 2.76+, GTK 4.14+, libadwaita 1.5+, libsoup 3, JSON-GLib 1.6+, SQLite 3.37+, md4c, GtkSourceView 5, and gettext.

On macOS:

```sh
brew install meson ninja blueprint-compiler gtk4 libadwaita libsoup json-glib sqlite md4c gtksourceview5 gettext
export PKG_CONFIG_PATH="$(brew --prefix sqlite)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
```

Configure, build, and run:

```sh
meson setup build && meson compile -C build
./build/gchat
```

Run tests with `meson test -C build --print-errorlogs` (use `xvfb-run -a` when headless). For macOS DMG, Linux AppImage, and Flatpak packaging, see [Details](docs/DETAILS.md#packaging).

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

On macOS, the input box also supports Emacs cursor movement (`Ctrl+F/B`, `Ctrl+P/N`, `Ctrl+A/E`) and kill/yank (`Ctrl+K`, `Ctrl+Y`).

## Data and privacy

- **Sessions and attachments**: Stored in `~/.local/share/gchat/`. Quit `gchat` before backing up `session.db` and `attachments/` together.
- **API keys and preferences**: Stored in `~/.config/gchat/config.json`. `DEEPSEEK_API_KEY` overrides only the built-in DeepSeek key.
- **Provider data flow**: Switching models sends the system prompt, summary, unsummarized text, and images to the new provider (earlier reasoning, tool calls, and citations stay local). Separate title or compression tasks send first-turn text, or older history, images, and prior summaries, to their configured model.
- **Optional network requests**: **Share user metadata** (off by default) sends local date, weekday, platform, and UI language (no location) to DeepSeek. **Check for updates automatically** (on by default) queries GitHub Releases daily without sending your API key.

## Documentation

- [Storage](docs/STORAGE.md): file paths, configuration keys, and SQLite schema.
- [Details](docs/DETAILS.md): architecture, core mechanisms, packaging, and known limits.
- [Coding style](docs/CODING-STYLE.md): C formatting and review rules.
