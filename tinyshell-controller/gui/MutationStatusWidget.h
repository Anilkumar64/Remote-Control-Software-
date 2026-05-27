#pragma once

#include "ApiClient.h"
#include "TshStyle.h"
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class MutationStatusWidget : public QWidget {
  Q_OBJECT
public:
  explicit MutationStatusWidget(tsh::ApiClient *api, QWidget *parent = nullptr)
      : QWidget(parent), m_api(api) {
    setVisible(false);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(12);

    m_title = new QLabel(QStringLiteral("Mutation shadow run"), this);
    m_title->setStyleSheet(QStringLiteral("font-weight:700; color:%1;")
                               .arg(TshStyle::TEXT_PRIMARY.name()));
    layout->addWidget(m_title);

    m_detail = new QLabel(this);
    m_detail->setWordWrap(true);
    m_detail->setStyleSheet(QStringLiteral("color:%1;")
                                .arg(TshStyle::TEXT_SECONDARY.name()));
    layout->addWidget(m_detail);

    m_delta = new QLabel(QStringLiteral("0.0%"), this);
    m_delta->setStyleSheet(QStringLiteral("font-size:24px; font-weight:700; color:%1;")
                               .arg(TshStyle::ACCENT.name()));
    layout->addWidget(m_delta);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(false);
    layout->addWidget(m_progress);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    m_promote = new QPushButton(QStringLiteral("Promote"), this);
    m_rollback = new QPushButton(QStringLiteral("Rollback"), this);
    m_promote->setProperty("role", QStringLiteral("primary"));
    m_rollback->setProperty("role", QStringLiteral("danger"));
    m_promote->setEnabled(false);
    m_rollback->setEnabled(false);
    m_promote->setToolTip(
        QStringLiteral("Promotion is disabled until the mutation action API is available."));
    m_rollback->setToolTip(
        QStringLiteral("Rollback is disabled until the mutation action API is available."));
    buttons->addWidget(m_promote);
    buttons->addWidget(m_rollback);
    layout->addLayout(buttons);
    layout->addStretch();

    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &MutationStatusWidget::refresh);
    timer->start(3000);
  }

signals:
  void activeChanged(bool active);

public slots:
  void refresh() {
    if (!m_api)
      return;
    m_api->getText(QStringLiteral("/control/mutation/status"),
                   [this](QString body, QString err) {
                     if (!err.isEmpty())
                       return;
                     QJsonParseError parseError;
                     const QJsonDocument doc =
                         QJsonDocument::fromJson(body.toUtf8(), &parseError);
                     if (parseError.error != QJsonParseError::NoError ||
                         !doc.isObject())
                       return;
                     updateFromJson(doc.object());
                   });
  }

private:
  void updateFromJson(const QJsonObject &obj) {
    const QString state = obj.value(QStringLiteral("state")).toString();
    const bool active = state == QStringLiteral("shadow_running");
    if (isVisible() != active) {
      setVisible(active);
      emit activeChanged(active);
    }
    if (!active)
      return;
    const QString mutationId =
        obj.value(QStringLiteral("current_mutation_id")).toString();
    const QString ruleId = obj.value(QStringLiteral("rule_id")).toString();
    const QString action = obj.value(QStringLiteral("action")).toString();
    const int elapsed = obj.value(QStringLiteral("elapsed_seconds")).toInt();
    const int window = qMax(1, obj.value(QStringLiteral("window_seconds")).toInt(60));
    const double delta = obj.value(QStringLiteral("perf_delta_pct")).toDouble();
    m_detail->setText(QStringLiteral("%1  ·  %2  ·  %3")
                          .arg(mutationId, ruleId, action));
    m_delta->setText(QStringLiteral("%1%").arg(delta, 0, 'f', 1));
    m_progress->setValue(qBound(0, (elapsed * 100) / window, 100));
  }

  tsh::ApiClient *m_api = nullptr;
  QLabel *m_title = nullptr;
  QLabel *m_detail = nullptr;
  QLabel *m_delta = nullptr;
  QProgressBar *m_progress = nullptr;
  QPushButton *m_promote = nullptr;
  QPushButton *m_rollback = nullptr;
};
