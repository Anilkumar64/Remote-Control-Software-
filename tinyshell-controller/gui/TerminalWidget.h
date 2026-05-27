#pragma once
#include "ApiClient.h"
#include "TshStyle.h"
#include <QComboBox>
#include <QDateTime>
#include <QFont>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

// Terminal-style widget for executing commands via the /exec HTTP API endpoint.
// - Commands are sent to the server as-is; the server decides what is allowed.
// - Supports up/down arrow key history.
// - Shows "tsh> " prompt in the output pane.
class TerminalWidget : public QWidget {
  Q_OBJECT
public:
  explicit TerminalWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();
    printBanner();
    refreshAgents();
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &TerminalWidget::refreshAgents);
    timer->start(5000);
  }

private slots:
  void refreshAgents() {
    if (!m_agentSelect || !m_api->hasToken())
      return;
    const QString current = m_agentSelect->currentData().toString();
    m_api->getJson("/control/agents",
                   [this, current](QJsonObject obj, QString err) {
                     if (!err.isEmpty())
                       return;
                     m_agentSelect->blockSignals(true);
                     m_agentSelect->clear();
                     const auto agents = obj.value("agents").toArray();
                     for (const auto &entry : agents) {
                       const auto a = entry.toObject();
                       const QString id = a.value("agent_id").toString();
                       const QString name = a.value("agent_name").toString(id);
                       if (!id.isEmpty())
                         m_agentSelect->addItem(name + "  " + id, id);
                     }
                     const int idx = m_agentSelect->findData(current);
                     if (idx >= 0)
                       m_agentSelect->setCurrentIndex(idx);
                     else if (m_agentSelect->count() == 0)
                       m_agentSelect->setCurrentIndex(-1);
                     m_agentSelect->blockSignals(false);
                   });
  }

  void execute() {
    const QString cmd = m_input->text().trimmed();
    if (cmd.isEmpty())
      return;

    // History
    m_history.prepend(cmd);
    if (m_history.size() > 200)
      m_history.removeLast();
    m_histIdx = -1;
    m_input->clear();

    appendPromptLine(cmd);

    if (!m_api->hasToken()) {
      appendLine("[not connected] Set --token or TSH_API_TOKEN and restart.",
                 "#ef444499");
      appendLine("", {});
      return;
    }

    // Local built-ins
    if (cmd == "clear") {
      m_output->clear();
      printBanner();
      return;
    }
    if (cmd == "help") {
      appendLine(
          "Commands are executed by the selected API host.\n"
          "Built-ins: clear, help\n"
          "Allowed:   uptime, who, df -h, ps aux, ls [-la] [path]",
          "#64748b");
      appendLine("", {});
      return;
    }

    const QString agentId =
        m_agentSelect ? m_agentSelect->currentData().toString() : QString();

    if (agentId.isEmpty()) {
      appendLine("[select an agent first]", "#64748b");
      appendLine("", {});
      return;
    }
    if (!confirmRemoteCommand(agentId, cmd)) {
      appendLine("[cancelled]", "#64748b");
      appendLine("", {});
      return;
    }

    appendLine("[sending to selected agent]", "#64748b");

    const QByteArray body = "command=" + QUrl::toPercentEncoding(cmd) +
                            "&agent_id=" + QUrl::toPercentEncoding(agentId);

    m_api->postForm("/exec", body, [this, cmd](QString resp, QString err) {
      if (!err.isEmpty()) {
        appendLine("[network error] " + err, "#ef444499");
        appendLine("", {});
        return;
      }
      if (resp.trimmed().isEmpty()) {
        appendLine("[empty response]", "#f59e0b");
        appendLine("", {});
        return;
      }

      const auto parsed = parseExecResponse(resp);
      const QString terminalText =
          parsed.output.isEmpty() ? parsed.error : parsed.output;
      const QStringList lines = terminalText.split('\n');
      for (const auto &line : lines) {
        if (!line.isEmpty())
          appendLine(line, parsed.exitCode == 0 ? "#a9c8ff" : "#fca5a5");
      }
      appendLine(parsed.exitCode == 0
                     ? QString("[✓ %1ms  worker:%2]")
                           .arg(parsed.durationMs)
                           .arg(parsed.worker.isEmpty() ? "local"
                                                        : parsed.worker)
                     : QString("[exit:%1  %2ms  worker:%3]")
                           .arg(parsed.exitCode)
                           .arg(parsed.durationMs)
                           .arg(parsed.worker.isEmpty() ? "local"
                                                        : parsed.worker),
                 "#64748b");
      appendLine("", {});
    });
  }

private:
  bool confirmRemoteCommand(const QString &agentId, const QString &cmd) {
    if (m_approvedAgents.contains(agentId))
      return true;

    const auto answer = QMessageBox::warning(
        this, QStringLiteral("Confirm remote command"),
        QStringLiteral("Execute this command on agent <b>%1</b>?<br><br>"
                       "<code>%2</code><br><br>"
                       "TinyShell will remember this approval for this agent "
                       "until you close the GUI.")
            .arg(agentId.toHtmlEscaped(), cmd.toHtmlEscaped()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes) {
      m_approvedAgents.insert(agentId);
      return true;
    }
    return false;
  }

  void buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Page header ──────────────────────────────────────────────────
    auto *hdrWidget = new QWidget(this);
    hdrWidget->setObjectName(QStringLiteral("terminalHeader"));
    hdrWidget->setStyleSheet("QWidget#terminalHeader { background:#090d14; }");
    auto *hdrLay = new QHBoxLayout(hdrWidget);
    hdrLay->setContentsMargins(28, 16, 28, 16);

    auto *titleLbl = new QLabel("Terminal", hdrWidget);
    titleLbl->setStyleSheet("font-size:18px; font-weight:700; color:#e2e8f0;");
    auto *subLbl = new QLabel("live command channel", hdrWidget);
    subLbl->setStyleSheet("font-size:12px; color:#64748b;");
    hdrLay->addWidget(titleLbl);
    hdrLay->addSpacing(12);
    hdrLay->addWidget(subLbl);
    hdrLay->addStretch();
    auto *targetLbl = new QLabel("Agent", hdrWidget);
    targetLbl->setStyleSheet("font-size:12px; color:#64748b;");
    m_agentSelect = new QComboBox(hdrWidget);
    m_agentSelect->setMinimumWidth(260);
    m_agentSelect->setPlaceholderText(QStringLiteral("Select an agent…"));
    QPalette comboPalette = m_agentSelect->palette();
    comboPalette.setColor(QPalette::PlaceholderText, TshStyle::TEXT_MUTED);
    m_agentSelect->setPalette(comboPalette);
    m_agentSelect->setStyleSheet(
        "QComboBox { background:#0d1525; border:1px solid #1e2d45;"
        " border-radius:8px; color:#e2e8f0; padding:7px 12px; }"
        "QComboBox:hover { border-color:#3b82f6; }"
        "QComboBox QAbstractItemView { background:#0f1623; color:#e2e8f0;"
        " selection-background-color:#3b82f633; border:1px solid #1e2d45; }");
    hdrLay->addWidget(targetLbl);
    hdrLay->addWidget(m_agentSelect);
    root->addWidget(hdrWidget);

    // ── Output pane ──────────────────────────────────────────────────
    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    m_output->setFont(
        QFont("JetBrains Mono,Fira Code,Cascadia Code,Consolas", 12));
    m_output->setStyleSheet(
        "QPlainTextEdit {"
        "  background-color:#07090f;"
        "  color:#a9c8ff;"
        "  border:1px solid #3b82f633;"
        "  border-radius:8px;"
        "  padding:12px;"
        "  font-family:'JetBrains Mono','Fira Code','Cascadia Code',monospace;"
        "  font-size:12.5px;"
        "  selection-background-color:#3b82f633;"
        "  line-height:1.6;"
        "}");
    m_output->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    root->addWidget(m_output, 1);

    // ── Thin separator ───────────────────────────────────────────────
    auto *sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet("border:none; border-top:1px solid #1e2d45;");
    sep->setFixedHeight(1);
    root->addWidget(sep);

    // ── Input row ────────────────────────────────────────────────────
    auto *inputArea = new QWidget(this);
    inputArea->setObjectName(QStringLiteral("terminalInputArea"));
    inputArea->setStyleSheet("QWidget#terminalInputArea { background:#0b1120; "
                             "border-top:1px solid #1e2d45; }");
    auto *inputLay = new QHBoxLayout(inputArea);
    inputLay->setContentsMargins(14, 10, 14, 10);
    inputLay->setSpacing(10);

    auto *promptLbl = new QLabel("❯", this);
    promptLbl->setFont(
        QFont("JetBrains Mono,Fira Code,Consolas,Courier New", 13));
    promptLbl->setStyleSheet(
        "color:#3b82f6; font-weight:800; background:transparent;");

    m_input = new QLineEdit(this);
    m_input->setFont(
        QFont("JetBrains Mono,Fira Code,Cascadia Code,Consolas", 13));
    m_input->setPlaceholderText("type command and press Enter…");
    m_input->setStyleSheet("QLineEdit {"
                           "  background:#07090f;"
                           "  border:1px solid #3b82f633;"
                           "  border-radius:8px;"
                           "  color:#a9c8ff;"
                           "  padding:6px 12px;"
                           "  selection-background-color:#3b82f633;"
                           "}"
                           "QLineEdit:focus { border-color:#3b82f6; }");
    m_input->installEventFilter(this);
    connect(m_input, &QLineEdit::returnPressed, this, &TerminalWidget::execute);

    auto *runBtn = new QPushButton("Run ↵", this);
    runBtn->setFixedHeight(34);
    runBtn->setFixedWidth(80);
    runBtn->setStyleSheet(
        "QPushButton {"
        "  background:#3b82f6; border:none; border-radius:7px;"
        "  color:#ffffff; font-weight:700; font-size:12px;"
        "}"
        "QPushButton:hover { background:#60a5fa; }"
        "QPushButton:pressed { background:#2563eb; }");
    connect(runBtn, &QPushButton::clicked, this, &TerminalWidget::execute);

    inputLay->addWidget(promptLbl);
    inputLay->addWidget(m_input, 1);
    inputLay->addWidget(runBtn);
    root->addWidget(inputArea);
  }

  // Up/Down arrow for history
  bool eventFilter(QObject *obj, QEvent *ev) override {
    if (obj == m_input && ev->type() == QEvent::KeyPress) {
      auto *ke = static_cast<QKeyEvent *>(ev);
      if (ke->key() == Qt::Key_Up) {
        if (m_histIdx + 1 < m_history.size())
          m_input->setText(m_history[++m_histIdx]);
        return true;
      }
      if (ke->key() == Qt::Key_Down) {
        if (m_histIdx > 0) {
          m_input->setText(m_history[--m_histIdx]);
        } else {
          m_histIdx = -1;
          m_input->clear();
        }
        return true;
      }
    }
    return QWidget::eventFilter(obj, ev);
  }

  void appendPromptLine(const QString &cmd) {
    const QString safe = cmd.toHtmlEscaped();
    m_output->appendHtml(
        "<span style='color:#3b82f6; font-family:monospace;'>"
        "❯&nbsp;</span>"
        "<span style='color:#a9c8ff; font-family:monospace;'>" +
        safe + "</span>");
    m_output->verticalScrollBar()->setValue(
        m_output->verticalScrollBar()->maximum());
  }

  void appendLine(const QString &text, const QString &color) {
    if (color.isEmpty()) {
      m_output->appendPlainText("");
      return;
    }
    const QString safe = text.toHtmlEscaped();
    m_output->appendHtml("<span style='color:" + color +
                         "; white-space:pre; font-family:monospace;'>" + safe +
                         "</span>");
    m_output->verticalScrollBar()->setValue(
        m_output->verticalScrollBar()->maximum());
  }

  void printBanner() {
    appendLine("TinyShell session ready", "#3b82f6");
    appendLine("Awaiting command stream", "#64748b");
    appendLine("", {});
  }

  struct ParsedExecResponse {
    QString output;
    QString error;
    QString worker;
    qint64 durationMs = 0;
    int exitCode = 0;
  };

  static ParsedExecResponse parseExecResponse(const QString &body) {
    ParsedExecResponse r;
    QJsonParseError pe;
    const auto doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
      // Raw text response — display as-is
      r.output = body;
      return r;
    }
    const auto obj = doc.object();
    r.worker = obj.value("worker").toString();
    r.durationMs = obj.value("duration_ms").toVariant().toLongLong();
    r.exitCode = obj.value("exit_code").toInt();
    if (obj.contains("error"))
      r.error = obj.value("error").toString();
    else
      r.output = obj.value("output").toString();
    return r;
  }

  tsh::ApiClient *m_api;
  QPlainTextEdit *m_output = nullptr;
  QLineEdit *m_input = nullptr;
  QComboBox *m_agentSelect = nullptr;
  QStringList m_history;
  QSet<QString> m_approvedAgents;
  int m_histIdx = -1;
};
