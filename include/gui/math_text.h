// Typeset math for the window, from LaTeX markup, by JKQTMathText (built
// into the application: nothing to install). Formulas are drawn into
// images: for rich text (the Inspector) and for labels.
#ifndef NEQSIM_GUI_MATH_TEXT_H_
#define NEQSIM_GUI_MATH_TEXT_H_

#include <QColor>
#include <QImage>
#include <QString>

#include <vector>

class QLabel;
class QTextDocument;

namespace neqsim::gui {

// `latex` in math mode, e.g. "H_P = \sum_{i<j} J_{ij} Z_i Z_j", on a
// transparent background at twice the screen resolution.
QImage RenderMath(const QString& latex, double point_size = 12.0,
                  const QColor& color = Qt::black);

// An <img> tag showing `latex`, for rich text in `document`, which keeps
// the image as a resource.
// `maximum_width` (0: none) scales a wider formula down to fit (to 70% at
// most; wider ones are cut off).
QString MathImageHtml(QTextDocument* document, const QString& latex,
                      double point_size = 12.0, int maximum_width = 0);

// A matrix on an even grid: every column as wide as the widest entry,
// entries centred, rows evenly spaced, between round brackets. Entries
// marked `faint` (zeros) are grey. For rich text in `document`.
// `maximum_width` (0: none) scales a wider matrix down to fit.
QString MatrixImageHtml(QTextDocument* document, const std::vector<std::vector<QString>>& entries,
                        const std::vector<std::vector<bool>>& faint, double point_size = 11.0,
                        int maximum_width = 0);

// A matrix entry, short enough that a grid of them stays narrow: at most
// 4 significant digits; scientific notation (1.2×10⁻⁵) below 10⁻³ and from
// 10⁴; a complex number of size 1 by its angle: e^(iπ/4) at a simple
// fraction of π, otherwise e^(0.15i).
QString CompactNumber(double value);
QString CompactComplex(double real, double imaginary);

// Shows `latex` in `label`, replacing its text.
void SetMathLabel(QLabel* label, const QString& latex, double point_size = 12.0);

// A real number for LaTeX: up to 6 significant digits, with a proper
// minus sign.
QString LatexNumber(double value);

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_MATH_TEXT_H_
