#include "gui/plot_widget.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QContextMenuEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSvgGenerator>
#include <QTextStream>
#include <QToolTip>

namespace neqsim::gui {

namespace {

// Exported figures are drawn on a 640 x 400 canvas of logical pixels and
// scaled to the output, so text keeps its size relative to the figure.
constexpr double kExportWidth = 640.0;
constexpr double kExportHeight = 400.0;
constexpr int kFontPixels = 12;

// Axis range and the transform from data to screen for one axis.
struct Axis {
  double minimum = 0.0;
  double maximum = 1.0;
  bool logarithmic = false;

  double Transform(double value) const {
    return logarithmic ? std::log10(value) : value;
  }
  bool Accepts(double value) const {
    return std::isfinite(value) && (!logarithmic || value > 0.0);
  }
};

// Where everything goes for one rendering of a plot.
struct Layout {
  QRectF frame;  // The plotting area inside the axes.
  Axis x_axis;
  Axis y_axis;
  bool bars = false;
  int bar_series = 0;

  double ScreenX(double value) const {
    const double low = x_axis.Transform(x_axis.minimum);
    const double high = x_axis.Transform(x_axis.maximum);
    return frame.left() +
           (x_axis.Transform(value) - low) / (high - low) * frame.width();
  }
  double ScreenY(double value) const {
    const double low = y_axis.Transform(y_axis.minimum);
    const double high = y_axis.Transform(y_axis.maximum);
    return frame.bottom() -
           (y_axis.Transform(value) - low) / (high - low) * frame.height();
  }
};

// 1, 2 or 5 times a power of ten, near `rough`.
double NiceStep(double rough) {
  const double power = std::pow(10.0, std::floor(std::log10(rough)));
  const double fraction = rough / power;
  if (fraction < 1.5) return power;
  if (fraction < 3.5) return 2.0 * power;
  if (fraction < 7.5) return 5.0 * power;
  return 10.0 * power;
}

std::vector<double> Ticks(const Axis& axis) {
  std::vector<double> ticks;
  if (axis.logarithmic) {
    const int first = static_cast<int>(std::ceil(std::log10(axis.minimum) - 1e-9));
    const int last = static_cast<int>(std::floor(std::log10(axis.maximum) + 1e-9));
    const int stride = std::max(1, (last - first + 1) / 8);
    for (int power = first; power <= last; power += stride) {
      ticks.push_back(std::pow(10.0, power));
    }
    return ticks;
  }
  const double step = NiceStep((axis.maximum - axis.minimum) / 5.0);
  for (double tick = std::ceil(axis.minimum / step - 1e-9) * step;
       tick <= axis.maximum + step * 1e-9; tick += step) {
    ticks.push_back(std::abs(tick) < step * 1e-9 ? 0.0 : tick);
  }
  return ticks;
}

QString TickLabel(double value, const Axis& axis) {
  if (axis.logarithmic) {
    const int power = static_cast<int>(std::lround(std::log10(value)));
    if (power >= -2 && power <= 3) return QString::number(value, 'g', 6);
    return QStringLiteral("1e%1").arg(power);
  }
  return QString::number(value, 'g', 6);
}

// Widens a degenerate or empty range so it can be drawn.
void Settle(Axis* axis, bool any) {
  if (!any) {
    axis->minimum = axis->logarithmic ? 0.1 : 0.0;
    axis->maximum = axis->logarithmic ? 10.0 : 1.0;
    return;
  }
  if (axis->logarithmic) {
    if (axis->maximum <= axis->minimum * 1.0000001) {
      axis->minimum /= 10.0;
      axis->maximum *= 10.0;
    } else {
      axis->minimum = std::pow(10.0, std::floor(std::log10(axis->minimum)));
      axis->maximum = std::pow(10.0, std::ceil(std::log10(axis->maximum)));
    }
    return;
  }
  if (axis->maximum - axis->minimum <
      1e-12 * std::max(1.0, std::abs(axis->maximum))) {
    // A single value: a range around it (around 0, a unit range).
    const double pad = axis->maximum == 0.0 ? 1.0 : std::abs(axis->maximum) * 0.1;
    axis->minimum -= pad;
    axis->maximum += pad;
    if (axis->minimum == axis->maximum) axis->maximum += 1.0;
    return;
  }
  const double pad = (axis->maximum - axis->minimum) * 0.05;
  axis->minimum -= pad;
  axis->maximum += pad;
}

// Points of all series that cannot be drawn on these axes.
int CountUndrawable(const PlotData& data, const Axis& x_axis,
                    const Axis& y_axis) {
  int count = 0;
  for (const PlotSeries& series : data.series) {
    const std::size_t size = std::min(series.x.size(), series.y.size());
    for (std::size_t i = 0; i < size; ++i) {
      if (!x_axis.Accepts(series.x[i]) || !y_axis.Accepts(series.y[i])) {
        ++count;
      }
    }
  }
  return count;
}

QFont PlotFont() {
  QFont font;
  font.setPixelSize(kFontPixels);
  return font;
}

// Series shown in the legend; empty for no legend.
std::vector<std::size_t> LegendSeries(const PlotData& data) {
  std::vector<std::size_t> named;
  for (std::size_t s = 0; s < data.series.size(); ++s) {
    if (!data.series[s].name.isEmpty()) named.push_back(s);
  }
  const bool shown = named.size() > 1 ||
                     (named.size() == 1 && data.series.size() == 1 && !data.y_label.isEmpty() &&
                      data.series[0].name != data.y_label);
  return shown ? named : std::vector<std::size_t>{};
}

double LegendWidth(const PlotData& data) {
  const QFontMetricsF metrics(PlotFont());
  double width = 0.0;
  for (std::size_t s : LegendSeries(data)) {
    width = std::max(width, metrics.horizontalAdvance(data.series[s].name));
  }
  return width + 32;
}

// Height of the strip under the plot for a legend too wide to sit inside
// it without hiding the data; 0 when it fits inside.
double LegendBelowHeight(const PlotData& data, const QRectF& area) {
  const std::size_t entries = LegendSeries(data).size();
  if (entries == 0) return 0.0;
  const double frame_width = area.width() - 72.0 - 18.0;
  return LegendWidth(data) > 0.55 * frame_width ? 18.0 * static_cast<double>(entries) + 4.0 : 0.0;
}

Layout ComputeLayout(const PlotData& data, const QRectF& area) {
  Layout layout;
  layout.x_axis.logarithmic = data.logarithmic_x;
  layout.y_axis.logarithmic = data.logarithmic_y;
  for (const PlotSeries& series : data.series) {
    if (series.style == PlotSeries::Style::kBars) {
      layout.bars = true;
      ++layout.bar_series;
    }
  }

  bool any_x = false;
  bool any_y = false;
  double x_low = std::numeric_limits<double>::infinity();
  double x_high = -x_low;
  double y_low = x_low;
  double y_high = -x_low;
  auto include_y = [&](double value) {
    if (!layout.y_axis.Accepts(value)) return;
    y_low = std::min(y_low, value);
    y_high = std::max(y_high, value);
    any_y = true;
  };
  for (const PlotSeries& series : data.series) {
    const std::size_t size = std::min(series.x.size(), series.y.size());
    for (std::size_t i = 0; i < size; ++i) {
      if (!layout.x_axis.Accepts(series.x[i]) ||
          !layout.y_axis.Accepts(series.y[i])) {
        continue;
      }
      x_low = std::min(x_low, series.x[i]);
      x_high = std::max(x_high, series.x[i]);
      any_x = true;
      include_y(series.y[i]);
      if (i < series.low.size()) include_y(series.low[i]);
      if (i < series.high.size()) include_y(series.high[i]);
    }
  }
  if (layout.bars && !layout.y_axis.logarithmic) include_y(0.0);
  layout.x_axis.minimum = x_low;
  layout.x_axis.maximum = x_high;
  layout.y_axis.minimum = y_low;
  layout.y_axis.maximum = y_high;
  if (layout.bars && !layout.x_axis.logarithmic) {
    if (!any_x) {
      x_low = 0.0;
      x_high = 0.0;
    }
    layout.x_axis.minimum = x_low - 0.6;
    layout.x_axis.maximum = x_high + 0.6;
  } else {
    Settle(&layout.x_axis, any_x);
  }
  if (data.x_minimum < data.x_maximum && !layout.x_axis.logarithmic && !layout.bars) {
    layout.x_axis.minimum = std::min(data.x_minimum, x_low);
    layout.x_axis.maximum = std::max(data.x_maximum, x_high);
  }
  Settle(&layout.y_axis, any_y);
  if (data.y_minimum < data.y_maximum && !layout.y_axis.logarithmic) {
    layout.y_axis.minimum = std::min(data.y_minimum, layout.y_axis.minimum);
    layout.y_axis.maximum = std::max(data.y_maximum, layout.y_axis.maximum);
    if (y_low >= data.y_minimum && y_high <= data.y_maximum) {
      layout.y_axis.minimum = data.y_minimum;
      layout.y_axis.maximum = data.y_maximum;
    }
  }

  const bool rotated_labels = data.category_labels.size() > 8;
  int longest = 0;
  for (const QString& label : data.category_labels) {
    longest = std::max(longest, static_cast<int>(label.size()));
  }
  const double bottom =
      rotated_labels ? 26.0 + 7.5 * std::min(longest, 24) : 44.0;
  const double top = data.title.isEmpty() ? 14.0 : 30.0;
  const double legend = LegendBelowHeight(data, area);
  layout.frame = QRectF(area.left() + 72.0, area.top() + top,
                        std::max(10.0, area.width() - 72.0 - 18.0),
                        std::max(10.0, area.height() - top - bottom - legend));
  return layout;
}

// Bars are never wider than this, however few there are.
constexpr double kWidestBar = 64.0;

double BarWidth(const Layout& layout) {
  const double slot = std::abs(layout.ScreenX(1.0) - layout.ScreenX(0.0));
  return std::min(slot * 0.8, kWidestBar * layout.bar_series) / std::max(1, layout.bar_series);
}

// How many plotted points (and bars) a legend at `box` would cover.
int LegendOverlap(const PlotData& data, const Layout& layout, const QRectF& box) {
  const QRectF covered = box.adjusted(-4, -4, 4, 4);
  int overlap = 0;
  for (const PlotSeries& series : data.series) {
    const std::size_t size = std::min(series.x.size(), series.y.size());
    QPointF previous;
    bool has_previous = false;
    for (std::size_t i = 0; i < size; ++i) {
      if (!layout.x_axis.Accepts(series.x[i]) || !layout.y_axis.Accepts(series.y[i])) {
        has_previous = false;
        continue;
      }
      const QPointF point(layout.ScreenX(series.x[i]), layout.ScreenY(series.y[i]));
      if (series.style == PlotSeries::Style::kBars) {
        const double width = BarWidth(layout);
        const double base = layout.ScreenY(std::max(0.0, layout.y_axis.minimum));
        if (covered.intersects(QRectF(point.x() - width / 2, std::min(point.y(), base), width,
                                      std::abs(base - point.y())))) {
          overlap += 4;
        }
        continue;
      }
      if (covered.contains(point)) overlap += 2;
      // Lines between points count too.
      if (has_previous && series.style != PlotSeries::Style::kPoints) {
        for (int k = 1; k < 8; ++k) {
          if (covered.contains(previous + (point - previous) * (k / 8.0))) ++overlap;
        }
      }
      if (i < series.high.size() && covered.contains(QPointF(point.x(), layout.ScreenY(series.high[i])))) {
        ++overlap;
      }
      previous = point;
      has_previous = true;
    }
  }
  return overlap;
}

QString CsvField(const QString& text) {
  if (!text.contains(',') && !text.contains('"') && !text.contains('\n')) {
    return text;
  }
  QString quoted = text;
  quoted.replace('"', "\"\"");
  return '"' + quoted + '"';
}

QString Exact(double value) {
  if (std::isnan(value)) return QStringLiteral("nan");
  if (std::isinf(value)) return value > 0 ? QStringLiteral("inf")
                                          : QStringLiteral("-inf");
  return QString::number(value, 'g', 17);
}

// Text for LaTeX: escapes special characters and spells out the Unicode
// symbols the application uses.
QString Latex(const QString& text) {
  QString result;
  for (const QChar character : text) {
    switch (character.unicode()) {
      case '\\': result += "\\textbackslash{}"; break;
      case '_': case '%': case '&': case '#': case '$': case '{': case '}':
        result += '\\';
        result += character;
        break;
      case 0x27E8: result += "$\\langle$"; break;
      case 0x27E9: result += "$\\rangle$"; break;
      case 0x03C8: result += "$\\psi$"; break;
      case 0x03C0: result += "$\\pi$"; break;
      case 0x0394: result += "$\\Delta$"; break;
      case 0x2264: result += "$\\leq$"; break;
      case 0x2265: result += "$\\geq$"; break;
      case 0x00B2: result += "$^2$"; break;
      case 0x00B1: result += "$\\pm$"; break;
      case 0x2212: result += "$-$"; break;
      case 0x00B7: result += "$\\cdot$"; break;
      default:
        if (character.unicode() >= 0x2080 && character.unicode() <= 0x2089) {
          result += QStringLiteral("$_%1$").arg(character.unicode() - 0x2080);
        } else {
          result += character;
        }
    }
  }
  return result;
}

}  // namespace

void ExportWidgetPicture(QWidget* widget, const QString& suggested_name) {
  const QString path = QFileDialog::getSaveFileName(
      widget, QStringLiteral("Export image"), suggested_name + QStringLiteral(".png"),
      QStringLiteral("PNG (*.png);;SVG (*.svg);;PDF (*.pdf)"));
  if (path.isEmpty()) return;
  const QString suffix = QFileInfo(path).suffix().toLower();
  const QSize size = widget->size();
  bool written = true;
  if (suffix == QStringLiteral("svg")) {
    QSvgGenerator generator;
    generator.setFileName(path);
    generator.setSize(size);
    generator.setViewBox(QRect(QPoint(0, 0), size));
    QPainter painter(&generator);
    widget->render(&painter);
  } else if (suffix == QStringLiteral("pdf")) {
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QSizeF(size.width() * 0.25, size.height() * 0.25), QPageSize::Millimeter));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setResolution(600);
    QPainter painter(&writer);
    painter.scale(writer.width() / static_cast<double>(size.width()),
                  writer.height() / static_cast<double>(size.height()));
    widget->render(&painter);
  } else {
    constexpr int kScale = 3;
    QImage image(size * kScale, QImage::Format_ARGB32);
    image.setDevicePixelRatio(kScale);
    image.fill(Qt::white);
    QPainter painter(&image);
    widget->render(&painter);
    painter.end();
    written = image.save(path);
  }
  if (!written) QMessageBox::warning(widget, QStringLiteral("Export failed"), QStringLiteral("Cannot write %1").arg(path));
}

QColor PaletteColor(int index) {
  static const QColor kColors[] = {
      QColor(0x00, 0x72, 0xB2), QColor(0xD5, 0x5E, 0x00),
      QColor(0x00, 0x9E, 0x73), QColor(0xCC, 0x79, 0xA7),
      QColor(0xE6, 0x9F, 0x00), QColor(0x56, 0xB4, 0xE9),
      QColor(0x00, 0x00, 0x00), QColor(0xF0, 0xE4, 0x42),
  };
  constexpr int kCount = static_cast<int>(sizeof(kColors) / sizeof(kColors[0]));
  return kColors[((index % kCount) + kCount) % kCount];
}

PlotWidget::PlotWidget(QWidget* parent) : QWidget(parent) {
  setMinimumSize(240, 160);
  setMouseTracking(true);
  setAttribute(Qt::WA_OpaquePaintEvent);
}

void PlotWidget::SetData(PlotData data) {
  data_ = std::move(data);
  update();
}

void PlotWidget::Clear() { SetData(PlotData{}); }

void PlotWidget::Render(const PlotData& data, QPainter& painter,
                        const QRectF& area) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing);
  painter.fillRect(area, Qt::white);
  QFont font = painter.font();
  font.setPixelSize(kFontPixels);
  painter.setFont(font);

  const Layout layout = ComputeLayout(data, area);
  const QRectF& frame = layout.frame;

  if (!data.title.isEmpty()) {
    QFont title_font = font;
    title_font.setBold(true);
    painter.setFont(title_font);
    painter.setPen(Qt::black);
    painter.drawText(QRectF(area.left(), area.top() + 4, area.width(), 22),
                     Qt::AlignCenter, data.title);
    painter.setFont(font);
  }

  // Grid and ticks.
  const QPen grid_pen(QColor(225, 225, 225), 1.0);
  const QPen axis_pen(QColor(60, 60, 60), 1.0);
  if (!(layout.bars && !data.category_labels.empty())) {
    for (double tick : Ticks(layout.x_axis)) {
      const double x = layout.ScreenX(tick);
      if (x < frame.left() - 0.5 || x > frame.right() + 0.5) continue;
      painter.setPen(grid_pen);
      painter.drawLine(QPointF(x, frame.top()), QPointF(x, frame.bottom()));
      painter.setPen(axis_pen);
      painter.drawText(QRectF(x - 40, frame.bottom() + 3, 80, 16),
                       Qt::AlignHCenter | Qt::AlignTop,
                       TickLabel(tick, layout.x_axis));
    }
  }
  for (double tick : Ticks(layout.y_axis)) {
    const double y = layout.ScreenY(tick);
    if (y < frame.top() - 0.5 || y > frame.bottom() + 0.5) continue;
    painter.setPen(grid_pen);
    painter.drawLine(QPointF(frame.left(), y), QPointF(frame.right(), y));
    painter.setPen(axis_pen);
    painter.drawText(QRectF(frame.left() - 70, y - 8, 64, 16),
                     Qt::AlignRight | Qt::AlignVCenter,
                     TickLabel(tick, layout.y_axis));
  }

  // Category labels under bars.
  if (!data.category_labels.empty()) {
    const int count = static_cast<int>(data.category_labels.size());
    const bool rotated = count > 8;
    const double spacing = frame.width() / std::max(1, count);
    const int stride =
        std::max(1, static_cast<int>(std::ceil(14.0 / std::max(1.0, spacing))));
    painter.setPen(axis_pen);
    for (int i = 0; i < count; i += stride) {
      const double x = layout.ScreenX(i);
      if (rotated) {
        painter.save();
        painter.translate(x + 4, frame.bottom() + 4);
        painter.rotate(90);
        painter.drawText(QPointF(0, 0), data.category_labels[static_cast<std::size_t>(i)]);
        painter.restore();
      } else {
        painter.drawText(QRectF(x - spacing / 2, frame.bottom() + 3, spacing, 16),
                         Qt::AlignHCenter | Qt::AlignTop,
                         data.category_labels[static_cast<std::size_t>(i)]);
      }
    }
  }

  painter.setPen(axis_pen);
  painter.drawRect(frame);

  // Axis labels.
  const double legend_below = LegendBelowHeight(data, area);
  painter.drawText(QRectF(frame.left(), area.bottom() - 18 - legend_below, frame.width(), 16),
                   Qt::AlignHCenter | Qt::AlignVCenter, data.x_label);
  painter.save();
  painter.translate(area.left() + 12, frame.center().y());
  painter.rotate(-90);
  painter.drawText(QRectF(-frame.height() / 2, -9, frame.height(), 18),
                   Qt::AlignCenter, data.y_label);
  painter.restore();

  // Markers.
  for (const auto& [position, label] : data.markers) {
    if (!layout.x_axis.Accepts(position)) continue;
    const double x = layout.ScreenX(position);
    if (x < frame.left() || x > frame.right()) continue;
    painter.setPen(QPen(QColor(120, 120, 120), 1.0, Qt::DashLine));
    painter.drawLine(QPointF(x, frame.top()), QPointF(x, frame.bottom()));
    painter.setPen(QColor(80, 80, 80));
    painter.drawText(QPointF(x + 3, frame.top() + 13), label);
  }

  // Series.
  painter.setClipRect(frame.adjusted(-4, -4, 4, 4));
  int bar_index = 0;
  for (std::size_t s = 0; s < data.series.size(); ++s) {
    const PlotSeries& series = data.series[s];
    const QColor color = series.color.isValid()
                             ? series.color
                             : PaletteColor(static_cast<int>(s));
    QPen pen(color, 1.8);
    if (series.dashed) pen.setStyle(Qt::DashLine);
    painter.setPen(pen);
    const std::size_t size = std::min(series.x.size(), series.y.size());
    auto drawable = [&](std::size_t i) {
      return layout.x_axis.Accepts(series.x[i]) &&
             layout.y_axis.Accepts(series.y[i]);
    };

    if (series.style == PlotSeries::Style::kBars) {
      const double width = BarWidth(layout);
      const double offset =
          (bar_index - (layout.bar_series - 1) / 2.0) * width;
      const double base = layout.y_axis.logarithmic
                              ? frame.bottom()
                              : layout.ScreenY(std::max(0.0, layout.y_axis.minimum));
      for (std::size_t i = 0; i < size; ++i) {
        if (!drawable(i)) continue;
        const double x = layout.ScreenX(series.x[i]) + offset;
        const double y = layout.ScreenY(series.y[i]);
        painter.fillRect(QRectF(x - width / 2, std::min(y, base), width,
                                std::abs(base - y)),
                         color);
      }
      ++bar_index;
    } else {
      if (series.style != PlotSeries::Style::kPoints) {
        QPainterPath path;
        bool open = false;
        for (std::size_t i = 0; i < size; ++i) {
          if (!drawable(i)) {
            open = false;
            continue;
          }
          const QPointF point(layout.ScreenX(series.x[i]),
                              layout.ScreenY(series.y[i]));
          if (open) {
            path.lineTo(point);
          } else {
            path.moveTo(point);
            open = true;
          }
        }
        painter.drawPath(path);
      }
      if (series.style != PlotSeries::Style::kLine) {
        painter.setBrush(color);
        for (std::size_t i = 0; i < size; ++i) {
          if (!drawable(i)) continue;
          painter.drawEllipse(QPointF(layout.ScreenX(series.x[i]),
                                      layout.ScreenY(series.y[i])),
                              3.0, 3.0);
        }
        painter.setBrush(Qt::NoBrush);
      }
    }

    // Error bars.
    painter.setPen(QPen(color.darker(130), 1.2));
    for (std::size_t i = 0; i < size; ++i) {
      if (i >= series.low.size() || i >= series.high.size() || !drawable(i) ||
          !layout.y_axis.Accepts(series.low[i]) ||
          !layout.y_axis.Accepts(series.high[i])) {
        continue;
      }
      double x = layout.ScreenX(series.x[i]);
      if (series.style == PlotSeries::Style::kBars) {
        const double width = BarWidth(layout);
        x += (bar_index - 1 - (layout.bar_series - 1) / 2.0) * width;
      }
      const double top = layout.ScreenY(series.high[i]);
      const double bottom = layout.ScreenY(series.low[i]);
      painter.drawLine(QPointF(x, top), QPointF(x, bottom));
      painter.drawLine(QPointF(x - 4, top), QPointF(x + 4, top));
      painter.drawLine(QPointF(x - 4, bottom), QPointF(x + 4, bottom));
    }
  }
  painter.setClipping(false);

  // Legend.
  const std::vector<std::size_t> named = LegendSeries(data);
  if (!named.empty()) {
    // Inside, in the corner where it hides the least data; under the plot
    // when it is too wide for that.
    const QSizeF box_size(LegendWidth(data), 18.0 * static_cast<double>(named.size()) + 6);
    const QRectF candidates[] = {
        QRectF(QPointF(frame.right() - box_size.width() - 8, frame.top() + 6), box_size),
        QRectF(QPointF(frame.left() + 8, frame.top() + 6), box_size),
        QRectF(QPointF(frame.right() - box_size.width() - 8, frame.bottom() - box_size.height() - 6),
               box_size),
        QRectF(QPointF(frame.left() + 8, frame.bottom() - box_size.height() - 6), box_size),
    };
    QRectF box = candidates[0];
    if (legend_below > 0.0) {
      box = QRectF(QPointF(frame.left(), area.bottom() - legend_below - 2), box_size);
    } else {
      int least = LegendOverlap(data, layout, box);
      for (const QRectF& candidate : candidates) {
        const int overlap = LegendOverlap(data, layout, candidate);
        if (overlap < least) {
          least = overlap;
          box = candidate;
        }
      }
      painter.setPen(QColor(200, 200, 200));
      painter.setBrush(QColor(255, 255, 255, 230));
      painter.drawRect(box);
      painter.setBrush(Qt::NoBrush);
    }
    double y = box.top() + 12;
    for (std::size_t s : named) {
      const PlotSeries& series = data.series[s];
      const QColor color = series.color.isValid()
                               ? series.color
                               : PaletteColor(static_cast<int>(s));
      if (series.style == PlotSeries::Style::kBars) {
        painter.fillRect(QRectF(box.left() + 8, y - 5, 12, 10), color);
      } else {
        QPen pen(color, 2.0);
        if (series.dashed) pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.drawLine(QPointF(box.left() + 6, y), QPointF(box.left() + 22, y));
      }
      painter.setPen(Qt::black);
      painter.drawText(QPointF(box.left() + 26, y + 4), series.name);
      y += 18;
    }
  }

  // Never drop data silently.
  const int undrawable = CountUndrawable(data, layout.x_axis, layout.y_axis);
  if (undrawable > 0) {
    painter.setPen(QColor(180, 0, 0));
    painter.drawText(
        QPointF(frame.left() + 6, frame.bottom() - 6),
        QStringLiteral("%1 point%2 not drawn (not finite%3)")
            .arg(undrawable)
            .arg(undrawable == 1 ? "" : "s")
            .arg(data.logarithmic_x || data.logarithmic_y
                     ? QStringLiteral(", or not positive on a log axis")
                     : QString()));
  }
  if (data.series.empty()) {
    painter.setPen(QColor(150, 150, 150));
    painter.drawText(frame, Qt::AlignCenter, QStringLiteral("No data"));
  }
  painter.restore();
}

QString PlotWidget::DataCsv(const PlotData& data) {
  QString text;
  QTextStream stream(&text);
  if (!data.title.isEmpty()) stream << "# " << data.title << "\n";
  for (const QString& line : data.provenance.split('\n', Qt::SkipEmptyParts)) {
    stream << "# " << line << "\n";
  }
  stream << "# x: " << data.x_label << "; y: " << data.y_label << "\n";
  const bool categories = !data.category_labels.empty();
  stream << "series," << (categories ? "category," : "") << "x,y,low,high\n";
  for (const PlotSeries& series : data.series) {
    const std::size_t size = std::min(series.x.size(), series.y.size());
    for (std::size_t i = 0; i < size; ++i) {
      stream << CsvField(series.name) << ",";
      if (categories) {
        const auto position = static_cast<long long>(std::llround(series.x[i]));
        stream << (position >= 0 &&
                           position < static_cast<long long>(data.category_labels.size())
                       ? CsvField(data.category_labels[static_cast<std::size_t>(position)])
                       : QString())
               << ",";
      }
      stream << Exact(series.x[i]) << "," << Exact(series.y[i]) << ","
             << (i < series.low.size() ? Exact(series.low[i]) : QString()) << ","
             << (i < series.high.size() ? Exact(series.high[i]) : QString())
             << "\n";
    }
  }
  return text;
}

QString PlotWidget::PgfplotsSource(const PlotData& data) {
  QString text;
  QTextStream stream(&text);
  stream << "% Generated by neQsim Studio. Needs \\usepackage{pgfplots}.\n";
  for (const QString& line : data.provenance.split('\n', Qt::SkipEmptyParts)) {
    stream << "% " << line << "\n";
  }
  stream << "\\begin{tikzpicture}\n\\begin{axis}[\n"
         << "  width=12cm, height=7.5cm, grid=major,\n"
         << "  xlabel={" << Latex(data.x_label) << "},\n"
         << "  ylabel={" << Latex(data.y_label) << "},\n";
  if (!data.title.isEmpty()) stream << "  title={" << Latex(data.title) << "},\n";
  if (data.logarithmic_x) stream << "  xmode=log,\n";
  if (data.logarithmic_y) stream << "  ymode=log,\n";
  if (data.y_minimum < data.y_maximum) {
    stream << "  ymin=" << Exact(data.y_minimum) << ", ymax="
           << Exact(data.y_maximum) << ",\n";
  }
  if (!data.category_labels.empty()) {
    stream << "  xtick={";
    for (std::size_t i = 0; i < data.category_labels.size(); ++i) {
      stream << (i ? "," : "") << i;
    }
    stream << "},\n  xticklabels={";
    for (std::size_t i = 0; i < data.category_labels.size(); ++i) {
      stream << (i ? "," : "") << "{" << Latex(data.category_labels[i]) << "}";
    }
    stream << "},\n  x tick label style={rotate=90, font=\\scriptsize},\n";
  }
  stream << "  legend pos=outer north east,\n]\n";
  for (std::size_t s = 0; s < data.series.size(); ++s) {
    const PlotSeries& series = data.series[s];
    const bool errors = !series.low.empty() && !series.high.empty();
    const QColor color = series.color.isValid()
                             ? series.color
                             : PaletteColor(static_cast<int>(s));
    stream << QStringLiteral("\\definecolor{series%1}{RGB}{%2,%3,%4}\n")
                  .arg(s).arg(color.red()).arg(color.green()).arg(color.blue());
    stream << "\\addplot[color=series" << s;
    switch (series.style) {
      case PlotSeries::Style::kBars: stream << ", ybar, fill=series" << s
                                            << ", bar width=0.6"; break;
      case PlotSeries::Style::kLine: stream << ", no markers, thick"; break;
      case PlotSeries::Style::kPoints: stream << ", only marks, mark=*"; break;
      case PlotSeries::Style::kLineAndPoints: stream << ", mark=*, thick"; break;
    }
    if (series.dashed) stream << ", dashed";
    if (errors) stream << ", error bars/.cd, y dir=both, y explicit";
    stream << "] table[x=x, y=y"
           << (errors ? ", y error plus=plus, y error minus=minus" : "")
           << "] {\n  x y" << (errors ? " plus minus" : "") << "\n";
    const std::size_t size = std::min(series.x.size(), series.y.size());
    for (std::size_t i = 0; i < size; ++i) {
      // pgfplots cannot plot non-finite values; leave them out, and say so.
      if (!std::isfinite(series.x[i]) || !std::isfinite(series.y[i])) {
        continue;
      }
      stream << "  " << Exact(series.x[i]) << " " << Exact(series.y[i]);
      if (errors) {
        const double plus = i < series.high.size() ? series.high[i] - series.y[i] : 0.0;
        const double minus = i < series.low.size() ? series.y[i] - series.low[i] : 0.0;
        stream << " " << Exact(std::isfinite(plus) ? plus : 0.0) << " "
               << Exact(std::isfinite(minus) ? minus : 0.0);
      }
      stream << "\n";
    }
    stream << "};\n";
    if (!series.name.isEmpty()) {
      stream << "\\addlegendentry{" << Latex(series.name) << "}\n";
    }
  }
  const Axis x_axis{0, 1, data.logarithmic_x};
  const Axis y_axis{0, 1, data.logarithmic_y};
  const int undrawable = CountUndrawable(data, x_axis, y_axis);
  if (undrawable > 0) {
    stream << "% WARNING: " << undrawable
           << " point(s) are not finite or not positive on a log axis and "
              "are not plotted; see the CSV file.\n";
  }
  stream << "\\end{axis}\n\\end{tikzpicture}\n";
  return text;
}

bool PlotWidget::ExportFile(const PlotData& data, const QString& path,
                            QString* error) {
  const QString suffix = QFileInfo(path).suffix().toLower();
  auto write_text = [&](const QString& file_path, const QString& text) {
    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      if (error) *error = file.errorString();
      return false;
    }
    file.write(text.toUtf8());
    return true;
  };
  const QString data_path =
      QFileInfo(path).path() + "/" + QFileInfo(path).completeBaseName() + ".csv";

  if (suffix == "csv") return write_text(path, DataCsv(data));
  if (suffix == "tex") {
    return write_text(path, PgfplotsSource(data)) &&
           write_text(data_path, DataCsv(data));
  }
  const QRectF canvas(0, 0, kExportWidth, kExportHeight);
  if (suffix == "pdf") {
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QSizeF(kExportWidth * 0.25, kExportHeight * 0.25),
                                 QPageSize::Millimeter));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setResolution(600);
    writer.setTitle(data.title);
    writer.setCreator(QStringLiteral("neQsim Studio. ") + data.provenance);
    QPainter painter;
    if (!painter.begin(&writer)) {
      if (error) *error = QStringLiteral("Cannot write %1").arg(path);
      return false;
    }
    painter.scale(writer.width() / kExportWidth, writer.height() / kExportHeight);
    Render(data, painter, canvas);
    painter.end();
  } else if (suffix == "svg") {
    QSvgGenerator generator;
    generator.setFileName(path);
    generator.setSize(QSize(static_cast<int>(kExportWidth),
                            static_cast<int>(kExportHeight)));
    generator.setViewBox(canvas);
    generator.setTitle(data.title);
    generator.setDescription(data.provenance);
    QPainter painter;
    if (!painter.begin(&generator)) {
      if (error) *error = QStringLiteral("Cannot write %1").arg(path);
      return false;
    }
    Render(data, painter, canvas);
    painter.end();
  } else if (suffix == "png") {
    constexpr int kScale = 3;
    QImage image(static_cast<int>(kExportWidth) * kScale,
                 static_cast<int>(kExportHeight) * kScale, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.scale(kScale, kScale);
    Render(data, painter, canvas);
    painter.end();
    image.setText(QStringLiteral("Description"), data.provenance);
    if (!image.save(path)) {
      if (error) *error = QStringLiteral("Cannot write %1").arg(path);
      return false;
    }
  } else {
    if (error) {
      *error = QStringLiteral("Unknown format '.%1': use .pdf, .svg, .png, "
                              ".tex or .csv").arg(suffix);
    }
    return false;
  }
  return write_text(data_path, DataCsv(data));
}

void PlotWidget::ExportWithDialog() {
  QString selected;
  const QString path = QFileDialog::getSaveFileName(
      this, QStringLiteral("Export plot"),
      data_.title.isEmpty() ? QStringLiteral("plot.pdf") : data_.title + ".pdf",
      QStringLiteral("PDF (*.pdf);;SVG (*.svg);;PNG (*.png);;"
                     "pgfplots LaTeX (*.tex);;CSV data (*.csv)"),
      &selected);
  if (path.isEmpty()) return;
  QString error;
  if (!ExportFile(data_, path, &error)) {
    QMessageBox::warning(this, QStringLiteral("Export failed"), error);
  }
}

void PlotWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  Render(data_, painter, rect());
}

void PlotWidget::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  QAction* logarithmic = menu.addAction(QStringLiteral("Logarithmic y axis"));
  logarithmic->setCheckable(true);
  logarithmic->setChecked(data_.logarithmic_y);
  menu.addSeparator();
  QAction* export_action = menu.addAction(QStringLiteral("Export…"));
  QAction* chosen = menu.exec(event->globalPos());
  if (chosen == logarithmic) {
    data_.logarithmic_y = !data_.logarithmic_y;
    update();
  } else if (chosen == export_action) {
    ExportWithDialog();
  }
}

void PlotWidget::mouseMoveEvent(QMouseEvent* event) {
  const Layout layout = ComputeLayout(data_, rect());
  const QPointF position = event->position();
  double best_distance = 10.0;
  QString text;
  for (const PlotSeries& series : data_.series) {
    const std::size_t size = std::min(series.x.size(), series.y.size());
    for (std::size_t i = 0; i < size; ++i) {
      if (!layout.x_axis.Accepts(series.x[i]) ||
          !layout.y_axis.Accepts(series.y[i])) {
        continue;
      }
      const double distance =
          std::hypot(layout.ScreenX(series.x[i]) - position.x(),
                     layout.ScreenY(series.y[i]) - position.y());
      const bool inside_bar =
          series.style == PlotSeries::Style::kBars &&
          std::abs(layout.ScreenX(series.x[i]) - position.x()) < 6.0;
      if (distance < best_distance || inside_bar) {
        best_distance = inside_bar ? 0.0 : distance;
        QString x_text = Exact(series.x[i]);
        const auto category = static_cast<long long>(std::llround(series.x[i]));
        if (!data_.category_labels.empty() && category >= 0 &&
            category < static_cast<long long>(data_.category_labels.size())) {
          x_text = data_.category_labels[static_cast<std::size_t>(category)];
        }
        text = QStringLiteral("%1\n%2 = %3\n%4 = %5")
                   .arg(series.name, data_.x_label, x_text, data_.y_label,
                        QString::number(series.y[i], 'g', 10));
        if (i < series.low.size() && i < series.high.size()) {
          text += QStringLiteral("\n95%: [%1, %2]")
                      .arg(QString::number(series.low[i], 'g', 6),
                           QString::number(series.high[i], 'g', 6));
        }
      }
    }
  }
  if (text.isEmpty()) {
    QToolTip::hideText();
  } else {
    QToolTip::showText(event->globalPosition().toPoint(), text.trimmed(), this);
  }
}

}  // namespace neqsim::gui
