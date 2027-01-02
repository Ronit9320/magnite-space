#pragma once

#include "panels/blueprinttopbar.h"

#include <QHash>
#include <QJsonObject>
#include <QWidget>

#include "panels/blueprintlibrarydock.h"
#include <optional>

class BlueprintView;
class FloatingPanel;
class BlueprintDetails;
class BlueprintInspector;
class BlueprintQuickAdd;
class FloatingPanel;
class QTimer;
class BlueprintPreview;
class AttachmentTray;
class Button;
class ComboBox;
class QDialog;
class HubElideLabel;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QProgressBar;
class QScrollArea;
class QStackedWidget;
class QHBoxLayout;
class QVBoxLayout;

class ConversationRunPanel;
class WorkflowInputsForm;

class BlueprintExplorer;
class BlueprintLauncher;
class QTabBar;
class WorkflowTabs;

class BlueprintPanel : public QWidget {
    Q_OBJECT
public:
    explicit BlueprintPanel(BlueprintPreview *preview, QWidget *parent = nullptr);
    void openRun(const QString &id);
    // The project's own list of blueprints (the open project's library).
    void showLibrary();
    // The project launcher: every project, its details and the templates.
    void showProjects();
    void openProject(const QString &id);
    // The project whose pages are on screen; empty on the launcher.
    QString shownProject() const;
    // The New project dialog; the project it makes opens (Home's "New blueprint project" and the launcher).
    void newProject(const QString &templateId = {});
    // The page that names a new Blueprint (the library's Create new).
    void showCreatePage();
    // Opens one saved Blueprint in the editor (search), on its canvas unless another view is asked for.
    void openBlueprint(const QString &id, BlueprintTopBar::View view = BlueprintTopBar::View::Build);
    // The Run tab: this workflow's, or (with none given) the open one's, else a workflow to choose.
    void showRunTab(const QString &blueprint = {});
    bool showingRunTab() const;
    // This run's steps and approvals are on screen: on the Run tab, or followed on the canvas.
    bool showsRun(const QString &id) const;

signals:
    void shownProjectChanged();

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void showRecentRuns();
    void setupLibrary(QVBoxLayout *page);
    // The one place that keeps the project strip, its workflow tabs and the explorer in step with the open
    // project, the open workflow and the saved list. Called whenever any of those change.
    void syncProject();
    void addWorkflowTab();
    // Makes id the open project; another project's tabs go.
    void enterProject(const QString &id);
    // The explorer shows beside a wide enough canvas, or as last chosen with its button.
    void placeExplorer();
    void closeWorkflowTab(int index);
    // One action per project the workflow can move to; Examples holds only the bundled ones.
    void addMoveActions(QMenu *menu, const QString &blueprintId);
    void moveWorkflow(const QString &blueprintId, const QString &projectId);
    void refreshLibrary();
    void addLibraryRow(const QJsonObject &graph, const QList<int> &columns);
    // Open, Run, Duplicate, Move and Delete, from a row's ⋯ and its right-click menu.
    void showLibraryMenu(const QJsonObject &graph, const QPoint &globalPosition);
    void showBlueprint(const QJsonObject &graph, BlueprintTopBar::View view = BlueprintTopBar::View::Build);
    // Moving between workflows stays on the Run tab when that is what is shown.
    BlueprintTopBar::View switchView() const;
    // The Run tab with no workflow chosen yet.
    void showRunPicker();
    void chooseOnlyWorkflow();
    void refreshWorkflowPicker();
    void showRun(const QString &id, const QJsonObject &run);
    // The run's page around the graph already open (or none, when its blueprint is gone).
    void showRunPage(const QString &id, const QJsonObject &run);
    void setupCreatePage();
    void createBlueprint();
    void editDetails();
    void deleteBlueprint(const QString &id);
    void duplicate(const QJsonObject &graph);
    bool saveGraph(QJsonObject graph, bool revision = true);
    void setupEditor();
    void refreshEditor(bool fit = false);
    void refreshBar();
    void showView(BlueprintTopBar::View view);
    // The bar floats over the canvas in Build (and fullscreen) and sits above the page otherwise.
    void placeBar();
    void checkValidation(int issue);
    void showRunMenu(const QPoint &globalPosition);
    // With a node selected, a canvas narrower than 240px between the panels closes the library.
    void applyCompactRule();
    void refreshInspector();
    void addEntry(const BlueprintLibraryDock::Entry &entry, std::optional<QPointF> at = {});
    void openQuickAdd(QWidget *host, const QPoint &position, const QPointF &graph,
                      const QString &fromNode = {}, const QString &outPort = {});
    QJsonObject entryNode(const BlueprintLibraryDock::Entry &entry, const QPointF &at) const;
    QString connectedInput(const BlueprintLibraryDock::Entry &entry, const QString &fromNode, const QString &outPort) const;
    void addConnectedEntry(const BlueprintLibraryDock::Entry &entry, const QPointF &at,
                           const QString &fromNode, const QString &outPort);
    void configureNode(const QString &id);
    void saveNodeTemplate(const QString &id);
    // reveal moves the camera to the node; a node dropped at a chosen spot stays where the person put it.
    void addNode(const QJsonObject &node, bool reveal = true);
    void removeNode(const QString &id);
    void showNodeMenu(const QString &id, const QPoint &screenPosition, const QPointF &graphPosition);
    void renameNode(const QString &id);
    void connectPorts(const QString &inputNode = {}, const QString &inputPort = {});
    bool addConnection(const QJsonObject &edge, QWidget *parent);
    bool dropConnection(const QJsonObject &edge);
    bool removeConnection(const QJsonObject &edge);
    bool moveConnection(const QJsonObject &oldEdge, const QJsonObject &newEdge);
    bool saveConnected(const QJsonObject &base, const QJsonObject &edge);
    void editBinding();
    void editLiveBinding();
    void saveTrainingRecipe();
    void liveTraining();
    void editDataset();
    void publish();
    void reloadRevision();
    void editSchema(const QString &side, const QString &port);
    void changeNode(const QJsonObject &node, bool reconcilePorts = false);
    void toggleFullscreen();
    void leaveFullscreen();
    QWidget *setupRun();
    void showTest(const QString &node = {});
    void startRun();
    void runFromCanvas();
    void showNodeDetails(const QString &id);
    QJsonObject lastStep(const QString &node) const;
    void refreshDetails();
    void showEntryDetails(const BlueprintLibraryDock::Entry &entry, const QRect &anchor);
    void showCanvasRun(const QJsonObject &run);
    void showRunToast(const QJsonObject &run);
    void showCanvasApprovals(const QJsonObject &run);
    void refreshRunOptions();
    // The graph a run uses: a full run of a draft with unpublished edits uses its last saved revision, which
    // is read from the service first (empty until then).
    QJsonObject runGraph() const;
    // Empty with no workflow open. (Reading m_graph["id"] outside a const method would add the key.)
    QString openId() const { return m_graph["id"].toString(); }
    void loadSavedRevision();
    QString runFolder() const;
    void refreshRun();
    void refreshHistory();

    BlueprintPreview *m_preview;
    QJsonObject m_graph;
    QString m_selected;
    QString m_runId;
    QString m_traceId;
    QString m_traceStatus;
    QJsonObject m_baseline;
    bool m_comparison = false;
    bool m_dark;
    QHash<QString, bool> m_expanded;

    QStackedWidget *m_pages;
    QWidget *m_library;
    QWidget *m_launcherPage = nullptr;
    BlueprintLauncher *m_launcher = nullptr;
    HubElideLabel *m_libraryTitle = nullptr;
    // The open project around the editor: breadcrumb and workflow tabs above it, the explorer beside it.
    QWidget *m_projectBar = nullptr;
    Button *m_projectCrumb = nullptr;
    WorkflowTabs *m_workflowTabs = nullptr;
    BlueprintExplorer *m_explorer = nullptr;
    QWidget *m_explorerColumn = nullptr;
    Button *m_explorerToggle = nullptr;
    std::optional<bool> m_explorerChosen;
    bool m_makingRoom = false;
    bool m_explorerYielded = false;   // made room for the node library and inspector in this project
    QWidget *m_libraryTools = nullptr;
    QLineEdit *m_librarySearch = nullptr;
    ComboBox *m_libraryFilter = nullptr;
    QWidget *m_librarySummary = nullptr;
    QLabel *m_libraryShown = nullptr;    // which filter the list follows, opposite the count
    QLabel *m_libraryCount = nullptr;
    QWidget *m_libraryHead = nullptr;    // the column heads, rebuilt with the rows
    QTimer *m_libraryRefresh = nullptr;
    QHash<QString, QString> m_runStatuses;
    QWidget *m_workspace;
    QWidget *m_createPage;
    QLineEdit *m_newName;
    QPlainTextEdit *m_newDescription;
    QLabel *m_createError;
    QLabel *m_createProject;
    QVBoxLayout *m_libraryBody;
    QLabel *m_service;
    BlueprintTopBar *m_bar;
    QVBoxLayout *m_barSlot;
    QStackedWidget *m_views;  // Build · Run · Run history, in BlueprintTopBar::View order
    BlueprintLibraryDock *m_libraryDock;
    BlueprintQuickAdd *m_quickAdd = nullptr;
    QString m_canvasRunId;
    QString m_toastedRun;
    bool m_runOnCanvas = false;
    bool m_runAfterPublish = false;
    FloatingPanel *m_toast = nullptr;
    // Approvals a canvas run is waiting for, so they can be given without leaving the canvas.
    FloatingPanel *m_canvasApproval = nullptr;
    QString m_canvasApprovalKey;
    BlueprintDetails *m_details = nullptr;
    BlueprintLibraryDock::Entry m_detailsEntry;  // the library entry the details window shows
    QLabel *m_toastText = nullptr;
    QTimer *m_toastTimer = nullptr;
    FloatingPanel *m_libraryPanel;
    QStackedWidget *m_canvasPages;
    BlueprintView *m_canvas;
    QWidget *m_emptyCanvas;
    Button *m_emptyAdd;
    QDialog *m_fullscreenDialog = nullptr;
    FloatingPanel *m_inspectorPanel;
    QVBoxLayout *m_inspector;
    BlueprintInspector *m_nodeInspector;

    QScrollArea *m_runSetup;
    ComboBox *m_workflow;
    QWidget *m_targetField;
    ComboBox *m_target;
    ComboBox *m_sample;
    QWidget *m_sampleField;
    QWidget *m_scenarioField;
    ComboBox *m_scenario;
    WorkflowInputsForm *m_inputs;
    QJsonObject m_savedRevision;    // the saved revision behind the open draft, once read
    quint64 m_revisionRequest = 0;
    bool m_readingRevision = false;
    QString m_revisionError;
    QWidget *m_folderField;
    QLabel *m_folderPath;
    Button *m_folderReset;
    QString m_runFolder;            // chosen for this workflow's runs; empty uses the project's folder
    QLabel *m_fixtureNote;
    QLabel *m_runError;
    Button *m_start;
    Button *m_automate = nullptr;
    Button *m_evaluate = nullptr;
    bool m_starting = false;
    quint64 m_navigation = 0;
    QScrollArea *m_traceScroll;
    QVBoxLayout *m_trace;
    QVBoxLayout *m_history;
};

class ConversationRunPanel : public QWidget {
    Q_OBJECT
public:
    explicit ConversationRunPanel(BlueprintPreview *preview, QWidget *parent = nullptr);
    void activate();
    void modelChanged(bool changing);
    bool hasActiveTask() const;
    // Across the whole page, or a centred column (as in Chat).
    void setFullWidth(bool full);
    // Empty row right under the composer; the chat panel puts its mode buttons there.
    QWidget *composerFooter() const { return m_composerFooter; }
    // The chat panel's model picker joins this composer's action row, just before Stop and Send.
    void placeModelPicker(QWidget *picker);

signals:
    void runRequested(const QString &id);
    void activityChanged();

protected:
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void send();
    void updateActions();
    void rebuildTranscript();
    void refreshComposer();
    void openTaskHistory();
    BlueprintPreview *m_preview;
    QPlainTextEdit *m_input;
    AttachmentTray *m_attachments = nullptr;   // the "+" and chips of a task's files
    QWidget *m_column = nullptr;
    bool m_fullWidth = false;
    QScrollArea *m_scroll;
    QVBoxLayout *m_messages;
    QLabel *m_error;
    QLabel *m_inputHint;
    Button *m_send;
    Button *m_stop = nullptr;
    QHBoxLayout *m_actions = nullptr;
    Button *m_newTask = nullptr;
    QWidget *m_composerFooter = nullptr;
    QStringList m_taskRuns;
    quint64 m_selection = 0;
    bool m_starting = false;
    bool m_readyToSend = false;
    bool m_modelChanging = false;
    bool m_connected = false;
    bool m_dark;
};
