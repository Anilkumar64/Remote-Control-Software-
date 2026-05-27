#pragma once
#include "TshStyle.h"
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QRegularExpression>
#include <QSizePolicy>
#include <QtMath>
#include <QVariantAnimation>
#include <QVBoxLayout>

class MetricCard : public QFrame {
  Q_OBJECT
public:
  explicit MetricCard(const QString &title, const QColor &accent,
                      QWidget *parent = nullptr)
      : QFrame(parent), m_accentColor(accent) {
    setObjectName(QStringLiteral("MetricCard"));
    setFixedHeight(128);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setStyleSheet(QStringLiteral(
        "QFrame#MetricCard { background:%1; border:1px solid %2; "
        "border-radius:12px; }")
                      .arg(TshStyle::BG_CARD.name(), TshStyle::BORDER.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 14, 20, 12);
    root->setSpacing(4);

    m_valueLbl = new QLabel(QStringLiteral("0"), this);
    m_valueLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_valueLbl->setMinimumHeight(38);
    m_valueLbl->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:30px; font-weight:800; color:%1; "
        "font-family:'JetBrains Mono','Fira Code','Cascadia Code','Consolas',monospace;")
                                  .arg(TshStyle::TEXT_PRIMARY.name()));

    m_titleLbl = new QLabel(title.toUpper(), this);
    m_titleLbl->setMinimumHeight(16);
    m_titleLbl->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:10px; font-weight:700; letter-spacing:1.5px; color:%1; "
        "text-transform:uppercase;")
                                  .arg(TshStyle::TEXT_SECONDARY.name()));

    m_subLbl = new QLabel(this);
    m_subLbl->setMinimumHeight(16);
    m_subLbl->setStyleSheet(QStringLiteral("background:transparent; font-size:11px; color:%1;")
                                .arg(TshStyle::TEXT_MUTED.name()));

    m_trendLbl = new QLabel(this);
    m_trendLbl->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:11px; font-weight:700; color:%1;")
                                  .arg(accentColor().name()));
    m_trendLbl->hide();

    root->addWidget(m_valueLbl);
    root->addWidget(m_titleLbl);
    root->addWidget(m_subLbl);
    root->addWidget(m_trendLbl);
  }

  void setValue(const QString &value) {
    const auto newNumber = parseNumber(value);
    const auto oldNumber = parseNumber(m_valueLbl->text());
    if (newNumber.ok && oldNumber.ok && !value.contains(QRegularExpression("[A-Za-z]"))) {
      animateNumber(oldNumber.value, newNumber.value, value);
    } else {
      updateTrend(value);
      m_valueLbl->setText(value);
    }
  }

  void setSub(const QString &sub) {
    m_subLbl->setText(sub);
    m_subLbl->setVisible(!sub.isEmpty());
  }

  void setIcon(const QString &icon) { m_icon = icon; }

  void pulse() {
    auto *flash = new QVariantAnimation(this);
    flash->setDuration(400);
    flash->setStartValue(1.0);
    flash->setEndValue(0.0);
    flash->setEasingCurve(QEasingCurve::OutCubic);
    connect(flash, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      const int alpha = 0x20 + static_cast<int>(0x35 * v.toDouble());
      QColor border = accentColor();
      border.setAlpha(alpha);
      setStyleSheet(QStringLiteral(
          "QFrame#MetricCard { background:%1; border:1px solid %2; "
          "border-radius:12px; }")
                        .arg(TshStyle::BG_CARD.name(),
                             border.name(QColor::HexArgb)));
    });
    connect(flash, &QVariantAnimation::finished, this, [this, flash] {
      setStyleSheet(QStringLiteral(
          "QFrame#MetricCard { background:%1; border:1px solid %2; "
          "border-radius:12px; }")
                        .arg(TshStyle::BG_CARD.name(), TshStyle::BORDER.name()));
      flash->deleteLater();
    });
    flash->start();
  }

protected:
  void paintEvent(QPaintEvent *event) override {
    QFrame::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(accentColor());
    painter.drawRect(QRectF(1, 1, width() - 2, 2));
  }

private:
  struct NumberParse {
    bool ok = false;
    double value = 0.0;
  };

  static NumberParse parseNumber(const QString &text) {
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    return {ok, value};
  }

  void animateNumber(double from, double to, const QString &finalText) {
    updateTrend(finalText);
    auto *animation = new QVariantAnimation(this);
    animation->setDuration(400);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(from);
    animation->setEndValue(to);
    const bool integral = qAbs(to - qRound64(to)) < 0.001;
    connect(animation, &QVariantAnimation::valueChanged, this,
            [this, integral](const QVariant &value) {
              const double current = value.toDouble();
              m_valueLbl->setText(integral ? QString::number(qRound64(current))
                                           : QString::number(current, 'f', 1));
            });
    connect(animation, &QVariantAnimation::finished, this,
            [this, animation, finalText] {
              m_valueLbl->setText(finalText);
              animation->deleteLater();
            });
    animation->start();
  }

  void updateTrend(const QString &nextText) {
    const auto oldNumber = parseNumber(m_valueLbl->text());
    const auto newNumber = parseNumber(nextText);
    if (!oldNumber.ok || !newNumber.ok || qFuzzyCompare(oldNumber.value, newNumber.value)) {
      m_trendLbl->hide();
      return;
    }
    const bool up = newNumber.value > oldNumber.value;
    m_trendLbl->setText(up ? QStringLiteral("↑") : QStringLiteral("↓"));
    m_trendLbl->setStyleSheet(QStringLiteral(
        "background:transparent; font-size:11px; font-weight:700; color:%1;")
                                  .arg(up ? TshStyle::SUCCESS.name()
                                          : TshStyle::DANGER.name()));
    m_trendLbl->show();
  }

  QColor accentColor() const {
    return m_accentColor.isValid() ? m_accentColor : TshStyle::ACCENT;
  }

  QLabel *m_valueLbl = nullptr;
  QLabel *m_titleLbl = nullptr;
  QLabel *m_subLbl = nullptr;
  QLabel *m_trendLbl = nullptr;
  QColor m_accentColor = TshStyle::ACCENT;
  QString m_icon;
};
