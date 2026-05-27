#pragma once
#include "ApiClient.h"
#include "TrafficGraphWidget.h"
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class MemoryGraphMap : public QWidget {
public:
  explicit MemoryGraphMap(QWidget *parent = nullptr) : QWidget(parent) {
    setMinimumHeight(220);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  void setMemory(quint64 totalKb, quint64 usedKb, quint64 availableKb) {
    m_totalKb = totalKb;
    m_usedKb = usedKb;
    m_availableKb = availableKb;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = rect().adjusted(1, 1, -1, -1);
    p.setPen(QPen(QColor("#1e2d45"), 1));
    p.setBrush(QColor("#0f1623"));
    p.drawRoundedRect(panel, 8, 8);

    p.setPen(QColor("#64748b"));
    QFont titleFont = font();
    titleFont.setPointSize(9);
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.drawText(panel.adjusted(16, 12, -16, -12), Qt::AlignTop | Qt::AlignLeft,
               "MEMORY GRAPH");

    const double pct =
        m_totalKb > 0 ? 100.0 * double(m_usedKb) / double(m_totalKb) : 0.0;
    const QColor usedColor = pct >= 80.0   ? QColor("#ef4444")
                             : pct >= 55.0 ? QColor("#f59e0b")
                                           : QColor("#3b82f6");
    const QPointF total(panel.center().x(), panel.top() + 106);
    const QPointF used(panel.left() + panel.width() * 0.27, panel.top() + 154);
    const QPointF avail(panel.right() - panel.width() * 0.27,
                        panel.top() + 154);

    drawNode(p, total, 54, QColor("#3b82f6"), "Total", fmtKb(m_totalKb));
    drawNode(p, used, 48, usedColor, "Used",
             QString("%1%").arg(pct, 0, 'f', 1));
    drawNode(p, avail, 48, QColor("#60a5fa"), "Available",
             fmtKb(m_availableKb));
  }

private:
  static void drawNode(QPainter &p, const QPointF &center, double radius,
                       const QColor &color, const QString &label,
                       const QString &value) {
    QColor shadow("#000000");
    shadow.setAlpha(18);
    p.setPen(Qt::NoPen);
    p.setBrush(shadow);
    p.drawEllipse(center + QPointF(0, 4), radius, radius);

    QColor fill = color;
    fill.setAlpha(24);
    p.setBrush(fill);
    p.setPen(QPen(color, 2));
    p.drawEllipse(center, radius, radius);

    p.setPen(color);
    QFont valueFont = p.font();
    valueFont.setPointSize(12);
    valueFont.setBold(true);
    p.setFont(valueFont);
    p.drawText(QRectF(center.x() - radius, center.y() - 16, radius * 2, 22),
               Qt::AlignCenter, value);

    p.setPen(QColor("#64748b"));
    QFont labelFont = p.font();
    labelFont.setPointSize(8);
    labelFont.setBold(true);
    p.setFont(labelFont);
    p.drawText(QRectF(center.x() - radius, center.y() + 8, radius * 2, 20),
               Qt::AlignCenter, label);
  }

  static QString fmtKb(quint64 kb) {
    if (kb >= 1048576)
      return QString("%1 GB").arg(double(kb) / 1048576.0, 0, 'f', 1);
    if (kb >= 1024)
      return QString("%1 MB").arg(double(kb) / 1024.0, 0, 'f', 1);
    return QString("%1 KB").arg(kb);
  }

  quint64 m_totalKb = 0;
  quint64 m_usedKb = 0;
  quint64 m_availableKb = 0;
};

// Shows the installed agent host's system info polled from GET /control/sysinfo
// and currently connected controllers from GET /control/connected.
class ServerSysInfoWidget : public QWidget {
  Q_OBJECT
public:
  explicit ServerSysInfoWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();
    m_refreshTimer = new QTimer(this);
    connect(m_refreshTimer, &QTimer::timeout, this,
            &ServerSysInfoWidget::refresh);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (m_refreshTimer && !m_refreshTimer->isActive()) {
      refresh();
      m_refreshTimer->start(5000);
    }
  }

  void hideEvent(QHideEvent *event) override {
    if (m_refreshTimer)
      m_refreshTimer->stop();
    QWidget::hideEvent(event);
  }

private slots:
  void refresh() {
    QPointer<ServerSysInfoWidget> self(this);
    m_api->getJson("/control/sysinfo", [self](QJsonObject obj, QString err) {
      if (!self)
        return;
      if (!err.isEmpty()) {
        self->m_statusLbl->setText("Connection error: " + err);
        return;
      }
      self->m_statusLbl->setText(
          "Last update: " + QDateTime::currentDateTime().toString("hh:mm:ss"));
      self->applyJson(obj);
    });
    m_api->getJson("/control/connected", [self](QJsonObject obj, QString err) {
      if (!self || !err.isEmpty())
        return;
      self->applyConnected(obj);
    });
  }

private:
  void buildUi() {
    auto *outerLay = new QVBoxLayout(this);
    outerLay->setContentsMargins(0, 0, 0, 0);

    m_pages = new QStackedWidget(this);
    m_pages->setStyleSheet("background:#090d14;");
    m_pages->addWidget(buildOverviewPage());
    m_pages->addWidget(buildDetailPage());
    outerLay->addWidget(m_pages);
  }

  QWidget *buildOverviewPage() {
    auto *scroll = makeScroll();
    auto *root = new QWidget;
    root->setStyleSheet("background:#090d14;");
    auto *layout = new QVBoxLayout(root);
    layout->setContentsMargins(28, 24, 28, 28);
    layout->setSpacing(16);

    auto *title = new QLabel("Host Telemetry", root);
    title->setStyleSheet("font-size:22px; font-weight:700; color:#e2e8f0;");
    layout->addWidget(title);

    m_statusLbl = new QLabel("Connecting...", root);
    m_statusLbl->setStyleSheet("font-size:12px; color:#64748b;");
    layout->addWidget(m_statusLbl);

    auto *mapRow = new QGridLayout;
    mapRow->setSpacing(14);
    m_serverCard = makeServerCard(root);
    mapRow->addWidget(m_serverCard, 0, 0);
    m_memoryGraph = new MemoryGraphMap(root);
    mapRow->addWidget(m_memoryGraph, 0, 1);
    mapRow->setColumnStretch(0, 2);
    mapRow->setColumnStretch(1, 3);
    layout->addLayout(mapRow);

    m_memoryTrend = new TrafficGraphWidget(root);
    m_memoryTrend->setTitle("Memory pressure over time");
    m_memoryTrend->setThresholds(55.0, 80.0);
    layout->addWidget(m_memoryTrend);

    auto *clientTitle = new QLabel("Connected Controllers", root);
    clientTitle->setStyleSheet(
        "font-size:15px; font-weight:700; color:#e2e8f0;");
    layout->addWidget(clientTitle);

    m_clientsGrid = new QGridLayout;
    m_clientsGrid->setSpacing(10);
    layout->addLayout(m_clientsGrid);

    layout->addStretch();
    scroll->setWidget(root);
    return scroll;
  }

  QWidget *buildDetailPage() {
    auto *scroll = makeScroll();
    auto *root = new QWidget;
    root->setStyleSheet("background:#090d14;");
    auto *layout = new QVBoxLayout(root);
    layout->setContentsMargins(28, 24, 28, 28);
    layout->setSpacing(14);

    auto *top = new QHBoxLayout;
    auto *back = new QPushButton("Back to overview", root);
    back->setFixedHeight(34);
    back->setStyleSheet(buttonStyle("#1e2d45", "#162032"));
    connect(back, &QPushButton::clicked, this,
            [this] { m_pages->setCurrentIndex(0); });
    auto *title = new QLabel("Agent Host Detail", root);
    title->setStyleSheet("font-size:22px; font-weight:700; color:#e2e8f0;");
    top->addWidget(title);
    top->addStretch();
    top->addWidget(back);
    layout->addLayout(top);

    m_identityFrame = makeGroup("Identity", root);
    auto *identityLay = groupLayout(m_identityFrame);
    m_agentNameRow = addRow(identityLay, "Agent name");
    m_agentIdRow = addRow(identityLay, "Agent ID");
    m_hostnameRow = addRow(identityLay, "Hostname");
    m_kernelRow = addRow(identityLay, "Kernel");
    m_uptimeRow = addRow(identityLay, "Uptime");
    m_loadRow = addRow(identityLay, "Load avg");
    layout->addWidget(m_identityFrame);

    m_cpuFrame = makeGroup("CPU", root);
    auto *cpuLay = groupLayout(m_cpuFrame);
    m_cpuModelRow = addRow(cpuLay, "Model");
    m_cpuCoresRow = addRow(cpuLay, "Cores");
    layout->addWidget(m_cpuFrame);

    m_memoryFrame = makeGroup("Memory", root);
    auto *memLay = groupLayout(m_memoryFrame);
    m_memTotalRow = addRow(memLay, "Total");
    m_memUsedRow = addRow(memLay, "Used");
    m_memFreeRow = addRow(memLay, "Available");
    m_memPctRow = addRow(memLay, "Usage");
    layout->addWidget(m_memoryFrame);

    m_diskFrame = makeGroup("Disk", root);
    layout->addWidget(m_diskFrame);
    m_netFrame = makeGroup("Network", root);
    layout->addWidget(m_netFrame);
    m_clientFrame = makeGroup("Connected Controllers", root);
    layout->addWidget(m_clientFrame);

    layout->addStretch();
    scroll->setWidget(root);
    return scroll;
  }

  void applyJson(const QJsonObject &o) {
    const QString agentName = o.value("agent_name").toString("This agent");
    const QString agentId = o.value("agent_id").toString("-");
    const QString hostname = o.value("hostname").toString("-");

    m_agentNameRow->setText(agentName);
    m_agentIdRow->setText(agentId);
    m_hostnameRow->setText(hostname);
    m_kernelRow->setText(o.value("kernel").toString("-"));

    const qint64 upSec = static_cast<qint64>(o.value("uptime_s").toDouble());
    if (upSec > 0) {
      const int h = int(upSec) / 3600;
      const int m = (int(upSec) % 3600) / 60;
      const int s = int(upSec) % 60;
      m_uptimeRow->setText(QString("%1h %2m %3s").arg(h).arg(m).arg(s));
    }

    m_loadRow->setText(QString("%1  %2  %3  (1 / 5 / 15 min)")
                           .arg(o.value("load_1").toDouble(), 0, 'f', 2)
                           .arg(o.value("load_5").toDouble(), 0, 'f', 2)
                           .arg(o.value("load_15").toDouble(), 0, 'f', 2));

    m_cpuModelRow->setText(o.value("cpu_model").toString("-"));
    m_cpuCoresRow->setText(QString::number(o.value("cpu_cores").toInt()));

    const quint64 memTotal =
        static_cast<quint64>(o.value("mem_total_kb").toDouble());
    const quint64 memUsed =
        static_cast<quint64>(o.value("mem_used_kb").toDouble());
    const quint64 memAvail =
        static_cast<quint64>(o.value("mem_available_kb").toDouble());
    const double memPct =
        memTotal > 0 ? 100.0 * double(memUsed) / double(memTotal) : 0.0;

    m_memTotalRow->setText(fmtKb(memTotal));
    m_memUsedRow->setText(fmtKb(memUsed));
    m_memFreeRow->setText(fmtKb(memAvail));
    m_memPctRow->setText(QString("%1%").arg(memPct, 0, 'f', 1));
    m_memoryGraph->setMemory(memTotal, memUsed, memAvail);
    m_memoryTrend->addSample(memPct, QString("%1%").arg(memPct, 0, 'f', 1));
    updateServerCard(agentName, agentId, hostname, memPct);

    clearLayout(groupLayout(m_diskFrame));
    const auto disks = o.value("disks").toArray();
    if (disks.isEmpty())
      addDynRow(groupLayout(m_diskFrame), "-", "No block devices found");
    for (const auto &d : disks) {
      const auto dd = d.toObject();
      const QString val = QString("%1 GB / %2 GB (%3%)")
                              .arg(dd.value("used_gb").toDouble(), 0, 'f', 1)
                              .arg(dd.value("total_gb").toDouble(), 0, 'f', 1)
                              .arg(dd.value("pct").toDouble(), 0, 'f', 1);
      addDynRow(groupLayout(m_diskFrame), dd.value("mount").toString(), val);
    }

    clearLayout(groupLayout(m_netFrame));
    const auto ifaces = o.value("interfaces").toArray();
    if (ifaces.isEmpty())
      addDynRow(groupLayout(m_netFrame), "-", "No interfaces found");
    for (const auto &i : ifaces) {
      const auto ii = i.toObject();
      const quint64 rx = static_cast<quint64>(ii.value("rx_bytes").toDouble());
      const quint64 tx = static_cast<quint64>(ii.value("tx_bytes").toDouble());
      addDynRow(groupLayout(m_netFrame), ii.value("name").toString(),
                QString("RX: %1   TX: %2").arg(fmtBytes(rx), fmtBytes(tx)));
    }
  }

  void applyConnected(const QJsonObject &o) {
    clearLayout(groupLayout(m_clientFrame));
    clearGrid(m_clientsGrid);
    const auto clients = o.value("clients").toArray();
    if (clients.isEmpty()) {
      addDynRow(groupLayout(m_clientFrame), "-",
                "No controllers currently connected");
      m_clientsGrid->addWidget(makeEmptyClientCard(), 0, 0);
      return;
    }

    int index = 0;
    for (const auto &c : clients) {
      const auto cc = c.toObject();
      const QString id = cc.value("controller_id").toString("-");
      const QString ip = cc.value("client_ip").toString("-");
      addDynRow(groupLayout(m_clientFrame), id, ip);
      m_clientsGrid->addWidget(makeClientCard(id, ip), index / 3, index % 3);
      ++index;
    }
  }

  QScrollArea *makeScroll() {
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background:#090d14; }");
    return scroll;
  }

  QPushButton *makeServerCard(QWidget *parent) {
    auto *btn = new QPushButton(parent);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setMinimumHeight(220);
    btn->setStyleSheet(cardButtonStyle("#3b82f6"));
    btn->setText("Installed agent\nLoading...\nOpen host detail");
    connect(btn, &QPushButton::clicked, this,
            [this] { m_pages->setCurrentIndex(1); });
    return btn;
  }

  QWidget *makeClientCard(const QString &id, const QString &ip) {
    auto *btn = new QPushButton;
    btn->setCursor(Qt::PointingHandCursor);
    btn->setMinimumHeight(96);
    btn->setStyleSheet(cardButtonStyle("#64748b"));
    btn->setText("Controller\n" + id + "\n" + ip);
    connect(btn, &QPushButton::clicked, this,
            [this] { m_pages->setCurrentIndex(1); });
    return btn;
  }

  QWidget *makeEmptyClientCard() {
    auto *card = new QFrame;
    card->setMinimumHeight(90);
    card->setStyleSheet("QFrame { background:#0f1623; border:1px dashed #1e2d45;"
                        " border-radius:8px; }");
    auto *lay = new QVBoxLayout(card);
    auto *lbl = new QLabel("No connected controllers", card);
    lbl->setAlignment(Qt::AlignCenter);
    lbl->setStyleSheet("color:#64748b; font-size:12px;");
    lay->addWidget(lbl);
    return card;
  }

  void updateServerCard(const QString &agentName, const QString &agentId,
                        const QString &hostname, double memPct) {
    const QString title = agentName.isEmpty() ? hostname : agentName;
    m_serverCard->setText(QString("Installed agent\n%1\n%2\nMemory %3%")
                              .arg(title, agentId)
                              .arg(memPct, 0, 'f', 1));
  }

  QFrame *makeGroup(const QString &title, QWidget *parent) {
    auto *frame = new QFrame(parent);
    frame->setStyleSheet("QFrame { background:#0f1623; border:1px solid #1e2d45;"
                         " border-radius:8px; }");
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    auto *titleLbl = new QLabel(title.toUpper(), frame);
    titleLbl->setStyleSheet("color:#64748b; font-size:11px; font-weight:700;");
    layout->addWidget(titleLbl);
    return frame;
  }

  QVBoxLayout *groupLayout(QFrame *frame) const {
    return qobject_cast<QVBoxLayout *>(frame->layout());
  }

  QLabel *addRow(QVBoxLayout *layout, const QString &label) {
    auto *row = new QWidget;
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);
    auto *lbl = new QLabel(label, row);
    lbl->setFixedWidth(130);
    lbl->setStyleSheet("color:#64748b; font-size:12px;");
    auto *val = new QLabel("-", row);
    val->setStyleSheet("color:#dfffea; font-size:12px;");
    val->setWordWrap(true);
    val->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(lbl);
    lay->addWidget(val, 1);
    layout->addWidget(row);
    return val;
  }

  void addDynRow(QVBoxLayout *layout, const QString &label,
                 const QString &value) {
    addRow(layout, label)->setText(value);
  }

  void clearLayout(QLayout *layout) {
    if (!layout)
      return;
    while (layout->count() > 1) {
      QLayoutItem *item = layout->takeAt(1);
      if (item->widget())
        item->widget()->deleteLater();
      delete item;
    }
  }

  void clearGrid(QGridLayout *layout) {
    if (!layout)
      return;
    QLayoutItem *item = nullptr;
    while ((item = layout->takeAt(0)) != nullptr) {
      if (item->widget())
        item->widget()->deleteLater();
      delete item;
    }
  }

  static QString fmtKb(quint64 kb) {
    if (kb >= 1048576)
      return QString("%1 GB").arg(double(kb) / 1048576.0, 0, 'f', 1);
    if (kb >= 1024)
      return QString("%1 MB").arg(double(kb) / 1024.0, 0, 'f', 1);
    return QString("%1 KB").arg(kb);
  }

  static QString fmtBytes(quint64 b) {
    if (b >= 1073741824ULL)
      return QString("%1 GB").arg(double(b) / 1073741824.0, 0, 'f', 2);
    if (b >= 1048576)
      return QString("%1 MB").arg(double(b) / 1048576.0, 0, 'f', 2);
    if (b >= 1024)
      return QString("%1 KB").arg(double(b) / 1024.0, 0, 'f', 1);
    return QString("%1 B").arg(b);
  }

  static QString cardButtonStyle(const QString &accent) {
    return "QPushButton { background:#0f1623; color:#e2e8f0;"
           " border:1px solid #1e2d45; border-left:4px solid " +
           accent +
           "; border-radius:8px; text-align:left; padding:18px;"
           " font-size:13px; font-weight:700; }"
           "QPushButton:hover { background:#162032; border-color:#3b82f6; }";
  }

  static QString buttonStyle(const QString &base = "#3b82f6",
                             const QString &hover = "#60a5fa") {
    return "QPushButton { background:" + base +
           "; color:#ffffff; border:none; border-radius:6px; font-weight:600;"
           " padding:0 14px; }"
           "QPushButton:hover { background:" +
           hover + "; }";
  }

  tsh::ApiClient *m_api = nullptr;
  QStackedWidget *m_pages = nullptr;
  QLabel *m_statusLbl = nullptr;
  QPushButton *m_serverCard = nullptr;
  QGridLayout *m_clientsGrid = nullptr;
  MemoryGraphMap *m_memoryGraph = nullptr;
  TrafficGraphWidget *m_memoryTrend = nullptr;

  QFrame *m_identityFrame = nullptr;
  QLabel *m_agentNameRow = nullptr;
  QLabel *m_agentIdRow = nullptr;
  QLabel *m_hostnameRow = nullptr;
  QLabel *m_kernelRow = nullptr;
  QLabel *m_uptimeRow = nullptr;
  QLabel *m_loadRow = nullptr;

  QFrame *m_cpuFrame = nullptr;
  QLabel *m_cpuModelRow = nullptr;
  QLabel *m_cpuCoresRow = nullptr;

  QFrame *m_memoryFrame = nullptr;
  QLabel *m_memTotalRow = nullptr;
  QLabel *m_memUsedRow = nullptr;
  QLabel *m_memFreeRow = nullptr;
  QLabel *m_memPctRow = nullptr;

  QFrame *m_diskFrame = nullptr;
  QFrame *m_netFrame = nullptr;
  QFrame *m_clientFrame = nullptr;
  QTimer *m_refreshTimer = nullptr;
};
