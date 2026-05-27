#pragma once
#include <QPainter>
#include <QPainterPath>
#include <QSizePolicy>
#include <QTimer>
#include <QVector>
#include <QWidget>

class TrafficGraphWidget : public QWidget {
  Q_OBJECT
public:
  explicit TrafficGraphWidget(QWidget *parent = nullptr) : QWidget(parent) {
    setMinimumHeight(76);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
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
    if (value < 0)
      value = 0;
    m_samples.push_back(value);
    while (m_samples.size() > m_maxSamples)
      m_samples.pop_front();
    if (!label.isEmpty())
      m_valueLabel = label;
    else
      m_valueLabel = formatRate(value);
    update();
  }

  static QString formatRate(double bytesPerSecond) {
    if (bytesPerSecond >= 1024.0 * 1024.0)
      return QString("%1 MB/s").arg(bytesPerSecond / (1024.0 * 1024.0), 0,
                                    'f', 2);
    if (bytesPerSecond >= 1024.0)
      return QString("%1 KB/s").arg(bytesPerSecond / 1024.0, 0, 'f', 1);
    return QString("%1 B/s").arg(bytesPerSecond, 0, 'f', 0);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = rect().adjusted(1, 1, -1, -1);

    const QColor accent = currentColor();
    p.setPen(QPen(QColor("#1e2d45"), 1));
    p.setBrush(QColor("#0f1623"));
    p.drawRoundedRect(r, 8, 8);

    p.setPen(QColor("#64748b"));
    QFont small = font();
    small.setPointSize(8);
    small.setBold(true);
    p.setFont(small);
    p.drawText(r.adjusted(10, 6, -10, -6), Qt::AlignTop | Qt::AlignLeft,
               m_title);

    p.setPen(accent);
    QFont valueFont = font();
    valueFont.setPointSize(10);
    valueFont.setBold(true);
    p.setFont(valueFont);
    p.drawText(r.adjusted(10, 6, -10, -6), Qt::AlignTop | Qt::AlignRight,
               m_valueLabel.isEmpty() ? "0 B/s" : m_valueLabel);

    const QRectF graph = r.adjusted(10, 28, -10, -10);
    p.setPen(QPen(QColor("#1e2d45"), 1));
    for (int i = 1; i < 4; ++i) {
      const double y = graph.top() + graph.height() * i / 4.0;
      p.drawLine(QPointF(graph.left(), y), QPointF(graph.right(), y));
    }

    if (m_samples.size() < 2)
      return;

    double maxValue = m_highThreshold;
    for (double sample : m_samples)
      maxValue = qMax(maxValue, sample);
    if (maxValue <= 0.0)
      maxValue = 1.0;

    QPainterPath fillPath;
    QPainterPath linePath;
    const int n = m_samples.size();
    for (int i = 0; i < n; ++i) {
      const double x = graph.left() + (graph.width() * i) / (m_maxSamples - 1);
      const double normalized = qBound(0.0, m_samples[i] / maxValue, 1.0);
      const double y = graph.bottom() - normalized * graph.height();
      if (i == 0) {
        linePath.moveTo(x, y);
        fillPath.moveTo(x, graph.bottom());
        fillPath.lineTo(x, y);
      } else {
        linePath.lineTo(x, y);
        fillPath.lineTo(x, y);
      }
    }
    fillPath.lineTo(graph.left() + graph.width() * (n - 1) /
                                       (m_maxSamples - 1),
                    graph.bottom());
    fillPath.closeSubpath();

    QColor fill = accent;
    fill.setAlpha(35);
    p.fillPath(fillPath, fill);
    p.setPen(QPen(accent, 2.4));
    p.drawPath(linePath);
  }

private:
  QColor currentColor() const {
    const double value = m_samples.isEmpty() ? 0.0 : m_samples.back();
    if (value >= m_highThreshold)
      return QColor("#ef4444");
    if (value >= m_lowThreshold)
      return QColor("#f59e0b");
    return QColor("#3b82f6");
  }

  QString m_title = "Incoming";
  QString m_valueLabel;
  QVector<double> m_samples;
  int m_maxSamples = 48;
  double m_lowThreshold = 32.0 * 1024.0;
  double m_highThreshold = 512.0 * 1024.0;
};
