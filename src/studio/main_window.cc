#include "gui/main_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProgressBar>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QSvgGenerator>
#include <QTabWidget>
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
#include "gui/results_view.h"
#include "gui/state_view.h"

namespace neqsim::gui {

namespace {

constexpr int kPreviewDelayMilliseconds = 300;
constexpr int kMaximumRecentFiles = 10;
// Runs estimated to take longer than this ask before starting.
constexpr double kLongRunSeconds = 60.0;

const char kNewFileText[] =
    "neqsim 1\n"
    "# A new experiment. F5 runs it; F10 steps from pause to pause.\n"
    "# Help > Language reference lists everything a file can contain.\n"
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
      controller_(new RunController(this)) {
  BuildLayout();
  BuildActions();
  ConnectSignals();
  preview_timer_.setSingleShot(true);
  preview_timer_.setInterval(kPreviewDelayMilliseconds);
  connect(&preview_timer_, &QTimer::timeout, this, &MainWindow::StartPreview);

  QSettings settings;
  restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray());
  restoreState(settings.value(QStringLiteral("window/state")).toByteArray());
  if (!settings.contains(QStringLiteral("window/geometry"))) resize(1400, 860);
  NewFile();
}

// ------------------------------------------------------------------ layout

void MainWindow::BuildLayout() {
  editor_ = new CodeEditor(this);

  tabs_ = new QTabWidget(this);
  auto* circuit_page = new QWidget(tabs_);
  auto* circuit_layout = new QVBoxLayout(circuit_page);
  circuit_layout->setContentsMargins(2, 2, 2, 2);
  palette_ = new GatePalette(circuit_page);
  circuit_layout->addWidget(palette_);
  auto* scroll = new QScrollArea(circuit_page);
  circuit_ = new CircuitView(scroll);
  scroll->setWidget(circuit_);
  scroll->setWidgetResizable(true);
  scroll->setBackgroundRole(QPalette::Base);
  circuit_layout->addWidget(scroll, 1);
  tabs_->addTab(circuit_page, QStringLiteral("Circuit"));
  annealing_ = new AnnealingView(tabs_);
  tabs_->addTab(annealing_, QStringLiteral("Annealing"));
  state_ = new StateView(tabs_);
  tabs_->addTab(state_, QStringLiteral("State"));
  results_ = new ResultsView(tabs_);
  tabs_->addTab(results_, QStringLiteral("Results"));
  compare_ = new CompareView(tabs_);
  tabs_->addTab(compare_, QStringLiteral("Compare"));

  auto* splitter = new QSplitter(Qt::Horizontal, this);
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
  addDockWidget(Qt::LeftDockWidgetArea, project_dock);

  inspector_ = new Inspector(this);
  auto* inspector_dock = new QDockWidget(QStringLiteral("Inspector"), this);
  inspector_dock->setObjectName(QStringLiteral("inspector"));
  inspector_dock->setWidget(inspector_);
  addDockWidget(Qt::RightDockWidgetArea, inspector_dock);
  resizeDocks({project_dock, inspector_dock}, {200, 300}, Qt::Horizontal);

  problems_label_ = new QLabel(this);
  problems_label_->setTextFormat(Qt::RichText);
  estimate_label_ = new QLabel(this);
  estimate_label_->setTextFormat(Qt::RichText);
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
  QAction* new_action = file->addAction(QStringLiteral("&New"), this, &MainWindow::NewFile);
  new_action->setShortcut(QKeySequence::New);
  QAction* open_action = file->addAction(QStringLiteral("&Open…"), this, [this] {
    if (!MaybeSave()) return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open experiment"), BaseDirectory(),
        QStringLiteral("Experiments (*.nqs *.qasm);;neQsim (*.nqs);;OpenQASM (*.qasm);;All files (*)"));
    if (!path.isEmpty()) OpenFile(path);
  });
  open_action->setShortcut(QKeySequence::Open);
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
  edit->addAction(QStringLiteral("&Undo"), QKeySequence::Undo, editor_, &QPlainTextEdit::undo);
  edit->addAction(QStringLiteral("&Redo"), QKeySequence::Redo, editor_, &QPlainTextEdit::redo);
  edit->addSeparator();
  edit->addAction(QStringLiteral("Zoom diagram in"), QKeySequence::ZoomIn, this,
                  [this] { circuit_->SetZoom(circuit_->zoom() * 1.25); });
  edit->addAction(QStringLiteral("Zoom diagram out"), QKeySequence::ZoomOut, this,
                  [this] { circuit_->SetZoom(circuit_->zoom() / 1.25); });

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
  run->addSeparator();
  convergence_action_ = run->addAction(QStringLiteral("&Convergence check"), this,
                                       &MainWindow::CheckConvergence);
  convergence_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F5));
  convergence_action_->setToolTip(QStringLiteral(
      "Anneals: rerun with twice the Trotter steps. Circuits: rerun on an independent code path "
      "(scalar kernels, no fusion). Reports whether every metric agrees."));

  QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
  for (QDockWidget* dock : findChildren<QDockWidget*>()) view->addAction(dock->toggleViewAction());

  QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
  help->addAction(QStringLiteral("&Language reference"), this, &MainWindow::ShowLanguageHelp);
  help->addAction(QStringLiteral("&Metrics"), this, &MainWindow::ShowMetricHelp);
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
    if (MaybeSave()) OpenFile(directory + QStringLiteral("/experiment.nqs"), true);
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
  controller_->StopStepping();
  circuit_->SetExecutionMarker(-1);
  file_path_ = path;
  base_directory_ = base_directory;
  title_ = title;
  editor_->setPlainText(text);
  editor_->document()->setModified(false);
  project_->SetCurrentFile(path);
  compare_->SetRunsDirectory(RunsDirectory());
  state_->Clear(QStringLiteral("Run the experiment (F5), or step through it (F10), to see its state."));
  UpdateTitle();
  StartPreview();
}

void MainWindow::NewFile() {
  if (!MaybeSave()) return;
  SetDocument(QString::fromUtf8(kNewFileText), QString(), QDir::homePath(),
              QStringLiteral("Untitled"));
}

bool MainWindow::OpenFile(const QString& path, bool as_copy) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    QMessageBox::warning(this, QStringLiteral("Cannot open"),
                         QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
    return false;
  }
  const QString text = QString::fromUtf8(file.readAll());
  const QFileInfo info(path);
  // The gallery stays pristine (and may be read-only once installed).
  const QString examples = ExamplesDirectory();
  if (!examples.isEmpty() && info.absoluteDir().canonicalPath() == examples) as_copy = true;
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
    if (name.isEmpty() || name == QStringLiteral("Untitled")) name = QStringLiteral("experiment");
    // Examples are saved into the user's own folder, not the gallery.
    const QString folder = base_directory_ == ExamplesDirectory() ? QDir::homePath() : base_directory_;
    suggestion = folder + "/" + name + ".nqs";
  }
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save experiment"), suggestion,
                                                    QStringLiteral("neQsim experiments (*.nqs)"));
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
  circuit_->SetExperiment(preview.built);
  inspector_->SetExperiment(preview.built, preview.points.size(),
                            preview.experiment && preview.experiment->settings.seed.has_value());
  inspector_->ShowOperation(circuit_->selected_operation());
  annealing_->SetExperiment(preview.built);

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
  const bool busy = controller_->busy();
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
  return QStringLiteral("experiment: %1 (fingerprint %2)\nneQsim %3, commit %4, %5")
      .arg(file_path_.isEmpty() ? title_ : file_path_, QString::fromStdString(Fingerprint(text)),
           QString::fromStdString(build.version), QString::fromStdString(build.commit),
           QString::fromStdString(build.flags));
}

void MainWindow::Run() {
  if (controller_->busy() || !CheckRunnable(true)) return;
  if (!file_path_.isEmpty() && editor_->document()->isModified()) {
    // A record must match the file on disk, so save first.
    if (!Save()) return;
  }
  circuit_->SetExecutionMarker(-1);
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
  if (controller_->busy()) return;
  if (controller_->stepping()) {
    controller_->StepToNextPause();
    return;
  }
  if (!CheckRunnable(false)) return;
  showing_results_of_stepping_ = true;
  BuildOptions options;
  options.base_directory = BaseDirectory().toStdString();
  run_label_->setText(QStringLiteral("Stepping"));
  controller_->StartStepping(*preview_->experiment, options);
}

void MainWindow::Stop() {
  if (controller_->busy()) {
    controller_->Cancel();
    return;
  }
  if (controller_->stepping()) {
    controller_->StopStepping();
    circuit_->SetExecutionMarker(-1);
    run_label_->setText(QStringLiteral("Stepping stopped"));
    UpdateRunActions();
  }
}

void MainWindow::CheckConvergence() {
  if (controller_->busy() || !CheckRunnable(true)) return;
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
                         QStringLiteral("The record's copy of the experiment no longer parses."));
    return;
  }
  RunRequest request;
  request.experiment = std::move(*outcome.experiment);
  request.options.point_seeds = record.PointSeeds();
  request.options.build.threads_override = record.Threads();
  request.options.build.backend_override = record.Backend();
  // Relative paths resolve against the original experiment's folder.
  const std::string original_path = record.json.Get("experiment").Get("path").AsString();
  request.options.build.base_directory =
      original_path.empty() ? QFileInfo(record_directory).absolutePath().toStdString()
                            : QFileInfo(QString::fromStdString(original_path)).absolutePath().toStdString();
  request.experiment_path = original_path;
  request.experiment_text = record.experiment_text;
  request.runs_directory = QFileInfo(record_directory).absolutePath().toStdString();
  request.rerun_of = record_directory.toStdString();
  rerun_original_ = record_directory;
  showing_results_of_stepping_ = false;
  run_label_->setText(QStringLiteral("Rerunning…"));
  controller_->StartRun(std::move(request));
}

void MainWindow::RunFinished(std::shared_ptr<ExperimentResults> results, const QString& record) {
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
      state_->SetState(*last.final_state, caption, QubitNames());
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
  if (snapshot->next_operation >= 0) circuit_->SetExecutionMarker(snapshot->next_operation);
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
  state_->SetState(snapshot->state, caption, QubitNames());
  ShowTab(QStringLiteral("State"));
  run_label_->setText(snapshot->finished ? QStringLiteral("Stepping finished") : caption.section(" —", 0, 0));
  UpdateRunActions();
}

void MainWindow::RunFailed(const QString& message, SourceLocation location) {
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
  if (action == QStringLiteral("step")) {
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
  } else if (action.startsWith(QStringLiteral("select:"))) {
    const int operation = action.mid(7).toInt();
    circuit_->SelectOperation(operation);
    OperationSelected(operation);
  }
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
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export expanded experiment"),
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

void MainWindow::ShowMetricHelp() {
  QString text;
  for (const auto& [name, description] : MetricDescriptions()) {
    text += QStringLiteral("%1\n    %2\n\n").arg(QString::fromStdString(name), QString::fromStdString(description));
  }
  TextDialog dialog(QStringLiteral("Metrics"),
                    QStringLiteral("Names for the <code>report</code> line, and what they mean:"),
                    text, this);
  dialog.exec();
}

void MainWindow::ShowLanguageHelp() {
  // The full reference ships as docs/nqs_format.md; this is the summary.
  const QString summary = QStringLiteral(
      "neqsim 1                          first line of every file\n"
      "qubits 3 init |0+1>               register q; init zero|one|plus|minus|random or a ket\n"
      "const theta = pi/4                constants (pi, tau, e, im; sin, cos, sqrt, exp, ...)\n"
      "gate bell a, b { h a; cx a, b }   your own gates\n"
      "unitary w = [[0, 1im], [1im, 0]]  a gate from a matrix (checked to be unitary)\n"
      "\n"
      "circuit {\n"
      "  h q[0]; cx q[0], q[1]           OpenQASM 3 gate statements\n"
      "  rz(theta) q[2]\n"
      "  for i in [0:2] { ry(i*pi/4) q[i] }      inclusive ranges, [start:step:end] too\n"
      "  ctrl @ s q[0], q[1]             modifiers: ctrl @, ctrl(2) @, inv @\n"
      "  barrier q                       accepted for OpenQASM; no effect\n"
      "  h q                             a gate on a whole register\n"
      "  pause \"label\"                   stop here when stepping (F10)\n"
      "  expect 0.5 Z0 Z1 - X2           record <O> without collapsing\n"
      "  measure q[0]                    mid-circuit measurement (collapses)\n"
      "}\n"
      "\n"
      "problem maxcut { edge 0, 1; edge 1, 2 }   also ising { field i, h; coupling i, j, J },\n"
      "                                  qubo { entry i, j, q }, partition { numbers ... },\n"
      "                                  spinglass { spins n; seed k }\n"
      "anneal { time = 10; steps = 200; trotter = 2; A(s) = 1 - s; B(s) = s; pause_every = 20 }\n"
      "\n"
      "sweep T in [1, 5, 20]             run once per value (use T in expressions)\n"
      "sweep instance in [1:10]          ... combined with: statistics over instance\n"
      "observe Z0 Z1 + 0.5 X0            expectation values of the final state\n"
      "measure q shots 1000              sample the final state\n"
      "run { seed = 42; threads = auto; backend = simd; fusion = 5 }\n"
      "report success_probability, tts99\n"
      "\n"
      "OpenQASM 2 and 3 files open directly.\n");
  TextDialog dialog(QStringLiteral("Language reference"),
                    QStringLiteral("The experiment file format at a glance. The full reference is "
                                   "docs/nqs_format.md."),
                    summary, this);
  dialog.exec();
}

}  // namespace neqsim::gui
