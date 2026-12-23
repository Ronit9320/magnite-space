#include "panels/blueprintlauncher.h"

#include "panels/blueprintnewproject.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprintui.h"
#include "panels/hubdetailpage.h"
#include "widgets/busydots.h"
#include "widgets/confirmation.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/blueprintscene.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/tabwidget.h"
#include "widgets/uikit.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

using namespace BlueprintUi;

namespace {

constexpr int kIdRole = Qt::UserRole + 1;

QColor runColor(const QString &status) {
    if (status == "passed" || status == "completed") return QColor(Theme::statusSuccess());
    if (status == "failed" || status == "denied" || status == "expired") return QColor(Theme::statusError());
    if (status == "running" || status == "queued" || status == "waiting") return QColor(Theme::statusWarning());
    return QColor(Theme::textMuted());
}

// The rounded tile at the start of a row: the tint washed over the surface, with the workflow glyph.
class TintTile : public QWidget {
public:
    TintTile(const QString &tint, int size, QWidget *parent = nullptr) : QWidget(parent), m_tint(tint) {
        setFixedSize(size, size);
        setObjectName("projectTile");
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto tone = BlueprintLauncher::tintColor(m_tint);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(Theme::statusSurface(tone.name())));
        painter.drawRoundedRect(rect(), 8, 8);
        const int glyph = width() / 2;
        Theme::coloredIcon("workflow", tone, glyph).paint(&painter, QRect((width() - glyph) / 2, (height() - glyph) / 2, glyph, glyph));
    }
private:
    QString m_tint;
};

class StatusDot : public QWidget {
public:
    explicit StatusDot(const QString &status, QWidget *parent = nullptr) : QWidget(parent), m_status(status) {
        setFixedSize(8, 8);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(runColor(m_status));
        painter.drawEllipse(rect());
    }
private:
    QString m_status;
};

QString age(const QString &iso) {
    const auto when = QDateTime::fromString(iso, Qt::ISODate);
    const auto text = ChatHistoryList::relativeAge(when, QDateTime::currentDateTimeUtc());
    return text.isEmpty() ? QString() : text == "now" ? QString("just now") : text + " ago";
}

QString lastRunText(const QJsonValue &value) {
    const auto run = value.toObject();
    if (run.isEmpty()) return "Never run";
    return BlueprintPreview::statusLabel(run["status"].toString()) + " · " + age(run["created_at"].toString());
}

// The folder as people read it: the home folder shown as ~.
QString shownFolder(const QString &folder) {
    const auto home = QDir::homePath();
    return folder.startsWith(home + "/") ? "~" + folder.mid(home.size()) : folder;
}

QWidget *stat(const QString &caption, QLabel **value) {
    auto *box = new QFrame;
    box->setObjectName("projectStat");
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(2);
    *value = label("—", "projectStatValue");
    layout->addWidget(*value);
    layout->addWidget(label(caption, "hubMeta"));
    return box;
}

QHBoxLayout *fact(QVBoxLayout *into, const QString &caption, QLabel **value) {
    auto *row = new QHBoxLayout;
    row->addWidget(label(caption, "hubMeta"));
    row->addStretch();
    *value = label({}, "projectFactValue");
    row->addWidget(*value);
    into->addLayout(row);
    return row;
}

}  // namespace

BlueprintLauncher::BlueprintLauncher(BlueprintPreview *preview, QWidget *parent)
    : QWidget(parent), m_preview(preview) {
    setObjectName("projectLauncher");
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 12);
    header->setSpacing(10);
    header->addWidget(label("Blueprint projects", "hubPageTitle"));
    m_tabs = new SegmentedTabBar;
    m_tabs->setObjectName("projectTabs");
    m_tabs->addTab("Projects");
    m_tabs->addTab("Templates");
    header->addWidget(m_tabs);
    header->addStretch(1);
    m_filter = new QLineEdit;
    m_filter->setObjectName("projectFilter");
    m_filter->setPlaceholderText("Filter projects");
    m_filter->setAccessibleName("Filter projects");
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(320);
    m_filter->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    header->addWidget(m_filter, 1);
    auto *openFolder = action("Open folder…");
    openFolder->setObjectName("projectOpenFolder");
    openFolder->setToolTip("Use a folder on disk as a project");
    header->addWidget(openFolder);
    auto *importButton = action("Import…");
    importButton->setObjectName("projectImport");
    importButton->setToolTip("Add a project from a file made with Export…");
    header->addWidget(importButton);
    auto *create = action("New project", true);
    create->setObjectName("projectNew");
    create->setIcon(Theme::coloredIcon("plus", QColor(Theme::accentText()), 16));
    header->addWidget(create);
    root->addLayout(header);
    root->addWidget(UiKit::hairline(Qt::Horizontal, this));

    m_service = wrapped({}, "blueprintWarning");
    m_service->setObjectName("projectServiceError");
    m_service->setContentsMargins(0, 8, 0, 0);
    root->addWidget(m_service);
    m_busy = new BusyMessage;
    m_busy->setObjectName("projectBusy");
    m_busy->stop();
    root->addWidget(m_busy);
    m_pages = new QStackedWidget;
    root->addWidget(m_pages, 1);

    // Projects: the list, a note on what a project is, and the detail pane.
    auto *projects = new QWidget;
    auto *split = new QHBoxLayout(projects);
    split->setContentsMargins(0, 0, 0, 0);
    split->setSpacing(0);
    auto *listSide = new QVBoxLayout;
    listSide->setContentsMargins(0, 8, 16, 0);
    m_list = new QTreeWidget;
    m_list->setObjectName("projectList");
    m_list->setAccessibleName("Projects");
    m_list->setColumnCount(4);
    m_list->setHeaderLabels({"Project", "Workflows", "Last run", "Modified"});
    UiKit::eyebrowHeader(m_list->header());
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 4; ++column) m_list->header()->setSectionResizeMode(column, QHeaderView::Fixed);
    m_list->header()->resizeSection(1, 96);
    m_list->header()->resizeSection(2, 150);
    m_list->header()->resizeSection(3, 96);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listSide->addWidget(m_list, 1);   // grows up to as tall as its rows (fitColumns), so the note sits right under them
    m_empty = wrapped("No projects match that filter.", "hubMeta");
    m_empty->hide();
    listSide->addWidget(m_empty);
    auto *note = wrapped("Each project has a folder on disk for its input files and results. Its workflows and run "
                         "history stay in Magnite.", "hubMeta");
    note->setObjectName("projectNote");
    listSide->addSpacing(16);
    listSide->addWidget(note);
    listSide->addStretch(0);   // takes only what the list leaves once every row fits
    split->addLayout(listSide, 1);
    split->addWidget(UiKit::hairline(Qt::Vertical, this));

    m_detail = new QWidget;
    m_detail->setObjectName("projectDetail");
    m_detail->setFixedWidth(340);
    auto *detail = new QVBoxLayout(m_detail);
    detail->setContentsMargins(18, 16, 0, 12);
    detail->setSpacing(8);
    m_graph = new QGraphicsView;
    m_graph->setObjectName("projectGraph");
    m_graph->setFixedHeight(150);
    m_graph->setInteractive(false);
    m_graph->setFocusPolicy(Qt::NoFocus);
    m_graph->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_graph->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_graph->setRenderHint(QPainter::Antialiasing);
    m_graph->setScene(new BlueprintScene(*m_preview, m_graph));
    detail->addWidget(m_graph);
    m_graphNote = label("No workflows yet", "projectGraphEmpty");
    m_graphNote->setAlignment(Qt::AlignCenter);
    m_graphNote->setFixedHeight(150);
    detail->addWidget(m_graphNote);
    detail->addSpacing(4);
    m_detailName = new HubElideLabel("projectDetailName");
    detail->addWidget(m_detailName);
    m_detailFolder = new HubElideLabel("projectFolder");
    detail->addWidget(m_detailFolder);
    m_missing = label("Folder missing", "projectMissing");
    detail->addWidget(m_missing);
    m_detailDescription = wrapped({}, "projectDescription");
    detail->addWidget(m_detailDescription);
    detail->addSpacing(6);
    auto *stats = new QHBoxLayout;
    stats->setSpacing(8);
    stats->addWidget(stat("Workflows", &m_workflows));
    stats->addWidget(stat("Files", &m_files));
    stats->addWidget(stat("Runs", &m_runs));
    detail->addLayout(stats);
    detail->addSpacing(6);
    fact(detail, "Model", &m_model);
    fact(detail, "Last run", &m_lastRun);
    detail->addStretch(1);
    auto *buttons = new QHBoxLayout;
    m_open = action("Open project", true);
    m_open->setObjectName("projectOpen");
    m_locate = action("Locate…", true);
    m_locate->setObjectName("projectLocate");
    m_locate->setToolTip("Choose where this project's folder is now");
    m_reveal = action("Show in folder");
    m_reveal->setObjectName("projectReveal");
    buttons->addWidget(m_open, 1);
    buttons->addWidget(m_locate, 1);
    m_more = iconAction("ellipsis", "More project actions");
    m_more->setObjectName("projectMore");
    buttons->addWidget(m_reveal);
    buttons->addWidget(m_more);
    detail->addLayout(buttons);
    split->addWidget(m_detail);
    m_pages->addWidget(projects);

    // Templates: each bundled example that can start a project.
    auto *templates = new QWidget;
    auto *templateLayout = new QVBoxLayout(templates);
    templateLayout->setContentsMargins(0, 12, 0, 0);
    templateLayout->addWidget(scroller(&m_templates), 1);
    m_pages->addWidget(templates);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        m_pages->setCurrentIndex(index);
        m_filter->setVisible(index == 0);
        if (index == 1) refreshTemplates();
    });
    connect(m_filter, &QLineEdit::textChanged, this, &BlueprintLauncher::refresh);
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item) return;
        m_selected = item->data(0, kIdRole).toString();
        showDetail();
    });
    // Double-click activates a row; Enter is handled in eventFilter, since macOS item views do not activate on it.
    connect(m_list, &QTreeWidget::itemActivated, this, &BlueprintLauncher::activate);
    m_list->installEventFilter(this);
    m_graph->viewport()->installEventFilter(this);
    connect(m_open, &Button::clicked, this, [this] { if (!m_selected.isEmpty()) emit openRequested(m_selected); });
    connect(m_locate, &Button::clicked, this, [this] { locate(m_selected); });
    connect(m_reveal, &Button::clicked, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_preview->project(m_selected)["folder"].toString()));
    });
    connect(m_more, &Button::clicked, this, [this] {
        if (m_selected.isEmpty()) return;
        QMenu menu(this);
        addProjectActions(&menu, m_selected);
        menu.exec(m_more->mapToGlobal(QPoint(0, m_more->height())));
    });
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        auto *item = m_list->itemAt(at);
        if (!item) return;
        const auto id = item->data(0, kIdRole).toString();
        QMenu menu(this);
        menu.addAction("Open project", this, [this, id] { emit openRequested(id); })
            ->setEnabled(m_preview->project(id)["folder_exists"].toBool(true));
        addProjectActions(&menu, id);
        menu.exec(m_list->viewport()->mapToGlobal(at));
    });
    connect(create, &Button::clicked, this, [this] { emit newProjectRequested({}); });
    connect(importButton, &Button::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, "Import a project",
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), "Magnite project (*.zip)");
        if (!path.isEmpty()) importFrom(path);
    });
    connect(openFolder, &Button::clicked, this, [this] {
        const auto folder = QFileDialog::getExistingDirectory(this, "Open a folder as a project", QDir::homePath());
        if (folder.isEmpty()) return;
        m_preview->openProjectFolder(folder, [self = QPointer(this)](const QJsonObject &project, const QString &error) {
            if (!self) return;
            if (!error.isEmpty()) { Ui::showNotice(self, "Open folder", error); return; }
            self->refresh();
            self->select(project["id"].toString());
            emit self->openRequested(project["id"].toString());
        });
    });
    connect(m_preview, &BlueprintPreview::projectsChanged, this, &BlueprintLauncher::refresh);
    connect(m_preview, &BlueprintPreview::serviceChanged, this, &BlueprintLauncher::showServiceError);
    refresh();
}

// A project's tint as one of the theme's existing tones, so it follows dark and light.
QColor BlueprintLauncher::tintColor(const QString &tint) {
    if (tint == "purple") return QColor(Theme::blueprintFamilyTools());
    if (tint == "blue") return QColor(Theme::comparisonSeries());
    if (tint == "green") return QColor(Theme::statusSuccess());
    if (tint == "amber") return QColor(Theme::statusWarning());
    if (tint == "slate") return QColor(Theme::textMuted());
    return QColor(Theme::accentLabel());
}

QString BlueprintLauncher::selected() const { return m_selected; }

void BlueprintLauncher::addProjectActions(QMenu *menu, const QString &id) {
    menu->addAction("Edit details…", this, [this, id] { editProject(id); });
    menu->addAction("Export…", this, [this, id] { chooseExport(id); });
    menu->addSeparator();
    // My workflows and Examples are built in: the service keeps them.
    menu->addAction("Delete project…", this, [this, id] { deleteProject(id); })
        ->setEnabled(m_preview->project(id)["builtin"].toString().isEmpty());
}

void BlueprintLauncher::editProject(const QString &id) {
    const auto project = m_preview->project(id);
    if (project.isEmpty()) return;
    auto *dialog = new BlueprintNewProjectDialog(m_preview, {}, this, project);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void BlueprintLauncher::deleteProject(const QString &id) {
    const auto project = m_preview->project(id);
    if (project.isEmpty()) return;
    const int workflows = project["workflow_count"].toInt();
    const auto moves = workflows ? QString("Its %1 to My workflows. ")
                                       .arg(countOf(workflows, "workflow") + (workflows == 1 ? " moves" : " move"))
                                 : QString();
    if (!Ui::confirmRemoval(this, "Delete project", QString("Delete the project “%1”?\n\n%2The files in %3 stay on your disk.")
            .arg(project["name"].toString(), moves, shownFolder(project["folder"].toString())), "Delete"))
        return;
    m_preview->deleteProject(id, [self = QPointer(this)](const QJsonObject &, const QString &error) {
        if (self && !error.isEmpty()) Ui::showNotice(self, "Delete project", error);
    });
}

void BlueprintLauncher::chooseExport(const QString &id) {
    const auto name = BlueprintPreview::projectSlug(m_preview->project(id)["name"].toString()) + ".zip";
    const auto path = QFileDialog::getSaveFileName(this, "Export the project",
        QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath(name), "Magnite project (*.zip)");
    if (!path.isEmpty()) exportTo(id, path);
}

void BlueprintLauncher::exportTo(const QString &id, const QString &path) {
    // The archive holds saved revisions, so say when newer edits are only in this app.
    int unsaved = 0;
    for (const auto &value : m_preview->saved()) {
        const auto entry = value.toObject();
        if (m_preview->projectOf(entry) == id && (entry["dirty"].toBool() || !entry["revision"].toInt())) ++unsaved;
    }
    m_busy->start("Exporting " + m_preview->project(id)["name"].toString() + "…");
    m_preview->exportProject(id, path, [self = QPointer(this), path, unsaved](const QJsonObject &, const QString &error) {
        if (!self) return;
        self->m_busy->stop();
        if (!error.isEmpty()) { Ui::showNotice(self, "Export project", error); return; }
        auto text = "Saved to " + shownFolder(path) + ".";
        if (unsaved) text += QString("\n\n%1 unsaved edits, which are not in the file.")
                                 .arg(countOf(unsaved, "workflow") + (unsaved == 1 ? " has" : " have"));
        Ui::showNotice(self, "Export project", text);
    });
}

void BlueprintLauncher::importFrom(const QString &path) {
    m_busy->start("Importing " + QFileInfo(path).fileName() + "…");
    m_preview->importProject(path, [self = QPointer(this)](const QJsonObject &project, const QString &error) {
        if (!self) return;
        self->m_busy->stop();
        if (!error.isEmpty()) { Ui::showNotice(self, "Import project", error); return; }
        self->refresh();
        self->select(project["id"].toString());
        emit self->openRequested(project["id"].toString());
    });
}

void BlueprintLauncher::showServiceError() {
    const auto error = m_preview->serviceError().isEmpty() ? m_preview->projectsError() : m_preview->serviceError();
    m_service->setText(error);
    m_service->setVisible(!error.isEmpty());
}

void BlueprintLauncher::fitGraph() {
    if (m_graph->isVisible())
        m_graph->fitInView(m_graph->scene()->itemsBoundingRect().adjusted(-24, -24, 24, 24), Qt::KeepAspectRatio);
}

bool BlueprintLauncher::eventFilter(QObject *watched, QEvent *event) {
    // The preview is loaded while the pane may still be hidden or unsized; fit it to the room it gets.
    if (watched == m_graph->viewport() && event->type() == QEvent::Resize)
        QTimer::singleShot(0, this, &BlueprintLauncher::fitGraph);
    if (watched == m_list && event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (auto *item = m_list->currentItem()) activate(item);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BlueprintLauncher::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    // A new interface size changes the text; the fixed columns follow once the rows have taken it.
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        QTimer::singleShot(0, this, &BlueprintLauncher::fitColumns);
}

void BlueprintLauncher::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    fitColumns();
    QTimer::singleShot(0, this, &BlueprintLauncher::fitGraph);
}

void BlueprintLauncher::activate(QTreeWidgetItem *item) {
    if (!item) return;
    const auto id = item->data(0, kIdRole).toString();
    if (m_preview->project(id)["folder_exists"].toBool(true)) emit openRequested(id);
    else locate(id);
}

// The count, last run and modified columns keep a fixed width that fits their widest text.
void BlueprintLauncher::fitColumns() {
    const auto metrics = m_list->fontMetrics();
    auto *header = m_list->header();
    const auto headerWidth = [header](int column) {
        return header->fontMetrics().horizontalAdvance(header->model()->headerData(column, Qt::Horizontal).toString().toUpper()) + 32;
    };
    int counts = qMax(96, headerWidth(1)), runs = qMax(150, headerWidth(2)), ages = qMax(96, headerWidth(3));
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        auto *item = m_list->topLevelItem(i);
        counts = qMax(counts, metrics.horizontalAdvance(item->text(1)) + 32);
        if (auto *cell = m_list->itemWidget(item, 2)) runs = qMax(runs, cell->sizeHint().width() + 8);
        ages = qMax(ages, metrics.horizontalAdvance(item->text(3)) + 32);
    }
    header->resizeSection(1, counts);
    header->resizeSection(2, runs);
    header->resizeSection(3, ages);
    int height = header->sizeHint().height() + 2 * m_list->frameWidth();
    for (int i = 0; i < m_list->topLevelItemCount(); ++i)
        height += qMax(m_list->sizeHintForRow(i), m_list->topLevelItem(i)->sizeHint(0).height());
    m_list->setMaximumHeight(height);
}

void BlueprintLauncher::select(const QString &id) {
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        auto *item = m_list->topLevelItem(i);
        if (item->data(0, kIdRole).toString() != id) continue;
        m_list->setCurrentItem(item);
        return;
    }
}

QTreeWidgetItem *BlueprintLauncher::addRow(const QJsonObject &project) {
    auto *item = new QTreeWidgetItem(m_list);
    const auto id = project["id"].toString();
    item->setData(0, kIdRole, id);
    item->setSizeHint(0, QSize(0, 60));
    item->setData(0, Qt::AccessibleTextRole, project["name"].toString());

    auto *cell = new QWidget;
    cell->setObjectName("projectRow");
    auto *row = new QHBoxLayout(cell);
    row->setContentsMargins(8, 8, 8, 8);
    row->setSpacing(12);
    row->addWidget(new TintTile(project["tint"].toString(), 38), 0, Qt::AlignVCenter);
    auto *text = new QVBoxLayout;
    text->setSpacing(2);
    auto *name = new HubElideLabel("projectName");
    name->setFullText(project["name"].toString());
    text->addWidget(name);
    const bool exists = project["folder_exists"].toBool(true);
    auto *folder = new HubElideLabel(exists ? "projectFolder" : "projectFolderMissing");
    folder->setFullText(exists ? shownFolder(project["folder"].toString())
                               : "Folder missing · " + shownFolder(project["folder"].toString()));
    text->addWidget(folder);
    row->addLayout(text, 1);
    m_list->setItemWidget(item, 0, cell);

    item->setText(1, QString::number(project["workflow_count"].toInt()));
    auto *runCell = new QWidget;
    auto *run = new QHBoxLayout(runCell);
    run->setContentsMargins(4, 0, 4, 0);
    run->setSpacing(6);
    run->addWidget(new StatusDot(project["last_run"].toObject()["status"].toString()), 0, Qt::AlignVCenter);
    run->addWidget(label(lastRunText(project["last_run"]), "projectCell"), 1);
    m_list->setItemWidget(item, 2, runCell);
    item->setText(3, age(project["updated_at"].toString()));
    item->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
    return item;
}

void BlueprintLauncher::refresh() {
    showServiceError();
    const auto keep = m_selected;
    const auto query = m_filter->text().trimmed();
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    QTreeWidgetItem *chosen = nullptr;
    bool keepFound = false;
    for (const auto &value : m_preview->projects()) {
        const auto project = value.toObject();
        if (!query.isEmpty() && !project["name"].toString().contains(query, Qt::CaseInsensitive)
            && !project["description"].toString().contains(query, Qt::CaseInsensitive)
            && !project["folder"].toString().contains(query, Qt::CaseInsensitive)) continue;
        auto *item = addRow(project);
        if (keepFound) continue;
        if (project["id"].toString() == keep || !chosen) chosen = item;
        if (project["id"].toString() == keep) keepFound = true;
    }
    fitColumns();
    m_empty->setVisible(m_list->topLevelItemCount() == 0 && !query.isEmpty());
    m_detail->setVisible(m_list->topLevelItemCount() > 0);
    if (chosen) {
        m_list->setCurrentItem(chosen);
        m_selected = chosen->data(0, kIdRole).toString();
    }
    showDetail();
}

// Counted off the interface thread: a project can point at a folder with a great many files, or a slow disk.
void BlueprintLauncher::countFiles(const QString &id, const QString &folder) {
    const auto show = [self = QPointer(this), id](int files) {
        if (self && self->m_selected == id)
            self->m_files->setText(files >= 10000 ? QString("10,000+") : QLocale().toString(files));
    };
    QThreadPool::globalInstance()->start([folder, show] {
        int files = 0;
        QDirIterator it(folder, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext() && files < 10000) {
            it.next();
            if (it.fileName() != "magnite-project.json") ++files;
        }
        QMetaObject::invokeMethod(qApp, [show, files] { show(files); }, Qt::QueuedConnection);
    });
}

void BlueprintLauncher::showDetail() {
    const auto project = m_preview->project(m_selected);
    if (project.isEmpty()) return;
    const bool exists = project["folder_exists"].toBool(true);
    m_detailName->setFullText(project["name"].toString());
    m_detailFolder->setFullText(shownFolder(project["folder"].toString()));
    m_missing->setVisible(!exists);
    const auto description = project["description"].toString().trimmed();
    m_detailDescription->setText(description);
    m_detailDescription->setVisible(!description.isEmpty());
    m_workflows->setText(QLocale().toString(project["workflow_count"].toInt()));
    m_lastRun->setText(lastRunText(project["last_run"]));
    m_open->setVisible(exists);
    m_locate->setVisible(!exists);
    m_reveal->setEnabled(exists);
    // Files on disk are counted here (the folder is local); Runs and the newest graph come from the service.
    if (std::exchange(m_detailShown, m_selected) != m_selected) {
        m_files->setText("—");
        m_runs->setText("—");
        m_model->setText("—");
        m_graph->hide();
        m_graphNote->show();
        m_graphNote->setText(project["workflow_count"].toInt() ? "Loading the newest workflow…" : "No workflows yet");
    }
    if (exists) countFiles(m_selected, project["folder"].toString());
    else m_files->setText("—");
    const auto request = ++m_detailRequest;
    const auto id = m_selected;
    m_preview->api("GET", "/blueprints/runs?limit=100&project_id=" + QUrl::toPercentEncoding(id), {},
        [self = QPointer(this), request](const QJsonObject &reply, const QString &error) {
        if (!self || request != self->m_detailRequest || !error.isEmpty()) return;
        const auto count = reply["items"].toArray().size();
        self->m_runs->setText(count >= 100 ? QString("100+") : QString::number(count));
    });
    m_preview->loadProject(id, [self = QPointer(this), request](const QJsonObject &loaded, const QString &error) {
        if (!self || request != self->m_detailRequest) return;
        const auto workflows = loaded["workflows"].toArray();
        if (!error.isEmpty() || workflows.isEmpty()) {
            self->m_graph->hide();
            self->m_graphNote->show();
            self->m_graphNote->setText(error.isEmpty() ? QString("No workflows yet") : error);
            if (error.isEmpty()) self->m_model->setText("—");
            if (!self->m_preview->live()) self->m_runs->setText("0");
            return;
        }
        if (!self->m_preview->live()) {
            int runs = 0;
            for (const auto &value : workflows) runs += self->m_preview->runs(value.toObject()["id"].toString()).size();
            self->m_runs->setText(QString::number(runs));
        }
        self->m_preview->getBlueprint(workflows.first().toObject()["id"].toString(), false,
            [self, request](const QJsonObject &graph, const QString &graphError) {
            if (!self || request != self->m_detailRequest) return;
            if (!graphError.isEmpty() || graph["nodes"].toArray().isEmpty()) {
                self->m_graph->hide();
                self->m_graphNote->show();
                self->m_graphNote->setText(graphError.isEmpty() ? QString("This workflow has no steps yet") : graphError);
                return;
            }
            QString model;
            for (const auto &value : graph["nodes"].toArray()) {
                model = value.toObject()["model"].toString();
                if (!model.isEmpty()) break;
            }
            self->m_model->setText(model.isEmpty() ? QString("—") : BlueprintPreview::modelLabel(model));
            auto *scene = static_cast<BlueprintScene *>(self->m_graph->scene());
            scene->setGraph(graph);
            self->m_graphNote->hide();
            self->m_graph->show();
            self->fitGraph();
        });
    });
}

void BlueprintLauncher::locate(const QString &id) {
    const auto project = m_preview->project(id);
    if (project.isEmpty()) return;
    const auto folder = QFileDialog::getExistingDirectory(this, "Locate " + project["name"].toString(), QDir::homePath());
    if (!folder.isEmpty()) relocate(id, folder);
}

void BlueprintLauncher::relocate(const QString &id, const QString &folder) {
    // This project takes the folder, whatever is in it: a restored copy may have lost its manifest.
    m_preview->updateProject(id, {{"folder", folder}}, [self = QPointer(this)](const QJsonObject &found, const QString &error) {
        if (!self) return;
        if (!error.isEmpty()) { Ui::showNotice(self, "Locate folder", error); return; }
        self->refresh();
        self->select(found["id"].toString());
    });
}

void BlueprintLauncher::refreshTemplates() {
    clear(m_templates);
    m_preview->templates([self = QPointer(this)](const QJsonObject &reply, const QString &error) {
        if (!self) return;
        clear(self->m_templates);
        if (!error.isEmpty()) { self->m_templates->addWidget(wrapped(error, "blueprintError")); return; }
        auto *list = listSurface(self->m_templates);
        for (const auto &value : reply["items"].toArray()) {
            const auto item = value.toObject();
            auto *row = listRow(list, "workflow", QColor(Theme::textSecondary()), item["name"].toString(),
                                countOf(item["workflows"].toInt(), "workflow"));
            auto *use = action("New project from this");
            use->setObjectName("projectFromTemplate");
            use->setAccessibleName("New project from " + item["name"].toString());
            row->addWidget(use, 0, Qt::AlignVCenter);
            const auto templateId = item["id"].toString();
            connect(use, &Button::clicked, self, [self, templateId] { emit self->newProjectRequested(templateId); });
        }
        self->m_templates->addStretch();
    });
}
