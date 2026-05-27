#pragma once
#include "ApiClient.h"
#include <algorithm>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

// Agent command/security audit viewer with filtering, searching, and export.
class AuditLogPanel : public QWidget {
  Q_OBJECT
public:
  explicit AuditLogPanel(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUI();
    m_pollTimer = new QTimer(this);
    connect(m_pollTimer, &QTimer::timeout, this,
            &AuditLogPanel::pollAuditLogs);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (m_pollTimer && !m_pollTimer->isActive()) {
      pollAuditLogs();
      m_pollTimer->start(1000);
    }
  }

  void hideEvent(QHideEvent *event) override {
    if (m_pollTimer)
      m_pollTimer->stop();
    QWidget::hideEvent(event);
  }

private slots:
  void pollAuditLogs() {
    m_api->getText(QString("/control/events?since_sequence=%1").arg(m_lastSeq),
                   [this](QString body, QString err) {
      if (!err.isEmpty()) {
        m_statusLbl->setText("⚠ Stream offline");
        return;
      }
      QJsonParseError pe;
      const auto doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
      if (pe.error != QJsonParseError::NoError)
        return;

      const auto events = doc.object().value("events").toArray();
      for (const auto &value : events) {
        const auto obj = value.toObject();
        const auto seq = static_cast<quint64>(obj.value("sequence").toDouble());
        if (seq <= m_lastSeq)
          continue;
        m_lastSeq = seq;
        m_allEvents.append(obj);
      }
      while (m_allEvents.size() > 1000)
        m_allEvents.removeAt(0);
      updateAuditTable();
    });
  }

  void onFilterChanged() { updateAuditTable(); }

  void onExport() {
    const auto path = QFileDialog::getSaveFileName(
        this, "Export audit log",
        "audit-" +
            QDateTime::currentDateTime().toString("yyyy-MM-dd_hh-mm-ss") +
            ".csv",
        "CSV (*.csv)");
    if (path.isEmpty())
      return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
      return;

    file.write("timestamp,controller,ip,request_id,command,result,duration_ms,detail\n");
    for (int row = 0; row < m_table->rowCount(); ++row) {
      auto *timeItem = m_table->item(row, 0);
      auto *controllerItem = m_table->item(row, 1);
      auto *ipItem = m_table->item(row, 2);
      auto *requestItem = m_table->item(row, 3);
      auto *cmdItem = m_table->item(row, 4);
      auto *resultItem = m_table->item(row, 5);
      auto *durationItem = m_table->item(row, 6);
      auto *detailItem = m_table->item(row, 7);

      writeCsvCell(file, timeItem);
      writeCsvCell(file, controllerItem);
      writeCsvCell(file, ipItem);
      writeCsvCell(file, requestItem);
      writeCsvCell(file, cmdItem);
      writeCsvCell(file, resultItem);
      writeCsvCell(file, durationItem);
      writeCsvCell(file, detailItem, true);
      file.write("\n");
    }
    file.close();
    m_statusLbl->setText("✓ Exported " + QString::number(m_table->rowCount()) +
                         " audit records");
  }

private:
  void buildUI() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 20);
    root->setSpacing(16);

    auto *titleLbl = new QLabel("Command Audit", this);
    titleLbl->setStyleSheet("font-size:22px; font-weight:700; color:#e2e8f0;");
    root->addWidget(titleLbl);

    m_statusLbl = new QLabel("Loading audit log…", this);
    m_statusLbl->setStyleSheet(
        "color:#22c55e; font-size:12px; font-weight:600;");
    root->addWidget(m_statusLbl);

    // Filter row
    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(10);

    auto *userLabel = new QLabel("Controller:", this);
    m_userFilter = new QLineEdit(this);
    m_userFilter->setPlaceholderText("Filter controller…");
    m_userFilter->setMaximumWidth(150);
    m_userFilter->setStyleSheet(
        "QLineEdit { background:#0d1525; border:1px solid #1e2d45; "
        "border-radius:6px; color:#e2e8f0; padding:6px; }");
    connect(m_userFilter, &QLineEdit::textChanged, this,
            &AuditLogPanel::onFilterChanged);

    auto *commandLabel = new QLabel("Command:", this);
    m_commandFilter = new QLineEdit(this);
    m_commandFilter->setPlaceholderText("Search command/detail…");
    m_commandFilter->setMaximumWidth(220);
    m_commandFilter->setStyleSheet(
        "QLineEdit { background:#0d1525; border:1px solid #1e2d45; "
        "border-radius:6px; color:#e2e8f0; padding:6px; }");
    connect(m_commandFilter, &QLineEdit::textChanged, this,
            &AuditLogPanel::onFilterChanged);

    auto *resultLabel = new QLabel("Result:", this);
    m_resultFilter = new QComboBox(this);
    m_resultFilter->addItems({"All", "Success", "Failed", "Blocked"});
    m_resultFilter->setMaximumWidth(120);
    m_resultFilter->setStyleSheet(
        "QComboBox { background:#0d1525; border:1px solid #1e2d45; "
        "border-radius:6px; color:#e2e8f0; padding:6px; }");
    connect(m_resultFilter, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AuditLogPanel::onFilterChanged);

    auto *exportBtn = new QPushButton("Export", this);
    exportBtn->setMaximumWidth(100);
    exportBtn->setStyleSheet(
        "QPushButton { background:#3b82f6; border:none; border-radius:6px; "
        "color:#ffffff; padding:6px 12px; font-weight:600; }"
        "QPushButton:hover { background:#60a5fa; }");
    connect(exportBtn, &QPushButton::clicked, this, &AuditLogPanel::onExport);

    filterRow->addWidget(userLabel);
    filterRow->addWidget(m_userFilter);
    filterRow->addWidget(commandLabel);
    filterRow->addWidget(m_commandFilter);
    filterRow->addWidget(resultLabel);
    filterRow->addWidget(m_resultFilter);
    filterRow->addStretch();
    filterRow->addWidget(exportBtn);
    root->addLayout(filterRow);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(8);
    m_table->setHorizontalHeaderLabels({"Time", "Controller", "IP", "Request ID",
                                        "Command / Resource", "Result",
                                        "Duration", "Detail"});
    m_table->setStyleSheet(
        "QTableWidget { background:#0f1623; border:1px solid #1e2d45; "
        "border-radius:8px; color:#e2e8f0; }"
        "QHeaderView::section { background:#0b1120; border:none; padding:8px; "
        "font-weight:600; color:#64748b; }"
        "QTableWidget::item { padding:8px; border-bottom:1px solid #0f1623; }"
        "QTableWidget::item:selected { background:#3b82f622; }");
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(0, 120);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(1, 140);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(2, 118);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(3, 120);
    m_table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(5, 92);
    m_table->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Fixed);
    m_table->horizontalHeader()->resizeSection(6, 90);
    m_table->horizontalHeader()->setSectionResizeMode(7, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    root->addWidget(m_table, 1);
  }

  void updateAuditTable() {
    m_table->setRowCount(0);
    const auto userFilter = m_userFilter->text().toLower();
    const auto commandFilter = m_commandFilter->text().toLower();
    const auto resultFilter = m_resultFilter->currentText();

    for (int i = m_allEvents.size() - 1;
         i >= std::max(0, (int)m_allEvents.size() - 100); --i) {
      const auto evt = m_allEvents[i].toObject();
      const auto type = evt.value("type").toString();

      if (type != "execution_completed" && type != "execution_failed" &&
          type != "security_violation")
        continue;

      const auto user = evt.value("user").toString();
      const auto command = evt.value("command").toString();
      const auto detail = evt.value("detail").toString();
      const auto result = (type == "execution_completed")  ? "Success"
                          : (type == "security_violation") ? "Blocked"
                                                           : "Failed";

      if (!userFilter.isEmpty() && !user.toLower().contains(userFilter))
        continue;
      if (!commandFilter.isEmpty() &&
          !command.toLower().contains(commandFilter) &&
          !detail.toLower().contains(commandFilter))
        continue;
      if (resultFilter != "All" && result != resultFilter)
        continue;

      const int row = m_table->rowCount();
      m_table->insertRow(row);

      setItem(row, 0, prettyTime(evt.value("timestamp").toString()));
      setItem(row, 1, user.isEmpty() ? "-" : user);
      setItem(row, 2, evt.value("client_ip").toString("-"));
      setItem(row, 3, evt.value("request_id").toString().left(12));
      setItem(row, 4, command.isEmpty() ? "-" : command);
      setItem(row, 5, result);
      setItem(row, 6,
              QString::number(
                  evt.value("duration_ms").toVariant().toLongLong()) +
                  " ms");
      setItem(row, 7, detail.isEmpty() ? evt.value("state").toString("-") : detail);
    }

    m_statusLbl->setText("● Live · " + QString::number(m_table->rowCount()) +
                         " audit records");
  }

  void startPolling() {
    if (m_pollTimer && !m_pollTimer->isActive()) {
      pollAuditLogs();
      m_pollTimer->start(1000);
    }
  }

  static void writeCsvCell(QFile &file, QTableWidgetItem *item,
                           bool last = false) {
    QString text = item ? item->text() : QString();
    text.replace("\"", "\"\"");
    file.write("\"" + text.toUtf8() + "\"");
    if (!last)
      file.write(",");
  }

  void setItem(int row, int column, const QString &text) {
    auto *item = new QTableWidgetItem(text);
    item->setToolTip(text);
    m_table->setItem(row, column, item);
  }

  static QString prettyTime(const QString &iso) {
    const auto dt = QDateTime::fromString(iso, Qt::ISODate);
    if (dt.isValid())
      return dt.toLocalTime().toString("MM-dd hh:mm:ss");
    return iso.right(12);
  }

  tsh::ApiClient *m_api = nullptr;
  QTableWidget *m_table = nullptr;
  QLabel *m_statusLbl = nullptr;
  QLineEdit *m_userFilter = nullptr;
  QLineEdit *m_commandFilter = nullptr;
  QComboBox *m_resultFilter = nullptr;
  QTimer *m_pollTimer = nullptr;
  quint64 m_lastSeq = 0;
  QJsonArray m_allEvents;
};
