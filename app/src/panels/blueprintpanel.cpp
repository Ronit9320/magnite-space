#include "panels/blueprintpanel.h"
#include "panels/blueprintexplorer.h"
#include "panels/blueprintlauncher.h"
#include "panels/blueprintnewproject.h"
#include "panels/blueprintui.h"
#include "panels/hubdetailpage.h"
#include "widgets/panelresizer.h"
#include "widgets/workflowtabs.h"
#include "widgets/uikit.h"

#include "attachments.h"
#include "widgets/attachmenttray.h"

#include "panels/blueprintautomation.h"
#include "panels/blueprintconnections.h"
#include "textformat.h"

#include "panels/blueprintpreview.h"
#include "panels/blueprintbindingfields.h"
#include "panels/blueprintinspector.h"
#include "panels/blueprintlibrarydock.h"
#include "panels/blueprintquickadd.h"
#include "panels/blueprintdetails.h"
#include "panels/blueprintnodedialog.h"
#include "panels/chatbubble.h"
#include "theme.h"
#include "widgets/blueprintscene.h"
#include "widgets/blueprintstyle.h"
#include "widgets/blueprintview.h"
#include "widgets/brandmark.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/combobox.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/floatingpanel.h"
#include "widgets/settingswindow.h"
#include "widgets/holdpaint.h"
#include "widgets/listrow.h"
#include "widgets/shortcuts.h"
#include "widgets/spinbox.h"
#include "widgets/surface.h"
#include "widgets/tabwidget.h"

#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QFileDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QPainter>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSet>
#include <utility>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

using namespace BlueprintUi;

BlueprintPanel::BlueprintPanel(BlueprintPreview *preview, QWidget *parent)
    : QWidget(parent), m_preview(preview), m_dark(Theme::isDark()), m_pages(new QStackedWidget(this)),
      m_library(new QWidget), m_workspace(new QWidget) {
    setObjectName("blueprintsWorkspace");
    setAttribute(Qt::WA_StyledBackground, true);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 17, 20, 14);
    root->addWidget(m_pages);
    m_pages->addWidget(m_library);
    m_pages->addWidget(m_workspace);
    m_launcherPage = new QWidget;
    auto *launcher = new QVBoxLayout(m_launcherPage);
    launcher->setContentsMargins(12, 0, 12, 0);
    m_launcher = new BlueprintLauncher(m_preview);
    launcher->addWidget(m_launcher);
    m_pages->addWidget(m_launcherPage);
    connect(m_launcher, &BlueprintLauncher::openRequested, this, &BlueprintPanel::openProject);
    connect(m_launcher, &BlueprintLauncher::newProjectRequested, this, &BlueprintPanel::newProject);
    setupCreatePage();
    auto *library = new QVBoxLayout(m_library);
    // Edge to edge, like Models › Discover: the header, toolbar and rows draw full-width divider lines.
    library->setContentsMargins(0, 0, 0, 0);
    library->setSpacing(0);
    m_service = wrapped({}, "blueprintWarning");
    m_service->hide();
    auto *service = new QVBoxLayout;
    service->setContentsMargins(24, 0, 24, 0);   // no height while there is nothing to warn about
    service->addWidget(m_service);
    library->addLayout(service);
    setupLibrary(library);

    // The editor and a project's list are full-bleed; the launcher and create pages keep the panel gutter.
    // Only the shown page sets the panel's minimum size: the launcher's header must not keep a compact canvas wide.
    const auto sizePages = [this] {
        for (int i = 0; i < m_pages->count(); ++i)
            m_pages->widget(i)->setSizePolicy(i == m_pages->currentIndex()
                ? QSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred)
                : QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored));
    };
    connect(m_pages, &QStackedWidget::currentChanged, this, [this, root, sizePages] {
        if (m_pages->currentWidget() == m_workspace || m_pages->currentWidget() == m_library) root->setContentsMargins(0, 0, 0, 0);
        else root->setContentsMargins(20, 17, 20, 14);
        sizePages();
        emit shownProjectChanged();
    });
    QTimer::singleShot(0, this, sizePages);
    auto *workspace = new QVBoxLayout(m_workspace);
    workspace->setContentsMargins(0, 0, 0, 0);
    workspace->setSpacing(0);
    // Outside Build the bar sits above the page; the slot puts its body on the pages' 20px gutter.
    const int shadow = FloatingPanel::shadowMargin();
    // The open project: Projects / name breadcrumb and one tab per open workflow.
    m_projectBar = new QWidget;
    m_projectBar->setObjectName("projectBar");
    auto *strip = new QVBoxLayout(m_projectBar);
    strip->setContentsMargins(0, 0, 0, 0);
    strip->setSpacing(0);
    auto *crumbs = new QHBoxLayout;
    strip->addLayout(crumbs);
    strip->addWidget(UiKit::hairline(Qt::Horizontal, m_projectBar));
    crumbs->setContentsMargins(14, 6, 20, 6);
    crumbs->setSpacing(6);
    m_explorerToggle = iconAction("panel-left", "Hide project files");
    m_explorerToggle->setObjectName("projectExplorerToggle");
    m_explorerToggle->setFixedSize(30, 30);
    m_explorerToggle->setProperty("conversationIcon", true);
    crumbs->addWidget(m_explorerToggle);
    connect(m_explorerToggle, &Button::clicked, this, [this] {
        m_explorerChosen = m_explorerColumn->isHidden();
        placeExplorer();
    });
    auto *projectsCrumb = action("‹ Projects", false, true);
    projectsCrumb->setObjectName("projectBack");
    projectsCrumb->setAccessibleName("Back to projects");
    projectsCrumb->setFlat(true);
    crumbs->addWidget(projectsCrumb);
    auto *slash = label("/", "projectCrumbSeparator");
    crumbs->addWidget(slash);
    m_projectCrumb = action({}, false, true);
    m_projectCrumb->setObjectName("projectCrumb");
    m_projectCrumb->setFlat(true);
    m_projectCrumb->setToolTip("This project's workflows");
    crumbs->addWidget(m_projectCrumb);
    m_workflowTabs = new WorkflowTabs;
    m_workflowTabs->setObjectName("projectWorkflowTabs");
    crumbs->addSpacing(8);
    crumbs->addWidget(m_workflowTabs, 1, Qt::AlignVCenter);
    m_projectBar->hide();
    workspace->addWidget(m_projectBar);
    m_barSlot = new QVBoxLayout;
    m_barSlot->setContentsMargins(20 - shadow, 0, 20 - shadow, 0);
    workspace->addLayout(m_barSlot);
    m_bar = new BlueprintTopBar;
    m_barSlot->addWidget(m_bar);
    m_views = new QStackedWidget;
    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    m_explorerColumn = new QWidget;
    auto *column = new QHBoxLayout(m_explorerColumn);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    m_explorer = new BlueprintExplorer(m_preview);
    column->addWidget(m_explorer);
    column->addWidget(UiKit::hairline(Qt::Vertical, m_explorerColumn));
    m_explorerColumn->hide();
    body->addWidget(m_explorerColumn);
    body->addWidget(m_views, 1);
    new PanelResizer(m_explorerColumn, Qt::RightEdge, "blueprintFiles", {221, 180, 420, 480});
    workspace->addLayout(body, 1);
    connect(projectsCrumb, &Button::clicked, this, [this] {
        if (m_fullscreenDialog) m_fullscreenDialog->reject();
        showProjects();
    });
    connect(m_projectCrumb, &Button::clicked, this, [this] {
        if (m_fullscreenDialog) m_fullscreenDialog->reject();
        showLibrary();
    });
    connect(m_workflowTabs, &QTabBar::currentChanged, this, [this](int index) {
        const auto id = index < 0 ? QString() : m_workflowTabs->tabData(index).toString();
        if (!id.isEmpty() && id != openId()) openBlueprint(id, switchView());
    });
    // A run whose workflow is gone shows no workflow; its tabs still lead back to theirs.
    connect(m_workflowTabs, &QTabBar::tabBarClicked, this, [this](int index) {
        if (index >= 0 && index == m_workflowTabs->currentIndex() && m_graph.isEmpty())
            openBlueprint(m_workflowTabs->tabData(index).toString(), switchView());
    });
    connect(m_workflowTabs, &QTabBar::tabCloseRequested, this, &BlueprintPanel::closeWorkflowTab);
    connect(m_explorer, &BlueprintExplorer::workflowActivated, this, [this](const QString &id) {
        if (id != openId()) openBlueprint(id, switchView());
    });
    connect(m_explorer, &BlueprintExplorer::runActivated, this, &BlueprintPanel::openRun);
    connect(m_explorer, &BlueprintExplorer::newWorkflowRequested, this, &BlueprintPanel::showCreatePage);
    connect(m_explorer, &BlueprintExplorer::workflowMenuRequested, this, [this](const QString &id, const QPoint &at) {
        QMenu menu(this);
        menu.addAction("Open", this, [this, id] { openBlueprint(id); });
        addMoveActions(menu.addMenu("Move to project"), id);
        menu.addSeparator();
        menu.addAction("Delete blueprint…", this, [this, id] { deleteBlueprint(id); });
        menu.exec(at);
    });
    const auto page = [](QWidget *content) {
        auto *inset = new QWidget;
        auto *layout = new QVBoxLayout(inset);
        layout->setContentsMargins(20, 0, 20, 14);
        layout->addWidget(content);
        return inset;
    };
    setupEditor();
    m_views->addWidget(page(setupRun()));
    m_views->addWidget(page(scroller(&m_history)));

    const auto outOfFullscreen = [this] { if (m_fullscreenDialog) m_fullscreenDialog->reject(); };
    connect(m_bar, &BlueprintTopBar::backClicked, this, [this, outOfFullscreen] { outOfFullscreen(); showLibrary(); });
    connect(m_bar, &BlueprintTopBar::moreMenuOpening, this, [this](QMenu *menu) {
        addMoveActions(menu->addMenu("Move to project"), openId());
    });
    connect(m_bar, &BlueprintTopBar::viewChanged, this, &BlueprintPanel::showView);
    connect(m_bar, &BlueprintTopBar::issueClicked, this, &BlueprintPanel::checkValidation);
    connect(m_bar, &BlueprintTopBar::publishClicked, this, &BlueprintPanel::publish);
    connect(m_bar, &BlueprintTopBar::reloadClicked, this, [this, outOfFullscreen] { outOfFullscreen(); reloadRevision(); });
    connect(m_bar, &BlueprintTopBar::runClicked, this, [this] {
        // On the Run tab, Run starts what is set up there (as Start run does); elsewhere it runs on the canvas.
        if (m_bar->view() == BlueprintTopBar::View::Run) {
            if (m_start->isEnabled()) startRun();
        } else runFromCanvas();
    });
    connect(m_bar, &BlueprintTopBar::runMenuRequested, this, &BlueprintPanel::showRunMenu);
    connect(m_bar, &BlueprintTopBar::editDetailsClicked, this, [this, outOfFullscreen] { outOfFullscreen(); editDetails(); });
    connect(m_bar, &BlueprintTopBar::duplicateClicked, this, [this, outOfFullscreen] {
        outOfFullscreen();
        if (!m_graph.isEmpty()) duplicate(m_graph);
    });
    connect(m_bar, &BlueprintTopBar::deleteClicked, this, [this, outOfFullscreen] {
        outOfFullscreen();
        deleteBlueprint(openId());
    });
    connect(m_bar, &BlueprintTopBar::fullscreenClicked, this, &BlueprintPanel::toggleFullscreen);
    connect(m_preview, &BlueprintPreview::savedChanged, this, &BlueprintPanel::refreshLibrary);
    connect(m_preview, &BlueprintPreview::savedChanged, this, &BlueprintPanel::syncProject);
    connect(m_preview, &BlueprintPreview::savedChanged, this, &BlueprintPanel::chooseOnlyWorkflow);
    connect(m_preview, &BlueprintPreview::projectsChanged, this, [this] {
        syncProject();
        if (m_pages->currentWidget() == m_library) refreshLibrary();
    });
    connect(m_preview, &BlueprintPreview::runChanged, this, [this](const QString &id) {
        // The list shows each blueprint's last status; progress within a run does not change it.
        const auto status = m_preview->run(id)["status"].toString();
        if (std::exchange(m_runStatuses[id], status) != status) m_libraryRefresh->start();
        if (id == m_runId) refreshRun();
        if (id == m_canvasRunId) showCanvasRun(m_preview->run(id));
        refreshDetails();
        if (m_bar->view() == BlueprintTopBar::View::RunHistory) refreshHistory();
    });
    connect(m_preview, &BlueprintPreview::serviceChanged, this, [this] {
        const auto error = m_preview->serviceError();
        m_service->setText(error);
        m_service->setVisible(!error.isEmpty());
        if (m_preview->live()) {
            m_bar->setConnected(m_preview->connected());
            refreshRunOptions();
            refreshRun();
        }
    });
    connect(m_preview, &BlueprintPreview::optionsChanged, this, [this] {
        if (!m_graph.isEmpty()) {
            m_canvas->setGraph(m_graph);
            refreshRunOptions();
        }
    });
    if (m_preview->live()) {
        m_service->setText(m_preview->serviceError());
        m_service->setVisible(!m_service->text().isEmpty());
    }
    showProjects();
}

void BlueprintPanel::showProjects() {
    ++m_navigation;
    m_preview->refreshProjects();
    m_launcher->refresh();
    if (!m_preview->currentProject().isEmpty()) m_launcher->select(m_preview->currentProject());
    m_pages->setCurrentWidget(m_launcherPage);
}

void BlueprintPanel::openProject(const QString &id) {
    enterProject(id);
    m_launcher->select(id);
    showLibrary();
}

void BlueprintPanel::enterProject(const QString &id) {
    if (id == m_preview->currentProject()) return;
    m_explorerYielded = false;
    {
        const QSignalBlocker blocker(m_workflowTabs);
        while (m_workflowTabs->count()) m_workflowTabs->removeTab(0);
    }
    m_preview->setCurrentProject(id);
    emit shownProjectChanged();
}

QString BlueprintPanel::shownProject() const {
    return m_pages->currentWidget() == m_launcherPage ? QString() : m_preview->currentProject();
}

void BlueprintPanel::newProject(const QString &templateId) {
    auto *dialog = new BlueprintNewProjectDialog(m_preview, templateId, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &BlueprintNewProjectDialog::created, this, [this](const QJsonObject &project) {
        m_launcher->refresh();
        openProject(project["id"].toString());
    });
    dialog->open();
}

namespace {
constexpr int kExplorerRoomyPanelWidth = 1280;   // fits the explorer, node library, canvas and inspector
constexpr int kExplorerMinPanelWidth = 1040;   // the window's default size (a 1060px panel) shows the explorer
}

void BlueprintPanel::placeExplorer() {
    const bool open = !m_projectBar->isHidden();
    const bool shown = open && m_explorerChosen.value_or(width() >= kExplorerMinPanelWidth
                                                              && (!m_explorerYielded || width() >= kExplorerRoomyPanelWidth));
    m_explorerColumn->setVisible(shown);
    const QString name = shown ? "Hide project files" : "Show project files";
    m_explorerToggle->setAccessibleName(name);
    m_explorerToggle->setToolTip(name);
}

void BlueprintPanel::syncProject() {
    const auto projectId = m_preview->currentProject();
    const auto project = m_preview->project(projectId);
    m_projectBar->setVisible(!project.isEmpty());
    placeExplorer();
    refreshWorkflowPicker();
    if (project.isEmpty()) return;
    m_projectCrumb->setText(project["name"].toString());
    const auto id = openId();
    m_explorer->setProject(projectId, id);
    const QSignalBlocker blocker(m_workflowTabs);
    // Tabs follow their workflows: renamed with them, gone once they are deleted or in another project.
    const auto saved = m_preview->saved();
    for (int i = m_workflowTabs->count() - 1; i >= 0; --i) {
        const auto tab = m_workflowTabs->tabData(i).toString();
        const auto entry = findById(saved, tab);
        const bool gone = entry.isEmpty() ? m_preview->blueprint(tab).isEmpty() : m_preview->projectOf(entry) != projectId;
        if (gone) { m_workflowTabs->removeTab(i); continue; }
        const auto name = entry.isEmpty() ? m_workflowTabs->tabText(i) : entry["name"].toString();
        m_workflowTabs->setTabText(i, name);
        m_workflowTabs->setTabToolTip(i, name);
        if (auto *close = m_workflowTabs->tabButton(i, QTabBar::RightSide)) close->setAccessibleName("Close " + name);
    }
    for (int i = 0; i < m_workflowTabs->count(); ++i)
        if (m_workflowTabs->tabData(i).toString() == id) m_workflowTabs->setCurrentIndex(i);
}

void BlueprintPanel::addWorkflowTab() {
    const auto id = openId();
    for (int i = 0; i < m_workflowTabs->count(); ++i)
        if (m_workflowTabs->tabData(i).toString() == id) return;
    const QSignalBlocker blocker(m_workflowTabs);
    const int at = m_workflowTabs->addTab(m_graph["name"].toString());
    m_workflowTabs->setTabData(at, id);
    auto *close = new Button(m_workflowTabs);
    close->setObjectName("projectTabClose");
    close->setFlat(true);
    close->setFixedSize(WorkflowTabs::kCloseSize, WorkflowTabs::kCloseSize);
    close->setProperty("conversationIcon", true);   // no text padding, so it keeps its square size
    close->setIconSize(QSize(12, 12));
    close->setProperty("themeIcon", "window-close");
    close->setIcon(Theme::coloredIcon("window-close", QColor(Theme::textSecondary()), 12));
    close->setAccessibleName("Close " + m_graph["name"].toString());
    close->setToolTip("Close");
    connect(close, &Button::clicked, this, [this, close] {
        for (int i = 0; i < m_workflowTabs->count(); ++i)
            if (m_workflowTabs->tabButton(i, QTabBar::RightSide) == close) { closeWorkflowTab(i); return; }
    });
    m_workflowTabs->setCloseButton(at, close);
}

void BlueprintPanel::addMoveActions(QMenu *menu, const QString &blueprintId) {
    auto entry = findById(m_preview->saved(), blueprintId);
    if (entry.isEmpty()) entry = m_preview->blueprint(blueprintId);
    const auto current = m_preview->projectOf(entry);
    for (const auto &value : m_preview->projects()) {
        const auto project = value.toObject();
        const auto id = project["id"].toString();
        if (id == current || project["builtin"] == "examples") continue;
        menu->addAction(project["name"].toString().replace('&', "&&"), this, [this, blueprintId, id] { moveWorkflow(blueprintId, id); });
    }
    if (menu->isEmpty()) menu->addAction("No other projects")->setEnabled(false);
}

void BlueprintPanel::moveWorkflow(const QString &blueprintId, const QString &projectId) {
    m_preview->moveToProject(blueprintId, projectId, [self = QPointer(this), blueprintId](const QJsonObject &, const QString &error) {
        if (!self) return;
        if (!error.isEmpty()) { Ui::showNotice(self, "Move to project", error); return; }
        if (self->m_pages->currentWidget() == self->m_library) { self->refreshLibrary(); return; }
        // The open workflow left this project: show the next one, or the project's library.
        if (self->openId() != blueprintId || self->m_pages->currentWidget() != self->m_workspace) return;
        if (self->m_workflowTabs->count() == 0) self->showLibrary();
        else self->openBlueprint(self->m_workflowTabs->tabData(self->m_workflowTabs->currentIndex()).toString(), self->switchView());
    });
}

void BlueprintPanel::closeWorkflowTab(int index) {
    const bool current = m_workflowTabs->tabData(index).toString() == openId();
    const bool opening = !current && index == m_workflowTabs->currentIndex();
    {
        const QSignalBlocker blocker(m_workflowTabs);
        m_workflowTabs->removeTab(index);
    }
    if (!current) {
        if (opening) ++m_navigation;   // its reply must not bring the closed tab back
        syncProject();
        return;
    }
    if (m_workflowTabs->count() == 0) { showLibrary(); return; }
    openBlueprint(m_workflowTabs->tabData(qMin(index, m_workflowTabs->count() - 1)).toString(), switchView());
}

void BlueprintPanel::showLibrary() {
    ++m_navigation;
    refreshLibrary();
    m_pages->setCurrentWidget(m_library);
    m_preview->refreshHistory({});
}

void BlueprintPanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // Runs can start elsewhere (Tool mode, a schedule) while another panel is open.
    if (m_pages->currentWidget() == m_library) m_preview->refreshHistory({});
}

void BlueprintPanel::showRecentRuns() {
    SettingsDetailDialog dialog(this);
    dialog.setObjectName("blueprintRecentRuns");
    dialog.setWindowTitle("Recent runs");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    QVBoxLayout *runs;
    body->addWidget(scroller(&runs), 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    body->addWidget(buttons);
    QString chosen;
    QJsonArray shown;
    const auto render = [&] {
        // Only what a row shows: a running step's progress must not rebuild the list under the pointer.
        QJsonArray next;
        for (const auto &value : m_preview->recentRuns()) {
            const auto run = value.toObject();
            QJsonObject row;
            for (const auto *key : {"id", "name", "status", "created", "ended", "target", "source", "toolChat"})
                if (run.contains(key)) row[key] = run[key];
            next.append(row);
        }
        if (runs->count() && next == shown) return;
        shown = next;
        clear(runs);
        if (shown.isEmpty()) {
            auto *empty = wrapped("Start a run to see it here.", "blueprintDetailsEmpty");
            empty->setAlignment(Qt::AlignCenter);
            runs->addWidget(empty);
        } else {
            auto *list = listSurface(runs);
            for (const auto &value : std::as_const(shown)) {
                const auto run = value.toObject();
                QStringList detail;
                if (!run["target"].toString().isEmpty()) detail << "Node test";
                detail << runSource(run) << runTime(run);
                if (run.contains("ended"))
                    detail << BlueprintPreview::duration(run["ended"].toInteger() - run["created"].toInteger());
                auto *row = listRow(list, statusIcon(run["status"].toString()), statusTone(run["status"].toString()),
                                    run["name"].toString(), detail.join(" · "));
                row->addWidget(statusLabel(run["status"].toString()));
                auto *open = action("Inspect", false, true);
                open->setAccessibleName("Inspect " + run["name"].toString());
                row->addWidget(open);
                connect(open, &Button::clicked, &dialog, [&dialog, &chosen, id = run["id"].toString()] {
                    chosen = id;
                    dialog.accept();
                });
            }
        }
        runs->addStretch();
    };
    render();
    connect(m_preview, &BlueprintPreview::runChanged, &dialog, render);
    // Scheduled runs start in the backend, so ask for them while the list is open.
    m_preview->refreshHistory({});
    auto *poll = new QTimer(&dialog);
    connect(poll, &QTimer::timeout, &dialog, [this] { m_preview->refreshHistory({}); });
    poll->start(5000);
    dialog.resize(640, 460);
    if (dialog.exec() == QDialog::Accepted && !chosen.isEmpty()) openRun(chosen);
}

// The page header and filters stay put; refreshLibrary only rebuilds the list below them.
void BlueprintPanel::setupLibrary(QVBoxLayout *page) {
    auto *header = new QHBoxLayout;
    header->setSpacing(8);
    header->setContentsMargins(24, 10, 24, 10);
    auto *back = action("‹ Projects", false, true);
    back->setObjectName("projectBack");
    back->setAccessibleName("Back to projects");
    connect(back, &Button::clicked, this, &BlueprintPanel::showProjects);
    header->addWidget(back, 0, Qt::AlignVCenter);
    m_libraryTitle = new HubElideLabel("modelsTitle");
    header->addWidget(m_libraryTitle, 1);
    const auto headerAction = [this, header](const QString &text, const QString &icon) {
        auto *button = action(text);
        if (!icon.isEmpty()) {
            button->setProperty("themeIcon", icon);
            button->setIcon(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 16));
        }
        header->addWidget(button);
        return button;
    };
    if (m_preview->live()) {
        auto *connections = headerAction("Connections", {});
        connections->setObjectName("blueprintConnectionsButton");
        connect(connections, &Button::clicked, this, [this] {
            const auto id = openBlueprintConnections(*m_preview, this);
            if (!id.isEmpty()) openBlueprint(id);
        });
    }
    auto *recent = headerAction("Recent runs", "play");
    connect(recent, &Button::clicked, this, &BlueprintPanel::showRecentRuns);
    auto *create = action("Create new", true);
    create->setObjectName("blueprintCreate");
    create->setIcon(Theme::coloredIcon("plus", QColor(Theme::accentText()), 16));
    connect(create, &Button::clicked, this, &BlueprintPanel::showCreatePage);
    header->addWidget(create);
    page->addLayout(header);
    page->addWidget(UiKit::hairline(Qt::Horizontal, m_library));

    m_libraryTools = new QWidget;
    auto *toolbar = new QVBoxLayout(m_libraryTools);
    toolbar->setContentsMargins(0, 0, 0, 0);
    toolbar->setSpacing(0);
    auto *tools = new QHBoxLayout;
    tools->setContentsMargins(24, 10, 24, 10);
    tools->setSpacing(8);
    toolbar->addLayout(tools);
    toolbar->addWidget(UiKit::hairline(Qt::Horizontal, m_libraryTools));
    m_librarySearch = new QLineEdit;
    m_librarySearch->setPlaceholderText("Search blueprints…");
    m_librarySearch->setAccessibleName("Search blueprints");
    m_librarySearch->setClearButtonEnabled(true);
    m_librarySearch->addAction(Theme::coloredIcon("search", QColor(Theme::textMuted()), 16), QLineEdit::LeadingPosition);
    tools->addWidget(m_librarySearch, 1);
    m_libraryFilter = new ComboBox;
    m_libraryFilter->setAccessibleName("Filter blueprints");
    m_libraryFilter->addItems({"All blueprints", "Saved revisions", "Drafts and edits"});
    if (!m_preview->live()) m_libraryFilter->hide();  // fixture blueprints are always saved
    tools->addWidget(m_libraryFilter);
    page->addWidget(m_libraryTools);
    m_librarySummary = new QWidget;
    auto *summary = new QHBoxLayout(m_librarySummary);
    summary->setContentsMargins(24, 10, 24, 6);
    m_libraryShown = label({}, "hubMeta");
    summary->addWidget(m_libraryShown);
    summary->addStretch(1);
    m_libraryCount = label({}, "hubMeta");
    summary->addWidget(m_libraryCount);
    page->addWidget(m_librarySummary);
    m_libraryHead = new QWidget;
    m_libraryHead->setObjectName("blueprintListHead");
    page->addWidget(m_libraryHead);
    page->addWidget(scroller(&m_libraryBody), 1);
    m_libraryBody->setContentsMargins(0, 0, 0, 0);   // rows and their dividers run edge to edge
    connect(m_librarySearch, &QLineEdit::textChanged, this, &BlueprintPanel::refreshLibrary);
    connect(m_libraryFilter, &QComboBox::currentIndexChanged, this, &BlueprintPanel::refreshLibrary);
    // Several runs can change at once; rebuild the list once, and only while it is on screen.
    m_libraryRefresh = new QTimer(this);
    m_libraryRefresh->setSingleShot(true);
    m_libraryRefresh->setInterval(150);
    connect(m_libraryRefresh, &QTimer::timeout, this, [this] {
        if (m_pages->currentWidget() == m_library) refreshLibrary();
    });
}

namespace {
constexpr int kLibraryGutter = 28;   // a long name elides before the first column, never runs up against it
constexpr int kLibraryMenu = 32;     // the ⋯ button after the last column

QString libraryAge(const QDateTime &when) {
    const auto text = ChatHistoryList::relativeAge(when, QDateTime::currentDateTimeUtc());
    return text.isEmpty() ? QString("—") : text == "now" ? QString("just now") : text + " ago";
}

QString resultText(const QJsonArray &runs) {
    return runs.isEmpty() ? QString("Not run") : BlueprintPreview::statusLabel(runs.first().toObject()["status"].toString());
}

QString resultTone(const QString &status) {
    if (status == "passed" || status == "completed" || status == "approved") return "ok";
    if (status == "failed" || status == "denied") return "error";
    if (status == "waiting" || status == "expired" || status == "interrupted") return "warn";
    if (status == "running" || status == "executing") return "info";
    return "muted";
}

// What a workflow does when it has no description: its steps, each kind of name once.
QString stepNames(const QJsonArray &nodes) {
    QStringList names;
    for (const auto &value : nodes) names << value.toObject()["name"].toString().simplified();
    names.removeAll(QString());
    names.removeDuplicates();
    return names.join(" · ");
}

QLabel *libraryCell(const QString &text, int width, const char *style = "hubRowValue") {
    auto *cell = label(text, style);
    cell->setFixedWidth(width);
    cell->setProperty("unknown", text == "—");
    return cell;
}
}  // namespace

void BlueprintPanel::refreshLibrary() {
    // A run finishing rebuilds the rows; the one the keyboard was on keeps the focus.
    QString focused;
    if (auto *row = window()->focusWidget(); row && row->objectName() == "blueprintListRow" && m_library->isAncestorOf(row))
        focused = row->property("blueprint").toString();
    clear(m_libraryBody);
    // An open project lists only its own blueprints.
    const auto projectId = m_preview->currentProject();
    const auto project = m_preview->project(projectId);
    m_libraryTitle->setFullText(project.isEmpty() ? QString("Blueprints") : project["name"].toString());
    QJsonArray saved;
    for (const auto &value : m_preview->saved())
        if (project.isEmpty() || m_preview->projectOf(value.toObject()) == projectId) saved.append(value);
    m_libraryTools->setVisible(!saved.isEmpty());
    m_librarySummary->setVisible(!saved.isEmpty());
    const auto query = m_librarySearch->text().trimmed();
    const int filter = m_libraryFilter->currentIndex();
    QJsonArray matches;
    for (const auto &value : saved) {
        const auto graph = value.toObject();
        const bool draft = !graph["revision"].toInt() || graph["dirty"].toBool();
        if ((filter == 1 && !graph["revision"].toInt()) || (filter == 2 && !draft)) continue;
        if (!graph["name"].toString().contains(query, Qt::CaseInsensitive)
            && !graph["description"].toString().contains(query, Qt::CaseInsensitive)) continue;
        matches.append(graph);
    }
    auto count = matches.size() == saved.size() ? countOf(saved.size(), "blueprint")
                                                : QString("%1 of %2").arg(matches.size()).arg(countOf(saved.size(), "blueprint"));
    if (!query.isEmpty()) count += QString(" for “%1”").arg(query);
    m_libraryCount->setText(count);
    m_libraryShown->setText(m_libraryFilter->currentText());
    m_libraryHead->setVisible(!matches.isEmpty());
    if (matches.isEmpty()) {
        m_libraryBody->addStretch(2);
        auto *glyph = label({});
        glyph->setPixmap(Theme::coloredIcon(saved.isEmpty() ? "layers" : "search", QColor(Theme::textMuted()), 28).pixmap(28, 28));
        m_libraryBody->addWidget(glyph, 0, Qt::AlignHCenter);
        m_libraryBody->addSpacing(8);
        m_libraryBody->addWidget(label(saved.isEmpty() ? "No blueprints yet" : "No matching blueprints", "hubSectionTitle"),
                                 0, Qt::AlignHCenter);
        auto *hint = wrapped(saved.isEmpty() ? "Choose Create new to start with an empty canvas and add the steps you need."
                                             : "Try another search or filter.", "hubMeta");
        hint->setAlignment(Qt::AlignCenter);
        m_libraryBody->addWidget(hint);
        m_libraryBody->addStretch(3);
        return;
    }
    // Column widths follow the font, so the larger interface sizes keep every value whole.
    QLabel headProbe, valueProbe;
    UiKit::makeEyebrow(&headProbe);
    valueProbe.setObjectName("hubRowValue");
    valueProbe.ensurePolished();
    const auto room = [&](const QString &heading, const QString &widest) {
        return qMax(valueProbe.fontMetrics().horizontalAdvance(widest) + 14,
                    headProbe.fontMetrics().horizontalAdvance(heading.toUpper()) + 20);   // letter spacing after the last capital too
    };
    int result = room("Result", "Completed");
    for (const auto &value : std::as_const(matches))
        result = qMax(result, room("Result", resultText(m_preview->runs(value.toObject()["id"].toString()))));
    const QStringList headings{"Nodes", "Revision", "Updated", "Last run", "Result"};
    const QList<int> columns{room("Nodes", "1000"), room("Revision", "Draft"), room("Updated", "just now"),
                             room("Last run", "just now"), result + 8};   // the badge pads its text

    delete m_libraryHead->layout();
    qDeleteAll(m_libraryHead->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly));
    auto *headLayout = new QVBoxLayout(m_libraryHead);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(0);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(24, 4, 24, 8);
    head->setSpacing(10);
    headLayout->addLayout(head);
    headLayout->addWidget(UiKit::hairline(Qt::Horizontal, m_libraryHead));
    auto *nameHead = label("Blueprint", "hubColumnHead");
    UiKit::makeEyebrow(nameHead);
    head->addWidget(nameHead, 1);
    head->addSpacing(kLibraryGutter);
    for (int i = 0; i < headings.size(); ++i) {
        auto *heading = libraryCell(headings[i], columns[i], "hubColumnHead");
        UiKit::makeEyebrow(heading);
        if (i == headings.size() - 1) heading->setAlignment(Qt::AlignRight | Qt::AlignVCenter);   // over the right-aligned badges
        head->addWidget(heading);
    }
    auto *menuHead = new QWidget;
    menuHead->setFixedWidth(kLibraryMenu);
    head->addWidget(menuHead);

    for (const auto &value : std::as_const(matches)) addLibraryRow(value.toObject(), columns);
    m_libraryBody->addSpacing(24);
    m_libraryBody->addStretch();
    if (focused.isEmpty()) return;
    for (int i = 0; i < m_libraryBody->count(); ++i)
        if (auto *row = m_libraryBody->itemAt(i)->widget(); row && row->property("blueprint").toString() == focused)
            row->setFocus(Qt::OtherFocusReason);
}

void BlueprintPanel::addLibraryRow(const QJsonObject &graph, const QList<int> &columns) {
    const auto id = graph["id"].toString();
    const auto title = graph["name"].toString();
    const auto revision = graph["revision"].toInt();
    auto *row = new ListRow("blueprintListRow", [this, id] { openBlueprint(id); }, m_libraryBody->parentWidget());
    row->setProperty("blueprint", id);
    row->setAccessibleName(title);
    UiKit::setRowDivider(row);
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(24, 10, 24, 10);
    line->setSpacing(10);

    auto *identity = new QVBoxLayout;
    identity->setSpacing(3);
    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *name = new HubElideLabel("hubModelName", row);
    name->setFullText(title);
    name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);   // its whole width when there is room, eliding below that
    top->addWidget(name, 0);
    if (revision && graph["dirty"].toBool()) top->addWidget(UiKit::tag("Unsaved edits", "warn", row), 0, Qt::AlignVCenter);
    top->addStretch(1);
    identity->addLayout(top);
    const auto description = graph["description"].toString().simplified();
    const auto steps = stepNames(graph["nodes"].toArray());
    auto *meta = new HubElideLabel("hubRowMeta", row);
    meta->setFullText(!description.isEmpty() ? description : !steps.isEmpty() ? steps : QString("No description"));
    identity->addWidget(meta);
    line->addLayout(identity, 1);
    line->addSpacing(kLibraryGutter);

    line->addWidget(libraryCell(graph["nodes"].isArray() ? QString::number(graph["nodes"].toArray().size()) : QString("—"), columns[0]));
    line->addWidget(libraryCell(revision ? QString::number(revision) : QString("Draft"), columns[1]));
    const auto changed = QDateTime::fromString(graph["updated_at"].toString(), Qt::ISODateWithMs);
    auto *updated = libraryCell(libraryAge(changed), columns[2]);
    if (changed.isValid()) updated->setToolTip("Last saved " + changed.toLocalTime().toString("d MMM, h:mm AP"));
    line->addWidget(updated);
    const auto runs = m_preview->runs(id);
    const auto run = runs.first().toObject();
    auto *last = libraryCell(runs.isEmpty() ? QString("—") : libraryAge(QDateTime::fromMSecsSinceEpoch(run["created"].toInteger())), columns[3]);
    if (!runs.isEmpty()) last->setToolTip("Last run " + runTime(run));
    line->addWidget(last);
    auto *resultCell = new QWidget(row);
    resultCell->setFixedWidth(columns[4]);
    auto *resultLayout = new QHBoxLayout(resultCell);
    resultLayout->setContentsMargins(0, 0, 0, 0);
    resultLayout->addStretch(1);
    auto *result = UiKit::badge(resultText(runs), runs.isEmpty() ? QString("muted") : resultTone(run["status"].toString()), resultCell);
    result->setAccessibleName("Last run: " + result->text());
    resultLayout->addWidget(result);
    line->addWidget(resultCell);

    auto *more = iconAction("ellipsis", "Blueprint actions");
    more->setFixedSize(kLibraryMenu, kLibraryMenu);
    more->setAutoDefault(true);   // Enter on it opens the menu
    line->addWidget(more);
    connect(more, &Button::clicked, this, [this, more, graph] {
        showLibraryMenu(graph, more->mapToGlobal(QPoint(0, more->height())));
    });
    row->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(row, &QWidget::customContextMenuRequested, this, [this, row, graph](const QPoint &at) {
        showLibraryMenu(graph, row->mapToGlobal(at));
    });
    m_libraryBody->addWidget(row);
    row->show();   // a hidden row cannot take the focus back
}

void BlueprintPanel::showLibraryMenu(const QJsonObject &graph, const QPoint &globalPosition) {
    const auto id = graph["id"].toString();
    QMenu menu(this);
    menu.addAction("Open", this, [this, id] { openBlueprint(id); });
    if (graph["revision"].toInt()) menu.addAction("Run", this, [this, id] { showRunTab(id); });
    menu.addAction("Duplicate", this, [this, graph, id] {
        if (!m_preview->live() || graph["nodes"].isArray()) { duplicate(graph); return; }
        m_preview->getBlueprint(id, false, [self = QPointer(this)](const auto &saved, const auto &error) {
            if (!self) return;
            if (!error.isEmpty()) Ui::showNotice(self, "Blueprints", error);
            else self->duplicate(saved);
        });
    });
    addMoveActions(menu.addMenu("Move to project"), id);
    menu.addSeparator();
    menu.addAction("Delete blueprint…", this, [this, id] { deleteBlueprint(id); });
    menu.exec(globalPosition);
}

void BlueprintPanel::setupCreatePage() {
    m_createPage = new QWidget;
    m_createPage->setObjectName("blueprintCreatePage");
    m_pages->addWidget(m_createPage);
    auto *page = new QVBoxLayout(m_createPage);
    page->setContentsMargins(0, 0, 0, 0);
    auto *back = action("‹ Blueprints", false, true);
    back->setAccessibleName("Back to blueprint library");
    page->addWidget(back, 0, Qt::AlignLeft);
    connect(back, &Button::clicked, this, &BlueprintPanel::showLibrary);
    page->addStretch(2);
    auto *form = Surface::card(m_createPage);
    form->parentWidget()->setObjectName("blueprintCreateForm");
    form->parentWidget()->setFixedWidth(430);
    form->setContentsMargins(22, 22, 22, 20);
    form->setSpacing(9);
    form->addWidget(label("New blueprint", "blueprintTitle"));
    m_createProject = label({}, "hubMeta");
    m_createProject->setObjectName("blueprintCreateProject");
    form->addWidget(m_createProject);
    form->addSpacing(5);
    m_newName = new QLineEdit;
    m_newName->setMaxLength(60);
    m_newName->setPlaceholderText("e.g. Summarize documents");
    Surface::field(form, "Name", m_newName);
    m_newDescription = new QPlainTextEdit;
    m_newDescription->setPlaceholderText("What will this blueprint do?");
    m_newDescription->setTabChangesFocus(true);
    m_newDescription->setFixedHeight(88);
    Surface::field(form, "Description (optional)", m_newDescription);
    m_createError = wrapped({}, "blueprintError");
    form->addWidget(m_createError);
    auto *actions = new QHBoxLayout;
    auto *cancel = action("Cancel");
    auto *submit = action("Create blueprint", true);
    submit->setEnabled(false);
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(submit);
    form->addLayout(actions);
    page->addWidget(form->parentWidget(), 0, Qt::AlignHCenter);
    page->addStretch(3);

    connect(cancel, &Button::clicked, this, &BlueprintPanel::showLibrary);
    connect(submit, &Button::clicked, this, &BlueprintPanel::createBlueprint);
    connect(m_newName, &QLineEdit::returnPressed, this, &BlueprintPanel::createBlueprint);
    connect(m_newName, &QLineEdit::textChanged, submit, [submit](const QString &name) {
        submit->setEnabled(!name.trimmed().isEmpty());
    });
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_createPage);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &BlueprintPanel::showLibrary);
}

void BlueprintPanel::showCreatePage() {
    ++m_navigation;
    m_newName->clear();
    m_newDescription->clear();
    m_createError->hide();
    // Home opens this page directly, so it says where the blueprint goes.
    const auto project = m_preview->project(m_preview->projectOf({{"project_id", m_preview->currentProject()}}));
    m_createProject->setText("In the project “" + project["name"].toString() + "”");
    m_createProject->setVisible(!project.isEmpty());
    m_pages->setCurrentWidget(m_createPage);
    m_newName->setFocus();
}

void BlueprintPanel::createBlueprint() {
    const auto name = m_newName->text().trimmed();
    if (name.isEmpty()) return;
    const auto id = BlueprintPreview::id();
    QJsonObject graph{{"id", id}, {"revision", m_preview->live() ? 0 : 1}, {"name", name},
        {"description", m_newDescription->toPlainText().trimmed().left(160)}, {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}};
    if (m_preview->live()) graph["dirty"] = true;
    if (!m_preview->currentProject().isEmpty()) graph["project_id"] = m_preview->currentProject();
    if (!m_preview->saveBlueprint(graph)) {
        m_createError->setText("The blueprint could not be saved.");
        m_createError->show();
        return;
    }
    openBlueprint(id);
}

void BlueprintPanel::editDetails() {
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Edit blueprint details");
    auto *body = new QVBoxLayout(&dialog);
    body->addWidget(label(dialog.windowTitle(), "panelTitle"));
    auto *name = new QLineEdit(m_graph["name"].toString());
    name->setMaxLength(60);
    Surface::field(body, "Name", name);
    auto *description = new QPlainTextEdit(m_graph["description"].toString());
    description->setFixedHeight(76);
    Surface::field(body, "Description", description);
    auto *buttons = dialogButtons(&dialog, body, "Save details");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!name->text().trimmed().isEmpty()) dialog.accept();
        else name->setFocus();
    });
    dialog.resize(415, dialog.sizeHint().height());
    name->setFocus();
    if (dialog.exec() != QDialog::Accepted) return;
    auto graph = m_graph;
    graph["name"] = name->text().trimmed();
    graph["description"] = description->toPlainText().trimmed().left(160);
    saveGraph(graph);
}

void BlueprintPanel::deleteBlueprint(const QString &id) {
    const auto graph = findById(m_preview->saved(), id);
    if (graph.isEmpty()) return;
    if (!Ui::confirmRemoval(this, "Delete blueprint", QString("Delete “%1” from the library?").arg(graph["name"].toString()), "Delete")) return;
    if (m_preview->live()) {
        m_preview->removeBlueprint(id, [self = QPointer(this), id](const auto &, const auto &error) {
            if (!self) return;
            if (!error.isEmpty()) Ui::showNotice(self, "Blueprints", error);
            else if (self->openId() == id) {
                self->m_graph = {};
                self->m_runId.clear();
                self->showLibrary();
            }
        });
        return;
    }
    if (!m_preview->deleteBlueprint(id)) {
        Ui::showNotice(this, "Blueprints", "The blueprint could not be deleted.");
        return;
    }
    if (openId() == id) {
        m_graph = {};
        m_runId.clear();
        showLibrary();
    }
}

void BlueprintPanel::duplicate(const QJsonObject &graph) {
    auto copy = graph;
    copy["id"] = BlueprintPreview::id();
    copy["revision"] = m_preview->live() ? 0 : 1;
    copy["name"] = graph["name"].toString() + " copy";
    if (saveGraph(copy, false)) openBlueprint(copy["id"].toString());
}

bool BlueprintPanel::saveGraph(QJsonObject graph, bool revision) {
    if (m_preview->live()) graph["dirty"] = true;
    else if (revision) graph["revision"] = graph["revision"].toInt() + 1;
    if (!m_preview->saveBlueprint(graph)) {
        Ui::showNotice(this, "Blueprints", "The blueprint could not be saved.");
        return false;
    }
    if (graph["id"] == m_graph["id"]) {
        m_graph = graph;
        refreshEditor();
    }
    return true;
}

void BlueprintPanel::openBlueprint(const QString &id, BlueprintTopBar::View view) {
    if (m_preview->live()) {
        const auto nav = ++m_navigation;
        m_preview->getBlueprint(id, false, [self = QPointer(this), nav, view](const QJsonObject &graph, const QString &error) {
            if (!self || nav != self->m_navigation) return;
            if (!error.isEmpty()) {
                self->syncProject();   // the tab goes back to the workflow still shown
                Ui::showNotice(self, "Blueprints", error);
                return;
            }
            self->showBlueprint(graph, view);
        });
        return;
    }
    showBlueprint(m_preview->blueprint(id), view);
}

void BlueprintPanel::showBlueprint(const QJsonObject &graph, BlueprintTopBar::View view) {
    const auto id = graph["id"].toString();
    if (id != openId()) m_runFolder.clear();   // another workflow, back to its project's folder
    m_graph = graph;
    if (m_graph.isEmpty()) return;
    m_selected.clear();  // nothing is selected on open, so the inspector stays out of the way
    // Run marks belong to the blueprint they ran on.
    m_canvasRunId.clear();
    m_runOnCanvas = false;
    m_canvas->clearRunStates();
    if (m_toast) m_toast->hide();
    m_details->hide();
    const auto recent = m_preview->runs(id);
    m_runId = recent.isEmpty() ? QString{} : recent.first().toObject()["id"].toString();
    m_comparison = false;
    m_runSetup->show();
    m_pages->setCurrentWidget(m_workspace);
    // A workflow always opens inside its own project, wherever it was opened from.
    const auto entry = findById(m_preview->saved(), id);
    const auto project = m_preview->projectOf(entry.isEmpty() ? graph : entry);
    if (!project.isEmpty()) enterProject(project);
    addWorkflowTab();
    syncProject();
    m_explorer->refreshRuns();
    refreshEditor(true);
    showTest();
    showView(view);
    if (m_preview->live()) {
        m_preview->refreshHistory(id);
        if (!m_runId.isEmpty()) m_preview->loadRun(m_runId);
    }
}

void BlueprintPanel::publish() {
    if (!m_graph["dirty"].toBool()) return;
    const auto before = m_graph;
    m_workspace->setEnabled(false);
    m_preview->publish(before, [self = QPointer(this), before](const auto &saved, const auto &error) {
        if (!self) return;
        self->m_workspace->setEnabled(true);
        const bool runNext = std::exchange(self->m_runAfterPublish, false);
        if (!saved.isEmpty() && self->m_graph == before) {
            self->m_graph = saved;
            self->refreshEditor();
            self->refreshRunOptions();
            if (runNext) self->runFromCanvas();
        }
        if (!error.isEmpty()) Ui::showNotice(self, "Save blueprint", error);
    });
}

void BlueprintPanel::reloadRevision() {
    const auto id = openId();
    if (!Ui::confirmAction(this, "Reload saved revision", "Replace the edits in this draft with the latest saved revision?", "Reload")) return;
    const auto nav = m_navigation;
    m_preview->getBlueprint(id, true, [self = QPointer(this), nav](const auto &saved, const auto &error) {
        if (!self || nav != self->m_navigation) return;
        if (!error.isEmpty()) { Ui::showNotice(self, "Blueprints", error); return; }
        if (!self->m_preview->saveBlueprint(saved)) { Ui::showNotice(self, "Blueprints", "The local draft could not be updated."); return; }
        self->showBlueprint(saved);
    });
}

void BlueprintPanel::setupEditor() {
    m_canvasPages = new QStackedWidget;
    m_views->addWidget(m_canvasPages);
    m_canvas = new BlueprintView(*m_preview);
    m_canvas->installEventFilter(this);
    m_canvas->setDropValidator([this](const QJsonObject &e) {
        return m_preview->dropError(withoutEdge(m_graph, m_canvas->movingEdge()), e);
    });
    m_canvasPages->addWidget(m_canvas);
    auto *empty = new QWidget;
    m_emptyCanvas = empty;
    empty->setObjectName("blueprintEmptyCanvas");
    auto *center = new QVBoxLayout(empty);
    center->addStretch();
    auto *startIcon = label({});
    startIcon->setProperty("themeIcon", "message-circle");
    startIcon->setPixmap(Theme::coloredIcon("message-circle", QColor(Theme::textSecondary()), 20).pixmap(20, 20));
    center->addWidget(startIcon, 0, Qt::AlignHCenter);
    center->addWidget(label("Start with a node", "headingLabel"), 0, Qt::AlignHCenter);
    auto *emptyHint = wrapped(m_preview->live() ? "Start with a run input, dataset, or constant."
                                               : "Use an Input or Dataset node to supply values.");
    emptyHint->setAlignment(Qt::AlignCenter);
    center->addWidget(emptyHint);
    m_emptyAdd = action("Add node");
    connect(m_emptyAdd, &Button::clicked, this, [this] {
        openQuickAdd(m_emptyCanvas, m_emptyAdd->geometry().bottomLeft() + m_emptyAdd->parentWidget()->mapTo(m_emptyCanvas, QPoint()) + QPoint(0, 6),
                     m_canvas->centerInGraph());
    });
    center->addWidget(m_emptyAdd, 0, Qt::AlignHCenter);
    center->addStretch();
    m_canvasPages->addWidget(empty);

    // The node library: operations to add, and the nodes already in this workflow.
    const int shadow = FloatingPanel::shadowMargin();
    m_libraryPanel = new FloatingPanel;
    m_libraryPanel->setObjectName("blueprintLibraryDock");
    m_libraryPanel->setAccessibleName("Node library");
    auto *libraryLayout = new QVBoxLayout(m_libraryPanel);
    libraryLayout->setContentsMargins(4, 4, 0, 0);
    m_libraryDock = new BlueprintLibraryDock(*m_preview);
    libraryLayout->addWidget(m_libraryDock, 1);
    m_canvas->addOverlay(m_libraryPanel, OverlayEdge::Left);
    const auto resizable = [this, shadow](QWidget *panel, Qt::Edge edge, const QString &key, int normal, int least, int most) {
        auto *resizer = new PanelResizer(panel, edge, key, {normal + 2 * shadow, least + 2 * shadow, most + 2 * shadow, 300});
        resizer->setInset(shadow);
        resizer->onChanged([this](int) { m_canvas->overlayResized(); });
        m_canvas->overlayResized();
    };
    resizable(m_libraryPanel, Qt::RightEdge, "blueprintLibrary", 248, 220, 420);
    connect(m_canvas, &BlueprintView::libraryToggled, m_libraryPanel, &QWidget::setVisible);
    m_canvas->setLibraryShown(true);
    connect(m_libraryDock, &BlueprintLibraryDock::addRequested, this,
            [this](const BlueprintLibraryDock::Entry &entry) { addEntry(entry); });
    connect(m_canvas, &BlueprintView::entryDropped, this, [this](const QByteArray &json, const QPointF &graph) {
        addEntry(BlueprintLibraryDock::Entry::fromJson(json), graph);
    });
    connect(m_libraryDock, &BlueprintLibraryDock::nodeActivated, this, [this](const QString &id) {
        m_selected = id;
        m_canvas->revealNode(id);
        refreshInspector();
    });
    // "/" jumps to the library search; text fields keep it as a character.
    auto *search = new QShortcut(QKeySequence(Qt::Key_Slash), m_canvas, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(search, &QShortcut::activated, this, [this] {
        m_canvas->setLibraryShown(true);
        m_libraryDock->focusSearch();
    });

    // Today's inspector content, floating at the right while a node is selected.
    m_inspectorPanel = new FloatingPanel;
    m_inspectorPanel->setObjectName("blueprintInspector");
    m_inspectorPanel->setAccessibleName("Node inspector");
    m_inspectorPanel->setProperty("slideIn", true);
    auto *inspectorLayout = new QVBoxLayout(m_inspectorPanel);
    inspectorLayout->setContentsMargins(4, 4, 0, 0);
    auto *inspectorScroll = scroller(&m_inspector);
    inspectorScroll->setObjectName("blueprintInspectorScroll");
    m_inspector->setSpacing(6);
    m_nodeInspector = new BlueprintInspector(*m_preview);
    m_inspector->addWidget(m_nodeInspector);
    inspectorLayout->addWidget(inspectorScroll);
    // Inspector edits apply to the node they were made for, and only while it still exists.
    connect(m_nodeInspector, &BlueprintInspector::nodeChanged, this, [this](const QJsonObject &node, bool ports) {
        if (findById(m_graph["nodes"].toArray(), node["id"].toString()).isEmpty()) return;
        const auto before = m_graph;
        changeNode(node, ports);
        if (m_graph == before) m_nodeInspector->reload();
    });
    connect(m_nodeInspector, &BlueprintInspector::disconnectRequested, this, &BlueprintPanel::removeConnection);
    connect(m_nodeInspector, &BlueprintInspector::schemaRequested, this, &BlueprintPanel::editSchema);
    connect(m_nodeInspector, &BlueprintInspector::trainRequested, this, [this] {
        if (m_preview->live()) liveTraining();
        else saveTrainingRecipe();
    });
    connect(m_nodeInspector, &BlueprintInspector::testRequested, this, [this](const QString &id) { showTest(id); });
    connect(m_nodeInspector, &BlueprintInspector::saveToLibraryRequested, this, &BlueprintPanel::saveNodeTemplate);
    connect(m_nodeInspector, &BlueprintInspector::deleteRequested, this, &BlueprintPanel::removeNode);
    connect(m_nodeInspector, &BlueprintInspector::closeRequested, this, [this] {
        m_selected.clear();
        refreshInspector();
    });
    m_details = new BlueprintDetails(*m_preview, m_canvas->viewport());
    connect(m_details, &BlueprintDetails::editRequested, this, [this](const QString &id) {
        m_selected = id;
        m_canvas->revealNode(id);
        refreshInspector();
    });
    connect(m_details, &BlueprintDetails::testRequested, this, [this](const QString &id) { showTest(id); });
    connect(m_details, &BlueprintDetails::addRequested, this, [this] {
        if (m_quickAdd && m_quickAdd->isVisible()) {
            // Opened from quick-add: add it where the menu was opened, as Enter would.
            m_quickAdd->dismiss();
            const auto at = m_quickAdd->property("graph").toPointF();
            const auto from = m_quickAdd->property("fromNode").toString();
            if (from.isEmpty()) addEntry(m_detailsEntry, at);
            else addConnectedEntry(m_detailsEntry, at, from, m_quickAdd->property("outPort").toString());
            return;
        }
        addEntry(m_detailsEntry);
    });
    connect(m_nodeInspector, &BlueprintInspector::detailsRequested, this, &BlueprintPanel::showNodeDetails);
    connect(m_canvas, &BlueprintView::detailsRequested, this, &BlueprintPanel::showNodeDetails);
    connect(m_libraryDock, &BlueprintLibraryDock::detailsRequested, this, [this](const BlueprintLibraryDock::Entry &entry) {
        showEntryDetails(entry, m_libraryPanel->geometry());
    });
    m_canvas->addOverlay(m_inspectorPanel, OverlayEdge::Right);
    resizable(m_inspectorPanel, Qt::LeftEdge, "blueprintInspector", BlueprintInspector::panelWidth, 320, 620);
    m_inspectorPanel->hide();

    // The dock's Add node opens the node picker until quick-add replaces it.
    connect(m_canvas, &BlueprintView::addNodeClicked, this, [this] {
        const auto centre = m_canvas->freeArea().center();
        openQuickAdd(m_canvas->viewport(), centre - QPoint(150, 120), m_canvas->mapToScene(centre));
    });
    connect(m_canvas, &BlueprintView::nodeSelected, this, [this](const QString &id) {
        m_selected = id;
        refreshInspector();
    });
    connect(m_canvas, &BlueprintView::nodeMenuRequested, this, &BlueprintPanel::showNodeMenu);
    connect(m_canvas, &BlueprintView::deleteRequested, this, &BlueprintPanel::removeNode);
    connect(m_canvas, &BlueprintView::nodeMoved, this, [this](const QString &id, const QPoint &position) {
        if (m_preview->live()) {
            auto graph = m_graph;
            auto nodes = graph["nodes"].toArray();
            for (int i = 0; i < nodes.size(); ++i) {
                auto node = nodes.at(i).toObject();
                if (node["id"] != id) continue;
                node["x"] = position.x();
                node["y"] = position.y();
                nodes.replace(i, node);
                graph["nodes"] = nodes;
                if (m_preview->saveBlueprint(graph)) m_graph = graph;
                else {
                    refreshEditor();
                    Ui::showNotice(this, "Blueprints", "The editor layout could not be saved.");
                }
                return;
            }
        }
        auto node = findById(m_graph["nodes"].toArray(), id);
        node["x"] = position.x();
        node["y"] = position.y();
        changeNode(node);
    });
    connect(m_canvas, &BlueprintView::connectRequested, this, &BlueprintPanel::dropConnection);
    connect(m_canvas, &BlueprintView::disconnectRequested, this, &BlueprintPanel::removeConnection);
    connect(m_canvas, &BlueprintView::wireMoved, this, &BlueprintPanel::moveConnection);
    // The quick-add popup replaces the node picker for these in a later task.
    connect(m_canvas, &BlueprintView::wireDropped, this,
            [this](const QString &from, const QString &out, const QPoint &screen, const QPointF &graph) {
        openQuickAdd(m_canvas->viewport(), m_canvas->viewport()->mapFromGlobal(screen), graph, from, out);
    });
    const auto quickAddAt = [this](const QPoint &screen, const QPointF &graph) {
        openQuickAdd(m_canvas->viewport(), m_canvas->viewport()->mapFromGlobal(screen), graph);
    };
    connect(m_canvas, &BlueprintView::quickAddRequested, this, quickAddAt);
    connect(m_canvas, &BlueprintView::canvasMenuRequested, this, quickAddAt);
}

void BlueprintPanel::checkValidation(int issue) {
    const auto issues = m_preview->issues(m_graph);
    if (issue >= 0 && issue < issues.size()) {
        // Issues start with the node's name; the longest matching name is the offending node.
        QString found;
        qsizetype matched = 0;
        for (const auto &value : m_graph["nodes"].toArray()) {
            const auto node = value.toObject();
            const auto name = node["name"].toString();
            if (!name.isEmpty() && name.size() > matched && issues.at(issue).startsWith(name)) {
                found = node["id"].toString();
                matched = name.size();
            }
        }
        if (found.isEmpty()) {
            Ui::showNotice(this, "Workflow validation", issues.join('\n'));
            return;
        }
        showView(BlueprintTopBar::View::Build);
        m_selected = found;
        m_canvas->revealNode(found);
        refreshInspector();
        return;
    }
    // No issues: the live service checks bindings and the device; fixtures are ready as they are.
    if (!m_preview->live()) {
        Ui::showNotice(this, "Workflow validation", "The workflow has compatible bindings and connected inputs.");
        return;
    }
    m_preview->validateLive(m_graph, [self = QPointer(this)](const auto &caps, const auto &error) {
        if (!self) return;
        QString detail = error;
        if (detail.isEmpty()) {
            detail = "The workflow has compatible bindings and connected inputs.";
            if (caps["device"].isString()) detail += "\nLocal device: " + caps["device"].toString();
            for (const auto &key : caps["nodes"].toObject().keys()) {
                const auto node = caps["nodes"].toObject()[key].toObject();
                detail += QString("\n%1: %2 context tokens%3").arg(key).arg(node["context_tokens"].toInt())
                    .arg(node["reasoning"].toBool() ? " · supports thinking" : "");
            }
        }
        Ui::showNotice(self, "Workflow validation", detail);
    });
}

void BlueprintPanel::showRunMenu(const QPoint &globalPosition) {
    QMenu menu(m_bar);
    // The scenario or sample a canvas run uses, as chosen on the Run tab.
    for (auto *combo : {m_scenarioField->isHidden() ? nullptr : m_scenario, m_sampleField->isHidden() ? nullptr : m_sample}) {
        if (!combo) continue;
        for (int i = 0; i < combo->count(); ++i) {
            auto *choice = menu.addAction(combo->itemText(i), this, [combo, i] { combo->setCurrentIndex(i); });
            choice->setCheckable(true);
            choice->setChecked(i == combo->currentIndex());
            choice->setData(combo->itemData(i));
        }
        menu.addSeparator();
    }
    menu.addAction("Open the Run tab", this, [this] {
        if (m_fullscreenDialog) m_fullscreenDialog->reject();
        showView(BlueprintTopBar::View::Run);
    });
    menu.exec(globalPosition - QPoint(menu.sizeHint().width(), 0));
}

void BlueprintPanel::refreshEditor(bool fit) {
    if (m_graph.isEmpty()) return;
    refreshBar();
    const auto nodes = m_graph["nodes"].toArray();
    if (!m_fullscreenDialog) m_canvasPages->setCurrentWidget(nodes.isEmpty() ? m_emptyCanvas : m_canvas);
    m_bar->setFullscreenAvailable(m_fullscreenDialog || !nodes.isEmpty());
    placeBar();
    m_canvas->setGraph(m_graph);
    if (fit) m_canvas->fit();
    // Rebuild the test target menu after structural edits, keeping the selected target.
    const auto target = m_target->currentData().toString();
    const QSignalBlocker blocked(m_target);
    m_target->clear();
    m_target->addItem("Full blueprint", "");
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        m_target->addItem("Node only · " + node["name"].toString(), node["id"].toString());
    }
    m_target->setCurrentIndex(qMax(0, m_target->findData(target)));
    QHash<QString, QString> warnings;
    const auto issues = m_preview->issues(m_graph);
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        warnings.insert(node["id"].toString(),
                        BlueprintScene::warningLines(*m_preview, m_graph, node, issues).join('\n'));
    }
    m_libraryDock->setGraph(m_graph, warnings);
    refreshInspector();
    refreshDetails();
    if (m_preview->live()) refreshRunOptions();
}

void BlueprintPanel::refreshBar() {
    if (m_graph.isEmpty()) {  // a run whose blueprint is not open
        m_bar->setActions(false, false);
        return;
    }
    const auto revision = m_graph["revision"].toInt();
    const bool dirty = m_graph["dirty"].toBool();
    const bool live = m_preview->live();
    m_bar->setBlueprint(m_graph["name"].toString(),
                        revision ? QString("Revision %1%2").arg(revision).arg(dirty ? " · unpublished edits" : "")
                                 : QString("No published revision"),
                        dirty || !revision, !live);
    m_bar->setActions(live && dirty, live && dirty && revision);
    m_bar->setConnected(!live || m_preview->connected());
    m_bar->setValidation(m_preview->issues(m_graph));
    m_bar->setEditable(true);
    m_bar->setRunEnabled(true);
}

void BlueprintPanel::showView(BlueprintTopBar::View view) {
    if (view != BlueprintTopBar::View::Build && m_fullscreenDialog) m_fullscreenDialog->reject();
    m_bar->setView(view);
    m_views->setCurrentIndex(int(view));
    placeBar();
    if (view == BlueprintTopBar::View::Run) {
        m_revisionError.clear();
        refreshRunOptions();
    }
    if (view == BlueprintTopBar::View::RunHistory) {
        refreshHistory();
        m_preview->refreshHistory(openId());
    }
}

void BlueprintPanel::placeBar() {
    const bool overCanvas = m_fullscreenDialog
        || (m_views->currentIndex() == int(BlueprintTopBar::View::Build) && m_canvasPages->currentWidget() == m_canvas);
    if (overCanvas == (m_bar->parentWidget() == m_canvas)) return;
    if (overCanvas) {
        m_barSlot->removeWidget(m_bar);
        m_canvas->addOverlay(m_bar, OverlayEdge::Top);
    } else {
        m_canvas->removeOverlay(m_bar);
        m_barSlot->addWidget(m_bar);
        m_bar->show();
    }
}

void BlueprintPanel::applyCompactRule() {
    if (m_makingRoom || m_selected.isEmpty() || m_inspectorPanel->isHidden() || !m_canvas->libraryShown()) return;
    if (m_canvas->freeArea().width() >= 240) return;
    // The explorer makes room before the node library closes, unless the person asked for it.
    if (!m_explorerColumn->isHidden() && !m_explorerChosen && width() < kExplorerRoomyPanelWidth) {
        m_explorerYielded = true;
        placeExplorer();
        // Resize the canvas now. Its resize event asks for this rule again before the canvas has its new size.
        m_makingRoom = true;
        m_workspace->layout()->activate();
        m_makingRoom = false;
        if (m_canvas->freeArea().width() >= 240) return;
    }
    m_canvas->setLibraryShown(false);
}

void BlueprintPanel::refreshInspector() {
    m_canvas->setSelection(m_selected);
    const auto nodes = m_graph["nodes"].toArray();
    m_libraryDock->setCurrentNode(m_selected);
    const auto node = findById(nodes, m_selected);
    // The inspector floats in while a node is selected and leaves when nothing is.
    m_inspectorPanel->setVisible(!node.isEmpty());
    m_nodeInspector->setNode(m_graph, node.isEmpty() ? QString{} : m_selected);
    if (!node.isEmpty()) applyCompactRule();
}

void BlueprintPanel::changeNode(const QJsonObject &node, bool reconcilePorts) {
    auto graph = m_graph;
    auto nodes = graph["nodes"].toArray();
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).toObject()["id"] != node["id"]) continue;
        nodes.replace(i, node);
        graph["nodes"] = nodes;
        if (reconcilePorts) {
            const auto edges = graph["edges"].toArray();
            QJsonArray retained;
            for (int edgeIndex = 0; edgeIndex < edges.size(); ++edgeIndex) {
                const auto edge = edges.at(edgeIndex).toObject();
                if (edge["from"] == node["id"] || edge["to"] == node["id"]) {
                    auto otherEdges = edges;
                    otherEdges.removeAt(edgeIndex);
                    graph["edges"] = otherEdges;
                    if (!m_preview->connectionError(graph, edge).isEmpty()) continue;
                }
                retained.append(edge);
            }
            const auto removed = edges.size() - retained.size();
            if (removed && !Ui::confirmAction(m_canvas, "Update node",
                    QString("This change will remove %1.").arg(countOf(removed, "incompatible connection")), "Save changes")) return;
            graph["edges"] = retained;
        }
        if (!saveGraph(graph)) refreshEditor();
        return;
    }
}

void BlueprintPanel::openQuickAdd(QWidget *host, const QPoint &position, const QPointF &graph,
                                  const QString &fromNode, const QString &outPort) {
    if (!m_quickAdd) {
        m_quickAdd = new BlueprintQuickAdd(*m_preview, host);
        connect(m_quickAdd, &BlueprintQuickAdd::detailsRequested, this, [this](const BlueprintLibraryDock::Entry &entry) {
            if (m_quickAdd->parentWidget() == m_canvas) showEntryDetails(entry, m_quickAdd->geometry());
        });
        connect(m_quickAdd, &BlueprintQuickAdd::accepted, this, [this](const BlueprintLibraryDock::Entry &entry) {
            const auto at = m_quickAdd->property("graph").toPointF();
            const auto from = m_quickAdd->property("fromNode").toString();
            if (from.isEmpty()) addEntry(entry, at);
            else addConnectedEntry(entry, at, from, m_quickAdd->property("outPort").toString());
        });
    }
    // Over the canvas the menu floats above the side panels, between the top bar and the dock.
    QPoint at = position;
    QRect bounds;
    if (host == m_canvas->viewport()) {
        at += m_canvas->viewport()->pos();
        host = m_canvas;
        bounds = m_canvas->openArea();
    }
    if (m_quickAdd->parentWidget() != host) m_quickAdd->setParent(host);
    m_quickAdd->setBounds(bounds);
    m_quickAdd->setProperty("graph", graph);
    m_quickAdd->setProperty("fromNode", fromNode);
    m_quickAdd->setProperty("outPort", outPort);
    if (fromNode.isEmpty()) {
        m_quickAdd->open(at);
        return;
    }
    QString type;
    for (const auto &value : m_graph["nodes"].toArray())
        if (value.toObject()["id"].toString() == fromNode)
            for (const auto &port : value.toObject()["out"].toArray())
                if (port.toObject()["id"].toString() == outPort) type = port.toObject()["type"].toString();
    m_quickAdd->openForWire(at, BlueprintStyle::typeFamily(type), BlueprintStyle::typeColor(type),
        [this, fromNode, outPort](const BlueprintLibraryDock::Entry &entry) {
            const auto port = connectedInput(entry, fromNode, outPort);
            if (port.isEmpty()) return QString();
            for (const auto &value : entryNode(entry, {})["in"].toArray())
                if (value.toObject()["id"].toString() == port) return value.toObject()["label"].toString(port);
            return port;
        });
}

// The node an entry adds, with a fresh id, its top-left corner at a graph point.
QJsonObject BlueprintPanel::entryNode(const BlueprintLibraryDock::Entry &entry, const QPointF &at) const {
    auto node = entry.operation.isEmpty() ? entry.savedNode : m_preview->makeNode(entry.operation, BlueprintPreview::id(), 0, 0);
    if (node.isEmpty()) return {};
    node["id"] = BlueprintPreview::id();
    node["x"] = qRound(at.x());
    node["y"] = qRound(at.y());
    return node;
}

// The first input of the entry's node that accepts a wire from fromNode.outPort, or empty.
QString BlueprintPanel::connectedInput(const BlueprintLibraryDock::Entry &entry, const QString &fromNode,
                                       const QString &outPort) const {
    const auto node = entryNode(entry, {});
    if (node.isEmpty()) return {};
    auto graph = m_graph;
    auto nodes = graph["nodes"].toArray();
    nodes.append(node);
    graph["nodes"] = nodes;
    for (const auto &value : node["in"].toArray()) {
        const auto port = value.toObject()["id"].toString();
        const QJsonObject edge{{"from", fromNode}, {"out", outPort}, {"to", node["id"]}, {"in", port}};
        if (m_preview->dropError(graph, edge).isEmpty()) return port;
    }
    return {};
}

void BlueprintPanel::addConnectedEntry(const BlueprintLibraryDock::Entry &entry, const QPointF &at,
                                       const QString &fromNode, const QString &outPort) {
    const auto node = entryNode(entry, at);
    if (node.isEmpty()) return;
    auto graph = m_graph;
    auto nodes = graph["nodes"].toArray();
    nodes.append(node);
    graph["nodes"] = nodes;
    for (const auto &value : node["in"].toArray()) {
        const QJsonObject edge{{"from", fromNode}, {"out", outPort}, {"to", node["id"]}, {"in", value.toObject()["id"]}};
        QString error;
        const auto connected = m_preview->connectGraph(graph, edge, nullptr, &error);
        if (connected.isEmpty()) continue;
        // One save adds the node and its wire.
        const auto previous = m_selected;
        m_selected = node["id"].toString();
        if (saveGraph(connected)) m_canvas->revealNode(m_selected);
        else m_selected = previous;
        return;
    }
}

void BlueprintPanel::addEntry(const BlueprintLibraryDock::Entry &entry, std::optional<QPointF> at) {
    auto node = entryNode(entry, at.value_or(QPointF()));
    if (node.isEmpty()) return;
    if (!at) {
        // The middle of the canvas the floating panels leave free.
        const auto size = BlueprintScene::nodeRect(node).size();
        const auto point = m_canvas->mapToScene(m_canvas->freeArea().center()) - QPointF(size.width(), size.height()) / 2;
        node["x"] = qRound(point.x());
        node["y"] = qRound(point.y());
    }
    // A node put at a chosen spot is already in view: moving the camera would snap the canvas away from the pointer.
    addNode(node, !at);
}

void BlueprintPanel::showNodeDetails(const QString &id) {
    const auto node = findById(m_graph["nodes"].toArray(), id);
    auto *item = m_canvas->graphScene()->node(id);
    if (node.isEmpty() || !item) return;
    const auto anchor = m_canvas->mapFromScene(item->sceneBoundingRect()).boundingRect();
    m_details->showFor(BlueprintPreview::operationId(node), node, m_graph, lastStep(id), anchor);
}

QJsonObject BlueprintPanel::lastStep(const QString &node) const {
    const auto runs = m_preview->runs(openId());
    return runs.isEmpty() ? QJsonObject{} : findById(runs.first().toObject()["steps"].toArray(), node);
}

// An open node details window follows the graph and its latest run.
void BlueprintPanel::refreshDetails() {
    const auto id = m_details->nodeId();
    if (m_details->isHidden() || id.isEmpty()) return;
    m_details->refresh(findById(m_graph["nodes"].toArray(), id), m_graph, lastStep(id));
}

void BlueprintPanel::showEntryDetails(const BlueprintLibraryDock::Entry &entry, const QRect &anchor) {
    const auto operation = entry.operation.isEmpty() ? BlueprintPreview::operationId(entry.savedNode) : entry.operation;
    m_detailsEntry = entry;
    m_details->showFor(operation, entry.savedNode, {}, {}, anchor);
}

void BlueprintPanel::configureNode(const QString &id) {
    const auto node = findById(m_graph["nodes"].toArray(), id);
    if (node.isEmpty()) return;
    const auto spec = m_preview->operation(BlueprintPreview::operationId(node));
    const auto configured = configureBlueprintNode(*m_preview, m_canvas, spec["kind"].toString(), node);
    if (configured && *configured != node) changeNode(*configured, true);
}

void BlueprintPanel::saveNodeTemplate(const QString &id) {
    const auto node = findById(m_graph["nodes"].toArray(), id);
    if (node.isEmpty()) return;
    bool accepted = false;
    const auto name = QInputDialog::getText(m_canvas, "Save to node library", "Name", QLineEdit::Normal,
        node["name"].toString(), &accepted).trimmed().left(60);
    if (!accepted || name.isEmpty()) return;
    if (!m_preview->saveNodeTemplate(name, node)) {
        Ui::showNotice(m_canvas, "Saved nodes", "The node could not be saved.");
        return;
    }
}

void BlueprintPanel::addNode(const QJsonObject &source, bool reveal) {
    auto graph = m_graph;
    auto nodes = graph["nodes"].toArray();
    auto node = source;
    auto bounds = BlueprintScene::nodeRect(node);
    const auto start = bounds.topLeft();
    qreal rowHeight = bounds.height();
    QList<QRectF> occupied;
    for (const auto &value : nodes) {
        const auto box = BlueprintScene::nodeRect(value.toObject());
        rowHeight = qMax(rowHeight, box.height());
        occupied.append(box.adjusted(-18, -18, 18, 18));
    }
    for (int slot = 1; std::any_of(occupied.cbegin(), occupied.cend(), [&](const auto &box) {
        return box.intersects(bounds);
    }); ++slot) {
        bounds.moveTopLeft(start + QPointF((slot % 3) * (bounds.width() + 28), (slot / 3) * (rowHeight + 32)));
    }
    node["x"] = qRound(bounds.x());
    node["y"] = qRound(bounds.y());
    nodes.append(node);
    graph["nodes"] = nodes;
    const auto previous = m_selected;
    m_selected = node["id"].toString();
    if (!saveGraph(graph)) m_selected = previous;
    else if (reveal || bounds.topLeft() != start) m_canvas->revealNode(m_selected);
}

void BlueprintPanel::removeNode(const QString &id) {
    const auto node = findById(m_graph["nodes"].toArray(), id);
    if (node.isEmpty()) return;
    if (!Ui::confirmRemoval(m_canvas, "Delete node",
            QString("Delete “%1” and its connections?").arg(node["name"].toString()), "Delete")) return;
    auto graph = m_graph;
    QJsonArray remaining;
    QJsonArray edges;
    for (const auto &value : graph["nodes"].toArray())
        if (value.toObject()["id"].toString() != id) remaining.append(value);
    for (const auto &value : graph["edges"].toArray()) {
        const auto edge = value.toObject();
        if (edge["from"].toString() != id && edge["to"].toString() != id) edges.append(edge);
    }
    graph["nodes"] = remaining;
    graph["edges"] = edges;
    if (!saveGraph(graph)) return;
    if (m_selected == id) m_selected.clear();
    refreshInspector();
}

void BlueprintPanel::renameNode(const QString &id) {
    auto node = findById(m_graph["nodes"].toArray(), id);
    if (node.isEmpty()) return;
    bool accepted = false;
    const auto name = QInputDialog::getText(m_canvas, "Rename node", "Name", QLineEdit::Normal,
        node["name"].toString(), &accepted).trimmed().left(60);
    if (!accepted || name.isEmpty() || name == node["name"].toString()) return;
    node["name"] = name;
    changeNode(node);
}

void BlueprintPanel::showNodeMenu(const QString &id, const QPoint &screenPosition, const QPointF &) {
    const auto node = findById(m_graph["nodes"].toArray(), id);
    if (node.isEmpty()) return;
    QMenu menu(m_canvas);
    m_selected = id;
    refreshInspector();
    menu.addAction("Configure node…", this, [this, id] { configureNode(id); });
    menu.addAction("Rename…", this, [this, id] { renameNode(id); });
    // Wiring by dialog stays reachable from the keyboard here; drag-to-connect covers the mouse.
    menu.addAction("Connect ports…", this, [this, id] { connectPorts(id); })
        ->setEnabled(m_graph["nodes"].toArray().size() > 1);
    menu.addAction("Duplicate node", this, [this, node] {
        auto copy = node;
        copy["id"] = BlueprintPreview::id();
        copy["name"] = node["name"].toString() + " copy";
        copy["x"] = node["x"].toInt() + 24;
        copy["y"] = node["y"].toInt() + 24;
        addNode(copy);
    });
    menu.addAction("Save to node library…", this, [this, id] { saveNodeTemplate(id); });
    const auto kind = BlueprintPreview::operationId(node);
    if (kind == "selector" || kind == "extractor") {
        menu.addSeparator();
        menu.addAction("Change binding…", this, &BlueprintPanel::editBinding);
        menu.addAction("Train adapter…", this, &BlueprintPanel::saveTrainingRecipe);
    } else if (m_preview->live() && (kind == "generate" || kind == "reason")) {
        menu.addSeparator();
        menu.addAction("Change binding…", this, &BlueprintPanel::editBinding);
    } else if (m_preview->live() && kind == "dataset-rows") {
        menu.addSeparator();
        menu.addAction("Choose dataset…", this, &BlueprintPanel::editDataset);
    }
    menu.addSeparator();
    menu.addAction("Test this node", this, [this, id] {
        if (m_fullscreenDialog) m_fullscreenDialog->reject();
        showTest(id);
    });
    menu.addAction("Delete node…", this, [this, id] { removeNode(id); });
    menu.exec(screenPosition);
}

void BlueprintPanel::connectPorts(const QString &inputNode, const QString &inputPort) {
    SettingsDetailDialog dialog(m_canvas);
    dialog.setWindowTitle("Connect ports");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, "Connect ports");
    const auto contracts = m_preview->fixtures()["contracts"].toObject();
    auto *out = new ComboBox;
    auto *in = new ComboBox;
    auto addPorts = [&](ComboBox *combo, const QString &side, const QString &selectedNode, const QString &selectedPort) {
        combo->addItem(side == "out" ? "Select output" : "Select input");
        for (const auto &value : m_graph["nodes"].toArray()) {
            const auto node = value.toObject();
            for (const auto &portValue : node[side].toArray()) {
                const auto port = portValue.toObject();
                const auto nodeId = node["id"].toString();
                const auto portId = port["id"].toString();
                const auto type = contracts.value(port["type"].toString()).toObject()["label"].toString();
                const auto name = m_preview->portLabel(port);
                const auto portDescription = name == type ? name : QString("%1 (%2)").arg(name, type);
                combo->addItem(node["name"].toString() + " · " + portDescription, QStringList{nodeId, portId});
                if (nodeId == selectedNode && portId == selectedPort) combo->setCurrentIndex(combo->count() - 1);
            }
        }
    };
    addPorts(out, "out", {}, {});
    addPorts(in, "in", inputNode, inputPort);
    Surface::field(body, "Output port", out);
    Surface::field(body, "Input port", in);
    auto *message = wrapped({}, "blueprintError");
    body->addWidget(message);

    auto *existing = new QListWidget;
    existing->setAccessibleName("Existing connections");
    auto *remove = action("Remove selected connection", false, true);
    auto refresh = [&] {
        existing->clear();
        for (const auto &value : m_graph["edges"].toArray()) {
            const auto edge = value.toObject();
            const auto nodes = m_graph["nodes"].toArray();
            const auto source = findById(nodes, edge["from"].toString());
            const auto target = findById(nodes, edge["to"].toString());
            const auto sourcePort = findById(source["out"].toArray(), edge["out"].toString());
            const auto targetPort = findById(target["in"].toArray(), edge["in"].toString());
            existing->addItem(QString("%1 · %2 → %3 · %4").arg(source["name"].toString(),
                m_preview->portLabel(sourcePort), target["name"].toString(), m_preview->portLabel(targetPort)));
        }
        remove->setEnabled(false);
    };
    refresh();
    body->addWidget(label("Existing connections", "headingLabel"));
    body->addWidget(existing, 1);
    body->addWidget(remove, 0, Qt::AlignLeft);
    connect(existing, &QListWidget::currentRowChanged, &dialog, [remove](int row) { remove->setEnabled(row >= 0); });
    connect(remove, &Button::clicked, &dialog, [&] {
        const int row = existing->currentRow();
        const auto edges = m_graph["edges"].toArray();
        if (row < 0 || row >= edges.size()) return;
        if (removeConnection(edges.at(row).toObject())) refresh();
    });
    auto *buttons = dialogButtons(&dialog, body, "Connect");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto a = out->currentData().toStringList();
        const auto b = in->currentData().toStringList();
        const QJsonObject edge{{"from", a.value(0)}, {"out", a.value(1)}, {"to", b.value(0)}, {"in", b.value(1)}};
        const auto error = m_preview->connectionError(m_graph, edge);
        message->setText(error);
        if (error.isEmpty() && addConnection(edge, &dialog)) dialog.accept();
    });
    dialog.resize(465, 385);
    dialog.exec();
}

bool BlueprintPanel::addConnection(const QJsonObject &edge, QWidget *parent) {
    const auto error = m_preview->connectionError(m_graph, edge);
    if (!error.isEmpty()) {
        Ui::showNotice(parent, "Connect ports", error);
        return false;
    }
    auto graph = m_graph;
    auto edges = graph["edges"].toArray();
    edges.append(edge);
    graph["edges"] = edges;
    return saveGraph(graph);
}

bool BlueprintPanel::dropConnection(const QJsonObject &edge) {
    return saveConnected(m_graph, edge);
}

bool BlueprintPanel::moveConnection(const QJsonObject &oldEdge, const QJsonObject &newEdge) {
    return saveConnected(withoutEdge(m_graph, oldEdge), newEdge);
}

// Connects edge into base and saves the result once. On an error, a declined prompt or a failed save
// nothing is stored and the canvas returns to the stored graph.
bool BlueprintPanel::saveConnected(const QJsonObject &base, const QJsonObject &edge) {
    int dropped = 0;
    QString error;
    const auto graph = m_preview->connectGraph(base, edge, &dropped, &error);
    if (graph.isEmpty()) {
        Ui::showNotice(m_canvas, "Connect ports", error);
        refreshEditor();
        return false;
    }
    if (dropped > 0 && !Ui::confirmAction(m_canvas, "Update node",
            QString("This change will remove %1.").arg(countOf(dropped, "incompatible connection")), "Save changes")) {
        refreshEditor();
        return false;
    }
    if (saveGraph(graph)) return true;
    refreshEditor();
    return false;
}

bool BlueprintPanel::removeConnection(const QJsonObject &edge) {
    bool found = false;
    const auto graph = withoutEdge(m_graph, edge, &found);
    if (!found) return false;
    if (saveGraph(graph)) return true;
    refreshEditor();
    return false;
}

void BlueprintPanel::editBinding() {
    if (m_preview->live()) { editLiveBinding(); return; }
    const auto node = findById(m_graph["nodes"].toArray(), m_selected);
    SettingsDetailDialog dialog(m_canvas);
    dialog.setWindowTitle("Model & adapter");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    body->addWidget(wrapped("Choose a local binding for " + node["name"].toString() + "."));
    auto *fields = new BlueprintBindingFields(*m_preview, m_graph, node);
    body->addWidget(fields);
    auto *note = wrapped({}, "blueprintError");
    body->addWidget(note);
    auto *buttons = dialogButtons(&dialog, body, "Save binding");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto error = fields->error();
        note->setText(error);
        if (error.isEmpty()) dialog.accept();
    });
    dialog.resize(450, dialog.sizeHint().height());
    if (dialog.exec() == QDialog::Accepted) changeNode(fields->node());
}

void BlueprintPanel::editLiveBinding() {
    const auto node = findById(m_graph["nodes"].toArray(), m_selected);
    if (node.isEmpty()) return;
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle(node["kind"] == "reasoning" ? "Reasoning checkpoint" : "Model & adapter");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *fields = new BlueprintBindingFields(*m_preview, m_graph, node);
    body->addWidget(fields);
    auto *note = wrapped({}, "blueprintError");
    body->addWidget(note);
    auto *buttons = dialogButtons(&dialog, body, "Save binding");
    auto *save = buttons->buttons().last();
    for (auto *button : buttons->buttons())
        if (buttons->buttonRole(button) == QDialogButtonBox::AcceptRole) save = button;
    save->setEnabled(fields->ready());
    connect(fields, &BlueprintBindingFields::readyChanged, save, &QWidget::setEnabled);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto error = fields->error();
        note->setText(error);
        if (error.isEmpty()) dialog.accept();
    });
    dialog.resize(460, dialog.sizeHint().height());
    if (dialog.exec() == QDialog::Accepted) changeNode(fields->node());
}

void BlueprintPanel::editDataset() {
    const auto node = findById(m_graph["nodes"].toArray(), m_selected);
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Dataset source");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *fields = new BlueprintDatasetFields(*m_preview, node);
    body->addWidget(fields);
    auto *note = wrapped({}, "blueprintError");
    body->addWidget(note);
    auto *buttons = dialogButtons(&dialog, body, "Save dataset");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto error = fields->error();
        note->setText(error);
        if (error.isEmpty()) dialog.accept();
    });
    dialog.resize(470, 340);
    if (dialog.exec() == QDialog::Accepted) changeNode(fields->node());
}

void BlueprintPanel::liveTraining() {
    const auto graph = m_graph;
    const auto node = m_selected;
    if (graph["dirty"].toBool() || graph["revision"].toInteger() < 1) return;
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Train or bind an adapter");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *jobs = new ComboBox;
    jobs->setAccessibleName("Training jobs for this node");
    jobs->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    body->addWidget(jobs);
    auto *bind = action("Bind completed adapter");
    bind->setEnabled(false);
    body->addWidget(bind, 0, Qt::AlignRight);
    body->addWidget(rule());
    auto *name = new QLineEdit;
    name->setPlaceholderText("Use an automatic adapter name");
    Surface::field(body, "Adapter name (optional)", name);
    auto *examples = new QPlainTextEdit;
    examples->setTabChangesFocus(true);
    examples->setPlaceholderText("[{\"inputs\": {\"port\": \"value\"}, \"outputs\": {\"port\": \"answer\"}}]");
    Surface::field(body, "Typed examples (JSON array)", examples);
    auto *note = wrapped("Provide examples matching the named input and output ports. Follow queued jobs in Training.");
    const bool usesAdapterNode = !BlueprintPreview::adapterSource(graph, findById(graph["nodes"].toArray(), node)).isEmpty();
    if (usesAdapterNode)
        note->setText("Select completed adapter weights on the connected Adapter node.");
    body->addWidget(note);
    auto *buttons = dialogButtons(&dialog, body, "Queue training");
    const auto pending = [buttons, bind](bool busy) {
        buttons->setEnabled(!busy);
        bind->setProperty("busy", busy);
        if (busy) bind->setEnabled(false);
    };
    auto *timer = new QTimer(&dialog);
    auto refresh = [this, graph, node, jobs, bind, note, guard = QPointer(&dialog)] {
        m_preview->jobs(graph["id"].toString(), node, [jobs, bind, note, guard](const auto &info, const auto &error) {
            if (!guard) return;
            if (!error.isEmpty()) { note->setText(error); return; }
            auto display = QStringList{};
            for (const auto &value : info["jobs"].toArray()) {
                const auto job = value.toObject();
                display << job["id"].toString() + ":" + job["status"].toString() + ":" + job["message"].toString();
            }
            if (jobs->count() && jobs->property("jobList").toStringList() == display) return;
            jobs->setProperty("jobList", display);
            const auto selected = jobs->currentData().toString();
            jobs->clear();
            jobs->addItem("Choose a node training job", "");
            for (const auto &value : info["jobs"].toArray()) {
                const auto job = value.toObject();
                const auto status = job["status"].toString();
                jobs->addItem(job["name"].toString() + " · " + status, job["id"].toString());
                jobs->setItemData(jobs->count() - 1, status == "done" && job["adapter_id"].isString(), Qt::UserRole + 1);
                jobs->setItemData(jobs->count() - 1, job["error"].toString(job["message"].toString()), Qt::ToolTipRole);
            }
            jobs->setCurrentIndex(qMax(0, jobs->findData(selected)));
        });
    };
    connect(jobs, &ComboBox::currentIndexChanged, &dialog, [jobs, bind, usesAdapterNode] {
        bind->setEnabled(!usesAdapterNode && !bind->property("busy").toBool() && jobs->currentData(Qt::UserRole + 1).toBool());
    });
    connect(timer, &QTimer::timeout, &dialog, refresh);
    timer->start(2500);
    refresh();
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&, guard = QPointer(&dialog)] {
        const auto parsed = QJsonDocument::fromJson(examples->toPlainText().toUtf8());
        if (!parsed.isArray() || parsed.array().isEmpty()) { note->setText("Enter at least one typed example as a JSON array."); return; }
        pending(true);
        m_preview->train(graph, node, parsed.array(), QJsonObject{{"name", name->text().trimmed()}, {"target_modules", "all-linear"}},
            [guard, note, jobs, bind, refresh, pending, usesAdapterNode](const auto &job, const auto &error) {
                if (!guard) return;
                pending(false);
                bind->setEnabled(!usesAdapterNode && jobs->currentData(Qt::UserRole + 1).toBool());
                note->setText(error.isEmpty() ? "Queued " + job["name"].toString() + ". Select the job when it is done." : error);
                refresh();
            });
    });
    connect(bind, &Button::clicked, &dialog, [&, guard = QPointer(&dialog)] {
        pending(true);
        m_preview->bindTraining(graph, node, jobs->currentData().toString(),
            [guard, self = QPointer(this), graph, note, jobs, bind, pending](const auto &saved, const auto &error) {
                if (!self) return;
                if (!saved.isEmpty() && self->m_graph == graph) {
                    self->m_graph = saved;
                    self->refreshEditor();
                }
                if (!guard) return;
                if (error.isEmpty()) guard->accept();
                else {
                    pending(false);
                    bind->setEnabled(jobs->currentData(Qt::UserRole + 1).toBool());
                    note->setText(error);
                }
            });
    });
    dialog.resize(560, 465);
    dialog.exec();
}

void BlueprintPanel::saveTrainingRecipe() {
    auto node = findById(m_graph["nodes"].toArray(), m_selected);
    const auto existing = node["training"].toObject();
    SettingsDetailDialog dialog(m_canvas);
    dialog.setWindowTitle("Train an adapter");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *name = new QLineEdit(existing["name"].toString(BlueprintPreview::operationId(node) == "selector" ? "new-order-selector" : "new-order-fields"));
    name->setMaxLength(48);
    auto *dataset = new ComboBox;
    dataset->addItems({"Training examples · fixture", "Small smoke-test dataset · fixture"});
    if (!existing.isEmpty()) dataset->setCurrentText(existing["dataset"].toString());
    Surface::field(body, "Adapter name", name);
    Surface::field(body, "Dataset", dataset);
    body->addWidget(wrapped("Save a fixture training recipe using this node’s checkpoint and port contracts."));
    auto *buttons = dialogButtons(&dialog, body, "Save recipe");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!name->text().trimmed().isEmpty()) dialog.accept();
        else name->setFocus();
    });
    dialog.resize(440, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted) return;
    node["training"] = QJsonObject{{"name", name->text().trimmed()}, {"dataset", dataset->currentText()}, {"model", node["model"]}};
    changeNode(node);
}

void BlueprintPanel::editSchema(const QString &side, const QString &portId) {
    auto node = findById(m_graph["nodes"].toArray(), m_selected);
    auto ports = node[side].toArray();
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle(side == "in" ? "Edit input schema" : "Edit output schema");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    const auto port = findById(ports, portId);
    auto *editor = new QPlainTextEdit(BlueprintPreview::jsonText(port["schema"]));
    editor->setObjectName("blueprintCode");
    Surface::field(body, "JSON Schema", editor);
    body->addWidget(wrapped("Supported keywords: type, properties, required, additionalProperties, items, "
                            "minimum (numbers) and minLength (text).", "cardMeta"));
    auto *message = wrapped({}, "blueprintError");
    body->addWidget(message);
    QJsonObject schema;
    auto *buttons = dialogButtons(&dialog, body, "Save schema");
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QJsonParseError error;
        schema = QJsonDocument::fromJson(editor->toPlainText().toUtf8(), &error).object();
        if (error.error != QJsonParseError::NoError) message->setText("Enter valid JSON.");
        else if (!BlueprintPreview::supportedSchema(schema))
            message->setText("Use a supported type: string, integer, number, boolean, object, array, or null.");
        else if (schema["type"] != port["schema"].toObject()["type"])
            message->setText("Change the port type in Configure node.");
        else dialog.accept();
    });
    dialog.resize(495, 385);
    if (dialog.exec() != QDialog::Accepted) return;
    for (int i = 0; i < ports.size(); ++i) {
        auto edited = ports.at(i).toObject();
        if (edited["id"].toString() != portId) continue;
        edited["schema"] = schema;
        ports.replace(i, edited);
        break;
    }
    node[side] = ports;
    changeNode(node);
}

void BlueprintPanel::toggleFullscreen() {
    if (m_fullscreenDialog) {
        m_fullscreenDialog->reject();
        return;
    }
    if (m_canvasPages->currentWidget() != m_canvas) return;
    // The view takes its overlays (library, inspector, dock, minimap and the top bar) with it.
    auto *dialog = new QDialog(this, Qt::Dialog | Qt::FramelessWindowHint);
    m_fullscreenDialog = dialog;
    dialog->setWindowTitle("Workflow canvas");
    // Not WindowModal: on macOS that makes the dialog a sheet, and when the main window is already
    // fullscreen AppKit aborts the app as the sheet finishes going fullscreen too.
    dialog->setWindowModality(Qt::ApplicationModal);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    m_canvasPages->removeWidget(m_canvas);
    layout->addWidget(m_canvas);
    m_canvas->show();
    m_bar->setFullscreen(true);
    placeBar();
    connect(dialog, &QDialog::finished, this, &BlueprintPanel::leaveFullscreen);
    dialog->showFullScreen();
    m_canvas->setFocus();
}

void BlueprintPanel::leaveFullscreen() {
    auto *dialog = std::exchange(m_fullscreenDialog, nullptr);
    if (!dialog) return;
    dialog->layout()->removeWidget(m_canvas);
    m_canvasPages->insertWidget(0, m_canvas);
    m_canvasPages->setCurrentWidget(m_graph["nodes"].toArray().isEmpty() ? m_emptyCanvas : m_canvas);
    m_canvas->show();
    m_bar->setFullscreen(false);
    m_bar->setFullscreenAvailable(!m_graph["nodes"].toArray().isEmpty());
    placeBar();
    dialog->deleteLater();
    m_canvas->setFocus();
}

bool BlueprintPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_canvas && event->type() == QEvent::Resize) applyCompactRule();
    return QWidget::eventFilter(watched, event);
}

void BlueprintPanel::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (m_explorerColumn) placeExplorer();
}

void BlueprintPanel::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (m_dark == Theme::isDark()) return;
    m_dark = Theme::isDark();
    QTimer::singleShot(0, this, [this] {
        refreshLibrary();
        refreshEditor();
        refreshRun();
        if (m_bar->view() == BlueprintTopBar::View::RunHistory) refreshHistory();
    });
}
