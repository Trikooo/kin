#include "kin/adblock/kin_adblock_url_loader_throttle.h"

#include <utility>

#include "kin/adblock/kin_adblock_service.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "net/base/net_errors.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/url_loader_completion_status.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/url_loader.mojom.h"
#include "third_party/blink/public/mojom/loader/resource_load_info.mojom-shared.h"

namespace kin_adblock {

namespace {

kin::ResourceType ToKinResourceTypeFromDestination(
    network::mojom::RequestDestination dest) {
  using D = network::mojom::RequestDestination;
  switch (dest) {
    case D::kDocument:
      return kin::ResourceType::kDocument;
    case D::kIframe:
    case D::kFrame:
    case D::kFencedframe:
      return kin::ResourceType::kSubdocument;
    case D::kStyle:
      return kin::ResourceType::kStylesheet;
    case D::kScript:
    case D::kWorker:
    case D::kSharedWorker:
    case D::kServiceWorker:
      return kin::ResourceType::kScript;
    case D::kImage:
      return kin::ResourceType::kImage;
    case D::kFont:
      return kin::ResourceType::kFont;
    case D::kAudio:
    case D::kVideo:
    case D::kTrack:
      return kin::ResourceType::kMedia;
    case D::kEmpty:
      return kin::ResourceType::kXmlHttpRequest;
    default:
      return kin::ResourceType::kOther;
  }
}

kin::ResourceType ToKinResourceType(int rt) {
  using RT = blink::mojom::ResourceType;
  switch (static_cast<RT>(rt)) {
    case RT::kMainFrame:
    case RT::kNavigationPreloadMainFrame:
      return kin::ResourceType::kDocument;
    case RT::kSubFrame:
    case RT::kNavigationPreloadSubFrame:
      return kin::ResourceType::kSubdocument;
    case RT::kStylesheet:
      return kin::ResourceType::kStylesheet;
    case RT::kScript:
    case RT::kWorker:
    case RT::kSharedWorker:
    case RT::kServiceWorker:
      return kin::ResourceType::kScript;
    case RT::kImage:
    case RT::kFavicon:
      return kin::ResourceType::kImage;
    case RT::kFontResource:
      return kin::ResourceType::kFont;
    case RT::kMedia:
      return kin::ResourceType::kMedia;
    case RT::kXhr:
      return kin::ResourceType::kXmlHttpRequest;
    case RT::kPing:
    case RT::kCspReport:
      return kin::ResourceType::kPing;
    default:
      return kin::ResourceType::kOther;
  }
}

int EffectiveResourceType(const network::ResourceRequest& req) {
  if (req.resource_type != 0) return req.resource_type;
  if (req.destination == network::mojom::RequestDestination::kDocument) {
    return static_cast<int>(blink::mojom::ResourceType::kMainFrame);
  }
  switch (ToKinResourceTypeFromDestination(req.destination)) {
    case kin::ResourceType::kSubdocument:
      return static_cast<int>(blink::mojom::ResourceType::kSubFrame);
    case kin::ResourceType::kStylesheet:
      return static_cast<int>(blink::mojom::ResourceType::kStylesheet);
    case kin::ResourceType::kScript:
      return static_cast<int>(blink::mojom::ResourceType::kScript);
    case kin::ResourceType::kImage:
      return static_cast<int>(blink::mojom::ResourceType::kImage);
    case kin::ResourceType::kFont:
      return static_cast<int>(blink::mojom::ResourceType::kFontResource);
    case kin::ResourceType::kMedia:
      return static_cast<int>(blink::mojom::ResourceType::kMedia);
    case kin::ResourceType::kXmlHttpRequest:
      return static_cast<int>(blink::mojom::ResourceType::kXhr);
    default:
      return static_cast<int>(blink::mojom::ResourceType::kSubResource);
  }
}

bool IsHttpOrHttps(const GURL& url) {
  return url.is_valid() && (url.SchemeIs("http") || url.SchemeIs("https"));
}

std::string ResolveSourceUrl(const network::ResourceRequest& request,
                             const std::string& fallback_top_level) {
  if (!fallback_top_level.empty()) {
    return fallback_top_level;
  }
  if (request.trusted_params.has_value() &&
      request.trusted_params->isolation_info.top_frame_origin().has_value()) {
    return request.trusted_params->isolation_info.top_frame_origin()
        ->GetURL()
        .spec();
  }
  if (request.request_initiator.has_value() &&
      !request.request_initiator->opaque()) {
    return request.request_initiator->GetURL().spec();
  }
  if (request.referrer.is_valid()) {
    return request.referrer.spec();
  }
  return {};
}

}  // namespace

KinAdblockURLLoaderThrottle::KinAdblockURLLoaderThrottle(
    const GURL& top_level_url)
    : top_level_url_(top_level_url.is_valid() ? top_level_url.spec() : "") {}

KinAdblockURLLoaderThrottle::~KinAdblockURLLoaderThrottle() = default;

bool KinAdblockURLLoaderThrottle::ShouldBlockUrl(
    const GURL& url,
    const std::string& source_url,
    int resource_type) const {
  if (!IsHttpOrHttps(url)) {
    return false;
  }
  // Never block top-level document navigations unless explicitly matched as
  // third-party/subframe; allow direct user top-level navigation cleanly.
  const kin::ResourceType kin_type = ToKinResourceType(resource_type);
  if (kin_type == kin::ResourceType::kDocument) {
    return false;
  }

  kin::RequestInfo info;
  info.url = url.spec();
  info.source_url = source_url.empty() ? info.url : source_url;
  info.type = kin_type;
  return KinAdblockService::GetInstance()->ShouldBlock(info).blocked;
}

void KinAdblockURLLoaderThrottle::WillStartRequest(
    network::ResourceRequest* request,
    bool* defer) {
  if (!request) {
    return;
  }
  last_resource_type_ = EffectiveResourceType(*request);
  const std::string src = ResolveSourceUrl(*request, top_level_url_);
  if (ShouldBlockUrl(request->url, src, last_resource_type_)) {
    delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT, "KinAdblock");
  }
}

void KinAdblockURLLoaderThrottle::WillRedirectRequest(
    net::RedirectInfo* redirect_info,
    const network::mojom::URLResponseHead& response_head,
    bool* defer,
    network::HttpRequestHeadersUpdateParams* headers_update_params) {
  if (!redirect_info) {
    return;
  }
  if (ShouldBlockUrl(redirect_info->new_url, top_level_url_,
                     last_resource_type_)) {
    delegate_->CancelWithError(net::ERR_BLOCKED_BY_CLIENT, "KinAdblock");
  }
}

const char* KinAdblockURLLoaderThrottle::NameForLoggingWillStartRequest() {
  return "KinAdblockURLLoaderThrottle";
}

// ============================================================================
// KinAdblockURLLoaderFactoryProxy
// ============================================================================

// static
void KinAdblockURLLoaderFactoryProxy::MaybeProxyRequest(
    const GURL& top_level_url,
    network::URLLoaderFactoryBuilder& factory_builder) {
  if (!top_level_url.is_valid() ||
      (!top_level_url.SchemeIs("http") && !top_level_url.SchemeIs("https"))) {
    return;
  }
  auto [proxy_receiver, target_factory] = factory_builder.Append();
  base::MakeSelfDeleting<KinAdblockURLLoaderFactoryProxy>(
      top_level_url, std::move(proxy_receiver), std::move(target_factory));
}

KinAdblockURLLoaderFactoryProxy::KinAdblockURLLoaderFactoryProxy(
    const GURL& top_level_url,
    mojo::PendingReceiver<network::mojom::URLLoaderFactory> factory_receiver,
    mojo::PendingRemote<network::mojom::URLLoaderFactory> target_factory,
    base::SelfDeletingPassKey key)
    : network::SelfDeletingURLLoaderFactory(std::move(factory_receiver), key),
      top_level_url_(top_level_url.spec()),
      target_factory_(std::move(target_factory)) {
  target_factory_.set_disconnect_handler(base::BindOnce(
      &KinAdblockURLLoaderFactoryProxy::DisconnectReceiversAndDestroy,
      base::Unretained(this)));
}

KinAdblockURLLoaderFactoryProxy::~KinAdblockURLLoaderFactoryProxy() = default;

void KinAdblockURLLoaderFactoryProxy::CreateLoaderAndStart(
    mojo::PendingReceiver<network::mojom::URLLoader> loader,
    int32_t request_id,
    uint32_t options,
    const network::ResourceRequest& request,
    mojo::PendingRemote<network::mojom::URLLoaderClient> client,
    const net::MutableNetworkTrafficAnnotationTag& traffic_annotation) {
  if (IsHttpOrHttps(request.url)) {
    const kin::ResourceType kin_type =
        ToKinResourceType(EffectiveResourceType(request));
    if (kin_type != kin::ResourceType::kDocument) {
      kin::RequestInfo info;
      info.url = request.url.spec();
      info.source_url = ResolveSourceUrl(request, top_level_url_);
      if (info.source_url.empty()) {
        info.source_url = info.url;
      }
      info.type = kin_type;
      if (KinAdblockService::GetInstance()->ShouldBlock(info).blocked) {
        mojo::Remote<network::mojom::URLLoaderClient> client_remote(
            std::move(client));
        client_remote->OnComplete(
            network::URLLoaderCompletionStatus(net::ERR_BLOCKED_BY_CLIENT));
        return;
      }
    }
  }

  target_factory_->CreateLoaderAndStart(
      std::move(loader), request_id, options, request, std::move(client),
      traffic_annotation);
}

}  // namespace kin_adblock
