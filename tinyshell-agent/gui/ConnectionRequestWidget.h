#pragma once
#include "ApiClient.h"
#include <QDateTime>
#include <QFrame>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

// Shows connection approval cards for unregistered controllers.
// Polls GET /control/events and shows a card for every "unregistered"
// or "authenticated" (new) event. Accept/Reject post to POST /control/trust.
class ConnectionRequestWidget : public QWidget {
  Q_OBJECT
public:
  explicit ConnectionRequestWidget(tsh::ApiClient *api,
                                   QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    buildUi();
    m_pollTimer = new QTimer(this);
    connect(m_pollTimer, &QTimer::timeout, this, &ConnectionRequestWidget::poll);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (m_pollTimer && !m_pollTimer->isActive()) {
      poll();
      m_pollTimer->start(2000);
    }
  }

  void hideEvent(QHideEvent *event) override {
    if (m_pollTimer)
      m_pollTimer->stop();
    QWidget::hideEvent(event);
  }

private slots:
  void poll() {
    QPointer<ConnectionRequestWidget> self(this);
    m_api->getText(QString("/control/events?since_sequence=%1").arg(m_lastSeq),
                   [self](QString body, QString err) {
                     if (!self || !err.isEmpty())
                       return;
                     QJsonParseError pe;
                     const auto doc =
                         QJsonDocument::fromJson(body.toUtf8(), &pe);
                     if (pe.error != QJsonParseError::NoError)
                       return;

                     const auto events = doc.object().value("events").toArray();
                     for (const auto &v : events) {
                       const auto obj = v.toObject();
                       const auto seq = static_cast<quint64>(
                           obj.value("sequence").toDouble());
                       if (seq <= self->m_lastSeq)
                         continue;
                       self->m_lastSeq = seq;

                       const QString type = obj.value("type").toString();
                       const QString state = obj.value("state").toString();

                       // Only mTLS controller auth events with unregistered
                       // state are approval requests. HTTPS API auth events
                       // use the same event type with state=authenticated.
                       if (type == "authenticated" &&
                           state == "unregistered") {
                         const QString ctrlId = obj.value("user").toString();
                         const QString ip = obj.value("client_ip").toString();
                         const QString ts = obj.value("timestamp").toString();
                         if (!ctrlId.isEmpty())
                           self->addCard(ctrlId, ip, ts);
                       }
                     }
                   });
  }

private:
  void buildUi() {
    auto *outerLay = new QVBoxLayout(this);
    outerLay->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background:#090d14; }");

    auto *root = new QWidget;
    root->setStyleSheet("background:#090d14;");
    m_cardsLayout = new QVBoxLayout(root);
    m_cardsLayout->setContentsMargins(28, 24, 28, 24);
    m_cardsLayout->setSpacing(16);

    auto *titleLbl = new QLabel("Controller Access Requests", root);
    titleLbl->setStyleSheet("font-size:22px; font-weight:700; color:#e2e8f0;");
    m_cardsLayout->addWidget(titleLbl);

    auto *subLbl =
        new QLabel("Controllers requesting access to this installed agent.", root);
    subLbl->setStyleSheet("font-size:12px; color:#64748b;");
    m_cardsLayout->addWidget(subLbl);

    m_emptyLbl = new QLabel("No pending connection requests.", root);
    m_emptyLbl->setStyleSheet("color:#7b8fa3; font-size:13px; padding:24px 0;");
    m_cardsLayout->addWidget(m_emptyLbl);

    m_cardsLayout->addStretch();
    scroll->setWidget(root);
    outerLay->addWidget(scroll);
  }

  void addCard(const QString &ctrlId, const QString &ip, const QString &ts) {
    // Deduplicate by ctrlId — update existing card status instead of adding
    if (m_seenIds.contains(ctrlId))
      return;
    m_seenIds.insert(ctrlId);

    m_emptyLbl->hide();

    auto *card = new QFrame(this);
    card->setObjectName("reqCard_" + ctrlId);
    card->setStyleSheet("QFrame {"
                        "  background: #0f1623;"
                        "  border: 1px solid #1e2d45;"
                        "  border-radius: 8px;"
                        "  padding: 0;"
                        "}");
    auto *cardLay = new QVBoxLayout(card);
    cardLay->setContentsMargins(20, 18, 20, 18);
    cardLay->setSpacing(8);

    auto *headerLbl = new QLabel("⚡  Incoming Connection Request", card);
    headerLbl->setStyleSheet("font-size:14px; font-weight:700; color:#d97706;");
    cardLay->addWidget(headerLbl);

    auto makeRow = [&](const QString &label, const QString &value) {
      auto *row = new QWidget(card);
      auto *rowLay = new QHBoxLayout(row);
      rowLay->setContentsMargins(0, 0, 0, 0);
      rowLay->setSpacing(8);
      auto *lbl = new QLabel(label, row);
      lbl->setFixedWidth(120);
      lbl->setStyleSheet("color:#64748b; font-size:12px;");
      auto *val = new QLabel(value, row);
      val->setStyleSheet(
          "color:#e2e8f0; font-size:12px;"
          "font-family:'JetBrains Mono','Courier New',monospace;");
      val->setTextInteractionFlags(Qt::TextSelectableByMouse);
      rowLay->addWidget(lbl);
      rowLay->addWidget(val, 1);
      cardLay->addWidget(row);
    };

    makeRow("Controller ID:", ctrlId);
    makeRow("From IP:", ip.isEmpty() ? "unknown" : ip);

    // Format timestamp
    QString timeStr = ts;
    if (!ts.isEmpty()) {
      const QDateTime dt = QDateTime::fromString(ts, Qt::ISODate);
      if (dt.isValid())
        timeStr = dt.toLocalTime().toString("hh:mm:ss");
    }
    makeRow("Time:", timeStr.isEmpty()
                         ? QDateTime::currentDateTime().toString("hh:mm:ss")
                         : timeStr);

    // Status label (updated on accept/reject)
    auto *statusLbl = new QLabel("Pending", card);
    statusLbl->setStyleSheet("color:#d97706; font-size:12px; font-weight:600;");
    cardLay->addWidget(statusLbl);

    // Buttons
    auto *btnRow = new QWidget(card);
    auto *btnLay = new QHBoxLayout(btnRow);
    btnLay->setContentsMargins(0, 4, 0, 0);
    btnLay->setSpacing(12);

    auto *acceptBtn = new QPushButton("✓  Accept", card);
    acceptBtn->setFixedHeight(36);
    acceptBtn->setStyleSheet(
        "QPushButton {"
        "  background:#ecfdf3; border:1px solid #86efac;"
        "  border-radius:6px; color:#22c55e;"
        "  font-weight:600; font-size:13px; padding:0 18px;"
        "}"
        "QPushButton:hover { background:#dcfce7; }"
        "QPushButton:disabled { background:#0f1623; border-color:#1e2d45;"
        "  color:#7b8fa3; }");

    auto *rejectBtn = new QPushButton("✗  Reject", card);
    rejectBtn->setFixedHeight(36);
    rejectBtn->setStyleSheet(
        "QPushButton {"
        "  background:#fff5f5; border:1px solid #fecaca;"
        "  border-radius:6px; color:#ef4444;"
        "  font-weight:600; font-size:13px; padding:0 18px;"
        "}"
        "QPushButton:hover { background:#fee2e2; }"
        "QPushButton:disabled { background:#0f1623; border-color:#1e2d45;"
        "  color:#7b8fa3; }");

    btnLay->addWidget(acceptBtn);
    btnLay->addWidget(rejectBtn);
    btnLay->addStretch();
    cardLay->addWidget(btnRow);

    // Accept
    connect(acceptBtn, &QPushButton::clicked, this,
            [this, ctrlId, card, statusLbl, acceptBtn, rejectBtn]() {
              postTrust(ctrlId, "approve", card, statusLbl, acceptBtn,
                        rejectBtn);
            });

    // Reject
    connect(rejectBtn, &QPushButton::clicked, this,
            [this, ctrlId, card, statusLbl, acceptBtn, rejectBtn]() {
              postTrust(ctrlId, "deny", card, statusLbl, acceptBtn, rejectBtn);
            });

    // Insert before the stretch at the end
    const int stretchIdx = m_cardsLayout->count() - 1;
    m_cardsLayout->insertWidget(stretchIdx, card);
  }

  void postTrust(const QString &ctrlId, const QString &action, QFrame *card,
                 QLabel *statusLbl, QPushButton *acceptBtn,
                 QPushButton *rejectBtn) {
    acceptBtn->setEnabled(false);
    rejectBtn->setEnabled(false);
    statusLbl->setText("Sending…");

    QJsonObject body;
    body["controller_id"] = ctrlId;
    body["action"] = action;

    QPointer<QFrame> safeCard(card);
    QPointer<QLabel> safeLbl(statusLbl);

    m_api->postJson(
        "/control/trust", body,
        [safeCard, safeLbl, action](QString, QString err) {
          if (!safeCard)
            return;
          const bool ok = err.isEmpty();
          if (action == "approve") {
            safeCard->setStyleSheet(
                "QFrame { background:#ecfdf3; border:1px solid #86efac;"
                " border-radius:8px; }");
            if (safeLbl) {
              safeLbl->setText(ok ? "✓  Connected" : "⚠ Error: " + err);
              safeLbl->setStyleSheet(
                  "color:#22c55e; font-size:12px; font-weight:600;");
            }
          } else {
            safeCard->setStyleSheet(
                "QFrame { background:#fff5f5; border:1px solid #fecaca;"
                " border-radius:8px; }");
            if (safeLbl) {
              safeLbl->setText(ok ? "✗  Rejected" : "⚠ Error: " + err);
              safeLbl->setStyleSheet(
                  "color:#ef4444; font-size:12px; font-weight:600;");
            }
          }
        });
  }

  tsh::ApiClient *m_api;
  quint64 m_lastSeq = 0;
  QSet<QString> m_seenIds;
  QVBoxLayout *m_cardsLayout = nullptr;
  QLabel *m_emptyLbl = nullptr;
  QTimer *m_pollTimer = nullptr;
};
