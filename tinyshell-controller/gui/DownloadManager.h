#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QVector>

class DownloadManager {
public:
  struct DownloadRecord {
    QString filename;
    QString agentName;
    QString type;
    qint64 sizeBytes = 0;
    QString downloadedAt;
    QString localPath;
    QString state = QStringLiteral("ok");
  };

  static QString saveInstaller(const QString &agentName,
                               const QString &scriptContent) {
    const QString baseDir = downloadsRoot();
    if (!QDir().mkpath(baseDir))
      return {};

    const QString filename =
        QStringLiteral("install_%1.sh").arg(sanitize(agentName));
    const QString path = QDir(baseDir).absoluteFilePath(filename);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return {};
    if (file.write(scriptContent.toUtf8()) < 0)
      return {};
    file.close();

    QFile::setPermissions(path, QFileDevice::ReadOwner |
                                    QFileDevice::WriteOwner |
                                    QFileDevice::ExeOwner);
    return QFileInfo(path).absoluteFilePath();
  }

  static QString saveAgentFile(const QString &agentName,
                               const QString &remoteFilename,
                               const QByteArray &content) {
    const QString baseDir =
        QDir(downloadsRoot()).absoluteFilePath(sanitize(agentName));
    if (!QDir().mkpath(baseDir))
      return {};

    QString filename = QFileInfo(remoteFilename).fileName();
    if (filename.isEmpty())
      filename = QStringLiteral("download.bin");
    filename = sanitizeFilename(filename);

    const QString path = QDir(baseDir).absoluteFilePath(filename);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return {};
    if (file.write(content) < 0)
      return {};
    file.close();
    return QFileInfo(path).absoluteFilePath();
  }

  static bool appendRecord(const DownloadRecord &record) {
    QVector<DownloadRecord> records = loadRecords();
    records.append(normalized(record));
    return writeRecords(records);
  }

  static QVector<DownloadRecord> loadRecords() {
    QVector<DownloadRecord> records;
    QFile file(historyPath());
    if (!file.open(QIODevice::ReadOnly))
      return records;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray())
      return {};

    const QJsonArray array = doc.array();
    for (const QJsonValue &value : array) {
      const QJsonObject obj = value.toObject();
      DownloadRecord record;
      record.filename = obj.value(QStringLiteral("filename")).toString();
      record.agentName = obj.value(QStringLiteral("agent_name")).toString();
      record.type = obj.value(QStringLiteral("type")).toString();
      record.sizeBytes = static_cast<qint64>(
          obj.value(QStringLiteral("size_bytes")).toDouble());
      record.downloadedAt =
          obj.value(QStringLiteral("downloaded_at")).toString();
      record.localPath = obj.value(QStringLiteral("local_path")).toString();
      record.state = obj.value(QStringLiteral("state"))
                         .toString(QStringLiteral("ok"));
      if (!record.localPath.isEmpty())
        records.append(record);
    }
    return records;
  }

  static bool revokeRecord(const QString &localPath) {
    QVector<DownloadRecord> records = loadRecords();
    bool changed = false;
    for (DownloadRecord &record : records) {
      if (record.localPath == localPath) {
        record.state = QStringLiteral("revoked");
        changed = true;
        break;
      }
    }
    return changed && writeRecords(records);
  }

  static bool deleteRecord(const QString &localPath) {
    QVector<DownloadRecord> records = loadRecords();
    for (int i = 0; i < records.size(); ++i) {
      if (records[i].localPath == localPath) {
        records.remove(i);
        return writeRecords(records);
      }
    }
    return false;
  }

  static QString displayPath(const QString &path) {
    const QString home = QDir::homePath();
    if (path.startsWith(home))
      return QStringLiteral("~") + path.mid(home.size());
    return path;
  }

  static QString sanitize(const QString &value) {
    QString out = value.trimmed();
    out.replace(QRegularExpression(QStringLiteral("[^a-zA-Z0-9_-]")),
                QStringLiteral("_"));
    if (out.isEmpty())
      out = QStringLiteral("agent");
    return out.left(96);
  }

private:
  static QString downloadsRoot() {
    return QDir::homePath() + QStringLiteral("/Downloads/TinyShell");
  }

  static QString historyPath() {
    return QDir::homePath() + QStringLiteral("/.tsh/downloads.json");
  }

  static QString sanitizeFilename(QString value) {
    value.replace(QRegularExpression(QStringLiteral("[/\\\\]")),
                  QStringLiteral("_"));
    value.replace(QRegularExpression(QStringLiteral("[^a-zA-Z0-9_.-]")),
                  QStringLiteral("_"));
    if (value.isEmpty() || value == QStringLiteral(".") ||
        value == QStringLiteral(".."))
      value = QStringLiteral("download.bin");
    return value.left(160);
  }

  static DownloadRecord normalized(DownloadRecord record) {
    if (record.downloadedAt.isEmpty())
      record.downloadedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    if (record.filename.isEmpty())
      record.filename = QFileInfo(record.localPath).fileName();
    if (record.sizeBytes <= 0 && QFileInfo::exists(record.localPath))
      record.sizeBytes = QFileInfo(record.localPath).size();
    if (record.state.isEmpty())
      record.state = QStringLiteral("ok");
    return record;
  }

  static bool writeRecords(const QVector<DownloadRecord> &records) {
    const QString path = historyPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
      return false;

    QJsonArray array;
    for (const DownloadRecord &record : records) {
      QJsonObject obj;
      obj.insert(QStringLiteral("filename"), record.filename);
      obj.insert(QStringLiteral("agent_name"), record.agentName);
      obj.insert(QStringLiteral("type"), record.type);
      obj.insert(QStringLiteral("size_bytes"),
                 static_cast<double>(record.sizeBytes));
      obj.insert(QStringLiteral("downloaded_at"), record.downloadedAt);
      obj.insert(QStringLiteral("local_path"), record.localPath);
      obj.insert(QStringLiteral("state"),
                 record.state.isEmpty() ? QStringLiteral("ok") : record.state);
      array.append(obj);
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return false;
    file.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
    file.close();
    QFile::setPermissions(path, QFileDevice::ReadOwner |
                                    QFileDevice::WriteOwner);
    return true;
  }
};
