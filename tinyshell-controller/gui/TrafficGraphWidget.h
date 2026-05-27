#pragma once
#include "TshStyle.h"
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QSizePolicy>
#include <QVector>
#include <QWidget>

class TrafficGraphWidget : public QWidget {
  Q_OBJECT
public:
  explicit TrafficGraphWidget(QWidget *parent = nullptr) : QWidget(parent) {
    setMinimumHeight(180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }

  void setTitle(const QString &title) {
    m_title = title;
    update();
  }

  void setThresholds(double low, double high) {
    m_lowThreshold = low;
    m_highThreshold = high;
    update();
  }

  void addSample(double value, const QString &label = {}) {
    if (value < 0.0)
      value = 0.0;
    m_samples.push_back(value);
    while (m_samples.size() > m_maxSamples)
      m_samples.pop_front();
    m_valueLabel = label.isEmpty() ? formatRate(value) : label;
    update();
  }

  static QString formatRate(double bytesPerSecond) {
    if (bytesPerSecond >= 1024.0 * 1024.0)
      return QStringLiteral("%1 MB/s").arg(bytesPerSecond / (1024.0 * 1024.0), 0,
                                           'f', 2);
    if (bytesPerSecond >= 1024.0)
      return QStringLiteral("%1 KB/s").arg(bytesPerSecond / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 B/s").arg(bytesPerSecond, 0, 'f', 0);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const QRectF outer = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(TshStyle::BORDER, 1));
    p.setBrush(TshStyle::BG_BASE);
    p.drawRoundedRect(outer, 10, 10);

    QFont titleFont = font();
    titleFont.setPointSize(9);
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(TshStyle::TEXT_SECONDARY);
    p.drawText(outer.adjusted(14, 10, -14, -10), Qt::AlignTop | Qt::AlignLeft,
               m_title);

    QFont valueFont = font();
    valueFont.setPointSize(9);
    valueFont.setFamily(QStringLiteral("JetBrains Mono"));
    p.setFont(valueFont);
    p.setPen(TshStyle::TEXT_MUTED);
    p.drawText(outer.adjusted(14, 10, -14, -10), Qt::AlignTop | Qt::AlignRight,
               m_valueLabel.isEmpty() ? QStringLiteral("0 B/s") : m_valueLabel);

    const bool compact = outer.height() < 130.0;
    const qreal graphTopPadding = compact ? 30.0 : 38.0;
    const qreal graphBottomPadding = compact ? 12.0 : 26.0;
    const QRectF graph = outer.adjusted(14, graphTopPadding, -14, -graphBottomPadding);
    if (graph.width() <= 4.0 || graph.height() <= 4.0)
      return;
    p.setPen(QPen(TshStyle::BORDER, 1));
    for (int i = 1; i < 4; ++i) {
      const double y = graph.top() + graph.height() * i / 4.0;
      p.drawLine(QPointF(graph.left(), y), QPointF(graph.right(), y));
    }
    for (int i = 1; i < 6; ++i) {
      const double x = graph.left() + graph.width() * i / 6.0;
      p.drawLine(QPointF(x, graph.top()), QPointF(x, graph.bottom()));
    }

    if (!compact) {
      QFont axisFont = font();
      axisFont.setPointSize(9);
      axisFont.setFamily(QStringLiteral("JetBrains Mono"));
      p.setFont(axisFont);
      p.setPen(TshStyle::TEXT_MUTED);
      p.drawText(QRectF(graph.left(), graph.bottom() + 6, graph.width(), 14),
                 Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("now - 2m"));
      p.drawText(QRectF(graph.left(), graph.bottom() + 6, graph.width(), 14),
                 Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("live"));
    }

    bool hasTrafficData = false;
    for (double sample : m_samples) {
      if (sample > 0.0) {
        hasTrafficData = true;
        break;
      }
    }
    if (m_samples.size() < 2 || !hasTrafficData) {
      p.setPen(TshStyle::TEXT_MUTED);
      p.drawText(graph, Qt::AlignCenter, QStringLiteral("No traffic data yet"));
      return;
    }

    double maxValue = m_highThreshold;
    for (double sample : m_samples)
      maxValue = qMax(maxValue, sample);
    if (maxValue <= 0.0)
      maxValue = 1.0;

    QVector<QPointF> points;
    points.reserve(m_samples.size());
    for (int i = 0; i < m_samples.size(); ++i) {
      const double x = graph.left() +
                       (graph.width() * i) / qMax(1, m_maxSamples - 1);
      const double normalized = qBound(0.0, m_samples[i] / maxValue, 1.0);
      const double y = graph.bottom() - normalized * graph.height();
      points.push_back(QPointF(x, y));
    }

    QPainterPath line;
    line.moveTo(points.first());
    for (int i = 1; i < points.size(); ++i) {
      const QPointF p0 = points[i - 1];
      const QPointF p1 = points[i];
      const double midX = (p0.x() + p1.x()) / 2.0;
      line.cubicTo(QPointF(midX, p0.y()), QPointF(midX, p1.y()), p1);
    }

    QPainterPath fill = line;
    fill.lineTo(points.last().x(), graph.bottom());
    fill.lineTo(points.first().x(), graph.bottom());
    fill.closeSubpath();

    QColor fillTop = TshStyle::ACCENT;
    fillTop.setAlpha(0x33);
    QColor fillBottom = TshStyle::ACCENT;
    fillBottom.setAlpha(0);
    QLinearGradient gradient(0, graph.top(), 0, graph.bottom());
    gradient.setColorAt(0.0, fillTop);
    gradient.setColorAt(1.0, fillBottom);
    p.fillPath(fill, gradient);

    p.setPen(QPen(currentColor(), 1.5, Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    p.drawPath(line);
  }

private:
  QColor currentColor() const {
    return TshStyle::ACCENT;
  }

  QString m_title = QStringLiteral("Network Activity");
  QString m_valueLabel;
  QVector<double> m_samples;
  int m_maxSamples = 60;
  double m_lowThreshold = 32.0 * 1024.0;
  double m_highThreshold = 512.0 * 1024.0;
};
