#include "gui/start_page.h"

#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include "gui/project_panel.h"

namespace neqsim::gui {

namespace {

constexpr int kPathRole = Qt::UserRole;
constexpr int kExampleRole = Qt::UserRole + 1;

QLabel* Heading(const QString& text, QWidget* parent) {
  auto* label = new QLabel(text, parent);
  QFont font = label->font();
  font.setBold(true);
  font.setPointSizeF(font.pointSizeF() * 1.15);
  label->setFont(font);
  return label;
}

// A large, flat button with a title and a line of explanation.
QPushButton* Action(const QString& title, const QString& detail, const QString& icon,
                    QWidget* parent) {
  auto* button = new QPushButton(QIcon::fromTheme(icon), QStringLiteral("  %1\n  %2").arg(title, detail), parent);
  button->setFlat(true);
  button->setStyleSheet(QStringLiteral(
      "QPushButton { text-align: left; padding: 6px 8px; border: 1px solid transparent; "
      "border-radius: 6px; }"
      "QPushButton:hover { background: #eef3fd; border-color: #c9d7f2; }"));
  button->setCursor(Qt::PointingHandCursor);
  return button;
}

}  // namespace

bool StartPage::ShowAtStartup() {
  return QSettings().value(QStringLiteral("start/show"), true).toBool();
}

StartPage::StartPage(QWidget* parent) : QDialog(parent) {
  setWindowTitle(QStringLiteral("Start — neQsim Studio"));
  resize(860, 560);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 20, 24, 14);

  auto* title = new QLabel(QStringLiteral("neQsim Studio"), this);
  QFont title_font = title->font();
  title_font.setPointSizeF(title_font.pointSizeF() * 1.9);
  title_font.setBold(true);
  title->setFont(title_font);
  layout->addWidget(title);
  auto* subtitle = new QLabel(QStringLiteral("Quantum circuits and quantum annealing, simulated exactly."), this);
  subtitle->setStyleSheet(QStringLiteral("color: #666;"));
  layout->addWidget(subtitle);
  layout->addSpacing(14);

  auto* columns = new QGridLayout;
  columns->setHorizontalSpacing(36);
  layout->addLayout(columns, 1);

  // Left: start something.
  auto* start = new QVBoxLayout;
  start->addWidget(Heading(QStringLiteral("Start"), this));
  struct Entry {
    QString title;
    QString detail;
    QString icon;
    Choice choice;
  };
  const Entry entries[] = {
      {QStringLiteral("New program"), QStringLiteral("A blank program to edit"),
       QStringLiteral("document-new"), Choice::kNewProgram},
      {QStringLiteral("New program from a QUBO…"),
       QStringLiteral("Type Q; get the Ising problem and an annealing program"),
       QStringLiteral("insert-table"), Choice::kNewFromQubo},
      {QStringLiteral("New folder…"), QStringLiteral("A folder for a set of programs and their runs"),
       QStringLiteral("folder-new"), Choice::kNewFolder},
      {QStringLiteral("Open file…"), QStringLiteral("A program (.nqs) or OpenQASM file"),
       QStringLiteral("document-open"), Choice::kOpenFile},
      {QStringLiteral("Open folder…"), QStringLiteral("List its programs and runs in the Project panel"),
       QStringLiteral("folder-open"), Choice::kOpenFolder},
  };
  for (const Entry& entry : entries) {
    QPushButton* button = Action(entry.title, entry.detail, entry.icon, this);
    const Choice choice = entry.choice;
    connect(button, &QPushButton::clicked, this, [this, choice] { Choose(choice); });
    start->addWidget(button);
  }
  start->addStretch(1);
  columns->addLayout(start, 0, 0);

  // Right: recent files and folders, then the examples.
  auto* right = new QVBoxLayout;
  right->addWidget(Heading(QStringLiteral("Recent"), this));
  auto* recent = new QListWidget(this);
  recent->setFrameShape(QFrame::NoFrame);
  const QSettings settings;
  QStringList paths = settings.value(QStringLiteral("recent_folders")).toStringList();
  paths += settings.value(QStringLiteral("recent")).toStringList();
  for (const QString& path : paths) {
    const QFileInfo info(path);
    if (!info.exists()) continue;
    auto* item = new QListWidgetItem(
        QIcon::fromTheme(info.isDir() ? QStringLiteral("folder") : QStringLiteral("text-x-generic")),
        QStringLiteral("%1   %2").arg(info.isDir() ? info.fileName() + "/" : info.fileName(),
                                      QDir::toNativeSeparators(info.absolutePath())),
        recent);
    item->setData(kPathRole, info.absoluteFilePath());
    item->setToolTip(QDir::toNativeSeparators(info.absoluteFilePath()));
  }
  if (recent->count() == 0) {
    auto* none = new QListWidgetItem(QStringLiteral("Nothing yet"), recent);
    none->setFlags(Qt::NoItemFlags);
  }
  connect(recent, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
    if (item->data(kPathRole).isValid()) Choose(Choice::kOpenPath, item->data(kPathRole).toString());
  });
  connect(recent, &QListWidget::itemClicked, recent, &QListWidget::itemActivated);
  right->addWidget(recent, 1);

  right->addWidget(Heading(QStringLiteral("Examples"), this));
  auto* examples = new QListWidget(this);
  examples->setFrameShape(QFrame::NoFrame);
  const QString examples_directory = ExamplesDirectory();
  for (const QFileInfo& file :
       QDir(examples_directory).entryInfoList({QStringLiteral("*.nqs")}, QDir::Files, QDir::Name)) {
    auto* item = new QListWidgetItem(file.completeBaseName(), examples);
    item->setData(kExampleRole, file.absoluteFilePath());
  }
  examples->setFlow(QListView::LeftToRight);
  examples->setWrapping(true);
  examples->setSpacing(4);
  connect(examples, &QListWidget::itemClicked, this,
          [this](QListWidgetItem* item) { Choose(Choice::kOpenExample, item->data(kExampleRole).toString()); });
  right->addWidget(examples, 1);
  columns->addLayout(right, 0, 1);
  columns->setColumnStretch(0, 1);
  columns->setColumnStretch(1, 1);

  auto* bottom = new QHBoxLayout;
  auto* show = new QCheckBox(QStringLiteral("Show this page when neQsim Studio starts"), this);
  show->setChecked(ShowAtStartup());
  connect(show, &QCheckBox::toggled, this,
          [](bool checked) { QSettings().setValue(QStringLiteral("start/show"), checked); });
  bottom->addWidget(show);
  bottom->addStretch(1);
  auto* close = new QPushButton(QStringLiteral("Close"), this);
  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  bottom->addWidget(close);
  layout->addLayout(bottom);
}

void StartPage::Choose(Choice choice, const QString& path) {
  choice_ = choice;
  path_ = path;
  accept();
}

}  // namespace neqsim::gui
