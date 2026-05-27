#pragma once
#include "ApiClient.h"
#include "AuditLogPanel.h"
#include "ConnectionRequestWidget.h"
#include "ExecutionEventStreamWidget.h"
#include "ServerSysinfoWidget.h"
#include "TshStyle.h"
#include "TrafficGraphWidget.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <memory>

class ServerControlPanel : public QMainWindow {
  Q_OBJECT
public:
  explicit ServerControlPanel(
      const QString &serverUrl = "https://127.0.0.1:8080",
      const QString &token = "")
      : QMainWindow() {
    m_api = std::make_unique<tsh::ApiClient>();
    m_api->setBaseUrl(serverUrl);
    m_api->setToken(token);

    buildUI();
    setStyleSheet(TshStyle::appStyleSheet());
    setWindowTitle("TinyShell Server Control Panel");
    resize(1600, 960);
    show();
  }

  ~ServerControlPanel() = default;

private:
  void buildUI() {
    auto *central = new QWidget(this);
    auto *mainLayout = new QHBoxLayout(central);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    mainLayout->addWidget(createSidebar(), 0);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("serverStack"));
    m_stack->setStyleSheet("QStackedWidget#serverStack { background:#080f0c; }");

    // Tab 0 — Connection Requests
    m_connectionPage = new ConnectionRequestWidget(m_api.get());
    m_stack->addWidget(m_connectionPage);

    // Tab 1 — This Machine
    m_sysInfoPage = new ServerSysInfoWidget(m_api.get());
    m_stack->addWidget(m_sysInfoPage);

    // Tab 2 — Activity Log (real-time event stream)
    m_activityPage = new ExecutionEventStreamWidget(m_api.get());
    m_stack->addWidget(m_activityPage);

    // Tab 3 — Audit Log
    m_auditPage = new AuditLogPanel(m_api.get());
    m_stack->addWidget(m_auditPage);

    mainLayout->addWidget(m_stack, 1);
    setCentralWidget(central);

    navigate(0);
  }

  QWidget *createSidebar() {
    auto *sidebar = new QWidget(this);
    sidebar->setFixedWidth(220);
    sidebar->setStyleSheet(
        "background:#06160f; border-right:1px solid #123324;");

    auto *layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(12, 20, 12, 20);
    layout->setSpacing(4);

    // Brand
    auto *logoLbl = new QLabel("⬡", sidebar);
    logoLbl->setStyleSheet(
        "font-size:22px; color:#20e070; background:transparent;");
    auto *titleLbl = new QLabel("Server Control", sidebar);
    titleLbl->setStyleSheet("font-size:16px; font-weight:700; color:#e8fff2;"
                            " background:transparent;");
    auto *verLbl = new QLabel("v3.0", sidebar);
    verLbl->setStyleSheet(
        "font-size:10px; color:#8fbca5; background:transparent;");
    layout->addWidget(logoLbl);
    layout->addWidget(titleLbl);
    layout->addWidget(verLbl);
    layout->addSpacing(12);

    // Divider
    auto *div = new QFrame(sidebar);
    div->setFrameShape(QFrame::HLine);
    div->setStyleSheet("border:none; border-top:1px solid #123324;");
    div->setFixedHeight(1);
    layout->addWidget(div);
    layout->addSpacing(8);

    // Nav section label
    auto *secLbl = new QLabel("MANAGEMENT", sidebar);
    secLbl->setStyleSheet(
        "font-size:9px; font-weight:700; letter-spacing:0px;"
        " color:#8fbca5; background:transparent; padding:4px 8px 2px;");
    layout->addWidget(secLbl);

    struct NavEntry {
      QString icon;
      QString label;
    };
    const QList<NavEntry> items = {
        {"⚡", "Connection Requests"}, // 0
        {"▣", "This Machine"},         // 1
        {"≡", "Activity Log"},         // 2
        {"⊞", "Audit Log"},            // 3
    };

    m_navBtns.reserve(items.size());
    for (int i = 0; i < items.size(); ++i) {
      const auto &e = items[i];
      auto *btn = new QPushButton(sidebar);
      btn->setCheckable(true);
      btn->setText("  " + e.icon + "   " + e.label);
      btn->setFixedHeight(40);
      btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      btn->setStyleSheet(navBtnStyle());
      connect(btn, &QPushButton::clicked, this, [this, i] { navigate(i); });
      layout->addWidget(btn);
      m_navBtns.append(btn);
    }

    layout->addStretch();

    // Divider + status
    auto *div2 = new QFrame(sidebar);
    div2->setFrameShape(QFrame::HLine);
    div2->setStyleSheet("border:none; border-top:1px solid #123324;");
    div2->setFixedHeight(1);
    layout->addWidget(div2);
    layout->addSpacing(6);

    m_serverTraffic = new TrafficGraphWidget(sidebar);
    m_serverTraffic->setTitle("API Activity");
    m_serverTraffic->setFixedHeight(78);
    layout->addWidget(m_serverTraffic);
    layout->addSpacing(6);

    m_statusLabel = new QLabel("● Live", sidebar);
    m_statusLabel->setStyleSheet(
        "color:#20e070; font-size:11px; font-weight:600;"
        " background:transparent; padding:4px 8px;");
    layout->addWidget(m_statusLabel);

    auto *timer = new QTimer(sidebar);
    connect(timer, &QTimer::timeout, this, &ServerControlPanel::pollSidebar);
    timer->start(2000);
    pollSidebar();

    return sidebar;
  }

  void navigate(int idx) {
    m_stack->setCurrentIndex(idx);
    for (int i = 0; i < m_navBtns.size(); ++i) {
      m_navBtns[i]->setChecked(i == idx);
      m_navBtns[i]->setStyleSheet(navBtnStyle(i == idx));
    }
  }

  static QString navBtnStyle(bool active = false) {
    if (active) {
      return "QPushButton {"
             "  background:#10291c;"
             "  border:none; border-left:3px solid #20e070;"
             "  border-radius:6px; color:#e8fff2;"
             "  text-align:left; padding:0 10px;"
             "  font-weight:600; font-size:13px;"
             "}";
    }
    return "QPushButton {"
           "  background:transparent; border:none;"
           "  border-left:3px solid transparent;"
           "  border-radius:6px; color:#9fcab3;"
           "  text-align:left; padding:0 10px;"
           "  font-weight:500; font-size:13px;"
           "}"
           "QPushButton:hover { background:#10291c; color:#e8fff2; }"
           "QPushButton:checked {"
           "  background:#10291c; border-left-color:#20e070;"
           "  color:#e8fff2; font-weight:600;"
           "}";
  }

  void pollSidebar() {
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    m_api->getText(QString("/control/events?since_sequence=%1").arg(m_lastSeq),
                   [this, started](QString body, QString err) {
                     const qint64 elapsed =
                         qMax<qint64>(1, QDateTime::currentMSecsSinceEpoch() -
                                             started);
                     const double bps =
                         err.isEmpty()
                             ? body.toUtf8().size() * 1000.0 /
                                   static_cast<double>(elapsed)
                             : 0.0;
                     if (m_serverTraffic)
                       m_serverTraffic->addSample(bps);
                     m_statusLabel->setText(err.isEmpty() ? "● Live"
                                                           : "● Offline");
                     m_statusLabel->setStyleSheet(
                         QString("color:%1; font-size:11px; font-weight:600;"
                                 " background:transparent; padding:4px 8px;")
                             .arg(err.isEmpty() ? "#20e070" : "#ff5c7a"));
                     if (!err.isEmpty())
                       return;
                     QJsonParseError pe;
                     const auto doc =
                         QJsonDocument::fromJson(body.toUtf8(), &pe);
                     if (pe.error == QJsonParseError::NoError &&
                         doc.isObject()) {
                       const auto next =
                           static_cast<quint64>(
                               doc.object()
                                   .value("next_sequence")
                                   .toDouble(m_lastSeq));
                       if (next > m_lastSeq)
                         m_lastSeq = next;
                     }
                   });
  }

  std::unique_ptr<tsh::ApiClient> m_api;
  QStackedWidget *m_stack = nullptr;
  QLabel *m_statusLabel = nullptr;
  TrafficGraphWidget *m_serverTraffic = nullptr;
  quint64 m_lastSeq = 0;
  QList<QPushButton *> m_navBtns;

  ConnectionRequestWidget *m_connectionPage = nullptr;
  ServerSysInfoWidget *m_sysInfoPage = nullptr;
  ExecutionEventStreamWidget *m_activityPage = nullptr;
  AuditLogPanel *m_auditPage = nullptr;
};
