#include "kin/ui/kin_browser_bridge.h"

#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "kin/ui/kin_browser_controller.h"

namespace kin_ui {

KinBrowserBridge::KinBrowserBridge(BrowserView* browser_view)
    : controller_(std::make_unique<KinBrowserController>(browser_view)) {}

KinBrowserBridge::~KinBrowserBridge() = default;

void KinBrowserBridge::AttachToBrowserView() {
  controller_->AttachToBrowserView();
}

void KinBrowserBridge::DetachFromBrowserView() {
  controller_->DetachFromBrowserView();
}

void KinBrowserBridge::LayoutOverlays(const gfx::Rect& bounds) {
  controller_->LayoutOverlays(bounds);
}

content::KeyboardEventProcessingResult
KinBrowserBridge::PreHandleKeyboardEvent(
    const input::NativeWebKeyboardEvent& event) {
  return controller_->PreHandleKeyboardEvent(event);
}

bool KinBrowserBridge::ShowContextMenu(
    content::RenderFrameHost& render_frame_host,
    const content::ContextMenuParams& params) {
  return controller_->ShowContextMenu(render_frame_host, params);
}

// static
bool KinBrowserBridge::TryShowContextMenuForWebContents(
    content::WebContents* web_contents,
    content::RenderFrameHost& render_frame_host,
    const content::ContextMenuParams& params) {
  if (!web_contents) return false;
  BrowserWindowInterface* bwi =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(web_contents);
  if (!bwi) return false;
  BrowserView* bv = BrowserView::GetBrowserViewForBrowser(bwi);
  if (!bv || !bv->kin_bridge()) return false;
  return bv->kin_bridge()->ShowContextMenu(render_frame_host, params);
}

}  // namespace kin_ui
