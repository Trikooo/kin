#ifndef KIN_UI_KIN_BROWSER_BRIDGE_H_
#define KIN_UI_KIN_BROWSER_BRIDGE_H_

#include <memory>

#include "content/public/browser/keyboard_event_processing_result.h"
#include "ui/gfx/geometry/rect.h"

class BrowserView;

namespace content {
struct ContextMenuParams;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace input {
struct NativeWebKeyboardEvent;
}

namespace kin_ui {

class KinBrowserController;

// Thin Chromium-style bridge so BrowserView / ChromeWebContentsViewDelegateViews
// never include kin/core headers directly (zero clang-plugin conflicts).
class KinBrowserBridge {
 public:
  explicit KinBrowserBridge(BrowserView* browser_view);
  KinBrowserBridge(const KinBrowserBridge&) = delete;
  KinBrowserBridge& operator=(const KinBrowserBridge&) = delete;
  ~KinBrowserBridge();

  void AttachToBrowserView();
  void DetachFromBrowserView();
  void LayoutOverlays(const gfx::Rect& bounds);
  content::KeyboardEventProcessingResult PreHandleKeyboardEvent(
      const input::NativeWebKeyboardEvent& event);
  bool ShowContextMenu(content::RenderFrameHost& render_frame_host,
                       const content::ContextMenuParams& params);

  // Looks up the BrowserView owning `web_contents` and routes context menu to Kin.
  static bool TryShowContextMenuForWebContents(
      content::WebContents* web_contents,
      content::RenderFrameHost& render_frame_host,
      const content::ContextMenuParams& params);

 private:
  std::unique_ptr<KinBrowserController> controller_;
};

}  // namespace kin_ui

#endif  // KIN_UI_KIN_BROWSER_BRIDGE_H_
