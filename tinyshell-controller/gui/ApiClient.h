#pragma once
#include <QDateTime>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QUrl>
#include <functional>

namespace tsh {

// Thin wrapper around QNetworkAccessManager that handles Bearer auth
// and JSON encoding/decoding for the TinyShell HTTP API.
class ApiClient : public QObject {
  Q_OBJECT
public:
  using JsonCb = std::function<void(QJsonObject, QString /*error*/)>;
  using TextCb = std::function<void(QString body, QString /*error*/)>;

  explicit ApiClient(QObject *parent = nullptr)
      : QObject(parent), m_nam(new QNetworkAccessManager(this)),
        m_baseUrl("https://127.0.0.1:8080") {}

  void setBaseUrl(const QString &url) { m_baseUrl = url.trimmed(); }
  void setToken(const QString &token) { m_token = token.trimmed(); }

  QString baseUrl() const { return m_baseUrl; }
  QString token() const { return m_token; }
  bool hasToken() const { return !m_token.isEmpty(); }

  static QString readLimited(QNetworkReply *reply, QString *err) {
    constexpr qsizetype kMaxGuiResponseBytes = 2 * 1024 * 1024;
    const QByteArray data = reply->readAll();
    if (data.size() > kMaxGuiResponseBytes) {
      *err = QStringLiteral("response too large");
      return {};
    }
    return QString::fromUtf8(data);
  }

  // GET → text callback
  // Returns an error immediately if no bearer token has been configured,
  // rather than silently sending an unauthenticated request and letting the
  // server log a spurious "token rejected" event.
  void getText(const QString &path, TextCb cb) {
    if (m_token.isEmpty() && requiresAuth(path)) {
      cb({}, QStringLiteral("ApiClient: no bearer token configured — "
                            "set --token or TSH_API_TOKEN"));
      return;
    }
    QString backoffErr;
    if (isGetBackoffActive(path, &backoffErr)) {
      cb({}, backoffErr);
      return;
    }
    auto req = makeRequest(path);
    auto *reply = m_nam->get(req);
    allowDevelopmentTls(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb, path]() {
      QString err;
      if (reply->error() != QNetworkReply::NoError)
        err = reply->errorString();
      const int status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QString body = readLimited(reply, &err);
      recordGetResult(path, err, status);
      cb(body, err);
      reply->deleteLater();
    });
  }

  // GET → JSON callback
  void getJson(const QString &path, JsonCb cb) {
    getText(path, [cb](QString body, QString err) {
      if (!err.isEmpty()) {
        cb({}, err);
        return;
      }
      QJsonParseError pe;
      auto doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
      if (pe.error != QJsonParseError::NoError)
        cb({}, "JSON parse error: " + pe.errorString());
      else
        cb(doc.object(), {});
    });
  }

  // POST JSON body → text callback
  void postJson(const QString &path, const QJsonObject &body, TextCb cb) {
    if (m_token.isEmpty()) {
      cb({}, QStringLiteral("ApiClient: no bearer token configured"));
      return;
    }
    auto req = makeRequest(path);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto *reply =
        m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    allowDevelopmentTls(reply);
    connect(reply, &QNetworkReply::finished, this, [reply, cb]() {
      QString err;
      if (reply->error() != QNetworkReply::NoError)
        err = reply->errorString();
      const QString resp = readLimited(reply, &err);
      cb(resp, err);
      reply->deleteLater();
    });
  }

  void postJsonUrl(const QString &url, const QJsonObject &body, TextCb cb) {
    if (m_token.isEmpty()) {
      cb({}, QStringLiteral("ApiClient: no bearer token configured"));
      return;
    }
    QNetworkRequest req{QUrl(url)};
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(5000);
    applyDevelopmentTls(req);
    auto *reply =
        m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    allowDevelopmentTls(reply);
    connect(reply, &QNetworkReply::finished, this, [reply, cb]() {
      QString err;
      if (reply->error() != QNetworkReply::NoError)
        err = reply->errorString();
      const QString resp = readLimited(reply, &err);
      cb(resp, err);
      reply->deleteLater();
    });
  }

  // POST form-style (x-www-form-urlencoded) → text callback
  void postForm(const QString &path, const QByteArray &data, TextCb cb) {
    if (m_token.isEmpty()) {
      cb({}, QStringLiteral("ApiClient: no bearer token configured"));
      return;
    }
    auto req = makeRequest(path);
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  "application/x-www-form-urlencoded");
    auto *reply = m_nam->post(req, data);
    allowDevelopmentTls(reply);
    connect(reply, &QNetworkReply::finished, this, [reply, cb]() {
      QString err;
      if (reply->error() != QNetworkReply::NoError)
        err = reply->errorString();
      const QString resp = readLimited(reply, &err);
      cb(resp, err);
      reply->deleteLater();
    });
  }

signals:
  void connectionStateChanged(bool reachable);

private:
  QNetworkRequest makeRequest(const QString &path) const {
    QNetworkRequest req(QUrl(m_baseUrl + path));
    if (!m_token.isEmpty())
      req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(5000);
    applyDevelopmentTls(req);
    return req;
  }

  static bool requiresAuth(const QString &path) {
    return !(path == QStringLiteral("/healthz") ||
             path == QStringLiteral("/health") ||
             path.startsWith(QStringLiteral("/healthz?")) ||
             path.startsWith(QStringLiteral("/health?")));
  }

  struct BackoffState {
    int failures = 0;
    QDateTime nextAllowedUtc;
  };

  static QString backoffKey(const QString &path) {
    const int query = path.indexOf(QLatin1Char('?'));
    return query >= 0 ? path.left(query) : path;
  }

  bool isGetBackoffActive(const QString &path, QString *err) const {
    if (!usesBackoff(path))
      return false;
    const auto it = m_getBackoff.constFind(backoffKey(path));
    if (it == m_getBackoff.constEnd() || !it->nextAllowedUtc.isValid())
      return false;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (now >= it->nextAllowedUtc)
      return false;
    const qint64 seconds = now.secsTo(it->nextAllowedUtc);
    *err = QStringLiteral("API polling backoff active (%1s)").arg(seconds);
    return true;
  }

  void recordGetResult(const QString &path, const QString &err, int status) {
    if (!usesBackoff(path))
      return;
    const QString key = backoffKey(path);
    const bool failed = !err.isEmpty() || status == 429 || status >= 500 ||
                        status == 401 || status == 403;
    if (!failed) {
      m_getBackoff.remove(key);
      return;
    }
    auto &state = m_getBackoff[key];
    state.failures = qMin(state.failures + 1, 6);
    const int delaySeconds = qMin(60, 1 << state.failures);
    state.nextAllowedUtc =
        QDateTime::currentDateTimeUtc().addSecs(delaySeconds);
  }

  QNetworkAccessManager *m_nam;
  QString m_baseUrl;
  QString m_token;
  QHash<QString, BackoffState> m_getBackoff;

  static bool usesBackoff(const QString &path) { return requiresAuth(path); }

  static void applyDevelopmentTls(QNetworkRequest &request) {
    applyLocalControllerTrust(request);
    if (qEnvironmentVariable("TSH_DEV_TLS").trimmed() != QStringLiteral("1")) // FIX: verify TLS by default; dev opt-out is explicit.
      return;
    QSslConfiguration cfg = request.sslConfiguration();
    cfg.setPeerVerifyMode(QSslSocket::VerifyNone); // FIX: preserve local dev support behind TSH_DEV_TLS=1.
    request.setSslConfiguration(cfg); // FIX: only disable verification in explicit dev mode.
  }

  static void allowDevelopmentTls(QNetworkReply *reply) {
    if (qEnvironmentVariable("TSH_DEV_TLS").trimmed() != QStringLiteral("1")) // FIX: do not ignore TLS errors by default.
      return;
    QObject::connect(reply, &QNetworkReply::sslErrors, reply, // FIX: dev mode can still talk to self-signed local APIs.
                     [reply](const QList<QSslError> &) {
                       reply->ignoreSslErrors(); // FIX: explicit TSH_DEV_TLS=1 opt-out.
                     });
  }

  static void applyLocalControllerTrust(QNetworkRequest &request) {
    const QList<QSslCertificate> certs = localControllerCertificates();
    if (certs.isEmpty())
      return;
    QSslConfiguration cfg = request.sslConfiguration();
    QList<QSslCertificate> ca = cfg.caCertificates();
    ca.append(certs);
    cfg.setCaCertificates(ca);
    request.setSslConfiguration(cfg);
  }

  static QList<QSslCertificate> localControllerCertificates() {
    const QString env = qEnvironmentVariable("TSH_TLS_CERT").trimmed();
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString current = QDir::currentPath();
    const QStringList candidates = {
        env,
        QDir(current).absoluteFilePath(QStringLiteral("certs/controller.crt")),
        QDir(current).absoluteFilePath(QStringLiteral("tinyshell-controller/certs/controller.crt")),
        QDir(appDir).absoluteFilePath(QStringLiteral("certs/controller.crt")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../certs/controller.crt")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../certs/controller.crt")),
        QDir::homePath() + QStringLiteral("/.tsh/server.crt"),
    };
    QList<QSslCertificate> out;
    for (const QString &path : candidates) {
      if (path.isEmpty() || !QFileInfo::exists(path))
        continue;
      const QList<QSslCertificate> certs = QSslCertificate::fromPath(path);
      for (const QSslCertificate &cert : certs) {
        if (!cert.isNull())
          out.append(cert);
      }
    }
    return out;
  }
};

} // namespace tsh
