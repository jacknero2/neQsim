#include "gui/math_text.h"

#include <algorithm>
#include <cmath>

#include <QCryptographicHash>
#include <QFontMetricsF>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStringList>
#include <QTextDocument>
#include <QUrl>

#include "jkqtmathtext/jkqtmathtext.h"

namespace neqsim::gui {

namespace {

constexpr qreal kPixelRatio = 2.0;

}  // namespace

QImage RenderMath(const QString& latex, double point_size, const QColor& color) {
  JKQTMathText math_text;
  math_text.useXITS();
  math_text.setFontPointSize(point_size);
  math_text.setFontColor(color);
  if (!math_text.parse(QStringLiteral("$") + latex + QStringLiteral("$"))) {
    // Never silently lose a formula: show its source instead.
    math_text.parse(latex.toHtmlEscaped(), JKQTMathText::DefaultParser);
  }
  QImage image = math_text.drawIntoImage(false, Qt::transparent, 0, kPixelRatio);
  image.setDevicePixelRatio(kPixelRatio);
  return image;
}

QString MathImageHtml(QTextDocument* document, const QString& latex, double point_size,
                      int maximum_width) {
  const QImage image = RenderMath(latex, point_size);
  const QString key = QString::fromLatin1(
      QCryptographicHash::hash((latex + QString::number(point_size)).toUtf8(),
                               QCryptographicHash::Sha1)
          .toHex());
  const QUrl url(QStringLiteral("math://") + key);
  document->addResource(QTextDocument::ImageResource, url, image);
  const double width = image.width() / kPixelRatio;
  const double scale =
      maximum_width > 0 && width > maximum_width ? std::max(0.7, maximum_width / width) : 1.0;
  return QStringLiteral("<img src='%1' width='%2' height='%3' style='vertical-align:middle'>")
      .arg(url.toString())
      .arg(static_cast<int>(width * scale))
      .arg(static_cast<int>(image.height() / kPixelRatio * scale));
}

QString MatrixImageHtml(QTextDocument* document, const std::vector<std::vector<QString>>& entries,
                        const std::vector<std::vector<bool>>& faint, double point_size,
                        int maximum_width) {
  QFont font(QStringLiteral("XITS"));  // The typeset formulas' font, built in.
  font.setPointSizeF(point_size);
  const QFontMetricsF metrics(font);
  // "e^(x)" is drawn as e with a raised, smaller exponent x.
  QFont exponent_font = font;
  exponent_font.setPointSizeF(point_size * 0.72);
  const QFontMetricsF exponent_metrics(exponent_font);
  auto split = [](const QString& entry, QString* exponent) {
    if (entry.startsWith(QStringLiteral("e^(")) && entry.endsWith(')')) {
      *exponent = entry.mid(3, entry.size() - 4);
      return true;
    }
    return false;
  };
  auto entry_width = [&](const QString& entry) {
    QString exponent;
    return split(entry, &exponent)
               ? metrics.horizontalAdvance(QStringLiteral("e")) + exponent_metrics.horizontalAdvance(exponent) + 1
               : metrics.horizontalAdvance(entry);
  };
  double widest = metrics.horizontalAdvance(QStringLiteral("0"));
  std::size_t columns = 0;
  for (const auto& row : entries) {
    columns = std::max(columns, row.size());
    for (const QString& entry : row) widest = std::max(widest, entry_width(entry));
  }
  const double gap = metrics.horizontalAdvance(QStringLiteral("00"));  // Between columns.
  const double bracket = 7.0;
  const double cell = widest + gap;
  const double line = metrics.height() * 1.15;
  const double width = 2 * (bracket + 4) + cell * static_cast<double>(columns) - gap;
  const double height = line * static_cast<double>(entries.size()) + 6;
  QImage image(QSize(static_cast<int>(std::ceil(width * kPixelRatio)),
                     static_cast<int>(std::ceil(height * kPixelRatio))),
               QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  image.setDevicePixelRatio(kPixelRatio);
  {
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font);
    // Round brackets the height of the matrix.
    painter.setPen(QPen(QColor(60, 60, 60), 1.2));
    auto bracket_path = [&](double x, double direction) {
      QPainterPath path(QPointF(x + direction * bracket, 1));
      path.cubicTo(QPointF(x, height * 0.25), QPointF(x, height * 0.75), QPointF(x + direction * bracket, height - 1));
      painter.drawPath(path);
    };
    bracket_path(1, 1);
    bracket_path(width - 1, -1);
    for (std::size_t row = 0; row < entries.size(); ++row) {
      for (std::size_t column = 0; column < entries[row].size(); ++column) {
        const QRectF box(bracket + 4 + cell * static_cast<double>(column), 3 + line * static_cast<double>(row),
                         widest, line);
        const bool grey = row < faint.size() && column < faint[row].size() && faint[row][column];
        painter.setPen(grey ? QColor(176, 176, 176) : QColor(20, 20, 20));
        const QString& entry = entries[row][column];
        QString exponent;
        if (split(entry, &exponent)) {
          const double left = box.center().x() - entry_width(entry) / 2;
          const double baseline = box.center().y() + metrics.ascent() / 2 - 1;
          painter.drawText(QPointF(left, baseline), QStringLiteral("e"));
          painter.setFont(exponent_font);
          painter.drawText(QPointF(left + metrics.horizontalAdvance(QStringLiteral("e")) + 1,
                                   baseline - metrics.ascent() * 0.45),
                           exponent);
          painter.setFont(font);
        } else {
          painter.drawText(box, Qt::AlignCenter, entry);
        }
      }
    }
  }
  // The image's name: its contents, so equal matrices share one.
  QString signature;
  for (const auto& row : entries) signature += QStringList(row.begin(), row.end()).join(',') + ';';
  const QUrl url(QStringLiteral("matrix://") +
                 QString::fromLatin1(QCryptographicHash::hash(signature.toUtf8(), QCryptographicHash::Sha1).toHex()));
  document->addResource(QTextDocument::ImageResource, url, image);
  // Too wide for the panel: drawn smaller (the image keeps its detail).
  // Never below 70%, so the entries stay readable (wider ones scroll).
  const double scale =
      maximum_width > 0 && width > maximum_width ? std::max(0.7, maximum_width / width) : 1.0;
  return QStringLiteral("<img src='%1' width='%2' height='%3'>")
      .arg(url.toString())
      .arg(static_cast<int>(std::ceil(width * scale)))
      .arg(static_cast<int>(std::ceil(height * scale)));
}

namespace {

QString Superscript(long long number) {
  static const QChar kDigits[] = {QChar(0x2070), QChar(0x00B9), QChar(0x00B2), QChar(0x00B3), QChar(0x2074),
                                  QChar(0x2075), QChar(0x2076), QChar(0x2077), QChar(0x2078), QChar(0x2079)};
  QString text = number < 0 ? QString(QChar(0x207B)) : QString();
  for (const QChar digit : QString::number(std::llabs(number))) text += kDigits[digit.unicode() - '0'];
  return text;
}

QString Minus(QString text) { return text.replace('-', QChar(0x2212)); }

}  // namespace

QString CompactNumber(double value) {
  if (value == 0.0) return QStringLiteral("0");
  const double magnitude = std::abs(value);
  if (value == std::round(value) && magnitude < 1e4) return Minus(QString::number(static_cast<long long>(value)));
  if (magnitude >= 1e-3 && magnitude < 1e4) return Minus(QString::number(value, 'g', 4));
  const int exponent = static_cast<int>(std::floor(std::log10(magnitude)));
  const double mantissa = value / std::pow(10.0, exponent);
  return Minus(QString::number(mantissa, 'g', 3)) + QStringLiteral("×10") + Superscript(exponent);
}

QString CompactComplex(double real, double imaginary) {
  constexpr double kZero = 5e-13;
  if (std::abs(real) < kZero) real = 0.0;
  if (std::abs(imaginary) < kZero) imaginary = 0.0;
  if (imaginary == 0.0) return CompactNumber(real);
  const double size = std::hypot(real, imaginary);
  if (real != 0.0 && std::abs(size - 1.0) < 1e-9) {
    // e^(iθ) with θ a simple fraction of π.
    const double turns = std::atan2(imaginary, real) / std::acos(-1.0);
    for (int denominator = 2; denominator <= 16; ++denominator) {
      const double numerator = turns * denominator;
      if (std::abs(numerator - std::round(numerator)) > 1e-9) continue;
      const long long whole = std::llround(numerator);
      QString angle = (whole < 0 ? QString(QChar(0x2212)) : QString()) +
                      (std::llabs(whole) == 1 ? QString() : QString::number(std::llabs(whole))) +
                      QStringLiteral("iπ/%1").arg(denominator);
      return QStringLiteral("e^(%1)").arg(angle);
    }
    // Any other angle: e^(0.15i), shorter than 0.9888+0.1494i.
    const double angle = std::atan2(imaginary, real);
    return QStringLiteral("e^(%1i)").arg(CompactNumber(angle));
  }
  const QString imaginary_text =
      (std::abs(imaginary) == 1.0 ? QString() : CompactNumber(std::abs(imaginary))) + QStringLiteral("i");
  if (real == 0.0) return (imaginary < 0 ? QString(QChar(0x2212)) : QString()) + imaginary_text;
  return CompactNumber(real) + (imaginary < 0 ? QString(QChar(0x2212)) : QStringLiteral("+")) + imaginary_text;
}

void SetMathLabel(QLabel* label, const QString& latex, double point_size) {
  // A word-wrapping label sizes itself by its text and would show a
  // picture zero pixels high.
  label->setWordWrap(false);
  label->setPixmap(QPixmap::fromImage(RenderMath(latex, point_size, label->palette().color(QPalette::WindowText))));
}

QString LatexNumber(double value) {
  QString text = QString::number(value, 'g', 6);
  if (text.contains('e')) {
    const int e = static_cast<int>(text.indexOf('e'));
    text = text.left(e) + QStringLiteral("\\cdot 10^{") +
           QString::number(text.mid(e + 1).toInt()) + QStringLiteral("}");
  }
  return text;
}

}  // namespace neqsim::gui
