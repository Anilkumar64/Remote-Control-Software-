#pragma once

#include "TshStyle.h"
#include <QAbstractItemView>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>

class MutationHistoryPanel : public QWidget {
  Q_OBJECT
public:
  explicit MutationHistoryPanel(QWidget *parent = nullptr) : QWidget(parent) {
    setVisible(false);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    m_table = new QTableWidget(0, 6, this);
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("Timestamp"), QStringLiteral("Rule"),
         QStringLiteral("Action"), QStringLiteral("Delta"),
         QStringLiteral("Result"), QStringLiteral("Improvement")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->hide();
    m_table->setAlternatingRowColors(true);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setShowGrid(false);
    m_table->setStyleSheet(QStringLiteral(
                               "QTableWidget { background:%1; alternate-background-color:%2; color:%3; border:none; }"
                               "QTableWidget::item { padding:6px 10px; }")
                               .arg(TshStyle::BG_CARD.name(),
                                    TshStyle::BG_BASE.name(),
                                    TshStyle::TEXT_PRIMARY.name()));
    layout->addWidget(m_table, 1);
  }

  bool hasHistory() const { return m_table && m_table->rowCount() > 0; }

public slots:
  void syncFromPayload(const QJsonObject &payload) {
    QJsonArray entries =
        normalizedHistory(payload.value(QStringLiteral("mutation_history")));
    if (entries.isEmpty())
      entries = normalizedHistory(
          payload.value(QStringLiteral("mutation_history_json")));
    if (entries.isEmpty())
      return;
    m_table->setRowCount(0);
    for (const QJsonValue &value : entries) {
      const QJsonObject obj = value.toObject();
      const int row = m_table->rowCount();
      m_table->insertRow(row);
      setItem(row, 0, obj.value(QStringLiteral("timestamp")).toString());
      setItem(row, 1, obj.value(QStringLiteral("rule_id")).toString());
      setItem(row, 2, obj.value(QStringLiteral("action")).toString());
      setItem(row, 3, QString::number(obj.value(QStringLiteral("delta")).toDouble(), 'f', 1));
      setItem(row, 4, obj.value(QStringLiteral("result")).toString());
      setItem(row, 5, QStringLiteral("%1%").arg(
                          obj.value(QStringLiteral("performance_improvement_pct")).toDouble(),
                          0, 'f', 1));
    }
    setVisible(true);
  }

private:
  static QJsonArray normalizedHistory(const QJsonValue &value) {
    QJsonArray normalized;
    const QJsonArray entries = value.toArray();
    for (const QJsonValue &entry : entries) {
      if (entry.isObject()) {
        normalized.append(entry.toObject());
      } else if (entry.isString()) {
        QJsonParseError error;
        const QJsonDocument doc =
            QJsonDocument::fromJson(entry.toString().toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && doc.isObject())
          normalized.append(doc.object());
      }
    }
    return normalized;
  }

  void setItem(int row, int column, const QString &text) {
    auto *item = new QTableWidgetItem(text.isEmpty() ? QStringLiteral("-") : text);
    item->setForeground(TshStyle::TEXT_PRIMARY);
    m_table->setItem(row, column, item);
  }

  QTableWidget *m_table = nullptr;
};
