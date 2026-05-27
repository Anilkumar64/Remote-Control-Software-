#pragma once

#include "../BondKeeper.h"
#include "../config/tsh_config.h"
#include "AgentTabWidget.h"
#include "ApiClient.h"
#include "CreateAgentDialog.h"
#include "DashboardWidget.h"
#include "DownloadManager.h"
#include "DownloadsWidget.h"
#include "TerminalWidget.h"
#include "TrafficGraphWidget.h"
#include "TshStyle.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMap>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QSslCertificate>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWidget>
#include <limits>

enum class BondState { SYNCED, RECENTLY_DISCONNECTED, ABSENT, CRITICAL };

class AgentSidebarRow : public QWidget {
  Q_OBJECT
public:
  explicit AgentSidebarRow(const QString &agentId, const QString &agentName,
                           QWidget *parent = nullptr)
      : QWidget(parent), m_agentId(agentId) {
    m_fullName = agentName;
    setFixedHeight(48);
    setMouseTracking(true);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 3, 4, 3);
    layout->setSpacing(8);

    m_dot = new QLabel(QStringLiteral("●"), this);
    m_dot->setFixedWidth(12);
    m_dot->setStyleSheet(
        QStringLiteral("color:%1;").arg(TshStyle::DANGER.name()));
    m_dotEffect = new QGraphicsOpacityEffect(m_dot);
    m_dot->setGraphicsEffect(m_dotEffect);
    m_dotPulse = new QPropertyAnimation(m_dotEffect, "opacity", this);
    m_dotPulse->setDuration(1800);
    m_dotPulse->setEasingCurve(QEasingCurve::OutCubic);
    m_dotPulse->setStartValue(1.0);
    m_dotPulse->setKeyValueAt(0.5, 0.55);
    m_dotPulse->setEndValue(1.0);
    m_dotPulse->setLoopCount(-1);

    m_bondDot = new QLabel(this);
    m_bondDot->setFixedSize(4, 4);
    setBondStrength(BondState::SYNCED);

    m_warningBadge = new QLabel(QStringLiteral("!"), this);
    m_warningBadge->setAlignment(Qt::AlignCenter);
    m_warningBadge->setFixedSize(16, 16);
    m_warningBadge->setStyleSheet(
        QStringLiteral("QLabel { background:#FBBF24; color:#111827; "
                       "border-radius:8px; font-weight:800; }"));
    m_warningBadge->setToolTip(
        QStringLiteral("This agent may be unreachable - TURN relay not "
                       "configured. Rebuild with TURN enabled."));
    m_warningBadge->hide();

    auto *nameBlock = new QWidget(this);
    auto *nameBlockLayout = new QVBoxLayout(nameBlock);
    nameBlockLayout->setContentsMargins(0, 0, 0, 0);
    nameBlockLayout->setSpacing(1);

    m_name = new QLabel(agentName, nameBlock);
    m_name->setFixedWidth(150);
    m_name->setStyleSheet(QStringLiteral("color:%1; font-weight:600;")
                              .arg(TshStyle::TEXT_PRIMARY.name()));

    m_statusText = new QLabel(QStringLiteral(""), nameBlock);
    m_statusText->setStyleSheet(
        QStringLiteral("color:%1; font-size:10px; font-family:'JetBrains "
                       "Mono','Fira Code',monospace;")
            .arg(TshStyle::TEXT_SECONDARY.name()));
    nameBlockLayout->addWidget(m_name);
    nameBlockLayout->addWidget(m_statusText);

    m_remove = new QPushButton(QStringLiteral("✕"), this);
    m_remove->setFixedSize(24, 24);
    m_remove->hide();
    m_remove->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; "
                       "border:none; padding:0; font-weight:700; }"
                       "QPushButton:hover { background:%2; color:%3; "
                       "border-radius:12px; }")
            .arg(TshStyle::TEXT_SECONDARY.name(), TshStyle::BG_INPUT.name(),
                 TshStyle::DANGER.name()));
    connect(m_remove, &QPushButton::clicked, this,
            [this] { emit removeClicked(m_agentId); });

    layout->addWidget(m_dot);
    layout->addWidget(m_bondDot);
    layout->addWidget(nameBlock, 1);
    layout->addWidget(m_warningBadge);
    layout->addWidget(m_remove);
    applyStyle();
  }

  QLabel *dotLabel() const { return m_dot; }

  void setStatusText(const QString &text) {
    m_statusText->setText(text);
    m_statusText->setVisible(!text.isEmpty());
  }

  void setServiceStatus(const QString &serviceStatus, const QString &detail) {
    if (serviceStatus == QStringLiteral("running")) {
      setDot(TshStyle::SUCCESS, true);
      setStatusText(detail.isEmpty() ? QStringLiteral("Online") : detail);
    } else if (serviceStatus == QStringLiteral("pending_install") ||
               serviceStatus == QStringLiteral("installing")) {
      setDot(TshStyle::WARNING, true);
      setStatusText(QStringLiteral("Awaiting install…"));
    } else {
      setDot(TshStyle::DANGER, false);
      setStatusText(QStringLiteral("Offline"));
    }
  }

  void setBondStrength(BondState state) {
    QColor color = TshStyle::SUCCESS;
    if (state == BondState::RECENTLY_DISCONNECTED)
      color = QColor(QStringLiteral("#FBBF24"));
    else if (state == BondState::ABSENT)
      color = QColor(QStringLiteral("#F59E0B"));
    else if (state == BondState::CRITICAL)
      color = TshStyle::DANGER;
    if (m_bondDot) {
      m_bondDot->setStyleSheet(
          QStringLiteral("QLabel { background:%1; border-radius:2px; }")
              .arg(color.name()));
    }
  }

  void setAgentName(const QString &name) {
    m_name->setText(
        m_name->fontMetrics().elidedText(name, Qt::ElideRight, 160));
    m_fullName = name;
  }

  QString agentName() const { return m_fullName; }

  void setActive(bool active) {
    m_active = active;
    applyStyle();
  }

  void setNatTraversalRisk(const QString &risk) {
    m_warningBadge->setVisible(risk == QStringLiteral("turn_missing"));
  }

signals:
  void clicked(const QString &agentId);
  void removeClicked(const QString &agentId);

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (m_remove->geometry().contains(event->pos())) {
      QWidget::mousePressEvent(event);
      return;
    }
    emit clicked(m_agentId);
  }

  bool event(QEvent *event) override {
    if (event->type() == QEvent::Enter) {
      m_hover = true;
      m_remove->show();
      applyStyle();
    } else if (event->type() == QEvent::Leave) {
      m_hover = false;
      m_remove->hide();
      applyStyle();
    }
    return QWidget::event(event);
  }

private:
  void applyStyle() {
    const QString background = m_active  ? QStringLiteral("#162032")
                               : m_hover ? QStringLiteral("#0f1623")
                                         : QStringLiteral("transparent");
    const QString border = m_active  ? TshStyle::ACCENT.name()
                           : m_hover ? QStringLiteral("#3b82f655")
                                     : QStringLiteral("transparent");
    setStyleSheet(
        QStringLiteral(
            "AgentSidebarRow { background:%1; border-left:3px solid %2; "
            "border-radius:6px; }")
            .arg(background, border));
  }

  void setDot(const QColor &color, bool pulse) {
    m_dot->setStyleSheet(QStringLiteral("color:%1;").arg(color.name()));
    if (pulse) {
      if (m_dotPulse->state() != QAbstractAnimation::Running)
        m_dotPulse->start();
    } else {
      m_dotPulse->stop();
      m_dotEffect->setOpacity(1.0);
    }
  }

  QString m_agentId;
  QString m_fullName;
  bool m_hover = false;
  bool m_active = false;
  QLabel *m_dot = nullptr;
  QLabel *m_bondDot = nullptr;
  QLabel *m_warningBadge = nullptr;
  QLabel *m_name = nullptr;
  QLabel *m_statusText = nullptr; // "attempt N" shown below name
  QPushButton *m_remove = nullptr;
  QGraphicsOpacityEffect *m_dotEffect = nullptr;
  QPropertyAnimation *m_dotPulse = nullptr;
};

class MainToastBar : public QFrame {
  Q_OBJECT
public:
  explicit MainToastBar(QWidget *parent = nullptr) : QFrame(parent) {
    setObjectName(QStringLiteral("MainToastBar"));
    setMaximumHeight(0);
    setVisible(false);
    setStyleSheet(
        QStringLiteral(
            "QFrame#MainToastBar { background:%1; border:1px solid %2; "
            "border-radius:8px; }")
            .arg(TshStyle::BG_CARD.name(), TshStyle::BORDER_HOVER.name()));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 8, 10, 4);
    root->setSpacing(6);
    auto *row = new QHBoxLayout;
    row->setSpacing(10);
    m_icon = new QLabel(QStringLiteral("✓"), this);
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setFixedSize(24, 24);
    m_icon->setStyleSheet(QStringLiteral("background:%1; color:#ffffff; "
                                         "border-radius:12px; font-weight:800;")
                              .arg(TshStyle::ACCENT.name()));
    m_text = new QLabel(this);
    m_text->setStyleSheet(
        QStringLiteral("font-size:13px; color:%1; font-weight:600;")
            .arg(TshStyle::TEXT_PRIMARY.name()));
    auto *close = new QPushButton(QStringLiteral("✕"), this);
    close->setFixedSize(24, 24);
    close->setStyleSheet(QStringLiteral("QPushButton { background:transparent; "
                                        "border:none; color:%1; padding:0; }"
                                        "QPushButton:hover { color:%2; }")
                             .arg(TshStyle::TEXT_SECONDARY.name(),
                                  TshStyle::ACCENT_BRIGHT.name()));
    connect(close, &QPushButton::clicked, this, &MainToastBar::dismiss);
    row->addWidget(m_icon);
    row->addWidget(m_text, 1);
    row->addWidget(close);
    m_countdown = new QProgressBar(this);
    m_countdown->setRange(0, 100);
    m_countdown->setTextVisible(false);
    m_countdown->setFixedHeight(3);
    root->addLayout(row);
    root->addWidget(m_countdown);

    m_slide = new QPropertyAnimation(this, "maximumHeight", this);
    m_slide->setDuration(280);
    m_slide->setEasingCurve(QEasingCurve::OutCubic);
  }
  void showToast(const QString &message) {
    m_text->setText(message);
    m_countdown->setValue(100);
    setVisible(true);
    m_slide->stop();
    m_slide->setStartValue(maximumHeight());
    m_slide->setEndValue(48);
    m_slide->start();

    if (m_drain)
      m_drain->deleteLater();
    m_drain = new QVariantAnimation(this);
    m_drain->setDuration(8000);
    m_drain->setStartValue(100);
    m_drain->setEndValue(0);
    connect(m_drain, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
              m_countdown->setValue(value.toInt());
            });
    connect(m_drain, &QVariantAnimation::finished, this,
            &MainToastBar::dismiss);
    m_drain->start();
  }

public slots:
  void dismiss() {
    if (m_drain)
      m_drain->stop();
    m_slide->stop();
    m_slide->setStartValue(maximumHeight());
    m_slide->setEndValue(0);
    connect(
        m_slide, &QPropertyAnimation::finished, this,
        [this] {
          if (maximumHeight() == 0)
            setVisible(false);
        },
        Qt::SingleShotConnection);
    m_slide->start();
  }

private:
  QLabel *m_icon = nullptr;
  QLabel *m_text = nullptr;
  QProgressBar *m_countdown = nullptr;
  QPropertyAnimation *m_slide = nullptr;
  QVariantAnimation *m_drain = nullptr;
};

class AbsentAgentsPanel : public QWidget {
  Q_OBJECT
public:
  explicit AbsentAgentsPanel(QWidget *parent = nullptr) : QWidget(parent) {
    setVisible(false);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    m_list = new QWidget(this);
    m_layout = new QVBoxLayout(m_list);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(6);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMaximumHeight(170);
    scroll->setWidget(m_list);
    root->addWidget(scroll);
    m_refresh = new QTimer(this);
    connect(m_refresh, &QTimer::timeout, this,
            &AbsentAgentsPanel::refreshDurations);
    m_refresh->start(10000);
  }

public slots:
  void addAbsentAgent(const QString &agentId, const QString &agentName) {
    if (m_cards.contains(agentId)) {
      setVisible(true);
      return;
    }
    auto *card = new QFrame(m_list);
    card->setObjectName(QStringLiteral("AbsentAgentCard"));
    card->setProperty("agent_id", agentId);
    card->setProperty("agent_name", agentName);
    card->setProperty("first_absent", QDateTime::currentDateTimeUtc());
    card->setStyleSheet(cardStyle(TshStyle::BG_CARD));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(3);
    auto *top = new QHBoxLayout;
    auto *dot = new QLabel(card);
    dot->setFixedSize(8, 8);
    dot->setStyleSheet(QStringLiteral(
        "QLabel { background:#F59E0B; border-radius:4px; }"));
    auto *effect = new QGraphicsOpacityEffect(dot);
    dot->setGraphicsEffect(effect);
    auto *pulse = new QPropertyAnimation(effect, "opacity", card);
    pulse->setDuration(1500);
    pulse->setStartValue(0.3);
    pulse->setKeyValueAt(0.5, 1.0);
    pulse->setEndValue(0.3);
    pulse->setLoopCount(-1);
    pulse->start();
    auto *name = new QLabel(agentName, card);
    name->setStyleSheet(QStringLiteral("font-weight:700; color:%1;")
                            .arg(TshStyle::TEXT_PRIMARY.name()));
    auto *duration = new QLabel(QStringLiteral("1 min"), card);
    duration->setObjectName(QStringLiteral("duration"));
    duration->setStyleSheet(QStringLiteral("color:%1; font-size:11px;")
                                .arg(TshStyle::WARNING.name()));
    top->addWidget(dot);
    top->addWidget(name, 1);
    top->addWidget(duration);
    layout->addLayout(top);
    auto *lastSeen = smallLine(QStringLiteral("Last seen: -"), card);
    lastSeen->setObjectName(QStringLiteral("last_seen"));
    auto *endpoint = smallLine(QStringLiteral("Endpoint: -"), card);
    endpoint->setObjectName(QStringLiteral("endpoint"));
    auto *attempts = smallLine(QStringLiteral("Reach-out attempts: 0"), card);
    attempts->setObjectName(QStringLiteral("attempts"));
    layout->addWidget(lastSeen);
    layout->addWidget(endpoint);
    layout->addWidget(attempts);
    m_layout->addWidget(card);
    m_cards.insert(agentId, card);
    setVisible(true);
  }

  void onAgentReconnected(const QString &agentId, const QString &) {
    auto *card = m_cards.value(agentId, nullptr);
    if (!card)
      return;
    auto *flash = new QVariantAnimation(card);
    flash->setDuration(800);
    flash->setStartValue(QColor(QStringLiteral("#10B981")));
    flash->setEndValue(TshStyle::BG_CARD);
    connect(flash, &QVariantAnimation::valueChanged, card,
            [card](const QVariant &value) {
              card->setStyleSheet(cardStyle(value.value<QColor>()));
            });
    connect(flash, &QVariantAnimation::finished, this, [this, agentId, card] {
      m_cards.remove(agentId);
      m_layout->removeWidget(card);
      card->deleteLater();
      setVisible(!m_cards.isEmpty());
    });
    flash->start(QAbstractAnimation::DeleteWhenStopped);
  }

private:
  static QLabel *smallLine(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("color:%1; font-size:10px;")
                             .arg(TshStyle::TEXT_SECONDARY.name()));
    return label;
  }

  static QString cardStyle(const QColor &color) {
    return QStringLiteral("QFrame#AbsentAgentCard { background:%1; "
                          "border:1px solid %2; border-radius:8px; }")
        .arg(color.name(), TshStyle::BORDER.name());
  }

  void refreshDurations() {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = m_cards.begin(); it != m_cards.end(); ++it) {
      QFrame *card = it.value();
      const QDateTime first =
          card->property("first_absent").toDateTime().toUTC();
      const qint64 seconds = first.secsTo(now);
      auto *duration = card->findChild<QLabel *>(QStringLiteral("duration"));
      if (duration)
        duration->setText(QStringLiteral("%1 hrs %2 min")
                              .arg(seconds / 3600)
                              .arg((seconds % 3600) / 60));
    }
  }

  QWidget *m_list = nullptr;
  QVBoxLayout *m_layout = nullptr;
  QTimer *m_refresh = nullptr;
  QMap<QString, QFrame *> m_cards;
};

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  explicit MainWindow(
      QWidget *parent = nullptr,
      const QString &apiUrl = QStringLiteral("https://127.0.0.1:8080"),
      const QString &apiToken = {})
      : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("TinyShell  ·  Control Panel"));
    setMinimumSize(1200, 740);
    resize(1440, 900);
    ensureControllerId();

    m_api = new tsh::ApiClient(this);
    m_api->setBaseUrl(apiUrl);
    m_controllerApiToken = apiToken.trimmed();
    if (!m_controllerApiToken.isEmpty())
      m_api->setToken(m_controllerApiToken);
    m_controllerUrl = initialControllerUrl(apiUrl);
    m_bond_keeper = new BondKeeper(m_api, this);

    buildUi();
    setStyleSheet(TshStyle::appStyleSheet());
    connect(m_bond_keeper, &BondKeeper::agentBecameAbsent, m_absent_panel,
            &AbsentAgentsPanel::addAbsentAgent);
    connect(m_bond_keeper, &BondKeeper::agentReconnected, m_absent_panel,
            &AbsentAgentsPanel::onAgentReconnected);
    connect(m_bond_keeper, &BondKeeper::agentReconnected, this,
            [this](const QString &id, const QString &summary) {
              const QString name = m_agents.contains(id) ? m_agents[id].agentName : id;
              showToast(QStringLiteral("Agent %1 is back. %2").arg(name, summary));
            });
    connect(m_bond_keeper, &BondKeeper::syncComplete, this,
            [this](const QString &id, const QString &summary) {
              showToast(QStringLiteral("Agent %1 fully synced. %2").arg(id, summary));
            });
    m_bond_keeper->start();

    auto *clockTimer = new QTimer(this);
    connect(clockTimer, &QTimer::timeout, this, [this] {
      if (m_statusClock)
        m_statusClock->setText(QDateTime::currentDateTime().toString(
            QStringLiteral("ddd dd MMM yyyy  hh:mm:ss")));
    });
    clockTimer->start(1000);
  }

protected:
  bool eventFilter(QObject *obj, QEvent *ev) override {
    if (!m_locked && m_idleTimer) {
      switch (ev->type()) {
      case QEvent::MouseMove:
      case QEvent::MouseButtonPress:
      case QEvent::KeyPress:
      case QEvent::Wheel:
        m_idleTimer->start(kIdleTimeoutMs); // reset on any activity
        break;
      default:
        break;
      }
    }
    return QMainWindow::eventFilter(obj, ev);
  }

  void resizeEvent(QResizeEvent *ev) override {
    QMainWindow::resizeEvent(ev);
    if (m_lockOverlay)
      m_lockOverlay->setGeometry(rect());
  }

private:
  void setupIdleLock() {
    m_lockOverlay = new QWidget(this);
    m_lockOverlay->setObjectName(QStringLiteral("lockOverlay"));
    m_lockOverlay->setStyleSheet(
        QStringLiteral("QWidget#lockOverlay { background: rgba(10,14,24,0.96); }"));
    m_lockOverlay->hide();
    m_lockOverlay->setGeometry(rect());

    auto *col = new QVBoxLayout(m_lockOverlay);
    col->setAlignment(Qt::AlignCenter);
    col->setSpacing(16);

    auto *icon = new QLabel(QStringLiteral("🔒"), m_lockOverlay);
    icon->setAlignment(Qt::AlignCenter);
    icon->setStyleSheet(QStringLiteral("font-size:48px;"));
    col->addWidget(icon);

    auto *label = new QLabel(
        QStringLiteral("Session locked — enter PIN to unlock"), m_lockOverlay);
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(QStringLiteral("color:#94a3b8; font-size:14px;"));
    col->addWidget(label);

    m_lockPin = new QLineEdit(m_lockOverlay);
    m_lockPin->setEchoMode(QLineEdit::Password);
    m_lockPin->setPlaceholderText(QStringLiteral("PIN"));
    m_lockPin->setMaxLength(32);
    m_lockPin->setFixedWidth(220);
    m_lockPin->setAlignment(Qt::AlignCenter);
    m_lockPin->setStyleSheet(lockPinStyle(false));
    col->addWidget(m_lockPin, 0, Qt::AlignCenter);

    auto *unlockBtn = new QPushButton(QStringLiteral("Unlock"), m_lockOverlay);
    unlockBtn->setFixedWidth(220);
    unlockBtn->setStyleSheet(
        QStringLiteral("QPushButton { background:#1d4ed8; color:#fff; border:none;"
                       " border-radius:6px; padding:8px; font-size:14px; }"
                       "QPushButton:hover { background:#2563eb; }"));
    col->addWidget(unlockBtn, 0, Qt::AlignCenter);

    const QString expectedPin = QString::fromLocal8Bit(qgetenv("TSH_GUI_PIN"));
    auto doUnlock = [this, expectedPin]() {
      const QString entered = m_lockPin->text();
      if (entered.isEmpty())
        return;
      if (!expectedPin.isEmpty() && entered != expectedPin) {
        m_lockPin->clear();
        m_lockPin->setStyleSheet(lockPinStyle(true));
        QTimer::singleShot(800, m_lockPin,
                           [this]() { m_lockPin->setStyleSheet(lockPinStyle(false)); });
        return;
      }
      m_locked = false;
      m_lockPin->clear();
      m_lockOverlay->hide();
      m_idleTimer->start(kIdleTimeoutMs);
    };

    connect(unlockBtn, &QPushButton::clicked, this, doUnlock);
    connect(m_lockPin, &QLineEdit::returnPressed, this, doUnlock);

    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
      if (m_locked)
        return;
      m_locked = true;
      m_lockOverlay->setGeometry(rect());
      m_lockOverlay->raise();
      m_lockOverlay->show();
      m_lockPin->setFocus();
    });
    m_idleTimer->start(kIdleTimeoutMs);
  }

  static QString lockPinStyle(bool error) {
    return QStringLiteral(
               "QLineEdit { background:#1e293b; color:%1; border:1px solid %2;"
               " border-radius:6px; padding:8px 12px; font-size:14px; }")
        .arg(error ? QStringLiteral("#ef4444") : QStringLiteral("#e2e8f0"),
             error ? QStringLiteral("#ef4444") : QStringLiteral("#334155"));
  }

  struct AgentEntry {
    QString agentId;
    QString agentName;
    QString installerPath;
    QString token;
    QString expiresAt;
    QString permissions;
    QString previousTrustState;
    QString previousInstallEvent;
    QString previousServiceStatus;
    QJsonObject cachedJson;
    tsh::ApiClient *agentApi = nullptr;
    QString publicIp;
    AgentTabWidget *tab = nullptr;
    QWidget *sidebarRow = nullptr;
    QLabel *dotLabel = nullptr;
    int stackIndex = -1;
  };

  void buildUi() {
    auto *central = new QWidget(this);
    central->setObjectName(QStringLiteral("centralRoot"));
    central->setStyleSheet(
        QStringLiteral("QWidget#centralRoot { background:%1; }")
            .arg(TshStyle::BG_BASE.name()));
    auto *main = new QHBoxLayout(central);
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);
    setCentralWidget(central);

    auto *sidebar = new QFrame(central);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(220);
    auto *sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(12, 16, 12, 12);
    sideLayout->setSpacing(6);

    auto *brandText = new QLabel(QStringLiteral("⬡ TinyShell"), sidebar);
    brandText->setStyleSheet(
        QStringLiteral(
            "font-size:15px; font-weight:700; color:%1; padding:2px 4px 10px;")
            .arg(TshStyle::ACCENT.name()));
    sideLayout->addWidget(brandText);
    sideLayout->addWidget(makeDivider(sidebar));
    sideLayout->addWidget(sectionLabel(QStringLiteral("NAVIGATION"), sidebar));

    m_dashboardButton =
        navButton(QStringLiteral("⊞"), QStringLiteral("Dashboard"), sidebar);
    m_terminalButton =
        navButton(QStringLiteral(">_"), QStringLiteral("Terminal"), sidebar);
    m_downloadsButton =
        navButton(QStringLiteral("↓"), QStringLiteral("Downloads"), sidebar);
    sideLayout->addWidget(m_dashboardButton);
    sideLayout->addWidget(m_terminalButton);
    sideLayout->addWidget(m_downloadsButton);
    connect(m_dashboardButton, &QPushButton::clicked, this,
            [this] { navigate(0); });
    connect(m_terminalButton, &QPushButton::clicked, this,
            [this] { navigate(1); });
    connect(m_downloadsButton, &QPushButton::clicked, this,
            [this] { navigate(2); });

    sideLayout->addSpacing(10);
    sideLayout->addWidget(sectionLabel(QStringLiteral("CONTROLLER"), sidebar));
    m_controllerUrlInput = new QLineEdit(m_controllerUrl, sidebar);
    m_controllerUrlInput->setPlaceholderText(
        QStringLiteral("https://controller.example:8080"));
    m_controllerUrlInput->setStyleSheet(
        QStringLiteral(
            "QLineEdit { background:%1; color:%2; border:1px solid %3; "
            "border-radius:8px; padding:8px; }")
            .arg(TshStyle::BG_INPUT.name(), TshStyle::TEXT_PRIMARY.name(),
                 TshStyle::BORDER.name()));
    sideLayout->addWidget(m_controllerUrlInput);
    auto *controllerUrlApply =
        new QPushButton(QStringLiteral("Update URL"), sidebar);
    controllerUrlApply->setFixedHeight(34);
    controllerUrlApply->setProperty("class", QStringLiteral("secondary"));
    sideLayout->addWidget(controllerUrlApply);
    connect(controllerUrlApply, &QPushButton::clicked, this,
            &MainWindow::applyControllerUrl);
    connect(m_controllerUrlInput, &QLineEdit::returnPressed, this,
            &MainWindow::applyControllerUrl);

    m_newAgentContainer = new QWidget(sidebar);
    m_newAgentContainer->setFixedHeight(38);
    auto *newAgentLayout = new QHBoxLayout(m_newAgentContainer);
    newAgentLayout->setContentsMargins(0, 0, 0, 0);
    newAgentLayout->setSpacing(8);
    m_newAgentButton =
        new QPushButton(QStringLiteral("＋ New Agent"), m_newAgentContainer);
    m_newAgentButton->setProperty("class", QStringLiteral("primary"));
    m_newAgentButton->setFixedHeight(36);
    auto *settingsButton =
        new QPushButton(QStringLiteral("⚙"), m_newAgentContainer);
    settingsButton->setFixedSize(36, 36);
    settingsButton->setToolTip(QStringLiteral("Settings"));
    m_pendingBadge = new QLabel(QStringLiteral("0"), m_newAgentContainer);
    m_pendingBadge->setAlignment(Qt::AlignCenter);
    m_pendingBadge->setFixedSize(20, 20);
    m_pendingBadge->setStyleSheet(
        QStringLiteral("QLabel { background:%1; color:%2; "
                       "border-radius:10px; font-size:11px; "
                       "font-weight:800; }")
            .arg(TshStyle::DANGER.name(), TshStyle::TEXT_PRIMARY.name()));
    m_pendingBadge->hide();
    newAgentLayout->addWidget(m_newAgentButton, 1);
    newAgentLayout->addWidget(settingsButton);
    m_pendingBadge->raise();
    connect(m_newAgentButton, &QPushButton::clicked, this,
            &MainWindow::showNewAgentModal);

    sideLayout->addSpacing(10);
    sideLayout->addWidget(sectionLabel(QStringLiteral("AGENTS"), sidebar));
    m_noAgentsLabel = new QLabel(
        QStringLiteral("No agents yet.\nClick + New Agent to begin."), sidebar);
    m_noAgentsLabel->setAlignment(Qt::AlignCenter);
    m_noAgentsLabel->setWordWrap(true);
    m_noAgentsLabel->setStyleSheet(
        QStringLiteral("color: #334155; font-size: 11px; padding: 16px 8px;"));
    sideLayout->addWidget(m_noAgentsLabel);
    m_absent_panel = new AbsentAgentsPanel(sidebar);
    sideLayout->addWidget(m_absent_panel);
    m_agentListWidget = new QWidget(sidebar);
    m_agentListWidget->setObjectName(QStringLiteral("agentList"));
    m_agentListWidget->setStyleSheet(
        QStringLiteral("QWidget#agentList { background:%1; }")
            .arg(TshStyle::BG_SIDEBAR.name()));
    m_agentListLayout = new QVBoxLayout(m_agentListWidget);
    m_agentListLayout->setContentsMargins(0, 0, 0, 0);
    m_agentListLayout->setSpacing(4);
    auto *agentScroll = new QScrollArea(sidebar);
    agentScroll->setObjectName(QStringLiteral("agentScroll"));
    agentScroll->setWidgetResizable(true);
    agentScroll->setFrameShape(QFrame::NoFrame);
    agentScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    agentScroll->setWidget(m_agentListWidget);
    agentScroll->setStyleSheet(
        QStringLiteral(
            "QScrollArea#agentScroll { background:%1; border:none; }"
            "QScrollArea#agentScroll > QWidget { background:%1; border:none; }")
            .arg(TshStyle::BG_SIDEBAR.name()));
    agentScroll->viewport()->setStyleSheet(
        QStringLiteral("background:%1;").arg(TshStyle::BG_SIDEBAR.name()));
    sideLayout->addWidget(agentScroll, 1);
    sideLayout->addStretch();
    sideLayout->addWidget(makeDivider(sidebar));
    sideLayout->addWidget(m_newAgentContainer);
    main->addWidget(sidebar);

    m_contentHost = new QWidget(central);
    m_contentHost->setObjectName(QStringLiteral("contentHost"));
    m_contentHost->setStyleSheet(
        QStringLiteral("QWidget#contentHost { background:%1; }")
            .arg(TshStyle::BG_BASE.name()));
    auto *contentLayout = new QVBoxLayout(m_contentHost);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);
    m_toastBar = new MainToastBar(m_contentHost);
    contentLayout->addWidget(m_toastBar);
    m_stack = new QStackedWidget(m_contentHost);
    contentLayout->addWidget(m_stack);

    m_dashboard = new DashboardWidget(m_api, m_stack);
    connect(m_dashboard, &DashboardWidget::agentSelected, this,
            &MainWindow::navigateAgent);
    m_stack->addWidget(m_dashboard);
    m_stack->addWidget(new TerminalWidget(m_api, m_stack));
    m_downloadsWidget = new DownloadsWidget(m_stack);
    connect(m_downloadsWidget, &DownloadsWidget::downloadDeleted, this,
            &MainWindow::handleDownloadDeleted);
    m_stack->addWidget(m_downloadsWidget);
    main->addWidget(m_contentHost, 1);

    restoreCachedAgents();

    if (QSystemTrayIcon::isSystemTrayAvailable()) {
      QPixmap pixmap(16, 16);
      pixmap.fill(TshStyle::ACCENT);
      m_tray = new QSystemTrayIcon(QIcon(pixmap), this);
      m_tray->setToolTip(QStringLiteral("TinyShell"));
      m_tray->show();
    }

    setupIdleLock();
    qApp->installEventFilter(this);

    auto *reachTimer = new QTimer(this);
    connect(reachTimer, &QTimer::timeout, this, &MainWindow::pollReachability);
    reachTimer->start(5000);
    pollReachability();

    auto *trafficTimer = new QTimer(this);
    connect(trafficTimer, &QTimer::timeout, this, &MainWindow::pollTraffic);
    trafficTimer->start(2000);
    pollTraffic();

    auto *agentTimer = new QTimer(this);
    connect(agentTimer, &QTimer::timeout, this, &MainWindow::pollAgents);
    agentTimer->start(3000);
    pollAgents();

    m_statusConnection = new QLabel(QStringLiteral("● Connecting"), this);
    m_statusConnection->setStyleSheet(
        QStringLiteral("font-family:'JetBrains Mono','Fira Code',monospace; "
                       "color:%1; padding-left:8px;")
            .arg(TshStyle::WARNING.name()));
    m_statusClock = new QLabel(this);
    m_statusClock->setStyleSheet(
        QStringLiteral("font-family:'JetBrains Mono','Fira Code',monospace; "
                       "color:%1; padding-right:8px;")
            .arg(TshStyle::TEXT_SECONDARY.name()));
    statusBar()->addWidget(m_statusConnection);
    statusBar()->addPermanentWidget(m_statusClock);
    navigate(0);
  }

  void navigate(int index) {
    m_stack->setCurrentIndex(index);
    m_currentAgentId.clear();
    updateNavButtons(index);
    updateActiveAgentRows();
  }

  void navigateAgent(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    m_currentAgentId = agentId;
    m_stack->setCurrentWidget(m_agents[agentId].tab);
    updateNavButtons(-1);
    updateActiveAgentRows();
  }

  void updateNavButtons(int index) {
    setNavButtonActive(m_dashboardButton, index == 0);
    setNavButtonActive(m_terminalButton, index == 1);
    setNavButtonActive(m_downloadsButton, index == 2);
  }

  void pollReachability() {
    m_api->getText(QStringLiteral("/healthz"), [this](QString, QString err) {
      const bool ok = err.isEmpty();
      if (m_statusConnection) {
        m_statusConnection->setText(ok ? QStringLiteral("● Connected")
                                       : QStringLiteral("● Offline"));
        m_statusConnection->setStyleSheet(
            QStringLiteral("font-family:'JetBrains Mono','Fira "
                           "Code',monospace; color:%1; padding-left:8px;")
                .arg(ok ? TshStyle::ACCENT.name() : TshStyle::DANGER.name()));
      }
    });
  }

  void applyControllerUrl() {
    if (!m_controllerUrlInput)
      return;
    const QString candidate = m_controllerUrlInput->text().trimmed();
    const QString normalized = normalizedControllerUrl(candidate);
    if (normalized.isEmpty()) {
      showToast(QStringLiteral("Controller URL cannot be empty."));
      return;
    }
    if (normalized == m_controllerUrl) {
      showToast(QStringLiteral("Controller URL is already set."));
      return;
    }
    m_controllerUrl = normalized;
    if (m_api)
      m_api->setBaseUrl(m_controllerUrl);
    m_controllerUrlInput->setText(m_controllerUrl);
    showToast(
        QStringLiteral("Controller URL updated to %1").arg(m_controllerUrl));
    pollReachability();
  }

  void pollTraffic() {
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    m_api->getText(
        QStringLiteral("/control/events?since_sequence=%1")
            .arg(m_lastTrafficSeq),
        [this, started](QString body, QString err) {
          const qint64 elapsed =
              qMax<qint64>(1, QDateTime::currentMSecsSinceEpoch() - started);
          const double bps = err.isEmpty() ? body.toUtf8().size() * 1000.0 /
                                                 static_cast<double>(elapsed)
                                           : 0.0;
          if (m_globalTraffic)
            m_globalTraffic->addSample(bps);
          if (!err.isEmpty())
            return;
          QJsonParseError pe;
          const QJsonDocument doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
          if (pe.error == QJsonParseError::NoError && doc.isObject()) {
            const quint64 next =
                static_cast<quint64>(doc.object()
                                         .value(QStringLiteral("next_sequence"))
                                         .toDouble(m_lastTrafficSeq));
            if (next > m_lastTrafficSeq)
              m_lastTrafficSeq = next;
          }
        });
  }

  void pollAgents() {
    m_api->getJson(QStringLiteral("/control/agents"), [this](QJsonObject obj,
                                                             QString err) {
      if (!err.isEmpty())
        return;
      const QJsonArray agents = obj.value(QStringLiteral("agents")).toArray();
      QSet<QString> seen;
      int pendingApprovalCount = 0;
      for (const QJsonValue &value : agents) {
        const QJsonObject agentObj =
            normalizeAgentObject(value.toObject(), true);
        const QString agentId =
            agentObj.value(QStringLiteral("agent_id")).toString();
        if (agentId.isEmpty())
          continue;
        if (m_pendingDownloadDeletedAgents.contains(agentId))
          continue;
        seen.insert(agentId);
        if (!m_agents.contains(agentId))
          addAgentTab(agentObj);
        else
          updateAgentTab(agentId, agentObj);
        if (agentObj.value(QStringLiteral("trust_state")).toString() ==
            QStringLiteral("pending_approval"))
          ++pendingApprovalCount;
      }
      if (!agents.isEmpty()) {
        const QStringList knownIds = m_agents.keys();
        for (const QString &agentId : knownIds) {
          if (!seen.contains(agentId) &&
              !m_agents[agentId]
                   .cachedJson.value(QStringLiteral("local_only"))
                   .toBool()) {
            markAgentOffline(agentId);
          }
        }
      }
      if (m_bond_keeper)
        m_bond_keeper->update_agent_registry(agents);
      updatePendingBadge(pendingApprovalCount);
      updateEmptyAgentsLabel();
      saveAgentCache();
      updateDashboardLocalFallback();
    });
  }

  void restoreCachedAgents() {
    const QJsonArray cached = mergedCachedAgents();
    for (const QJsonValue &value : cached) {
      const QJsonObject agentObj = normalizeAgentObject(value.toObject(), true);
      const QString agentId =
          agentObj.value(QStringLiteral("agent_id")).toString();
      if (agentId.isEmpty())
        continue;
      if (!m_agents.contains(agentId))
        addAgentTab(agentObj);
      else
        updateAgentTab(agentId, agentObj);
      if (m_agents.contains(agentId)) {
        AgentEntry &entry = m_agents[agentId];
        entry.cachedJson = agentObj;
        const QString installer =
            agentObj.value(QStringLiteral("installer_path")).toString();
        if (!installer.isEmpty()) {
          entry.installerPath = installer;
          entry.tab->setInstallerPath(installer);
        }
      }
    }
    updateEmptyAgentsLabel();
    updateDashboardLocalFallback();
  }

  void addAgentTab(const QJsonObject &agentObj) {
    const QJsonObject normalized = normalizeAgentObject(agentObj, true);
    const QString agentId =
        normalized.value(QStringLiteral("agent_id")).toString();
    const QString agentName =
        normalized.value(QStringLiteral("agent_name")).toString(agentId);
    if (agentId.isEmpty() || m_agents.contains(agentId))
      return;

    AgentEntry entry;
    entry.agentId = agentId;
    entry.agentName = agentName;
    entry.permissions = normalized.value(QStringLiteral("permissions"))
                            .toString(QStringLiteral(
                                "install_logs,metrics,command_after_approval"));
    entry.previousTrustState = normalized.value(QStringLiteral("trust_state"))
                                   .toString(QStringLiteral("token_issued"));
    entry.previousInstallEvent =
        normalized.value(QStringLiteral("install_event")).toString();
    entry.previousServiceStatus = normalizedServiceStatus(normalized);
    entry.publicIp = normalized.value(QStringLiteral("public_ip")).toString();
    entry.installerPath = normalized.value(QStringLiteral("installer_path"))
                              .toString(installerPathForAgent(agentId));
    entry.token = normalized.value(QStringLiteral("api_token")).toString();
    entry.cachedJson = normalized;

    auto *agentApi = new tsh::ApiClient(m_stack);
    agentApi->setBaseUrl(agentApiUrlFor(normalized));
    agentApi->setToken(entry.token.isEmpty() ? m_controllerApiToken
                                             : entry.token);
    auto *tab = new AgentTabWidget(agentApi, agentId, agentName, m_stack);
    agentApi->setParent(tab);
    connect(tab, &AgentTabWidget::downloadRequested, m_downloadsWidget,
            &DownloadsWidget::addDownload);
    connect(tab, &AgentTabWidget::renameRequested, this,
            &MainWindow::renameAgent);
    connect(tab, &AgentTabWidget::approveRequested, this,
            [this](const QString &id) {
              setAgentApproval(id, QStringLiteral("approve"));
            });
    connect(tab, &AgentTabWidget::denyRequested, this,
            [this](const QString &id) {
              setAgentApproval(id, QStringLiteral("deny"));
            });
    connect(tab, &AgentTabWidget::deleteRequested, this,
            &MainWindow::confirmRemoveAgent);
    connect(tab, &AgentTabWidget::installerRedownloadRequested, this,
            &MainWindow::regenerateInstaller);
    entry.tab = tab;
    entry.agentApi = agentApi;
    if (!entry.installerPath.isEmpty())
      tab->setInstallerPath(entry.installerPath);
    entry.stackIndex = m_stack->addWidget(tab);

    auto *row = new AgentSidebarRow(agentId, agentName, m_agentListWidget);
    connect(row, &AgentSidebarRow::clicked, this, &MainWindow::navigateAgent);
    connect(row, &AgentSidebarRow::removeClicked, this,
            &MainWindow::confirmRemoveAgent);
    m_agentListLayout->addWidget(row);
    entry.sidebarRow = row;
    entry.dotLabel = row->dotLabel();
    m_agents.insert(agentId, entry);

    tab->updateFromJson(normalized);
    updateDot(agentId, normalized);
    updateBondStrength(agentId, normalized);
    updateNatTraversalWarning(agentId, normalized);
    updateEmptyAgentsLabel();
    saveAgentCache();
  }

  void updateAgentTab(const QString &agentId, const QJsonObject &agentObj) {
    if (!m_agents.contains(agentId))
      return;
    const QJsonObject normalized = normalizeAgentObject(agentObj, true);
    AgentEntry &entry = m_agents[agentId];
    const QString trustState =
        normalized.value(QStringLiteral("trust_state")).toString();
    const QString agentName = normalized.value(QStringLiteral("agent_name"))
                                  .toString(entry.agentName);
    const QString installEvent =
        normalized.value(QStringLiteral("install_event")).toString();
    const QString serviceStatus = normalizedServiceStatus(normalized);
    const QString publicIp = normalized.value(QStringLiteral("public_ip")).toString();
    const QString agentApiToken =
        normalized.value(QStringLiteral("api_token"))
            .toString(entry.cachedJson.value(QStringLiteral("api_token")).toString());
    if (!agentApiToken.isEmpty()) {
      entry.token = agentApiToken;
      if (entry.agentApi && entry.agentApi->token() != agentApiToken)
        entry.agentApi->setToken(agentApiToken);
    }
    if (!publicIp.isEmpty()) {
      entry.publicIp = publicIp;
      const QString newUrl = agentApiUrlFor(normalized);
      if (entry.tab && entry.tab->agentApiBaseUrl() != newUrl)
        entry.tab->setAgentApiBaseUrl(newUrl);
    }
    entry.agentName = agentName;
    entry.cachedJson = mergeAgentJson(entry.cachedJson, normalized);
    const QString installer =
        normalized.value(QStringLiteral("installer_path")).toString();
    if (!installer.isEmpty()) {
      entry.installerPath = installer;
      entry.tab->setInstallerPath(installer);
    }
    auto *row = qobject_cast<AgentSidebarRow *>(entry.sidebarRow);
    if (row)
      row->setAgentName(agentName);
    entry.tab->updateFromJson(entry.cachedJson);
    updateDot(agentId, entry.cachedJson);
    updateBondStrength(agentId, entry.cachedJson);
    updateNatTraversalWarning(agentId, entry.cachedJson);
    if ((entry.previousServiceStatus == QStringLiteral("pending_install") ||
         entry.previousServiceStatus == QStringLiteral("installing")) &&
        serviceStatus == QStringLiteral("running")) {
      const QString host =
          normalized.value(QStringLiteral("hostname")).toString();
      const QString ip =
          normalized.value(QStringLiteral("ip"))
              .toString(
                  normalized.value(QStringLiteral("ip_address")).toString());
      showToast(QStringLiteral("%1 is online  ·  %2  ·  %3")
                    .arg(agentName,
                         host.isEmpty() ? QStringLiteral("unknown host") : host,
                         ip.isEmpty() ? QStringLiteral("unknown ip") : ip));
      showTrayNotification(QStringLiteral("TinyShell — Agent Online"),
                           QStringLiteral("%1 is online").arg(agentName));
    }
    if (trustState == QStringLiteral("pending_approval") &&
        entry.previousTrustState != QStringLiteral("pending_approval")) {
      navigateAgent(agentId);
      const int port =
          normalized.value(QStringLiteral("mtls_port")).toInt(activeMtlsPort());
      showToast(
          QStringLiteral(
              "📡 Agent %1 installed successfully on port %2 — ready to run")
              .arg(agentName)
              .arg(port));
      showTrayNotification(
          QStringLiteral("TinyShell — Agent Connected"),
          QStringLiteral("%1 is requesting enrollment from %2")
              .arg(agentName, normalized.value(QStringLiteral("hostname"))
                                  .toString(QStringLiteral("unknown"))));
    }
    if (installEvent == QStringLiteral("install_started") &&
        entry.previousInstallEvent != QStringLiteral("install_started")) {
      showToast(QStringLiteral("%1 setup started on the target machine")
                    .arg(agentName));
    }
    entry.previousInstallEvent = installEvent;
    entry.previousTrustState = trustState;
    entry.previousServiceStatus = serviceStatus;
    saveAgentCache();
  }

  void removeAgentTab(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    AgentEntry entry = m_agents.take(agentId);
    if (!entry.installerPath.isEmpty())
      m_downloadsWidget->markRevoked(entry.installerPath);
    if (entry.sidebarRow) {
      m_agentListLayout->removeWidget(entry.sidebarRow);
      entry.sidebarRow->deleteLater();
    }
    if (entry.tab) {
      const bool wasCurrent = m_stack->currentWidget() == entry.tab;
      m_stack->removeWidget(entry.tab);
      entry.tab->deleteLater();
      if (wasCurrent)
        navigate(0);
    }
    updateEmptyAgentsLabel();
    saveAgentCache();
  }

  void handleDownloadDeleted(const DownloadManager::DownloadRecord &record) {
    if (!isInstallerDownload(record))
      return;

    const QJsonObject agent = agentFromDownload(record);
    const QString agentId = agentIdForDownload(record, agent);
    if (agentId.isEmpty() || !m_agents.contains(agentId))
      return;

    AgentEntry &entry = m_agents[agentId];
    if (!downloadMatchesInstaller(record, entry))
      return;

    if (!isPendingInstallerAgent(entry)) {
      clearInstallerPath(agentId);
      showToast(QStringLiteral(
          "Installer deleted; active agent remains in the sidebar."));
      return;
    }

    const QString agentName = entry.agentName;
    m_pendingDownloadDeletedAgents.insert(agentId);
    rememberDeletedDownloadAgent(agentId);
    removeAgentFromJsonFile(controllerStateAgentsPath(), agentId);
    removeAgentTab(agentId);
    showToast(
        QStringLiteral("Removed %1 from downloads and agents.").arg(agentName));

    QJsonObject body;
    body.insert(QStringLiteral("agent_id"), agentId);
    m_api->postJson(
        QStringLiteral("/control/agents/delete"), body,
        [this, agentId](QString, QString err) {
          m_pendingDownloadDeletedAgents.remove(agentId);
          if (!err.isEmpty()) {
            showToast(QStringLiteral("Controller delete failed: %1").arg(err));
            pollAgents();
          }
        });
  }

  void markAgentOffline(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    AgentEntry &entry = m_agents[agentId];
    QJsonObject cached = entry.cachedJson;
    cached.insert(QStringLiteral("service_status"), QStringLiteral("offline"));
    cached.insert(QStringLiteral("status"), QStringLiteral("offline"));
    cached.insert(QStringLiteral("trust_state"),
                  cached.value(QStringLiteral("trust_state"))
                      .toString(QStringLiteral("token_issued")));
    entry.cachedJson = cached;
    updateDot(agentId, cached);
    updateBondStrength(agentId, cached);
  }

  void showNewAgentModal() {
    auto *dialog = new CreateAgentDialog(m_controllerUrl, m_api, this);
    connect(dialog, &CreateAgentDialog::agentCreated, this,
            [this](const QString &agentId, const QString &nickname) {
              const QString installerPath = installerPathForAgent(agentId);
              const QString agentApiToken =
                  agentApiTokenForInstallerPath(installerPath);
              const QString serverPubkeySha256 =
                  agentServerPubkeySha256ForInstallerPath(installerPath);
              forgetDeletedDownloadAgent(agentId);
              QJsonObject agent;
              agent.insert(QStringLiteral("agent_id"), agentId);
              agent.insert(QStringLiteral("id"), agentId);
              agent.insert(QStringLiteral("agent_name"), nickname);
              agent.insert(QStringLiteral("nickname"), nickname);
              if (!agentApiToken.isEmpty())
                agent.insert(QStringLiteral("api_token"), agentApiToken);
              if (!serverPubkeySha256.isEmpty())
                agent.insert(QStringLiteral("server_pubkey_sha256"),
                             serverPubkeySha256);
              agent.insert(QStringLiteral("client_cert_path"),
                           QDir(QFileInfo(installerPath).absolutePath())
                               .absoluteFilePath(QStringLiteral("agent_certs/server.crt")));
              agent.insert(QStringLiteral("client_key_path"),
                           QDir(QFileInfo(installerPath).absolutePath())
                               .absoluteFilePath(QStringLiteral("agent_certs/server.key")));
              agent.insert(QStringLiteral("controller_url"), m_controllerUrl);
              agent.insert(QStringLiteral("service_status"),
                           QStringLiteral("pending_install"));
              agent.insert(QStringLiteral("security_state"),
                           QStringLiteral("pending_install"));
              agent.insert(QStringLiteral("status"),
                           QStringLiteral("awaiting_install"));
              agent.insert(QStringLiteral("trust_state"),
                           QStringLiteral("token_issued"));
              agent.insert(QStringLiteral("installer_path"), installerPath);
              agent.insert(
                  QStringLiteral("created_at"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODate));

              DownloadManager::DownloadRecord record;
              record.filename = QFileInfo(installerPath).fileName();
              record.agentName = nickname;
              record.type = QStringLiteral("installer");
              record.sizeBytes = QFileInfo(installerPath).size();
              record.downloadedAt =
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
              record.localPath = installerPath;
              record.state = QStringLiteral("ok");
              m_downloadsWidget->addDownload(record);

              if (!m_agents.contains(agentId))
                addAgentTab(agent);
              if (m_agents.contains(agentId)) {
                AgentEntry &entry = m_agents[agentId];
                entry.installerPath = installerPath;
                entry.permissions =
                    agent.value(QStringLiteral("permissions"))
                        .toString(QStringLiteral(
                            "install_logs,metrics,command_after_approval"));
                entry.previousServiceStatus = QStringLiteral("pending_install");
                entry.cachedJson = mergeAgentJson(
                    entry.cachedJson, normalizeAgentObject(agent, true));
                entry.tab->setInstallerPath(installerPath);
                navigateAgent(agentId);
              }
              saveAgentCache();
              showToast(QStringLiteral("Installer ready  ·  %1")
                            .arg(DownloadManager::displayPath(installerPath)));
            });
    dialog->open();
  }

  void createAgentFromModal() { showNewAgentModal(); }

  void regenerateInstaller(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    AgentEntry &entry = m_agents[agentId];
    const QString script = findGeneratorScript();
    if (script.isEmpty()) {
      showToast(QStringLiteral("Could not find generate_agent.sh."));
      return;
    }
    const QString controllerId = readControllerIdFromState();
    if (controllerId.isEmpty()) {
      showToast(QStringLiteral(
          "Controller identity not found. Start the controller once before rebuilding installers."));
      return;
    }
    const QString scriptDir = QFileInfo(script).absolutePath();
    const QString enrollmentToken = enrollmentTokenForAgent(scriptDir, agentId);
    if (enrollmentToken.isEmpty()) {
      showToast(QStringLiteral(
          "Installer rebuild failed: enrollment token missing from state/agents.json."));
      return;
    }
    showToast(
        QStringLiteral("Rebuilding installer for %1…").arg(entry.agentName));
    auto *process = new QProcess(this);
    process->setProgram(script);
    QStringList args;
    args << QStringLiteral("--update") << QStringLiteral("--name") << agentId
         << QStringLiteral("--url") << m_controllerUrl
         << QStringLiteral("--enrollment-token") << enrollmentToken
         << QStringLiteral("--controller-id") << controllerId
         << QStringLiteral("--stun-url")
         << QString::fromStdString(tsh::Config::stun_url())
         << QStringLiteral("--turn-url")
         << QString::fromStdString(tsh::Config::turn_url())
         << QStringLiteral("--turn-username")
         << QString::fromStdString(tsh::Config::turn_username())
         << QStringLiteral("--turn-password")
         << QString::fromStdString(tsh::Config::turn_password())
         << QStringLiteral("--output-dir")
         << QDir(scriptDir).absoluteFilePath(QStringLiteral("dist/%1").arg(agentId));
    process->setArguments(args);
    process->setWorkingDirectory(scriptDir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("TSH_CONTROLLER_URL"), m_controllerUrl);
    env.insert(QStringLiteral("TSH_CONTROLLER_ID"), controllerId);
    if (m_api && !m_api->token().isEmpty())
      env.insert(QStringLiteral("TSH_API_TOKEN"), m_api->token());
    process->setProcessEnvironment(env);
    connect(process, &QProcess::finished, this,
            [this, process, script, agentId](int exitCode,
                                             QProcess::ExitStatus status) {
              process->deleteLater();
              if (status != QProcess::NormalExit || exitCode != 0) {
                showToast(QStringLiteral("Installer rebuild failed."));
                return;
              }
              const QString path =
                  QDir(QFileInfo(script).absolutePath())
                      .absoluteFilePath(
                          QStringLiteral("dist/%1/install_%1.sh").arg(agentId));
              if (!QFileInfo::exists(path)) {
                showToast(QStringLiteral(
                    "Installer rebuild finished, but no file was found."));
                return;
              }
              AgentEntry &updated = m_agents[agentId];
              forgetDeletedDownloadAgent(agentId);
              updated.installerPath = path;
              updated.cachedJson.insert(QStringLiteral("installer_path"), path);
              updated.cachedJson.insert(QStringLiteral("local_only"), true);
              const QString agentApiToken = agentApiTokenForInstallerPath(path);
              if (!agentApiToken.isEmpty()) {
                updated.token = agentApiToken;
                updated.cachedJson.insert(QStringLiteral("api_token"),
                                          agentApiToken);
                if (updated.agentApi)
                  updated.agentApi->setToken(agentApiToken);
              }
              const QString serverPubkeySha256 =
                  agentServerPubkeySha256ForInstallerPath(path);
              if (!serverPubkeySha256.isEmpty()) {
                updated.cachedJson.insert(QStringLiteral("server_pubkey_sha256"),
                                          serverPubkeySha256);
              }
              updated.cachedJson.insert(
                  QStringLiteral("client_cert_path"),
                  QDir(QFileInfo(path).absolutePath())
                      .absoluteFilePath(QStringLiteral("agent_certs/server.crt")));
              updated.cachedJson.insert(
                  QStringLiteral("client_key_path"),
                  QDir(QFileInfo(path).absolutePath())
                      .absoluteFilePath(QStringLiteral("agent_certs/server.key")));
              updated.tab->setInstallerPath(path);
              DownloadManager::DownloadRecord record;
              record.filename = QFileInfo(path).fileName();
              record.agentName = updated.agentName;
              record.type = QStringLiteral("installer");
              record.sizeBytes = QFileInfo(path).size();
              record.downloadedAt =
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
              record.localPath = path;
              record.state = QStringLiteral("ok");
              m_downloadsWidget->addDownload(record);
              saveAgentCache();
              showToast(QStringLiteral("Installer ready  ·  %1")
                            .arg(DownloadManager::displayPath(path)));
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError) {
              process->deleteLater();
              showToast(QStringLiteral("Could not start generate_agent.sh."));
            });
    process->start();
  }

  void renameAgent(const QString &agentId, const QString &newName) {
    QJsonObject body;
    body.insert(QStringLiteral("name"), newName);
    m_api->postJson(QStringLiteral("/control/agents/%1/rename").arg(agentId),
                    body, [this, agentId, newName](QString, QString err) {
                      if (!err.isEmpty()) {
                        showToast(QStringLiteral("Rename failed: %1").arg(err));
                        return;
                      }
                      if (m_agents.contains(agentId)) {
                        m_agents[agentId].agentName = newName;
                        m_agents[agentId].cachedJson.insert(
                            QStringLiteral("agent_name"), newName);
                        m_agents[agentId].cachedJson.insert(
                            QStringLiteral("nickname"), newName);
                        auto *row = qobject_cast<AgentSidebarRow *>(
                            m_agents[agentId].sidebarRow);
                        if (row)
                          row->setAgentName(newName);
                        saveAgentCache();
                      }
                    });
  }

  void setAgentApproval(const QString &agentId, const QString &action) {
    QJsonObject body;
    body.insert(QStringLiteral("agent_id"), agentId);
    body.insert(QStringLiteral("action"), action);
    m_api->postJson(QStringLiteral("/control/agents/approve"), body,
                    [this, agentId, action](QString, QString err) {
                      if (!err.isEmpty())
                        showToast(
                            QStringLiteral("Agent update failed: %1").arg(err));
                      else {
                        if (m_agents.contains(agentId)) {
                          m_agents[agentId].cachedJson.insert(
                              QStringLiteral("trust_state"),
                              action == QStringLiteral("approve")
                                  ? QStringLiteral("approved")
                                  : QStringLiteral("denied"));
                          saveAgentCache();
                        }
                        showToast(action == QStringLiteral("approve")
                                      ? QStringLiteral("Agent approved")
                                      : QStringLiteral("Agent denied"));
                      }
                      pollAgents();
                    });
  }

  void confirmRemoveAgent(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    const QString name = m_agents[agentId].agentName;
    if (m_agents[agentId].tab &&
        m_agents[agentId].tab->remoteRemovalComplete()) {
      removeAgentFromJsonFile(controllerStateAgentsPath(), agentId);
      removeGeneratedAgentFiles(agentId);
      removeAgentTab(agentId);
      showToast(QStringLiteral("Agent %1 fully removed from target machine.")
                    .arg(name));
      return;
    }
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, QStringLiteral("Remove agent"),
        QStringLiteral("Remove agent %1? This will revoke its token and delete "
                       "its record and generated installer files.")
            .arg(name),
        QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
      return;

    QJsonObject body;
    body.insert(QStringLiteral("agent_id"), agentId);
    m_api->postJson(
        QStringLiteral("/control/agents/delete"), body,
        [this, agentId](QString, QString err) {
          if (!err.isEmpty())
            showToast(QStringLiteral("Controller delete failed: %1").arg(err));
          removeAgentFromJsonFile(controllerStateAgentsPath(), agentId);
          removeGeneratedAgentFiles(agentId);
          removeAgentTab(agentId);
        });
  }

  void showModalError(const QString &text) {
    m_modalError->setText(text);
    m_modalError->show();
  }

  void showToast(const QString &message) {
    if (m_toastBar)
      m_toastBar->showToast(message);
  }

  void positionToast() {}

  void showTrayNotification(const QString &title, const QString &body) {
    if (m_tray && m_tray->isVisible())
      m_tray->showMessage(title, body, QSystemTrayIcon::Information, 4000);
  }

  void updateDot(const QString &agentId, const QJsonObject &agentObj) {
    if (!m_agents.contains(agentId) || !m_agents[agentId].dotLabel)
      return;
    auto *row = qobject_cast<AgentSidebarRow *>(m_agents[agentId].sidebarRow);
    if (!row)
      return;
    const QString status = normalizedServiceStatus(agentObj);
    const QString detail =
        agentObj.value(QStringLiteral("ip"))
            .toString(
                agentObj.value(QStringLiteral("ip_address"))
                    .toString(
                        agentObj.value(QStringLiteral("hostname")).toString()));
    row->setServiceStatus(status, detail);
  }

  void updateNatTraversalWarning(const QString &agentId,
                                 const QJsonObject &agentObj) {
    if (!m_agents.contains(agentId))
      return;
    auto *row = qobject_cast<AgentSidebarRow *>(m_agents[agentId].sidebarRow);
    if (!row)
      return;
    row->setNatTraversalRisk(
        agentObj.value(QStringLiteral("nat_traversal_risk")).toString());
  }

  void updateBondStrength(const QString &agentId, const QJsonObject &agentObj) {
    if (!m_agents.contains(agentId))
      return;
    auto *row = qobject_cast<AgentSidebarRow *>(m_agents[agentId].sidebarRow);
    if (!row)
      return;
    const QDateTime lastSeen =
        QDateTime::fromString(agentObj.value(QStringLiteral("last_seen"))
                                  .toString(),
                              Qt::ISODate)
            .toUTC();
    const qint64 secsAgo =
        lastSeen.isValid()
            ? lastSeen.secsTo(QDateTime::currentDateTimeUtc())
            : std::numeric_limits<qint64>::max();
    const qint64 thresholdSecs =
        qEnvironmentVariableIntValue("TSH_ABSENCE_ALERT_HOURS") > 0
            ? qint64(qEnvironmentVariableIntValue("TSH_ABSENCE_ALERT_HOURS")) *
                  3600
            : 24 * 3600;
    BondState bond = BondState::SYNCED;
    if (secsAgo > 20)
      bond = BondState::RECENTLY_DISCONNECTED;
    if (secsAgo > thresholdSecs)
      bond = BondState::ABSENT;
    if (secsAgo > 2 * thresholdSecs)
      bond = BondState::CRITICAL;
    row->setBondStrength(bond);
  }

  QJsonObject normalizeAgentObject(const QJsonObject &source,
                                   bool fillDefaults = false) const {
    QJsonObject agent = source;
    const QString id =
        firstNonEmpty({agent.value(QStringLiteral("agent_id")).toString(),
                       agent.value(QStringLiteral("id")).toString(),
                       agent.value(QStringLiteral("name")).toString(),
                       agent.value(QStringLiteral("nickname")).toString()});
    if (id.isEmpty())
      return {};
    agent.insert(QStringLiteral("agent_id"), id);

    const QString name =
        firstNonEmpty({agent.value(QStringLiteral("agent_name")).toString(),
                       agent.value(QStringLiteral("nickname")).toString(),
                       agent.value(QStringLiteral("name")).toString(), id});
    agent.insert(QStringLiteral("agent_name"), name);
    if (!agent.contains(QStringLiteral("nickname")))
      agent.insert(QStringLiteral("nickname"), name);

    if (fillDefaults) {
      if (!agent.contains(QStringLiteral("controller_url")))
        agent.insert(QStringLiteral("controller_url"), m_controllerUrl);
      if (!agent.contains(QStringLiteral("permissions")))
        agent.insert(
            QStringLiteral("permissions"),
            QStringLiteral("install_logs,metrics,command_after_approval"));
      if (!agent.contains(QStringLiteral("service_status")))
        agent.insert(QStringLiteral("service_status"),
                     QStringLiteral("pending_install"));
      if (!agent.contains(QStringLiteral("security_state")))
        agent.insert(QStringLiteral("security_state"),
                     QStringLiteral("pending_install"));
      if (!agent.contains(QStringLiteral("status")))
        agent.insert(QStringLiteral("status"),
                     QStringLiteral("awaiting_install"));
      if (!agent.contains(QStringLiteral("trust_state")))
        agent.insert(QStringLiteral("trust_state"),
                     QStringLiteral("token_issued"));
      if (!agent.contains(QStringLiteral("created_at")))
        agent.insert(QStringLiteral("created_at"),
                     QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
      const QString installer =
          agent.value(QStringLiteral("installer_path")).toString();
      const QString fallbackInstaller = installerPathForAgent(id);
      if (installer.isEmpty() && QFileInfo::exists(fallbackInstaller))
        agent.insert(QStringLiteral("installer_path"), fallbackInstaller);
    }
    agent.remove(QStringLiteral("token"));
    agent.remove(QStringLiteral("enrollment_token"));
    return agent;
  }

  static QJsonObject mergeAgentJson(QJsonObject base,
                                    const QJsonObject &update) {
    for (auto it = update.begin(); it != update.end(); ++it) {
      if (it.value().isUndefined() || it.value().isNull())
        continue;
      if (it.value().isString() && it.value().toString().isEmpty())
        continue;
      base.insert(it.key(), it.value());
    }
    base.remove(QStringLiteral("token"));
    base.remove(QStringLiteral("enrollment_token"));
    return base;
  }

  QJsonArray mergedCachedAgents() const {
    QMap<QString, QJsonObject> byId;
    const QSet<QString> deletedLocalAgents = readDeletedDownloadAgentIds();
    auto upsert = [this, &byId, &deletedLocalAgents](const QJsonObject &raw) {
      const QJsonObject agent = normalizeAgentObject(raw, true);
      const QString id = agent.value(QStringLiteral("agent_id")).toString();
      if (id.isEmpty())
        return;
      if (deletedLocalAgents.contains(id.toLower()))
        return;
      byId[id] = mergeAgentJson(byId.value(id), agent);
    };

    for (const QJsonValue &value : readAgentArray(agentCachePath()))
      upsert(value.toObject());
    for (const QJsonValue &value : readAgentArray(controllerStateAgentsPath()))
      upsert(value.toObject());
    for (const DownloadManager::DownloadRecord &record :
         DownloadManager::loadRecords())
      upsert(agentFromDownload(record));
    for (const QJsonObject &agent : distInstallerAgents())
      upsert(agent);

    QJsonArray out;
    for (const QJsonObject &agent : byId)
      out.append(agent);
    return out;
  }

  void saveAgentCache() const {
    QJsonArray agents;
    for (auto it = m_agents.begin(); it != m_agents.end(); ++it) {
      const AgentEntry &entry = it.value();
      QJsonObject agent = normalizeAgentObject(entry.cachedJson, true);
      agent.insert(QStringLiteral("agent_id"), entry.agentId);
      agent.insert(QStringLiteral("agent_name"), entry.agentName);
      if (!entry.installerPath.isEmpty())
        agent.insert(QStringLiteral("installer_path"), entry.installerPath);
      if (!entry.permissions.isEmpty())
        agent.insert(QStringLiteral("permissions"), entry.permissions);
      agent.remove(QStringLiteral("token"));
      agent.remove(QStringLiteral("enrollment_token"));
      agents.append(agent);
    }

    const QString path = agentCachePath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
      return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return;
    file.write(QJsonDocument(agents).toJson(QJsonDocument::Indented));
    file.close();
    QFile::setPermissions(path,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  }

  void updateDashboardLocalFallback() const {
    if (!m_dashboard)
      return;
    QJsonArray agents;
    for (auto it = m_agents.begin(); it != m_agents.end(); ++it) {
      QJsonObject agent = normalizeAgentObject(it.value().cachedJson, true);
      agent.insert(QStringLiteral("agent_id"), it.value().agentId);
      agent.insert(QStringLiteral("agent_name"), it.value().agentName);
      agents.append(agent);
    }
    m_dashboard->setLocalFallbackAgents(agents);
  }

  QJsonObject
  agentFromDownload(const DownloadManager::DownloadRecord &record) const {
    const QString filename = record.filename.isEmpty()
                                 ? QFileInfo(record.localPath).fileName()
                                 : record.filename;
    if (record.type != QStringLiteral("installer") &&
        !filename.startsWith(QStringLiteral("install_")))
      return {};

    QString id = agentIdFromInstallerName(filename);
    if (id.isEmpty())
      id = agentIdFromInstallerName(QFileInfo(record.localPath).fileName());
    if (id.isEmpty())
      id = DownloadManager::sanitize(record.agentName).toLower();
    if (id.isEmpty())
      return {};

    QJsonObject agent;
    agent.insert(QStringLiteral("agent_id"), id);
    agent.insert(QStringLiteral("agent_name"),
                 record.agentName.isEmpty() ? id : record.agentName);
    agent.insert(QStringLiteral("nickname"),
                 record.agentName.isEmpty() ? id : record.agentName);
    agent.insert(QStringLiteral("installer_path"), record.localPath);
    agent.insert(QStringLiteral("controller_url"), m_controllerUrl);
    agent.insert(QStringLiteral("service_status"),
                 QStringLiteral("pending_install"));
    agent.insert(QStringLiteral("security_state"),
                 QStringLiteral("pending_install"));
    agent.insert(QStringLiteral("status"), QStringLiteral("awaiting_install"));
    agent.insert(QStringLiteral("trust_state"), QStringLiteral("token_issued"));
    agent.insert(QStringLiteral("local_only"), true);
    const QString apiToken = agentApiTokenForInstallerPath(record.localPath);
    if (!apiToken.isEmpty())
      agent.insert(QStringLiteral("api_token"), apiToken);
    const QString serverPubkeySha256 =
        agentServerPubkeySha256ForInstallerPath(record.localPath);
    if (!serverPubkeySha256.isEmpty())
      agent.insert(QStringLiteral("server_pubkey_sha256"),
                   serverPubkeySha256);
    agent.insert(QStringLiteral("client_cert_path"),
                 QDir(QFileInfo(record.localPath).absolutePath())
                     .absoluteFilePath(QStringLiteral("agent_certs/server.crt")));
    agent.insert(QStringLiteral("client_key_path"),
                 QDir(QFileInfo(record.localPath).absolutePath())
                     .absoluteFilePath(QStringLiteral("agent_certs/server.key")));
    if (!record.downloadedAt.isEmpty())
      agent.insert(QStringLiteral("created_at"), record.downloadedAt);
    return agent;
  }

  QList<QJsonObject> distInstallerAgents() const {
    QList<QJsonObject> agents;
    const QString script = findGeneratorScript();
    if (script.isEmpty())
      return agents;
    QDir dist(QDir(QFileInfo(script).absolutePath())
                  .absoluteFilePath(QStringLiteral("dist")));
    const QFileInfoList dirs =
        dist.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dirInfo : dirs) {
      const QString id = dirInfo.fileName();
      const QString installer =
          QDir(dirInfo.absoluteFilePath())
              .absoluteFilePath(QStringLiteral("install_%1.sh").arg(id));
      if (!QFileInfo::exists(installer))
        continue;
      QJsonObject agent;
      agent.insert(QStringLiteral("agent_id"), id);
      agent.insert(QStringLiteral("agent_name"), id);
      agent.insert(QStringLiteral("nickname"), id);
      agent.insert(QStringLiteral("installer_path"), installer);
      agent.insert(QStringLiteral("controller_url"), m_controllerUrl);
      agent.insert(QStringLiteral("service_status"),
                   QStringLiteral("pending_install"));
      agent.insert(QStringLiteral("security_state"),
                   QStringLiteral("pending_install"));
      agent.insert(QStringLiteral("status"),
                   QStringLiteral("awaiting_install"));
      agent.insert(QStringLiteral("trust_state"),
                   QStringLiteral("token_issued"));
      const QString apiToken = agentApiTokenForInstallerPath(installer);
      if (!apiToken.isEmpty())
        agent.insert(QStringLiteral("api_token"), apiToken);
      const QString serverPubkeySha256 =
          agentServerPubkeySha256ForInstallerPath(installer);
      if (!serverPubkeySha256.isEmpty())
        agent.insert(QStringLiteral("server_pubkey_sha256"),
                     serverPubkeySha256);
      agent.insert(QStringLiteral("client_cert_path"),
                   QDir(dirInfo.absoluteFilePath())
                       .absoluteFilePath(QStringLiteral("agent_certs/server.crt")));
      agent.insert(QStringLiteral("client_key_path"),
                   QDir(dirInfo.absoluteFilePath())
                       .absoluteFilePath(QStringLiteral("agent_certs/server.key")));
      agent.insert(QStringLiteral("local_only"), true);
      agents.append(agent);
    }
    return agents;
  }

  static QJsonArray readAgentArray(const QString &path) {
    if (path.isEmpty())
      return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
      return {};
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError)
      return {};
    if (doc.isArray())
      return doc.array();
    if (doc.isObject())
      return doc.object().value(QStringLiteral("agents")).toArray();
    return {};
  }

  static QString firstNonEmpty(const QStringList &values) {
    for (const QString &value : values) {
      const QString trimmed = value.trimmed();
      if (!trimmed.isEmpty())
        return trimmed;
    }
    return {};
  }

  static QString agentIdFromInstallerName(const QString &filename) {
    static const QRegularExpression re(QStringLiteral("^install_(.+)\\.sh$"));
    const QRegularExpressionMatch match = re.match(filename);
    return match.hasMatch() ? match.captured(1) : QString();
  }

  static bool
  isInstallerDownload(const DownloadManager::DownloadRecord &record) {
    const QString filename = record.filename.isEmpty()
                                 ? QFileInfo(record.localPath).fileName()
                                 : record.filename;
    return record.type == QStringLiteral("installer") ||
           filename.startsWith(QStringLiteral("install_")) ||
           QFileInfo(record.localPath)
               .fileName()
               .startsWith(QStringLiteral("install_"));
  }

  static QString normalizedFilePath(const QString &path) {
    if (path.isEmpty())
      return {};
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
  }

  static bool removeAgentFromJsonFile(const QString &path,
                                      const QString &agentId) {
    if (path.isEmpty() || agentId.isEmpty())
      return false;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
      return false;

    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    if (error.error != QJsonParseError::NoError)
      return false;

    const bool wrapped = doc.isObject();
    QJsonObject wrapper = wrapped ? doc.object() : QJsonObject();
    const QJsonArray input =
        doc.isArray() ? doc.array()
                      : wrapper.value(QStringLiteral("agents")).toArray();

    QJsonArray output;
    bool changed = false;
    for (const QJsonValue &value : input) {
      const QJsonObject agent = value.toObject();
      const QString id =
          firstNonEmpty({agent.value(QStringLiteral("agent_id")).toString(),
                         agent.value(QStringLiteral("id")).toString(),
                         agent.value(QStringLiteral("name")).toString(),
                         agent.value(QStringLiteral("nickname")).toString()});
      if (id.compare(agentId, Qt::CaseInsensitive) == 0) {
        changed = true;
        continue;
      }
      output.append(value);
    }
    if (!changed)
      return false;

    QJsonDocument nextDoc;
    if (wrapped) {
      wrapper.insert(QStringLiteral("agents"), output);
      nextDoc = QJsonDocument(wrapper);
    } else {
      nextDoc = QJsonDocument(output);
    }

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
      return false;
    out.write(nextDoc.toJson(QJsonDocument::Indented));
    if (!out.commit())
      return false;
    QFile::setPermissions(path,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
  }

  static QString generatedAgentDir(const QString &agentId) {
    static const QRegularExpression safeId(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_-]{0,95}$"));
    if (!safeId.match(agentId).hasMatch())
      return {};

    const QString script = findGeneratorScript();
    if (script.isEmpty())
      return {};

    const QDir dist(QDir(QFileInfo(script).absolutePath())
                        .absoluteFilePath(QStringLiteral("dist")));
    const QString target = QDir::cleanPath(dist.absoluteFilePath(agentId));
    const QString distPath = QDir::cleanPath(dist.absolutePath());
    if (QFileInfo(target).fileName() != agentId ||
        !target.startsWith(distPath + QDir::separator()))
      return {};
    return target;
  }

  void removeGeneratedAgentFiles(const QString &agentId) {
    const QString target = generatedAgentDir(agentId);
    if (target.isEmpty())
      return;

    QFileInfo info(target);
    if (!info.exists())
      return;

    bool removed = false;
    if (info.isSymLink()) {
      removed = QFile::remove(target);
    } else {
      removed = QDir(target).removeRecursively();
    }

    if (!removed && runPrivilegedRemove(target)) {
      info.refresh();
      removed = !info.exists();
    }

    if (removed) {
      showToast(QStringLiteral("Removed generated files for %1.").arg(agentId));
    } else {
      showToast(QStringLiteral("Could not remove %1. Run: sudo rm -rf %2")
                    .arg(agentId, target));
    }
  }

  static bool runPrivilegedRemove(const QString &target) {
    QFileInfo info(target);
    if (!info.exists())
      return true;

    const QString script =
        QStringLiteral("p=$1; if [ -L \"$p\" ]; then rm -f -- \"$p\"; "
                       "else rm -rf -- \"$p\"; fi");
    QStringList args;
    args << QStringLiteral("-n") << QStringLiteral("bash")
         << QStringLiteral("-c") << script << QStringLiteral("tinyshell-rm")
         << target;
    return QProcess::execute(QStringLiteral("sudo"), args) == 0;
  }

  static QString agentCachePath() {
    return QDir(QDir::homePath() + QStringLiteral("/.tsh"))
        .absoluteFilePath(QStringLiteral("tinyshell_gui_agents.json"));
  }

  static QString deletedDownloadAgentsPath() {
    return QDir(QDir::homePath() + QStringLiteral("/.tsh"))
        .absoluteFilePath(
            QStringLiteral("tinyshell_deleted_download_agents.json"));
  }

  static QSet<QString> readDeletedDownloadAgentIds() {
    QSet<QString> ids;
    QFile file(deletedDownloadAgentsPath());
    if (!file.open(QIODevice::ReadOnly))
      return ids;

    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isArray())
      return ids;

    for (const QJsonValue &value : doc.array()) {
      const QString id = value.toString().trimmed().toLower();
      if (!id.isEmpty())
        ids.insert(id);
    }
    return ids;
  }

  static void writeDeletedDownloadAgentIds(const QSet<QString> &ids) {
    const QString path = deletedDownloadAgentsPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
      return;

    QJsonArray array;
    for (const QString &id : ids)
      array.append(id);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
      return;
    file.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
    if (file.commit())
      QFile::setPermissions(path,
                            QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  }

  static QString controllerStateAgentsPath() {
    const QString script = findGeneratorScript();
    if (script.isEmpty())
      return {};
    return QDir(QFileInfo(script).absolutePath())
        .absoluteFilePath(QStringLiteral("state/agents.json"));
  }

  static QString normalizedServiceStatus(const QJsonObject &agentObj) {
    const QString service =
        agentObj.value(QStringLiteral("service_status")).toString();
    const QString status = agentObj.value(QStringLiteral("status")).toString();
    const QString trust =
        agentObj.value(QStringLiteral("trust_state")).toString();
    if (service == QStringLiteral("running") ||
        trust == QStringLiteral("approved"))
      return QStringLiteral("running");
    if (service == QStringLiteral("pending_install") ||
        service == QStringLiteral("installing") ||
        status == QStringLiteral("awaiting_install") ||
        status == QStringLiteral("installing") ||
        trust == QStringLiteral("token_issued"))
      return service == QStringLiteral("installing")
                 ? QStringLiteral("installing")
                 : QStringLiteral("pending_install");
    const QDateTime seen = QDateTime::fromString(
        agentObj.value(QStringLiteral("last_seen")).toString(), Qt::ISODate);
    const qint64 age =
        seen.isValid() ? seen.secsTo(QDateTime::currentDateTime()) : -1;
    if (age >= 0 && age < 120)
      return QStringLiteral("running");
    return QStringLiteral("offline");
  }

  void updatePendingBadge(int count) {
    m_pendingBadge->setText(QString::number(count));
    m_pendingBadge->setVisible(count > 0);
    m_pendingBadge->move(m_newAgentContainer->width() - 24, 2);
  }

  void updateActiveAgentRows() {
    for (auto it = m_agents.begin(); it != m_agents.end(); ++it) {
      auto *row = qobject_cast<AgentSidebarRow *>(it->sidebarRow);
      if (row)
        row->setActive(it.key() == m_currentAgentId);
    }
  }

  void updateEmptyAgentsLabel() {
    m_noAgentsLabel->setVisible(m_agents.isEmpty());
  }

  bool downloadMatchesInstaller(const DownloadManager::DownloadRecord &record,
                                const AgentEntry &entry) const {
    const QString deletedPath = normalizedFilePath(record.localPath);
    const QString installerPath = normalizedFilePath(firstNonEmpty(
        {entry.installerPath,
         entry.cachedJson.value(QStringLiteral("installer_path")).toString()}));
    return installerPath.isEmpty() || deletedPath.isEmpty() ||
           installerPath == deletedPath;
  }

  bool isPendingInstallerAgent(const AgentEntry &entry) const {
    const QString serviceStatus = normalizedServiceStatus(entry.cachedJson);
    if (serviceStatus == QStringLiteral("running"))
      return false;

    const QString status =
        entry.cachedJson.value(QStringLiteral("status")).toString();
    const QString trust =
        entry.cachedJson.value(QStringLiteral("trust_state")).toString();
    return entry.cachedJson.value(QStringLiteral("local_only")).toBool() ||
           serviceStatus == QStringLiteral("pending_install") ||
           serviceStatus == QStringLiteral("installing") ||
           status == QStringLiteral("awaiting_install") ||
           trust == QStringLiteral("token_issued");
  }

  QString agentIdForDownload(const DownloadManager::DownloadRecord &record,
                             const QJsonObject &downloadAgent) const {
    const QString directId =
        downloadAgent.value(QStringLiteral("agent_id")).toString();
    if (!directId.isEmpty() && m_agents.contains(directId))
      return directId;

    for (auto it = m_agents.constBegin(); it != m_agents.constEnd(); ++it) {
      if (downloadMatchesInstaller(record, it.value()))
        return it.key();
    }

    const QString name = record.agentName.trimmed();
    if (!name.isEmpty()) {
      for (auto it = m_agents.constBegin(); it != m_agents.constEnd(); ++it) {
        if (it->agentName.compare(name, Qt::CaseInsensitive) == 0)
          return it.key();
      }
    }
    return {};
  }

  void clearInstallerPath(const QString &agentId) {
    if (!m_agents.contains(agentId))
      return;
    AgentEntry &entry = m_agents[agentId];
    entry.installerPath.clear();
    entry.cachedJson.remove(QStringLiteral("installer_path"));
    if (entry.tab)
      entry.tab->setInstallerPath(QString());
    saveAgentCache();
  }

  void rememberDeletedDownloadAgent(const QString &agentId) const {
    if (agentId.isEmpty())
      return;
    QSet<QString> ids = readDeletedDownloadAgentIds();
    ids.insert(agentId.toLower());
    writeDeletedDownloadAgentIds(ids);
  }

  void forgetDeletedDownloadAgent(const QString &agentId) const {
    if (agentId.isEmpty())
      return;
    QSet<QString> ids = readDeletedDownloadAgentIds();
    if (!ids.remove(agentId.toLower()))
      return;
    writeDeletedDownloadAgentIds(ids);
  }

  QPushButton *navButton(const QString &icon, const QString &text,
                         QWidget *parent) {
    auto *button =
        new QPushButton(QStringLiteral("  %1   %2").arg(icon, text), parent);
    button->setCheckable(true);
    button->setFixedHeight(40);
    setNavButtonActive(button, false);
    return button;
  }

  void setNavButtonActive(QPushButton *button, bool active) {
    button->setChecked(active);
    const QString background =
        active ? QStringLiteral("#162032") : QStringLiteral("transparent");
    const QString border =
        active ? TshStyle::ACCENT.name() : QStringLiteral("transparent");
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; border:none; "
                       "border-left:3px solid %2; border-radius:6px; "
                       "color:%3; text-align:left; padding:0 10px; "
                       "font-weight:%4; font-size:13px; }"
                       "QPushButton:hover { background:#0f1623; "
                       "border-left:3px solid #3b82f655; color:%5; }")
            .arg(background, border,
                 active ? TshStyle::TEXT_PRIMARY.name()
                        : TshStyle::TEXT_SECONDARY.name(),
                 active ? QStringLiteral("600") : QStringLiteral("500"),
                 TshStyle::TEXT_PRIMARY.name()));
  }

  static QFrame *makeDivider(QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("border:none; border-top:1px solid %1;")
                            .arg(TshStyle::BORDER.name()));
    return line;
  }

  static QLabel *sectionLabel(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setStyleSheet(
        QStringLiteral("font-size:10px; font-weight:700; letter-spacing:1.5px; "
                       "color:%1; padding:4px 8px 2px;")
            .arg(TshStyle::TEXT_MUTED.name()));
    return label;
  }

  static QString randomToken() {
    QByteArray bytes;
    bytes.resize(32);
    for (int i = 0; i < bytes.size(); ++i)
      bytes[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding |
                                              QByteArray::OmitTrailingEquals));
  }

  static QString ensureControllerId() {
    const QString dir = QDir::homePath() + QStringLiteral("/.tsh");
    const QString path =
        QDir(dir).absoluteFilePath(QStringLiteral("controller_id"));
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      const QString value = QString::fromUtf8(file.readLine()).trimmed();
      if (!value.isEmpty())
        return value;
    }
    QDir().mkpath(dir);
    const QString id =
        QStringLiteral("ctrl-") + QUuid::createUuid()
                                      .toString(QUuid::WithoutBraces)
                                      .remove(QLatin1Char('-'));
    QFile out(path);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      out.write((id + QStringLiteral("\n")).toUtf8());
      out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    return id;
  }

  static QString controllerCertSha256() {
    const QString env = qEnvironmentVariable("TSH_TLS_CERT");
    const QStringList candidates = {
        env, QDir::currentPath() + QStringLiteral("/certs/server.crt"),
        QDir::homePath() + QStringLiteral("/.tsh/server.crt")};
    for (const QString &path : candidates) {
      if (path.isEmpty())
        continue;
      const QList<QSslCertificate> certs = QSslCertificate::fromPath(path);
      if (!certs.isEmpty())
        return QString::fromLatin1(
            certs.first().digest(QCryptographicHash::Sha256).toHex());
      QFile file(path);
      if (file.open(QIODevice::ReadOnly))
        return QString::fromLatin1(
            QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256)
                .toHex());
    }
    return {};
  }

  static QString ensureControllerCertSha256() {
    const QString stateDir = QDir::homePath() + QStringLiteral("/.tsh");
    const QString certPath =
        QDir(stateDir).absoluteFilePath(QStringLiteral("server.crt"));
    const QString keyPath =
        QDir(stateDir).absoluteFilePath(QStringLiteral("server.key"));
    QDir().mkpath(stateDir);
    if (!QFileInfo::exists(certPath) || !QFileInfo::exists(keyPath)) {
      QProcess openssl;
      QStringList args;
      args << QStringLiteral("req") << QStringLiteral("-x509")
           << QStringLiteral("-newkey") << QStringLiteral("ed25519")
           << QStringLiteral("-keyout") << keyPath << QStringLiteral("-out")
           << certPath << QStringLiteral("-days") << QStringLiteral("3650")
           << QStringLiteral("-nodes") << QStringLiteral("-subj")
           << QStringLiteral("/CN=tinyshell-controller");
      openssl.start(QStringLiteral("openssl"), args);
      if (!openssl.waitForFinished(8000) ||
          openssl.exitStatus() != QProcess::NormalExit ||
          openssl.exitCode() != 0) {
        return {};
      }
      QFile::setPermissions(keyPath,
                            QFileDevice::ReadOwner | QFileDevice::WriteOwner);
      QFile::setPermissions(
          certPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                        QFileDevice::ReadGroup | QFileDevice::ReadOther);
    }
    return controllerCertSha256();
  }

  static QString detectedOutboundIp() {
    QTcpSocket socket;
    socket.connectToHost(QStringLiteral("8.8.8.8"), 53);
    if (socket.waitForConnected(1000)) {
      const QString ip = socket.localAddress().toString();
      socket.disconnectFromHost();
      if (!ip.isEmpty() && ip != QStringLiteral("0.0.0.0"))
        return ip;
    }
    return {};
  }

  int activeApiPort() const {
    QUrl url(m_api ? m_api->baseUrl() : QString());
    if (url.port() > 0)
      return url.port();
    try {
      return tsh::Config::load_from_env().http_port;
    } catch (...) {
      return 8080;
    }
  }

  static int activeMtlsPort() {
    try {
      return tsh::Config::load_from_env().server_port;
    } catch (...) {
      return 4444;
    }
  }

  static QString agentApiUrlFor(const QJsonObject &agentObj) {
    const QString publicIp = agentObj.value(QStringLiteral("public_ip")).toString();
    if (publicIp.isEmpty())
      return {};
    const int httpApiPort =
        agentObj.value(QStringLiteral("mtls_port")).toInt(8080);
    return QStringLiteral("https://%1:%2").arg(publicIp).arg(httpApiPort);
  }

  static QString readTrimmedTextFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
      return {};
    return QString::fromUtf8(file.readAll()).trimmed();
  }

  static QString agentApiTokenForInstallerPath(const QString &installerPath) {
    return hex64FileNearInstaller(installerPath,
                                  QStringLiteral("agent_api_token.txt"));
  }

  static QString agentServerPubkeySha256ForInstallerPath(
      const QString &installerPath) {
    return hex64FileNearInstaller(
        installerPath, QStringLiteral("agent_server_pubkey_sha256.txt"));
  }

  static QString hex64FileNearInstaller(const QString &installerPath,
                                        const QString &filename) {
    if (installerPath.isEmpty())
      return {};
    const QString path = QDir(QFileInfo(installerPath).absolutePath())
                             .absoluteFilePath(filename);
    const QString token = readTrimmedTextFile(path);
    static const QRegularExpression hex64(QStringLiteral("^[0-9a-fA-F]{64}$"));
    return hex64.match(token).hasMatch() ? token : QString();
  }

  static QString readControllerIdFromState() {
    return readTrimmedTextFile(QDir::homePath() +
                               QStringLiteral("/.tsh/controller_id"));
  }

  static QString enrollmentTokenForAgent(const QString &scriptDir,
                                         const QString &agentId) {
    QFile file(QDir(scriptDir).absoluteFilePath(QStringLiteral("state/agents.json")));
    if (!file.open(QIODevice::ReadOnly))
      return {};
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isArray())
      return {};
    for (const QJsonValue &value : doc.array()) {
      const QJsonObject agent = value.toObject();
      const QString id = agent.value(QStringLiteral("agent_id")).toString(
          agent.value(QStringLiteral("id")).toString());
      if (id.compare(agentId, Qt::CaseInsensitive) != 0)
        continue;
      const QString token =
          agent.value(QStringLiteral("token")).toString(
              agent.value(QStringLiteral("enrollment_token")).toString());
      return token.trimmed();
    }
    return {};
  }

  static QString controllerUrlForActiveApiPort(QString url, int apiPort) {
    url = normalizedControllerUrl(url);
    QUrl parsed(url);
    if (!parsed.isValid() || parsed.host().isEmpty())
      return {};
    parsed.setScheme(QStringLiteral("https"));
    parsed.setPort(apiPort);
    parsed.setPath(QString());
    parsed.setQuery(QString());
    parsed.setFragment(QString());
    QString out = parsed.toString();
    while (out.endsWith(QLatin1Char('/')))
      out.chop(1);
    return out;
  }

  static QString initialControllerUrl(const QString &apiUrl) {
    const QString configured =
        qEnvironmentVariable("TSH_CONTROLLER_PUBLIC_URL").trimmed();
    if (!configured.isEmpty())
      return normalizedControllerUrl(configured);
    const int port = QUrl(normalizedControllerUrl(apiUrl)).port(8080);
    const QString detected = detectedOutboundIp();
    if (!detected.isEmpty())
      return QStringLiteral("https://%1:%2").arg(detected).arg(port);
    return normalizedControllerUrl(apiUrl);
  }

  static QString normalizedControllerUrl(QString url) {
    url = url.trimmed();
    if (url.isEmpty())
      return {};
    if (!url.startsWith(QStringLiteral("https://")) &&
        !url.startsWith(QStringLiteral("http://"))) {
      url.prepend(QStringLiteral("https://"));
    }
    while (url.endsWith(QLatin1Char('/')))
      url.chop(1);
    return url;
  }

  static QString findGeneratorScript() {
    const QString appDir = QApplication::applicationDirPath();
    const QString current = QDir::currentPath();
    const QStringList candidates = {
        QDir(current).absoluteFilePath(QStringLiteral("generate_agent.sh")),
        QDir(current).absoluteFilePath(
            QStringLiteral("tinyshell-controller/generate_agent.sh")),
        QDir(appDir).absoluteFilePath(QStringLiteral("generate_agent.sh")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../generate_agent.sh")),
        QDir(appDir).absoluteFilePath(
            QStringLiteral("../../generate_agent.sh")),
    };
    for (const QString &candidate : candidates) {
      const QFileInfo info(candidate);
      if (info.exists() && info.isFile())
        return info.absoluteFilePath();
    }
    return {};
  }

  static QString installerPathForAgent(const QString &agentId) {
    const QString script = findGeneratorScript();
    if (script.isEmpty())
      return {};
    return QDir(QFileInfo(script).absolutePath())
        .absoluteFilePath(QStringLiteral("dist/%1/install_%1.sh").arg(agentId));
  }

  static QString controllerTcpEndpoint(const QString &controllerUrl) {
    QString value = normalizedControllerUrl(controllerUrl);
    value.remove(QStringLiteral("https://"));
    value.remove(QStringLiteral("http://"));
    const int slash = value.indexOf(QLatin1Char('/'));
    if (slash >= 0)
      value = value.left(slash);
    const int colon = value.lastIndexOf(QLatin1Char(':'));
    const QString host = colon > 0 ? value.left(colon) : value;
    return host + QStringLiteral(":%1").arg(activeMtlsPort());
  }

  tsh::ApiClient *m_api = nullptr;
  QString m_controllerApiToken;
  QWidget *m_contentHost = nullptr;
  QStackedWidget *m_stack = nullptr;
  DownloadsWidget *m_downloadsWidget = nullptr;
  DashboardWidget *m_dashboard = nullptr;
  QPushButton *m_dashboardButton = nullptr;
  QPushButton *m_terminalButton = nullptr;
  QPushButton *m_downloadsButton = nullptr;
  QWidget *m_newAgentContainer = nullptr;
  QPushButton *m_newAgentButton = nullptr;
  QLineEdit *m_controllerUrlInput = nullptr;
  QLabel *m_pendingBadge = nullptr;
  QLabel *m_noAgentsLabel = nullptr;
  BondKeeper *m_bond_keeper = nullptr;
  AbsentAgentsPanel *m_absent_panel = nullptr;
  QWidget *m_agentListWidget = nullptr;
  QVBoxLayout *m_agentListLayout = nullptr;
  TrafficGraphWidget *m_globalTraffic = nullptr;
  QLabel *m_statusConnection = nullptr;
  QLabel *m_statusClock = nullptr;
  QTimer *m_idleTimer = nullptr;
  bool m_locked = false;
  QWidget *m_lockOverlay = nullptr;
  QLineEdit *m_lockPin = nullptr;
  static constexpr int kIdleTimeoutMs = 10 * 60 * 1000;
  MainToastBar *m_toastBar = nullptr;
  QLabel *m_toast = nullptr;
  QGraphicsOpacityEffect *m_toastEffect = nullptr;
  QSystemTrayIcon *m_tray = nullptr;
  QWidget *m_overlay = nullptr;
  QLineEdit *m_agentNameInput = nullptr;
  QLabel *m_modalError = nullptr;
  QPushButton *m_createAgentButton = nullptr;
  QMap<QString, AgentEntry> m_agents;
  QSet<QString> m_pendingDownloadDeletedAgents;
  QString m_currentAgentId;
  QString m_controllerUrl;
  quint64 m_lastTrafficSeq = 0;
};
