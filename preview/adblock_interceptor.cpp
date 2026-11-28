#include "adblock_interceptor.h"

#include <QUrl>

namespace kin_preview {

AdblockInterceptor::AdblockInterceptor(kin::AdblockEngine* engine, QObject* parent)
    : QWebEngineUrlRequestInterceptor(parent), engine_(engine) {}

kin::ResourceType AdblockInterceptor::MapResourceType(QWebEngineUrlRequestInfo::ResourceType rt) {
  using RT = QWebEngineUrlRequestInfo::ResourceType;
  switch (rt) {
    case RT::ResourceTypeMainFrame:      return kin::ResourceType::kDocument;
    case RT::ResourceTypeSubFrame:       return kin::ResourceType::kSubdocument;
    case RT::ResourceTypeStylesheet:     return kin::ResourceType::kStylesheet;
    case RT::ResourceTypeScript:         return kin::ResourceType::kScript;
    case RT::ResourceTypeImage:          return kin::ResourceType::kImage;
    case RT::ResourceTypeFontResource:   return kin::ResourceType::kFont;
    case RT::ResourceTypeMedia:          return kin::ResourceType::kMedia;
    case RT::ResourceTypeXhr:            return kin::ResourceType::kXmlHttpRequest;
    case RT::ResourceTypePing:           return kin::ResourceType::kPing;
    default:                             return kin::ResourceType::kOther;
  }
}

void AdblockInterceptor::interceptRequest(QWebEngineUrlRequestInfo& info) {
  // Always advertise Global Privacy Control (GPC)
  info.setHttpHeader("Sec-GPC", "1");

  if (!engine_) return;
  const QString url = info.requestUrl().toString();
  const QString first_party = info.firstPartyUrl().toString();
  if (url.startsWith("data:") || url.startsWith("about:")) return;

  kin::RequestInfo req;
  req.url = url.toStdString();
  req.source_url = first_party.toStdString();
  req.type = MapResourceType(info.resourceType());

  std::lock_guard<std::mutex> lock(mutex_);
  auto match = engine_->ShouldBlock(req);
  if (match.blocked) {
    info.block(true);
  }
}

}  // namespace kin_preview
