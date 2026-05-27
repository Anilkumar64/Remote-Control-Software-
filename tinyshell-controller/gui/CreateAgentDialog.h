#pragma once
#include "ApiClient.h"
#include "DesktopIntegration.h"
#include "TshStyle.h"
#include "../config/tsh_config.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QStringList>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <filesystem>

class CreateAgentDialog : public QDialog {
  Q_OBJECT
public:
  explicit CreateAgentDialog(const QString &controllerUrl,
                             tsh::ApiClient *api,
                             QWidget *parent = nullptr)
      : QDialog(parent), m_controllerUrl(controllerUrl), m_api(api) {
    setWindowTitle(QStringLiteral("New Agent"));
    setMinimumWidth(480);
    buildUi();
  }

signals:
  void agentCreated(const QString &agentId, const QString &nickname);

private:
  void buildUi() {
    setStyleSheet(TshStyle::appStyleSheet());
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 24, 24, 24);
    root->setSpacing(14);

    auto *title = new QLabel(QStringLiteral("New Agent"), this);
    title->setStyleSheet(QStringLiteral("font-size:20px; font-weight:700; color:%1;")
                             .arg(TshStyle::TEXT_PRIMARY.name()));
    auto *subtitle = new QLabel(QStringLiteral("Deploy to any Ubuntu machine"), this);
    subtitle->setStyleSheet(QStringLiteral("font-size:12px; color:%1;")
                                .arg(TshStyle::TEXT_SECONDARY.name()));
    root->addWidget(title);
    root->addWidget(subtitle);
    root->addSpacing(4);

    auto *label = new QLabel(QStringLiteral("Agent Nickname"), this);
    label->setStyleSheet(QStringLiteral("font-size:12px; font-weight:700; color:%1;")
                             .arg(TshStyle::TEXT_SECONDARY.name()));
    root->addWidget(label);

    m_nickname = new QLineEdit(this);
    m_nickname->setPlaceholderText(QStringLiteral("my-home-server"));
    connect(m_nickname, &QLineEdit::textChanged, this, [this] { validate(); });
    root->addWidget(m_nickname);

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral("color:%1; font-size:12px;")
                               .arg(TshStyle::DANGER.name()));
    m_error->hide();
    root->addWidget(m_error);

    m_details = new QPushButton(QStringLiteral("▼ Build Log"), this);
    m_details->setFlat(true);
    m_details->setStyleSheet(QStringLiteral(
        "QPushButton { background:transparent; border:none; color:%1; "
        "text-align:left; padding:0; }"
        "QPushButton:hover { color:%2; }")
                                 .arg(TshStyle::TEXT_SECONDARY.name(),
                                      TshStyle::ACCENT_BRIGHT.name()));
    connect(m_details, &QPushButton::clicked, this, &CreateAgentDialog::toggleLog);
    root->addWidget(m_details);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumHeight(170);
    m_log->hide();
    m_log->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background:#07090f; color:#a9c8ff; "
        "font-family:'JetBrains Mono','Fira Code','Cascadia Code',monospace; "
        "font-size:11px; border:1px solid #3b82f633; border-radius:8px; }"));
    root->addWidget(m_log);

    m_successPanel = new QFrame(this);
    m_successPanel->hide();
    m_successPanel->setStyleSheet(QStringLiteral(
        "QFrame { background:%1; border:1px solid %2; border-radius:8px; }")
                                      .arg(TshStyle::BG_CARD.name(),
                                           TshStyle::BORDER.name()));
    auto *successLayout = new QVBoxLayout(m_successPanel);
    successLayout->setContentsMargins(16, 14, 16, 14);
    successLayout->setSpacing(10);
    m_successTitle = new QLabel(m_successPanel);
    m_successTitle->setStyleSheet(QStringLiteral(
        "font-size:14px; font-weight:700; color:%1;")
                                      .arg(TshStyle::SUCCESS.name()));
    m_successPath = new QLabel(m_successPanel);
    m_successPath->setWordWrap(true);
    m_successPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_successPath->setStyleSheet(QStringLiteral(
        "font-size:12px; color:%1; font-family:'JetBrains Mono','Fira Code',monospace;")
                                     .arg(TshStyle::TEXT_SECONDARY.name()));
    m_successCommand = new QLabel(m_successPanel);
    m_successCommand->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_successCommand->setStyleSheet(QStringLiteral("font-size:12px; color:%1;")
                                        .arg(TshStyle::TEXT_PRIMARY.name()));
    auto *successButtons = new QHBoxLayout;
    auto *copyCommand = new QPushButton(QStringLiteral("📋 Copy Command"), m_successPanel);
    auto *openFolder = new QPushButton(QStringLiteral("📂 Open Folder"), m_successPanel);
    connect(copyCommand, &QPushButton::clicked, this, [this] {
      QGuiApplication::clipboard()->setText(m_installCommand);
    });
    connect(openFolder, &QPushButton::clicked, this, [this] {
      tsh::desktop::openLocalFolder(QFileInfo(m_installerPath).absolutePath());
    });
    successButtons->addWidget(copyCommand);
    successButtons->addWidget(openFolder);
    successButtons->addStretch();
    successLayout->addWidget(m_successTitle);
    successLayout->addWidget(m_successPath);
    successLayout->addWidget(m_successCommand);
    successLayout->addLayout(successButtons);
    root->addWidget(m_successPanel);

    m_create = new QPushButton(QStringLiteral("Create Agent"), this);
    m_create->setProperty("class", QStringLiteral("primary"));
    m_create->setFixedHeight(40);
    connect(m_create, &QPushButton::clicked, this, &CreateAgentDialog::startCreate);
    root->addWidget(m_create);

    m_cancel = new QPushButton(QStringLiteral("Cancel"), this);
    m_cancel->setFixedHeight(36);
    connect(m_cancel, &QPushButton::clicked, this, &QDialog::reject);
    root->addWidget(m_cancel);

    validate();
  }

  bool validate() {
    const QString nickname = m_nickname->text().trimmed();
    QString message;
    if (nickname.isEmpty())
      message = QStringLiteral("Enter a nickname");
    else if (nickname.size() > 64)
      message = QStringLiteral("Maximum 64 characters");
    else if (!nicknameAllowed(nickname))
      message = QStringLiteral("Only letters, numbers, hyphens, underscores");

    m_error->setVisible(!message.isEmpty());
    m_error->setText(message);
    if (m_create)
      m_create->setEnabled(message.isEmpty() && !m_running);
    return message.isEmpty();
  }

  void startCreate() {
    if (!validate())
      return;
    m_agentId = slugify(m_nickname->text());
    m_log->clear();
    setLogVisible(true);
    logAutoTurnConfig();
    m_successPanel->hide();
    m_running = true;
    m_create->setEnabled(false);
    m_create->setText(QStringLiteral("Creating…"));
    m_cancel->setEnabled(false);
    m_error->hide();

    m_scriptPath = findGeneratorScript();
    if (m_scriptPath.isEmpty()) {
      fail(QStringLiteral("Could not find generate_agent.sh near the controller."));
      return;
    }
    m_scriptDir = QFileInfo(m_scriptPath).absolutePath();
    m_controllerId = readControllerIdFromState();
    if (m_controllerId.isEmpty()) {
      fail(QStringLiteral(
          "Controller identity not found. Start the controller once "
          "to generate ~/.tsh/controller_id before creating agents."));
      return;
    }
    checkCertificates();
  }

  void checkCertificates() {
    setStage(QStringLiteral("Checking certificates…"));
    const QString certPath =
        QDir(m_scriptDir).absoluteFilePath(QStringLiteral("certs/controller.crt"));
    if (QFileInfo::exists(certPath)) {
      buildAgent();
      return;
    }

    auto *process = new QProcess(this);
    prepareProcess(process);
    process->setProgram(QStringLiteral("bash"));
    QStringList certArgs;
    certArgs << QDir(m_scriptDir).absoluteFilePath(QStringLiteral("generate_certs.sh"));
    process->setArguments(certArgs);
    connectProcessLog(process);
    auto *timeout = new QTimer(process);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, this, [this, process] {
      if (process->state() != QProcess::NotRunning) {
        process->kill();
        fail(QStringLiteral("Certificate generation timed out."));
      }
    });
    connect(process, &QProcess::finished, this,
            [this, process, timeout](int exitCode, QProcess::ExitStatus status) {
              timeout->stop();
              process->deleteLater();
              if (!m_running)
                return;
              if (status != QProcess::NormalExit || exitCode != 0) {
                fail(lastLogLines(QStringLiteral("Certificate generation failed.")));
                return;
              }
              buildAgent();
            });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError) {
      process->deleteLater();
      fail(QStringLiteral("Could not start generate_certs.sh."));
    });
    timeout->start(30000);
    process->start();
  }

  void buildAgent() {
    setStage(QStringLiteral("Building agent…"));
    const QString controllerId =
        m_controllerId.isEmpty() ? readControllerIdFromState() : m_controllerId;
    if (controllerId.isEmpty()) {
      fail(QStringLiteral(
          "Controller identity not found. Start the controller once "
          "to generate ~/.tsh/controller_id before creating agents."));
      return;
    }
    m_controllerId = controllerId;
    m_enrollmentToken = generateEnrollmentToken();
    m_process = new QProcess(this);
    prepareProcess(m_process);
    m_process->setProgram(m_scriptPath);
    QStringList args;
    args << QStringLiteral("--agent-name") << m_agentId
         << QStringLiteral("--controller-url") << agentControllerUrl()
         << QStringLiteral("--enrollment-token") << m_enrollmentToken
         << QStringLiteral("--controller-id") << controllerId
         << QStringLiteral("--stun-url") << stunUrl()
         << QStringLiteral("--turn-url") << turnUrl()
         << QStringLiteral("--turn-username") << turnUsername()
         << QStringLiteral("--turn-password") << turnPassword()
         << QStringLiteral("--output-dir")
         << QDir(m_scriptDir).absoluteFilePath(QStringLiteral("dist/%1").arg(m_agentId));
    m_process->setArguments(args);
    connectProcessLog(m_process);
    connect(m_process, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus status) {
              m_process->deleteLater();
              m_process = nullptr;
              if (status != QProcess::NormalExit || exitCode != 0) {
                fail(lastLogLines(QStringLiteral("Agent build failed.")));
                return;
              }
              registerAgent();
            });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
      if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
      }
      fail(QStringLiteral("Could not start generate_agent.sh."));
    });
    m_process->start();
  }

  void registerAgent() {
    setStage(QStringLiteral("Registering…"));
    const QDir dist(QDir(m_scriptDir).absoluteFilePath(QStringLiteral("dist/%1").arg(m_agentId)));
    if (m_enrollmentToken.isEmpty()) {
      fail(QStringLiteral("Generated enrollment token is empty."));
      return;
    }

    if (!m_api || !m_api->hasToken()) {
      fail(QStringLiteral("Controller API token is missing. Start the GUI with --token or TSH_API_TOKEN so the enrollment ticket can be registered."));
      return;
    }

    QJsonObject entry;
    m_installerPath =
        dist.absoluteFilePath(QStringLiteral("install_%1.sh").arg(m_agentId));
    const QString tokenFilePath =
        dist.absoluteFilePath(QStringLiteral("agent_api_token.txt"));
    QString agentApiToken;
    {
      QFile tf(tokenFilePath);
      if (tf.open(QIODevice::ReadOnly | QIODevice::Text))
        agentApiToken = QString::fromUtf8(tf.readAll()).trimmed();
    }
    static const QRegularExpression hex64(
        QStringLiteral("^[0-9a-fA-F]{64}$"));
    if (!hex64.match(agentApiToken).hasMatch()) {
      fail(QStringLiteral("Generated agent API token is missing or invalid: %1")
               .arg(tokenFilePath));
      return;
    }
    const QString pinFilePath =
        dist.absoluteFilePath(QStringLiteral("agent_server_pubkey_sha256.txt"));
    QString agentServerPubkeySha256;
    {
      QFile pf(pinFilePath);
      if (pf.open(QIODevice::ReadOnly | QIODevice::Text))
        agentServerPubkeySha256 = QString::fromUtf8(pf.readAll()).trimmed();
    }
    if (!hex64.match(agentServerPubkeySha256).hasMatch()) {
      fail(QStringLiteral("Generated agent TLS pin is missing or invalid: %1")
               .arg(pinFilePath));
      return;
    }

    entry.insert(QStringLiteral("agent_id"), m_agentId);
    entry.insert(QStringLiteral("id"), m_agentId);
    entry.insert(QStringLiteral("nickname"), m_nickname->text().trimmed());
    entry.insert(QStringLiteral("api_token"), agentApiToken);
    entry.insert(QStringLiteral("server_pubkey_sha256"),
                 agentServerPubkeySha256);
    entry.insert(QStringLiteral("installer_path"), m_installerPath);
    entry.insert(QStringLiteral("client_cert_path"),
                 dist.absoluteFilePath(QStringLiteral("agent_certs/server.crt")));
    entry.insert(QStringLiteral("client_key_path"),
                 dist.absoluteFilePath(QStringLiteral("agent_certs/server.key")));
    entry.insert(QStringLiteral("token"), m_enrollmentToken);
    entry.insert(QStringLiteral("hostname"), QString());
    entry.insert(QStringLiteral("ip_address"), QString());
    entry.insert(QStringLiteral("os"), QString());
    entry.insert(QStringLiteral("arch"), QString());
    entry.insert(QStringLiteral("kernel"), QString());
    entry.insert(QStringLiteral("cpu_cores"), 0);
    entry.insert(QStringLiteral("ram_mb"), 0);
    entry.insert(QStringLiteral("disk_gb"), 0);
    entry.insert(QStringLiteral("timezone"), QString());
    entry.insert(QStringLiteral("installed_at"), QString());
    entry.insert(QStringLiteral("created_at"),
                 QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    entry.insert(QStringLiteral("service_status"), QStringLiteral("pending_install"));
    entry.insert(QStringLiteral("security_state"), QStringLiteral("pending_install"));
    entry.insert(QStringLiteral("version"), QString());

    QJsonObject ticket;
    ticket.insert(QStringLiteral("agent_id"), m_agentId);
    ticket.insert(QStringLiteral("agent_name"), m_nickname->text().trimmed());
    ticket.insert(QStringLiteral("token"), m_enrollmentToken);
    ticket.insert(QStringLiteral("expires_at"),
                  QDateTime::currentDateTimeUtc().addYears(10).toString(Qt::ISODate));
    ticket.insert(QStringLiteral("permissions"),
                  QStringLiteral("install_logs,metrics,command_after_approval"));

    m_api->postJson(QStringLiteral("/control/enrollment/create"), ticket,
                    [this, entry, dist](QString body, QString err) {
      if (!m_running)
        return;
      if (!err.isEmpty()) {
        fail(QStringLiteral("Controller enrollment registration failed: %1").arg(err));
        return;
      }
      QJsonParseError pe;
      const QJsonDocument doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
      const QJsonObject obj = doc.object();
      if (pe.error != QJsonParseError::NoError ||
          !obj.value(QStringLiteral("ok")).toBool(false)) {
        const QString apiError =
            obj.value(QStringLiteral("error")).toString(body.left(240));
        fail(QStringLiteral("Controller rejected enrollment ticket: %1").arg(apiError));
        return;
      }

      if (!writeAgentState(entry)) {
        fail(QStringLiteral("Could not update state/agents.json."));
        return;
      }

      showSuccess();
    });
  }

  bool writeAgentState(const QJsonObject &entry) const {
    const QString stateDir = QDir(m_scriptDir).absoluteFilePath(QStringLiteral("state"));
    QDir().mkpath(stateDir);
    const QString path = QDir(stateDir).absoluteFilePath(QStringLiteral("agents.json"));
    QJsonArray agents;
    QFile in(path);
    if (in.open(QIODevice::ReadOnly)) {
      QJsonParseError error;
      const QJsonDocument doc = QJsonDocument::fromJson(in.readAll(), &error);
      if (error.error == QJsonParseError::NoError && doc.isArray())
        agents = doc.array();
    }

    bool replaced = false;
    for (int i = 0; i < agents.size(); ++i) {
      QJsonObject existing = agents.at(i).toObject();
      const QString id = existing.value(QStringLiteral("agent_id")).toString(
          existing.value(QStringLiteral("id")).toString());
      const QString nickname = existing.value(QStringLiteral("nickname")).toString();
      if (id.compare(m_agentId, Qt::CaseInsensitive) == 0 ||
          nickname.compare(m_nickname->text().trimmed(), Qt::CaseInsensitive) == 0) {
        agents.replace(i, entry);
        replaced = true;
        break;
      }
    }
    if (!replaced)
      agents.append(entry);

    const QString tmp = path + QStringLiteral(".tmp");
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return false;
    out.write(QJsonDocument(agents).toJson(QJsonDocument::Indented));
    out.close();
    QFile::setPermissions(tmp, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    std::error_code ec;
    std::filesystem::rename(tmp.toStdString(), path.toStdString(), ec);
    return !ec;
  }

  void showSuccess() {
    m_running = false;
    m_create->hide();
    m_cancel->setEnabled(true);
    m_cancel->setText(QStringLiteral("Close"));
    disconnect(m_cancel, nullptr, this, nullptr);
    connect(m_cancel, &QPushButton::clicked, this, &QDialog::accept);

    const QString nickname = m_nickname->text().trimmed();
    const QString relPath = QStringLiteral("dist/%1").arg(m_agentId);
    m_installCommand = QStringLiteral("sudo bash install_%1.sh").arg(m_agentId);
    m_successTitle->setText(QStringLiteral("✓  Agent \"%1\" is ready").arg(nickname));
    m_successPath->setText(QStringLiteral("Copy this folder to the Ubuntu machine:\n%1").arg(relPath));
    m_successCommand->setText(QStringLiteral("From that folder, run:\n%1").arg(m_installCommand));
    m_successPanel->show();

    emit agentCreated(m_agentId, nickname);
  }

  void prepareProcess(QProcess *process) const {
    process->setWorkingDirectory(m_scriptDir);
    process->setProcessChannelMode(QProcess::SeparateChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("TSH_CONTROLLER_URL"), agentControllerUrl());
    env.insert(QStringLiteral("TSH_STUN_URL"), stunUrl());
    env.insert(QStringLiteral("TSH_TURN_URL"), turnUrl());
    env.insert(QStringLiteral("TSH_TURN_USERNAME"), turnUsername());
    env.insert(QStringLiteral("TSH_TURN_PASSWORD"), turnPassword());
    if (!m_controllerId.isEmpty())
      env.insert(QStringLiteral("TSH_CONTROLLER_ID"), m_controllerId);
    if (m_api && !m_api->token().isEmpty())
      env.insert(QStringLiteral("TSH_API_TOKEN"), m_api->token());
    process->setProcessEnvironment(env);
  }

  void logAutoTurnConfig() {
    const QString turn = turnUrl();
    appendLog(QStringLiteral("Controller URL: %1\n")
                  .arg(agentControllerUrl()));
    appendLog(QStringLiteral("Using STUN: %1; TURN: %2 (auto-configured)\n")
                  .arg(stunUrl(),
                       turn.isEmpty() ? QStringLiteral("(not configured)") : turn));
  }

  void connectProcessLog(QProcess *process) {
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
      appendLog(QString::fromUtf8(process->readAllStandardOutput()));
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
      appendLog(QString::fromUtf8(process->readAllStandardError()));
    });
  }

  void appendLog(const QString &chunk) {
    m_log->moveCursor(QTextCursor::End);
    m_log->insertPlainText(chunk);
    m_log->moveCursor(QTextCursor::End);
  }

  QString lastLogLines(const QString &fallback) const {
    const QStringList lines = m_log->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (lines.isEmpty())
      return fallback;
    const int start = lines.size() > 10 ? lines.size() - 10 : 0;
    return lines.mid(start).join(QLatin1Char('\n'));
  }

  void fail(const QString &message) {
    m_running = false;
    if (m_process && m_process->state() != QProcess::NotRunning)
      m_process->kill();
    m_error->setText(message);
    m_error->show();
    m_create->setText(QStringLiteral("Create Agent"));
    m_create->setEnabled(true);
    m_create->show();
    m_cancel->setEnabled(true);
  }

  void setStage(const QString &text) {
    appendLog(QStringLiteral("[%1] %2\n")
                  .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")),
                       text));
  }

  void toggleLog() {
    setLogVisible(!m_log->isVisible());
  }

  void setLogVisible(bool show) {
    m_log->setVisible(show);
    m_details->setText(show ? QStringLiteral("▲ Build Log")
                            : QStringLiteral("▼ Build Log"));
  }

  QString normalizedControllerUrl() const {
    QString url = m_controllerUrl.trimmed();
    if (url.isEmpty())
      url = qEnvironmentVariable("TSH_CONTROLLER_URL");
    if (url.isEmpty())
      url = QStringLiteral("https://127.0.0.1:8080");
    return trimTrailingSlashes(url);
  }

  QString agentControllerUrl() const {
    const QString url = normalizedControllerUrl();
    if (qEnvironmentVariable("TSH_CONTROLLER_LOCAL_ONLY").trimmed() ==
        QStringLiteral("1"))
      return url;
    if (!isLocalControllerUrl(url))
      return url;
    const QString publicUrl =
        qEnvironmentVariable("TSH_CONTROLLER_PUBLIC_URL").trimmed();
    if (!publicUrl.isEmpty())
      return trimTrailingSlashes(publicUrl);
    return QStringLiteral("auto");
  }

  static QString trimTrailingSlashes(QString url) {
    while (url.endsWith(QLatin1Char('/')))
      url.chop(1);
    return url;
  }

  static bool isLocalControllerUrl(const QString &url) {
    const QUrl parsed(url);
    const QString host = parsed.host().toLower();
    return host.isEmpty() || host == QStringLiteral("localhost") ||
           host == QStringLiteral("0.0.0.0") ||
           host == QStringLiteral("::1") ||
           host.startsWith(QStringLiteral("127."));
  }

  static QString findGeneratorScript() {
    const QString appDir = QApplication::applicationDirPath();
    const QString current = QDir::currentPath();
    const QStringList candidates = {
        QDir(current).absoluteFilePath(QStringLiteral("generate_agent.sh")),
        QDir(current).absoluteFilePath(QStringLiteral("tinyshell-controller/generate_agent.sh")),
        QDir(appDir).absoluteFilePath(QStringLiteral("generate_agent.sh")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../generate_agent.sh")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../generate_agent.sh")),
    };
    for (const QString &candidate : candidates) {
      const QFileInfo info(candidate);
      if (info.exists() && info.isFile())
        return info.absoluteFilePath();
    }
    return {};
  }

  static bool nicknameAllowed(const QString &value) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+$"));
    return re.match(value).hasMatch();
  }

  static QString slugify(QString value) {
    value = value.trimmed().toLower();
    return value.left(64);
  }

  static QString stunUrl() {
    return QString::fromStdString(tsh::Config::stun_url());
  }

  static QString turnUrl() {
    return QString::fromStdString(tsh::Config::turn_url());
  }

  static QString turnUsername() {
    return QString::fromStdString(tsh::Config::turn_username());
  }

  static QString turnPassword() {
    return QString::fromStdString(tsh::Config::turn_password());
  }

  static QString readControllerIdFromState() {
    const QString path =
        QDir::homePath() + QStringLiteral("/.tsh/controller_id");
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
      return {};
    return QString::fromUtf8(f.readAll()).trimmed();
  }

  static QString generateEnrollmentToken() {
    QByteArray bytes;
    bytes.resize(32);
    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 0; i < bytes.size(); i += 4) {
      const quint32 value = rng->generate();
      for (int j = 0; j < 4 && i + j < bytes.size(); ++j)
        bytes[i + j] = static_cast<char>((value >> (j * 8)) & 0xff);
    }
    return QString::fromLatin1(bytes.toHex());
  }

  QString m_controllerUrl;
  tsh::ApiClient *m_api = nullptr;
  bool m_running = false;
  QString m_agentId;
  QString m_scriptPath;
  QString m_scriptDir;
  QString m_installerPath;
  QString m_installCommand;
  QString m_enrollmentToken;
  QString m_controllerId;
  QProcess *m_process = nullptr;
  QLineEdit *m_nickname = nullptr;
  QLabel *m_error = nullptr;
  QPushButton *m_details = nullptr;
  QPlainTextEdit *m_log = nullptr;
  QFrame *m_successPanel = nullptr;
  QLabel *m_successTitle = nullptr;
  QLabel *m_successPath = nullptr;
  QLabel *m_successCommand = nullptr;
  QPushButton *m_create = nullptr;
  QPushButton *m_cancel = nullptr;
};
