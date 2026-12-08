#include "simulator_backend/circuit_diagram.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

#include "simulator_backend/observable.h"

namespace quantum {

namespace {

// ===================================================== Text utilities

// Terminal columns taken by UTF-8 `text` (one per code point; every symbol
// used here is single-width).
std::size_t DisplayWidth(const std::string& text) {
  std::size_t width = 0;
  for (char byte : text) {
    if ((static_cast<unsigned char>(byte) & 0xC0) != 0x80) ++width;
  }
  return width;
}

// `count` copies of `piece` (which may be a multi-byte character).
std::string Repeat(const std::string& piece, std::size_t count) {
  std::string result;
  for (std::size_t i = 0; i < count; ++i) result += piece;
  return result;
}

// `text` centered in `width` columns, padded with `fill`.
std::string Centered(const std::string& text, std::size_t width,
                     const std::string& fill) {
  const std::size_t text_width = DisplayWidth(text);
  const std::size_t left = (width - text_width) / 2;
  return Repeat(fill, left) + text +
         Repeat(fill, width - text_width - left);
}

// Smallest odd number >= value. Odd widths keep box centers aligned with
// connector lines in the text renderer.
std::size_t RoundUpToOdd(std::size_t value) {
  return value % 2 == 1 ? value : value + 1;
}

// Width of a text box drawn around `label`: "┤ label ├".
std::size_t TextBoxWidth(const std::string& label) {
  return RoundUpToOdd(DisplayWidth(label) + 4);
}

// Splits UTF-8 into code points.
std::vector<char32_t> DecodeUtf8(const std::string& text) {
  std::vector<char32_t> code_points;
  for (std::size_t i = 0; i < text.size();) {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    std::size_t length = 1;
    char32_t value = lead;
    if (lead >= 0xF0) {
      length = 4;
      value = lead & 0x07U;
    } else if (lead >= 0xE0) {
      length = 3;
      value = lead & 0x0FU;
    } else if (lead >= 0xC0) {
      length = 2;
      value = lead & 0x1FU;
    }
    for (std::size_t k = 1; k < length && i + k < text.size(); ++k) {
      value = (value << 6) |
              (static_cast<unsigned char>(text[i + k]) & 0x3FU);
    }
    code_points.push_back(value);
    i += length;
  }
  return code_points;
}

// Removes "_{" / "^{" markup, leaving plain text for the terminal:
// "|ψ_{2}⟩" -> "|ψ2⟩".
std::string StripMarkup(const std::string& markup) {
  std::string plain;
  for (std::size_t i = 0; i < markup.size(); ++i) {
    const bool opens = (markup[i] == '_' || markup[i] == '^') &&
                       i + 1 < markup.size() && markup[i + 1] == '{';
    if (opens) {
      ++i;
      continue;
    }
    if (markup[i] == '}') continue;
    plain += markup[i];
  }
  return plain;
}

// ======================================================= Math labels

// Rewrites a plain operation label into textbook math markup:
//   "RX(π/2)"          -> "R_{x}(π/2)"
//   "S†"               -> "S^{†}"
//   "<ZZ>"             -> "⟨ZZ⟩"
//   "Evolve[ZZ](π/8)"  -> "e^{-i(π/8)ZZ}"
std::string ToMathMarkup(const std::string& label) {
  const std::string evolve_prefix = "Evolve[";
  if (label.rfind(evolve_prefix, 0) == 0) {
    const std::size_t close = label.find(']');
    const std::size_t open_paren = label.find('(', close);
    if (close != std::string::npos && open_paren != std::string::npos) {
      const std::string observable =
          label.substr(evolve_prefix.size(), close - evolve_prefix.size());
      const std::string time =
          label.substr(open_paren + 1, label.size() - open_paren - 2);
      return "e^{-i(" + time + ")" + observable + "}";
    }
  }
  if (label.size() >= 2 && label.front() == '<' && label.back() == '>') {
    return "⟨" + label.substr(1, label.size() - 2) + "⟩";
  }

  std::string markup;
  std::size_t start = 0;
  const bool is_rotation =
      label.size() >= 2 && label[0] == 'R' &&
      (label[1] == 'X' || label[1] == 'Y' || label[1] == 'Z') &&
      (label.size() == 2 || label[2] == '(');
  if (is_rotation) {
    const char axis = static_cast<char>(label[1] - 'A' + 'a');
    markup = "R_{" + std::string(1, axis) + "}";
    start = 2;
  }
  const std::string dagger = "†";
  for (std::size_t i = start; i < label.size(); ++i) {
    if (label.compare(i, dagger.size(), dagger) == 0) {
      markup += "^{" + dagger + "}";
      i += dagger.size() - 1;
    } else {
      markup += label[i];
    }
  }
  return markup;
}

// A piece of markup at one vertical level.
struct StyledRun {
  std::string text;
  int level = 0;  // -1 subscript, 0 normal, +1 superscript.
};

// Splits markup into normal / subscript / superscript runs.
std::vector<StyledRun> ParseMarkup(const std::string& markup) {
  std::vector<StyledRun> runs(1);
  for (std::size_t i = 0; i < markup.size(); ++i) {
    const char current = markup[i];
    const bool opens = (current == '_' || current == '^') &&
                       i + 1 < markup.size() && markup[i + 1] == '{';
    if (opens) {
      runs.push_back({"", current == '_' ? -1 : 1});
      ++i;
    } else if (current == '}' && runs.back().level != 0) {
      runs.push_back({"", 0});
    } else {
      runs.back().text += current;
    }
  }
  return runs;
}

// ========================================================= PDF fonts

// Times-Roman advance widths (1/1000 em) for ASCII 32..126, from its AFM.
constexpr int kTimesRomanWidths[95] = {
    250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333,
    250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 278, 278,
    564, 564, 564, 444, 921, 722, 667, 667, 722, 611, 556, 722, 722, 333,
    389, 722, 611, 889, 722, 722, 556, 722, 667, 556, 611, 722, 722, 944,
    722, 722, 611, 333, 278, 333, 469, 500, 333, 444, 500, 444, 500, 444,
    333, 500, 500, 278, 278, 500, 278, 778, 500, 500, 500, 500, 333, 389,
    278, 500, 500, 722, 500, 500, 444, 480, 200, 480, 541};

// Times-Italic widths for A..Z then a..z.
constexpr int kTimesItalicLetterWidths[52] = {
    611, 611, 667, 722, 611, 611, 722, 722, 333, 444, 667, 556, 833,
    667, 722, 611, 722, 611, 500, 556, 722, 611, 833, 611, 556, 556,
    500, 500, 444, 500, 444, 278, 500, 500, 278, 278, 444, 278, 722,
    500, 500, 500, 500, 389, 389, 278, 500, 444, 667, 444, 444, 389};

enum class Font { kRoman, kItalic, kSymbol };

// A run of text drawn in one font.
struct GlyphRun {
  Font font = Font::kRoman;
  std::string bytes;   // Encoded for that font.
  double width = 0.0;  // In 1/1000 em.
};

bool IsAsciiLetter(char32_t c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// Encodes UTF-8 text into font runs using math conventions: a lone letter
// is italic (H, X, R), a multi-letter word is upright (SWAP), and Greek,
// minus, and bracket glyphs come from the Symbol font.
std::vector<GlyphRun> ToGlyphRuns(const std::string& text) {
  const std::vector<char32_t> code_points = DecodeUtf8(text);
  std::vector<GlyphRun> runs;
  auto append = [&runs](Font font, char byte, double width) {
    if (runs.empty() || runs.back().font != font) {
      runs.push_back({font, "", 0.0});
    }
    runs.back().bytes += byte;
    runs.back().width += width;
  };
  for (std::size_t i = 0; i < code_points.size(); ++i) {
    const char32_t c = code_points[i];
    if (IsAsciiLetter(c)) {
      const bool letter_before = i > 0 && IsAsciiLetter(code_points[i - 1]);
      const bool letter_after =
          i + 1 < code_points.size() && IsAsciiLetter(code_points[i + 1]);
      if (!letter_before && !letter_after) {
        const std::size_t index =
            c <= 'Z' ? static_cast<std::size_t>(c - 'A')
                     : 26 + static_cast<std::size_t>(c - 'a');
        append(Font::kItalic, static_cast<char>(c),
               kTimesItalicLetterWidths[index]);
        continue;
      }
    }
    if (c == '-' || c == U'−') {
      append(Font::kSymbol, '-', 549);  // True minus sign.
    } else if (c >= 32 && c <= 126) {
      append(Font::kRoman, static_cast<char>(c), kTimesRomanWidths[c - 32]);
    } else if (c == U'π') {
      append(Font::kSymbol, 'p', 549);
    } else if (c == U'θ') {
      append(Font::kSymbol, 'q', 521);
    } else if (c == U'φ') {
      append(Font::kSymbol, 'j', 603);
    } else if (c == U'ψ') {
      append(Font::kSymbol, 'y', 686);
    } else if (c == U'√') {
      append(Font::kSymbol, static_cast<char>(0xD6), 549);
    } else if (c == U'⟨') {
      append(Font::kSymbol, static_cast<char>(0xE1), 329);
    } else if (c == U'⟩') {
      append(Font::kSymbol, static_cast<char>(0xF1), 329);
    } else if (c == U'⊗') {
      append(Font::kSymbol, static_cast<char>(0xC4), 768);
    } else if (c == U'†') {
      append(Font::kRoman, static_cast<char>(0x86), 500);  // WinAnsi.
    } else if (c == U'·') {
      append(Font::kRoman, static_cast<char>(0xB7), 250);  // WinAnsi.
    } else {
      append(Font::kRoman, '?', 444);
    }
  }
  return runs;
}

// Scripts are drawn at this fraction of the base font size.
constexpr double kScriptScale = 0.7;

// Width of plain `text` in points at `font_size`.
double TextWidth(const std::string& text, double font_size) {
  double width = 0.0;
  for (const GlyphRun& run : ToGlyphRuns(text)) width += run.width;
  return width * font_size / 1000.0;
}

// Width of math markup in points at base `font_size`.
double MarkupWidth(const std::string& markup, double font_size) {
  double width = 0.0;
  for (const StyledRun& run : ParseMarkup(markup)) {
    width += TextWidth(run.text, run.level == 0 ? font_size
                                                : font_size * kScriptScale);
  }
  return width;
}

// Escapes a byte string for a PDF literal string ( ... ).
std::string EscapePdfString(const std::string& bytes) {
  std::string escaped;
  for (char byte : bytes) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (byte == '(' || byte == ')' || byte == '\\') {
      escaped += '\\';
      escaped += byte;
    } else if (value < 32 || value > 126) {
      char octal[5];
      std::snprintf(octal, sizeof(octal), "\\%03o", value);
      escaped += octal;
    } else {
      escaped += byte;
    }
  }
  return escaped;
}

// ======================================================= PDF drawing

// Accumulates a PDF content stream with typed drawing helpers.
class PdfCanvas {
 public:
  // Stroke color (RGB in [0, 1]) and line width for following lines.
  void SetStroke(double red, double green, double blue, double width) {
    stream_ << Number(red) << ' ' << Number(green) << ' ' << Number(blue)
            << " RG " << Number(width) << " w\n";
  }

  // Fill color for following shapes and text.
  void SetFill(double red, double green, double blue) {
    stream_ << Number(red) << ' ' << Number(green) << ' ' << Number(blue)
            << " rg\n";
  }

  void SetDash(bool dashed) {
    stream_ << (dashed ? "[4 3] 0 d\n" : "[] 0 d\n");
  }

  void Line(double x1, double y1, double x2, double y2) {
    stream_ << Number(x1) << ' ' << Number(y1) << " m " << Number(x2) << ' '
            << Number(y2) << " l S\n";
  }

  // Rectangle filled with the current fill color and outlined.
  void Box(double x, double y, double width, double height) {
    stream_ << Number(x) << ' ' << Number(y) << ' ' << Number(width) << ' '
            << Number(height) << " re B\n";
  }

  // Full circle; `filled_only` skips the outline.
  void Circle(double center_x, double center_y, double radius,
              bool filled_only) {
    const double k = kBezierCircle * radius;
    const double x = center_x;
    const double y = center_y;
    const double r = radius;
    stream_ << Number(x + r) << ' ' << Number(y) << " m\n";
    Curve(x + r, y + k, x + k, y + r, x, y + r);
    Curve(x - k, y + r, x - r, y + k, x - r, y);
    Curve(x - r, y - k, x - k, y - r, x, y - r);
    Curve(x + k, y - r, x + r, y - k, x + r, y);
    stream_ << (filled_only ? "f\n" : "B\n");
  }

  // Upper half of a circle, stroked (the dial of a meter).
  void UpperSemicircle(double center_x, double center_y, double radius) {
    const double k = kBezierCircle * radius;
    const double x = center_x;
    const double y = center_y;
    const double r = radius;
    stream_ << Number(x - r) << ' ' << Number(y) << " m\n";
    Curve(x - r, y + k, x - k, y + r, x, y + r);
    Curve(x + k, y + r, x + r, y + k, x + r, y);
    stream_ << "S\n";
  }

  // Draws math markup with its left edge at x and baseline at y.
  void MathText(const std::string& markup, double x, double y,
                double font_size) {
    stream_ << "BT " << Number(x) << ' ' << Number(y) << " Td\n";
    for (const StyledRun& styled : ParseMarkup(markup)) {
      const double size =
          styled.level == 0 ? font_size : font_size * kScriptScale;
      const double rise = styled.level < 0   ? -0.22 * font_size
                          : styled.level > 0 ? 0.38 * font_size
                                             : 0.0;
      for (const GlyphRun& run : ToGlyphRuns(styled.text)) {
        stream_ << FontName(run.font) << ' ' << Number(size) << " Tf "
                << Number(rise) << " Ts (" << EscapePdfString(run.bytes)
                << ") Tj\n";
      }
    }
    stream_ << "0 Ts ET\n";
  }

  // Draws markup centered horizontally at x and vertically around y.
  void CenteredMathText(const std::string& markup, double x, double y,
                        double font_size) {
    MathText(markup, x - MarkupWidth(markup, font_size) / 2.0,
             y - 0.33 * font_size, font_size);
  }

  std::string contents() const { return stream_.str(); }

 private:
  static constexpr double kBezierCircle = 0.5523;  // Quarter-arc constant.

  void Curve(double x1, double y1, double x2, double y2, double x3,
             double y3) {
    stream_ << Number(x1) << ' ' << Number(y1) << ' ' << Number(x2) << ' '
            << Number(y2) << ' ' << Number(x3) << ' ' << Number(y3)
            << " c\n";
  }

  static const char* FontName(Font font) {
    switch (font) {
      case Font::kRoman:
        return "/F1";
      case Font::kSymbol:
        return "/F2";
      case Font::kItalic:
        return "/F3";
    }
    return "/F1";
  }

  static std::string Number(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    return buffer;
  }

  std::ostringstream stream_;
};

// Wraps a content stream into a complete one-page PDF file.
std::string BuildPdfDocument(const std::string& content, double width,
                             double height) {
  char media_box[64];
  std::snprintf(media_box, sizeof(media_box), "[0 0 %.2f %.2f]", width,
                height);
  const std::vector<std::string> objects = {
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      std::string("<< /Type /Page /Parent 2 0 R /MediaBox ") + media_box +
          " /Resources << /Font << /F1 5 0 R /F2 6 0 R /F3 7 0 R >> >>"
          " /Contents 4 0 R >>",
      "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" +
          content + "endstream",
      "<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman"
      " /Encoding /WinAnsiEncoding >>",
      "<< /Type /Font /Subtype /Type1 /BaseFont /Symbol >>",
      "<< /Type /Font /Subtype /Type1 /BaseFont /Times-Italic"
      " /Encoding /WinAnsiEncoding >>",
  };
  std::string document = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
  std::vector<std::size_t> offsets;
  for (std::size_t i = 0; i < objects.size(); ++i) {
    offsets.push_back(document.size());
    document += std::to_string(i + 1) + " 0 obj\n" + objects[i] +
                "\nendobj\n";
  }
  const std::size_t xref_offset = document.size();
  document += "xref\n0 " + std::to_string(objects.size() + 1) +
              "\n0000000000 65535 f \n";
  for (std::size_t offset : offsets) {
    char entry[24];
    std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offset);
    document += entry;
  }
  document += "trailer\n<< /Size " + std::to_string(objects.size() + 1) +
              " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref_offset) +
              "\n%%EOF\n";
  return document;
}

// Writes `contents` to `path`, reporting failure on stderr.
bool WriteFile(const std::string& path, const std::string& contents) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    std::cerr << "Could not open " << path << " for writing\n";
    return false;
  }
  file << contents;
  if (!file) {
    std::cerr << "Failed while writing " << path << "\n";
    return false;
  }
  return true;
}

// ============================================================= LaTeX

// Converts math markup to LaTeX math: lone letters stay italic, words are
// set upright, and Unicode symbols become their LaTeX commands.
std::string ToLatexMath(const std::string& markup) {
  std::string latex;
  std::string word;
  auto flush_word = [&]() {
    if (word.size() == 1) {
      latex += word;
    } else if (!word.empty()) {
      latex += "\\mathrm{" + word + "}";
    }
    word.clear();
  };
  for (char32_t c : DecodeUtf8(markup)) {
    if (IsAsciiLetter(c)) {
      word += static_cast<char>(c);
      continue;
    }
    flush_word();
    switch (c) {
      case U'π':
        latex += "\\pi ";
        break;
      case U'θ':
        latex += "\\theta ";
        break;
      case U'φ':
        latex += "\\phi ";
        break;
      case U'ψ':
        latex += "\\psi ";
        break;
      case U'†':
        latex += "\\dagger ";
        break;
      case U'·':
        latex += "\\cdot ";
        break;
      case U'√':
        latex += "\\sqrt ";
        break;
      case U'⟨':
        latex += "\\langle ";
        break;
      case U'⟩':
        latex += "\\rangle ";
        break;
      case U'⊗':
        latex += "\\otimes ";
        break;
      case U'−':
        latex += "-";
        break;
      case '#':
      case '%':
      case '&':
      case '$':
        latex += "\\";
        latex += static_cast<char>(c);
        break;
      default:
        if (c < 128) latex += static_cast<char>(c);
    }
  }
  flush_word();
  return latex;
}

// ===================================================== PDF constants

// Sizes in points.
constexpr double kFontSize = 12.0;
constexpr double kCaptionFontSize = 8.0;
constexpr double kRowSpacing = 36.0;
constexpr double kBoxHeight = 22.0;
constexpr double kBoxPadding = 5.0;
constexpr double kMeterWidth = 28.0;
constexpr double kControlRadius = 3.0;
constexpr double kTargetRadius = 7.0;
constexpr double kSwapHalfSize = 4.0;
constexpr double kColumnGap = 12.0;
constexpr double kMargin = 18.0;
constexpr double kTopSpace = 10.0;  // Room for meter captions.
constexpr double kLineWidth = 0.6;

}  // namespace

// ============================================================ Layout

CircuitDiagram::CircuitDiagram(
    const std::vector<std::unique_ptr<Operation>>& operations,
    int number_of_qubits)
    : number_of_qubits_(number_of_qubits) {
  // last_column[q]: rightmost column already used on wire q.
  std::vector<int> last_column(static_cast<std::size_t>(number_of_qubits),
                               -1);
  auto ensure_column = [this](int column) {
    if (static_cast<std::size_t>(column) >= columns_.size()) {
      columns_.resize(static_cast<std::size_t>(column) + 1);
    }
  };

  for (const std::unique_ptr<Operation>& operation : operations) {
    Element element = MakeElement(*operation);
    const int lowest = element.lowest_qubit;
    const int highest = element.highest_qubit;
    int column = 0;
    for (int q = lowest; q <= highest; ++q) {
      column = std::max(column,
                        last_column[static_cast<std::size_t>(q)] + 1);
    }
    ensure_column(column);
    columns_[static_cast<std::size_t>(column)].elements.push_back(
        std::move(element));
    for (int q = lowest; q <= highest; ++q) {
      last_column[static_cast<std::size_t>(q)] = column;
    }

    if (operation->pause_after()) {
      const int barrier =
          *std::max_element(last_column.begin(), last_column.end()) + 1;
      ensure_column(barrier);
      columns_[static_cast<std::size_t>(barrier)].is_pause_barrier = true;
      std::fill(last_column.begin(), last_column.end(), barrier);
    }
  }
}

CircuitDiagram::Element CircuitDiagram::MakeElement(
    const Operation& operation) {
  Element element;
  const std::vector<int>& qubits = operation.qubits();
  element.lowest_qubit = *std::min_element(qubits.begin(), qubits.end());
  element.highest_qubit = *std::max_element(qubits.begin(), qubits.end());
  element.label = operation.Label();

  if (operation.kind() == OperationKind::kMeasurement) {
    const Measurement& measurement =
        static_cast<const Measurement&>(operation);
    if (measurement.is_computational_basis()) {
      // One independent meter per qubit, as in textbook diagrams.
      for (int qubit : qubits) {
        element.cells.push_back({qubit, Symbol::kMeter});
      }
      element.connects_cells = false;
    } else {
      element.caption = measurement.observable()->name();
      if (qubits.size() == 1) {
        element.cells.push_back({qubits[0], Symbol::kMeter});
      } else {
        for (int qubit : qubits) {
          element.cells.push_back({qubit, Symbol::kMeter});
        }
        element.spans_one_box = true;
        element.is_meter = true;
      }
    }
    return element;
  }

  if (operation.kind() == OperationKind::kExpectationValue) {
    for (int qubit : qubits) element.cells.push_back({qubit, Symbol::kBox});
    element.spans_one_box = qubits.size() > 1;
    return element;
  }

  const Gate& gate = static_cast<const Gate&>(operation);
  const std::size_t controls =
      static_cast<std::size_t>(gate.number_of_controls());
  const std::size_t targets = qubits.size() - controls;
  Symbol target_symbol = Symbol::kBox;
  if (controls > 0 && targets == 1 && gate.target_name() == "X") {
    target_symbol = Symbol::kTargetX;
  } else if (targets == 2 && gate.target_name() == "SWAP") {
    target_symbol = Symbol::kSwap;
  }
  if (controls > 0) element.label = gate.TargetLabel();
  for (std::size_t i = 0; i < qubits.size(); ++i) {
    element.cells.push_back(
        {qubits[i], i < controls ? Symbol::kControl : target_symbol});
  }
  element.spans_one_box =
      controls == 0 && targets > 1 && target_symbol == Symbol::kBox;
  return element;
}

std::string CircuitDiagram::InitialStateLabel(int qubit) const {
  const std::size_t index = static_cast<std::size_t>(qubit);
  return index < initial_state_labels_.size() ? initial_state_labels_[index]
                                              : "";
}

// ============================================================== Text

std::string CircuitDiagram::ToText() const {
  if (number_of_qubits_ == 0) return "(no qubits)\n";

  // Each qubit uses three lines: box tops, the wire, box bottoms.
  const std::size_t qubit_count = static_cast<std::size_t>(number_of_qubits_);
  std::vector<std::string> lines(3 * qubit_count);
  auto line = [&lines](int q, int part) -> std::string& {
    return lines[3 * static_cast<std::size_t>(q) +
                 static_cast<std::size_t>(part)];
  };

  // Left labels: "q0 |0⟩".
  std::vector<std::string> names;
  std::size_t prefix_width = 0;
  for (int q = 0; q < number_of_qubits_; ++q) {
    std::string name = "q" + std::to_string(q);
    const std::string initial = StripMarkup(InitialStateLabel(q));
    if (!initial.empty()) name += " " + initial;
    prefix_width = std::max(prefix_width, DisplayWidth(name));
    names.push_back(name);
  }
  for (int q = 0; q < number_of_qubits_; ++q) {
    const std::string& name = names[static_cast<std::size_t>(q)];
    line(q, 0) = std::string(prefix_width + 2, ' ');
    line(q, 1) =
        name + std::string(prefix_width - DisplayWidth(name), ' ') + " ─";
    line(q, 2) = std::string(prefix_width + 2, ' ');
  }

  // Box edge such as "┌──┴──┐"; `junction` replaces the middle.
  auto box_edge = [](std::size_t width, const std::string& left,
                     const std::string& right, const std::string& junction) {
    std::string edge = left;
    for (std::size_t i = 1; i + 1 < width; ++i) {
      edge += (i == width / 2 && !junction.empty()) ? junction : "─";
    }
    return edge + right;
  };
  // Label shown in a per-qubit box or meter.
  auto cell_label = [](const Element& element, const Cell& cell) {
    if (cell.symbol == Symbol::kMeter && element.caption.empty()) return "M";
    return element.label.c_str();
  };

  for (const Column& column : columns_) {
    if (column.is_pause_barrier) {
      for (int q = 0; q < number_of_qubits_; ++q) {
        line(q, 0) += " ░ ";
        line(q, 1) += "─░─";
        line(q, 2) += " ░ ";
      }
      continue;
    }

    // Natural (odd) width of every element; the column takes the max.
    std::size_t width = 1;
    for (const Element& element : column.elements) {
      if (element.spans_one_box) {
        width = std::max(width, TextBoxWidth(element.label));
        continue;
      }
      for (const Cell& cell : element.cells) {
        if (cell.symbol == Symbol::kBox || cell.symbol == Symbol::kMeter) {
          width = std::max(width, TextBoxWidth(cell_label(element, cell)));
        }
      }
    }

    // Defaults: blank above and below, plain wire in the middle.
    std::vector<std::string> pieces(3 * qubit_count);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      pieces[i] = i % 3 == 1 ? Repeat("─", width) : std::string(width, ' ');
    }
    auto piece = [&pieces](int q, int part) -> std::string& {
      return pieces[3 * static_cast<std::size_t>(q) +
                    static_cast<std::size_t>(part)];
    };

    for (const Element& element : column.elements) {
      const int lowest = element.lowest_qubit;
      const int highest = element.highest_qubit;

      if (element.spans_one_box) {
        // One tall box; the label sits on the middle row, and wires of
        // qubits the operation acts on enter it with ┤ ├.
        const std::size_t box_width = TextBoxWidth(element.label);
        const std::string blank(box_width - 2, ' ');
        const int label_row = (lowest + highest) / 2;
        for (int q = lowest; q <= highest; ++q) {
          const bool acted_on = std::any_of(
              element.cells.begin(), element.cells.end(),
              [q](const Cell& cell) { return cell.qubit == q; });
          const std::string inside =
              q == label_row ? Centered(element.label, box_width - 2, " ")
                             : blank;
          piece(q, 0) = Centered(q == lowest
                                     ? box_edge(box_width, "┌", "┐", "")
                                     : "│" + blank + "│",
                                 width, " ");
          piece(q, 1) = Centered((acted_on ? "┤" : "│") + inside +
                                     (acted_on ? "├" : "│"),
                                 width, "─");
          piece(q, 2) = Centered(q == highest
                                     ? box_edge(box_width, "└", "┘", "")
                                     : "│" + blank + "│",
                                 width, " ");
        }
        continue;
      }

      for (int q = lowest; q <= highest; ++q) {
        const bool up = element.connects_cells && q > lowest;
        const bool down = element.connects_cells && q < highest;
        auto cell = std::find_if(
            element.cells.begin(), element.cells.end(),
            [q](const Cell& candidate) { return candidate.qubit == q; });
        if (cell == element.cells.end()) {
          if (element.connects_cells) {  // Connector crosses this wire.
            piece(q, 0) = Centered("│", width, " ");
            piece(q, 1) = Centered("┼", width, "─");
            piece(q, 2) = Centered("│", width, " ");
          }
          continue;
        }
        if (cell->symbol == Symbol::kBox || cell->symbol == Symbol::kMeter) {
          const std::string label = cell_label(element, *cell);
          const std::size_t box_width = TextBoxWidth(label);
          piece(q, 0) = Centered(
              box_edge(box_width, "┌", "┐", up ? "┴" : ""), width, " ");
          const std::string inside = Centered(label, box_width - 2, " ");
          piece(q, 1) = Centered("┤" + inside + "├", width, "─");
          piece(q, 2) = Centered(
              box_edge(box_width, "└", "┘", down ? "┬" : ""), width, " ");
          continue;
        }
        const char* symbol = cell->symbol == Symbol::kControl   ? "●"
                             : cell->symbol == Symbol::kTargetX ? "⊕"
                                                                : "×";
        piece(q, 0) = Centered(up ? "│" : " ", width, " ");
        piece(q, 1) = Centered(symbol, width, "─");
        piece(q, 2) = Centered(down ? "│" : " ", width, " ");
      }
    }

    for (int q = 0; q < number_of_qubits_; ++q) {
      line(q, 0) += piece(q, 0) + "  ";
      line(q, 1) += piece(q, 1) + "──";
      line(q, 2) += piece(q, 2) + "  ";
    }
  }

  // Trim trailing spaces and drop lines that are entirely blank.
  std::string text;
  for (std::string& row : lines) {
    while (!row.empty() && row.back() == ' ') row.pop_back();
    if (!row.empty()) text += row + "\n";
  }
  return text;
}

// =============================================================== PDF

bool CircuitDiagram::WritePdf(const std::string& path) const {
  // Left labels: "q_{0}" plus the initial state, e.g. "q_{0}  |0⟩".
  std::vector<std::string> left_labels;
  double left_label_width = 0.0;
  for (int q = 0; q < number_of_qubits_; ++q) {
    std::string label = "q_{" + std::to_string(q) + "}";
    const std::string initial = InitialStateLabel(q);
    if (!initial.empty()) label += "  " + initial;
    left_label_width =
        std::max(left_label_width, MarkupWidth(label, kFontSize));
    left_labels.push_back(label);
  }

  // Width a single-row box needs for `markup`.
  auto box_width = [](const std::string& markup) {
    return std::max(kBoxHeight,
                    MarkupWidth(markup, kFontSize) + 2 * kBoxPadding);
  };
  // Width an element needs, in points.
  auto element_width = [&box_width](const Element& element) {
    double width = 2 * kTargetRadius + 4;
    for (const Cell& cell : element.cells) {
      if (cell.symbol == Symbol::kMeter) {
        width = std::max({width, kMeterWidth,
                          MarkupWidth(element.caption, kCaptionFontSize)});
      } else if (cell.symbol == Symbol::kBox) {
        width = std::max(width, box_width(ToMathMarkup(element.label)));
      }
    }
    return width;
  };

  // Horizontal layout.
  std::vector<double> column_widths;
  for (const Column& column : columns_) {
    double width = column.is_pause_barrier ? 2.0 : 0.0;
    for (const Element& element : column.elements) {
      width = std::max(width, element_width(element));
    }
    column_widths.push_back(width);
  }
  const double wires_start = kMargin + left_label_width + 6.0;
  std::vector<double> centers;
  double x = wires_start + kColumnGap;
  for (double width : column_widths) {
    centers.push_back(x + width / 2.0);
    x += width + kColumnGap;
  }
  const double wires_end = x;
  const double page_width = wires_end + kMargin;
  const double page_height =
      2 * kMargin + kTopSpace + kBoxHeight +
      kRowSpacing * std::max(0, number_of_qubits_ - 1);
  const double first_wire_y =
      page_height - kMargin - kTopSpace - kBoxHeight / 2.0;
  auto wire_y = [first_wire_y](int qubit) {
    return first_wire_y - kRowSpacing * qubit;
  };

  PdfCanvas canvas;
  canvas.SetStroke(0, 0, 0, kLineWidth);
  canvas.SetFill(0, 0, 0);

  // Wires and their labels (right-aligned against the wire start).
  for (int q = 0; q < number_of_qubits_; ++q) {
    const std::string& label = left_labels[static_cast<std::size_t>(q)];
    canvas.Line(wires_start, wire_y(q), wires_end, wire_y(q));
    canvas.MathText(label,
                    wires_start - 6.0 - MarkupWidth(label, kFontSize),
                    wire_y(q) - 0.33 * kFontSize, kFontSize);
  }

  // White box centered at (center, y) with a math label inside.
  auto labeled_box = [&canvas](double center, double y, double width,
                               double height, const std::string& markup) {
    canvas.SetFill(1, 1, 1);
    canvas.Box(center - width / 2.0, y - height / 2.0, width, height);
    canvas.SetFill(0, 0, 0);
    canvas.CenteredMathText(markup, center, y, kFontSize);
  };
  // Meter (dial and needle) in a box centered at (center, y), with an
  // optional observable caption above it.
  auto meter = [&canvas](double center, double y, double height,
                         const std::string& caption) {
    canvas.SetFill(1, 1, 1);
    canvas.Box(center - kMeterWidth / 2.0, y - height / 2.0, kMeterWidth,
               height);
    const double pivot_y = y - kBoxHeight * 0.28;
    const double radius = kBoxHeight * 0.42;
    canvas.UpperSemicircle(center, pivot_y, radius);
    canvas.Line(center, pivot_y, center + radius * 0.7,
                pivot_y + radius * 1.1);
    canvas.SetFill(0, 0, 0);
    if (!caption.empty()) {
      canvas.CenteredMathText(caption, center,
                              y + height / 2.0 + kCaptionFontSize * 0.8,
                              kCaptionFontSize);
    }
  };

  for (std::size_t c = 0; c < columns_.size(); ++c) {
    const Column& column = columns_[c];
    const double center = centers[c];
    if (column.is_pause_barrier) {
      canvas.SetStroke(0.85, 0.1, 0.1, 0.9);
      canvas.SetDash(true);
      canvas.Line(center, wire_y(0) + kBoxHeight / 2.0 + 4, center,
                  wire_y(number_of_qubits_ - 1) - kBoxHeight / 2.0 - 4);
      canvas.SetDash(false);
      canvas.SetStroke(0, 0, 0, kLineWidth);
      continue;
    }
    for (const Element& element : column.elements) {
      const std::string markup = ToMathMarkup(element.label);

      if (element.spans_one_box) {
        const double top = wire_y(element.lowest_qubit) + kBoxHeight / 2.0;
        const double bottom =
            wire_y(element.highest_qubit) - kBoxHeight / 2.0;
        const double middle = (top + bottom) / 2.0;
        if (element.is_meter) {
          meter(center, middle, top - bottom, element.caption);
        } else {
          labeled_box(center, middle, box_width(markup), top - bottom,
                      markup);
        }
        continue;
      }

      // Connector first, so symbols are drawn on top of it.
      if (element.connects_cells &&
          element.lowest_qubit != element.highest_qubit) {
        canvas.Line(center, wire_y(element.lowest_qubit), center,
                    wire_y(element.highest_qubit));
      }
      for (const Cell& cell : element.cells) {
        const double y = wire_y(cell.qubit);
        switch (cell.symbol) {
          case Symbol::kControl:
            canvas.Circle(center, y, kControlRadius, /*filled_only=*/true);
            break;
          case Symbol::kTargetX:
            canvas.SetFill(1, 1, 1);
            canvas.Circle(center, y, kTargetRadius, /*filled_only=*/false);
            canvas.SetFill(0, 0, 0);
            canvas.Line(center - kTargetRadius, y, center + kTargetRadius,
                        y);
            canvas.Line(center, y - kTargetRadius, center,
                        y + kTargetRadius);
            break;
          case Symbol::kSwap:
            canvas.Line(center - kSwapHalfSize, y - kSwapHalfSize,
                        center + kSwapHalfSize, y + kSwapHalfSize);
            canvas.Line(center - kSwapHalfSize, y + kSwapHalfSize,
                        center + kSwapHalfSize, y - kSwapHalfSize);
            break;
          case Symbol::kBox:
            labeled_box(center, y, box_width(markup), kBoxHeight, markup);
            break;
          case Symbol::kMeter:
            meter(center, y, kBoxHeight, element.caption);
            break;
        }
      }
    }
  }
  return WriteFile(path, BuildPdfDocument(canvas.contents(), page_width,
                                          page_height));
}

// ============================================================= LaTeX

bool CircuitDiagram::WriteLatex(const std::string& path) const {
  // grid[q][c]: quantikz command for wire q in column c.
  const std::size_t wire_count = static_cast<std::size_t>(number_of_qubits_);
  std::vector<std::vector<std::string>> grid(
      wire_count, std::vector<std::string>(columns_.size(), "\\qw"));

  for (std::size_t c = 0; c < columns_.size(); ++c) {
    const Column& column = columns_[c];
    if (column.is_pause_barrier) {
      grid[0][c] = "\\qw \\slice[style=red]{}";
      continue;
    }
    for (const Element& element : column.elements) {
      const std::string label = ToLatexMath(ToMathMarkup(element.label));
      const std::string caption = ToLatexMath(element.caption);
      if (element.spans_one_box) {
        const int span = element.highest_qubit - element.lowest_qubit + 1;
        grid[static_cast<std::size_t>(element.lowest_qubit)][c] =
            element.is_meter
                ? "\\gate[wires=" + std::to_string(span) +
                      "]{\\mathrm{M}_{" + caption + "}}"
                : "\\gate[wires=" + std::to_string(span) + "]{" + label +
                      "}";
        for (int q = element.lowest_qubit + 1; q <= element.highest_qubit;
             ++q) {
          grid[static_cast<std::size_t>(q)][c] = "";  // Covered by the box.
        }
        continue;
      }
      // Controls point at the first target's wire.
      int anchor = element.cells.back().qubit;
      for (const Cell& cell : element.cells) {
        if (cell.symbol != Symbol::kControl) {
          anchor = cell.qubit;
          break;
        }
      }
      bool first_swap = true;
      for (const Cell& cell : element.cells) {
        std::string& entry = grid[static_cast<std::size_t>(cell.qubit)][c];
        switch (cell.symbol) {
          case Symbol::kControl:
            entry = "\\ctrl{" + std::to_string(anchor - cell.qubit) + "}";
            break;
          case Symbol::kTargetX:
            entry = "\\targ{}";
            break;
          case Symbol::kSwap:
            if (first_swap) {
              const int other = element.cells.back().qubit;
              entry = "\\swap{" + std::to_string(other - cell.qubit) + "}";
              first_swap = false;
            } else {
              entry = "\\targX{}";
            }
            break;
          case Symbol::kBox:
            entry = "\\gate{" + label + "}";
            break;
          case Symbol::kMeter:
            entry = "\\meter{" + caption + "}";
            break;
        }
      }
    }
  }

  std::string latex =
      "% Generated by the quantum simulator. Compile with pdflatex.\n"
      "\\documentclass[border=6pt]{standalone}\n"
      "\\usepackage{tikz}\n"
      "\\usetikzlibrary{quantikz}\n"
      "\\begin{document}\n"
      "\\begin{quantikz}\n";
  for (std::size_t q = 0; q < wire_count; ++q) {
    std::string left = "q_{" + std::to_string(q) + "}";
    const std::string initial = InitialStateLabel(static_cast<int>(q));
    if (!initial.empty()) left += "\\ " + ToLatexMath(initial);
    latex += "  \\lstick{$" + left + "$}";
    for (const std::string& entry : grid[q]) latex += " & " + entry;
    latex += " & \\qw";
    latex += q + 1 < wire_count ? " \\\\\n" : "\n";
  }
  latex += "\\end{quantikz}\n\\end{document}\n";
  return WriteFile(path, latex);
}

}  // namespace quantum
