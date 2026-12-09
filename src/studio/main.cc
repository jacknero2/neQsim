// neQsim Studio, the desktop application.
//
//   neqsim-studio [file.nqs]
//   neqsim-studio file.nqs --run --tab Results --screenshot out.png
//   neqsim-studio file.nqs --action step --action step --screenshot out.png
//
// --screenshot renders the window to an image and quits (with --run, after
// the run finishes); it is used to check the interface and for the user
// guide's figures, and works without a display (QT_QPA_PLATFORM=offscreen).

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QTimer>

#include "app/build_info.h"
#include "gui/main_window.h"

namespace {

// macOS hands over files double-clicked in the Finder (or dropped on the
// Dock icon) as events, not as command-line arguments.
class FileOpenFilter : public QObject {
 public:
  explicit FileOpenFilter(neqsim::gui::MainWindow* window) : window_(window) {}

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::FileOpen) {
      const QString path = static_cast<QFileOpenEvent*>(event)->file();
      if (!path.isEmpty()) window_->OpenFile(path);
      return true;
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  neqsim::gui::MainWindow* window_;
};

}  // namespace

int main(int argc, char* argv[]) {
  QApplication application(argc, argv);
  QApplication::setApplicationName(QStringLiteral("neQsim Studio"));
  QApplication::setOrganizationName(QStringLiteral("neQsim"));
  QApplication::setApplicationVersion(QString::fromStdString(neqsim::CurrentBuildInfo().version));

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Quantum circuit and annealing simulator"));
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Program to open (.nqs or .qasm)"));
  const QCommandLineOption screenshot(QStringLiteral("screenshot"),
                                      QStringLiteral("Save the window as an image and quit."),
                                      QStringLiteral("image"));
  const QCommandLineOption run(QStringLiteral("run"), QStringLiteral("Run the program after opening it."));
  const QCommandLineOption tab(QStringLiteral("tab"), QStringLiteral("Show this tab."),
                               QStringLiteral("name"));
  const QCommandLineOption size(QStringLiteral("size"), QStringLiteral("Window size, e.g. 1400x860."),
                                QStringLiteral("size"));
  const QCommandLineOption action(
      QStringLiteral("action"),
      QStringLiteral("Do this after opening (repeatable): step, spectrum, watch, select:<n>, "
                     "expand, fold, start-page, qubo, tour, tour-next, reference:<page or words>."),
      QStringLiteral("action"));
  const QCommandLineOption delay(QStringLiteral("delay"),
                                 QStringLiteral("Milliseconds to wait before the screenshot."),
                                 QStringLiteral("milliseconds"), QStringLiteral("400"));
  parser.addOptions({screenshot, run, tab, size, action, delay});
  parser.process(application);

  // Dividers between panes (and around the side panels) wide enough to
  // grab, visible, and highlighted under the pointer.
  application.setStyleSheet(QStringLiteral(
      "QSplitter::handle { background: #e4e7ec; }"
      "QSplitter::handle:horizontal { width: 7px; }"
      "QSplitter::handle:vertical { height: 7px; }"
      "QSplitter::handle:hover, QSplitter::handle:pressed { background: #8fb0e8; }"
      "QMainWindow::separator { background: #e4e7ec; width: 7px; height: 7px; }"
      "QMainWindow::separator:hover { background: #8fb0e8; }"));

  QIcon icon(QStringLiteral(":/icons/neqsim-studio.svg"));
  icon.addFile(QStringLiteral(":/icons/neqsim-studio-256.png"));
  QApplication::setWindowIcon(icon);
  QApplication::setDesktopFileName(QStringLiteral("org.neqsim.studio"));

  neqsim::gui::MainWindow window;
  FileOpenFilter file_open_filter(&window);
  application.installEventFilter(&file_open_filter);
  if (parser.isSet(size)) {
    const QStringList parts = parser.value(size).split('x');
    if (parts.size() == 2) window.resize(parts[0].toInt(), parts[1].toInt());
  }
  if (!parser.positionalArguments().isEmpty()) {
    window.OpenFile(parser.positionalArguments().front());
  }
  window.show();

  auto finish = [&] {
    if (parser.isSet(tab)) window.ShowTab(parser.value(tab));
    // Actions run one after another, half a second apart.
    const QStringList actions = parser.values(action);
    for (int i = 0; i < actions.size(); ++i) {
      QTimer::singleShot(500 * i, &window, [&window, name = actions[i]] { window.PerformAction(name); });
    }
    if (parser.isSet(screenshot)) {
      // Let layouts (and actions) settle before grabbing.
      QTimer::singleShot(500 * static_cast<int>(actions.size()) + parser.value(delay).toInt(), &window, [&] {
        const QString path = parser.value(screenshot);
        window.grab().save(path);
        // Other open windows (the reference manual) next to it, as
        // <name>-2.png, <name>-3.png, ...
        int number = 2;
        for (QWidget* widget : QApplication::topLevelWidgets()) {
          if (widget == &window || !widget->isVisible() || !widget->isWindow()) continue;
          const QFileInfo info(path);
          widget->grab().save(info.path() + "/" + info.completeBaseName() +
                              QStringLiteral("-%1.").arg(number++) + info.suffix());
        }
        window.CloseWithoutSaving();
        QApplication::quit();
      });
    }
  };
  // First launch: the guided tour, except when scripted.
  if (!parser.isSet(screenshot) && parser.values(action).isEmpty()) window.ShowAtStartup();
  if (parser.isSet(run)) {
    window.RunWhenReady(finish);
  } else {
    QTimer::singleShot(800, &window, finish);  // After the first preview.
  }
  return QApplication::exec();
}
