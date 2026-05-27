#pragma once
#include "ApiClient.h"
#include "TrafficGraphWidget.h"
#include "TshStyle.h"
#include <QAbstractItemView>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class ServersWidget : public QWidget {
  Q_OBJECT
public:
  explicit ServersWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &ServersWidget::refresh);
    timer->start(3000);
    refresh();
  }

private slots:
  void refresh() {
    const auto started = QDateTime::currentMSecsSinceEpoch();
    m_api->getText(QStringLiteral("/healthz"), [this, started](QString body,
                                                               QString err) {
      const auto elapsed =
          qMax<qint64>(1, QDateTime::currentMSecsSinceEpoch() - started);
      const double bps = err.isEmpty()
                             ? body.toUtf8().size() * 1000.0 /
                                   static_cast<double>(elapsed)
                             : 0.0;
      m_globalGraph->addSample(bps);
      setStatus(err.isEmpty() ? QStringLiteral("Controller link live")
                              : QStringLiteral("Controller link offline"),
                err.isEmpty());
    });

    m_api->getJson(QStringLiteral("/control/agents"),
                   [this](QJsonObject obj, QString err) {
                     if (!err.isEmpty())
                       return;
                     const auto agents = obj.value(QStringLiteral("agents")).toArray();
                     m_table->setRowCount(agents.size());
                     int online = 0;
                     int pending = 0;
                     for (int row = 0; row < agents.size(); ++row) {
                       const auto a = agents[row].toObject();
                       const auto status =
                           a.value(QStringLiteral("status")).toString();
                       const auto trust =
                           a.value(QStringLiteral("trust_state")).toString();
                       if (status == QStringLiteral("online"))
                         ++online;
                       if (trust == QStringLiteral("pending") ||
                           trust == QStringLiteral("token_issued") ||
                           trust == QStringLiteral("pending_approval"))
                         ++pending;
                       const QString agentName =
                           a.value(QStringLiteral("agent_name")).toString();
                       m_table->setCellWidget(row, 0, profileBadge(agentName));
                       setItem(row, 1, agentName);
                       setItem(row, 2,
                               a.value(QStringLiteral("hostname"))
                                   .toString(QStringLiteral("-")));
                       setItem(row, 3,
                               a.value(QStringLiteral("agent_id")).toString());
                       setItem(row, 4, status);
                       setItem(row, 5,
                               a.value(QStringLiteral("last_seen"))
                                   .toString(QStringLiteral("-")));
                       setItem(row, 6,
                               QStringLiteral("%1% / %2%")
                                   .arg(a.value(QStringLiteral("cpu_percent"))
                                            .toDouble(),
                                        0, 'f', 1)
                                   .arg(a.value(QStringLiteral("mem_percent"))
                                            .toDouble(),
                                        0, 'f', 1));
                       setItem(row, 7, trust);
                     }
                     m_knownLbl->setText(QString::number(agents.size()));
                     m_onlineLbl->setText(QString::number(online));
                     m_pendingLbl->setText(QString::number(pending));
                   });
  }

  void approveSelected() { setSelectedTrust(QStringLiteral("approve")); }
  void denySelected() { setSelectedTrust(QStringLiteral("deny")); }

private:
  void buildUi() {
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto *root = new QWidget;
    auto *vbox = new QVBoxLayout(root);
    vbox->setContentsMargins(28, 24, 28, 28);
    vbox->setSpacing(16);

    auto *title = new QLabel(QStringLiteral("Agents Overview"), root);
    title->setStyleSheet(QStringLiteral("font-size:22px; font-weight:700; color:%1;")
                             .arg(TshStyle::TEXT_PRIMARY.name()));
    vbox->addWidget(title);

    auto *summary = new QGridLayout;
    summary->setSpacing(12);
    summary->addWidget(makeStat(QStringLiteral("Known Agents"), QStringLiteral("0"),
                                &m_knownLbl),
                       0, 0);
    summary->addWidget(makeStat(QStringLiteral("Online"), QStringLiteral("0"),
                                &m_onlineLbl),
                       0, 1);
    summary->addWidget(makeStat(QStringLiteral("Pending"), QStringLiteral("0"),
                                &m_pendingLbl),
                       0, 2);
    vbox->addLayout(summary);

    m_globalGraph = new TrafficGraphWidget(root);
    m_globalGraph->setTitle(QStringLiteral("Global Incoming Agent Data"));
    vbox->addWidget(m_globalGraph);

    m_statusLbl = new QLabel(QStringLiteral("Controller link starting"), root);
    m_statusLbl->setStyleSheet(QStringLiteral("color:%1; font-size:12px;")
                                   .arg(TshStyle::TEXT_SECONDARY.name()));
    vbox->addWidget(m_statusLbl);

    m_table = new QTableWidget(0, 8, root);
    m_table->setHorizontalHeaderLabels(
        {QString(), QStringLiteral("Name"), QStringLiteral("Hostname"),
         QStringLiteral("Agent ID"), QStringLiteral("Status"),
         QStringLiteral("Last Seen"), QStringLiteral("CPU / RAM"),
         QStringLiteral("Trust")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setColumnWidth(0, 54);
    m_table->verticalHeader()->setDefaultSectionSize(54);
    m_table->setMinimumHeight(360);
    vbox->addWidget(m_table, 1);

    auto *approvalRow = new QHBoxLayout;
    auto *approveBtn = new QPushButton(QStringLiteral("Approve Selected"), root);
    auto *denyBtn = new QPushButton(QStringLiteral("Deny Selected"), root);
    approveBtn->setProperty("role", QStringLiteral("success"));
    denyBtn->setProperty("role", QStringLiteral("danger"));
    connect(approveBtn, &QPushButton::clicked, this,
            &ServersWidget::approveSelected);
    connect(denyBtn, &QPushButton::clicked, this, &ServersWidget::denySelected);
    approvalRow->addWidget(approveBtn);
    approvalRow->addWidget(denyBtn);
    approvalRow->addStretch();
    vbox->addLayout(approvalRow);

    scroll->setWidget(root);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);
  }

  void setSelectedTrust(const QString &action) {
    const auto selected = m_table->selectionModel()->selectedRows();
    if (selected.isEmpty()) {
      setStatus(QStringLiteral("Select an agent row first"), false);
      return;
    }
    const int row = selected.first().row();
    const auto *idItem = m_table->item(row, 3);
    if (!idItem)
      return;
    QJsonObject body;
    body[QStringLiteral("agent_id")] = idItem->text();
    body[QStringLiteral("action")] = action;
    m_api->postJson(QStringLiteral("/control/agents/approve"), body,
                    [this, action](QString, QString err) {
                      const QString done =
                          action == QStringLiteral("approve")
                              ? QStringLiteral("approved")
                              : QStringLiteral("denied");
                      setStatus(err.isEmpty()
                                    ? QStringLiteral("Agent %1").arg(done)
                                    : QStringLiteral("Approval failed: %1").arg(err),
                                err.isEmpty());
                      refresh();
                    });
  }

  QWidget *makeStat(const QString &title, const QString &value,
                    QLabel **valueLabel) {
    auto *card = new QFrame(this);
    card->setStyleSheet(QStringLiteral(
                            "QFrame { background:%1; border:1px solid %2; "
                            "border-radius:8px; }")
                            .arg(TshStyle::BG_CARD.name(),
                                 TshStyle::BORDER.name()));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 12, 14, 12);
    auto *titleLbl = new QLabel(title, card);
    titleLbl->setStyleSheet(QStringLiteral("color:%1; font-size:11px;")
                                .arg(TshStyle::TEXT_SECONDARY.name()));
    auto *val = new QLabel(value, card);
    val->setStyleSheet(QStringLiteral(
                           "color:%1; font-size:22px; font-weight:700;")
                           .arg(TshStyle::ACCENT.name()));
    layout->addWidget(titleLbl);
    layout->addWidget(val);
    *valueLabel = val;
    return card;
  }

  void setStatus(const QString &text, bool ok) {
    m_statusLbl->setText(text);
    m_statusLbl->setStyleSheet(QStringLiteral("color:%1; font-size:12px;")
                                   .arg(ok ? TshStyle::ACCENT.name()
                                           : TshStyle::DANGER.name()));
  }

  void setItem(int row, int col, const QString &text) {
    auto *it =
        new QTableWidgetItem(text.isEmpty() ? QStringLiteral("-") : text);
    it->setForeground(TshStyle::TEXT_PRIMARY);
    m_table->setItem(row, col, it);
  }

  QWidget *profileBadge(const QString &name) {
    auto *wrap = new QWidget(m_table);
    auto *layout = new QHBoxLayout(wrap);
    layout->setContentsMargins(8, 6, 8, 6);
    auto *badge = new QLabel(initials(name), wrap);
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedSize(34, 34);
    badge->setStyleSheet(QStringLiteral(
                             "QLabel { background:%1; border:1px solid %2; "
                             "border-radius:17px; color:%3; font-weight:800; }")
                             .arg(TshStyle::BG_HOVER.name(),
                                  TshStyle::ACCENT.name(),
                                  TshStyle::ACCENT_BRIGHT.name()));
    layout->addWidget(badge);
    return wrap;
  }

  static QString initials(const QString &name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
      return QStringLiteral("A");
    const QStringList parts = trimmed.split(
        QRegularExpression(QStringLiteral("\\s+|-|_")), Qt::SkipEmptyParts);
    QString out;
    for (const auto &part : parts) {
      if (!part.isEmpty() && out.size() < 2)
        out += part.left(1).toUpper();
    }
    return out.isEmpty() ? trimmed.left(1).toUpper() : out;
  }

  tsh::ApiClient *m_api = nullptr;
  TrafficGraphWidget *m_globalGraph = nullptr;
  QTableWidget *m_table = nullptr;
  QLabel *m_statusLbl = nullptr;
  QLabel *m_knownLbl = nullptr;
  QLabel *m_onlineLbl = nullptr;
  QLabel *m_pendingLbl = nullptr;
};
