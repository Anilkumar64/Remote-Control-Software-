#pragma once
#include "ApiClient.h"
#include <QDateTime>
#include <QHash>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <memory>
#include <vector>

// Real-time execution event stream.
// Polls HTTP /control/events from tsh_server and displays them live.
class ExecutionEventStreamWidget : public QWidget {
  Q_OBJECT
public:
  explicit ExecutionEventStreamWidget(tsh::ApiClient *api,
                                      QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUI();
    startPolling();
  }

  void notifyJobSubmit(const QString &command) {
    m_pendingCommandHint = command;
  }

  void notifyJobAccepted(const QString &jobId, const QString &command) {
    if (!jobId.isEmpty())
      m_jobCommands.insert(jobId, command);
    addRow(QDateTime::currentDateTime().toString("hh:mm:ss.zzz"),
           "job_submitted", jobId.left(12), "operator", command, "submitted",
           "Accepted");
    updateStatus();
  }

private slots:
  void pollHttpEvents() {
    m_api->getText(
        QString("/control/events?since_sequence=%1").arg(m_lastHttpSeq),
        [this](QString body, QString err) {
          if (!err.isEmpty()) {
            m_statusLbl->setText("⚠ HTTP stream error: " + err);
            return;
          }
          QJsonParseError pe;
          const auto doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
          if (pe.error != QJsonParseError::NoError) {
            m_statusLbl->setText("⚠ Invalid event JSON");
            return;
          }
          const auto events = doc.object().value("events").toArray();
          for (int i = 0; i < events.size(); ++i) {
            const auto evt = events[i].toObject();
            const auto seq =
                static_cast<quint64>(evt.value("sequence").toDouble());
            if (seq > m_lastHttpSeq) {
              m_lastHttpSeq = seq;
              addRow(evt.value("timestamp").toString().right(12),
                     evt.value("type").toString(),
                     evt.value("request_id").toString().left(12),
                     evt.value("user").toString(),
                     evt.value("command").toString(),
                     evt.value("state").toString(),
                     evt.value("detail").toString());
            }
          }
          updateStatus();
        });
  }

private:
  void buildUI() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 20);
    root->setSpacing(16);

    auto *titleLbl = new QLabel("Live Execution Event Stream", this);
    titleLbl->setStyleSheet("font-size:22px; font-weight:700; color:#e8fff2;");
    root->addWidget(titleLbl);

    m_statusLbl = new QLabel("● Live · 0 events", this);
    m_statusLbl->setStyleSheet(
        "color:#20e070; font-size:12px; font-weight:600;");
    root->addWidget(m_statusLbl);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(7);
    m_table->setHorizontalHeaderLabels(
        {"Time", "Type", "Request ID", "User", "Command", "State", "Detail"});
    m_table->setStyleSheet(
        "QTableWidget { background:#101a17; border:1px solid #1f3b31; "
        "border-radius:8px; color:#e8fff2; }"
        "QHeaderView::section { background:#101a17; border:none; padding:8px; "
        "font-weight:600; color:#8fbca5; }"
        "QTableWidget::item { padding:8px; border-bottom:1px solid #101a17; }"
        "QTableWidget::item:selected { background:#20e070; }");
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setAlternatingRowColors(true);
    m_table->setSortingEnabled(false);
    root->addWidget(m_table, 1);
  }

  void addRow(const QString &time, const QString &type, const QString &reqId,
              const QString &user, const QString &command, const QString &state,
              const QString &detail) {
    m_table->insertRow(0);
    m_table->setItem(0, 0, new QTableWidgetItem(time));
    m_table->setItem(0, 1, new QTableWidgetItem(type));
    m_table->setItem(0, 2, new QTableWidgetItem(reqId));
    m_table->setItem(0, 3, new QTableWidgetItem(user));
    m_table->setItem(0, 4, new QTableWidgetItem(command));
    m_table->setItem(0, 5, new QTableWidgetItem(state));
    m_table->setItem(0, 6, new QTableWidgetItem(detail));

    QColor rowColor;
    if (type.contains("fail") || type.contains("error") ||
        type.contains("reject") || type.contains("killed"))
      rowColor = QColor(180, 60, 60, 40);
    else if (type == "stdout" || type == "job_exited")
      rowColor = QColor(60, 180, 100, 30);
    else if (type.contains("security") || type.contains("violation"))
      rowColor = QColor(220, 150, 0, 40);

    if (rowColor.isValid()) {
      for (int c = 0; c < m_table->columnCount(); ++c)
        if (auto *item = m_table->item(0, c))
          item->setBackground(rowColor);
    }

    while (m_table->rowCount() > 200)
      m_table->removeRow(m_table->rowCount() - 1);
  }

  void updateStatus() {
    m_statusLbl->setText("● Live · " + QString::number(m_table->rowCount()) +
                         " events");
  }

  void startPolling() {
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this,
            &ExecutionEventStreamWidget::pollHttpEvents);
    timer->start(1000);
    pollHttpEvents();
  }

  tsh::ApiClient *m_api = nullptr;
  QTableWidget *m_table = nullptr;
  QLabel *m_statusLbl = nullptr;
  quint64 m_lastHttpSeq = 0;
  QString m_pendingCommandHint;
  QHash<QString, QString> m_jobCommands;
};