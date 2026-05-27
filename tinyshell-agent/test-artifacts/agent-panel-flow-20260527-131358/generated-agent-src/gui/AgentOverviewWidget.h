#pragma once
#include "ApiClient.h"
#include "TshStyle.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

class AgentOverviewWidget : public QWidget {
public:
  explicit AgentOverviewWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();
    m_refreshTimer = new QTimer(this);
    connect(m_refreshTimer, &QTimer::timeout, this,
            &AgentOverviewWidget::refresh);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (m_refreshTimer && !m_refreshTimer->isActive()) {
      refresh();
      m_refreshTimer->start(2000);
    }
  }

  void hideEvent(QHideEvent *event) override {
    if (m_refreshTimer)
      m_refreshTimer->stop();
    QWidget::hideEvent(event);
  }

private:
  void refresh() {
    QPointer<AgentOverviewWidget> self(this);
    m_api->getJson("/control/sysinfo", [self](QJsonObject obj, QString err) {
      if (!self)
        return;
      if (!err.isEmpty()) {
        self->m_status->setText("Offline: " + err);
        self->m_status->setStyleSheet(self->pillStyle(TshStyle::DANGER.name()));
        return;
      }
      self->m_sysinfo = obj;
      self->applySysinfo();
    });

    m_api->getJson("/control/connected", [self](QJsonObject obj, QString err) {
      if (!self || !err.isEmpty())
        return;
      self->m_connected = obj;
      self->applyConnected();
    });

    m_api->getJson(QString("/control/events?since_sequence=%1").arg(m_lastSeq),
                   [self](QJsonObject obj, QString err) {
      if (!self || !err.isEmpty())
        return;
      const auto events = obj.value("events").toArray();
      for (const auto &value : events) {
        const auto event = value.toObject();
        const auto seq =
            static_cast<quint64>(event.value("sequence").toDouble());
        if (seq > self->m_lastSeq)
          self->m_lastSeq = seq;
        self->m_events.append(event);
      }
      while (self->m_events.size() > 500)
        self->m_events.removeAt(0);
      self->m_eventBusSize =
          obj.value("event_bus_size_current").toVariant().toLongLong();
      self->m_evictions =
          obj.value("event_bus_evictions_total").toVariant().toLongLong();
      self->m_apiRequests =
          obj.value("api_requests_total").toVariant().toLongLong();
      self->m_queueDepth = obj.value("queue_depth").toInt();
      self->applyEvents();
    });
  }

  void copySnapshot() {
    const QString snapshot =
        QString("Agent: %1 (%2)\nHost: %3\nController API: %4\nConnected "
                "controllers: %5\nCommands ok: %6\nCommands failed: %7\n"
                "Commands blocked: %8\nLast command: %9\nLast update: %10")
            .arg(agentName(), agentId(), hostname(), m_api->baseUrl(),
                 QString::number(connectedCount()), QString::number(m_okCount),
                 QString::number(m_failedCount),
                 QString::number(m_blockedCount), latestCommand(),
                 QDateTime::currentDateTime().toString(Qt::ISODate));
    QApplication::clipboard()->setText(snapshot);
    m_status->setText("Snapshot copied");
    m_status->setStyleSheet(pillStyle(TshStyle::SUCCESS.name()));
  }

private:
  void buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 22);
    root->setSpacing(16);

    auto *top = new QHBoxLayout;
    auto *titleWrap = new QVBoxLayout;
    auto *title = new QLabel("Agent Overview", this);
    title->setStyleSheet("font-size:22px; font-weight:700; color:#e2e8f0;");
    m_subtitle = new QLabel("Local agent identity, controller link, and recent "
                            "command evidence.",
                            this);
    m_subtitle->setStyleSheet("font-size:12px; color:#64748b;");
    titleWrap->addWidget(title);
    titleWrap->addWidget(m_subtitle);
    top->addLayout(titleWrap, 1);

    m_status = new QLabel("Connecting...", this);
    m_status->setStyleSheet(pillStyle(TshStyle::WARNING.name()));
    top->addWidget(m_status);

    auto *copy = new QPushButton("Copy Snapshot", this);
    copy->setFixedHeight(34);
    copy->setStyleSheet(buttonStyle());
    connect(copy, &QPushButton::clicked, this, &AgentOverviewWidget::copySnapshot);
    top->addWidget(copy);
    root->addLayout(top);

    auto *cards = new QGridLayout;
    cards->setSpacing(12);
    m_identityCard = addCard(cards, 0, 0, "AGENT", "Loading", "-");
    m_controllerCard = addCard(cards, 0, 1, "CONTROLLER", "No controller", "-");
    m_commandsCard = addCard(cards, 0, 2, "COMMANDS", "0 ok", "0 failed / 0 blocked");
    m_signalCard = addCard(cards, 0, 3, "SIGNAL", "0 events", "queue 0");
    root->addLayout(cards);

    auto *split = new QGridLayout;
    split->setSpacing(14);

    auto *controllerFrame = makeFrame("CONNECTED CONTROLLERS", this);
    m_controllerRows = qobject_cast<QVBoxLayout *>(controllerFrame->layout());
    split->addWidget(controllerFrame, 0, 0);

    auto *hostFrame = makeFrame("HOST SNAPSHOT", this);
    m_hostRows = qobject_cast<QVBoxLayout *>(hostFrame->layout());
    split->addWidget(hostFrame, 0, 1);

    split->setColumnStretch(0, 1);
    split->setColumnStretch(1, 1);
    root->addLayout(split);

    auto *recentTitle = new QLabel("Recent Command Audit", this);
    recentTitle->setStyleSheet("font-size:15px; font-weight:700; color:#e2e8f0;");
    root->addWidget(recentTitle);

    m_commandTable = new QTableWidget(this);
    m_commandTable->setColumnCount(6);
    m_commandTable->setHorizontalHeaderLabels(
        {"Time", "Controller", "IP", "Command", "Result", "Duration"});
    m_commandTable->horizontalHeader()->setStretchLastSection(false);
    m_commandTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_commandTable->horizontalHeader()->resizeSection(0, 118);
    m_commandTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_commandTable->horizontalHeader()->resizeSection(1, 140);
    m_commandTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_commandTable->horizontalHeader()->resizeSection(2, 120);
    m_commandTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_commandTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
    m_commandTable->horizontalHeader()->resizeSection(4, 96);
    m_commandTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
    m_commandTable->horizontalHeader()->resizeSection(5, 92);
    m_commandTable->verticalHeader()->hide();
    m_commandTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_commandTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_commandTable->setStyleSheet(tableStyle());
    root->addWidget(m_commandTable, 1);
  }

  QFrame *addCard(QGridLayout *grid, int row, int col, const QString &label,
                  const QString &value, const QString &detail) {
    auto *card = new QFrame(this);
    card->setStyleSheet("QFrame { background:#0f1623; border:1px solid #1e2d45; "
                        "border-radius:8px; }");
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(6);
    auto *labelLbl = new QLabel(label, card);
    labelLbl->setObjectName("label");
    labelLbl->setStyleSheet("color:#64748b; font-size:10px; font-weight:700;");
    auto *valueLbl = new QLabel(value, card);
    valueLbl->setObjectName("value");
    valueLbl->setStyleSheet("color:#e2e8f0; font-size:18px; font-weight:700;");
    valueLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *detailLbl = new QLabel(detail, card);
    detailLbl->setObjectName("detail");
    detailLbl->setStyleSheet("color:#93a4b8; font-size:12px;");
    detailLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(labelLbl);
    layout->addWidget(valueLbl);
    layout->addWidget(detailLbl);
    grid->addWidget(card, row, col);
    return card;
  }

  QFrame *makeFrame(const QString &title, QWidget *parent) {
    auto *frame = new QFrame(parent);
    frame->setStyleSheet("QFrame { background:#0f1623; border:1px solid #1e2d45; "
                         "border-radius:8px; }");
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    auto *titleLbl = new QLabel(title, frame);
    titleLbl->setStyleSheet("color:#64748b; font-size:11px; font-weight:700;");
    layout->addWidget(titleLbl);
    return frame;
  }

  void applySysinfo() {
    m_status->setText("Live");
    m_status->setStyleSheet(pillStyle(TshStyle::SUCCESS.name()));
    m_subtitle->setText(QString("%1 on %2").arg(agentName(), hostname()));
    setCard(m_identityCard, agentName(), agentId());
    rebuildHostRows();
  }

  void applyConnected() {
    const int count = connectedCount();
    setCard(m_controllerCard,
            count == 0 ? QString("No controller")
                       : QString("%1 connected").arg(count),
            primaryControllerDetail());
    rebuildControllerRows();
  }

  void applyEvents() {
    m_okCount = 0;
    m_failedCount = 0;
    m_blockedCount = 0;
    for (const auto &value : m_events) {
      const auto event = value.toObject();
      const QString type = event.value("type").toString();
      if (type == "execution_completed")
        ++m_okCount;
      else if (type == "execution_failed")
        ++m_failedCount;
      else if (type == "security_violation" &&
               event.value("state").toString() == "risk_blocked")
        ++m_blockedCount;
    }

    setCard(m_commandsCard, QString("%1 ok").arg(m_okCount),
            QString("%1 failed / %2 blocked").arg(m_failedCount).arg(m_blockedCount));
    setCard(m_signalCard, QString("%1 events").arg(m_eventBusSize),
            QString("API %1 / queue %2 / evicted %3")
                .arg(m_apiRequests)
                .arg(m_queueDepth)
                .arg(m_evictions));
    rebuildCommandTable();
  }

  void rebuildControllerRows() {
    clearRows(m_controllerRows);
    const auto clients = m_connected.value("clients").toArray();
    if (clients.isEmpty()) {
      addRow(m_controllerRows, "Status", "No controller session is active");
      addRow(m_controllerRows, "API endpoint", m_api->baseUrl());
      return;
    }
    for (const auto &value : clients) {
      const auto c = value.toObject();
      const QString id = c.value("controller_id").toString("-");
      const QString ip = c.value("client_ip").toString("-");
      addRow(m_controllerRows, id, QString("%1  since %2  last %3")
                                  .arg(ip, firstSeen(id), lastSeen(id)));
    }
  }

  void rebuildHostRows() {
    clearRows(m_hostRows);
    const qint64 uptime = static_cast<qint64>(m_sysinfo.value("uptime_s").toDouble());
    addRow(m_hostRows, "Agent name", agentName());
    addRow(m_hostRows, "Agent ID", agentId());
    addRow(m_hostRows, "Hostname", hostname());
    addRow(m_hostRows, "Uptime", formatUptime(uptime));
    addRow(m_hostRows, "Load", QString("%1 / %2 / %3")
                              .arg(m_sysinfo.value("load_1").toDouble(), 0, 'f', 2)
                              .arg(m_sysinfo.value("load_5").toDouble(), 0, 'f', 2)
                              .arg(m_sysinfo.value("load_15").toDouble(), 0, 'f', 2));
    addRow(m_hostRows, "Memory", memoryText());
  }

  void rebuildCommandTable() {
    m_commandTable->setRowCount(0);
    for (int i = m_events.size() - 1; i >= 0 && m_commandTable->rowCount() < 12;
         --i) {
      const auto event = m_events[i].toObject();
      const QString type = event.value("type").toString();
      if (type != "execution_completed" && type != "execution_failed" &&
          type != "security_violation")
        continue;
      const int row = m_commandTable->rowCount();
      m_commandTable->insertRow(row);
      setItem(row, 0, prettyTime(event.value("timestamp").toString()));
      setItem(row, 1, event.value("user").toString("-"));
      setItem(row, 2, event.value("client_ip").toString("-"));
      setItem(row, 3, event.value("command").toString("-"));
      setItem(row, 4, resultText(type));
      setItem(row, 5, QString::number(event.value("duration_ms").toVariant().toLongLong()) + " ms");
    }
  }

  void setItem(int row, int col, const QString &text) {
    auto *item = new QTableWidgetItem(text);
    item->setToolTip(text);
    m_commandTable->setItem(row, col, item);
  }

  void addRow(QVBoxLayout *layout, const QString &label, const QString &value) {
    auto *row = new QWidget;
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);
    auto *key = new QLabel(label, row);
    key->setFixedWidth(120);
    key->setStyleSheet("color:#64748b; font-size:12px;");
    auto *val = new QLabel(value, row);
    val->setWordWrap(true);
    val->setTextInteractionFlags(Qt::TextSelectableByMouse);
    val->setStyleSheet("color:#dfffea; font-size:12px;");
    lay->addWidget(key);
    lay->addWidget(val, 1);
    layout->addWidget(row);
  }

  static void clearRows(QVBoxLayout *layout) {
    if (!layout)
      return;
    while (layout->count() > 1) {
      QLayoutItem *item = layout->takeAt(1);
      if (item->widget())
        item->widget()->deleteLater();
      delete item;
    }
  }

  void setCard(QFrame *card, const QString &value, const QString &detail) {
    if (auto *valueLbl = card->findChild<QLabel *>("value"))
      valueLbl->setText(value);
    if (auto *detailLbl = card->findChild<QLabel *>("detail"))
      detailLbl->setText(detail);
  }

  int connectedCount() const {
    return m_connected.value("clients").toArray().size();
  }

  QString primaryControllerDetail() const {
    const auto clients = m_connected.value("clients").toArray();
    if (clients.isEmpty())
      return m_api->baseUrl();
    const auto first = clients.first().toObject();
    return first.value("controller_id").toString("-") + " @ " +
           first.value("client_ip").toString("-");
  }

  QString firstSeen(const QString &controller) const {
    for (const auto &value : m_events) {
      const auto event = value.toObject();
      if (event.value("type").toString() == "client_connected" &&
          event.value("user").toString() == controller)
        return prettyTime(event.value("timestamp").toString());
    }
    return "unknown";
  }

  QString lastSeen(const QString &controller) const {
    for (int i = m_events.size() - 1; i >= 0; --i) {
      const auto event = m_events[i].toObject();
      if (event.value("user").toString() == controller)
        return prettyTime(event.value("timestamp").toString());
    }
    return "now";
  }

  QString latestCommand() const {
    for (int i = m_events.size() - 1; i >= 0; --i) {
      const auto event = m_events[i].toObject();
      const QString cmd = event.value("command").toString();
      const QString type = event.value("type").toString();
      if (!cmd.isEmpty() &&
          (type == "execution_completed" || type == "execution_failed" ||
           type == "security_violation" || type == "execution_started"))
        return cmd;
    }
    return "-";
  }

  QString agentName() const {
    return m_sysinfo.value("agent_name").toString("This agent");
  }

  QString agentId() const { return m_sysinfo.value("agent_id").toString("-"); }

  QString hostname() const { return m_sysinfo.value("hostname").toString("-"); }

  QString memoryText() const {
    const quint64 total =
        static_cast<quint64>(m_sysinfo.value("mem_total_kb").toDouble());
    const quint64 used =
        static_cast<quint64>(m_sysinfo.value("mem_used_kb").toDouble());
    const double pct = total > 0 ? 100.0 * double(used) / double(total) : 0.0;
    return QString("%1 of %2 (%3%)")
        .arg(fmtKb(used), fmtKb(total))
        .arg(pct, 0, 'f', 1);
  }

  static QString fmtKb(quint64 kb) {
    if (kb >= 1048576)
      return QString("%1 GB").arg(double(kb) / 1048576.0, 0, 'f', 1);
    if (kb >= 1024)
      return QString("%1 MB").arg(double(kb) / 1024.0, 0, 'f', 1);
    return QString("%1 KB").arg(kb);
  }

  static QString formatUptime(qint64 sec) {
    if (sec <= 0)
      return "-";
    const qint64 days = sec / 86400;
    const qint64 hours = (sec % 86400) / 3600;
    const qint64 mins = (sec % 3600) / 60;
    if (days > 0)
      return QString("%1d %2h %3m").arg(days).arg(hours).arg(mins);
    return QString("%1h %2m").arg(hours).arg(mins);
  }

  static QString prettyTime(const QString &iso) {
    const auto dt = QDateTime::fromString(iso, Qt::ISODate);
    if (dt.isValid())
      return dt.toLocalTime().toString("MM-dd hh:mm:ss");
    return iso.right(12);
  }

  static QString resultText(const QString &type) {
    if (type == "execution_completed")
      return "Success";
    if (type == "security_violation")
      return "Blocked";
    return "Failed";
  }

  static QString pillStyle(const QString &color) {
    return QString("background:#0f1623; border:1px solid #1e2d45; "
                   "border-radius:8px; color:%1; font-size:12px; "
                   "font-weight:700; padding:7px 10px;")
        .arg(color);
  }

  static QString buttonStyle() {
    return "QPushButton { background:#3b82f6; border:none; border-radius:6px; "
           "color:#ffffff; padding:0 14px; font-weight:600; }"
           "QPushButton:hover { background:#60a5fa; }";
  }

  static QString tableStyle() {
    return "QTableWidget { background:#0f1623; border:1px solid #1e2d45; "
           "border-radius:8px; color:#e2e8f0; gridline-color:#162032; }"
           "QHeaderView::section { background:#0b1120; border:none; padding:8px; "
           "font-weight:600; color:#64748b; }"
           "QTableWidget::item { padding:8px; border-bottom:1px solid #162032; }"
           "QTableWidget::item:selected { background:#3b82f622; }";
  }

  tsh::ApiClient *m_api = nullptr;
  QLabel *m_subtitle = nullptr;
  QLabel *m_status = nullptr;
  QFrame *m_identityCard = nullptr;
  QFrame *m_controllerCard = nullptr;
  QFrame *m_commandsCard = nullptr;
  QFrame *m_signalCard = nullptr;
  QVBoxLayout *m_controllerRows = nullptr;
  QVBoxLayout *m_hostRows = nullptr;
  QTableWidget *m_commandTable = nullptr;
  QTimer *m_refreshTimer = nullptr;

  QJsonObject m_sysinfo;
  QJsonObject m_connected;
  QJsonArray m_events;
  quint64 m_lastSeq = 0;
  qint64 m_eventBusSize = 0;
  qint64 m_evictions = 0;
  qint64 m_apiRequests = 0;
  int m_queueDepth = 0;
  int m_okCount = 0;
  int m_failedCount = 0;
  int m_blockedCount = 0;
};
