#pragma once
#include "ApiClient.h"
#include "MetricCard.h"
#include "TrafficGraphWidget.h"
#include "TshStyle.h"
#include <QAbstractItemView>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMap>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class DashboardWidget : public QWidget {
  Q_OBJECT
public:
  explicit DashboardWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();

    auto *clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, &DashboardWidget::updateClock);
    clock->start(1000);
    updateClock();

    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &DashboardWidget::refresh);
    m_timer->start(3000);
    refresh();
  }

signals:
  void agentSelected(const QString &agentId);

public slots:
  void setLocalFallbackAgents(const QJsonArray &agents) {
    m_localFallbackAgents = agents;
    if (!agents.isEmpty())
      renderAgents(agents);
  }

  void refresh() {
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    m_api->getText(QStringLiteral("/metrics"), [this, started](QString body, QString err) {
      const qint64 elapsed = qMax<qint64>(1, QDateTime::currentMSecsSinceEpoch() - started);
      m_activityGraph->addSample(err.isEmpty()
                                     ? body.toUtf8().size() * 1000.0 / double(elapsed)
                                     : 0.0);
    });

    m_api->getJson(QStringLiteral("/control/agents"),
                   [this](QJsonObject obj, QString err) {
                     if (!err.isEmpty()) {
                       addEvent(QString(), QStringLiteral("Controller unreachable"),
                                QStringLiteral("offline"), TshStyle::DANGER, true);
                       return;
                     }
                     const QJsonArray agents =
                         obj.value(QStringLiteral("agents")).toArray();
                     renderAgents(mergedAgentArrays(agents,
                                                    m_localFallbackAgents));
                   });
  }

private:
  void buildUi() {
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background:%1; }")
                              .arg(TshStyle::BG_BASE.name()));

    auto *root = new QWidget;
    root->setObjectName(QStringLiteral("dashboardRoot"));
    root->setStyleSheet(QStringLiteral("QWidget#dashboardRoot { background:%1; }")
                            .arg(TshStyle::BG_BASE.name()));
    auto *vbox = new QVBoxLayout(root);
    vbox->setContentsMargins(32, 28, 32, 28);
    vbox->setSpacing(18);

    auto *header = new QHBoxLayout;
    m_greeting = new QLabel(root);
    m_greeting->setStyleSheet(QStringLiteral(
        "font-size:18px; font-weight:600; color:%1; padding-bottom:18px;")
                                  .arg(TshStyle::TEXT_PRIMARY.name()));
    m_clock = new QLabel(root);
    m_clock->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_clock->setStyleSheet(QStringLiteral(
        "font-size:13px; color:%1; font-family:'JetBrains Mono','Fira Code',monospace; "
        "padding-bottom:18px;")
                               .arg(TshStyle::TEXT_SECONDARY.name()));
    header->addWidget(m_greeting);
    header->addStretch();
    header->addWidget(m_clock);
    vbox->addLayout(header);

    auto *cards = new QHBoxLayout;
    cards->setSpacing(12);
    m_totalCard = new MetricCard(QStringLiteral("Total Agents"), TshStyle::ACCENT, root);
    m_onlineCard = new MetricCard(QStringLiteral("Online"), TshStyle::SUCCESS, root);
    m_pendingCard = new MetricCard(QStringLiteral("Pending Install"), TshStyle::WARNING, root);
    m_offlineCard = new MetricCard(QStringLiteral("Offline"), TshStyle::DANGER, root);
    cards->addWidget(m_totalCard);
    cards->addWidget(m_onlineCard);
    cards->addWidget(m_pendingCard);
    cards->addWidget(m_offlineCard);
    vbox->addLayout(cards);

    auto *columns = new QHBoxLayout;
    columns->setSpacing(18);
    m_activityGraph = new TrafficGraphWidget(root);
    m_activityGraph->setTitle(QStringLiteral("Network Activity"));
    m_activityGraph->setMaximumHeight(260);
    m_activityGraph->setMinimumHeight(200);
    columns->addWidget(m_activityGraph, 3);

    auto *eventsPanel = new QFrame(root);
    eventsPanel->setObjectName(QStringLiteral("eventsPanel"));
    eventsPanel->setStyleSheet(QStringLiteral(
        "QFrame#eventsPanel { background:%1; border:1px solid %2; border-radius:10px; }")
                                   .arg(TshStyle::BG_CARD.name(), TshStyle::BORDER.name()));
    auto *eventsLayout = new QVBoxLayout(eventsPanel);
    eventsLayout->setContentsMargins(16, 14, 16, 12);
    eventsLayout->setSpacing(10);
    auto *eventsTitle = new QLabel(QStringLiteral("Recent Events"), eventsPanel);
    eventsTitle->setStyleSheet(QStringLiteral(
        "font-size:11px; font-weight:700; color:%1; letter-spacing:1px;")
                                   .arg(TshStyle::TEXT_SECONDARY.name()));
    m_events = new QListWidget(eventsPanel);
    m_events->setFrameShape(QFrame::NoFrame);
    m_events->setSelectionMode(QAbstractItemView::SingleSelection);
    m_events->setUniformItemSizes(true);
    m_events->setStyleSheet(QStringLiteral(
        "QListWidget { background:transparent; border:none; outline:none; }"
        "QListWidget::item { height:38px; border-bottom:1px solid #1e2d45; "
        "padding:0 4px; color:%1; }"
        "QListWidget::item:selected { background:#3b82f622; color:%1; }"
        "QListWidget::item:hover { background:#162032; }")
                                .arg(TshStyle::TEXT_PRIMARY.name()));
    connect(m_events, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
      const QString agentId = item->data(Qt::UserRole).toString();
      if (!agentId.isEmpty())
        emit agentSelected(agentId);
    });
    eventsLayout->addWidget(eventsTitle);
    eventsLayout->addWidget(m_events, 1);
    columns->addWidget(eventsPanel, 2);
    vbox->addLayout(columns, 1);

    vbox->addStretch();
    scroll->setWidget(root);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);
  }

  void updateClock() {
    const QDateTime now = QDateTime::currentDateTime();
    const int hour = now.time().hour();
    const QString dayPart = hour < 12 ? QStringLiteral("morning")
                          : hour < 17 ? QStringLiteral("afternoon")
                                      : QStringLiteral("evening");
    m_greeting->setText(QStringLiteral("Good %1, Commander").arg(dayPart));
    m_clock->setText(now.toString(QStringLiteral("ddd dd MMM yyyy  hh:mm:ss")));
  }

  void renderAgents(const QJsonArray &agents) {
    int total = 0;
    int online = 0;
    int pending = 0;
    int offline = 0;

    for (const QJsonValue &value : agents) {
      const QJsonObject agent = value.toObject();
      const QString id = agent.value(QStringLiteral("agent_id")).toString();
      if (id.isEmpty())
        continue;
      ++total;
      const QString name = agent.value(QStringLiteral("agent_name")).toString(id);
      const QString status = normalizedStatus(agent);
      const QString previous = m_previousStatus.value(id);
      if (status == QStringLiteral("running"))
        ++online;
      else if (status == QStringLiteral("pending_install") ||
               status == QStringLiteral("installing"))
        ++pending;
      else
        ++offline;

      if (previous.isEmpty()) {
        addEvent(id, initialEventText(name, status), status, colorForStatus(status));
      } else if (previous != status) {
        addEvent(id, transitionEventText(name, previous, status), status,
                 colorForStatus(status));
      }
      m_previousStatus[id] = status;
    }

    m_totalCard->setValue(QString::number(total));
    m_totalCard->setSub(QStringLiteral("registered endpoints"));
    m_onlineCard->setValue(QString::number(online));
    m_onlineCard->setSub(QStringLiteral("calling home now"));
    m_pendingCard->setValue(QString::number(pending));
    m_pendingCard->setSub(QStringLiteral("awaiting installer run"));
    m_offlineCard->setValue(QString::number(offline));
    m_offlineCard->setSub(QStringLiteral("no recent heartbeat"));

    updateEventsPlaceholder();
  }

  static QJsonArray mergedAgentArrays(const QJsonArray &primary,
                                      const QJsonArray &fallback) {
    if (fallback.isEmpty())
      return primary;
    QMap<QString, QJsonObject> byId;
    auto upsert = [&byId](const QJsonValue &value) {
      const QJsonObject agent = value.toObject();
      const QString id =
          agent.value(QStringLiteral("agent_id"))
              .toString(agent.value(QStringLiteral("id")).toString());
      if (!id.isEmpty())
        byId[id] = agent;
    };
    for (const QJsonValue &value : fallback)
      upsert(value);
    for (const QJsonValue &value : primary)
      upsert(value);
    QJsonArray out;
    for (const QJsonObject &agent : byId)
      out.append(agent);
    return out;
  }

  static QString normalizedStatus(const QJsonObject &agent) {
    const QString service = agent.value(QStringLiteral("service_status")).toString();
    const QString status = agent.value(QStringLiteral("status")).toString();
    const QString trust = agent.value(QStringLiteral("trust_state")).toString();
    if (service == QStringLiteral("running"))
      return QStringLiteral("running");
    if (service == QStringLiteral("pending_install") ||
        service == QStringLiteral("installing") ||
        status == QStringLiteral("awaiting_install") ||
        status == QStringLiteral("installing") ||
        trust == QStringLiteral("token_issued"))
      return service == QStringLiteral("installing") ? QStringLiteral("installing")
                                                     : QStringLiteral("pending_install");
    const QDateTime lastSeen =
        QDateTime::fromString(agent.value(QStringLiteral("last_seen")).toString(), Qt::ISODate);
    const qint64 age = lastSeen.isValid() ? lastSeen.secsTo(QDateTime::currentDateTime()) : -1;
    if (age >= 0 && age < 120)
      return QStringLiteral("running");
    return QStringLiteral("offline");
  }

  static QColor colorForStatus(const QString &status) {
    if (status == QStringLiteral("running"))
      return TshStyle::SUCCESS;
    if (status == QStringLiteral("pending_install") || status == QStringLiteral("installing"))
      return TshStyle::WARNING;
    return TshStyle::DANGER;
  }

  static QString initialEventText(const QString &name, const QString &status) {
    if (status == QStringLiteral("running"))
      return QStringLiteral("● %1 came online   ·   just now").arg(name);
    if (status == QStringLiteral("installing"))
      return QStringLiteral("● %1 installing   ·   just now").arg(name);
    if (status == QStringLiteral("pending_install"))
      return QStringLiteral("● %1 awaiting install   ·   just now").arg(name);
    return QStringLiteral("✗ %1 offline   ·   just now").arg(name);
  }

  static QString transitionEventText(const QString &name, const QString &from,
                                     const QString &to) {
    Q_UNUSED(from);
    if (to == QStringLiteral("running"))
      return QStringLiteral("● %1 came online   ·   just now").arg(name);
    if (to == QStringLiteral("installing"))
      return QStringLiteral("● %1 installing   ·   just now").arg(name);
    if (to == QStringLiteral("pending_install"))
      return QStringLiteral("● %1 awaiting install   ·   just now").arg(name);
    return QStringLiteral("✗ %1 went offline   ·   just now").arg(name);
  }

  void addEvent(const QString &agentId, const QString &text, const QString &status,
                const QColor &color, bool connectionError = false) {
    if (!m_events)
      return;
    if (connectionError && !hasAgentEvents()) {
      if (text == m_lastEventText)
        ++m_lastEventCount;
      else {
        m_lastEventText = text;
        m_lastEventCount = 1;
      }
      showEventsPlaceholder();
      return;
    }

    if (isPlaceholderItem(m_events->count() > 0 ? m_events->item(0) : nullptr))
      delete m_events->takeItem(0);

    if (text == m_lastEventText && m_events->count() > 0 &&
        !isPlaceholderItem(m_events->item(0))) {
      ++m_lastEventCount;
      m_events->item(0)->setText(QStringLiteral("%1  (×%2)")
                                     .arg(m_lastEventText)
                                     .arg(m_lastEventCount));
      return;
    }

    m_lastEventText = text;
    m_lastEventCount = 1;

    auto *item = new QListWidgetItem(text);
    item->setData(Qt::UserRole, agentId);
    item->setData(Qt::UserRole + 1, connectionError);
    item->setData(Qt::UserRole + 2, false);
    item->setSizeHint(QSize(1, 38));
    item->setForeground(color);
    QFont f = item->font();
    f.setPointSize(11);
    f.setWeight(status == QStringLiteral("running") ? QFont::DemiBold : QFont::Medium);
    item->setFont(f);
    m_events->insertItem(0, item);
    while (m_events->count() > 50)
      delete m_events->takeItem(m_events->count() - 1);
  }

  bool hasAgentEvents() const {
    if (!m_events)
      return false;
    for (int i = 0; i < m_events->count(); ++i) {
      const QListWidgetItem *item = m_events->item(i);
      if (!isPlaceholderItem(item) &&
          !item->data(Qt::UserRole + 1).toBool())
        return true;
    }
    return false;
  }

  void updateEventsPlaceholder() {
    if (!m_events)
      return;
    if (m_events->count() == 0 || !hasAgentEvents())
      showEventsPlaceholder();
  }

  void showEventsPlaceholder() {
    if (!m_events)
      return;
    m_events->clear();
    auto *item = new QListWidgetItem(
        QStringLiteral("No agent events yet.\nEvents will appear here when agents connect."));
    item->setData(Qt::UserRole, QString());
    item->setData(Qt::UserRole + 1, false);
    item->setData(Qt::UserRole + 2, true);
    item->setTextAlignment(Qt::AlignCenter);
    item->setSizeHint(QSize(1, 120));
    item->setForeground(TshStyle::TEXT_MUTED);
    QFont f = item->font();
    f.setPointSize(11);
    item->setFont(f);
    m_events->addItem(item);
  }

  static bool isPlaceholderItem(const QListWidgetItem *item) {
    return item && item->data(Qt::UserRole + 2).toBool();
  }

  tsh::ApiClient *m_api = nullptr;
  QTimer *m_timer = nullptr;
  QLabel *m_greeting = nullptr;
  QLabel *m_clock = nullptr;
  MetricCard *m_totalCard = nullptr;
  MetricCard *m_onlineCard = nullptr;
  MetricCard *m_pendingCard = nullptr;
  MetricCard *m_offlineCard = nullptr;
  TrafficGraphWidget *m_activityGraph = nullptr;
  QListWidget *m_events = nullptr;
  QMap<QString, QString> m_previousStatus;
  QJsonArray m_localFallbackAgents;
  QString m_lastEventText;
  int m_lastEventCount = 0;
};
