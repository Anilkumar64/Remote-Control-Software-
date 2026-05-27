#include "MainWindow.h"
#include "DesktopIntegration.h"
#include "TshStyle.h"
#include "../config/tsh_config.h"
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QSplashScreen>
#include <QTimer>
#include <algorithm>
#include <cmath>

// ── Splash screen drawn entirely in code (no external image required) ──────
static QPixmap makeSplash(int w, int h) {
  QPixmap px(w, h);
  px.fill(Qt::transparent);
  QPainter p(&px);
  p.setRenderHint(QPainter::Antialiasing);

  p.fillRect(px.rect(), TshStyle::BG_BASE);
  p.fillRect(QRect(0, 0, w, 4), TshStyle::ACCENT);

  // Product name
  QFont nameFont("Inter,Segoe UI,SF Pro Display,sans-serif", 26, QFont::Bold);
  p.setFont(nameFont);
  p.setPen(TshStyle::TEXT_PRIMARY);
  p.drawText(QRect(0, 96, w, 46), Qt::AlignHCenter, "TinyShell");

  // Subtitle
  QFont subFont("Inter,Segoe UI,sans-serif", 12, QFont::DemiBold);
  p.setFont(subFont);
  p.setPen(TshStyle::TEXT_SECONDARY);
  p.drawText(QRect(0, 142, w, 24), Qt::AlignHCenter, "Control Panel");

  // Loading bar background
  const int barW = 260, barH = 4;
  const int bx = (w - barW) / 2, by = h - 74;
  p.setPen(Qt::NoPen);
  p.setBrush(TshStyle::BG_INPUT);
  p.drawRoundedRect(bx, by, barW, barH, 2, 2);

  // Loading bar fill (60% placeholder)
  QLinearGradient barGrad(bx, 0, bx + barW, 0);
  barGrad.setColorAt(0.0, TshStyle::ACCENT);
  barGrad.setColorAt(1.0, TshStyle::ACCENT_BRIGHT);
  p.setBrush(barGrad);
  p.drawRoundedRect(bx, by, int(barW * 0.65), barH, 2, 2);

  p.setPen(TshStyle::TEXT_SECONDARY);
  QFont statusFont("Inter,Segoe UI,mono", 10);
  p.setFont(statusFont);
  p.drawText(QRect(0, h - 52, w, 20), Qt::AlignHCenter, "Starting...");

  p.end();
  return px;
}

static QString readTokenFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return {};
  return QString::fromUtf8(file.readAll()).trimmed();
}

static QString discoverLocalApiToken() {
  const QString appDir = QApplication::applicationDirPath();
  const QString current = QDir::currentPath();
  const QStringList candidates = {
      QDir(current).absoluteFilePath(QStringLiteral("state/api_token")),
      QDir(current).absoluteFilePath(
          QStringLiteral("tinyshell-controller/state/api_token")),
      QDir(appDir).absoluteFilePath(QStringLiteral("state/api_token")),
      QDir(appDir).absoluteFilePath(QStringLiteral("../state/api_token")),
      QDir(appDir).absoluteFilePath(QStringLiteral("../../state/api_token")),
      QStringLiteral("/etc/tsh/secrets/api_token"),
  };

  for (const QString &candidate : candidates) {
    const QFileInfo info(candidate);
    if (!info.exists() || !info.isFile())
      continue;
    const QString token = readTokenFile(info.absoluteFilePath());
    if (!token.isEmpty())
      return token;
  }
  return {};
}

int main(int argc, char *argv[]) {
  tsh::Config::load_turn_config();
  tsh::desktop::ensureRuntimeDirEnv();

  // High-DPI scaling
  QApplication::setHighDpiScaleFactorRoundingPolicy(
      Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

  QApplication app(argc, argv);
  app.setApplicationName("TinyShell");
  app.setApplicationVersion("3.0.0");
  app.setOrganizationName("TinyShell");
  app.setOrganizationDomain("tinyshell.local");

  // ── CLI arguments ──────────────────────────────────────────────────────
  QCommandLineParser cli;
  cli.setApplicationDescription(
      "TinyShell GUI — Distributed Shell Control Panel");
  cli.addHelpOption();
  cli.addVersionOption();

  QString defaultControllerUrl =
      qEnvironmentVariable("TSH_CONTROLLER_URL").trimmed();
  if (defaultControllerUrl.isEmpty())
    defaultControllerUrl =
        qEnvironmentVariable("TSH_CONTROLLER_PUBLIC_URL").trimmed();
  if (defaultControllerUrl.isEmpty())
    defaultControllerUrl = QStringLiteral("https://127.0.0.1:8080");

  QCommandLineOption urlOpt({"u", "url"}, "API base URL", "url",
                            defaultControllerUrl);
  QCommandLineOption tokenOpt({"t", "token"}, "API bearer token", "token", "");
  cli.addOption(urlOpt);
  cli.addOption(tokenOpt);
  cli.process(app);

  // ── Splash ────────────────────────────────────────────────────────────
  const QSize splashSize(480, 300);
  QSplashScreen splash(makeSplash(splashSize.width(), splashSize.height()),
                       Qt::WindowStaysOnTopHint);
  splash.show();
  app.processEvents();

  // ── Main window ───────────────────────────────────────────────────────
  // IMPORTANT: pass url and token into the constructor so m_api is
  // configured before buildUi() fires the first polling requests.
  // Calling setApiUrl/setApiToken *after* construction was the root
  // cause of the "Bearer token rejected" burst (Bug B).
  QString token = cli.value(tokenOpt);
  if (token.isEmpty())
    token = qEnvironmentVariable("TSH_API_TOKEN").trimmed();
  if (token.isEmpty())
    token = discoverLocalApiToken();
  auto *win = new MainWindow(nullptr, cli.value(urlOpt), token);

  // Center on screen
  if (auto *screen = QGuiApplication::primaryScreen()) {
    const QRect sg = screen->availableGeometry();
    const int margin = 40;
    const int targetWidth =
        std::max(win->minimumWidth(), std::min(win->width(), sg.width() - margin));
    const int targetHeight = std::max(
        win->minimumHeight(), std::min(win->height(), sg.height() - margin));
    win->resize(targetWidth, targetHeight);
    win->move(sg.x() + std::max(0, (sg.width() - win->width()) / 2),
              sg.y() + std::max(0, (sg.height() - win->height()) / 2));
  }

  // Dismiss splash after 1.8s, then show main window
  QTimer::singleShot(1800, &splash, [&splash, win] {
    win->show();
    splash.finish(win);
  });

  return app.exec();
}
