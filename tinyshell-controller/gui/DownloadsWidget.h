#pragma once

#include "DesktopIntegration.h"
#include "DownloadManager.h"
#include "TshStyle.h"
#include <QAbstractItemView>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSizePolicy>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

class DownloadsWidget : public QWidget {
  Q_OBJECT
public:
  explicit DownloadsWidget(QWidget *parent = nullptr) : QWidget(parent) {
    buildUi();
    loadFromDisk();
    updateEmptyState();
  }

signals:
  void downloadDeleted(const DownloadManager::DownloadRecord &record);

public slots:
  void addDownload(const DownloadManager::DownloadRecord &record) {
    DownloadManager::DownloadRecord normalized = record;
    if (normalized.downloadedAt.isEmpty()) {
      normalized.downloadedAt =
          QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    }
    if (normalized.state.isEmpty())
      normalized.state = QStringLiteral("ok");
    if (normalized.filename.isEmpty())
      normalized.filename = QFileInfo(normalized.localPath).fileName();
    if (normalized.sizeBytes <= 0 && QFileInfo::exists(normalized.localPath))
      normalized.sizeBytes = QFileInfo(normalized.localPath).size();

    m_records.append(normalized);
    DownloadManager::appendRecord(normalized);
    addRow(normalized);
    updateEmptyState();
  }

  void markRevoked(const QString &localPath) {
    if (localPath.isEmpty())
      return;

    for (int i = 0; i < m_records.size(); ++i) {
      if (m_records[i].localPath == localPath) {
        m_records[i].state = QStringLiteral("revoked");
        setStatusCell(i, QStringLiteral("revoked"));
        DownloadManager::revokeRecord(localPath);
        return;
      }
    }
  }

private:
  void buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 28);
    root->setSpacing(16);

    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("Downloads"), this);
    title->setStyleSheet(QStringLiteral("font-size:22px; font-weight:700; color:%1;")
                             .arg(TshStyle::TEXT_PRIMARY.name()));
    m_countBadge = new QLabel(QStringLiteral("0"), this);
    m_countBadge->setAlignment(Qt::AlignCenter);
    m_countBadge->setMinimumWidth(34);
    m_countBadge->setFixedHeight(24);
    m_countBadge->setStyleSheet(QStringLiteral(
                                    "QLabel { background:%1; color:%2; "
                                    "border:1px solid %3; border-radius:12px; "
                                    "padding:2px 10px; font-weight:700; }")
                                    .arg(TshStyle::BG_CARD.name(),
                                         TshStyle::ACCENT.name(),
                                         TshStyle::BORDER.name()));
    header->addWidget(title);
    header->addWidget(m_countBadge);
    header->addStretch();
    root->addLayout(header);

    auto *frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("downloadsFrame"));
    frame->setStyleSheet(QStringLiteral(
                             "QFrame#downloadsFrame { background:%1; border:1px solid %2; "
                             "border-radius:8px; }")
                             .arg(TshStyle::BG_CARD.name(),
                                  TshStyle::BORDER.name()));
    auto *frameLayout = new QVBoxLayout(frame);
    frameLayout->setContentsMargins(14, 14, 14, 14);
    frameLayout->setSpacing(8);

    m_emptyLabel = new QLabel(QStringLiteral("No downloads yet"), frame);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setStyleSheet(QStringLiteral("color:%1; font-size:14px;")
                                    .arg(TshStyle::TEXT_SECONDARY.name()));

    m_table = new QTableWidget(0, 7, frame);
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("Filename"), QStringLiteral("Agent"),
         QStringLiteral("Type"), QStringLiteral("Size"),
         QStringLiteral("Downloaded At"), QStringLiteral("Status"),
         QStringLiteral("Actions")});
    auto *tableHeader = m_table->horizontalHeader();
    constexpr int actionsColumn = 6;
    tableHeader->setStretchLastSection(false);
    tableHeader->setMinimumSectionSize(70);
    tableHeader->setSectionResizeMode(0, QHeaderView::Stretch);
    tableHeader->setSectionResizeMode(1, QHeaderView::Interactive);
    tableHeader->setSectionResizeMode(2, QHeaderView::Fixed);
    tableHeader->setSectionResizeMode(3, QHeaderView::Fixed);
    tableHeader->setSectionResizeMode(4, QHeaderView::Fixed);
    tableHeader->setSectionResizeMode(5, QHeaderView::Fixed);
    tableHeader->setSectionResizeMode(actionsColumn, QHeaderView::Fixed);
    tableHeader->resizeSection(1, 180);
    tableHeader->resizeSection(2, 120);
    tableHeader->resizeSection(3, 96);
    tableHeader->resizeSection(4, 210);
    tableHeader->resizeSection(5, 110);
    tableHeader->resizeSection(actionsColumn, 176);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideMiddle);
    m_table->setAlternatingRowColors(false);
    m_table->verticalHeader()->setDefaultSectionSize(46);
    m_table->setStyleSheet(QStringLiteral(
                               "QTableWidget { background:%1; color:%2; "
                               "border:none; gridline-color:%1; }"
                               "QHeaderView::section { background:%3; color:%4; "
                               "border:none; border-bottom:1px solid %5; "
                               "padding:8px 10px; font-weight:700; }"
                               "QTableWidget::item { padding:5px 10px; border:none; }"
                               "QTableWidget::item:selected { background:%3; color:%2; }")
                               .arg(TshStyle::BG_CARD.name(),
                                    TshStyle::TEXT_PRIMARY.name(),
                                    TshStyle::BG_INPUT.name(),
                                    TshStyle::TEXT_SECONDARY.name(),
                                    TshStyle::BORDER.name()));

    frameLayout->addWidget(m_emptyLabel, 1);
    frameLayout->addWidget(m_table, 1);
    root->addWidget(frame, 1);
    m_table->viewport()->setStyleSheet(QStringLiteral("background:%1;")
                                           .arg(TshStyle::BG_CARD.name()));
  }

  void loadFromDisk() {
    m_records = DownloadManager::loadRecords();
    m_table->setRowCount(0);
    for (const DownloadManager::DownloadRecord &record : m_records)
      addRow(record);
  }

  void addRow(const DownloadManager::DownloadRecord &record) {
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    setTextItem(row, 0, record.filename, record.localPath);
    setTextItem(row, 1, record.agentName, record.localPath);
    setTextItem(row, 2, record.type, record.localPath);
    setTextItem(row, 3, humanSize(record.sizeBytes), record.localPath);
    setTextItem(row, 4, record.downloadedAt, record.localPath);
    setStatusCell(row, record.state);
    m_table->setCellWidget(row, 6, actionWidget(record.localPath));
    m_countBadge->setText(QString::number(m_table->rowCount()));
  }

  void setTextItem(int row, int column, const QString &text,
                   const QString &localPath) {
    auto *item =
        new QTableWidgetItem(text.isEmpty() ? QStringLiteral("-") : text);
    item->setForeground(TshStyle::TEXT_PRIMARY);
    item->setData(Qt::UserRole, localPath);
    item->setTextAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    m_table->setItem(row, column, item);
  }

  void setStatusCell(int row, const QString &state) {
    auto *wrapper = new QWidget(m_table);
    auto *layout = new QHBoxLayout(wrapper);
    layout->setContentsMargins(4, 7, 4, 7);
    auto *pill = new QLabel(state.isEmpty() ? QStringLiteral("ok") : state, wrapper);
    pill->setAlignment(Qt::AlignCenter);
    const bool revoked = state == QStringLiteral("revoked");
    pill->setStyleSheet(QStringLiteral(
                            "QLabel { background:%1; color:%2; border:1px solid %2; "
                            "border-radius:10px; padding:3px 10px; font-weight:700; }")
                            .arg(TshStyle::BG_INPUT.name(),
                                 revoked ? TshStyle::DANGER.name()
                                         : TshStyle::ACCENT.name()));
    layout->addWidget(pill, 0, Qt::AlignCenter);
    m_table->setCellWidget(row, 5, wrapper);
  }

  QWidget *actionWidget(const QString &localPath) {
    auto *wrapper = new QWidget(m_table);
    auto *layout = new QHBoxLayout(wrapper);
    layout->setContentsMargins(4, 5, 4, 5);
    layout->setSpacing(6);

    auto *openFolder = new QPushButton(QStringLiteral("Open"), wrapper);
    openFolder->setFixedSize(76, 28);
    openFolder->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(openFolder, &QPushButton::clicked, this, [localPath] {
      const QString dir = QFileInfo(localPath).absolutePath();
      tsh::desktop::openLocalFolder(dir);
    });

    auto *deleteButton = new QPushButton(QStringLiteral("Delete"), wrapper);
    deleteButton->setProperty("role", QStringLiteral("danger"));
    deleteButton->setFixedSize(76, 28);
    deleteButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(deleteButton, &QPushButton::clicked, this,
            [this, localPath] { deleteDownload(localPath); });

    layout->addWidget(openFolder);
    layout->addWidget(deleteButton);
    return wrapper;
  }

  void deleteDownload(const QString &localPath) {
    DownloadManager::DownloadRecord deletedRecord;
    bool foundRecord = false;
    for (const DownloadManager::DownloadRecord &record : m_records) {
      if (record.localPath == localPath) {
        deletedRecord = record;
        foundRecord = true;
        break;
      }
    }
    if (!foundRecord) {
      deletedRecord.localPath = localPath;
      deletedRecord.filename = QFileInfo(localPath).fileName();
    }

    const bool installer =
        deletedRecord.type == QStringLiteral("installer") ||
        deletedRecord.filename.startsWith(QStringLiteral("install_")) ||
        QFileInfo(localPath).fileName().startsWith(QStringLiteral("install_"));
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, QStringLiteral("Delete download"),
        installer
            ? QStringLiteral("Delete this installer from disk, remove it from history, and remove its pending agent from the sidebar?")
            : QStringLiteral("Delete this file from disk and remove it from history?"),
        QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
      return;

    QFile::remove(localPath);
    DownloadManager::deleteRecord(localPath);

    for (int i = 0; i < m_records.size(); ++i) {
      if (m_records[i].localPath == localPath) {
        m_records.remove(i);
        break;
      }
    }

    for (int row = 0; row < m_table->rowCount(); ++row) {
      QTableWidgetItem *item = m_table->item(row, 0);
      if (item && item->data(Qt::UserRole).toString() == localPath) {
        m_table->removeRow(row);
        break;
      }
    }
    updateEmptyState();
    emit downloadDeleted(deletedRecord);
  }

  void updateEmptyState() {
    const bool empty = m_table->rowCount() == 0;
    m_table->setVisible(!empty);
    m_emptyLabel->setVisible(empty);
    m_countBadge->setText(QString::number(m_table->rowCount()));
  }

  static QString humanSize(qint64 bytes) {
    if (bytes < 1024)
      return QStringLiteral("%1 B").arg(bytes);
    const double kib = static_cast<double>(bytes) / 1024.0;
    if (kib < 1024.0)
      return QStringLiteral("%1 KB").arg(kib, 0, 'f', 1);
    const double mib = kib / 1024.0;
    if (mib < 1024.0)
      return QStringLiteral("%1 MB").arg(mib, 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(mib / 1024.0, 0, 'f', 1);
  }

  QVector<DownloadManager::DownloadRecord> m_records;
  QLabel *m_countBadge = nullptr;
  QLabel *m_emptyLabel = nullptr;
  QTableWidget *m_table = nullptr;
};
