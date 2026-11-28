# Kin — Chromium Patch-Set & Integration Blueprint

Instead of maintaining a monolithic fork of Chromium's git history, Kin uses a
**patch-set + `src/kin/` overlay** model (similar to Brave and ungoogled-chromium).

## Layer 1: De-Googling Base (`ungoogled-chromium` patch stack)

Before applying Kin's patches, apply the pinned `ungoogled-chromium` patch series
and domain substitution for the target Chromium milestone:

- Strips remaining hardcoded Google endpoints (`*.googleapis.com`, SafeBrowsing,
  Translate, Sync, Spellcheck downloads, Account/Sign-in promos, UMA/UKM, Finch).
- Removes binary blobs and disables automatic component/extension pings to Google.
- Combined with `chromium/args.gn`, Kin makes **zero background requests to Google** on startup.

## Layer 2: Kin Core Patches (`src/kin/` + minimal upstream hooks)

1. **`001-skinless-browser-view.patch`**
   - Files: `chrome/browser/ui/views/frame/browser_view.cc`, `browser_view_layout.cc`
   - Hides `TabStripRegionView`, `ToolbarView`, `BookmarkBarView`, and `SidePanel`
     so `ContentsWebView` fills 100% of the window bounds.
   - Enables Chromium's `OverlayScrollbar` feature by default across Linux/Windows/macOS
     so scrollbars take 0px gutter and only fade in while actively scrolling.
   - Removes OS titlebar chrome cleanly on Linux (`BrowserFrameViewLinux`),
     Windows (`BrowserFrameViewWin`), and macOS (`BrowserFrameViewMac` / `NSMenu`).

2. **`002-modal-input-hook.patch`**
   - Files: `chrome/browser/ui/views/frame/browser_view.cc`
   - Hooks `BrowserView::PreHandleKeyboardEvent()` to route every `NativeWebKeyboardEvent`
     through `kin::ModeController` + `kin::KeymapEngine` before Blink/DOM sees it.
   - Observes `ui::TextInputClient` / `RenderWidgetHostView` for focus transitions
     (with anti-autofocus-on-load protection).

3. **`003-native-views-overlays.patch`**
   - Files: `src/kin/ui/` (new native Skia `views::Widget` + `views::View` overlays)
   - Centered Tab List (`b`, `s` to search, vertical/horizontal toggle) backed by `TabStripModel` + `kin::TabSpaceModel`.
   - Command / Search Palette (`t`) combining `AutocompleteController`, `TemplateURLService`
     (Arc-style `@site` quick search), `ExtensionRegistry`, and `kin::CommandRegistry`.
   - Zero extra renderer processes — drawn directly on Chromium's `ui::Compositor`.

4. **`004-native-adblock-throttle.patch`**
   - Files: `chrome/browser/chrome_content_browser_client.cc`, `src/kin/adblock/`
   - Installs a `blink::URLLoaderThrottle` (subresources) and `content::NavigationThrottle`
     (top-level frames) backed by `kin::AdblockEngine`.
   - Injects domain-matched cosmetic CSS selectors (`##.ad-banner`) at `DOCUMENT_START`
     via `RenderFrameObserver` / `UserStyleSheet` so ads never flash before hiding.
   - Ships with bundled EasyList / EasyPrivacy / Peter Lowe lists updated on user-controlled
     schedule (no Google servers).
