// A guided tour of the window: a card beside each part of the interface in
// turn, with the rest of the window dimmed. The window stays usable while
// the tour runs, so each step can be tried out. Shown on first launch;
// Help > Guided tour starts it again.
#ifndef NEQSIM_GUI_TOUR_H_
#define NEQSIM_GUI_TOUR_H_

#include <functional>
#include <vector>

#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>
#include <QWidget>

class QFrame;
class QLabel;
class QPushButton;

namespace neqsim::gui {

class Tour : public QWidget {
  Q_OBJECT

 public:
  struct Step {
    QString title;
    QString text;  // Rich text.
    // The widget to point at; null (or a null result) centres the card
    // and highlights nothing.
    std::function<QWidget*()> target;
    // Run when the step is shown (open an example, switch tabs, ...).
    std::function<void()> enter;
  };

  // Covers `window`, which owns the tour.
  Tour(QWidget* window, std::vector<Step> steps);

  void Start();
  // Moves on, as the Next button does (also for scripted runs).
  void Next();
  int current_step() const { return index_; }

 Q_SIGNALS:
  // `completed`: the last step was reached and finished, not skipped.
  void Finished(bool completed);

 protected:
  void paintEvent(QPaintEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void ShowStep(int index);
  void End(bool completed);
  // Where the current target is, in the window's coordinates; empty for
  // none.
  QRect TargetRect() const;
  // Follows the target as the layout changes.
  void Reposition();
  // Watches the target and every widget containing it, so the highlight
  // moves the moment any of them is resized or moved (dragging a panel's
  // edge resizes the panel, not the window).
  void WatchTarget();

  QWidget* window_;
  std::vector<Step> steps_;
  int index_ = -1;
  QPointer<QWidget> target_;
  std::vector<QPointer<QWidget>> watched_;
  QRect highlighted_;
  QTimer follow_timer_;

  QFrame* card_;
  QLabel* title_;
  QLabel* text_;
  QLabel* counter_;
  QPushButton* back_;
  QPushButton* next_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_TOUR_H_
