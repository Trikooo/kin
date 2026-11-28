#pragma once

#include <QWebEngineUrlRequestInterceptor>
#include <mutex>

#include "kin/adblock_engine.h"

namespace kin_preview {

// Bridges Chromium's Qt6 WebEngine network stack directly into kin::AdblockEngine.
class AdblockInterceptor : public QWebEngineUrlRequestInterceptor {
 public:
  explicit AdblockInterceptor(kin::AdblockEngine* engine, QObject* parent = nullptr);

  void interceptRequest(QWebEngineUrlRequestInfo& info) override;

  std::mutex& mutex() { return mutex_; }

 private:
  static kin::ResourceType MapResourceType(QWebEngineUrlRequestInfo::ResourceType rt);

  kin::AdblockEngine* engine_;
  std::mutex mutex_;
};

}  // namespace kin_preview
