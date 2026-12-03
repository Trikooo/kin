#ifndef KIN_ADBLOCK_KIN_ADBLOCK_URL_LOADER_THROTTLE_H_
#define KIN_ADBLOCK_KIN_ADBLOCK_URL_LOADER_THROTTLE_H_

#include <string>

#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "services/network/public/cpp/self_deleting_url_loader_factory.h"
#include "services/network/public/cpp/url_loader_factory_builder.h"
#include "third_party/blink/public/common/loader/url_loader_throttle.h"
#include "url/gurl.h"

namespace kin_adblock {

// Native C++ blink::URLLoaderThrottle hooked into
// ChromeContentBrowserClient::CreateURLLoaderThrottles().
class KinAdblockURLLoaderThrottle : public blink::URLLoaderThrottle {
 public:
  explicit KinAdblockURLLoaderThrottle(const GURL& top_level_url);
  KinAdblockURLLoaderThrottle(const KinAdblockURLLoaderThrottle&) = delete;
  KinAdblockURLLoaderThrottle& operator=(const KinAdblockURLLoaderThrottle&) =
      delete;
  ~KinAdblockURLLoaderThrottle() override;

  // blink::URLLoaderThrottle:
  void WillStartRequest(network::ResourceRequest* request,
                        bool* defer) override;
  void WillRedirectRequest(
      net::RedirectInfo* redirect_info,
      const network::mojom::URLResponseHead& response_head,
      bool* defer,
      network::HttpRequestHeadersUpdateParams* headers_update_params) override;
  const char* NameForLoggingWillStartRequest() override;

 private:
  bool ShouldBlockUrl(const GURL& url,
                      const std::string& source_url,
                      int resource_type) const;

  std::string top_level_url_;
  int last_resource_type_ = 0;
};

// Lightweight browser-process URLLoaderFactory proxy for subresource requests
// (scripts, images, XHR, pings) sharing the single KinAdblockService instance
// with zero per-renderer memory duplication.
class KinAdblockURLLoaderFactoryProxy
    : public network::SelfDeletingURLLoaderFactory {
 public:
  static void MaybeProxyRequest(
      const GURL& top_level_url,
      network::URLLoaderFactoryBuilder& factory_builder);

  KinAdblockURLLoaderFactoryProxy(
      const KinAdblockURLLoaderFactoryProxy&) = delete;
  KinAdblockURLLoaderFactoryProxy& operator=(
      const KinAdblockURLLoaderFactoryProxy&) = delete;

  KinAdblockURLLoaderFactoryProxy(
      const GURL& top_level_url,
      mojo::PendingReceiver<network::mojom::URLLoaderFactory> factory_receiver,
      mojo::PendingRemote<network::mojom::URLLoaderFactory> target_factory,
      base::SelfDeletingPassKey key);

 private:
  ~KinAdblockURLLoaderFactoryProxy() override;
  // network::mojom::URLLoaderFactory:
  void CreateLoaderAndStart(
      mojo::PendingReceiver<network::mojom::URLLoader> loader,
      int32_t request_id,
      uint32_t options,
      const network::ResourceRequest& request,
      mojo::PendingRemote<network::mojom::URLLoaderClient> client,
      const net::MutableNetworkTrafficAnnotationTag& traffic_annotation)
      override;

  std::string top_level_url_;
  mojo::Remote<network::mojom::URLLoaderFactory> target_factory_;
};

}  // namespace kin_adblock

#endif  // KIN_ADBLOCK_KIN_ADBLOCK_URL_LOADER_THROTTLE_H_
