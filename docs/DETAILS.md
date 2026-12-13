# gchat details

**English** | [简体中文](DETAILS.zh-CN.md)

This document describes the code structure, core mechanisms, packaging, tests, and known limits of `gchat`. For file paths, database schema, and migrations, see [Storage](STORAGE.md).

## Code structure

| Path | Responsibility |
| --- | --- |
| `meson.build` | Project version, build targets, and dependencies |
| `main.c`, `app.c`, `app-private.h` | Process entry, window shell, sidebar, search, input box, and quit flow |
| `chat-view.c` | Message bubbles, citations, lazy usage popovers, windowed rendering, and message navigator |
| `selection.c` | Smooth auto-follow, scrollbar fade, macOS scroll and click guards, blank-area selection, and input auto-fit |
| `image-cache.c` | Attachment decode/validation, bounded LRU texture/metadata caches, and image import/paste |
| `net.c` | `libsoup3` HTTP/SSE streaming, worker-thread request encoding, context estimation, and compression |
| `settings.c` | Settings dialog, API key and prompt editors, theme/font CSS, and usage/balance page |
| `md.h`, `md-private.h`, `md-widgets.c`, `md-view.c`, `md-stream.c` | `md4c` Markdown renderer, code cards, tables, remote images, and incremental streaming engine |
| `store.c` / `store.h` | Atomically refcounted `Message` model, SQLite storage and migrations, process lock, and cached `config.json` access |
| `i18n.c` / `i18n.h` | Startup locale matching and `gettext` setup |
| `macos-bundle.c` / `macos-bundle.h` | macOS `.app` bundle `XDG_DATA_DIRS`, `GIO_MODULE_DIR`, gettext domains, and TLS trust store setup |
| `ui/` | Blueprint UI definitions, CSS styles, and `GResource` manifest |
| `po/` | `gettext` source list (`POTFILES`), template (`gchat.pot`), and Simplified Chinese catalog (`zh_CN.po`) |
| `packaging/` | macOS DMG and Linux AppImage scripts, Flatpak manifest, desktop metadata and dependency checker (`deps/check.py`) |
| `tests/` | Regression suites for the app, storage, Markdown, translations, dependency checks and AppImage packaging |

## Core mechanisms

### Requests and streaming

- **SSE streaming**: `net.c` reads SSE streams asynchronously over `libsoup3`. It joins multi-line `data:` fields and dispatches each event on a blank line. On each GTK frame clock tick, `gchat` paces buffered reasoning and answer deltas along UTF-8 boundaries and feeds incremental Markdown updates to `md-stream.c`: committed blocks stay frozen, active prose updates in place with temporary inline-marker closure and a drawn trailing caret, and open fenced code blocks stream directly into a live `GtkSourceView` card. Normal sends append new bubbles without rebuilding prior history, reasoning collapses smoothly via `GtkRevealer`, and auto-follow eases downward with exponential damping without waking a faded scrollbar. `gchat` keeps the pending assistant message out of session history until reasoning or answer text arrives, so sending saves only the user prompt before the first token and failed or cancelled regenerations restore the previous reply. When DeepSeek ends a stream with `finish_reason = "length"`, `gchat` keeps the received output, persists the truncation flag, shows an inline notice below the reply, and raises a toast.
- **History payload**: Each request sends the effective system prompt, any summary, and all uncovered user and assistant messages (including images) in order. Without a summary, `gchat` sends the full history up to the current turn. Requests exclude unsent drafts and saved `reasoning_content`. When a request includes image attachments, `gchat` encodes the payload on a `GTask` worker thread from a thread-exclusive snapshot.
- **User metadata**: This setting is off by default. When enabled, `gchat` stores a `latest_reminder` string with each new user message and sends it before that message. The string contains the local date, weekday, `App`, and active interface language, with an empty location. When disabled, `gchat` omits all `latest_reminder` entries. Older messages without `latest_reminder` stay empty, including when regenerated.
- **Web search and page reading**: Available on `deepseek-flash` only. When enabled, DeepSeek can run server-side search and page-reading tools. During streaming, `gchat` shows tool progress and renders deduplicated HTTP/HTTPS citations in a collapsed disclosure below the reply. Subsequent `deepseek-flash` requests replay `server_tool_calls` to keep previously read pages in context.
- **Automatic titles**: On the first turn of an untitled `deepseek-flash` session, `gchat` sets a provisional title from the first line of user text. If the stream finishes with a server-generated title, `gchat` replaces the provisional title.
- **Usage tracking and balance**: Streaming chat requests (`stream_options.include_usage`) and non-streaming context compression requests parse DeepSeek's `usage` payload (`prompt_tokens`, `prompt_cache_hit_tokens` / `prompt_tokens_details.cached_tokens`, `prompt_cache_miss_tokens`, `completion_tokens`, and `completion_tokens_details.reasoning_tokens`). `gchat` stores each assistant reply's snapshot in the message object to power its per-reply breakdown popover, and writes every completed request (including compressions) to `usage_events` for per-session totals in **Conversation context** and global statistics by time range (`All time`, `Today`, `Last 7 days`, `Last 30 days`) and model in **Settings → Usage**. Opening **Settings → Usage** or clicking refresh queries `GET /user/balance` asynchronously with the active API key to display current balances. Clearing usage history empties `usage_events` without modifying sessions.

### Context management

- **System prompt**: A session inherits the default system prompt unless it overrides or omits it. If the effective prompt is nonempty, `gchat` sends it as the first `system` message, including on regeneration.
- **Compression scope**: Manual and automatic compression keep the configured number of recent user turns verbatim (default 2). During automatic compression, the pending new message does not count toward kept turns and is sent as written. Changing this setting does not alter existing summaries.
- **Summary request**: `gchat` sends a separate non-streaming `deepseek-flash` request to compress older messages, attached images, and any prior summary. This request disables reasoning and web tools. It excludes the session's system prompt, saved reasoning, and `server_tool_calls`.
- **Storage and replay**: `gchat` stores the summary text and the count of original messages it covers. Later requests replay the summary as historical context, not as a system prompt. Original messages and attachments stay intact. A forked session inherits the summary only if the fork includes all covered messages.
- **Marker and read-only boundary**: The collapsed **Context compressed** marker records where compression happened, independent of the covered message count. Manual compression appends the marker and scrolls to the bottom. Automatic compression inserts the marker before the pending new message. Click the marker to show or hide the summary. All messages before the marker are read-only, even if the summary does not cover them: `gchat` hides edit, delete, and regenerate actions and blocks retries before the marker. Copy and fork remain available.
- **Automatic trigger and calibration**: Automatic compression is off by default. When enabled, `gchat` compares the estimated input tokens with the configured threshold before sending. Streaming chat requests set `stream_options.include_usage`. When DeepSeek returns `usage.prompt_tokens`, `gchat` calibrates in-memory estimates using that session's latest reading for the same model. Calibration is disabled in edit mode and resets on model change until the new model returns usage. The threshold is not a model context limit.
- **Context ring**: The ring and popover estimate the next request size, covering the effective system prompt, summary, active history, current draft, and attached images (1,024 tokens per image). In edit mode, they count only the history before the edited message. The ring compares against the compression threshold even when automatic compression is off. The arc caps at 100%, while the percentage label can exceed 100%. The ring turns orange at 80% and red at 100%.
- **Failure and cancellation**: If compression fails or is cancelled, `gchat` keeps the prior summary, history, and draft unchanged. Each send attempts compression at most once. The final chat request remains subject to request-size and model limits.

### Markdown and media

- **Native widget tree**: `md-view.c` and `md-widgets.c` parse CommonMark and GFM extensions via `md4c` into native GTK4 widgets (`GtkTextView` for prose, `GtkGrid` for tables, and `GtkSourceView` inside cards for code blocks). Dragging from blank margins or gaps in the chat viewport starts text selection in the corresponding text widget and clears existing selections on click.
- **Remote images**: `gchat` fetches HTTPS images outside tables asynchronously without API credentials and without following redirects. External links open only `http`, `https`, and `mailto` URIs.
- **Image input**: On `deepseek-flash`, users can attach PNG, JPEG, GIF, and (when a `gdk-pixbuf` WebP loader is available) WebP images via the file picker or clipboard paste. The file picker exposes only formats supported by active `gdk-pixbuf` loaders. `gchat` copies accepted files into `attachments/` by UUID and removes unreferenced files after a successful database load at startup.

| Scope | Limits |
| --- | --- |
| Remote image | 20 s total timeout, 8 MiB max size, 16 megapixels max, displayed within 320 × 240 logical pixels |
| Single uploaded image | 8 MiB max size, 8,192 px per side (4,096 px when a request carries 15 or more images), 16 megapixels max |
| Single request payload | 600 images max, 48 MiB body max including Base64 image history |

### Sessions and drafts

- Each session stores its own message list, reasoning history, normal draft, and edit draft.
- Starting a new session reuses an existing blank session (untitled, unpinned, without messages, drafts, attachments, or a custom system prompt) instead of creating another one.
- Typing triggers a debounced save after 750 ms. Switching sessions, sending a message, or closing the window flushes changes immediately in one SQLite transaction (see [Storage](STORAGE.md#lifecycle-and-transactions) for incremental write rules).
- Startup loads metadata for all sessions and messages only for the active session. Long sessions render a window of the most recent messages first and prepend earlier turns automatically on scroll-up or navigation jump; inactive persisted sessions unload their message arrays beyond an LRU resident limit, reload on demand, and search directly against `messages.content` in SQLite.
- Editing or forking a message preserves image references. `gchat` leaves prior history unchanged until the edited message is sent.
- The message navigator lists the user messages currently shown in the session in order. Search matches the full text of each message. Jumping to an earlier turn pauses auto-follow; **Jump to latest** resumes it.

### Localization

- `gchat` supports English and Simplified Chinese (`system`, `en`, or `zh_CN` in `config.json`, applied on restart).
- `i18n.c` maps `zh_CN`, `zh_SG`, `zh-Hans`, and generic `zh` to Simplified Chinese. Other locales, including Traditional Chinese, fall back to English.
- After changing UI strings, refresh the translation catalog:

  ```sh
  meson compile -C build gchat-update-po
  ```

## Packaging

### Native dependencies

`packaging/deps/manifest.py` records names, versions, URLs and SHA256 digests. `packaging/deps/options.py` defines the build system and common options for each shared source. Each platform supplies its toolchain, build order, installation prefix and platform-specific options. The DMG also needs gettext and a CA bundle. The AppImage adds Linux desktop libraries and builds several libraries that macOS supplies.

Both builds use link-time optimization (LTO) for `gchat`, GLib, HarfBuzz, GTK, libadwaita and GtkSourceView. `gtk-runtime.patch` removes GDK’s TIFF codec and GSK’s system-font subsetting during render-node export. Text shaping still uses HarfBuzz. Floating-point texture nodes export as PNG instead of TIFF. OpenSSL omits QUIC, SSL tracing, TLS compression and the legacy ENGINE API. Changes to shared options invalidate both runtime caches.

`packaging/deps/` downloads and verifies archives in `.cache/deps/downloads/` by default. It extracts sources, applies the GTK patch, runs each platform’s recipes in order and collects licenses. A package is marked complete only after its build and license collection succeed. An interrupted build resumes with the first incomplete package. The two platforms share source archives, not compiled libraries.

`python3 packaging/deps dmg` and `python3 packaging/deps appimage` prefetch the selected archives without building. Pass `--cache DIR` to select a different archive directory.

### macOS app bundle

`packaging/macos/recipes.py` builds an isolated `arm64` prefix in `.cache/macos/` targeting macOS 13.0 (`--deployment-target` or `GCHAT_MACOS_DEPLOYMENT_TARGET`). The prefix links macOS system libraries (`libsqlite3`, `libz`, `libiconv`, `libffi`, `libxml2`, `libicucore`), enables native Quartz and CoreText backends without X11 or Fontconfig, builds PNG/JPEG/GIF `gdk-pixbuf` loaders inline (without WebP), relies on GTK4's built-in `GtkSvg` instead of `librsvg`, and uses `glib-networking`'s OpenSSL module for TLS.

`packaging/macos/dmg.py` (also exposed as the `macos-arm64` Meson target) builds and tests `gchat` against that prefix, assembles `gchat.app` in a staging directory without Adwaita X11 cursors, writes dependency versions, checksums, and license notices to `Contents/Resources/Licenses`, rewrites Mach-O load commands to bundle-relative paths, verifies dependency closure and deployment targets, signs the bundle, and writes a verified `ULMO` DMG.

The macOS build uses `-Oz` and `-dead_strip`. The packager keeps the icon theme, strips local symbols only from staged Mach-O files before signing, and uses HFS+ for the image.

### AppImage

`python3 packaging/linux/appimage.py` builds an x86_64 AppImage. Pixi installs the locked C/C++ toolchain, glibc 2.34 sysroot and protocol definitions. `recipes.py` builds the runtime libraries from source with GCC’s `-Oz`. Meson retains `optimization=s` so GTK still selects its release configuration. GTK uses the shared patch, X11, Wayland and OpenGL, without Vulkan. GdkPixbuf includes PNG, JPEG and GIF loaders. GIO uses OpenSSL for TLS.

The script builds and tests `gchat` with `-Dappimage=true`. `appimage.py` follows ELF dependencies from both the executable and the GIO module. It rejects libraries outside the source prefix except for system glibc components, sets relative search paths and checks imported glibc versions. The image includes licenses, source checksums, GTK settings schemas, Adwaita icons, GtkSourceView data, keyboard layouts and translations. `AppRun` is a shell launcher that resolves paths relative to the image. It does not require Python. The app uses native storage without a sandbox.

`PIXI` and `APPIMAGETOOL` override tool paths. `--jobs` overrides `JOBS` (default 8). `--output` selects the output directory. Set `APPIMAGE_RUNTIME_FILE` to a local x86_64 Type 2 runtime to skip appimagetool’s runtime download. `.cache/appimage/` holds the SDK, build trees and per-package logs. Changes to source pins, recipes, patches or the Pixi lock select a new build directory. Remove this cache to force a clean build without deleting the shared archives.

### Flatpak

The [Flatpak manifest](../packaging/flatpak/io.github.fanenr.gchat.yml) builds against GNOME SDK 51 with `-Dflatpak=true` and prefix `/app`, compiling `md4c` from a checksummed archive. The sandbox allows network access, Wayland/X11 display, desktop portals for file picking and URI opening, and host paths `xdg-data/gchat` and `xdg-config/gchat`. Flatpak and native builds therefore share the same database and configuration.

### Dependency checks

`packaging/deps/check.py --target shared` checks the common pins once. `--target macos` and `--target appimage` include shared pins and the selected platform's extras. Linux-only entries show `MANUAL` and require manual review. The default `all` also checks the Flatpak manifest (`gnome-runtime` and `md4c`).

`--update` downloads new archives into `.cache/deps/downloads/`, verifies upstream checksums when published and updates the manifests. A shared update affects both native builds. Use `--dry-run` to preview changes. The checker tracks stable branches by default. `--include-mainline` and `--include-runtime` opt into cross-series and Flatpak runtime upgrades.

## Tests

The regression suite in `tests/` runs against temporary directories with no external network access (`meson test -C build --print-errorlogs`, or `xvfb-run -a meson test -C build` when headless).

## Known limits

- Table cells support inline styles and inline code, not multi-line code blocks or embedded images (which render as `[alt text]`).
- LaTeX math (`$…$`) displays as raw text.
- Text selection stays within one GTK text widget and cannot span code blocks, tables, or multiple messages.
- Syntax highlighting matches `GtkSourceView` language IDs and a fixed alias map (such as `javascript` → `js` and `csharp` → `c-sharp`). Unknown languages render as plain text.
- The SSE parser targets DeepSeek's JSON stream and `[DONE]` sentinel rather than arbitrary SSE streams.
- HTML entity decoding covers numeric entities and a fixed table of common named entities.
- Drag-and-drop image import is not implemented.
- Because draft autosave uses a 750 ms debounce, a crash or `SIGKILL` loses uncommitted edits and in-flight stream output.
