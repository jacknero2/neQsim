#include "gui/main_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProgressBar>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QSvgGenerator>
#include <QTabWidget>
#include <QTableWidget>
#include <QHeaderView>
#include <QTextBlock>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "app/build_info.h"
#include "app/exporters.h"
#include "app/parser.h"
#include "app/platform.h"
#include "app/run_record.h"
#include "gui/annealing_view.h"
#include "gui/circuit_view.h"
#include "gui/code_editor.h"
#include "gui/compare_view.h"
#include "gui/dialogs.h"
#include "gui/inspector.h"
#include "gui/project_panel.h"
#include "gui/qubo_dialog.h"
#include "gui/reference.h"
#include "gui/results_view.h"
#include "gui/start_page.h"
#include "gui/state_view.h"
#include "gui/tour.h"
#include "gui/update_checker.h"

namespace neqsim::gui {

namespace {

constexpr int kPreviewDelayMilliseconds = 300;
constexpr int kMaximumRecentFiles = 10;
// Runs estimated to take longer than this ask before starting.
constexpr double kLongRunSeconds = 60.0;
// Programs estimated to run faster than this are run automatically when
// opened or changed, so every view shows results without pressing F5.
constexpr double kAutomaticRunSeconds = 2.0;

const char kNewFileText[] =
    "neqsim 1\n"
    "# A new program. F5 runs it; F10 steps from pause to pause.\n"
    "# F1 opens the reference manual: nqs(5) lists everything a file can contain.\n"
    "qubits 2\n"
    "\n"
    "circuit {\n"
    "  h q[0]\n"
    "  cx q[0], q[1]\n"
    "  pause \"entangled\"\n"
    "}\n"
    "\n"
    "measure q shots 1000\n";

// Brace depth at `position`, ignoring comments and strings.
int BraceDepth(const QString& text, int position) {
  int depth = 0;
  for (int i = 0; i < position && i < text.size(); ++i) {
    const QChar character = text[i];
    if (character == '"') {
      const int end = static_cast<int>(text.indexOf('"', i + 1));
      i = end < 0 ? static_cast<int>(text.size()) : end;
    } else if (character == '#' ||
               (character == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
      const int end = static_cast<int>(text.indexOf('\n', i));
      i = end < 0 ? static_cast<int>(text.size()) : end;
    } else if (character == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      const int end = static_cast<int>(text.indexOf(QStringLiteral("*/"), i + 2));
      i = end < 0 ? static_cast<int>(text.size()) : end + 1;
    } else if (character == '{') {
      ++depth;
    } else if (character == '}') {
      --depth;
    }
  }
  return depth;
}

// Position just after the brace that closes the block open at `position`.
int EndOfBlock(const QString& text, int position) {
  const int depth = BraceDepth(text, position);
  for (int i = position; i < text.size(); ++i) {
    if (text[i] == '}' && BraceDepth(text, i) == depth) return i + 1;
  }
  return static_cast<int>(text.size());
}

QString Indentation(const QString& line) {
  QString indent;
  for (const QChar character : line) {
    if (character != ' ' && character != '\t') break;
    indent += character;
  }
  return indent;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      preview_watcher_(new QFutureWatcher<Preview>(this)),
      controller_(new RunController(this)),
      updates_(new UpdateChecker(this)) {
  BuildLayout();
  BuildActions();
  ConnectSignals();
  preview_timer_.setSingleShot(true);
  preview_timer_.setInterval(kPreviewDelayMilliseconds);
  connect(&preview_timer_, &QTimer::timeout, this, &MainWindow::StartPreview);

  QSettings settings;
  restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray());
  restoreState(settings.value(QStringLiteral("window/state")).toByteArray());
  if (!settings.contains(QStringLiteral("window/geometry")) && screen()) {
    // First launch: most of the screen it opens on, whatever its size.
    resize(screen()->availableGeometry().size() * 0.85);
  }
  NewFile();
}

// ------------------------------------------------------------------ layout

namespace {

// `page` in a scroll area: when the window is narrower than the page's
// content needs, the page scrolls instead of pushing the window past the
// screen (or a tiling window manager's tile), so every pane stays visible.
// `characters` average characters of `widget`'s font, in pixels: minimum
// widths follow the font in use (its size, the screen's density, the
// user's settings) instead of being fixed numbers of pixels.
int CharacterWidths(const QWidget* widget, int characters) {
  return widget->fontMetrics().averageCharWidth() * characters;
}

// Whether the desktop is a tiling window manager, which draws no window
// buttons of its own (i3, sway and the like).
bool TilingWindowManager() {
  static const QStringList kTiling = {QStringLiteral("i3"),     QStringLiteral("sway"),
                                      QStringLiteral("hyprland"), QStringLiteral("bspwm"),
                                      QStringLiteral("awesome"),  QStringLiteral("dwm"),
                                      QStringLiteral("xmonad"),   QStringLiteral("qtile"),
                                      QStringLiteral("herbstluftwm"), QStringLiteral("river")};
  const QString desktop = (qEnvironmentVariable("XDG_CURRENT_DESKTOP") + QLatin1Char(':') +
                           qEnvironmentVariable("DESKTOP_SESSION"))
                              .toLower();
  for (const QString& name : kTiling) {
    if (desktop.split(QRegularExpression(QStringLiteral("[:/]"))).contains(name)) return true;
  }
  return false;
}

QWidget* Scrollable(QWidget* page) {
  auto* scroll = new QScrollArea;
  scroll->setWidget(page);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setMinimumWidth(CharacterWidths(page, 16));
  return scroll;
}

}  // namespace

void MainWindow::BuildLayout() {
  editor_ = new CodeEditor(this);
  // However the window is divided, the file stays readable.
  editor_->setMinimumWidth(CharacterWidths(editor_, 24));

  tabs_ = new QTabWidget(this);
  auto* circuit_page = new QWidget(tabs_);
  auto* circuit_layout = new QVBoxLayout(circuit_page);
  circuit_layout->setContentsMargins(4, 4, 4, 4);
  circuit_layout->setSpacing(4);
  palette_ = new GatePalette(circuit_page);
  circuit_layout->addWidget(palette_);
  auto* diagram_bar = new QHBoxLayout;
  diagram_bar->setContentsMargins(2, 0, 2, 0);
  expand_box_ = new QCheckBox(QStringLiteral("Expand custom gates"), circuit_page);
  expand_box_->setToolTip(QStringLiteral(
      "Draw each call of a gate you defined (gate name a, b { ... }) as the gates it is made "
      "of, framed with its name. The simulator still applies it as one matrix."));
  diagram_bar->addWidget(expand_box_);
  fold_box_ = new QCheckBox(QStringLiteral("Fold loops"), circuit_page);
  fold_box_->setToolTip(QStringLiteral(
      "Draw each for loop once, framed, with an arrow back to its start, instead of every "
      "pass. The simulator still runs every pass."));
  diagram_bar->addWidget(fold_box_);
  diagram_bar->addStretch(1);
  auto add_zoom = [&](const QString& text, const QString& tip, std::function<void()> action) {
    auto* button = new QToolButton(circuit_page);
    button->setText(text);
    button->setToolTip(tip);
    button->setAutoRaise(true);
    connect(button, &QToolButton::clicked, this, action);
    diagram_bar->addWidget(button);
  };
  add_zoom(QStringLiteral("−"), QStringLiteral("Zoom out (Ctrl + wheel)"),
           [this] { circuit_->SetZoom(circuit_->zoom() / 1.25); });
  add_zoom(QStringLiteral("+"), QStringLiteral("Zoom in (Ctrl + wheel)"),
           [this] { circuit_->SetZoom(circuit_->zoom() * 1.25); });
  add_zoom(QStringLiteral("Fit"), QStringLiteral("Fit the diagram to the space available"),
           [this] { circuit_->SetZoom(1.0); });
  circuit_layout->addLayout(diagram_bar);
  circuit_splitter_ = new QSplitter(Qt::Vertical, circuit_page);
  circuit_splitter_->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  diagram_scroll_ = new QScrollArea(circuit_splitter_);
  circuit_ = new CircuitView(diagram_scroll_);
  diagram_scroll_->setWidget(circuit_);
  diagram_scroll_->setWidgetResizable(true);
  diagram_scroll_->setBackgroundRole(QPalette::Base);
  circuit_splitter_->addWidget(diagram_scroll_);
  stepped_state_ = new StateView(circuit_splitter_);
  stepped_state_->ShowPage(QStringLiteral("Probabilities"));
  stepped_state_->hide();
  circuit_splitter_->addWidget(stepped_state_);
  circuit_splitter_->setStretchFactor(0, 1);
  circuit_splitter_->setStretchFactor(1, 1);
  circuit_layout->addWidget(circuit_splitter_, 1);
  tabs_->addTab(Scrollable(circuit_page), QStringLiteral("Circuit"));
  annealing_ = new AnnealingView(tabs_);
  tabs_->addTab(Scrollable(annealing_), QStringLiteral("Annealing"));
  state_ = new StateView(tabs_);
  tabs_->addTab(Scrollable(state_), QStringLiteral("State"));
  results_ = new ResultsView(tabs_);
  tabs_->addTab(Scrollable(results_), QStringLiteral("Results"));
  compare_ = new CompareView(tabs_);
  tabs_->addTab(Scrollable(compare_), QStringLiteral("Compare"));

  auto* splitter = new QSplitter(Qt::Horizontal, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  splitter->addWidget(editor_);
  splitter->addWidget(tabs_);
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 3);
  splitter->setSizes({520, 780});
  setCentralWidget(splitter);

  project_ = new ProjectPanel(this);
  auto* project_dock = new QDockWidget(QStringLiteral("Project"), this);
  project_dock->setObjectName(QStringLiteral("project"));
  project_dock->setWidget(project_);
  // The side panels keep a usable width however the window is divided.
  project_->setMinimumWidth(CharacterWidths(project_, 16));
  addDockWidget(Qt::LeftDockWidgetArea, project_dock);

  inspector_ = new Inspector(this);
  auto* inspector_dock = new QDockWidget(QStringLiteral("Inspector"), this);
  inspector_dock->setObjectName(QStringLiteral("inspector"));
  inspector_dock->setWidget(inspector_);
  inspector_->setMinimumWidth(CharacterWidths(inspector_, 26));
  addDockWidget(Qt::RightDockWidgetArea, inspector_dock);
  // Side panels as a share of the screen the window opens on.
  const int screen_width = screen() ? screen()->availableGeometry().width() : 1400;
  resizeDocks({project_dock, inspector_dock},
              {std::max(project_->minimumWidth(), screen_width / 10),
               std::max(inspector_->minimumWidth(), screen_width * 3 / 20)},
              Qt::Horizontal);

  problems_label_ = new QLabel(this);
  problems_label_->setTextFormat(Qt::RichText);
  estimate_label_ = new QLabel(this);
  estimate_label_->setTextFormat(Qt::RichText);
  // Long messages are cut off rather than widening the window past the
  // screen; the tool tip has the whole text.
  for (QLabel* label : {problems_label_, estimate_label_}) {
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setMinimumWidth(40);
  }
  run_label_ = new QLabel(this);
  progress_ = new QProgressBar(this);
  progress_->setRange(0, 1000);
  progress_->setMaximumWidth(200);
  progress_->setVisible(false);
  stop_button_ = new QToolButton(this);
  stop_button_->setText(QStringLiteral("Stop"));
  stop_button_->setVisible(false);
  statusBar()->addWidget(problems_label_, 2);
  statusBar()->addWidget(estimate_label_, 3);
  statusBar()->addPermanentWidget(run_label_);
  statusBar()->addPermanentWidget(progress_);
  statusBar()->addPermanentWidget(stop_button_);
}

void MainWindow::BuildActions() {
  QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
  QAction* new_action = file->addAction(QStringLiteral("&New…"), this, &MainWindow::ShowStartPage);
  new_action->setShortcut(QKeySequence::New);
  new_action->setToolTip(QStringLiteral("New program, from a QUBO, new or open folder, recent files (Ctrl+N)"));
  QAction* new_program = file->addAction(QStringLiteral("New &program"), this, &MainWindow::NewFile);
  new_program->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
  file->addAction(QStringLiteral("New program from a &QUBO…"), this, &MainWindow::NewFromQubo);
  file->addAction(QStringLiteral("New &folder…"), this, &MainWindow::NewFolder);
  file->addSeparator();
  QAction* open_action = file->addAction(QStringLiteral("&Open…"), this, [this] {
    if (!MaybeSave()) return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open program"), BaseDirectory(),
        QStringLiteral("Programs (*.nqs *.qasm);;neQsim (*.nqs);;OpenQASM (*.qasm);;All files (*)"));
    if (!path.isEmpty()) OpenFile(path);
  });
  open_action->setShortcut(QKeySequence::Open);
  file->addAction(QStringLiteral("Open fol&der…"), this, &MainWindow::OpenFolderDialog);
  recent_menu_ = file->addMenu(QStringLiteral("Open &recent"));
  QAction* save_action = file->addAction(QStringLiteral("&Save"), this, &MainWindow::Save);
  save_action->setShortcut(QKeySequence::Save);
  QAction* save_as_action = file->addAction(QStringLiteral("Save &as…"), this, &MainWindow::SaveAs);
  save_as_action->setShortcut(QKeySequence::SaveAs);
  file->addSeparator();
  QMenu* export_menu = file->addMenu(QStringLiteral("&Export"));
  export_menu->addAction(QStringLiteral("OpenQASM 3…"), this, &MainWindow::ExportQasm);
  export_menu->addAction(QStringLiteral("Expanded neQsim file (loops unrolled)…"), this,
                         &MainWindow::ExportExpanded);
  export_menu->addAction(QStringLiteral("Circuit diagram (PDF, SVG, PNG, quantikz)…"), this,
                         &MainWindow::ExportDiagram);
  file->addSeparator();
  QAction* quit = file->addAction(QStringLiteral("&Quit"), this, &QWidget::close);
  quit->setShortcut(QKeySequence::Quit);

  QMenu* edit = menuBar()->addMenu(QStringLiteral("&Edit"));
  // (Shortcuts are set separately: addAction with a shortcut argument
  // needs Qt 6.3, and Ubuntu 22.04 has 6.2.)
  edit->addAction(QStringLiteral("&Undo"), editor_, &QPlainTextEdit::undo)
      ->setShortcut(QKeySequence::Undo);
  edit->addAction(QStringLiteral("&Redo"), editor_, &QPlainTextEdit::redo)
      ->setShortcut(QKeySequence::Redo);
  edit->addSeparator();
  edit->addAction(QStringLiteral("Zoom diagram in"), this,
                  [this] { circuit_->SetZoom(circuit_->zoom() * 1.25); })
      ->setShortcut(QKeySequence::ZoomIn);
  edit->addAction(QStringLiteral("Zoom diagram out"), this,
                  [this] { circuit_->SetZoom(circuit_->zoom() / 1.25); })
      ->setShortcut(QKeySequence::ZoomOut);

  QMenu* run = menuBar()->addMenu(QStringLiteral("&Run"));
  run_action_ = run->addAction(QStringLiteral("&Run"), this, &MainWindow::Run);
  run_action_->setShortcut(Qt::Key_F5);
  run_action_->setToolTip(QStringLiteral("Run every sweep point (F5)"));
  step_action_ = run->addAction(QStringLiteral("&Step to next pause"), this, &MainWindow::Step);
  step_action_->setShortcut(Qt::Key_F10);
  step_action_->setToolTip(QStringLiteral("Run the first sweep point up to the next pause and show "
                                          "its state (F10)"));
  stop_action_ = run->addAction(QStringLiteral("S&top"), this, &MainWindow::Stop);
  stop_action_->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F5));
  automatic_action_ = run->addAction(QStringLiteral("Run &automatically after changes"));
  automatic_action_->setCheckable(true);
  automatic_action_->setChecked(QSettings().value(QStringLiteral("run/automatic"), true).toBool());
  automatic_action_->setToolTip(QStringLiteral(
      "Programs that take under 2 seconds are run whenever they are opened or edited, so the "
      "results, state and annealing views are always filled in. F5 still makes a saved run."));
  connect(automatic_action_, &QAction::toggled, this, [this](bool on) {
    QSettings().setValue(QStringLiteral("run/automatic"), on);
    if (on) MaybeRunAutomatically();
  });
  run->addSeparator();
  convergence_action_ = run->addAction(QStringLiteral("&Convergence check"), this,
                                       &MainWindow::CheckConvergence);
  convergence_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F5));
  convergence_action_->setToolTip(QStringLiteral(
      "Anneals: rerun with twice the Trotter steps. Circuits: rerun on an independent code path "
      "(scalar kernels, no fusion). Reports whether every metric agrees."));

  QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
  QAction* wrap_action = view->addAction(QStringLiteral("&Wrap long lines"));
  wrap_action->setCheckable(true);
  wrap_action->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Z));
  wrap_action->setToolTip(QStringLiteral("Wrap lines longer than the editor is wide (Alt+Z)"));
  connect(wrap_action, &QAction::toggled, this, [this](bool wrap) {
    editor_->setLineWrapMode(wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    QSettings().setValue(QStringLiteral("editor/wrap"), wrap);
  });
  wrap_action->setChecked(QSettings().value(QStringLiteral("editor/wrap"), true).toBool());
  editor_->setLineWrapMode(wrap_action->isChecked() ? QPlainTextEdit::WidgetWidth
                                                    : QPlainTextEdit::NoWrap);
  // Minimize, maximize and close in the menu bar, for window managers that
  // draw none (tiling ones such as i3); hidden where the system has its own.
  auto* window_buttons = new QWidget(menuBar());
  auto* window_layout = new QHBoxLayout(window_buttons);
  window_layout->setContentsMargins(0, 0, 4, 0);
  window_layout->setSpacing(0);
  auto add_window_button = [&](const QString& glyph, const QString& tip, bool close,
                               std::function<void()> action) {
    auto* button = new QToolButton(window_buttons);
    button->setText(glyph);
    button->setToolTip(tip);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setStyleSheet(
        QStringLiteral("QToolButton { border: none; padding: 2px 12px; font-size: 13px; }"
                       "QToolButton:hover { background: %1; color: %2; }")
            .arg(close ? QStringLiteral("#d93025") : QStringLiteral("#dfe3ea"),
                 close ? QStringLiteral("white") : QStringLiteral("black")));
    connect(button, &QToolButton::clicked, this, action);
    window_layout->addWidget(button);
  };
  add_window_button(QStringLiteral("–"), QStringLiteral("Minimize"), false, [this] { showMinimized(); });
  add_window_button(QStringLiteral("□"), QStringLiteral("Maximize or restore"), false, [this] {
    // A tiling window manager has no "maximized": fill the screen instead.
    if (TilingWindowManager()) {
      isFullScreen() ? showNormal() : showFullScreen();
    } else {
      isMaximized() ? showNormal() : showMaximized();
    }
  });
  add_window_button(QStringLiteral("✕"), QStringLiteral("Close"), true, [this] { close(); });
  menuBar()->setCornerWidget(window_buttons, Qt::TopRightCorner);
  QAction* window_buttons_action = view->addAction(QStringLiteral("&Window buttons in the menu bar"));
  window_buttons_action->setCheckable(true);
  window_buttons_action->setToolTip(QStringLiteral(
      "Minimize, maximize and close at the right of the menu bar, for window managers that "
      "draw no buttons (on by default under tiling ones such as i3)"));
  connect(window_buttons_action, &QAction::toggled, this, [window_buttons](bool on) {
    window_buttons->setVisible(on);
    QSettings().setValue(QStringLiteral("view/window_buttons"), on);
  });
  const bool show_buttons =
      QSettings().value(QStringLiteral("view/window_buttons"), TilingWindowManager()).toBool();
  window_buttons_action->setChecked(show_buttons);
  window_buttons->setVisible(show_buttons);
  view->addSeparator();
  expand_action_ = view->addAction(QStringLiteral("&Expand custom gates"));
  expand_action_->setCheckable(true);
  expand_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
  expand_action_->setToolTip(expand_box_->toolTip());
  connect(expand_action_, &QAction::toggled, this, [this](bool expand) {
    circuit_->SetExpandCustomGates(expand);
    expand_box_->setChecked(expand);
    QSettings().setValue(QStringLiteral("view/expand_custom_gates"), expand);
  });
  connect(expand_box_, &QCheckBox::toggled, expand_action_, &QAction::setChecked);
  expand_action_->setChecked(QSettings().value(QStringLiteral("view/expand_custom_gates"), false).toBool());
  fold_action_ = view->addAction(QStringLiteral("&Fold loops"));
  fold_action_->setCheckable(true);
  fold_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
  fold_action_->setToolTip(fold_box_->toolTip());
  connect(fold_action_, &QAction::toggled, this, [this](bool fold) {
    circuit_->SetFoldLoops(fold);
    fold_box_->setChecked(fold);
    QSettings().setValue(QStringLiteral("view/fold_loops"), fold);
  });
  connect(fold_box_, &QCheckBox::toggled, fold_action_, &QAction::setChecked);
  const bool fold = QSettings().value(QStringLiteral("view/fold_loops"), true).toBool();
  fold_action_->setChecked(fold);
  circuit_->SetFoldLoops(fold);
  fold_box_->setChecked(fold);
  view->addSeparator();
  for (QDockWidget* dock : findChildren<QDockWidget*>()) view->addAction(dock->toggleViewAction());

  QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
  QAction* reference_action =
      help->addAction(QStringLiteral("&Reference manual"), this, [this] { ShowReference(); });
  reference_action->setShortcut(QKeySequence::HelpContents);
  reference_action->setToolTip(QStringLiteral(
      "The manual, searchable. F1 opens the page for the word under the cursor."));
  help->addAction(QStringLiteral("&Guided tour"), this, &MainWindow::StartTour);
  if (UpdateChecker::Available()) {
    help->addAction(QStringLiteral("Check for &updates…"), this, [this] { updates_->CheckNow(); });
  }
  help->addSeparator();
  help->addAction(QStringLiteral("&Metrics"), this, [this] { ShowReference(QStringLiteral("metrics(7)")); });
  help->addSeparator();
  help->addAction(QStringLiteral("&Self-test…"), this, [this] {
    SelfTestDialog dialog(this);
    dialog.exec();
  });
  help->addAction(QStringLiteral("How to &cite…"), this, [this] {
    TextDialog dialog(QStringLiteral("How to cite"),
                      QStringLiteral("Cite the exact build that produced your results:"),
                      QString::fromStdString(CitationText()), this);
    dialog.exec();
  });
  help->addAction(QStringLiteral("&About neQsim Studio"), this, [this] {
    TextDialog dialog(QStringLiteral("About neQsim Studio"),
                      QStringLiteral("<b>neQsim Studio</b>: a state-vector simulator for quantum "
                                     "circuits and quantum annealing."),
                      QString::fromStdString(BuildSummary()), this);
    dialog.exec();
  });

  QToolBar* toolbar = addToolBar(QStringLiteral("Main"));
  toolbar->setObjectName(QStringLiteral("toolbar"));
  toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  new_action->setIcon(QIcon::fromTheme(QStringLiteral("document-new")));
  open_action->setIcon(QIcon::fromTheme(QStringLiteral("document-open")));
  save_action->setIcon(QIcon::fromTheme(QStringLiteral("document-save")));
  run_action_->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
  step_action_->setIcon(QIcon::fromTheme(QStringLiteral("media-skip-forward")));
  stop_action_->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-stop")));
  toolbar->addAction(new_action);
  toolbar->addAction(open_action);
  toolbar->addAction(save_action);
  toolbar->addSeparator();
  toolbar->addAction(run_action_);
  toolbar->addAction(step_action_);
  anneal_stops_ = new QSpinBox(toolbar);
  anneal_stops_->setRange(2, 100);
  anneal_stops_->setValue(QSettings().value(QStringLiteral("stepping/anneal_stops"), 10).toInt());
  anneal_stops_->setSuffix(QStringLiteral(" stops per anneal"));
  anneal_stops_->setToolTip(QStringLiteral(
      "While stepping, an anneal stops this many times, evenly spaced in s, so you can watch "
      "it progress. An anneal with pause_every in the file stops where that says instead."));
  connect(anneal_stops_, &QSpinBox::valueChanged, this,
          [](int value) { QSettings().setValue(QStringLiteral("stepping/anneal_stops"), value); });
  anneal_stops_action_ = toolbar->addWidget(anneal_stops_);
  toolbar->addAction(stop_action_);
  toolbar->addAction(convergence_action_);

  connect(stop_button_, &QToolButton::clicked, this, &MainWindow::Stop);
  UpdateRecentMenu();
}

void MainWindow::ConnectSignals() {
  connect(editor_, &QPlainTextEdit::textChanged, this, &MainWindow::SchedulePreview);
  connect(editor_->document(), &QTextDocument::modificationChanged, this, &MainWindow::UpdateTitle);
  connect(editor_, &CodeEditor::CursorMoved, this, &MainWindow::EditorCursorMoved);
  connect(preview_watcher_, &QFutureWatcher<Preview>::finished, this, &MainWindow::PreviewFinished);

  connect(circuit_, &CircuitView::OperationSelected, this, &MainWindow::OperationSelected);
  connect(circuit_, &CircuitView::GateDropped, this, &MainWindow::InsertGate);
  connect(circuit_, &CircuitView::DeleteRequested, this, &MainWindow::DeleteOperation);
  connect(circuit_, &CircuitView::ExecutionMarkerDragged, this, &MainWindow::StepTo);
  connect(inspector_, &Inspector::LocationClicked, editor_, &CodeEditor::GoTo);

  connect(annealing_, &AnnealingView::WatchRequested, this, &MainWindow::WatchAnneal);
  connect(annealing_, &AnnealingView::ScheduleEdited, this, &MainWindow::ApplyScheduleEdit);

  connect(project_, &ProjectPanel::OpenFileRequested, this, [this](const QString& path, bool example) {
    if (MaybeSave()) OpenFile(path, example);
  });
  connect(project_, &ProjectPanel::RecordActivated, this, [this](const QString& directory) {
    compare_->SelectRecords({directory});
    ShowTab(QStringLiteral("Compare"));
  });
  connect(results_, &ResultsView::OpenRecordRequested, this, [this](const QString& directory) {
    compare_->SelectRecords({directory});
    ShowTab(QStringLiteral("Compare"));
  });
  connect(compare_, &CompareView::RerunRequested, this, &MainWindow::Rerun);
  connect(compare_, &CompareView::OpenExperimentRequested, this, [this](const QString& directory) {
    if (!MaybeSave()) return;
    try {
      OpenFile(QString::fromStdString(ReadRunRecord(directory.toStdString()).ProgramPath()), true);
    } catch (const std::exception& error) {
      QMessageBox::warning(this, QStringLiteral("Cannot open"), QString::fromUtf8(error.what()));
    }
  });

  connect(controller_, &RunController::BusyChanged, this, [this](bool busy) {
    progress_->setVisible(busy);
    stop_button_->setVisible(busy);
    if (busy) progress_->setValue(0);
    annealing_->SetWatching(busy);
    UpdateRunActions();
    // Previews skip the cost estimate during a run; catch up afterwards.
    if (!busy && preview_ && !preview_->estimate) SchedulePreview();
  });
  connect(controller_, &RunController::Progress, this,
          [this](qint64 point, qint64 points, qint64 step, qint64 steps) {
            const double fraction =
                (static_cast<double>(point) +
                 (steps > 0 ? static_cast<double>(step) / static_cast<double>(steps) : 0.0)) /
                static_cast<double>(std::max<qint64>(1, points));
            progress_->setValue(static_cast<int>(fraction * 1000));
            progress_->setFormat(points > 1 ? QStringLiteral("point %1 of %2").arg(point + 1).arg(points)
                                            : QStringLiteral("%p%"));
          });
  connect(controller_, &RunController::RunFinished, this, &MainWindow::RunFinished);
  connect(controller_, &RunController::Paused, this, &MainWindow::ShowPause);
  connect(controller_, &RunController::Failed, this, &MainWindow::RunFailed);
  connect(controller_, &RunController::ConvergenceFinished, this,
          [this](std::shared_ptr<ConvergenceReport> report) {
            run_label_->setText(report->cancelled ? QStringLiteral("Convergence check stopped")
                                : report->converged ? QStringLiteral("✔ Converged")
                                                    : QStringLiteral("✘ Not converged"));
            ConvergenceDialog dialog(*report, this);
            dialog.exec();
          });
  connect(controller_, &RunController::AnnealSampled, annealing_, &AnnealingView::AddSample);
  connect(controller_, &RunController::WatchedAnnealFinished, this, [this](bool cancelled) {
    run_label_->setText(cancelled ? QStringLiteral("Watch stopped") : QStringLiteral("Watch finished"));
  });
}

// ---------------------------------------------------------------- document

void MainWindow::SetDocument(const QString& text, const QString& path,
                             const QString& base_directory, const QString& title) {
  results_->ResetRunCount();
  controller_->StopStepping();
  circuit_->SetExecutionMarker(-1);
  HideSteppedState();
  last_good_built_.reset();  // Another file: nothing of the old one stays.
  file_path_ = path;
  base_directory_ = base_directory;
  title_ = title;
  editor_->setPlainText(text);
  editor_->document()->setModified(false);
  project_->SetCurrentFile(path);
  compare_->SetRunsDirectory(RunsDirectory());
  state_->Clear(QStringLiteral("Run the program (F5), or step through it (F10), to see its state."));
  UpdateTitle();
  StartPreview();
}

void MainWindow::NewFile() {
  if (!MaybeSave()) return;
  SetDocument(QString::fromUtf8(kNewFileText), QString(),
              project_->folder().isEmpty() ? QDir::homePath() : project_->folder(),
              QStringLiteral("Untitled"));
}

bool MainWindow::OpenFile(const QString& requested_path, bool as_copy) {
  // A gallery example opens as the user's own copy of it, like any other
  // file; the gallery itself stays unchanged (and is read-only once
  // installed).
  QString path = requested_path;
  const QString examples = ExamplesDirectory();
  if (!examples.isEmpty() &&
      QFileInfo(requested_path).absoluteDir().canonicalPath() == examples) {
    const QString copy = ExampleWorkingCopy(requested_path);
    if (!copy.isEmpty()) {
      path = copy;
      as_copy = false;
    } else {
      as_copy = true;  // Documents cannot be written: an untitled copy.
    }
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    QMessageBox::warning(this, QStringLiteral("Cannot open"),
                         QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
    return false;
  }
  const QString text = QString::fromUtf8(file.readAll());
  const QFileInfo info(path);
  if (as_copy) {
    SetDocument(text, QString(), info.absolutePath(),
                info.completeBaseName() + QStringLiteral(" (copy; save to keep it)"));
  } else {
    SetDocument(text, info.absoluteFilePath(), info.absolutePath(), QString());
    AddRecentFile(info.absoluteFilePath());
  }
  return true;
}

bool MainWindow::Save() {
  if (file_path_.isEmpty()) return SaveAs();
  QFile file(file_path_);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    QMessageBox::warning(this, QStringLiteral("Cannot save"),
                         QStringLiteral("Cannot save %1: %2").arg(file_path_, file.errorString()));
    return false;
  }
  file.write(editor_->toPlainText().toUtf8());
  editor_->document()->setModified(false);
  statusBar()->showMessage(QStringLiteral("Saved %1").arg(QDir::toNativeSeparators(file_path_)), 3000);
  return true;
}

bool MainWindow::SaveAs() {
  QString suggestion = file_path_;
  if (suggestion.isEmpty()) {
    QString name = title_.section(' ', 0, 0);
    if (name.isEmpty() || name == QStringLiteral("Untitled")) name = QStringLiteral("program");
    // Examples are saved into the user's own folder, not the gallery.
    const QString folder = base_directory_ == ExamplesDirectory() ? QDir::homePath() : base_directory_;
    suggestion = folder + "/" + name + ".nqs";
  }
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save program"), suggestion,
                                                    QStringLiteral("neQsim programs (*.nqs)"));
  if (path.isEmpty()) return false;
  const QString previous = file_path_;
  file_path_ = path;
  if (!Save()) {
    file_path_ = previous;
    return false;
  }
  base_directory_ = QFileInfo(path).absolutePath();
  title_.clear();
  AddRecentFile(path);
  project_->SetCurrentFile(path);
  compare_->SetRunsDirectory(RunsDirectory());
  UpdateTitle();
  SchedulePreview();  // Relative paths now resolve against the new folder.
  return true;
}

bool MainWindow::MaybeSave() {
  if (!editor_->document()->isModified()) return true;
  const auto answer = QMessageBox::question(
      this, QStringLiteral("Unsaved changes"),
      QStringLiteral("Save the changes to %1?")
          .arg(file_path_.isEmpty() ? title_ : QFileInfo(file_path_).fileName()),
      QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
  if (answer == QMessageBox::Save) return Save();
  return answer == QMessageBox::Discard;
}

void MainWindow::UpdateTitle() {
  const QString name = file_path_.isEmpty() ? title_ : QFileInfo(file_path_).fileName();
  setWindowTitle(QStringLiteral("%1%2 — neQsim Studio")
                     .arg(name, editor_->document()->isModified() ? QStringLiteral(" •") : QString()));
}

QString MainWindow::BaseDirectory() const {
  return base_directory_.isEmpty() ? QDir::homePath() : base_directory_;
}

QString MainWindow::RunsDirectory() const {
  if (file_path_.isEmpty()) return QString();
  return QFileInfo(file_path_).absolutePath() + QStringLiteral("/runs");
}

void MainWindow::AddRecentFile(const QString& path) {
  QSettings settings;
  QStringList recent = settings.value(QStringLiteral("recent")).toStringList();
  recent.removeAll(path);
  recent.prepend(path);
  while (recent.size() > kMaximumRecentFiles) recent.removeLast();
  settings.setValue(QStringLiteral("recent"), recent);
  UpdateRecentMenu();
}

void MainWindow::UpdateRecentMenu() {
  recent_menu_->clear();
  const QStringList recent = QSettings().value(QStringLiteral("recent")).toStringList();
  for (const QString& path : recent) {
    if (!QFileInfo::exists(path)) continue;
    recent_menu_->addAction(QDir::toNativeSeparators(path), this, [this, path] {
      if (MaybeSave()) OpenFile(path);
    });
  }
  recent_menu_->setEnabled(!recent_menu_->isEmpty());
}

void MainWindow::closeEvent(QCloseEvent* event) {
  if (!MaybeSave()) {
    event->ignore();
    return;
  }
  controller_->Cancel();
  QSettings settings;
  settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
  settings.setValue(QStringLiteral("window/state"), saveState());
  event->accept();
}

// ----------------------------------------------------------------- preview

void MainWindow::SchedulePreview() {
  ++preview_generation_;
  // Editing invalidates a stepped run: its state no longer matches the file.
  if (controller_->stepping() && !controller_->busy()) {
    controller_->StopStepping();
    circuit_->SetExecutionMarker(-1);
    HideSteppedState();
    run_label_->setText(QStringLiteral("Stepping stopped: the file changed"));
    UpdateRunActions();
  }
  preview_timer_.start();
}

void MainWindow::StartPreview() {
  if (preview_watcher_->isRunning()) {
    preview_pending_ = true;
    return;
  }
  preview_pending_ = false;
  const int generation = ++preview_generation_;
  const std::string source = editor_->toPlainText().toStdString();
  const std::string base = BaseDirectory().toStdString();
  const bool estimate = !controller_->busy();
  preview_watcher_->setFuture(QtConcurrent::run([generation, source, base, estimate] {
    return MakePreview(generation, source, base, estimate);
  }));
}

void MainWindow::PreviewFinished() {
  Preview preview = preview_watcher_->result();
  if (preview_pending_ || preview.generation != preview_generation_) {
    StartPreview();  // The text changed meanwhile; this preview is stale.
    return;
  }
  ApplyPreview(preview);
  preview_ = std::move(preview);
  UpdateRunActions();
  MaybeRunAutomatically();
  if (waiting_action_) {
    auto action = std::move(waiting_action_);
    waiting_action_ = nullptr;
    run_label_->clear();
    action();
  }
  if (run_when_ready_ && preview_->built && !preview_->HasErrors()) {
    auto done = std::move(run_when_ready_);
    run_when_ready_ = nullptr;
    connect(controller_, &RunController::RunFinished, this, [done](auto, auto) { done(); },
            Qt::SingleShotConnection);
    Run();
  }
}

void MainWindow::ApplyPreview(const Preview& preview) {
  editor_->SetDiagnostics(preview.diagnostics);
  if (preview.built) last_good_built_ = preview.built;
  const bool stale = !preview.built && last_good_built_;
  const std::shared_ptr<const BuiltExperiment> shown =
      preview.built ? std::shared_ptr<const BuiltExperiment>(preview.built) : last_good_built_;
  circuit_->SetExperiment(shown);
  QString first_error;
  for (const Diagnostic& diagnostic : preview.diagnostics) {
    if (diagnostic.severity == Diagnostic::Severity::kError) {
      first_error = QStringLiteral("Line %1: %2")
                        .arg(diagnostic.location.line)
                        .arg(QString::fromStdString(diagnostic.message));
      break;
    }
  }
  circuit_->SetStale(stale ? first_error : QString());
  if (anneal_stops_action_) anneal_stops_action_->setVisible(preview.built && preview.built->schedule);
  inspector_->SetExperiment(preview.built, preview.points.size(),
                            preview.experiment && preview.experiment->settings.seed.has_value());
  inspector_->ShowOperation(circuit_->selected_operation());
  annealing_->SetExperiment(shown);

  int errors = 0;
  int warnings = 0;
  const Diagnostic* first = nullptr;
  for (const Diagnostic& diagnostic : preview.diagnostics) {
    const bool error = diagnostic.severity == Diagnostic::Severity::kError;
    (error ? errors : warnings)++;
    if (!first || (error && first->severity != Diagnostic::Severity::kError)) first = &diagnostic;
  }
  if (!first) {
    problems_label_->setText(QStringLiteral("<span style='color:#1a7f37'>✔ No problems</span>"));
  } else {
    const bool error = first->severity == Diagnostic::Severity::kError;
    problems_label_->setText(
        QStringLiteral("<span style='color:%1'>%2 %3:%4: %5</span>%6")
            .arg(error ? "#c62828" : "#b26a00", error ? "✘" : "⚠")
            .arg(first->location.line)
            .arg(first->location.column)
            .arg(QString::fromStdString(first->message).toHtmlEscaped())
            .arg(errors + warnings > 1 ? QStringLiteral(" (+%1 more)").arg(errors + warnings - 1)
                                       : QString()));
    problems_label_->setToolTip(QString::fromStdString(first->message));
  }

  if (preview.estimate) {
    const CostEstimate& estimate = *preview.estimate;
    QString text = QString::fromStdString(estimate.Summary()).toHtmlEscaped();
    if (!estimate.fits_in_memory) {
      text = QStringLiteral("<span style='color:#c62828'>Will not run: %1</span>")
                 .arg(QString::fromStdString(estimate.refusal).toHtmlEscaped());
    }
    estimate_label_->setText(text);
    estimate_label_->setToolTip(QStringLiteral("Estimated before running, calibrated on this machine"));
  } else if (!preview.built) {
    estimate_label_->clear();
  }
}

// ---------------------------------------------------------------- syncing

void MainWindow::EditorCursorMoved(SourceLocation location) {
  if (!preview_ || !preview_->built) return;
  // Highlight the operations built from the statement under the cursor.
  const int cursor = editor_->PositionOf(location);
  std::set<int> linked;
  const auto& origins = preview_->built->origins;
  for (std::size_t i = 0; i < origins.size(); ++i) {
    const int start = editor_->PositionOf(origins[i].location);
    if (origins[i].location.line == location.line) {
      linked.insert(static_cast<int>(i));
      continue;
    }
    if (origins[i].from_anneal) continue;
    const auto [statement_start, statement_end] = StatementExtent(start);
    if (cursor >= statement_start && cursor <= statement_end) linked.insert(static_cast<int>(i));
  }
  circuit_->SetLinkedOperations(linked);
}

void MainWindow::OperationSelected(int operation) {
  inspector_->ShowOperation(operation);
  if (!preview_ || !preview_->built || operation < 0 ||
      operation >= static_cast<int>(preview_->built->origins.size())) {
    editor_->SetLinkedSpans({});
    return;
  }
  const OperationOrigin& origin = preview_->built->origins[static_cast<std::size_t>(operation)];
  const auto [start, end] = StatementExtent(editor_->PositionOf(origin.location));
  editor_->SetLinkedSpans({{origin.location, origin.from_anneal ? origin.length : end - start}});
  const QSignalBlocker blocker(editor_);
  editor_->GoTo(origin.location);
  circuit_->setFocus();
}

std::pair<int, int> MainWindow::StatementExtent(int position) const {
  const QString text = editor_->toPlainText();
  int depth = 0;
  for (int i = position; i < text.size(); ++i) {
    const QChar character = text[i];
    if (character == '"') {
      const int end = static_cast<int>(text.indexOf('"', i + 1));
      if (end < 0) return {position, static_cast<int>(text.size())};
      i = end;
    } else if (character == '(' || character == '[' || character == '{') {
      ++depth;
    } else if (character == ')' || character == ']' || character == '}') {
      if (depth == 0) return {position, i};  // The enclosing block ends.
      --depth;
      if (depth == 0 && character == '}') return {position, i + 1};
    } else if (depth == 0 && (character == ';' || character == '\n' || character == '#')) {
      return {position, character == ';' ? i + 1 : i};
    } else if (depth == 0 && character == '/' && i + 1 < text.size() &&
               (text[i + 1] == '/' || text[i + 1] == '*')) {
      return {position, i};
    }
  }
  return {position, static_cast<int>(text.size())};
}

std::vector<QString> MainWindow::QubitNames() const {
  std::vector<QString> names;
  if (!preview_ || !preview_->built) return names;
  for (const auto& [name, size] : preview_->built->registers) {
    for (int i = 0; i < size; ++i) {
      names.push_back(QStringLiteral("%1[%2]").arg(QString::fromStdString(name)).arg(i));
    }
  }
  return names;
}

void MainWindow::InsertGate(const QString& gate, int qubit, int after_operation) {
  if (!preview_ || !preview_->built) return;
  const BuiltExperiment& built = *preview_->built;
  // The register and index within it.
  QString register_name = QStringLiteral("q");
  int register_size = built.simulator->number_of_qubits();
  int register_offset = 0;
  int offset = qubit;
  for (const auto& [name, size] : built.registers) {
    if (offset < size) {
      register_name = QString::fromStdString(name);
      register_size = size;
      break;
    }
    offset -= size;
    register_offset += size;
  }
  const QString statement =
      GatePalette::StatementFor(gate, register_name, offset, register_size, register_offset);

  const QString text = editor_->toPlainText();
  QTextCursor cursor(editor_->document());
  int insert_at = -1;
  QString insertion;
  const bool after_anneal = after_operation >= 0 &&
                            after_operation < static_cast<int>(built.origins.size()) &&
                            built.origins[static_cast<std::size_t>(after_operation)].from_anneal;
  if (after_operation >= 0 && !after_anneal) {
    // After the statement that built that operation, at the circuit
    // block's own level (not inside a loop or gate definition).
    const OperationOrigin& origin = built.origins[static_cast<std::size_t>(after_operation)];
    int position = StatementExtent(editor_->PositionOf(origin.location)).second;
    const int circuit_start = static_cast<int>(text.lastIndexOf(
        QRegularExpression(QStringLiteral("\\bcircuit\\s*\\{")), position));
    const int base_depth = circuit_start >= 0 ? BraceDepth(text, circuit_start) + 1 : 1;
    while (BraceDepth(text, position) > base_depth) {
      const int close = static_cast<int>(text.indexOf('}', position));
      if (close < 0) break;
      position = close + 1;
    }
    const QTextBlock block = editor_->document()->findBlock(std::max(0, position - 1));
    insert_at = position;
    insertion = '\n' + Indentation(block.text()) + statement;
  } else if (after_anneal) {
    const OperationOrigin& origin = built.origins[static_cast<std::size_t>(after_operation)];
    const int anneal = editor_->PositionOf(origin.location);
    insert_at = EndOfBlock(text, static_cast<int>(text.indexOf('{', anneal)) + 1);
    insertion = QStringLiteral("\n\ncircuit {\n  ") + statement + QStringLiteral("\n}");
  } else {
    const QRegularExpressionMatch match =
        QRegularExpression(QStringLiteral("\\bcircuit\\s*\\{")).match(text);
    if (match.hasMatch()) {
      insert_at = static_cast<int>(match.capturedEnd());
      insertion = QStringLiteral("\n  ") + statement;
    } else {
      insert_at = static_cast<int>(text.size());
      insertion = QStringLiteral("\ncircuit {\n  ") + statement + QStringLiteral("\n}\n");
    }
  }
  cursor.setPosition(insert_at);
  cursor.beginEditBlock();
  cursor.insertText(insertion);
  cursor.endEditBlock();
  editor_->setTextCursor(cursor);
  statusBar()->showMessage(QStringLiteral("Added: %1").arg(statement), 3000);
}

void MainWindow::DeleteOperation(int operation) {
  if (!preview_ || !preview_->built ||
      operation >= static_cast<int>(preview_->built->origins.size())) {
    return;
  }
  const OperationOrigin& origin = preview_->built->origins[static_cast<std::size_t>(operation)];
  if (origin.from_anneal) {
    statusBar()->showMessage(QStringLiteral("Edit the anneal block in the file to change the anneal"),
                             4000);
    return;
  }
  auto [start, end] = StatementExtent(editor_->PositionOf(origin.location));
  const QString text = editor_->toPlainText();
  // Take the whole line when the statement is alone on it.
  int line_start = start;
  while (line_start > 0 && text[line_start - 1] != '\n') --line_start;
  int line_end = end;
  while (line_end < text.size() && (text[line_end] == ' ' || text[line_end] == '\t')) ++line_end;
  if (text.mid(line_start, start - line_start).trimmed().isEmpty() &&
      (line_end == text.size() || text[line_end] == '\n')) {
    start = line_start;
    end = std::min(static_cast<int>(text.size()), line_end + 1);
  } else {
    while (end < text.size() && text[end] == ' ') ++end;
  }
  const QString removed = text.mid(start, end - start).trimmed();
  QTextCursor cursor(editor_->document());
  cursor.setPosition(start);
  cursor.setPosition(end, QTextCursor::KeepAnchor);
  cursor.beginEditBlock();
  cursor.removeSelectedText();
  cursor.endEditBlock();
  circuit_->SelectOperation(-1);
  editor_->SetLinkedSpans({});
  statusBar()->showMessage(QStringLiteral("Removed: %1 (Undo restores it)").arg(removed), 4000);
}

void MainWindow::ApplyScheduleEdit(const QString& driver, const QString& problem) {
  const QString text = editor_->toPlainText();
  const QRegularExpressionMatch anneal =
      QRegularExpression(QStringLiteral("\\banneal\\s*\\{")).match(text);
  if (!anneal.hasMatch()) return;
  const int block_start = static_cast<int>(anneal.capturedEnd());
  const int block_end = EndOfBlock(text, block_start) - 1;  // At the closing brace.
  QString block = text.mid(block_start, block_end - block_start);
  const bool multi_line = block.contains('\n');
  auto set = [&](const QString& name, const QString& expression) {
    const QRegularExpression pattern(QRegularExpression::escape(name) +
                                     QStringLiteral("\\s*=\\s*[^;\\n}]*"));
    const QString assignment = name + QStringLiteral(" = ") + expression;
    if (block.contains(pattern)) {
      block.replace(pattern, assignment);
    } else if (multi_line) {
      block = QStringLiteral("\n  ") + assignment + block;
    } else {
      block = QStringLiteral(" ") + assignment + QStringLiteral(";") + block;
    }
  };
  set(QStringLiteral("A(s)"), driver);
  set(QStringLiteral("B(s)"), problem);
  QTextCursor cursor(editor_->document());
  cursor.setPosition(block_start);
  cursor.setPosition(block_end, QTextCursor::KeepAnchor);
  cursor.beginEditBlock();
  cursor.insertText(block);
  cursor.endEditBlock();
  statusBar()->showMessage(QStringLiteral("Schedule written to the anneal block"), 3000);
}

// ----------------------------------------------------------------- running

void MainWindow::UpdateRunActions() {
  // An automatic run is short and gives way: the user's own actions stay
  // available and follow it.
  const bool busy = controller_->busy() && !automatic_run_;
  const bool ready = preview_ && preview_->built && !preview_->HasErrors();
  run_action_->setEnabled(!busy && ready);
  step_action_->setEnabled(!busy && (ready || controller_->stepping()));
  step_action_->setText(controller_->stepping() ? QStringLiteral("&Step to next pause")
                                                : QStringLiteral("&Step through"));
  stop_action_->setEnabled(busy || controller_->stepping());
  convergence_action_->setEnabled(!busy && ready);
}

bool MainWindow::CheckRunnable(bool ask_for_long_runs) {
  if (!preview_ || !preview_->experiment || !preview_->built || preview_->HasErrors()) {
    QMessageBox::information(this, QStringLiteral("Cannot run"),
                             QStringLiteral("Fix the errors in the file first (they are underlined; "
                                            "the status bar shows the first)."));
    return false;
  }
  if (preview_->estimate && !preview_->estimate->fits_in_memory) {
    QMessageBox::warning(this, QStringLiteral("Will not run"),
                         QString::fromStdString(preview_->estimate->refusal));
    return false;
  }
  if (ask_for_long_runs && preview_->estimate &&
      preview_->estimate->total_seconds > kLongRunSeconds) {
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Long run"),
        QStringLiteral("This run is estimated to take %1:\n%2\n\nStart it?")
            .arg(QString::fromStdString(FormatSeconds(preview_->estimate->total_seconds)),
                 QString::fromStdString(preview_->estimate->Summary())));
    if (answer != QMessageBox::Yes) return false;
  }
  return true;
}

QString MainWindow::Provenance() const {
  const std::string text = editor_->toPlainText().toStdString();
  const BuildInfo build = CurrentBuildInfo();
  return QStringLiteral("program: %1 (fingerprint %2)\nneQsim %3, commit %4, %5")
      .arg(file_path_.isEmpty() ? title_ : file_path_, QString::fromStdString(Fingerprint(text)),
           QString::fromStdString(build.version), QString::fromStdString(build.commit),
           QString::fromStdString(build.flags));
}

bool MainWindow::WaitForPreview(std::function<void()> action) {
  const bool current = preview_ && !preview_pending_ && !preview_timer_.isActive() &&
                       !preview_watcher_->isRunning() && preview_->generation == preview_generation_;
  if (current) return false;
  // The file is still being read (just opened, or just edited): do this
  // once it is, rather than judge it by the previous text.
  waiting_action_ = std::move(action);
  run_label_->setText(QStringLiteral("Reading the program…"));
  return true;
}

bool MainWindow::AfterAutomaticRun(std::function<void()> action) {
  if (!automatic_run_ || !controller_->busy()) return false;
  after_automatic_run_ = std::move(action);
  return true;
}

void MainWindow::MaybeRunAutomatically() {
  if (!automatic_action_ || !automatic_action_->isChecked() || controller_->busy() ||
      controller_->stepping()) {
    return;
  }
  if (!preview_ || !preview_->experiment || !preview_->built || preview_->HasErrors() ||
      !preview_->estimate || !preview_->estimate->fits_in_memory ||
      preview_->estimate->total_seconds > kAutomaticRunSeconds) {
    return;
  }
  // Once per version of the text (and folder, for relative file names).
  const QString text = editor_->toPlainText() + QChar(0) + BaseDirectory();
  if (text == automatic_run_text_) return;
  automatic_run_text_ = text;
  RunRequest request;
  request.experiment = *preview_->experiment;
  request.options.build.base_directory = BaseDirectory().toStdString();
  request.experiment_text = editor_->toPlainText().toStdString();
  // No runs_directory: automatic runs are not recorded.
  automatic_run_ = true;
  showing_results_of_stepping_ = false;
  run_label_->setText(QStringLiteral("Updating results…"));
  controller_->StartRun(std::move(request));
}

void MainWindow::Run() {
  if (AfterAutomaticRun([this] { Run(); })) return;
  if (controller_->busy() || WaitForPreview([this] { Run(); }) || !CheckRunnable(true)) return;
  if (!file_path_.isEmpty() && editor_->document()->isModified()) {
    // A record must match the file on disk, so save first.
    if (!Save()) return;
  }
  circuit_->SetExecutionMarker(-1);
  HideSteppedState();
  showing_results_of_stepping_ = false;
  rerun_original_.clear();
  RunRequest request;
  request.experiment = *preview_->experiment;
  request.options.build.base_directory = BaseDirectory().toStdString();
  request.experiment_path = file_path_.toStdString();
  request.experiment_text = editor_->toPlainText().toStdString();
  request.runs_directory = RunsDirectory().toStdString();
  run_label_->setText(QStringLiteral("Running…"));
  controller_->StartRun(std::move(request));
}

void MainWindow::Step() {
  if (AfterAutomaticRun([this] { Step(); })) return;
  if (controller_->busy()) return;
  if (controller_->stepping()) {
    controller_->StepToNextPause();
    return;
  }
  if (WaitForPreview([this] { Step(); }) || !CheckRunnable(false)) return;
  showing_results_of_stepping_ = true;
  BuildOptions options;
  options.base_directory = BaseDirectory().toStdString();
  options.anneal_stops = anneal_stops_->value();
  was_in_anneal_ = false;
  run_label_->setText(QStringLiteral("Stepping"));
  controller_->StartStepping(*preview_->experiment, options);
}

void MainWindow::StepTo(int operation) {
  if (AfterAutomaticRun([this, operation] { StepTo(operation); })) return;
  if (controller_->busy()) return;
  if (WaitForPreview([this, operation] { StepTo(operation); }) || !CheckRunnable(false)) return;
  showing_results_of_stepping_ = true;
  BuildOptions options;
  options.base_directory = BaseDirectory().toStdString();
  options.anneal_stops = anneal_stops_->value();
  was_in_anneal_ = false;
  run_label_->setText(QStringLiteral("Running to the dragged point…"));
  controller_->StartStepping(*preview_->experiment, options, operation);
}

void MainWindow::Stop() {
  if (controller_->busy()) {
    controller_->Cancel();
    return;
  }
  if (controller_->stepping()) {
    controller_->StopStepping();
    circuit_->SetExecutionMarker(-1);
    HideSteppedState();
    run_label_->setText(QStringLiteral("Stepping stopped"));
    UpdateRunActions();
  }
}

void MainWindow::CheckConvergence() {
  if (AfterAutomaticRun([this] { CheckConvergence(); })) return;
  if (controller_->busy() || WaitForPreview([this] { CheckConvergence(); }) || !CheckRunnable(true)) {
    return;
  }
  RunOptions options;
  options.build.base_directory = BaseDirectory().toStdString();
  run_label_->setText(QStringLiteral("Checking convergence…"));
  controller_->StartConvergence(*preview_->experiment, options);
}

void MainWindow::WatchAnneal(int samples) {
  if (controller_->busy() || !CheckRunnable(true)) return;
  annealing_->ClearSamples();
  BuildOptions options;
  options.base_directory = BaseDirectory().toStdString();
  run_label_->setText(QStringLiteral("Watching the anneal…"));
  controller_->StartWatchedAnneal(*preview_->experiment, options, samples);
}

void MainWindow::Rerun(const QString& record_directory) {
  if (controller_->busy()) return;
  RunRecord record;
  try {
    record = ReadRunRecord(record_directory.toStdString());
  } catch (const std::exception& error) {
    QMessageBox::warning(this, QStringLiteral("Cannot rerun"), QString::fromUtf8(error.what()));
    return;
  }
  ParseOutcome outcome = ParseExperiment(record.experiment_text);
  if (!outcome.experiment) {
    QMessageBox::warning(this, QStringLiteral("Cannot rerun"),
                         QStringLiteral("The record's copy of the program no longer parses."));
    return;
  }
  RunRequest request;
  request.experiment = std::move(*outcome.experiment);
  request.options.point_seeds = record.PointSeeds();
  request.options.build.threads_override = record.Threads();
  request.options.build.backend_override = record.Backend();
  // Relative paths resolve against the original experiment's folder.
  const std::string original_path = record.Program().Get("path").AsString();
  request.options.build.base_directory =
      original_path.empty() ? QFileInfo(record_directory).absolutePath().toStdString()
                            : QFileInfo(QString::fromStdString(original_path)).absolutePath().toStdString();
  request.experiment_path = original_path;
  request.experiment_text = record.experiment_text;
  request.runs_directory = QFileInfo(record_directory).absolutePath().toStdString();
  request.rerun_of = record_directory.toStdString();
  rerun_original_ = record_directory;
  showing_results_of_stepping_ = false;
  HideSteppedState();
  run_label_->setText(QStringLiteral("Rerunning…"));
  controller_->StartRun(std::move(request));
}

void MainWindow::RunFinished(std::shared_ptr<ExperimentResults> results, const QString& record) {
  const bool automatic = automatic_run_;
  automatic_run_ = false;
  if (!showing_results_of_stepping_) circuit_->SetExecutionMarker(-1);
  results_->SetResults(results, Provenance(), record);
  if (!results->points.empty()) {
    const PointResult& last = results->points.back();
    double drift = 0.0;
    for (const PointResult& point : results->points) drift = std::max(drift, point.diagnostics.norm_drift);
    run_label_->setText(QStringLiteral("%1 in %2 · norm drift %3")
                            .arg(results->cancelled ? QStringLiteral("Stopped") : QStringLiteral("Finished"))
                            .arg(QString::fromStdString(FormatSeconds(results->total_seconds)))
                            .arg(drift, 0, 'e', 1));
    if (last.final_state) {
      QString caption = QStringLiteral("Final state");
      for (const auto& [name, value] : last.point) {
        caption += QStringLiteral(", %1 = %2").arg(QString::fromStdString(name)).arg(value);
      }
      if (showing_results_of_stepping_) {
        ShowSteppedState(*last.final_state, caption, true);
      } else {
        state_->SetState(*last.final_state, caption, QubitNames());
      }
    }
    annealing_->SetAssignment(last.anneal ? std::optional<std::size_t>(last.anneal->result.most_likely_state)
                                          : std::nullopt);
  } else {
    run_label_->setText(QStringLiteral("Stopped before any point finished"));
  }
  if (showing_results_of_stepping_) {
    controller_->StopStepping();
    UpdateRunActions();
    return;  // The state view already shows the final state.
  }
  if (automatic) {
    // Every view is filled in; where the user is stays as it is.
    run_label_->setText(QStringLiteral("Results updated automatically") +
                        run_label_->text().section(QStringLiteral(" in "), 1).prepend(QStringLiteral(" in ")));
    if (after_automatic_run_) {
      auto action = std::move(after_automatic_run_);
      after_automatic_run_ = nullptr;
      action();
    }
    return;
  }
  project_->Refresh();
  compare_->Refresh();
  if (!rerun_original_.isEmpty() && !record.isEmpty()) {
    compare_->SelectRecords({rerun_original_, record});
    ShowTab(QStringLiteral("Compare"));
    rerun_original_.clear();
    return;
  }
  const bool sweep = results->points.size() > 1;
  ShowTab(sweep || (!results->points.empty() && results->points.back().shots > 0)
              ? QStringLiteral("Results")
              : QStringLiteral("State"));
}

void MainWindow::ShowPause(std::shared_ptr<StepSnapshot> snapshot) {
  if (snapshot->next_operation >= 0) {
    circuit_->SetExecutionMarker(snapshot->next_operation, snapshot->pause_label);
  }
  QString caption;
  if (snapshot->finished) {
    caption = QStringLiteral("Final state (stepping finished)");
  } else if (snapshot->pause_number == 0 && snapshot->next_operation == 0) {
    caption = QStringLiteral("Initial state — press F10 to run to the first pause");
  } else {
    caption = QStringLiteral("At pause %1, “%2” — F10 continues")
                  .arg(snapshot->pause_number)
                  .arg(snapshot->pause_label);
  }
  const bool first_stop = snapshot->pause_number == 0 && snapshot->next_operation == 0;
  ShowSteppedState(snapshot->state, caption, !first_stop);
  // Entering an anneal, show the qubits' Bloch vectors: each swings from
  // +x (superposition) towards ±z (decided) as s goes from 0 to 1.
  const auto& origins = preview_ && preview_->built ? preview_->built->origins
                                                    : std::vector<OperationOrigin>{};
  const int next = snapshot->next_operation;
  const bool in_anneal = next > 0 && next <= static_cast<int>(origins.size()) &&
                         origins[static_cast<std::size_t>(next - 1)].from_anneal;
  if (in_anneal && !was_in_anneal_) stepped_state_->ShowPage(QStringLiteral("Bloch vectors"));
  was_in_anneal_ = in_anneal;
  // Stay where the user is: the panel under the diagram follows the run,
  // and the State tab shows the same state. Only from another tab, go to
  // the diagram, where the run's position is marked.
  const QString current = tabs_->tabText(tabs_->currentIndex());
  if (current != QStringLiteral("Circuit") && current != QStringLiteral("State")) {
    ShowTab(QStringLiteral("Circuit"));
  }
  run_label_->setText(snapshot->finished ? QStringLiteral("Stepping finished") : caption.section(" —", 0, 0));
  UpdateRunActions();
}

void MainWindow::ShowSteppedState(const quantum::QuantumState& state, const QString& caption,
                                  bool continue_trail) {
  state_->SetState(state, caption, QubitNames(), continue_trail);
  stepped_state_->SetState(state, caption, QubitNames(), continue_trail);
  if (!stepped_state_->isVisible()) {
    stepped_state_->show();
    const int total = circuit_splitter_->height();
    circuit_splitter_->setSizes({total * 11 / 20, total * 9 / 20});
  }
}

void MainWindow::HideSteppedState() { stepped_state_->hide(); }

void MainWindow::RunFailed(const QString& message, SourceLocation location) {
  if (automatic_run_) {
    // Quietly: the user did not ask for this run.
    automatic_run_ = false;
    run_label_->setText(QStringLiteral("Automatic run failed: %1").arg(message));
    if (after_automatic_run_) {
      auto action = std::move(after_automatic_run_);
      after_automatic_run_ = nullptr;
      action();
    }
    return;
  }
  run_label_->setText(QStringLiteral("Failed"));
  controller_->StopStepping();
  UpdateRunActions();
  QString text = message;
  if (location.line > 0) {
    text = QStringLiteral("Line %1, column %2: %3").arg(location.line).arg(location.column).arg(message);
    editor_->GoTo(location);
  }
  QMessageBox::warning(this, QStringLiteral("The run failed"), text);
}

void MainWindow::RunWhenReady(std::function<void()> done) {
  run_when_ready_ = std::move(done);
  if (preview_ && preview_->built && !preview_->HasErrors() && !preview_watcher_->isRunning()) {
    PreviewFinished();
  }
}

void MainWindow::CloseWithoutSaving() {
  editor_->document()->setModified(false);
  close();
}

void MainWindow::ShowTab(const QString& name) {
  for (int i = 0; i < tabs_->count(); ++i) {
    if (tabs_->tabText(i) == name) tabs_->setCurrentIndex(i);
  }
}

void MainWindow::PerformAction(const QString& action) {
  // For scripted sessions that act as a user would (and for reviews).
  const QString argument = action.section(':', 1);
  if (action.startsWith(QStringLiteral("open:"))) {
    OpenFile(argument);
  } else if (action.startsWith(QStringLiteral("tab:"))) {
    ShowTab(argument);
  } else if (action.startsWith(QStringLiteral("subtab:"))) {
    annealing_->ShowSubTab(argument);
    state_->ShowPage(argument);
    stepped_state_->ShowPage(argument);
  } else if (action.startsWith(QStringLiteral("text:"))) {
    editor_->setPlainText(QString(argument).replace(QStringLiteral("\\n"), QStringLiteral("\n")));
  } else if (action.startsWith(QStringLiteral("append:"))) {
    editor_->moveCursor(QTextCursor::End);
    editor_->insertPlainText(QString(argument).replace(QStringLiteral("\\n"), QStringLiteral("\n")));
  } else if (action.startsWith(QStringLiteral("resize:"))) {
    const QStringList size = argument.split('x');
    if (size.size() == 2) resize(size[0].toInt(), size[1].toInt());
  } else if (action.startsWith(QStringLiteral("drop-bar:"))) {
    circuit_->DropMarkerAt(argument.toDouble());
  } else if (action == QStringLiteral("run")) {
    Run();
  } else if (action == QStringLiteral("stop")) {
    Stop();
  } else if (action == QStringLiteral("convergence")) {
    CheckConvergence();
  } else if (action == QStringLiteral("undo")) {
    editor_->undo();
  } else if (action == QStringLiteral("new")) {
    NewFile();
  } else if (action == QStringLiteral("close-dialog")) {
    if (QWidget* dialog = QApplication::activeModalWidget()) dialog->close();
  } else if (action.startsWith(QStringLiteral("sort:"))) {
    // sort:<table name>:<column>, as a click on that column's heading.
    const QStringList parts = action.split(':');
    if (parts.size() == 3) {
      for (QTableWidget* table : findChildren<QTableWidget*>(parts[1])) {
        Q_EMIT table->horizontalHeader()->sectionClicked(parts[2].toInt());
      }
    }
  } else if (action.startsWith(QStringLiteral("shot:"))) {
    const QFileInfo info(argument);
    grab().save(argument);
    int number = 2;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
      if (widget == this || !widget->isVisible() || !widget->isWindow()) continue;
      widget->grab().save(info.path() + "/" + info.completeBaseName() + QStringLiteral("-%1.").arg(number++) +
                          info.suffix());
    }
  } else if (action == QStringLiteral("step")) {
    Step();
  } else if (action == QStringLiteral("spectrum")) {
    ShowTab(QStringLiteral("Annealing"));
    annealing_->ShowSubTab(QStringLiteral("Spectrum"));
    annealing_->ComputeSpectrum();
  } else if (action == QStringLiteral("watch")) {
    ShowTab(QStringLiteral("Annealing"));
    annealing_->ShowSubTab(QStringLiteral("Watch"));
    WatchAnneal(50);
  } else if (action.startsWith(QStringLiteral("insert:"))) {
    // insert:<gate>:<qubit>:<after operation>
    const QStringList parts = action.split(':');
    if (parts.size() == 4) InsertGate(parts[1], parts[2].toInt(), parts[3].toInt());
  } else if (action.startsWith(QStringLiteral("delete:"))) {
    DeleteOperation(action.mid(7).toInt());
  } else if (action.startsWith(QStringLiteral("schedule:"))) {
    // schedule:<driver expression>|<problem expression>
    const QStringList parts = action.mid(9).split('|');
    if (parts.size() == 2) ApplyScheduleEdit(parts[0], parts[1]);
  } else if (action == QStringLiteral("print-text")) {
    std::fputs(editor_->toPlainText().toStdString().c_str(), stdout);
    std::fflush(stdout);
  } else if (action == QStringLiteral("expand")) {
    expand_action_->setChecked(!expand_action_->isChecked());
  } else if (action == QStringLiteral("fold")) {
    fold_action_->setChecked(!fold_action_->isChecked());
  } else if (action.startsWith(QStringLiteral("reference:"))) {
    const QString what = action.mid(10);
    ShowReference(what);
    if (reference_ && !ReferencePageForWord(what) && !reference_->ShowPage(what)) {
      reference_->Search(what);
    }
  } else if (action == QStringLiteral("start-page")) {
    ShowStartPage();
  } else if (action == QStringLiteral("qubo")) {
    NewFromQubo();
  } else if (action == QStringLiteral("tour")) {
    StartTour();
  } else if (action == QStringLiteral("tour-next")) {
    if (tour_) tour_->Next();
  } else if (action.startsWith(QStringLiteral("select:"))) {
    const int operation = action.mid(7).toInt();
    circuit_->SelectOperation(operation);
    OperationSelected(operation);
  }
}

// --------------------------------------------------------------- reference

void MainWindow::ShowReference(const QString& page) {
  if (!reference_) {
    reference_ = new ReferenceWindow(this);
    reference_->setAttribute(Qt::WA_DeleteOnClose);
  }
  bool shown = !page.isEmpty() && reference_->ShowPage(page);
  if (!shown && !page.isEmpty()) {
    if (const ReferencePage* found = ReferencePageForWord(page)) shown = reference_->ShowPage(found->Title());
  }
  if (!shown && page.isEmpty()) {
    // F1: the word under the editor's cursor, else the tab in view.
    if (editor_->hasFocus()) {
      QTextCursor cursor = editor_->textCursor();
      cursor.select(QTextCursor::WordUnderCursor);
      if (const ReferencePage* found = ReferencePageForWord(cursor.selectedText())) {
        shown = reference_->ShowPage(found->Title());
      }
      if (!shown) shown = reference_->ShowPage(QStringLiteral("editor(1)"));
    } else if (circuit_->hasFocus() || palette_->hasFocus()) {
      shown = reference_->ShowPage(QStringLiteral("circuit(1)"));
    } else if (inspector_->hasFocus()) {
      shown = reference_->ShowPage(QStringLiteral("inspector(1)"));
    } else {
      static const std::map<QString, QString> kTabPages = {
          {QStringLiteral("Circuit"), QStringLiteral("circuit(1)")},
          {QStringLiteral("Annealing"), QStringLiteral("annealing(1)")},
          {QStringLiteral("State"), QStringLiteral("state(1)")},
          {QStringLiteral("Results"), QStringLiteral("results(1)")},
          {QStringLiteral("Compare"), QStringLiteral("compare(1)")}};
      const auto found = kTabPages.find(tabs_->tabText(tabs_->currentIndex()));
      if (found != kTabPages.end()) shown = reference_->ShowPage(found->second);
    }
  }
  reference_->show();
  reference_->raise();
  reference_->activateWindow();
}

// -------------------------------------------------------------------- tour

void MainWindow::ShowAtStartup() {
  // Quietly, a few seconds in; it says something only if there is news.
  QTimer::singleShot(4000, this, [this] { updates_->CheckInBackground(); });
  // After the window has appeared and the first preview is drawn.
  if (!QSettings().value(QStringLiteral("tour/shown"), false).toBool()) {
    QTimer::singleShot(700, this, &MainWindow::StartTour);
  } else if (StartPage::ShowAtStartup()) {
    QTimer::singleShot(300, this, &MainWindow::ShowStartPage);
  }
}

// ------------------------------------------------------------ start page

void MainWindow::ShowStartPage() {
  StartPage page(this);
  if (page.exec() != QDialog::Accepted) return;
  switch (page.choice()) {
    case StartPage::Choice::kNone:
      break;
    case StartPage::Choice::kNewProgram:
      NewFile();
      break;
    case StartPage::Choice::kNewFromQubo:
      NewFromQubo();
      break;
    case StartPage::Choice::kNewFolder:
      NewFolder();
      break;
    case StartPage::Choice::kOpenFile: {
      if (!MaybeSave()) break;
      const QString path = QFileDialog::getOpenFileName(
          this, QStringLiteral("Open program"), BaseDirectory(),
          QStringLiteral("Programs (*.nqs *.qasm);;neQsim (*.nqs);;OpenQASM (*.qasm);;All files (*)"));
      if (!path.isEmpty()) OpenFile(path);
      break;
    }
    case StartPage::Choice::kOpenFolder:
      OpenFolderDialog();
      break;
    case StartPage::Choice::kOpenPath:
      if (QFileInfo(page.path()).isDir()) {
        OpenFolder(page.path());
      } else if (MaybeSave()) {
        OpenFile(page.path());
      }
      break;
    case StartPage::Choice::kOpenExample:
      if (MaybeSave()) OpenFile(page.path(), true);
      break;
  }
}

void MainWindow::NewFromQubo() {
  if (!MaybeSave()) return;
  QuboDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted) return;
  const QString text = dialog.ProgramText();
  if (text.isEmpty()) return;
  SetDocument(text, QString(), project_->folder().isEmpty() ? QDir::homePath() : project_->folder(),
              QStringLiteral("QUBO program"));
  editor_->document()->setModified(true);  // Unsaved until the user saves it.
  UpdateTitle();
  ShowTab(QStringLiteral("Annealing"));
}

void MainWindow::NewFolder() {
  const QString parent = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Where to create the new folder"),
      project_->folder().isEmpty() ? QDir::homePath() : QFileInfo(project_->folder()).absolutePath());
  if (parent.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(this, QStringLiteral("New folder"),
                                             QStringLiteral("Name of the new folder in %1:")
                                                 .arg(QDir::toNativeSeparators(parent)),
                                             QLineEdit::Normal, QStringLiteral("programs"), &ok)
                           .trimmed();
  if (!ok || name.isEmpty()) return;
  QDir directory(parent);
  if (directory.exists(name)) {
    QMessageBox::information(this, QStringLiteral("New folder"),
                             QStringLiteral("%1 already exists; opening it.").arg(name));
  } else if (!directory.mkdir(name)) {
    QMessageBox::warning(this, QStringLiteral("New folder"),
                         QStringLiteral("Cannot create %1 in %2.").arg(name, QDir::toNativeSeparators(parent)));
    return;
  }
  OpenFolder(directory.absoluteFilePath(name));
  statusBar()->showMessage(QStringLiteral("Folder created. New programs (Ctrl+Shift+N) are saved here."), 5000);
}

void MainWindow::OpenFolderDialog() {
  const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Open folder"), BaseDirectory());
  if (!folder.isEmpty()) OpenFolder(folder);
}

void MainWindow::OpenFolder(const QString& folder) {
  const QString path = QFileInfo(folder).absoluteFilePath();
  project_->SetFolder(path);
  if (file_path_.isEmpty()) base_directory_ = path;
  AddRecentFolder(path);
  if (QDockWidget* dock = findChild<QDockWidget*>(QStringLiteral("project"))) dock->show();
}

void MainWindow::AddRecentFolder(const QString& path) {
  QSettings settings;
  QStringList recent = settings.value(QStringLiteral("recent_folders")).toStringList();
  recent.removeAll(path);
  recent.prepend(path);
  while (recent.size() > kMaximumRecentFiles) recent.removeLast();
  settings.setValue(QStringLiteral("recent_folders"), recent);
}

void MainWindow::StartTour() {
  if (tour_ || !MaybeSave()) return;
  QSettings().setValue(QStringLiteral("tour/shown"), true);
  const QString examples = ExamplesDirectory();
  auto open_example = [this, examples](const QString& name) {
    if (examples.isEmpty()) return;
    const QString path = examples + QStringLiteral("/") + name;
    if (QFileInfo::exists(path)) OpenFile(path, true);
  };
  auto page = [this](const QString& name) -> QWidget* {
    for (int i = 0; i < tabs_->count(); ++i) {
      if (tabs_->tabText(i) == name) return tabs_->widget(i);
    }
    return nullptr;
  };
  auto dock = [this](const QString& name) -> QWidget* {
    QDockWidget* found = findChild<QDockWidget*>(name);
    return found && found->isVisible() ? found : nullptr;
  };

  std::vector<Tour::Step> steps;
  steps.push_back(
      {QStringLiteral("Welcome to neQsim Studio"),
       QStringLiteral(
           "neQsim Studio simulates quantum circuits and quantum annealing on this computer, "
           "exactly (the full state vector, no sampling noise unless you ask for it).<p>"
           "This tour opens the <b>Bell state</b> example and walks through the window in about "
           "two minutes. The window stays usable, so try things as you go. "
           "<b>Esc</b> ends the tour; <i>Help &gt; Guided tour</i> brings it back."),
       nullptr,
       [this, open_example] {
         Stop();
         open_example(QStringLiteral("bell.nqs"));
         ShowTab(QStringLiteral("Circuit"));
       }});
  steps.push_back(
      {QStringLiteral("The program file"),
       QStringLiteral(
           "A program is a short text file. This one makes two qubits (<code>qubits 2</code>), "
           "applies <code>h</code> then <code>cx</code>, pauses after each, and measures 1000 "
           "times.<p>Everything on the right is rebuilt from this text as you type: try changing "
           "<code>cx</code> to <code>cz</code>. Mistakes are underlined, and the status bar says "
           "what is wrong."),
       [this] { return static_cast<QWidget*>(editor_); },
       nullptr});
  steps.push_back(
      {QStringLiteral("The circuit diagram"),
       QStringLiteral(
           "The diagram shows what will run, one column per time step. A loop is drawn once, "
           "framed, with an arrow back to its start (untick <b>Fold loops</b> to unroll it). "
           "Each wire is a qubit; |0⟩ is its starting state.<p>Click a gate to select "
           "its line in the file; <b>Delete</b> removes it. Red dashed lines are <b>pauses</b>, "
           "where stepping stops. <b>Ctrl + wheel</b> zooms."),
       [this] { return static_cast<QWidget*>(diagram_scroll_); },
       [this] { ShowTab(QStringLiteral("Circuit")); }});
  steps.push_back(
      {QStringLiteral("Adding gates"),
       QStringLiteral(
           "Drag a gate from here onto a wire. The statement is written into the file at that "
           "point (Undo takes it out). Hover over a gate to see what it does."),
       [this] { return static_cast<QWidget*>(palette_); },
       nullptr});
  steps.push_back(
      {QStringLiteral("Custom gates"),
       QStringLiteral(
           "A gate you define yourself (<code>gate oracle a, b, c { ... }</code>, as in the "
           "Grover example) is drawn as one box. Tick <b>Expand custom gates</b> (Ctrl+E) to see "
           "the gates inside, framed with its name."),
       [this] { return static_cast<QWidget*>(expand_box_); },
       nullptr});
  steps.push_back(
      {QStringLiteral("The Inspector"),
       QStringLiteral(
           "The Inspector describes what is selected. Here the Hadamard gate is: its matrix "
           "(rows and columns in the basis order shown) and numerical checks, such as whether "
           "it is unitary. With nothing selected it summarises the program."),
       [dock] { return dock(QStringLiteral("inspector")); },
       [this] {
         ShowTab(QStringLiteral("Circuit"));
         circuit_->SelectOperation(0);
         OperationSelected(0);
       }});
  steps.push_back(
      {QStringLiteral("Running"),
       QStringLiteral(
           "<b>Run</b> (F5) simulates the program; it has just run. <b>Counts</b> shows how "
           "often each outcome came up in the 1000 shots: about half 00 and half 11, never 01 "
           "or 10, because the qubits are entangled.<p>The whisker on each bar is a 95% Wilson "
           "interval: where the true probability lies, given that many samples. Saved "
           "programs keep a record of every run."),
       [page] { return page(QStringLiteral("Results")); },
       [this] {
         circuit_->SelectOperation(-1);
         OperationSelected(-1);
         if (!controller_->busy()) RunWhenReady([] {});
       }});
  steps.push_back(
      {QStringLiteral("Stepping through"),
       QStringLiteral(
           "<b>Step through</b> (F10) runs to the next pause and stops. The green line on the "
           "diagram marks how far the run has got; the panel below shows the state there.<p>"
           "Press <b>F10</b> again to go on to the next pause, and watch the probabilities "
           "change. <b>Stop</b> ends stepping. You stay on this tab; the State tab has the "
           "same views full size."),
       [this] { return static_cast<QWidget*>(circuit_splitter_); },
       [this] {
         ShowTab(QStringLiteral("Circuit"));
         if (controller_->stepping()) Stop();
         Step();
       }});
  steps.push_back(
      {QStringLiteral("The state"),
       QStringLiteral(
           "Four views of the state: <b>Amplitudes</b> (largest first, with phases), "
           "<b>Probabilities</b>, <b>Bloch vectors</b> (one sphere per qubit: an arrow shorter "
           "than the sphere means that qubit is entangled with the others) and "
           "<b>Entanglement</b> (entropy across each cut, in bits)."),
       [page] { return page(QStringLiteral("State")); },
       [this] { ShowTab(QStringLiteral("State")); }});
  steps.push_back(
      {QStringLiteral("Quantum annealing"),
       QStringLiteral(
           "This is the <b>MaxCut</b> example: a problem on a graph, solved by annealing. The "
           "problem's terms and graph are on the left.<p><b>Schedule</b> plots how the "
           "Hamiltonian H(s) = A(s)·H<sub>D</sub> + B(s)·H<sub>P</sub> changes as the anneal "
           "goes from s = 0 to 1. <span style='color:#0072b2'><b>Blue A(s)</b></span> is the "
           "driver: it starts strong, holding every qubit in superposition. "
           "<span style='color:#d55e00'><b>Orange B(s)</b></span> is the problem: it takes "
           "over by the end, so the qubits settle into a good answer. Drag the points to "
           "reshape them.<p><b>Spectrum</b> shows the energy gap that sets how slowly you must "
           "anneal; <b>Watch</b> records the anneal as it runs."),
       [page] { return page(QStringLiteral("Annealing")); },
       [this, open_example] {
         Stop();
         open_example(QStringLiteral("maxcut.nqs"));
         ShowTab(QStringLiteral("Annealing"));
         annealing_->ShowSubTab(QStringLiteral("Schedule"));
       }});
  steps.push_back(
      {QStringLiteral("Comparing runs"),
       QStringLiteral(
           "Once a program is saved, every run is recorded in a <code>runs</code> folder "
           "next to it: the file as it was, the seed, the exact build and all results. "
           "<b>Compare</b> lists the records, puts two side by side, and reruns any of them "
           "exactly."),
       [page] { return page(QStringLiteral("Compare")); },
       [this] { ShowTab(QStringLiteral("Compare")); }});
  steps.push_back(
      {QStringLiteral("Before you run"),
       QStringLiteral(
           "The status bar shows the first problem in the file (or ✔ No problems) and what a "
           "run will cost, memory and time, estimated before it starts. Runs that would not "
           "fit in memory are refused."),
       [this] { return static_cast<QWidget*>(statusBar()); },
       [this] { ShowTab(QStringLiteral("Circuit")); }});
  steps.push_back(
      {QStringLiteral("Where next"),
       QStringLiteral(
           "The examples are a good place to start: Grover search, phase estimation, GHZ "
           "states, Landau–Zener, spin glasses and more. Opening one gives you a copy, so the "
           "originals stay as they are.<p><b>F1</b> opens the reference manual, at the page "
           "for the word under the cursor; search it for any keyword. <i>Help &gt; Guided "
           "tour</i> shows this tour again."),
       [dock] { return dock(QStringLiteral("project")); },
       nullptr});

  tour_ = new Tour(this, std::move(steps));
  tour_->Start();
}

// ----------------------------------------------------------------- exports

void MainWindow::ExportQasm() {
  if (!preview_ || !preview_->built) return;
  std::string text;
  try {
    text = ExportOpenQasm3(*preview_->built);
  } catch (const std::exception& error) {
    QMessageBox::warning(this, QStringLiteral("Cannot export"), QString::fromUtf8(error.what()));
    return;
  }
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export OpenQASM 3"),
                                                    BaseDirectory() + "/circuit.qasm",
                                                    QStringLiteral("OpenQASM (*.qasm)"));
  if (path.isEmpty()) return;
  QFile file(path);
  if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    file.write(QByteArray::fromStdString(text));
  }
}

void MainWindow::ExportExpanded() {
  if (!preview_ || !preview_->built) return;
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export expanded program"),
                                                    BaseDirectory() + "/expanded.nqs",
                                                    QStringLiteral("neQsim (*.nqs)"));
  if (path.isEmpty()) return;
  QFile file(path);
  if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    file.write(QByteArray::fromStdString(ExportNeqsim(*preview_->built)));
  }
}

void MainWindow::ExportDiagram() {
  if (!preview_ || !preview_->built) return;
  const QString path = QFileDialog::getSaveFileName(
      this, QStringLiteral("Export circuit diagram"), BaseDirectory() + "/circuit.pdf",
      QStringLiteral("PDF (*.pdf);;SVG (*.svg);;PNG (*.png);;quantikz LaTeX (*.tex)"));
  if (path.isEmpty()) return;
  const QString suffix = QFileInfo(path).suffix().toLower();
  const QSize size = circuit_->DiagramSize();
  if (suffix == "tex") {
    try {
      preview_->built->simulator->GenerateLatexDiagram(path.toStdString());
    } catch (const std::exception& error) {
      QMessageBox::warning(this, QStringLiteral("Cannot export"), QString::fromUtf8(error.what()));
    }
    return;
  }
  if (suffix == "svg") {
    QSvgGenerator generator;
    generator.setFileName(path);
    generator.setSize(size);
    generator.setViewBox(QRect(QPoint(0, 0), size));
    QPainter painter(&generator);
    circuit_->RenderDiagram(painter);
  } else if (suffix == "png") {
    QImage image(size * 3, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.scale(3, 3);
    circuit_->RenderDiagram(painter);
    painter.end();
    image.save(path);
  } else {
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QSizeF(size.width() * 0.25, size.height() * 0.25), QPageSize::Millimeter));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setResolution(600);
    QPainter painter(&writer);
    painter.scale(writer.width() / static_cast<double>(size.width()),
                  writer.height() / static_cast<double>(size.height()));
    circuit_->RenderDiagram(painter);
  }
}

}  // namespace neqsim::gui
