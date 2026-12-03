// Kin Browser — Native Chromium Integration Tests
// Tests KinAdblockURLLoaderThrottle, KinAdblockService, default keybindings,
// modal keyboard transitions, Command Bar rules, and TabSpaceModel session
// roundtrips directly against Chromium's //base, //net, //services/network,
// //third_party/blink/public/common, and //kin:kin_adblock targets.

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "base/at_exit.h"
#include "base/files/file_util.h"
#include "kin/adblock/kin_adblock_service.h"
#include "kin/adblock/kin_adblock_url_loader_throttle.h"
#include "kin/browser_data.h"
#include "kin/jsonc.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "net/base/net_errors.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "third_party/blink/public/common/loader/url_loader_throttle.h"
#include "url/gurl.h"

namespace {

int g_passed = 0;
int g_failed = 0;

void Check(bool cond, const char* expr, int line) {
  if (cond) {
    ++g_passed;
  } else {
    ++g_failed;
    std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
  }
}

#define KIN_CHECK(expr) Check((expr), #expr, __LINE__)

class RecordingThrottleDelegate : public blink::URLLoaderThrottle::Delegate {
 public:
  void CancelWithError(int error_code,
                       std::string_view custom_reason = "") override {
    cancelled_ = true;
    error_code_ = error_code;
    reason_ = std::string(custom_reason);
  }
  void Resume() override { resumed_ = true; }

  bool cancelled() const { return cancelled_; }
  int error_code() const { return error_code_; }
  const std::string& reason() const { return reason_; }

 private:
  bool cancelled_ = false;
  bool resumed_ = false;
  int error_code_ = 0;
  std::string reason_;
};

bool RunThrottleOn(const std::string& req_url,
                   const std::string& top_url,
                   network::mojom::RequestDestination dest,
                   int* out_err = nullptr,
                   std::string* out_reason = nullptr) {
  kin_adblock::KinAdblockURLLoaderThrottle throttle{GURL(top_url)};
  RecordingThrottleDelegate delegate;
  throttle.set_delegate(&delegate);

  network::ResourceRequest req;
  req.url = GURL(req_url);
  req.destination = dest;
  req.site_for_cookies = net::SiteForCookies::FromUrl(GURL(top_url));
  bool defer = false;
  throttle.WillStartRequest(&req, &defer);
  if (out_err) *out_err = delegate.error_code();
  if (out_reason) *out_reason = delegate.reason();
  return delegate.cancelled();
}

void TestNativeAdblockURLLoaderThrottle() {
  auto* svc = kin_adblock::KinAdblockService::GetInstance();
  svc->EnsureInitialized();
  svc->SetGlobalEnabled(true);

  const auto stats = svc->Stats();
  std::printf("  [adblock] loaded %zu network block rules, %zu exception rules, %zu cosmetic rules\n",
              stats.network_block_rules, stats.network_exception_rules,
              stats.cosmetic_rules);
  KIN_CHECK(stats.network_block_rules >= 50000);

  // Known ad & tracker subresources MUST be cancelled with ERR_BLOCKED_BY_CLIENT.
  int err = 0;
  std::string reason;
  KIN_CHECK(RunThrottleOn(
      "https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js",
      "https://news.example.com/article",
      network::mojom::RequestDestination::kScript, &err, &reason));
  KIN_CHECK(err == net::ERR_BLOCKED_BY_CLIENT);
  KIN_CHECK(reason == "KinAdblock");

  KIN_CHECK(RunThrottleOn("https://www.google-analytics.com/analytics.js",
                          "https://example.org/",
                          network::mojom::RequestDestination::kScript));
  KIN_CHECK(RunThrottleOn("https://ad.doubleclick.net/ddm/ad/N1234.test/B1",
                          "https://example.org/",
                          network::mojom::RequestDestination::kImage));
  KIN_CHECK(RunThrottleOn("https://connect.facebook.net/en_US/fbevents.js",
                          "https://shop.example.org/",
                          network::mojom::RequestDestination::kScript));

  // Benign first-party and internal Chromium URLs MUST NOT be blocked.
  KIN_CHECK(!RunThrottleOn("https://github.com/torvalds/linux",
                           "https://github.com/torvalds/linux",
                           network::mojom::RequestDestination::kDocument));
  KIN_CHECK(!RunThrottleOn("https://en.wikipedia.org/wiki/Chromium",
                           "https://en.wikipedia.org/wiki/Chromium",
                           network::mojom::RequestDestination::kDocument));
  KIN_CHECK(!RunThrottleOn("chrome://settings/", "chrome://settings/",
                           network::mojom::RequestDestination::kDocument));
  KIN_CHECK(!RunThrottleOn("http://127.0.0.1:8080/index.html",
                           "http://127.0.0.1:8080/index.html",
                           network::mojom::RequestDestination::kDocument));

  // Per-site allowlist toggle MUST bypass blocking for that site only.
  bool after_toggle = svc->ToggleSite("allowlisted-site.example");
  KIN_CHECK(!after_toggle);  // disabled on this site
  KIN_CHECK(!RunThrottleOn(
      "https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js",
      "https://allowlisted-site.example/page",
      network::mojom::RequestDestination::kScript));
  KIN_CHECK(RunThrottleOn(
      "https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js",
      "https://other-site.example/page",
      network::mojom::RequestDestination::kScript));
  svc->ToggleSite("allowlisted-site.example");  // restore

  // Global disable MUST pass all requests through.
  svc->SetGlobalEnabled(false);
  KIN_CHECK(!RunThrottleOn(
      "https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js",
      "https://news.example.com/",
      network::mojom::RequestDestination::kScript));
  svc->SetGlobalEnabled(true);

  // Cosmetic stylesheet generation MUST produce valid CSS rules.
  std::string css = svc->BuildCosmeticStylesheet("example.com");
  KIN_CHECK(css.find("display: none !important") != std::string::npos);
}

void TestDefaultKeybindingsAndModalEngine() {
  std::string raw;
  bool loaded = base::ReadFileToString(
      base::FilePath("chromium/default_keybindings.jsonc"), &raw);
  if (!loaded) {
    loaded = base::ReadFileToString(
        base::FilePath("kin/default_keybindings.jsonc"), &raw);
  }
  KIN_CHECK(loaded && !raw.empty());

  kin::KeymapEngine keymap;
  auto rep = keymap.LoadJsonc(raw, /*is_user_layer=*/false);
  KIN_CHECK(rep.ok);

  kin::ModeController mode;
  kin::EvalContext ctx;
  mode.FillContext(ctx);

  auto press = [&](const std::string& chord, uint64_t ts = 100) {
    kin::KeyEvent ev;
    ev.type = kin::KeyEventType::kRawKeyDown;
    auto parsed = kin::ParseKeyStroke(chord);
    KIN_CHECK(parsed.has_value());
    if (parsed.has_value()) ev.stroke = *parsed;
    ev.timestamp_ms = ts;
    mode.FillContext(ctx);
    return keymap.HandleEvent(ev, mode, ctx);
  };

  // i -> enter Input + focus first text field; a -> enter Input preserving focus.
  KIN_CHECK(press("i").command == "mode.enterInputFocusFirst");
  KIN_CHECK(press("a").command == "mode.enterInput");
  KIN_CHECK(press("b").command == "tabs.openList");
  KIN_CHECK(press("t").command == "palette.open");
  KIN_CHECK(press("l").command == "palette.editUrl");
  KIN_CHECK(press("?").command == "keybinds.open");
  KIN_CHECK(press("u").command == "hud.toggleUrlBar");
  KIN_CHECK(press("ctrl+,").command == "settings.open");
  KIN_CHECK(press("ctrl+tab").command == "tabs.nextMRU");

  // space , -> settings.open; space s -> spaces.openSwitcher.
  KIN_CHECK(press("space", 200).action ==
            kin::DispatchAction::kPendingChord);
  KIN_CHECK(press(",", 220).command == "settings.open");
  KIN_CHECK(press("space", 300).action ==
            kin::DispatchAction::kPendingChord);
  KIN_CHECK(press("s", 320).command == "spaces.openSwitcher");

  // Verify `space n` is NOT bound (no kin://start tab).
  KIN_CHECK(press("space", 400).action ==
            kin::DispatchAction::kPendingChord);
  auto sp_n = press("n", 420);
  KIN_CHECK(sp_n.action != kin::DispatchAction::kExecuteCommand);

  // Input mode Esc exits to Normal; Shift+Esc toggles Passthrough.
  mode.EnterInput(false);
  KIN_CHECK(press("escape", 500).command == "mode.exitInput");
  mode.ExitInput();
  KIN_CHECK(press("shift+escape", 600).command == "mode.togglePassthrough");
}

void TestCommandBarAndSpaceSessionModel() {
  kin::TabSpaceModel model;
  auto sp1 = model.CreateSpace("Work", "#60a5fa");
  auto sp2 = model.CreateSpace("Research", "#a78bfa");
  KIN_CHECK(model.SwitchSpaceById(sp1));
  auto t1 = model.OpenTab("Linux", "https://github.com/torvalds/linux", true, sp1);
  auto t2 = model.OpenTab("MDN", "https://developer.mozilla.org/", true, sp1);
  KIN_CHECK(model.ToggleTabEssential(t1));

  // Clear regular tabs preserves Essentials.
  auto removed = model.ClearRegularTabsInActiveSpace();
  KIN_CHECK(removed.size() == 1);
  KIN_CHECK(removed[0] == t2);
  KIN_CHECK(model.EssentialTabs().size() == 1);
  KIN_CHECK(model.EssentialTabs()[0].id == t1);

  // JSON session persistence roundtrip.
  std::string serialized = model.ToJson().Dump(2);
  auto parsed = kin::ParseJsonc(serialized);
  KIN_CHECK(parsed.ok());
  kin::TabSpaceModel restored;
  KIN_CHECK(restored.FromJson(*parsed.value));
  KIN_CHECK(restored.spaces().size() == model.spaces().size());
  KIN_CHECK(restored.EssentialTabs().size() == 1);
  (void)sp2;
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  std::printf("Running Kin Chromium Integration Tests...\n");
  TestNativeAdblockURLLoaderThrottle();
  TestDefaultKeybindingsAndModalEngine();
  TestCommandBarAndSpaceSessionModel();
  std::printf("\nKin Integration Tests: %d passed, %d failed.\n", g_passed,
              g_failed);
  return g_failed == 0 ? 0 : 1;
}
