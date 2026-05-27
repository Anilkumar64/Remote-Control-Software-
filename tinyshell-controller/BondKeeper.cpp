#include "BondKeeper.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>

namespace {

qint64 absenceThresholdSeconds() {
  bool ok = false;
  const int threshold =
      qEnvironmentVariableIntValue("TSH_ABSENCE_THRESHOLD_SEC", &ok);
  return (ok && threshold > 0) ? threshold : 90;
}

} // namespace

BondKeeper::BondKeeper(tsh::ApiClient *api, QObject *parent)
    : QObject(parent), api_(api) {
  timer_.setInterval(10000);
  connect(&timer_, &QTimer::timeout, this, &BondKeeper::check_absent_agents);
}

BondKeeper::~BondKeeper() { stop(); }

void BondKeeper::start() { timer_.start(); }

void BondKeeper::stop() { timer_.stop(); }

void BondKeeper::update_agent_registry(const QJsonArray &agents) {
  const QDateTime now = QDateTime::currentDateTimeUtc();
  for (const QJsonValue &value : agents) {
    const QJsonObject agent = value.toObject();
    const QString id = agent.value(QStringLiteral("agent_id")).toString();
    if (id.isEmpty())
      continue;
    AgentRegistryEntry &entry = registry_[id];
    if (!entry.last_seen.isValid())
      entry.last_seen = now;
    const bool wasAbsent = entry.currently_absent;
    entry.agent_id = id;
    entry.agent_name =
        agent.value(QStringLiteral("agent_name")).toString(id);
    const QString endpoint = endpointFromAgent(agent);
    if (!endpoint.isEmpty())
      entry.last_known_endpoint = endpoint;
    const QDateTime parsed = QDateTime::fromString(
        agent.value(QStringLiteral("last_seen")).toString(), Qt::ISODate);
    if (parsed.isValid())
      entry.last_seen = parsed.toUTC();
    const qint64 secsAgo =
        entry.last_seen.isValid() ? entry.last_seen.secsTo(now) : 0;
    const bool absent = secsAgo > absenceThresholdSeconds();
    if (absent) {
      entry.consecutive_present_count = 0;
      entry.currently_absent = true;
    } else if (entry.currently_absent) {
      ++entry.consecutive_present_count;
      if (entry.consecutive_present_count >= 2)
        entry.currently_absent = false;
    } else {
      entry.consecutive_present_count = 0;
      entry.currently_absent = false;
    }
    if (entry.currently_absent && !wasAbsent) {
      entry.first_absent_at = now;
      emit agentBecameAbsent(entry.agent_id, entry.agent_name);
    } else if (!entry.currently_absent && wasAbsent) {
      const QString summary =
          QStringLiteral("Syncing %1 of data.")
              .arg(durationText(entry.first_absent_at.secsTo(now)));
      emit agentReconnected(entry.agent_id, summary);
      entry.first_absent_at = {};
    }
  }
}

void BondKeeper::check_absent_agents() {
  const QDateTime now = QDateTime::currentDateTimeUtc();
  for (auto it = registry_.begin(); it != registry_.end(); ++it) {
    AgentRegistryEntry &entry = it.value();
    if (!entry.last_seen.isValid())
      continue;
    const qint64 secsAgo = entry.last_seen.secsTo(now);
    const bool absent = secsAgo > absenceThresholdSeconds();
    if (absent && !entry.currently_absent) {
      entry.consecutive_present_count = 0;
      entry.currently_absent = true;
      entry.first_absent_at = now;
      emit agentBecameAbsent(entry.agent_id, entry.agent_name);
    }
    if (!entry.currently_absent)
      continue;

    const qint64 absentSeconds = entry.first_absent_at.secsTo(now);
    int intervalSeconds = 30;
    if (absentSeconds > 3600)
      intervalSeconds = 1800;
    else if (absentSeconds > 300)
      intervalSeconds = 300;
    if (!entry.last_reachout_at.isValid() ||
        entry.last_reachout_at.secsTo(now) >= intervalSeconds) {
      sendReachout(entry, now);
    }
  }
}

void BondKeeper::process_sync_package(const QString &agentId,
                                      const QJsonObject &syncPayload) {
  const int events =
      syncPayload.value(QStringLiteral("events")).toArray().size();
  const int mutations =
      syncPayload.value(QStringLiteral("mutations_applied")).toInt();
  const int healing =
      syncPayload.value(QStringLiteral("healing_events")).toInt();
  const qint64 minutes =
      static_cast<qint64>(syncPayload.value(QStringLiteral("separation_minutes"))
                              .toDouble());
  const QString summary =
      QStringLiteral("Received %1 events, %2 mutations, %3 healing records. "
                     "Agent was offline %4.")
          .arg(events)
          .arg(mutations)
          .arg(healing)
          .arg(durationText(minutes * 60));
  appendSyncLog(agentId, summary);
  pending_acks_[agentId] = true;
  emit syncComplete(agentId, summary);
}

bool BondKeeper::get_sync_ack_for_agent(const QString &agentId) {
  const bool ack = pending_acks_.value(agentId, false);
  pending_acks_.remove(agentId);
  return ack;
}

int BondKeeper::absentCount() const {
  int count = 0;
  for (const auto &entry : registry_) {
    if (entry.currently_absent)
      ++count;
  }
  return count;
}

QString BondKeeper::endpointFromAgent(const QJsonObject &agent) {
  const QString ip = agent.value(QStringLiteral("ip")).toString(
      agent.value(QStringLiteral("ip_address")).toString());
  const int port = agent.value(QStringLiteral("mtls_port")).toInt(8080);
  if (!ip.isEmpty() && port > 0) // FIX: reachout endpoint lives on HTTPS API/mtls_port, not shell public_port.
    return QStringLiteral("%1:%2").arg(ip).arg(port); // FIX: prefer the controller-facing HTTP API port.
  const QString publicIp = agent.value(QStringLiteral("public_ip")).toString();
  const int publicHttpPort = agent.value(QStringLiteral("public_http_port")).toInt(port); // FIX: support dedicated public HTTP port when agents report it.
  if (!publicIp.isEmpty() && publicHttpPort > 0) // FIX: never fall back to public_port shell TCP for reachout.
    return QStringLiteral("%1:%2").arg(publicIp).arg(publicHttpPort); // FIX: proactive reachout reaches /control/bond/reachout.
  return {};
}

QString BondKeeper::durationText(qint64 seconds) {
  const qint64 days = seconds / 86400;
  const qint64 hours = (seconds % 86400) / 3600;
  const qint64 minutes = (seconds % 3600) / 60;
  if (days > 0)
    return QStringLiteral("%1 days %2 hrs").arg(days).arg(hours);
  if (hours > 0)
    return QStringLiteral("%1 hrs %2 min").arg(hours).arg(minutes);
  return QStringLiteral("%1 min").arg(qMax<qint64>(1, minutes));
}

void BondKeeper::appendSyncLog(const QString &agentId,
                               const QString &summary) const {
  QDir dir(QDir::homePath() + QStringLiteral("/.tsh-controller"));
  dir.mkpath(QStringLiteral("."));
  QFile file(dir.filePath(QStringLiteral("sync_log.txt")));
  if (!file.open(QIODevice::Append | QIODevice::Text))
    return;
  file.write(QStringLiteral("%1 agent=%2 %3\n")
                 .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate),
                      agentId, summary)
                 .toUtf8());
}

void BondKeeper::sendReachout(AgentRegistryEntry &entry,
                              const QDateTime &now) {
  if (!api_ || entry.last_known_endpoint.isEmpty())
    return;
  QJsonObject body;
  body.insert(QStringLiteral("from_controller"),
              qEnvironmentVariable("TSH_CONTROLLER_ID",
                                   QStringLiteral("controller")));
  body.insert(QStringLiteral("message"),
              QStringLiteral("Agent %1, this is your controller. I have not "
                             "heard from you in %2. Please connect. I am "
                             "waiting.")
                  .arg(entry.agent_name,
                       durationText(entry.first_absent_at.secsTo(now))));
  body.insert(QStringLiteral("controller_endpoint"), api_->baseUrl());
  body.insert(QStringLiteral("timestamp"), now.toString(Qt::ISODate));
  api_->postJsonUrl(QStringLiteral("https://%1/control/bond/reachout")
                        .arg(entry.last_known_endpoint),
                    body, [](QString, QString) {});
  ++entry.reachout_attempts;
  entry.last_reachout_at = now;
}
