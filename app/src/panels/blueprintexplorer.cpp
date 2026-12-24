#include "panels/blueprintexplorer.h"

#include "panels/blueprintpreview.h"
#include "panels/blueprintui.h"
#include "panels/hubdetailpage.h"
#include "theme.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/uikit.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

using namespace BlueprintUi;

namespace {

constexpr int kIdRole = Qt::UserRole + 1;

QString tone(const QString &status) {
    if (status == "passed" || status == "completed") return "success";
    if (status == "failed" || status == "denied" || status == "expired") return "error";
    if (status == "running" || status == "queued" || status == "waiting") return "warning";
    return "muted";
}

QString age(const QString &iso) {
    const auto text = ChatHistoryList::relativeAge(QDateTime::fromString(iso, Qt::ISODate), QDateTime::currentDateTimeUtc());
    return text.isEmpty() ? QString() : text == "now" ? QString("just now") : text + " ago";
}

// A section list is as tall as its rows, up to eight of them, so the sections stack like the mockup.
void fitHeight(QListWidget *list) {
    int height = 2 * list->frameWidth() + 4;
    for (int i = 0; i < qMin(list->count(), 8); ++i) height += qMax(list->sizeHintForRow(i), list->item(i)->sizeHint().height());
    list->setFixedHeight(height);
}

QListWidget *sectionList(const char *name) {
    auto *list = new QListWidget;
    list->setObjectName(name);
    list->setFrameShape(QFrame::NoFrame);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    list->setTextElideMode(Qt::ElideRight);
    list->setUniformItemSizes(true);
    return list;
}

}  // namespace

BlueprintExplorer::BlueprintExplorer(BlueprintPreview *preview, QWidget *parent) : QWidget(parent), m_preview(preview) {
    setObjectName("projectExplorer");
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 14, 12, 12);
    root->setSpacing(6);

    auto *workflowHead = new QHBoxLayout;
    workflowHead->addWidget(UiKit::eyebrow("Workflows", this), 1);
    auto *newWorkflow = new Button(this);
    newWorkflow->setObjectName("projectNewWorkflow");
    newWorkflow->setFlat(true);
    newWorkflow->setFixedSize(24, 24);
    newWorkflow->setAccessibleName("New workflow");
    newWorkflow->setToolTip("New workflow");
    newWorkflow->setIconSize(QSize(14, 14));
    newWorkflow->setIcon(Theme::coloredIcon("plus", QColor(Theme::textSecondary()), 14));
    newWorkflow->setProperty("themeIcon", "plus");
    workflowHead->addWidget(newWorkflow);
    root->addLayout(workflowHead);
    m_workflowList = sectionList("projectWorkflows");
    m_workflowList->setAccessibleName("Workflows");
    root->addWidget(m_workflowList);
    m_workflowList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_workflowList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const auto *item = m_workflowList->itemAt(at);
        const auto id = item ? item->data(kIdRole).toString() : QString();
        if (!id.isEmpty()) emit workflowMenuRequested(id, m_workflowList->viewport()->mapToGlobal(at));
    });

    root->addSpacing(6);
    auto *filesHead = new QHBoxLayout;
    filesHead->addWidget(UiKit::eyebrow("Files", this), 1);
    auto *reveal = new Button("Show in folder", this);
    reveal->setObjectName("projectFilesReveal");
    reveal->setFlat(true);
    filesHead->addWidget(reveal);
    m_reveal = reveal;
    root->addLayout(filesHead);
    m_files = new QTreeView;
    m_files->setObjectName("projectFiles");
    m_files->setAccessibleName("Files");
    m_files->setFrameShape(QFrame::NoFrame);
    m_files->setHeaderHidden(true);
    m_files->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_files->setDragEnabled(false);
    m_files->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    root->addWidget(m_files, 1);
    m_filesNote = wrapped({}, "hubMeta");
    m_filesNote->setObjectName("projectFilesMissing");
    m_filesNote->hide();
    root->addWidget(m_filesNote);

    root->addSpacing(6);
    root->addWidget(UiKit::eyebrow("Runs", this));
    m_runList = sectionList("projectRuns");
    m_runList->setAccessibleName("Runs");
    root->addWidget(m_runList);
    m_runsNote = wrapped("No runs yet", "hubMeta");
    root->addWidget(m_runsNote);
    root->addStretch(0);

    connect(newWorkflow, &Button::clicked, this, &BlueprintExplorer::newWorkflowRequested);
    const auto activate = [this](QListWidgetItem *item) {
        const auto id = item->data(kIdRole).toString();
        if (!id.isEmpty()) emit workflowActivated(id);   // "No workflows yet" has none
    };
    connect(m_workflowList, &QListWidget::itemActivated, this, activate);
    connect(m_workflowList, &QListWidget::itemClicked, this, activate);
    connect(m_runList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        emit runActivated(item->data(kIdRole).toString());
    });
    connect(m_runList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        emit runActivated(item->data(kIdRole).toString());
    });
    connect(m_files, &QTreeView::activated, this, [this](const QModelIndex &index) {
        if (m_fileModel && !m_fileModel->isDir(index)) QDesktopServices::openUrl(QUrl::fromLocalFile(m_fileModel->filePath(index)));
    });
    connect(reveal, &Button::clicked, this, [this] {
        const auto folder = m_preview->project(m_project)["folder"].toString();
        if (!folder.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    // Runs start and finish while the project is open; only a new status changes the list.
    m_runsRefresh = new QTimer(this);
    m_runsRefresh->setSingleShot(true);
    m_runsRefresh->setInterval(200);
    connect(m_runsRefresh, &QTimer::timeout, this, &BlueprintExplorer::refreshRuns);
    connect(m_preview, &BlueprintPreview::runChanged, this, [this](const QString &id) {
        const auto status = m_preview->run(id)["status"].toString();
        if (std::exchange(m_runStatuses[id], status) != status && !m_project.isEmpty()) m_runsRefresh->start();
    });
    connect(m_preview, &BlueprintPreview::savedChanged, this, &BlueprintExplorer::refresh);
    connect(m_preview, &BlueprintPreview::projectsChanged, this, &BlueprintExplorer::refresh);
}

void BlueprintExplorer::setProject(const QString &projectId, const QString &current) {
    if (projectId == m_project && current == m_current) return;   // its own signals keep the rest current
    const bool changed = projectId != m_project;
    m_project = projectId;
    m_current = current;
    if (changed) showRuns({});   // never another project's runs, even for a moment
    refresh();
    if (changed) refreshRuns();
}

void BlueprintExplorer::refresh() {
    if (m_project.isEmpty()) return;
    // Workflows: the project's saved blueprints, newest first.
    m_workflows = {};
    QList<QJsonObject> rows;
    for (const auto &value : m_preview->saved())
        if (m_preview->projectOf(value.toObject()) == m_project) rows << value.toObject();
    std::stable_sort(rows.begin(), rows.end(), [](const QJsonObject &a, const QJsonObject &b) {
        // A draft that was never saved has no date yet: it is the newest.
        const auto first = a["updated_at"].toString(), second = b["updated_at"].toString();
        return first.isEmpty() != second.isEmpty() ? first.isEmpty() : first > second;
    });
    m_workflowList->clear();
    for (const auto &row : rows) {
        m_workflows.append(row);
        auto *item = new QListWidgetItem(row["name"].toString(), m_workflowList);
        item->setData(kIdRole, row["id"].toString());
        item->setToolTip(row["name"].toString());
        if (row["id"].toString() == m_current) m_workflowList->setCurrentItem(item);
    }
    if (rows.isEmpty()) new QListWidgetItem("No workflows yet", m_workflowList);
    if (rows.isEmpty()) m_workflowList->item(0)->setFlags(Qt::NoItemFlags);
    fitHeight(m_workflowList);

    // Files: the folder as it is on disk.
    const auto project = m_preview->project(m_project);
    const auto folder = project["folder"].toString();
    const bool exists = project["folder_exists"].toBool(true) && !folder.isEmpty() && QDir(folder).exists();
    m_files->setVisible(exists);
    m_filesNote->setVisible(!exists);
    m_reveal->setVisible(exists);
    const auto home = QDir::homePath();
    const auto shown = folder.startsWith(home + "/") ? "~" + folder.mid(home.size()) : folder;
    m_filesNote->setText(folder.isEmpty() ? QString("This project has no folder.") : "Folder missing: " + shown);
    if (!exists) m_shownFolder.clear();
    else if (m_shownFolder != folder || !m_files->rootIndex().isValid()) showFolder(folder);
    if (!m_preview->live()) refreshRuns();   // offline runs come from the workflows just listed
}

// A new model each time: QFileSystemModel remembers a folder's old files, and a deleted folder that comes back would list them.
void BlueprintExplorer::showFolder(const QString &folder) {
    auto *oldModel = m_fileModel;
    auto *oldSelection = m_files->selectionModel();
    m_fileModel = new QFileSystemModel(this);
    m_fileModel->setReadOnly(true);
    m_fileModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);
    m_files->setModel(m_fileModel);
    for (int column = 1; column < m_fileModel->columnCount(); ++column) m_files->hideColumn(column);
    m_files->setRootIndex(m_fileModel->setRootPath(folder));
    delete oldSelection;
    delete oldModel;
    m_shownFolder = folder;
}

void BlueprintExplorer::refreshRuns() {
    const auto request = ++m_runsRequest;
    if (!m_preview->live()) {
        QJsonArray runs;
        for (const auto &value : m_workflows)
            for (const auto &item : m_preview->runs(value.toObject()["id"].toString())) {
                auto run = item.toObject();
                run["created_at"] = QDateTime::fromMSecsSinceEpoch(run["created"].toInteger()).toUTC().toString(Qt::ISODate);
                runs.append(run);
            }
        showRuns(runs);
        return;
    }
    m_preview->api("GET", "/blueprints/runs?limit=20&project_id=" + QUrl::toPercentEncoding(m_project), {},
        [self = QPointer(this), request](const QJsonObject &reply, const QString &error) {
        if (!self || request != self->m_runsRequest || !error.isEmpty()) return;   // keep the last list
        self->showRuns(reply["items"].toArray());
    });
}

void BlueprintExplorer::showRuns(const QJsonArray &runs) {
    QList<QJsonObject> rows;
    for (const auto &value : runs) rows << value.toObject();
    std::stable_sort(rows.begin(), rows.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a["created_at"].toString() > b["created_at"].toString();
    });
    m_runList->clear();
    for (const auto &run : rows.mid(0, 20)) {
        auto *item = new QListWidgetItem(m_runList);
        item->setData(kIdRole, run["id"].toString());
        auto *row = new QWidget;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(8, 0, 8, 0);
        layout->setSpacing(8);
        // A long name gives way with an ellipsis; when it ran stays whole.
        auto *name = new HubElideLabel("projectRunName");
        name->setFullText(run["name"].toString());
        layout->addWidget(name, 1);
        auto *when = new QLabel(age(run["created_at"].toString()));
        when->setObjectName("projectRunAge");
        layout->addWidget(when);
        auto *status = new QLabel(BlueprintPreview::statusLabel(run["status"].toString()));
        status->setObjectName("projectRunStatus");
        status->setProperty("tone", tone(run["status"].toString()));
        layout->addWidget(status);
        item->setSizeHint(QSize(0, 30));
        m_runList->setItemWidget(item, row);
    }
    fitHeight(m_runList);
    m_runList->setVisible(!rows.isEmpty());
    m_runsNote->setVisible(rows.isEmpty());
}
