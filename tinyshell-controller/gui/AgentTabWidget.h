#pragma once

#include "ApiClient.h"
#include "DownloadManager.h"
#include "MutationHistoryPanel.h"
#include "MutationStatusWidget.h"
#include "SysteminfoWidget.h"
#include "TrafficGraphWidget.h"
#include "TshStyle.h"
#include <QAbstractItemView>
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSizePolicy>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

class PulsingApprovalPanel : public QFrame {
  Q_OBJECT
  Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor)
public:
  explicit PulsingApprovalPanel(QWidget *parent = nullptr) : QFrame(parent) {
    setBorderColor(TshStyle::ACCENT);
  }

  QColor borderColor() const { return m_borderColor; }

  void setBorderColor(const QColor &color) {
    m_borderColor = color;
    setStyleSheet(QStringLiteral(
                      "QFrame { background:%1; border:1px solid %2; "
                      "border-radius:8px; }")
                      .arg(TshStyle::BG_CARD.name(), m_borderColor.name()));
  }

private:
  QColor m_borderColor = TshStyle::ACCENT;
};


// ─────────────────────────────────────────────────────────────────────────────
//  AgentToastBar  —  slides in at top of agent tab for install notifications
// ─────────────────────────────────────────────────────────────────────────────
class AgentToastBar : public QFrame {
  Q_OBJECT
public:
  explicit AgentToastBar(QWidget *parent = nullptr) : QFrame(parent) {
    setObjectName(QStringLiteral("AgentToastBar"));
    setStyleSheet(QStringLiteral(
        "QFrame#AgentToastBar {"
        "  background: #0f1623;"
        "  border: 1px solid #1e2d45;"
        "  border-radius: 6px;"
        "  padding: 0px;"
        "}"));
    setFixedHeight(0);  // starts hidden

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 8, 0);
    layout->setSpacing(8);

    m_icon = new QLabel(this);
    m_icon->setFixedWidth(18);
    layout->addWidget(m_icon);

    m_text = new QLabel(this);
    m_text->setStyleSheet(QStringLiteral("background:transparent; color:%1; font-size:12px;")
                              .arg(TshStyle::TEXT_PRIMARY.name()));
    layout->addWidget(m_text, 1);

    m_time = new QLabel(this);
    m_time->setStyleSheet(QStringLiteral("background:transparent; color:%1; font-size:10px;")
                              .arg(TshStyle::TEXT_MUTED.name()));
    layout->addWidget(m_time);

    auto *close = new QPushButton(QStringLiteral("✕"), this);
    close->setFixedSize(18, 18);
    close->setStyleSheet(QStringLiteral(
        "QPushButton { background:transparent; color:%1; border:none; font-size:11px; }"
        "QPushButton:hover { color:%2; }")
                             .arg(TshStyle::TEXT_MUTED.name(),
                                  TshStyle::ACCENT_BRIGHT.name()));
    connect(close, &QPushButton::clicked, this, &AgentToastBar::dismiss);
    layout->addWidget(close);

    m_anim = new QPropertyAnimation(this, "maximumHeight", this);
    m_anim->setDuration(220);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
  }

  void showToast(const QString &icon, const QString &message, const QString &timestamp) {
    m_icon->setText(icon);
    m_text->setText(message);
    m_time->setText(timestamp);
    setMaximumHeight(0);
    setVisible(true);
    m_anim->stop();
    m_anim->setStartValue(0);
    m_anim->setEndValue(38);
    m_anim->start();
    // Auto-dismiss after 8 seconds
    QTimer::singleShot(8000, this, &AgentToastBar::dismiss);
  }

  void dismiss() {
    m_anim->stop();
    m_anim->setStartValue(maximumHeight());
    m_anim->setEndValue(0);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
      setVisible(false);
    }, Qt::SingleShotConnection);
    m_anim->start();
  }

private:
  QLabel *m_icon = nullptr;
  QLabel *m_text = nullptr;
  QLabel *m_time = nullptr;
  QPropertyAnimation *m_anim = nullptr;
};

class AgentTabWidget : public QWidget {
  Q_OBJECT
public:
  explicit AgentTabWidget(tsh::ApiClient *agentApi, const QString &agentId,
                          const QString &agentName,
                          QWidget *parent = nullptr)
      : QWidget(parent), m_agentApi(agentApi), m_agentId(agentId),
        m_agentName(agentName) {
    buildUi();

    auto *logTimer = new QTimer(this);
    connect(logTimer, &QTimer::timeout, this, &AgentTabWidget::pollLogs);
    logTimer->start(5000);
    pollLogs();
  }

signals:
  void downloadRequested(const DownloadManager::DownloadRecord &record);
  void renameRequested(const QString &agentId, const QString &newName);
  void approveRequested(const QString &agentId);
  void denyRequested(const QString &agentId);
  void deleteRequested(const QString &agentId);
  void installerRedownloadRequested(const QString &agentId);

public slots:
  void updateFromJson(const QJsonObject &agentObj) {
    const QString nextName =
        agentObj.value(QStringLiteral("agent_name")).toString(m_agentName);
    if (!nextName.isEmpty() && nextName != m_agentName) {
      m_agentName = nextName;
      m_nameLabel->setText(m_agentName);
      m_headerNameLabel->setText(m_agentName);
      m_nameEdit->setText(m_agentName);
    }

    const QString hostname =
        agentObj.value(QStringLiteral("hostname")).toString(QStringLiteral("-"));
    const QString lastSeen =
        agentObj.value(QStringLiteral("last_seen")).toString(QStringLiteral("-"));
    const QString trustState =
        agentObj.value(QStringLiteral("trust_state"))
            .toString(QStringLiteral("token_issued"));
    const QString controllerUrl =
        agentObj.value(QStringLiteral("controller_url")).toString();
    if (!controllerUrl.isEmpty()) {
      m_controllerUrl = controllerUrl;
      m_controllerUrlLabel->setText(
          QStringLiteral("Controller URL: %1").arg(m_controllerUrl));
    }
    const QString onlineState = statusFromLastSeen(lastSeen, trustState);
    const QString serviceStatus =
        agentObj.value(QStringLiteral("service_status")).toString();

    m_hostnameLabel->setText(QStringLiteral("Hostname: %1").arg(hostname));
    m_lastSeenLabel->setText(QStringLiteral("Last seen: %1").arg(lastSeen));
    m_headerNicknameLabel->setText(
        QStringLiteral("%1  ·  %2").arg(m_agentId, hostname));
    updateLiveBadge(serviceStatus == QStringLiteral("running") ||
                    onlineState == QStringLiteral("ONLINE"));
    if (m_systemInfo)
      m_systemInfo->updateFromJson(agentObj);
    if (m_mutationHistory) {
      m_mutationHistory->syncFromPayload(agentObj);
      updateMutationTabVisibility();
    }
    setBadge(m_statusBadge, onlineState,
             onlineState == QStringLiteral("ONLINE")   ? TshStyle::SUCCESS
             : onlineState == QStringLiteral("OFFLINE") ? TshStyle::DANGER
                                                         : TshStyle::WARNING);

    // ── Live anxiety status: "● Connecting... (attempt N)" ───────────────
    const int connectAttempt =
        agentObj.value(QStringLiteral("connect_attempt")).toInt(0);
    if (onlineState != QStringLiteral("ONLINE") && connectAttempt > 0) {
      m_connectAttemptLabel->setText(
          QStringLiteral("● Connecting... (attempt %1)").arg(connectAttempt));
      m_connectAttemptLabel->setVisible(true);
    } else if (onlineState == QStringLiteral("ONLINE")) {
      m_connectAttemptLabel->setText(QStringLiteral("● Online"));
      m_connectAttemptLabel->setStyleSheet(QStringLiteral(
          "color:%1; font-size:10px; font-family:monospace;")
                                               .arg(TshStyle::SUCCESS.name()));
      m_connectAttemptLabel->setVisible(true);
    }

    // ── Install event toast notification ─────────────────────────────────
    const QString installEvent =
        agentObj.value(QStringLiteral("install_event")).toString();
    const QString installEventTime =
        agentObj.value(QStringLiteral("install_event_time")).toString();
    if (!installEvent.isEmpty() && installEvent != m_lastInstallEvent) {
      m_lastInstallEvent = installEvent;
      if (installEvent == QStringLiteral("install_started")) {
        m_toastBar->showToast(
            QStringLiteral("⬇"),
            QStringLiteral("Installation started on this agent's machine"),
            installEventTime);
      } else if (installEvent == QStringLiteral("install_complete")) {
        m_toastBar->showToast(
            QStringLiteral("✓"),
            QStringLiteral("Installation complete — agent is now running"),
            installEventTime);
      }
    }

    QColor trustColor = TshStyle::TEXT_SECONDARY;
    if (trustState == QStringLiteral("pending_approval"))
      trustColor = TshStyle::WARNING;
    else if (trustState == QStringLiteral("approved"))
      trustColor = TshStyle::ACCENT;
    else if (trustState == QStringLiteral("token_expired"))
      trustColor = TshStyle::DANGER;
    setBadge(m_trustBadge, trustState, trustColor);

    updateInstallState(trustState);
    updateGauge(m_cpuBar, m_cpuPercentLabel,
                agentObj.value(QStringLiteral("cpu_percent")).toDouble());
    updateGauge(m_ramBar, m_ramPercentLabel,
                agentObj.value(QStringLiteral("mem_percent")).toDouble());

    const double diskTotal =
        agentObj.value(QStringLiteral("disk_total_bytes")).toDouble();
    const double diskUsed =
        agentObj.value(QStringLiteral("disk_used_bytes")).toDouble(0.0);
    const double diskPct = diskTotal > 0.0 ? (diskUsed / diskTotal) * 100.0 : 0.0;
    updateGauge(m_diskBar, m_diskPercentLabel, diskPct);
    if (diskTotal > 0.0) {
      m_diskPercentLabel->setText(QStringLiteral("%1 GB / %2 GB")
                                      .arg(diskUsed / 1073741824.0, 0, 'f', 1)
                                      .arg(diskTotal / 1073741824.0, 0, 'f', 1));
    } else {
      m_diskPercentLabel->setText(QStringLiteral("-"));
    }

    m_trafficGraph->addSample(1.0);
  }

  void setInstallerPath(const QString &path) { m_installerPath = path; }
  bool remoteRemovalComplete() const { return m_remoteRemovalComplete; }
  QString agentApiBaseUrl() const {
    return m_agentApi ? m_agentApi->baseUrl() : QString();
  }
  void setAgentApiBaseUrl(const QString &url) {
    if (m_agentApi)
      m_agentApi->setBaseUrl(url);
  }

protected:
  class RemoteUninstallWidget : public QFrame {
  public:
    explicit RemoteUninstallWidget(AgentTabWidget *owner)
        : QFrame(owner), m_owner(owner) {
      setStyleSheet(QStringLiteral(
          "QFrame { background:%1; border:1px solid %2; border-radius:8px; }")
                        .arg(TshStyle::BG_CARD.name(),
                             TshStyle::BORDER.name()));

      auto *layout = new QVBoxLayout(this);
      layout->setContentsMargins(16, 16, 16, 16);
      layout->setSpacing(12);

      auto *warning = new QLabel(
          QStringLiteral("⚠ Permanently removes agent from target machine. This cannot be undone."),
          this);
      warning->setWordWrap(true);
      warning->setStyleSheet(QStringLiteral("color:%1; font-weight:700;")
                                 .arg(TshStyle::DANGER.name()));
      layout->addWidget(warning);

      m_confirm = new QLineEdit(this);
      m_confirm->setPlaceholderText(QStringLiteral("Type agent ID to confirm"));
      m_confirm->setStyleSheet(inputStyle());
      layout->addWidget(m_confirm);

      auto *buttons = new QHBoxLayout;
      m_uninstall = new QPushButton(QStringLiteral("Uninstall (clean)"), this);
      m_uninstall->setProperty("role", QStringLiteral("danger"));
      m_forceKill =
          new QPushButton(QStringLiteral("Force Kill (emergency)"), this);
      m_forceKill->setStyleSheet(QStringLiteral(
          "QPushButton { background:%1; color:%2; border:1px solid %2; "
          "border-radius:7px; padding:7px 16px; font-weight:600; }"
          "QPushButton:hover { background:%3; }"
          "QPushButton:disabled { background:%1; color:%4; border-color:%5; }")
                                     .arg(TshStyle::BG_INPUT.name(),
                                          TshStyle::WARNING.name(),
                                          TshStyle::BG_HOVER.name(),
                                          TshStyle::TEXT_MUTED.name(),
                                          TshStyle::BORDER.name()));
      m_uninstall->setEnabled(false);
      m_forceKill->setEnabled(false);
      buttons->addWidget(m_uninstall);
      buttons->addWidget(m_forceKill);
      layout->addLayout(buttons);

      m_progress = new QPlainTextEdit(this);
      m_progress->setReadOnly(true);
      QFont mono(QStringLiteral("JetBrains Mono"));
      mono.setStyleHint(QFont::Monospace);
      m_progress->setFont(mono);
      m_progress->setStyleSheet(monoEditStyle());
      m_progress->hide();
      layout->addWidget(m_progress, 1);

      m_pollTimer = new QTimer(this);
      connect(m_pollTimer, &QTimer::timeout, this,
              [this] { pollProgress(); });
      connect(m_confirm, &QLineEdit::textChanged, this,
              [this](const QString &text) {
                const bool valid = text == m_owner->m_agentId;
                m_uninstall->setEnabled(valid);
                m_forceKill->setEnabled(valid);
              });
      connect(m_uninstall, &QPushButton::clicked, this,
              [this] { startCleanUninstall(); });
      connect(m_forceKill, &QPushButton::clicked, this,
              [this] { sendForceKill(); });
    }

  private:
    void appendProgress(const QString &line) {
      m_progress->show();
      m_progress->appendPlainText(
          QStringLiteral("[%1] %2")
              .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")),
                   line));
      m_progress->verticalScrollBar()->setValue(
          m_progress->verticalScrollBar()->maximum());
    }

    void startCleanUninstall() {
      m_uninstall->setEnabled(false);
      m_forceKill->setEnabled(false);
      QJsonObject body;
      body.insert(QStringLiteral("confirm"), m_owner->m_agentId);
      m_owner->m_agentApi->postJson(QStringLiteral("/control/agent/uninstall"), body,
                                    [this](QString, QString err) {
                                 if (!err.isEmpty()) {
                                   appendProgress(
                                       QStringLiteral("Uninstall failed: %1")
                                           .arg(err));
                                   return;
                                 }
                                 appendProgress(
                                     QStringLiteral("UNINSTALL_STARTED"));
                                 m_pollTimer->start(500);
                               });
    }

    void sendForceKill() {
      m_uninstall->setEnabled(false);
      m_forceKill->setEnabled(false);
      const QByteArray body =
          "command=forcekill&agent_id=" +
          QUrl::toPercentEncoding(m_owner->m_agentId);
      m_owner->m_agentApi->postForm(QStringLiteral("/exec"), body,
                                    [this](QString body, QString err) {
                                 appendProgress(
                                     err.isEmpty()
                                         ? extractExecOutput(body).trimmed()
                                         : QStringLiteral("Force kill failed: %1")
                                               .arg(err));
                               });
    }

    void pollProgress() {
      const QString endpoint =
          QStringLiteral("/control/events?since_sequence=%1").arg(m_lastSeq);
      m_owner->m_agentApi->getText(endpoint, [this](QString body, QString err) {
        if (!err.isEmpty())
          return;
        QJsonParseError parseError;
        const QJsonDocument doc =
            QJsonDocument::fromJson(body.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject())
          return;
        const QJsonObject root = doc.object();
        const QJsonArray events = root.value(QStringLiteral("events")).toArray();
        for (const QJsonValue &value : events) {
          const QJsonObject event = value.toObject();
          const QString worker = event.value(QStringLiteral("worker")).toString();
          const QString detail = event.value(QStringLiteral("detail")).toString();
          const QString state = event.value(QStringLiteral("state")).toString();
          if (worker != m_owner->m_agentId &&
              !detail.contains(m_owner->m_agentId) &&
              !state.startsWith(QStringLiteral("STEP:")) &&
              state != QStringLiteral("REMOVAL_COMPLETE"))
            continue;
          const QString message = state.startsWith(QStringLiteral("STEP:")) ||
                                          state == QStringLiteral("REMOVAL_COMPLETE")
                                      ? state
                                      : detail;
          if (message.isEmpty() || m_seen.contains(message))
            continue;
          m_seen.insert(message);
          appendProgress(message);
          if (message == QStringLiteral("REMOVAL_COMPLETE")) {
            m_pollTimer->stop();
            appendProgress(
                QStringLiteral("✓ Agent fully removed from target machine."));
            QTimer::singleShot(1500, m_owner, [owner = m_owner] {
              owner->m_remoteRemovalComplete = true;
              emit owner->deleteRequested(owner->m_agentId);
            });
          }
        }
        const double next = root.value(QStringLiteral("next_sequence")).toDouble();
        if (next >= 0)
          m_lastSeq = static_cast<quint64>(next);
      });
    }

    AgentTabWidget *m_owner = nullptr;
    QLineEdit *m_confirm = nullptr;
    QPushButton *m_uninstall = nullptr;
    QPushButton *m_forceKill = nullptr;
    QPlainTextEdit *m_progress = nullptr;
    QTimer *m_pollTimer = nullptr;
    QSet<QString> m_seen;
    quint64 m_lastSeq = 0;
  };

private:
  void buildUi() {
    // Vertical wrapper: toast bar on top, main content below
    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    m_toastBar = new AgentToastBar(this);
    outerLayout->addWidget(m_toastBar);

    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("agentHeader"));
    header->setStyleSheet(QStringLiteral(
                              "QWidget#agentHeader { background:%1; "
                              "border-bottom:1px solid %2; }")
                              .arg(TshStyle::BG_BASE.name(), TshStyle::BORDER.name()));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(28, 18, 28, 16);
    headerLayout->setSpacing(12);
    auto *nameBlock = new QVBoxLayout;
    nameBlock->setContentsMargins(0, 0, 0, 0);
    nameBlock->setSpacing(4);
    m_headerNameLabel = new QLabel(m_agentName, header);
    m_headerNameLabel->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:16px; font-weight:600; color:%1;")
                                         .arg(TshStyle::TEXT_PRIMARY.name()));
    m_headerNicknameLabel = new QLabel(m_agentId, header);
    m_headerNicknameLabel->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:11px; color:%1; font-family:'JetBrains Mono','Fira Code',monospace;")
                                             .arg(TshStyle::TEXT_SECONDARY.name()));
    nameBlock->addWidget(m_headerNameLabel);
    nameBlock->addWidget(m_headerNicknameLabel);
    headerLayout->addLayout(nameBlock);
    headerLayout->addStretch();
    m_liveBadge = new QLabel(QStringLiteral("● LIVE"), header);
    m_liveBadge->setStyleSheet(QStringLiteral(
        "QLabel { background:#22c55e18; border:1px solid #22c55e55; "
        "color:#22c55e; font-size:9px; font-weight:700; padding:3px 8px; "
        "border-radius:10px; letter-spacing:1px; }"));
    m_liveBadge->hide();
    m_liveBadgeEffect = new QGraphicsOpacityEffect(m_liveBadge);
    m_liveBadge->setGraphicsEffect(m_liveBadgeEffect);
    m_liveBadgePulse = new QPropertyAnimation(m_liveBadgeEffect, "opacity", this);
    m_liveBadgePulse->setDuration(2000);
    m_liveBadgePulse->setEasingCurve(QEasingCurve::OutCubic);
    m_liveBadgePulse->setStartValue(1.0);
    m_liveBadgePulse->setKeyValueAt(0.5, 0.4);
    m_liveBadgePulse->setEndValue(1.0);
    m_liveBadgePulse->setLoopCount(-1);
    headerLayout->addWidget(m_liveBadge);
    outerLayout->addWidget(header);

    auto *contentWidget = new QWidget(this);
    contentWidget->setObjectName(QStringLiteral("agentContent"));
    contentWidget->setStyleSheet(QStringLiteral("QWidget#agentContent { background:%1; }")
                                     .arg(TshStyle::BG_BASE.name()));
    outerLayout->addWidget(contentWidget, 1);

    auto *root = new QHBoxLayout(contentWidget);
    root->setContentsMargins(24, 24, 24, 24);
    root->setSpacing(18);

    auto *leftScroll = new QScrollArea(contentWidget);
    leftScroll->setWidgetResizable(true);
    leftScroll->setFrameShape(QFrame::NoFrame);
    leftScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    leftScroll->setMinimumWidth(310);
    leftScroll->setMaximumWidth(310);
    leftScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background:%1; border:none; }"
        "QScrollArea > QWidget { background:%1; }")
                                  .arg(TshStyle::BG_BASE.name()));
    leftScroll->viewport()->setStyleSheet(QStringLiteral("background:%1;")
                                              .arg(TshStyle::BG_BASE.name()));

    auto *leftColumn = new QWidget(leftScroll);
    leftColumn->setFixedWidth(300);
    leftColumn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    auto *leftLayout = new QVBoxLayout(leftColumn);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(14);

    leftLayout->addWidget(buildIdentityCard());
    leftLayout->addWidget(buildInstallStatusPanel());
    leftLayout->addWidget(buildResourcePanel());

    m_trafficGraph = new TrafficGraphWidget(leftColumn);
    m_trafficGraph->setTitle(QStringLiteral("Incoming data rate"));
    m_trafficGraph->setMinimumHeight(190);
    m_trafficGraph->setMaximumHeight(230);
    leftLayout->addWidget(m_trafficGraph);

    leftLayout->addStretch();

    auto *removeButton = new QPushButton(QStringLiteral("Remove agent"), leftColumn);
    removeButton->setProperty("role", QStringLiteral("danger"));
    removeButton->setFixedHeight(36);
    connect(removeButton, &QPushButton::clicked, this, [this] {
      const QMessageBox::StandardButton answer = QMessageBox::question(
          this, QStringLiteral("Remove agent"),
          QStringLiteral("Remove agent %1? This will revoke its token and delete its record.")
              .arg(m_agentName),
          QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel);
      if (answer == QMessageBox::Yes)
        emit deleteRequested(m_agentId);
    });
    leftLayout->addWidget(removeButton);
    leftScroll->setWidget(leftColumn);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildTerminalTab(), QStringLiteral("Terminal"));
    m_tabs->addTab(buildLogsTab(), QStringLiteral("Logs"));
    m_tabs->addTab(buildFilesTab(), QStringLiteral("Files"));
    m_systemInfo = new SystemInfoWidget(m_tabs);
    m_tabs->addTab(m_systemInfo, QStringLiteral("System"));
    m_tabs->addTab(new RemoteUninstallWidget(this),
                   QStringLiteral("Remove Agent"));
    m_mutationPage = new QWidget(m_tabs);
    auto *mutationLayout = new QVBoxLayout(m_mutationPage);
    mutationLayout->setContentsMargins(0, 0, 0, 0);
    mutationLayout->setSpacing(10);
    m_mutationStatus = new MutationStatusWidget(m_agentApi, m_mutationPage);
    m_mutationHistory = new MutationHistoryPanel(m_mutationPage);
    mutationLayout->addWidget(m_mutationStatus);
    mutationLayout->addWidget(m_mutationHistory, 1);
    m_mutationTabIndex = m_tabs->addTab(m_mutationPage, QStringLiteral("Mutations"));
    m_tabs->setTabVisible(m_mutationTabIndex, false);
    connect(m_mutationStatus, &MutationStatusWidget::activeChanged, this,
            &AgentTabWidget::updateMutationTabVisibility);
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabWidget::pane { background:transparent; border:none; }"
        "QTabBar::tab { background:transparent; color:%1; border:none; "
        "padding:10px 18px; font-weight:600; }"
        "QTabBar::tab:selected { color:%2; border-bottom:2px solid %3; }"
        "QTabBar::tab:hover:!selected { color:%4; }")
                              .arg(TshStyle::TEXT_MUTED.name(),
                                   TshStyle::TEXT_PRIMARY.name(),
                                   TshStyle::ACCENT.name(),
                                   TshStyle::TEXT_SECONDARY.name()));

    auto *divider = new QFrame(contentWidget);
    divider->setObjectName(QStringLiteral("agentDivider"));
    divider->setFrameShape(QFrame::VLine);
    divider->setStyleSheet(QStringLiteral(
        "QFrame#agentDivider { background: #1e2d45; width: 1px; border: none; }"));

    root->addWidget(leftScroll);
    root->addWidget(divider);
    root->addWidget(m_tabs, 1);
  }

  QWidget *buildIdentityCard() {
    auto *card = makeCard(this);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    auto *nameRow = new QHBoxLayout;
    m_nameLabel = new QLabel(m_agentName, card);
    m_nameLabel->setStyleSheet(QStringLiteral(
                                   "background:transparent; font-size:18px; font-weight:700; color:%1;")
                                   .arg(TshStyle::TEXT_PRIMARY.name()));
    m_nameEdit = new QLineEdit(m_agentName, card);
    m_nameEdit->hide();
    m_nameEdit->setStyleSheet(inputStyle());
    auto *editButton = new QPushButton(QStringLiteral("✎"), card);
    editButton->setFixedSize(30, 30);
    connect(editButton, &QPushButton::clicked, this, &AgentTabWidget::beginRename);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, &AgentTabWidget::finishRename);
    connect(m_nameEdit, &QLineEdit::editingFinished, this, &AgentTabWidget::finishRename);
    nameRow->addWidget(m_nameLabel, 1);
    nameRow->addWidget(m_nameEdit, 1);
    nameRow->addWidget(editButton);
    layout->addLayout(nameRow);

    m_agentIdLabel = new QLabel(m_agentId, card);
    m_agentIdLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_agentIdLabel->setStyleSheet(QStringLiteral(
                                      "background:transparent; font-size:12px; color:%1; "
                                      "font-family:'JetBrains Mono','Courier New',monospace;")
                                      .arg(TshStyle::TEXT_SECONDARY.name()));
    layout->addWidget(m_agentIdLabel);

    m_hostnameLabel = smallText(QStringLiteral("Hostname: -"), card);
    m_lastSeenLabel = smallText(QStringLiteral("Last seen: -"), card);
    layout->addWidget(m_hostnameLabel);
    layout->addWidget(m_lastSeenLabel);

    auto *statusRow = new QVBoxLayout;
    statusRow->setSpacing(4);
    m_statusBadge = new QLabel(QStringLiteral("PENDING"), card);
    m_trustBadge = new QLabel(QStringLiteral("token_issued"), card);
    setBadge(m_statusBadge, QStringLiteral("PENDING"), TshStyle::WARNING);
    setBadge(m_trustBadge, QStringLiteral("token_issued"),
             TshStyle::TEXT_SECONDARY);
    statusRow->addWidget(m_statusBadge);
    statusRow->addWidget(m_trustBadge);
    layout->addLayout(statusRow);

    m_connectAttemptLabel = new QLabel(this);
    m_connectAttemptLabel->setStyleSheet(QStringLiteral(
        "background:transparent; color:%1; font-size:10px; font-family:monospace;")
                                             .arg(TshStyle::TEXT_SECONDARY.name()));
    m_connectAttemptLabel->setVisible(false);
    layout->addWidget(m_connectAttemptLabel);
    return card;
  }

  QWidget *buildInstallStatusPanel() {
    auto *holder = new QWidget(this);
    auto *layout = new QVBoxLayout(holder);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    m_waitingPanel = makeStatusPanel(TshStyle::WARNING,
                                     QStringLiteral("⏳"),
                                     QStringLiteral("Waiting for agent to install and connect"));
    const QList<QLabel *> waitingLabels = m_waitingPanel->findChildren<QLabel *>();
    if (!waitingLabels.isEmpty())
      m_waitingTextLabel = waitingLabels.first();
    auto *waitingLayout = qobject_cast<QVBoxLayout *>(m_waitingPanel->layout());
    m_redownloadButton =
        new QPushButton(QStringLiteral("↓ Re-download installer.sh"), m_waitingPanel);
    m_controllerUrlLabel =
        smallText(QStringLiteral("Controller URL: -"), m_waitingPanel);
    auto *testReachability =
        new QPushButton(QStringLiteral("Test reachability"), m_waitingPanel);
    connect(testReachability, &QPushButton::clicked, this,
            &AgentTabWidget::testReachability);
    connect(m_redownloadButton, &QPushButton::clicked, this,
            [this] { emit installerRedownloadRequested(m_agentId); });
    waitingLayout->addWidget(m_controllerUrlLabel);
    waitingLayout->addWidget(testReachability);
    waitingLayout->addWidget(m_redownloadButton);

    m_approvalPanel = new PulsingApprovalPanel(holder);
    auto *approvalLayout = new QVBoxLayout(m_approvalPanel);
    approvalLayout->setContentsMargins(14, 12, 14, 12);
    approvalLayout->setSpacing(10);
    auto *approvalText = new QLabel(
        QStringLiteral("📡 Agent connected — waiting for your approval"),
        m_approvalPanel);
    approvalText->setWordWrap(true);
    approvalText->setStyleSheet(QStringLiteral("color:%1; font-weight:700;")
                                    .arg(TshStyle::ACCENT.name()));
    auto *approvalButtons = new QHBoxLayout;
    auto *accept = new QPushButton(QStringLiteral("✓ Accept"), m_approvalPanel);
    auto *deny = new QPushButton(QStringLiteral("✗ Deny"), m_approvalPanel);
    accept->setProperty("role", QStringLiteral("success"));
    deny->setProperty("role", QStringLiteral("danger"));
    connect(accept, &QPushButton::clicked, this,
            [this] { emit approveRequested(m_agentId); });
    connect(deny, &QPushButton::clicked, this,
            [this] { emit denyRequested(m_agentId); });
    approvalButtons->addWidget(accept);
    approvalButtons->addWidget(deny);
    approvalLayout->addWidget(approvalText);
    approvalLayout->addLayout(approvalButtons);

    m_approvalPulse = new QPropertyAnimation(m_approvalPanel, "borderColor", this);
    m_approvalPulse->setDuration(900);
    m_approvalPulse->setStartValue(TshStyle::BORDER);
    m_approvalPulse->setEndValue(TshStyle::ACCENT);
    m_approvalPulse->setLoopCount(-1);

    layout->addWidget(m_waitingPanel);
    layout->addWidget(m_approvalPanel);
    return holder;
  }

  QWidget *buildResourcePanel() {
    auto *card = makeCard(this);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("RESOURCES"), card);
    title->setStyleSheet(QStringLiteral(
                             "font-size:11px; font-weight:700; color:%1;")
                             .arg(TshStyle::TEXT_SECONDARY.name()));
    layout->addWidget(title);

    m_cpuBar = new QProgressBar(card);
    m_ramBar = new QProgressBar(card);
    m_diskBar = new QProgressBar(card);
    m_cpuPercentLabel = smallText(QStringLiteral("0%"), card);
    m_ramPercentLabel = smallText(QStringLiteral("0%"), card);
    m_diskPercentLabel = smallText(QStringLiteral("-"), card);
    addGaugeRow(layout, QStringLiteral("CPU %"), m_cpuBar, m_cpuPercentLabel);
    addGaugeRow(layout, QStringLiteral("RAM %"), m_ramBar, m_ramPercentLabel);
    addGaugeRow(layout, QStringLiteral("Disk"), m_diskBar, m_diskPercentLabel);
    updateGauge(m_cpuBar, m_cpuPercentLabel, 0.0);
    updateGauge(m_ramBar, m_ramPercentLabel, 0.0);
    updateGauge(m_diskBar, m_diskPercentLabel, 0.0);
    return card;
  }

  QWidget *buildTerminalTab() {
    auto *page = new QWidget(m_tabs);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    m_terminalOutput = new QPlainTextEdit(page);
    m_terminalOutput->setReadOnly(true);
    m_terminalOutput->setStyleSheet(monoEditStyle());
    layout->addWidget(m_terminalOutput, 1);

    auto *row = new QHBoxLayout;
    m_terminalInput = new QLineEdit(page);
    m_terminalInput->installEventFilter(this);
    auto *runButton = new QPushButton(QStringLiteral("Run"), page);
    runButton->setProperty("role", QStringLiteral("primary"));
    connect(runButton, &QPushButton::clicked, this, &AgentTabWidget::runTerminalCommand);
    connect(m_terminalInput, &QLineEdit::returnPressed, this,
            &AgentTabWidget::runTerminalCommand);
    row->addWidget(m_terminalInput, 1);
    row->addWidget(runButton);
    layout->addLayout(row);
    return page;
  }

  QWidget *buildLogsTab() {
    auto *page = new QWidget(m_tabs);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    auto *top = new QHBoxLayout;
    top->addStretch();
    auto *clear = new QPushButton(QStringLiteral("Clear"), page);
    connect(clear, &QPushButton::clicked, this, [this] {
      m_logsOutput->clear();
      m_seenLogLines.clear();
    });
    top->addWidget(clear);
    layout->addLayout(top);
    m_logsOutput = new QPlainTextEdit(page);
    m_logsOutput->setReadOnly(true);
    m_logsOutput->setStyleSheet(monoEditStyle());
    layout->addWidget(m_logsOutput, 1);
    return page;
  }

  QWidget *buildFilesTab() {
    auto *page = new QWidget(m_tabs);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto *top = new QHBoxLayout;
    m_pathInput = new QLineEdit(QStringLiteral("/home"), page);
    auto *listButton = new QPushButton(QStringLiteral("List"), page);
    listButton->setProperty("role", QStringLiteral("primary"));
    connect(listButton, &QPushButton::clicked, this, &AgentTabWidget::listFiles);
    top->addWidget(m_pathInput, 1);
    top->addWidget(listButton);
    layout->addLayout(top);

    m_fileStatus = smallText(QString(), page);
    m_fileStatus->setText(QStringLiteral(
        "File listing uses the selected API host. Remote call-home file transfer "
        "needs a command channel before deployment."));
    layout->addWidget(m_fileStatus);

    m_filesTable = new QTableWidget(0, 5, page);
    m_filesTable->setHorizontalHeaderLabels(
        {QStringLiteral("Name"), QStringLiteral("Size"),
         QStringLiteral("Modified"), QStringLiteral("Type"),
         QStringLiteral("Actions")});
    m_filesTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_filesTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_filesTable->verticalHeader()->hide();
    m_filesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_filesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_filesTable->setShowGrid(false);
    layout->addWidget(m_filesTable, 1);
    return page;
  }

  bool eventFilter(QObject *object, QEvent *event) override {
    if (object == m_terminalInput && event->type() == QEvent::KeyPress) {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->key() == Qt::Key_Up) {
        if (m_historyIndex + 1 < m_commandHistory.size()) {
          ++m_historyIndex;
          m_terminalInput->setText(m_commandHistory[m_historyIndex]);
        }
        return true;
      }
      if (key->key() == Qt::Key_Down) {
        if (m_historyIndex > 0) {
          --m_historyIndex;
          m_terminalInput->setText(m_commandHistory[m_historyIndex]);
        } else {
          m_historyIndex = -1;
          m_terminalInput->clear();
        }
        return true;
      }
    }
    return QWidget::eventFilter(object, event);
  }

  void beginRename() {
    m_nameLabel->hide();
    m_nameEdit->show();
    m_nameEdit->setText(m_agentName);
    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
  }

  void finishRename() {
    if (!m_nameEdit->isVisible())
      return;
    const QString newName = m_nameEdit->text().trimmed();
    m_nameEdit->hide();
    m_nameLabel->show();
    if (!newName.isEmpty() && newName != m_agentName) {
      m_agentName = newName;
      m_nameLabel->setText(newName);
      emit renameRequested(m_agentId, newName);
    } else {
      m_nameEdit->setText(m_agentName);
    }
  }

  void updateInstallState(const QString &trustState) {
    const bool waiting = trustState == QStringLiteral("token_issued") ||
                         trustState == QStringLiteral("token_expired");
    const bool approval = trustState == QStringLiteral("pending_approval");
    m_waitingPanel->setVisible(waiting);
    m_approvalPanel->setVisible(approval);
    if (waiting && m_waitingTextLabel) {
      m_waitingTextLabel->setText(
          trustState == QStringLiteral("token_expired")
              ? QStringLiteral("⏳ Token expired — re-download installer")
              : QStringLiteral("⏳ Waiting for agent to install and connect"));
    }
    if (approval) {
      if (m_approvalPulse->state() != QAbstractAnimation::Running)
        m_approvalPulse->start();
    } else {
      m_approvalPulse->stop();
      m_approvalPanel->setBorderColor(TshStyle::ACCENT);
    }
  }

  void updateLiveBadge(bool live) {
    if (!m_liveBadge || !m_liveBadgePulse)
      return;
    m_liveBadge->setVisible(live);
    if (live) {
      if (m_liveBadgePulse->state() != QAbstractAnimation::Running)
        m_liveBadgePulse->start();
    } else {
      m_liveBadgePulse->stop();
      if (m_liveBadgeEffect)
        m_liveBadgeEffect->setOpacity(1.0);
    }
  }

  void runTerminalCommand() {
    const QString command = m_terminalInput->text().trimmed();
    if (command.isEmpty())
      return;
    m_terminalInput->clear();
    m_commandHistory.prepend(command);
    while (m_commandHistory.size() > 100)
      m_commandHistory.removeLast();
    m_historyIndex = -1;

    appendTerminal(QStringLiteral("$ %1").arg(command));
    if (!confirmRemoteCommand(command)) {
      appendTerminal(QStringLiteral("[cancelled]"));
      return;
    }

    const QByteArray body =
        "command=" + QUrl::toPercentEncoding(command) +
        "&agent_id=" + QUrl::toPercentEncoding(m_agentId);
    m_agentApi->postForm(QStringLiteral("/exec"), body, [this](QString body, QString err) {
      if (!err.isEmpty()) {
        appendTerminal(err);
        return;
      }
      appendTerminal(extractExecOutput(body));
    });
  }

  void pollLogs() {
    const QString endpoint =
        QStringLiteral("/control/events?since_sequence=%1").arg(m_lastLogSequence);
    m_agentApi->getText(endpoint, [this](QString body, QString err) {
      if (!err.isEmpty())
        return;

      QJsonParseError parseError;
      const QJsonDocument doc = QJsonDocument::fromJson(body.toUtf8(), &parseError);
      if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return;

      const QJsonObject root = doc.object();
      if (root.value(QStringLiteral("events_lost")).toBool(false) &&
          !m_eventsLostWarningShown) {
        m_eventsLostWarningShown = true;
        m_logsOutput->appendPlainText(
            QStringLiteral("[warning] Some execution events were missed; "
                           "showing oldest events still buffered."));
      }
      const QJsonArray events = root.value(QStringLiteral("events")).toArray();
      for (const QJsonValue &value : events) {
        const QJsonObject event = value.toObject();
        const QString worker = event.value(QStringLiteral("worker")).toString();
        const QString user = event.value(QStringLiteral("user")).toString();
        const QString command = event.value(QStringLiteral("command")).toString();
        const QString detail = event.value(QStringLiteral("detail")).toString();
        if (worker != m_agentId && user != m_agentId && user != m_agentName &&
            !detail.contains(m_agentId) && !detail.contains(m_agentName))
          continue;

        const QString line = QStringLiteral("[%1] %2 %3 %4 %5")
                                 .arg(event.value(QStringLiteral("timestamp")).toString(),
                                      event.value(QStringLiteral("type")).toString(),
                                      event.value(QStringLiteral("state")).toString(),
                                      command,
                                      detail)
                                 .trimmed();
        if (m_seenLogLines.contains(line))
          continue;
        m_seenLogLines.insert(line);
        m_logsOutput->appendPlainText(line);
      }
      const double next = root.value(QStringLiteral("next_sequence")).toDouble();
      if (next >= 0)
        m_lastLogSequence = static_cast<quint64>(next);
      m_logsOutput->verticalScrollBar()->setValue(
          m_logsOutput->verticalScrollBar()->maximum());
    });
  }

  void testReachability() {
    m_fileStatus->setText(QString());
    m_agentApi->getText(QStringLiteral("/control/health"), [this](QString, QString err) {
      const QString result =
          err.isEmpty()
              ? QStringLiteral("Agent API is reachable from this GUI.")
              : QStringLiteral("Agent API check failed: %1").arg(err);
      m_controllerUrlLabel->setText(result);
    });
  }

  void listFiles() {
    const QString path = m_pathInput->text().trimmed().isEmpty()
                             ? QStringLiteral("/home")
                             : m_pathInput->text().trimmed();
    m_currentPath = path;
    m_fileStatus->setText(QStringLiteral("Listing..."));
    const QString command = QStringLiteral("ls -la ") + shellQuote(path);
    const QByteArray requestBody =
        "command=" + QUrl::toPercentEncoding(command) +
        "&agent_id=" + QUrl::toPercentEncoding(m_agentId);
    m_agentApi->postForm(QStringLiteral("/exec"), requestBody, [this](QString body, QString err) {
      if (!err.isEmpty()) {
        m_fileStatus->setText(err);
        return;
      }
      renderLsOutput(extractExecOutput(body));
    });
  }

  void downloadFile(const QString &name) {
    const QString remotePath = joinRemotePath(m_currentPath, name);
    m_fileStatus->setText(QStringLiteral("Downloading..."));
    const QString command = QStringLiteral("cat ") + shellQuote(remotePath);
    const QByteArray requestBody =
        "command=" + QUrl::toPercentEncoding(command) +
        "&agent_id=" + QUrl::toPercentEncoding(m_agentId);
    m_agentApi->postForm(QStringLiteral("/exec"), requestBody, [this, name](QString body, QString err) {
      if (!err.isEmpty()) {
        m_fileStatus->setText(err);
        return;
      }
      const QByteArray content = extractExecOutput(body).toUtf8();
      const QString path = DownloadManager::saveAgentFile(m_agentName, name, content);
      if (path.isEmpty()) {
        m_fileStatus->setText(QStringLiteral("Save failed"));
        return;
      }
      DownloadManager::DownloadRecord record;
      record.filename = QFileInfo(path).fileName();
      record.agentName = m_agentName;
      record.type = QStringLiteral("file");
      record.sizeBytes = content.size();
      record.downloadedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
      record.localPath = path;
      record.state = QStringLiteral("ok");
      m_fileStatus->setText(QStringLiteral("Saved"));
      emit downloadRequested(record);
    });
  }

  void renderLsOutput(const QString &output) {
    m_filesTable->setRowCount(0);
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
      if (line.startsWith(QStringLiteral("total ")))
        continue;
      const QStringList parts =
          line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
      if (parts.size() < 9)
        continue;
      const QString permissions = parts[0];
      const QString size = parts[4];
      const QString modified =
          QStringLiteral("%1 %2 %3").arg(parts[5], parts[6], parts[7]);
      const QString name = parts.mid(8).join(QStringLiteral(" "));
      if (name == QStringLiteral(".") || name == QStringLiteral(".."))
        continue;
      const bool isDir = permissions.startsWith(QLatin1Char('d'));
      const int row = m_filesTable->rowCount();
      m_filesTable->insertRow(row);
      setFileItem(row, 0, name);
      setFileItem(row, 1, size);
      setFileItem(row, 2, modified);
      setFileItem(row, 3, isDir ? QStringLiteral("dir") : QStringLiteral("file"));
      if (!isDir) {
        auto *button = new QPushButton(QStringLiteral("↓"), m_filesTable);
        button->setFixedWidth(34);
        button->setProperty("role", QStringLiteral("primary"));
        connect(button, &QPushButton::clicked, this,
                [this, name] { downloadFile(name); });
        m_filesTable->setCellWidget(row, 4, button);
      }
    }
    m_fileStatus->setText(QStringLiteral("%1 item(s)").arg(m_filesTable->rowCount()));
  }

  void appendTerminal(const QString &text) {
    m_terminalOutput->appendPlainText(text);
    m_terminalOutput->verticalScrollBar()->setValue(
        m_terminalOutput->verticalScrollBar()->maximum());
  }

  bool confirmRemoteCommand(const QString &command) {
    if (m_remoteCommandApproved)
      return true;

    const auto answer = QMessageBox::warning(
        this, QStringLiteral("Confirm remote command"),
        QStringLiteral("Execute this command on agent <b>%1</b>?<br><br>"
                       "<code>%2</code><br><br>"
                       "TinyShell will remember this approval for this agent "
                       "until you close the GUI.")
            .arg(m_agentName.toHtmlEscaped(), command.toHtmlEscaped()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    m_remoteCommandApproved = answer == QMessageBox::Yes;
    return m_remoteCommandApproved;
  }

  void addGaugeRow(QVBoxLayout *layout, const QString &title, QProgressBar *bar,
                   QLabel *valueLabel) {
    auto *row = new QHBoxLayout;
    auto *name = smallText(title, this);
    name->setFixedWidth(52);
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueLabel->setMinimumWidth(86);
    bar->setRange(0, 100);
    bar->setTextVisible(false);
    bar->setFixedHeight(12);
    row->addWidget(name);
    row->addWidget(bar, 1);
    row->addWidget(valueLabel);
    layout->addLayout(row);
  }

  void updateGauge(QProgressBar *bar, QLabel *label, double value) {
    const int percent = qBound(0, static_cast<int>(value + 0.5), 100);
    const QColor chunk = percent < 60   ? TshStyle::ACCENT
                         : percent < 85 ? TshStyle::WARNING
                                        : TshStyle::DANGER;
    bar->setValue(percent);
    if (label != m_diskPercentLabel)
      label->setText(QStringLiteral("%1%").arg(percent));
    bar->setStyleSheet(QStringLiteral(
                           "QProgressBar { background:%1; border-radius:4px; "
                           "border:none; }"
                           "QProgressBar::chunk { background:%2; "
                           "border-radius:4px; }")
                           .arg(TshStyle::BG_INPUT.name(), chunk.name()));
  }

  void updateMutationTabVisibility() {
    const bool visible =
        (m_mutationStatus && m_mutationStatus->isVisible()) ||
        (m_mutationHistory && m_mutationHistory->hasHistory());
    if (m_tabs && m_mutationTabIndex >= 0)
      m_tabs->setTabVisible(m_mutationTabIndex, visible);
  }

  void setFileItem(int row, int column, const QString &text) {
    auto *item =
        new QTableWidgetItem(text.isEmpty() ? QStringLiteral("-") : text);
    item->setForeground(TshStyle::TEXT_PRIMARY);
    m_filesTable->setItem(row, column, item);
  }

  static QFrame *makeCard(QWidget *parent) {
    auto *card = new QFrame(parent);
    card->setStyleSheet(QStringLiteral(
                            "QFrame { background:%1; border:1px solid %2; "
                            "border-radius:8px; }")
                            .arg(TshStyle::BG_CARD.name(),
                                 TshStyle::BORDER.name()));
    return card;
  }

  static QFrame *makeStatusPanel(const QColor &color, const QString &icon,
                                 const QString &text) {
    auto *panel = makeCard(nullptr);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);
    auto *label = new QLabel(icon + QStringLiteral(" ") + text, panel);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color:%1; font-weight:700;")
                             .arg(color.name()));
    layout->addWidget(label);
    return panel;
  }

  static QLabel *smallText(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("background:transparent; color:%1; font-size:12px;")
                             .arg(TshStyle::TEXT_SECONDARY.name()));
    label->setWordWrap(true);
    return label;
  }

  static void setBadge(QLabel *label, const QString &text, const QColor &color) {
    label->setText(text);
    label->setStyleSheet(QStringLiteral(
                             "QLabel { background:%1; color:%2; border:1px solid %2; "
                             "border-radius:10px; padding:4px 10px; "
                             "font-weight:600; }")
                             .arg(TshStyle::BG_INPUT.name(), color.name()));
  }

  static QString inputStyle() {
    return QStringLiteral(
               "QLineEdit { background:%1; color:%2; border:1px solid %3; "
               "border-radius:7px; padding:7px 11px; }"
               "QLineEdit:focus { border-color:%4; }")
        .arg(TshStyle::BG_INPUT.name(), TshStyle::TEXT_PRIMARY.name(),
             TshStyle::BORDER.name(), TshStyle::ACCENT.name());
  }

  static QString monoEditStyle() {
    return QStringLiteral(
               "QPlainTextEdit { background:%1; color:%2; border:1px solid %3; "
               "border-radius:8px; padding:12px; "
               "font-family:'JetBrains Mono','Courier New',monospace; }")
        .arg(TshStyle::BG_BASE.name(), TshStyle::TEXT_PRIMARY.name(),
             TshStyle::BORDER.name());
  }

  static QString shellQuote(QString value) {
    value.replace(QLatin1Char('\''), QStringLiteral("'\"'\"'"));
    return QStringLiteral("'") + value + QStringLiteral("'");
  }

  static QString joinRemotePath(const QString &dir, const QString &file) {
    if (dir.endsWith(QLatin1Char('/')))
      return dir + file;
    return dir + QStringLiteral("/") + file;
  }

  static QString extractExecOutput(const QString &body) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(body.toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject obj = doc.object();
      if (obj.contains(QStringLiteral("output")))
        return obj.value(QStringLiteral("output")).toString();
      if (obj.contains(QStringLiteral("error")))
        return obj.value(QStringLiteral("error")).toString();
    }
    return body;
  }

  static QString statusFromLastSeen(const QString &lastSeen,
                                    const QString &trustState) {
    if (trustState == QStringLiteral("token_issued") ||
        trustState == QStringLiteral("pending_approval"))
      return QStringLiteral("PENDING");
    const QDateTime seen = QDateTime::fromString(lastSeen, Qt::ISODate);
    if (!seen.isValid())
      return QStringLiteral("OFFLINE");
    const qint64 age = seen.secsTo(QDateTime::currentDateTime());
    if (age >= 0 && age < 120)
      return QStringLiteral("ONLINE");
    return QStringLiteral("OFFLINE");
  }

  tsh::ApiClient *m_agentApi = nullptr;
  QString m_agentId;
  QString m_agentName;
  QString m_installerPath;
  QString m_currentPath = QStringLiteral("/home");
  QString m_controllerUrl;
  bool m_remoteRemovalComplete = false;

  AgentToastBar *m_toastBar = nullptr;   // install event notification bar
  QString m_lastInstallEvent;            // track last seen install_event
  QLabel *m_nameLabel = nullptr;
  QLabel *m_headerNameLabel = nullptr;
  QLabel *m_headerNicknameLabel = nullptr;
  QLabel *m_liveBadge = nullptr;
  QGraphicsOpacityEffect *m_liveBadgeEffect = nullptr;
  QPropertyAnimation *m_liveBadgePulse = nullptr;
  QLineEdit *m_nameEdit = nullptr;
  QLabel *m_agentIdLabel = nullptr;
  QLabel *m_hostnameLabel = nullptr;
  QLabel *m_lastSeenLabel = nullptr;
  QLabel *m_statusBadge = nullptr;
  QLabel *m_trustBadge = nullptr;
  QLabel *m_connectAttemptLabel = nullptr;  // "● Connecting... (attempt N)"
  QLabel *m_controllerUrlLabel = nullptr;
  QLabel *m_waitingTextLabel = nullptr;
  QFrame *m_waitingPanel = nullptr;
  PulsingApprovalPanel *m_approvalPanel = nullptr;
  QPropertyAnimation *m_approvalPulse = nullptr;
  QPushButton *m_redownloadButton = nullptr;
  QProgressBar *m_cpuBar = nullptr;
  QProgressBar *m_ramBar = nullptr;
  QProgressBar *m_diskBar = nullptr;
  QLabel *m_cpuPercentLabel = nullptr;
  QLabel *m_ramPercentLabel = nullptr;
  QLabel *m_diskPercentLabel = nullptr;
  TrafficGraphWidget *m_trafficGraph = nullptr;
  QTabWidget *m_tabs = nullptr;
  SystemInfoWidget *m_systemInfo = nullptr;
  QWidget *m_mutationPage = nullptr;
  MutationStatusWidget *m_mutationStatus = nullptr;
  MutationHistoryPanel *m_mutationHistory = nullptr;
  int m_mutationTabIndex = -1;
  bool m_remoteCommandApproved = false;

  QPlainTextEdit *m_terminalOutput = nullptr;
  QLineEdit *m_terminalInput = nullptr;
  QStringList m_commandHistory;
  int m_historyIndex = -1;

  QPlainTextEdit *m_logsOutput = nullptr;
  QSet<QString> m_seenLogLines;
  quint64 m_lastLogSequence = 0;
  bool m_eventsLostWarningShown = false;

  QLineEdit *m_pathInput = nullptr;
  QLabel *m_fileStatus = nullptr;
  QTableWidget *m_filesTable = nullptr;
};
