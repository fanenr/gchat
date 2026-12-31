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
- **SSE streaming**: `libsoup3` parses DeepSeek's `data:` JSON events until `[DONE]`. Output-limit truncation (`finish_reason = "length"`), errors, and user cancellation preserve partial output; errors with no output offer retry.
- **Optional API features**: `latest_reminder` attaches local date, weekday, platform, and UI language (no location) when enabled. `deepseek-flash` supports server-side web/image search (`server_tool_calls` replay and citations) and automatic first-turn titles. `update.c` checks GitHub Releases silently at most once per 24 hours without sending the API key and rejects non-HTTPS redirects.
- **Proxy routing**: `proxy.c` creates `SoupSession` instances per applied configuration (`disabled`, `system`, or `manual` HTTP/SOCKS5 without direct fallback); active requests keep their existing session. macOS evaluates inline and URL-based system PAC scripts via CFNetwork on a worker (GIO provides scheme, host, and port without path); Linux uses the default GIO resolver.

### Context management and usage

- **System prompt**: Sessions inherit the default prompt, provide a custom prompt, or omit it; a nonempty prompt is always the first `system` message.
- **Estimation and compression**: Input estimation counts the prompt, summary, active history, draft, and 1,024 tokens per image, calibrated from the session/model's latest `usage.prompt_tokens`. The progress ring tracks the compression threshold, not the model context limit. Manual or automatic compression runs a separate non-streaming `deepseek-flash` request (reasoning and web tools off) over older messages, images, and any prior summary while keeping recent turns verbatim.
- **Summary boundaries**: `summary_until` counts messages replaced in requests; `summary_position` places the **Context compressed** marker. Messages before the marker are read-only (copy and fork only). Forks inherit a summary only when they contain all covered messages.
- **Usage and balance**: Chat requests set `stream_options.include_usage`. Assistant messages store per-reply snapshots; `usage_events` tracks independent per-request stats for session totals and **Settings → Usage**, alongside `GET /user/balance`.

### Markdown and media

- **Rendering and streaming**: `md4c` parses CommonMark and GFM into `GtkTextView` prose, `GtkGrid` tables, and `GtkSourceView` code cards. Streaming advances on the GTK frame clock at UTF-8 boundaries, updating only the trailing block and reusing compatible widgets.
- **Remote images and links**: HTTPS images outside tables load on demand unless auto-load is enabled; requests omit the API key and disallow redirects. External links allow only `http`, `https`, and `mailto`.
- **Local attachments and viewer**: `deepseek-flash` accepts PNG, JPEG, and GIF (plus WebP with a `gdk-pixbuf` loader). Imports save originals by UUID, decode thumbnails on workers into bounded LRU caches, and load higher-resolution previews (up to 2,048 px on the long side) on demand in the full-window viewer.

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

Builds an isolated `arm64` runtime (macOS 13.0+, Quartz/CoreText, inline PNG/JPEG/GIF loaders, OpenSSL TLS) in `.cache/macos/` and writes `build/gchat-<version>-arm64.dmg`:

```sh
brew install meson ninja cmake pkgconf blueprint-compiler gettext
python3 packaging/macos/dmg.py        # or: meson compile -C build macos-arm64
```

- **Patch debugging without DMG**: `meson compile -C build macos-arm64-dev` (or `python3 packaging/macos/dmg.py --dev`) builds an unoptimized `build/macos-arm64-dev/gchat` against the cached prefix.
- **Signing and notarization**: Defaults to ad-hoc signing. Set `GCHAT_CODESIGN_IDENTITY` and `GCHAT_NOTARY_PROFILE` to sign and notarize with a Developer ID certificate.

### Linux AppImage

Builds a self-contained x86_64 AppImage targeting glibc 2.34+ using [Pixi](https://pixi.sh/) (locked toolchain and sysroot) and [appimagetool](https://github.com/AppImage/appimagetool/releases) on `PATH`, caching builds in `.cache/appimage/` (checkout path must not contain spaces):

```sh
python3 packaging/linux/appimage.py
```

Prefix with `xvfb-run -a` when headless. Override tool paths or parallelism with `PIXI`, `APPIMAGETOOL`, `APPIMAGE_RUNTIME_FILE`, `--jobs`, or `--output`. See `packaging/linux/appimage.py` and `recipes.py` for host build tools and bundled libraries.

### Flatpak

[`packaging/flatpak/io.github.fanenr.gchat.yml`](../packaging/flatpak/io.github.fanenr.gchat.yml) builds against the GNOME SDK, compiles `md4c`, and exposes host `xdg-data/gchat` and `xdg-config/gchat` so Flatpak shares storage with native builds. Flatpak uses the runtime's unpatched GTK; runtimes without the [GTK text line cache fix](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10778) may retain highlighting after clearing a multiline selection.

Build a standalone `.flatpak` bundle:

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

## Tests

- Run offline regression suites: `meson test -C build --print-errorlogs` (headless: `xvfb-run -a meson test -C build`).
- Bundled-GTK packaging builds set `GCHAT_TEST_BUNDLED_GTK=1` to run additional selection checks.

## Known limits

- Table cells support inline styles and inline code, not code blocks or embedded images (rendered as `[alt text]`).
- LaTeX math (`$…$`) displays as raw text.
- Text selection stays within a single GTK text widget and cannot span code blocks, tables, or multiple messages.
- Syntax highlighting uses `GtkSourceView` IDs plus a fixed alias map; unknown languages render as plain text.
- The SSE parser targets DeepSeek's JSON stream and `[DONE]` sentinel.
- HTML entity decoding covers numeric entities and a fixed table of common named entities.
- Drag-and-drop image import is not implemented.
- Draft autosave uses a 750 ms debounce; a crash or `SIGKILL` loses uncommitted edits and in-flight stream output.
