# gchat details

**English** | [简体中文](DETAILS.zh-CN.md)

This document covers the code structure, session handling, and packaging of `gchat`. See [Storage](STORAGE.md) for paths, settings, and the database schema.

## Code structure

| Path | Responsibility |
| --- | --- |
| `meson.build` | Project version, build targets, and dependencies |
| `main.c`, `app.c`, `app-private.h` | Process entry, window shell, sidebar, search, input box, and quit flow |
| `chat-view.c` | Message bubbles, citations, lazy usage popovers, windowed rendering, and message navigator |
| `selection.c` | Smooth auto-follow, scrollbar fade, blank-area selection, and input auto-fit |
| `image-decode.c`, `image-private.h` | Bounded reads, format and dimension checks, preview decoding and texture creation for attachments and remote images |
| `image-cache.c` | Attachment previews, bounded LRU texture and metadata caches, file import and clipboard paste |
| `net.c` | `libsoup3` HTTP/SSE streaming, worker-thread request encoding, context estimation, and compression |
| `settings.c` | Settings dialog, API key and prompt editors, theme/font CSS, and usage/balance page |
| `update.c` | GitHub Releases update check, version comparison, throttling, and release link opening |
| `md.h`, `md-private.h`, `md-widgets.c`, `md-view.c`, `md-stream.c` | `md4c` Markdown renderer, code cards, tables, remote images, and incremental streaming engine |
| `store.c` / `store.h` | `Message` reference management, SQLite schema and persistence, process lock, and configuration cache |
| `i18n.c` / `i18n.h` | Startup locale matching, `gettext` setup, and bundled library domain rebinding |
| `macos-bundle.c` / `macos-bundle.h` | macOS `.app` bundle `XDG_DATA_DIRS`, `GIO_MODULE_DIR`, and TLS trust store setup |
| `ui/` | Blueprint UI definitions, CSS styles, and `GResource` manifest |
| `po/` | `gettext` source list (`POTFILES`), template (`gchat.pot`), and Simplified Chinese catalog (`zh_CN.po`) |
| `packaging/` | macOS DMG and Linux AppImage scripts, Flatpak manifest, desktop metadata and dependency checker (`deps/check.py`) |
| `tests/` | Regression suites for the app, storage, Markdown, translations, dependency checks and AppImage packaging |

## Core mechanisms

### Resource lifetimes

`net.c` tracks one request phase: idle, encoding, compressing, or streaming. Each active phase has a fresh `GCancellable`. Callbacks compare it with the current token before updating state. Sidebar search and image import have independent tokens.

`ReplyState` owns the pending message, text buffers, and Markdown stream. It borrows the reply widgets. On close, `net.c` cancels the request and finishes any partial reply before `app.c` saves the session. If saving fails, the window stays open and can start another request. Final cleanup releases request resources without saving again or updating widgets.

Each module removes its own timers and frame callbacks. `app.c` coordinates cleanup before destroying the window and repeats it to remove callbacks queued during destruction.

### Proxy routing

`proxy.c` creates the `SoupSession` for chat, compression, balance and update checks. Applying proxy settings replaces the session for new requests. Active requests retain their session. Each remote image task captures the resolver before starting its worker. The connection test uses a separate session with the unsaved settings. It queries the balance endpoint without credentials or redirects and accepts HTTP 401 or 2xx.

Disabled mode bypasses proxy resolution. Manual mode uses `GSimpleProxyResolver` with one HTTP or SOCKS5 proxy and no direct fallback. Invalid manual settings block requests. System mode requests a fresh connection so a pooled connection cannot bypass a new proxy decision.

On macOS, CFNetwork reads system settings and runs inline or URL-based PAC scripts on a worker with cancellation and a ten-second deadline. Only the script can select a direct connection. If PAC execution fails, the request fails. The resolver passes supported routes to GIO in order. GIO supplies the destination scheme, host and port, not the request path. PAC rules that depend on paths cannot distinguish requests to the same origin. Linux uses the default GIO resolver. AppImage enables the desktop portal by default. System proxy and PAC support depend on the installed backend.

### Requests and streaming

`net.c` builds the request from the effective system prompt, the summary, messages outside the summary, and the current question, in that order. Without a summary, the request includes the full history. Unsent drafts and saved reasoning stay local. For requests with images, a `GTask` worker encodes a private snapshot of the messages.

Before sending a chat request, `gchat` saves the user message and any new summary in one transaction. If the save fails, the request stops and the history, summary, and drafts remain intact. When regenerating, the new reply replaces the previous one only after reasoning or answer text arrives.

`chat-view.c` adds citations, notices, and actions to completed replies the same way for streamed and saved messages. Only the last reply can offer regeneration, and its preceding message must be an editable user prompt.

`libsoup3` reads the SSE stream asynchronously. `net.c` joins multiple `data:` lines in the same event, parses the JSON at the next blank line, and ignores empty heartbeats. `[DONE]` signals the end of the stream.

| Response state | Session behavior |
| --- | --- |
| `finish_reason = "length"` | Keep the reply and display an output limit notice. |
| Network or server error, invalid JSON, or missing `[DONE]` | Mark partial output as interrupted. Offer a retry if no output arrived. |
| User stops generation | Keep any output received without saving an empty reply. |

#### Request options

- **User metadata**: When enabled, `gchat` sends a `latest_reminder` before each new user message and stores it with that message. It includes the local date, weekday, `App`, and interface language, with an empty location. Disabling the option omits all metadata from requests. Regeneration never fills in missing metadata.
- **Web search**: `deepseek-flash` can search, search by image, and read pages on the server. The UI shows tool progress, groups distinct HTTP/HTTPS citations in a collapsed panel below the reply, and shows distinct image search results in a separate collapsed card grid whose cards and previews populate on expand. Later `deepseek-flash` requests replay `server_tool_calls` to retain page context.
- **Session titles**: An untitled session takes its title from the first line of the question. With automatic titles enabled, a title returned by `deepseek-flash` on the first turn replaces this provisional title.

### Context management

A session can inherit the default system prompt, supply its own, or omit it. A nonempty prompt is always the first `system` message, including on regeneration.

**Input estimate.** The ring beside the input shows the estimated size of the next request. It counts the prompt, summary, active history, and draft, with 1,024 tokens per image. During editing, history stops before the selected message. The latest `usage.prompt_tokens` reading for the session and model calibrates the estimate. Editing bypasses calibration and switching models clears it.

The ring compares the estimate with the compression threshold, not the model context limit. It turns orange at 80% and red at 100%. The arc stops at one full circle, but the label shows the actual percentage.

**Summarization.** Start compression manually or enable automatic compression when the estimate reaches the threshold before sending. By default, the two most recent turns stay verbatim. The pending message does not count toward these turns. Each send attempts compression at most once. The final request must still fit the payload and model limits.

A separate non-streaming `deepseek-flash` request summarizes older messages, their images, and the previous summary. It disables reasoning and web tools and excludes the session prompt, saved reasoning, and `server_tool_calls`. Failure or cancellation leaves the session intact. Later requests send the summary as historical context. Original messages and attachments remain local.

**Summary coverage and read-only range.** `summary_until` counts the messages the summary replaces. `summary_position` places the **Context compressed** marker at the end of the session for manual compression or before the pending question for automatic compression. Click the marker to read the summary.

For example, five question-and-answer pairs contain ten messages. Keeping two recent turns puts the first six messages in the summary and the marker after message ten. All messages before the marker allow copying and forking but not editing, deletion, retry, or regeneration. A fork inherits the summary only if it contains all the messages the summary covers.

### Usage and balance

Chat requests set `stream_options.include_usage`. Both chat and compression requests read input, cache hit and miss, output, and reasoning token counts from `usage`. The cache hit count comes from `prompt_cache_hit_tokens` or, if absent, `prompt_tokens_details.cached_tokens`.

Each assistant message stores its own usage snapshot. The independent `usage_events` table provides session totals and statistics by time range and model in **Settings → Usage**. Clearing usage history leaves messages and snapshots intact. Opening the usage page or clicking refresh queries `GET /user/balance` asynchronously with the active API key.

### Update checks

When **Check for updates automatically** is enabled (the default), `gchat` queries `GET https://api.github.com/repos/fanenr/gchat/releases/latest` three seconds after startup if at least 24 hours have passed since the last successful check (including `404` responses when no release exists). The request omits the DeepSeek API key and cancels any non-HTTPS redirect.

`update.c` ignores drafts and prereleases, accepts optional `v`/`V`-prefixed two- or three-part numeric versions, and accepts only `https://github.com/...` release URLs. When a newer version is found, automatic checks show a toast with a **View** button, and **Settings → Other → About** displays the version and button. Automatic failures stay silent without updating `last_update_check`. Manual checks in **Settings → Other → About** bypass throttling and update the version row status directly.

### Markdown and media

`md4c` parses CommonMark and GFM extensions. Prose uses `GtkTextView`, tables use `GtkGrid`, and code cards use `GtkSourceView`. Dragging from a margin or gap selects text in a nearby widget. Clicking a blank area clears the selection.

GTK lays out new and updated Markdown widgets. When a text view’s content height changes, `gchat` coalesces notifications for that view and requests a new measurement after layout. The horizontal table container measures wrapped rows at the available width. After a prose font change, `gchat` remeasures list markers and user bubbles once GTK updates the font contexts.

For wide tables, `gchat` budgets 136 logical pixels per column, up to 32 columns, without stretching short tables beyond their natural width. This accommodates eight full-width characters at the default font size plus cell margins. The tallest cell sets the row height, including cells outside the viewport.

On wide tables, `gchat` locks a horizontal swipe to that axis until the gesture ends. Small vertical movements do not scroll the session when the swipe reverses or reaches an edge. Discrete wheel events are evaluated individually.

The GTK frame clock paces output at UTF-8 character boundaries. `md-stream.c` keeps completed blocks in place and updates the trailing prose or code card. For raw HTML, `md4c` identifies block boundaries using the same rules for indentation, lists, and quotes as the final render. Prose temporarily closes incomplete inline markers and shows a caret. New bubbles append without rebuilding history. `GtkRevealer` collapses reasoning, and the viewport follows the output smoothly.

Streaming and full rendering share the same code card. It hides one final line break on screen but preserves it when copying. When the stream reparses the last block, it reuses code cards by language and tables by column count.

**Remote images.** HTTPS images outside tables load when you click **Load image** by default. The button shows the alt text when present. Its tooltip shows the URL. Automatic loading applies to subsequently rendered images and is independent of web search. Image requests carry no API credentials and do not follow redirects. External links allow only `http`, `https`, and `mailto`.

**Local attachments.** `deepseek-flash` accepts PNG, JPEG, and GIF from the file picker or clipboard, plus WebP when a `gdk-pixbuf` loader is available. Imports save the original file under a UUID and reuse decoded pixels for the thumbnail. On a preview cache miss, a worker reads and decodes the image. Destroying the widget cancels the task. Sent messages display images above the text bubble (within 128 × 96 logical pixels, uncropped) and hide the empty bubble when there is no text.

**Image viewer.** Clicking a sent attachment, draft thumbnail, loaded image search thumbnail, or loaded Markdown remote image opens a full-window dark overlay preview. Right-clicking any of these thumbnails opens a context menu with **Copy** and **Save**. The preview shows the existing texture immediately and asynchronously loads a higher-resolution copy (up to 2,048 px on the long side, preserving aspect ratio) without replacing the thumbnail cache. The overlay also offers copy and save actions (saving local attachments preserves the original file format and bytes; remote images save as PNG). Multi-image messages and search grids support `Left`/`Right` arrow navigation and a counter; clicking the backdrop or pressing `Escape` closes the preview.

| Scope | Limits |
| --- | --- |
| Remote image | 20 s total timeout, 8 MiB max size, 16 megapixels max, displayed within 320 × 240 logical pixels |
| Single uploaded image | 8 MiB max size, 8,192 px per side (4,096 px when a request carries 15 or more images), 16 megapixels max |
| Single request payload | 600 images max, 48 MiB body max including Base64 image history |

### Sessions and drafts

Each session stores a normal draft and an edit draft separately. Editing displays only the history before the selected message. Sending the edit replaces that message and the subsequent history. Sending or cancelling the edit restores the normal draft. Each draft gets its own text buffer so an asynchronous paste affects only the original buffer.

When switching sessions, `gchat` scrolls to the bottom after `GtkViewport` finishes positioning its child. This keeps the visible content in sync with the scrollbar.

During sidebar animation or window resizing, `GtkTextView` can wrap text at the new width while retaining its previous height. Each wrapping text view reports changes to its own available width. `md-widgets.c` batches these views per surface and checks their last lines after layout. Only views whose text height differs from their allocation need another measurement. When the message column changes width, `selection.c` applies pending scroll corrections after each layout pass in that frame, before painting.

When loading earlier messages, `gchat` records the first existing message’s position in the viewport. Navigation anchors the destination message instead. When the content height changes, `gchat` adjusts the scroll offset after layout using the anchor’s position. Scrolling manually or jumping to the latest message releases the anchor.

`gchat` sets the initial focus on the message input before presenting the window. The API key dialog sets its own initial focus on the password entry. Libadwaita restores the previous focus when the dialog closes.

The input box coalesces changes to text, visible width and content height. It measures the text at the allocated width after the current GTK layout pass. The box grows from 92 to 210 logical pixels, then scrolls internally.

Drafts save after 750 ms of inactivity. Switching sessions, sending, closing the window, or quitting saves immediately. If the save fails on close or quit, the window stays open. See [Storage](STORAGE.md#lifecycle-and-transactions) for transaction and attachment cleanup rules.

Startup loads metadata for all sessions and messages only for the active session. Starting a session reuses an untitled, unpinned session with no messages, drafts, attachments, or custom system prompt when one is available.

- **Sidebar search**: Match titles and loaded messages in memory. A worker searches unloaded messages over a read-only SQLite connection. Before saving, `gchat` cancels pending searches. It resumes the current query after the write unless the window is closing. If saving fails on close, the window stays open and the query resumes.
- **History loading**: Up to four saved inactive sessions keep their messages in memory. Long sessions display the most recent 30 messages first. Scrolling up or jumping to an earlier turn loads more history.
- **Message navigation**: The navigator lists questions in order and searches their full text. Jumping to an earlier message pauses automatic scrolling. **Jump to latest** resumes it.

### Localization

- `gchat` supports English and Simplified Chinese. Set `language` in `config.json` to `system`, `en`, or `zh_CN`. Changes take effect on restart.
- `i18n.c` maps `zh_CN`, `zh_SG`, `zh-Hans`, and generic `zh` to Simplified Chinese. Other locales, including Traditional Chinese, fall back to English.
- After changing UI strings, refresh the translation catalog:

  ```sh
  meson compile -C build gchat-update-po
  ```

## Packaging

### Native dependencies

`packaging/deps/manifest.py` records names, versions, URLs and SHA256 digests. `packaging/deps/options.py` defines the build system and common options for each shared source. Each platform supplies its toolchain, build order, installation prefix and platform-specific options. The DMG also needs gettext and a CA bundle. The AppImage adds Linux desktop libraries and builds several libraries that macOS supplies.

The DMG and AppImage pin [GTK `9fae511e77`](https://github.com/GNOME/gtk/commit/9fae511e7704325280fa6e5a3ad2d48a6bb5ed52), [Pango 1.59.0](https://github.com/GNOME/pango/commit/a9c6ec8cdd188a2cfecd7f2144fb0b4e6c02425e), [GtkSourceView 5.23.0](https://github.com/GNOME/gtksourceview/commit/bbd128dae3338c1285dbf02c5f5c0bce31bdfb0f), and [glib-networking `28d3e4be11`](https://github.com/GNOME/glib-networking/commit/28d3e4be115c70a897335c8ba2d8a75370b11072) by full commit ID and archive checksum. The GTK snapshot includes fixes for selection highlighting, tooltip clipping and macOS clipboard refresh. GtkSourceView applies syntax highlighting before GTK validates visible lines so code cards display text on the first frame. The glib-networking snapshot includes the [macOS OpenSSL build fix](https://gitlab.gnome.org/GNOME/glib-networking/-/merge_requests/293) and keeps strict compiler checks enabled. Both platforms build LibSass and `sassc` from source to compile GTK theme SCSS to CSS. The packages do not need these tools at runtime.

Both builds use link-time optimization (LTO) for `gchat`, GLib, HarfBuzz, GTK, libadwaita and GtkSourceView. OpenSSL omits QUIC, SSL tracing, TLS compression and the legacy ENGINE API.

`packaging/deps/` downloads and verifies archives in `.cache/deps/downloads/` by default and applies `packaging/deps/patches/<package>/*.patch` in filename order. The platforms share source archives but cache compiled files separately.

`packaging/deps/graph.py` lists build dependencies, including host tools, for each platform. Keep these declarations in sync with the recipes and build each package after its inputs. Changing a version, archive URL, checksum, patch name or content, or shared package option rebuilds only that package and its direct and indirect consumers. For example, upgrading GtkSourceView rebuilds only GtkSourceView. Patching GTK also rebuilds libadwaita and GtkSourceView.

Each package has one cache entry under `installed/<package>/<input digest>/`. The builder publishes it only after installation, license collection and copying finish. If all entries match and the install prefix is complete, the builder reuses it. Otherwise it restores cached packages and builds missing ones in recipe order in a clean prefix. This keeps obsolete and partially installed files out of the package. Changes to the package list, build recipes or toolchain lock select a new build directory.

`python3 packaging/deps dmg` and `python3 packaging/deps appimage` prefetch the selected archives without building. Pass `--cache DIR` to select a different archive directory.

### GTK patches

| Patch | Platform | Purpose |
|---|---|---|
| [`01-remove-tiff-dependency.patch`](../packaging/deps/patches/gtk4/01-remove-tiff-dependency.patch) | macOS, Linux | Remove GDK’s TIFF codec and the `libtiff` dependency. GSK exports floating-point texture nodes as PNG. |
| [`02-remove-harfbuzz-subset-dependency.patch`](../packaging/deps/patches/gtk4/02-remove-harfbuzz-subset-dependency.patch) | macOS, Linux | Remove system-font subsetting from GSK render-node export and drop the `harfbuzz-subset` dependency. Text shaping still uses HarfBuzz. |
| [`03-macos-keep-gl-shaders-cached.patch`](../packaging/deps/patches/gtk4/03-macos-keep-gl-shaders-cached.patch) | macOS | Keep compiled GL shader programs alive so the OpenGL-on-Metal driver does not accumulate pipeline variants across recompilations. |
| [`04-macos-fix-ime-candidate-position.patch`](../packaging/deps/patches/gtk4/04-macos-fix-ime-candidate-position.patch) | macOS | Let only the focused input context update the Quartz IME cursor position so the candidate window follows focus changes. |
| [`05-macos-fix-missed-clicks.patch`](../packaging/deps/patches/gtk4/05-macos-fix-missed-clicks.patch) | macOS | Track button state in event order so GTK does not cancel a fast trackpad or mouse click by reading the release state too early. |
| [`06-macos-preserve-scroll-stops.patch`](../packaging/deps/patches/gtk4/06-macos-preserve-scroll-stops.patch) | macOS | Keep stop events separate so GDK does not combine motion from different gestures. |
| [`07-macos-trackpad-scale.patch`](../packaging/deps/patches/gtk4/07-macos-trackpad-scale.patch) | macOS | Use a 1:1 scale for precise AppKit deltas and the resulting initial kinetic velocity in GtkScrolledWindow. Discrete wheel steps are unchanged. |
| [`08-macos-fix-ime-commit-order.patch`](../packaging/deps/patches/gtk4/08-macos-fix-ime-commit-order.patch) | macOS | Quartz notifies widgets that preedit has cleared before committing text so search fields do not insert text using a stale preedit cursor. |
| [`10-fix-gl-staging-buffer.patch`](../packaging/deps/patches/gtk4/10-fix-gl-staging-buffer.patch) | macOS, Linux | Skip GL binding and allocation for CPU-only staging buffers. Passing target zero raises `GL_INVALID_ENUM` and can leave the window black. |
| [`11-fix-css-current-color-refcount.patch`](../packaging/deps/patches/gtk4/11-fix-css-current-color-refcount.patch) | macOS, Linux | Remove `G_GNUC_PURE` from the `currentColor` constructor so LTO preserves the reference count increment and theme switches do not free the shared color. |
| [`12-fix-gl-damage-region-leak.patch`](../packaging/deps/patches/gtk4/12-fix-gl-damage-region-leak.patch) | macOS, Linux | Free the temporary damage region returned by `get_damage()` in `gdk_gl_context_real_begin_frame()` so OpenGL frames do not leak a `cairo_region_t` per render. |
| [`13-fix-egl-missing-damage.patch`](../packaging/deps/patches/gtk4/13-fix-egl-missing-damage.patch) | Linux | When EGL buffer age requires missing damage history, mark the entire buffer for repaint without leaking a temporary region. |
| [`14-macos-fix-surface-thaw.patch`](../packaging/deps/patches/gtk4/14-macos-fix-surface-thaw.patch) | macOS | Thaw the initial surface freeze only on first presentation so reopening a popup or showing a window again does not trigger a `gdk_surface_thaw_updates()` assertion. [GTK !10917](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10917) |

### Pango patches

| Patch | Platform | Purpose |
|---|---|---|
| [`01-macos-fix-coretext-font-leak.patch`](../packaging/deps/patches/pango/01-macos-fix-coretext-font-leak.patch) | macOS | Drop the extra reference on newly created `PangoCoreTextFont` instances, remove finalized fonts from `font_hash`, and release their `CTFontRef` and temporary `CGFontRef` so scaled fonts from animations do not accumulate for the process lifetime. |

### Cairo patches

| Patch | Platform | Purpose |
|---|---|---|
| [`01-macos-fix-quartz-ctfont-leak.patch`](../packaging/deps/patches/cairo/01-macos-fix-quartz-ctfont-leak.patch) | macOS | Drop the redundant `CFRetain()` on `CTFontCreateWithGraphicsFont()` in `cairo-quartz-font.c` so finalizing scaled fonts releases their `CTFontRef` instead of leaking it. |

### Adwaita Icon Theme patches

| Patch | Platform | Purpose |
|---|---|---|
| [`01-remove-appearance-icon-raster-masks.patch`](../packaging/deps/patches/adwaita-icon-theme/01-remove-appearance-icon-raster-masks.patch) | macOS, Linux | Strip nine off-canvas `1024x800` base64 PNG masks from `preferences-desktop-appearance-symbolic.svg` so loading the 16x16 icon with `GtkSvg` does not decode 28 MiB of unused RGBA textures. |

### macOS app bundle

`packaging/macos/recipes.py` builds an isolated `arm64` prefix in `.cache/macos/` targeting macOS 13.0 (`--deployment-target` or `GCHAT_MACOS_DEPLOYMENT_TARGET`). The prefix links macOS system libraries (`libsqlite3`, `libz`, `libiconv`, `libffi`, `libxml2`, `libicucore`), enables native Quartz and CoreText backends without X11 or Fontconfig, builds PNG/JPEG/GIF `gdk-pixbuf` loaders inline (without WebP), relies on GTK4's built-in `GtkSvg` instead of `librsvg`, and uses `glib-networking`'s OpenSSL module for TLS.

`packaging/macos/dmg.py` implements the Meson `macos-arm64` target. It builds and tests `gchat` against the isolated prefix and stages `gchat.app` with the Adwaita icon theme but no X11 cursors. `GtkSvg` renders the app icon at multiple sizes. Invalid input or fully transparent output stops packaging. Dependency versions, checksums, and licenses live in `Contents/Resources/Licenses`.

The DMG build uses `-Oz` and `-dead_strip`. Before signing, the packager rewrites Mach-O load commands to bundle-relative paths, strips local symbols only from staged files, and verifies dependencies and deployment targets. The disk image uses the `ULMO` format, created with `diskutil image create` (APFS) when available and falling back to `hdiutil create` (HFS+).

`meson compile -C build macos-arm64-dev` builds `gchat` with debug symbols, no optimization and no LTO in `build/macos-arm64-dev/`. It links directly to the optimized DMG dependencies in the cache. Keep the cache while running the executable. The target checks dependency patches on every invocation and refreshes Meson's dependency information when the prefix is rebuilt. It does not stage an app bundle, sign files or run tests. Use `lldb ./build/macos-arm64-dev/gchat` to debug or `GCHAT_TEST_BUNDLED_GTK=1 meson test -C build/macos-arm64-dev --print-errorlogs` to test.

### AppImage

`python3 packaging/linux/appimage.py` builds an x86_64 AppImage. Pixi installs the locked C/C++ toolchain, glibc 2.34 sysroot and protocol definitions. `recipes.py` builds the runtime libraries from source with GCC’s `-Oz`. Meson retains `optimization=s` so GTK still selects its release configuration. GTK uses the shared patch, X11, Wayland and OpenGL, without Vulkan. GdkPixbuf includes PNG, JPEG and GIF loaders. GIO uses OpenSSL for TLS.

The script builds and tests `gchat` with `-Dappimage=true`. `appimage.py` follows ELF dependencies from both the executable and the GIO module. It rejects libraries outside the source prefix except for system glibc components, sets relative search paths and checks imported glibc versions. The image includes licenses, source checksums, GTK settings schemas, Adwaita icons, GtkSourceView data, keyboard layouts and translations (including `glib20`, `gtk40`, `libadwaita`, and `gtksourceview-5` catalogs for bundled languages). `AppRun` is a shell launcher that resolves paths relative to the image. It does not require Python. The app uses native storage without a sandbox.

`PIXI` and `APPIMAGETOOL` override tool paths. `--jobs` overrides `JOBS` (default 8). `--output` selects the output directory. Set `APPIMAGE_RUNTIME_FILE` to a local x86_64 Type 2 runtime to skip appimagetool’s runtime download. `.cache/appimage/` holds the SDK, build trees and per-package logs. Remove this cache to force a clean build without deleting the shared archives.

### Flatpak

The [Flatpak manifest](../packaging/flatpak/io.github.fanenr.gchat.yml) builds against GNOME SDK 51 with `-Dflatpak=true` and prefix `/app`, compiling `md4c` from a checksummed archive. The sandbox allows network access, Wayland/X11 display, desktop portals for file picking and URI opening, and host paths `xdg-data/gchat` and `xdg-config/gchat`. Flatpak and native builds therefore share the same database and configuration.

Flatpak uses GTK from the GNOME runtime, without the patches bundled in the DMG and AppImage. If the runtime lacks the [GTK text line cache fix](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/10778), some text may remain highlighted after clearing a multiline selection.

### Dependency checks

`packaging/deps/check.py --target shared` checks the common pins once. `--target macos` and `--target appimage` include shared pins and the selected platform's extras. Linux-only entries show `MANUAL` and require manual review. The default `all` also checks the Flatpak manifest (`gnome-runtime` and `md4c`).

GTK, Pango, GtkSourceView, and glib-networking commit snapshots show as `PINNED` and never update automatically. Run `python3 packaging/deps/check.py --package gtk4 pango gtksourceview5 glib-networking --include-mainline` to query the latest stable tags and branch tips (`main` for GTK and Pango, `master` for GtkSourceView and glib-networking) via Git. To upgrade, edit each version, commit archive URL and SHA256 in the manifest and review which patches are still needed.

`--update` downloads new archives into `.cache/deps/downloads/`, verifies upstream checksums when published and updates the manifests. A shared update affects both native builds. Use `--dry-run` to preview changes. The checker tracks stable branches by default. `--include-mainline` and `--include-runtime` opt into cross-series and Flatpak runtime upgrades.

## Tests

The regression suite in `tests/` runs against temporary directories with no external network access (`meson test -C build --print-errorlogs`, or `xvfb-run -a meson test -C build` when headless). On Apple silicon with GTK 4.22 or later, the icon tests check the dimensions of all ten PNG files and reject empty SVG input.

The DMG and AppImage packagers set `GCHAT_TEST_BUNDLED_GTK=1` during tests to check that clearing a multiline selection after a heading removes all highlighting.

These tests show windows and need a display that keeps delivering frames. Run them on an active desktop or a separate virtual display:

```sh
build/test-md -m slow -p /markdown/mapped-reply-layout
build/test-app -m slow -p /app/mapped-font-reflow
build/test-app -m slow -p /app/startup-focus
```

## Known limits

- Table cells support inline styles and inline code, not multi-line code blocks or embedded images (which render as `[alt text]`).
- LaTeX math (`$…$`) displays as raw text.
- Text selection stays within one GTK text widget and cannot span code blocks, tables, or multiple messages.
- Syntax highlighting matches `GtkSourceView` language IDs and a fixed alias map (such as `javascript` → `js` and `csharp` → `c-sharp`). Unknown languages render as plain text.
- The SSE parser targets DeepSeek's JSON stream and `[DONE]` sentinel rather than arbitrary SSE streams.
- HTML entity decoding covers numeric entities and a fixed table of common named entities.
- Drag-and-drop image import is not implemented.
- Because draft autosave uses a 750 ms debounce, a crash or `SIGKILL` loses uncommitted edits and in-flight stream output.
