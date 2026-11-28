#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include "kin_window.h"

int main(int argc, char* argv[]) {
  // Enable Chromium's native 0px-gutter auto-hiding overlay scrollbars
  // (invisible at rest, fade in cleanly only while scrolling).
  QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
  if (!flags.contains("OverlayScrollbar")) {
    if (!flags.isEmpty()) flags.append(' ');
    flags.append("--enable-features=OverlayScrollbar");
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
  }

  QApplication app(argc, argv);
  app.setApplicationName("Kin");
  app.setOrganizationName("Kin");

  // Resolve repository root relative to build/kin_preview or current working dir
  QString repo_root = QDir::currentPath();
  if (!QFileInfo::exists(repo_root + "/chromium/default_keybindings.jsonc")) {
    QDir exe_dir(QCoreApplication::applicationDirPath());
    exe_dir.cdUp();
    if (QFileInfo::exists(exe_dir.absolutePath() + "/chromium/default_keybindings.jsonc")) {
      repo_root = exe_dir.absolutePath();
    }
  }

  kin_preview::KinWindow win(repo_root);
  win.show();
  return app.exec();
}
