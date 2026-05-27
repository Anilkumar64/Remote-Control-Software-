#pragma once
#include "TshStyle.h"
#include <QFrame>
#include <QGridLayout>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QList>
#include <QMap>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QWidget>

class SystemInfoWidget : public QWidget {
  Q_OBJECT
public:
  explicit SystemInfoWidget(QWidget *parent = nullptr) : QWidget(parent) {
    buildUi();
  }

public slots:
  void updateFromJson(const QJsonObject &agent) {
    m_agent = agent;
    const QString installedAt = value(QStringLiteral("installed_at"));
    const bool hasRuntimeInfo =
        firstValue({QStringLiteral("hostname"), QStringLiteral("os"),
                    QStringLiteral("service_status"),
                    QStringLiteral("last_seen")}) != QStringLiteral("-");
    if ((installedAt.isEmpty() || installedAt == QStringLiteral("-")) &&
        !hasRuntimeInfo) {
      m_stack->setCurrentWidget(m_placeholderPage);
      return;
    }

    setValue(QStringLiteral("agent_id"), value(QStringLiteral("agent_id")));
    setValue(QStringLiteral("nickname"),
             firstValue({QStringLiteral("nickname"), QStringLiteral("agent_name")}));
    setValue(QStringLiteral("version"), value(QStringLiteral("version")));
    setValue(QStringLiteral("hostname"), value(QStringLiteral("hostname")));
    setValue(QStringLiteral("ip_address"),
             firstValue({QStringLiteral("ip_address"), QStringLiteral("ip")}));
    setValue(QStringLiteral("public_ip"), value(QStringLiteral("public_ip")));
    setValue(QStringLiteral("public_tcp_port"),
             value(QStringLiteral("public_tcp_port")));
    setValue(QStringLiteral("public_udp_port"),
             value(QStringLiteral("public_udp_port")));
    setValue(QStringLiteral("os"), value(QStringLiteral("os")));
    setValue(QStringLiteral("arch"), value(QStringLiteral("arch")));
    setValue(QStringLiteral("kernel"), value(QStringLiteral("kernel")));
    setValue(QStringLiteral("cpu_cores"), value(QStringLiteral("cpu_cores")));
    setValue(QStringLiteral("ram_mb"), value(QStringLiteral("ram_mb")));
    setValue(QStringLiteral("disk_gb"), value(QStringLiteral("disk_gb")));
    setValue(QStringLiteral("timezone"), value(QStringLiteral("timezone")));
    setValue(QStringLiteral("installed_at"), installedAt);
    setValue(QStringLiteral("created_at"), value(QStringLiteral("created_at")));
    setValue(QStringLiteral("service_status"), value(QStringLiteral("service_status")));
    setValue(QStringLiteral("security_state"), value(QStringLiteral("security_state")));
    styleStatusPill(m_values.value(QStringLiteral("service_status")),
                    value(QStringLiteral("service_status")));
    styleStatusPill(m_values.value(QStringLiteral("security_state")),
                    value(QStringLiteral("security_state")));
    m_stack->setCurrentWidget(m_infoPage);
  }

private:
  void buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_stack = new QStackedLayout;
    root->addLayout(m_stack);

    m_placeholderPage = new QWidget(this);
    auto *placeholderLayout = new QVBoxLayout(m_placeholderPage);
    placeholderLayout->setContentsMargins(24, 24, 24, 24);
    placeholderLayout->addStretch();
    auto *placeholder = new QLabel(
        QStringLiteral("⟳  Waiting for agent to install…\n"
                       "   This panel will populate automatically once\n"
                       "   the agent is running on the target machine."),
        m_placeholderPage);
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setStyleSheet(QStringLiteral(
        "font-size:13px; color:%1; line-height:1.5;")
                                   .arg(TshStyle::TEXT_MUTED.name()));
    placeholderLayout->addWidget(placeholder);
    placeholderLayout->addStretch();

    m_infoPage = new QWidget(this);
    auto *infoLayout = new QVBoxLayout(m_infoPage);
    infoLayout->setContentsMargins(18, 18, 18, 18);
    infoLayout->setSpacing(14);
    addSection(infoLayout, QStringLiteral("Identity"),
               {{QStringLiteral("Agent ID"), QStringLiteral("agent_id")},
                {QStringLiteral("Nickname"), QStringLiteral("nickname")},
                {QStringLiteral("Version"), QStringLiteral("version")}});
    addSeparator(infoLayout);
    addSection(infoLayout, QStringLiteral("Network"),
               {{QStringLiteral("Hostname"), QStringLiteral("hostname")},
                {QStringLiteral("IP Address"), QStringLiteral("ip_address")},
                {QStringLiteral("Public IP"), QStringLiteral("public_ip")},
                {QStringLiteral("Public TCP Port"),
                 QStringLiteral("public_tcp_port")},
                {QStringLiteral("Public UDP Port"),
                 QStringLiteral("public_udp_port")}});
    addSeparator(infoLayout);
    addSection(infoLayout, QStringLiteral("System"),
               {{QStringLiteral("OS"), QStringLiteral("os")},
                {QStringLiteral("Architecture"), QStringLiteral("arch")},
                {QStringLiteral("Kernel"), QStringLiteral("kernel")},
                {QStringLiteral("CPU Cores"), QStringLiteral("cpu_cores")},
                {QStringLiteral("RAM"), QStringLiteral("ram_mb")},
                {QStringLiteral("Disk"), QStringLiteral("disk_gb")},
                {QStringLiteral("Timezone"), QStringLiteral("timezone")}});
    addSeparator(infoLayout);
    addSection(infoLayout, QStringLiteral("Timestamps"),
               {{QStringLiteral("Installed At"), QStringLiteral("installed_at")},
                {QStringLiteral("Created At"), QStringLiteral("created_at")}});
    addSeparator(infoLayout);
    addSection(infoLayout, QStringLiteral("Status"),
               {{QStringLiteral("Service Status"), QStringLiteral("service_status")},
                {QStringLiteral("Security State"), QStringLiteral("security_state")}});
    infoLayout->addStretch();

    m_stack->addWidget(m_placeholderPage);
    m_stack->addWidget(m_infoPage);
    m_stack->setCurrentWidget(m_placeholderPage);
  }

  void addSection(QVBoxLayout *layout, const QString &title,
                  const QList<QPair<QString, QString>> &rows) {
    auto *sectionTitle = new QLabel(title.toUpper(), m_infoPage);
    sectionTitle->setStyleSheet(QStringLiteral(
        "font-size:10px; font-weight:700; letter-spacing:1.2px; color:%1;")
                                    .arg(TshStyle::TEXT_SECONDARY.name()));
    layout->addWidget(sectionTitle);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(18);
    grid->setVerticalSpacing(9);
    int row = 0;
    for (const auto &entry : rows) {
      auto *label = new QLabel(entry.first.toUpper(), m_infoPage);
      label->setStyleSheet(QStringLiteral(
          "font-size:10px; font-weight:700; color:%1; letter-spacing:1px;")
                               .arg(TshStyle::TEXT_SECONDARY.name()));
      auto *valueLabel = new QLabel(QStringLiteral("-"), m_infoPage);
      valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
      valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      valueLabel->setStyleSheet(valueStyle());
      grid->addWidget(label, row, 0);
      grid->addWidget(valueLabel, row, 1);
      m_values.insert(entry.second, valueLabel);
      ++row;
    }
    layout->addLayout(grid);
  }

  void addSeparator(QVBoxLayout *layout) {
    auto *line = new QFrame(m_infoPage);
    line->setFrameShape(QFrame::HLine);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("border:none; border-top:1px solid %1;")
                            .arg(TshStyle::BORDER.name()));
    layout->addWidget(line);
  }

  QString value(const QString &key) const {
    const QJsonValue v = m_agent.value(key);
    if (v.isDouble())
      return QString::number(v.toDouble(), 'f', v.toDouble() == int(v.toDouble()) ? 0 : 1);
    const QString text = v.toString();
    return text.isEmpty() ? QStringLiteral("-") : text;
  }

  QString firstValue(const QList<QString> &keys) const {
    for (const QString &key : keys) {
      const QString text = value(key);
      if (text != QStringLiteral("-"))
        return text;
    }
    return QStringLiteral("-");
  }

  void setValue(const QString &key, QString text) {
    if (key == QStringLiteral("ram_mb") && text != QStringLiteral("-"))
      text += QStringLiteral(" MB");
    if (key == QStringLiteral("disk_gb") && text != QStringLiteral("-"))
      text += QStringLiteral(" GB");
    if (auto *label = m_values.value(key, nullptr))
      label->setText(text);
  }

  static QString valueStyle() {
    return QStringLiteral(
        "font-size:12px; color:%1; font-family:'JetBrains Mono','Fira Code','Consolas',monospace;")
        .arg(TshStyle::TEXT_PRIMARY.name());
  }

  static void styleStatusPill(QLabel *label, const QString &status) {
    if (!label)
      return;
    QColor color = TshStyle::DANGER;
    if (status == QStringLiteral("running") || status == QStringLiteral("enrolled") ||
        status == QStringLiteral("approved"))
      color = TshStyle::SUCCESS;
    else if (status == QStringLiteral("pending_install") ||
             status == QStringLiteral("installing"))
      color = TshStyle::WARNING;
    label->setStyleSheet(QStringLiteral(
        "font-size:11px; font-weight:700; color:%1; background:%2; "
        "border:1px solid %3; border-radius:10px; padding:3px 8px; "
        "font-family:'JetBrains Mono','Fira Code','Consolas',monospace;")
                             .arg(color.name(), QColor(color.red(), color.green(),
                                                       color.blue(), 24).name(QColor::HexArgb),
                                  QColor(color.red(), color.green(), color.blue(), 90)
                                      .name(QColor::HexArgb)));
  }

  QJsonObject m_agent;
  QStackedLayout *m_stack = nullptr;
  QWidget *m_placeholderPage = nullptr;
  QWidget *m_infoPage = nullptr;
  QMap<QString, QLabel *> m_values;
};
