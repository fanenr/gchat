# gchat details

**English** | [简体中文](DETAILS.zh-CN.md)

This document summarizes the architecture, core contracts, packaging entry points, and known limits of `gchat`. See [Storage](STORAGE.md) for file paths, settings, and the database schema.

## Code structure

| Path | Responsibility |
| --- | --- |
| `meson.build` | Project version, build targets, and dependencies |
| `main.c`, `app.c`, `app-private.h` | Process entry, main window, sidebar, search, input box, and quit flow |
| `chat-view.c` | Message bubbles, citations, usage popovers, windowed rendering, and navigation |
| `selection.c` | Auto-follow scrolling, blank-area selection, and input box sizing |
| `image-decode.c`, `image-cache.c`, `image-private.h` | Bounded image decoding, LRU caches, file/clipboard import, and previews |
| `net.c` | HTTP/SSE streaming, worker-thread request encoding, context estimation, and compression |
| `provider.c`, `provider-settings.c` | Provider catalog, endpoint validation, credential binding, model discovery, and task selection |
| `proxy.c`, `proxy-private.h` | `SoupSession` management, proxy modes, macOS CFNetwork PAC evaluation, and connection test |
| `settings.c` | Settings dialog, API key/prompt editors, theme/font CSS, and usage/balance view |
| `update.c` | GitHub Releases update check, version comparison, and throttling |
| `md.h`, `md-private.h`, `md-widgets.c`, `md-view.c`, `md-stream.c` | `md4c` Markdown renderer, code cards, tables, remote images, and incremental streaming |
| `store.c`, `store.h` | `Message` ownership, SQLite schema/persistence, process lock, and config cache |
| `i18n.c`, `i18n.h` | Locale matching, `gettext` setup, and bundled library translation domains |
| `macos-bundle.c`, `macos-bundle.h` | macOS `.app` environment (`XDG_DATA_DIRS`, `GIO_MODULE_DIR`, TLS trust store) |
| `ui/`, `po/` | Blueprint UI, CSS, `GResource` manifest, and `gettext` translation catalogs |
| `packaging/` | macOS DMG, Linux AppImage, Flatpak manifest, desktop metadata, and dependency scripts |
| `tests/` | Regression suites for app, storage, Markdown, translations, deps, and AppImage |

## Core mechanisms

### Networking, streaming, and proxy

- **Request lifecycle**: `net.c` tracks a single active phase (idle, encoding, compressing, or streaming), each guarded by a fresh `GCancellable`. Sidebar search and image import use independent cancellation tokens. On window close, `gchat` cancels in-flight requests, keeps any partial reply, and saves before exiting (save failure keeps the window open).
- **Request assembly and persistence**: Requests send the effective system prompt, summary, unsummarized history, and current question in order; unsent drafts and saved reasoning stay local. User messages and new summaries commit to SQLite before sending. Regeneration replaces the previous reply only after output arrives. Requests with images encode a message snapshot on a `GTask` worker.
- **SSE streaming**: `libsoup3` parses Chat Completions `data:` JSON events until `[DONE]`. Output-limit truncation (`finish_reason = "length"`), errors, and user cancellation preserve partial output; errors with no output offer retry.
- **Provider routing**: Built-in DeepSeek defaults to `https://api.deepseek.com` and accepts an optional custom base URL (used for chat, balance checks, and proxy tests). All base URLs require HTTPS except on loopback; requests bind a single provider's credentials and disable redirects. Model discovery calls `GET /models`, and custom chat requests omit DeepSeek extensions while accepting `reasoning_content` or `reasoning`. Changing the global model advances each session's `extension_start` past existing messages without deleting local data.
- **Reasoning levels**: Custom endpoints send `reasoning_effort` (or `reasoning.effort` on `openrouter.ai`); Off explicitly sends `none`. Chat uses the saved preference or falls back to the built-in default or lowest configured level without overwriting it. Titles and compression use their own preferences (single-level models are fixed); when unset or unsupported, separate DeepSeek requests disable thinking and custom requests omit the parameter.
- **Titles**: When `deepseek-flash` serves both chat and titles with no title reasoning override, it uses native title generation. Otherwise, a separate non-streaming request sends up to 1,000 characters from each side of the first turn; late results are discarded if the title changes or the in-memory first-turn revision advances (surviving message eviction).
- **Optional API features**: DeepSeek's `latest_reminder` attaches local date, weekday, platform, and UI language (no location) when enabled; `deepseek-flash` supports server-side web/image search (`server_tool_calls` replay and citations). `update.c` checks GitHub Releases silently at most once per 24 hours without sending the API key and rejects non-HTTPS redirects.
- **Proxy routing**: `proxy.c` creates `SoupSession` instances per applied configuration (`disabled`, `system`, or `manual` HTTP/SOCKS5 without direct fallback); active requests keep their existing session. macOS evaluates inline and URL-based system PAC scripts via CFNetwork on a worker (GIO provides scheme, host, and port without path); Linux uses the default GIO resolver.

### Context management and usage

- **System prompt**: Sessions inherit the default prompt, provide a custom prompt, or omit it; a nonempty prompt is always the first `system` message.
- **Estimation and compression**: Input estimation counts the prompt, summary, active history, draft, and 1,024 tokens per image, calibrated from the session/model's latest `usage.prompt_tokens`. The progress ring tracks the compression threshold, capped at 80% of a configured context window. Compression runs non-streaming on the selected model, batching older messages at message boundaries when its context window is known and committing only the final summary.
- **Summary boundaries**: `summary_until` counts messages replaced in requests; `summary_position` places the **Context compressed** marker. Messages before the marker are read-only (copy and fork only). Forks inherit a summary only when they contain all covered messages.
- **Usage and balance**: DeepSeek chat requests and opted-in custom providers set `stream_options.include_usage`. Assistant messages store per-reply snapshots; `usage_events` tracks independent per-request stats (`chat`, `title`, `summary`) for session totals and **Settings → Usage**, alongside DeepSeek's `GET /user/balance`.

### Markdown and media

- **Rendering and streaming**: `md4c` parses CommonMark and GFM into `GtkTextView` prose, `GtkGrid` tables, and `GtkSourceView` code cards. Streaming advances on the GTK frame clock at UTF-8 boundaries, updating only the trailing block and reusing compatible widgets.
- **Remote images and links**: HTTPS images outside tables load on demand unless auto-load is enabled; requests omit the API key and disallow redirects. External links allow only `http`, `https`, and `mailto`.
- **Local attachments and viewer**: Models with image input enabled accept PNG, JPEG, and GIF (plus WebP with a `gdk-pixbuf` loader). Imports save originals by UUID, decode thumbnails on workers into bounded LRU caches, and load higher-resolution previews (up to 2,048 px on the long side) on demand in the full-window viewer.

| Scope | Limits |
| --- | --- |
| Remote image | 20 s timeout, 8 MiB max, 16 MP max, displayed within 320 × 240 logical px |
| Single uploaded image | 8 MiB max, 8,192 px per side (4,096 px at ≥ 15 images), 16 MP max |
| Single request payload | 600 images max, 48 MiB body max including Base64 image history |

### Sessions, drafts, and localization

- **Windowed loading**: Startup loads metadata for all sessions and messages only for the active session. Up to four inactive sessions stay loaded in memory; long sessions show the latest 30 messages first and load earlier turns on demand.
- **Drafts and search**: Normal and edit drafts use separate text buffers per session. Autosave debounces at 750 ms; switching sessions, sending, closing, or quitting saves immediately. Sidebar search matches titles and loaded messages in memory while querying unloaded messages on a background read-only SQLite connection.
- **Localization**: `i18n.c` maps `zh_CN`, `zh_SG`, `zh-Hans`, and `zh` to Simplified Chinese and falls back to English for other locales. Refresh catalogs after UI string changes with:

  ```sh
  meson compile -C build gchat-update-po
  ```

## Packaging

### Shared native dependencies

DMG and AppImage share `packaging/deps/manifest.py` (versions and SHA256 checksums), `packaging/deps/options.py` (common build options), `packaging/deps/graph.py` (dependency graph for incremental per-package caching), and `.cache/deps/downloads/`. Upstream patches live under `packaging/deps/patches/<package>/` and apply in filename order; see each patch header for details. Both builds enable LTO on core libraries.

- Check dependency versions: `python3 packaging/deps/check.py --target shared` (use `all`, `--update`, `--dry-run`, `--include-mainline`, or `--include-runtime` as needed; commit-pinned snapshots report `PINNED`).
- Prefetch source archives without building: `python3 packaging/deps dmg` or `python3 packaging/deps appimage`.

### macOS DMG

On Apple Silicon, both targets reuse the patched libraries in `.cache/macos/`. Install the build tools with `brew install meson ninja cmake pkgconf blueprint-compiler gettext`.

- **Package** (macOS 13.0+): `meson compile -C build macos-arm64` creates `build/gchat-<version>-arm64.dmg`.
- **Test a patch**: build and run a debug `gchat` without creating a DMG. The libraries stay optimized.

```sh
meson compile -C build macos-arm64-dev
./build/macos-arm64-dev/gchat
```

Signing is ad hoc by default. For Developer ID signing, set `GCHAT_CODESIGN_IDENTITY`. For notarization, also set `GCHAT_NOTARY_PROFILE`.

### Linux AppImage

On x86_64 Linux, [Pixi](https://pixi.sh/) builds the patched libraries in `.cache/appimage/`. Use a checkout path without whitespace.

- **Package** (glibc 2.34+): install [appimagetool](https://github.com/AppImage/appimagetool/releases) and run `meson compile -C build linux-appimage`. Prefix with `xvfb-run -a` when headless.
- **Test a patch**: rebuild the affected libraries and a debug `gchat` without packaging. The libraries stay optimized.

```sh
meson compile -C build linux-appimage-dev
./build/linux-appimage-dev/run     # add --gdb to debug
```

### Flatpak

The [manifest](../packaging/flatpak/io.github.fanenr.gchat.yml) builds `md4c` and `gchat` with the GNOME SDK. Flatpak shares data and settings with native builds. It uses the runtime’s GTK, not the AppImage patches.

Install Builder once, then build `build-flatpak/gchat-<version>-<arch>.flatpak`:

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.flatpak.Builder
meson compile -C build linux-flatpak
```

## Tests

- Run offline regression suites: `meson test -C build --print-errorlogs` (headless: `xvfb-run -a meson test -C build`).
- Bundled-GTK packaging builds set `GCHAT_TEST_BUNDLED_GTK=1` to run additional selection checks.

## Known limits

- Table cells support inline styles and inline code, not code blocks or embedded images (rendered as `[alt text]`).
- LaTeX math (`$…$`) displays as raw text.
- Text selection stays within a single GTK text widget and cannot span code blocks, tables, or multiple messages.
- Syntax highlighting uses `GtkSourceView` IDs plus a fixed alias map; unknown languages render as plain text.
- Streaming requires Chat Completions JSON events and `[DONE]`. Other API formats and client-side tool execution are not supported.
- HTML entity decoding covers numeric entities and a fixed table of common named entities.
- Drag-and-drop image import is not implemented.
- Draft autosave uses a 750 ms debounce; a crash or `SIGKILL` loses uncommitted edits and in-flight stream output.
