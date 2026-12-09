#include "gui/tour.h"

#include <algorithm>

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

namespace neqsim::gui {

namespace {

constexpr int kCardWidth = 380;
constexpr int kGap = 14;     // Between the target and the card.
constexpr int kMargin = 8;   // Between the card and the window's edge.
constexpr int kFollowMilliseconds = 500;
const QColor kHighlight(255, 177, 59);  // The icon's state-vector orange.

}  // namespace

Tour::Tour(QWidget* window, std::vector<Step> steps)
    : QWidget(window), window_(window), steps_(std::move(steps)) {
  // Clicks go through to the window, so every step can be tried.
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setGeometry(window_->rect());
  window_->installEventFilter(this);

  card_ = new QFrame(window_);
  card_->setObjectName(QStringLiteral("tourCard"));
  card_->setStyleSheet(QStringLiteral(
      "#tourCard { background: white; border: 2px solid #ffb13b; border-radius: 10px; }"
      "#tourCard QLabel { color: #1b1b1b; background: transparent; }"));
  card_->setFixedWidth(kCardWidth);
  auto* layout = new QVBoxLayout(card_);
  layout->setContentsMargins(16, 14, 16, 12);
  layout->setSpacing(8);
  title_ = new QLabel(card_);
  QFont title_font = title_->font();
  title_font.setBold(true);
  title_font.setPointSizeF(title_font.pointSizeF() * 1.2);
  title_->setFont(title_font);
  title_->setWordWrap(true);
  layout->addWidget(title_);
  text_ = new QLabel(card_);
  text_->setWordWrap(true);
  text_->setTextFormat(Qt::RichText);
  layout->addWidget(text_);
  auto* buttons = new QHBoxLayout;
  auto* skip = new QPushButton(QStringLiteral("End tour"), card_);
  skip->setFlat(true);
  skip->setToolTip(QStringLiteral("Help > Guided tour starts it again (Esc)"));
  counter_ = new QLabel(card_);
  counter_->setStyleSheet(QStringLiteral("color: #777;"));
  back_ = new QPushButton(QStringLiteral("Back"), card_);
  next_ = new QPushButton(QStringLiteral("Next"), card_);
  next_->setDefault(true);
  buttons->addWidget(skip);
  buttons->addStretch(1);
  buttons->addWidget(counter_);
  buttons->addSpacing(8);
  buttons->addWidget(back_);
  buttons->addWidget(next_);
  layout->addLayout(buttons);
  connect(skip, &QPushButton::clicked, this, [this] { End(false); });
  connect(back_, &QPushButton::clicked, this, [this] { ShowStep(index_ - 1); });
  connect(next_, &QPushButton::clicked, this, &Tour::Next);
  auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), card_);
  escape->setContext(Qt::WindowShortcut);
  connect(escape, &QShortcut::activated, this, [this] { End(false); });

  // A backstop: events catch every change that matters as it happens.
  follow_timer_.setInterval(kFollowMilliseconds);
  connect(&follow_timer_, &QTimer::timeout, this, &Tour::Reposition);
  hide();
  card_->hide();
}

void Tour::Start() {
  show();
  raise();
  card_->show();
  card_->raise();
  follow_timer_.start();
  ShowStep(0);
}

void Tour::Next() {
  if (index_ + 1 >= static_cast<int>(steps_.size())) {
    End(true);
  } else {
    ShowStep(index_ + 1);
  }
}

void Tour::ShowStep(int index) {
  if (index < 0 || index >= static_cast<int>(steps_.size())) return;
  index_ = index;
  const Step& step = steps_[static_cast<std::size_t>(index)];
  if (step.enter) step.enter();
  title_->setText(step.title);
  text_->setText(step.text);
  counter_->setText(QStringLiteral("%1 of %2").arg(index + 1).arg(steps_.size()));
  back_->setEnabled(index > 0);
  next_->setText(index + 1 == static_cast<int>(steps_.size()) ? QStringLiteral("Finish")
                                                               : QStringLiteral("Next"));
  target_ = step.target ? step.target() : nullptr;
  WatchTarget();
  highlighted_ = QRect();
  Reposition();
  next_->setFocus();
}

void Tour::WatchTarget() {
  for (const QPointer<QWidget>& widget : watched_) {
    if (widget && widget != window_) widget->removeEventFilter(this);
  }
  watched_.clear();
  for (QWidget* widget = target_; widget && widget != window_; widget = widget->parentWidget()) {
    widget->installEventFilter(this);
    watched_.emplace_back(widget);
  }
}

void Tour::End(bool completed) {
  follow_timer_.stop();
  target_ = nullptr;
  WatchTarget();
  window_->removeEventFilter(this);
  card_->hide();
  hide();
  Q_EMIT Finished(completed);
  card_->deleteLater();
  deleteLater();
}

QRect Tour::TargetRect() const {
  if (!target_ || !target_->isVisible()) return QRect();
  const QPoint top_left = target_->mapTo(window_, QPoint(0, 0));
  return QRect(top_left, target_->size()).intersected(window_->rect());
}

void Tour::Reposition() {
  if (index_ < 0) return;
  setGeometry(window_->rect());
  const QRect target = TargetRect();
  card_->adjustSize();
  const QSize size(kCardWidth, card_->heightForWidth(kCardWidth) > 0
                                   ? card_->heightForWidth(kCardWidth)
                                   : card_->sizeHint().height());
  const QRect bounds = window_->rect().adjusted(kMargin, kMargin, -kMargin, -kMargin);
  QPoint position = bounds.center() - QPoint(size.width() / 2, size.height() / 2);
  if (!target.isEmpty()) {
    // Beside the target where there is room: right, left, below, above;
    // otherwise over its lower right corner.
    auto clamp_y = [&](int y) {
      return std::clamp(y, bounds.top(), std::max(bounds.top(), bounds.bottom() - size.height()));
    };
    auto clamp_x = [&](int x) {
      return std::clamp(x, bounds.left(), std::max(bounds.left(), bounds.right() - size.width()));
    };
    if (target.right() + kGap + size.width() <= bounds.right()) {
      position = QPoint(target.right() + kGap, clamp_y(target.top()));
    } else if (target.left() - kGap - size.width() >= bounds.left()) {
      position = QPoint(target.left() - kGap - size.width(), clamp_y(target.top()));
    } else if (target.bottom() + kGap + size.height() <= bounds.bottom()) {
      position = QPoint(clamp_x(target.left()), target.bottom() + kGap);
    } else if (target.top() - kGap - size.height() >= bounds.top()) {
      position = QPoint(clamp_x(target.left()), target.top() - kGap - size.height());
    } else {
      position = QPoint(clamp_x(target.right() - size.width() - kGap),
                        clamp_y(target.bottom() - size.height() - kGap));
    }
  }
  card_->setGeometry(QRect(position, size));
  card_->raise();
  if (target != highlighted_) {
    highlighted_ = target;
    update();
  }
}

bool Tour::eventFilter(QObject* watched, QEvent* event) {
  switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Move:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::LayoutRequest:
      if (watched == window_ || watched->isWidgetType()) Reposition();
      break;
    default:
      break;
  }
  return QWidget::eventFilter(watched, event);
}

void Tour::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  // Dim everything but the target.
  QPainterPath dimmed;
  dimmed.addRect(rect());
  if (!highlighted_.isEmpty()) {
    QPainterPath hole;
    hole.addRoundedRect(QRectF(highlighted_).adjusted(-4, -4, 4, 4), 6, 6);
    dimmed = dimmed.subtracted(hole);
  }
  painter.fillPath(dimmed, QColor(10, 20, 40, 95));
  if (!highlighted_.isEmpty()) {
    painter.setPen(QPen(kHighlight, 3.0));
    painter.drawRoundedRect(QRectF(highlighted_).adjusted(-4, -4, 4, 4), 6, 6);
  }
}

}  // namespace neqsim::gui
