#pragma once

#include "gui/ApiClient.h"
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

class BondKeeper : public QObject {
  Q_OBJECT
public:
  struct AgentRegistryEntry {
    QString agent_id;
    QString agent_name;
    QString last_known_endpoint;
    QDateTime last_seen;
    int reachout_attempts = 0;
    int consecutive_present_count = 0;
    bool currently_absent = false;
    QDateTime first_absent_at;
    QDateTime last_reachout_at;
  };

  explicit BondKeeper(tsh::ApiClient *api, QObject *parent = nullptr);
  ~BondKeeper() override;

  void start();
  void stop();
  void update_agent_registry(const QJsonArray &agents);
  void process_sync_package(const QString &agentId,
                            const QJsonObject &syncPayload);
  bool get_sync_ack_for_agent(const QString &agentId);
  int absentCount() const;

signals:
  void agentReconnected(const QString &agentId, const QString &syncSummary);
  void agentBecameAbsent(const QString &agentId, const QString &agentName);
  void syncComplete(const QString &agentId, const QString &summary);

private slots:
  void check_absent_agents();

private:
  static QString endpointFromAgent(const QJsonObject &agent);
  static QString durationText(qint64 seconds);
  void appendSyncLog(const QString &agentId, const QString &summary) const;
  void sendReachout(AgentRegistryEntry &entry, const QDateTime &now);

  tsh::ApiClient *api_ = nullptr;
  QTimer timer_;
  QHash<QString, AgentRegistryEntry> registry_;
  QHash<QString, bool> pending_acks_;
};
