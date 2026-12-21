#pragma once

#include "panels/blueprinttopbar.h"

#include <QHash>
#include <QJsonObject>
#include <QWidget>

#include "attachments.h"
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

class BlueprintExplorer;
class BlueprintLauncher;
class QTabBar;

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
    // The page that names a new Blueprint (Home's "New blueprint" and the library's Create).
    void showCreatePage();
    // Opens one saved Blueprint in the editor (search).
    void openBlueprint(const QString &id);
    // "Run a workflow": the conversation that runs saved Blueprints (moved here from Chat).
    void setConversationPanel(ConversationRunPanel *panel);
    void showConversation(const QString &blueprint = {});
    bool showingConversation() const;

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void showRecentRuns();
    void setupLibrary(QVBoxLayout *page);
    void newProject(const QString &templateId);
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
    void showBlueprint(const QJsonObject &graph);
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
    QJsonObject pathInput() const;  // The first file or folder Input, if any.
    void choosePath();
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
    QLabel *m_libraryTitle = nullptr;
    // The open project around the editor: breadcrumb and workflow tabs above it, the explorer beside it.
    QWidget *m_projectBar = nullptr;
    Button *m_projectCrumb = nullptr;
    QTabBar *m_workflowTabs = nullptr;
    BlueprintExplorer *m_explorer = nullptr;
    QWidget *m_explorerColumn = nullptr;
    Button *m_explorerToggle = nullptr;
    std::optional<bool> m_explorerChosen;
    bool m_makingRoom = false;
    bool m_explorerYielded = false;   // made room for the node library and inspector in this project
    QWidget *m_libraryTools = nullptr;
    QLineEdit *m_librarySearch = nullptr;
    ComboBox *m_libraryFilter = nullptr;
    QLabel *m_libraryCount = nullptr;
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
    QStackedWidget *m_views;  // Build · Test cases · Run history, in BlueprintTopBar::View order
    bool m_canGoBack = false;  // the open run came from Conversation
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
    ComboBox *m_target;
    ComboBox *m_sample;
    QWidget *m_sampleField;
    QWidget *m_scenarioField;
    ComboBox *m_scenario;
    QPlainTextEdit *m_input;
    QLabel *m_fixtureNote;
    QLabel *m_runError;
    Button *m_start;
    Button *m_choosePath = nullptr;
    Button *m_automate = nullptr;
    Button *m_evaluate = nullptr;
    bool m_starting = false;
    quint64 m_navigation = 0;
    QScrollArea *m_traceScroll;
    QVBoxLayout *m_trace;
    QVBoxLayout *m_history;
    QWidget *m_conversationPage = nullptr;
    ConversationRunPanel *m_conversation = nullptr;
};

class ConversationRunPanel : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Tool, Blueprint };
    explicit ConversationRunPanel(BlueprintPreview *preview, Mode mode, QWidget *parent = nullptr);
    void activate(const QString &blueprint = {});
    void modelChanged(bool changing);
    bool hasActiveTask() const;
    // Empty row right under the composer; the chat panel puts its mode buttons there.
    QWidget *composerFooter() const { return m_composerFooter; }
    // The chat panel's model picker joins this composer's action row, just before Stop and Send.
    void placeModelPicker(QWidget *picker);
    // A workflow run's inputs: each attached path fills its Input; the typed text fills the others
    // (plain text for a single text Input, otherwise a JSON object keyed by Input).
    static QJsonObject workflowInput(const QJsonObject &contracts, const QList<Attachment> &files,
                                     const QString &text, QString *error);

signals:
    void runRequested(const QString &id);
    void libraryRequested();
    void activityChanged();

protected:
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refreshPicker();
    void send();
    void updateActions();
    void rebuildTranscript();
    void refreshComposer();
    void openTaskHistory();
    // Blueprint mode: the chosen workflow's file and folder Inputs, the Inputs still typed, and turning a
    // picked or dropped path into a chip for one of them.
    QList<QJsonObject> pathInputs() const;
    QJsonObject typedContracts() const;
    void applyWorkflowInputs();
    QStringList pickWorkflowPath();
    std::optional<Attachment> workflowPath(const QString &path, QString *error);
    BlueprintPreview *m_preview;
    const Mode m_mode;
    ComboBox *m_blueprint = nullptr;
    QPlainTextEdit *m_input;
    AttachmentTray *m_attachments = nullptr;   // the "+" and chips: files for a task, or paths for workflow Inputs
    QString m_pickInput;                       // Blueprint: the Input the "+" menu chose for the next path
    QScrollArea *m_scroll;
    QVBoxLayout *m_messages;
    QLabel *m_error;
    QLabel *m_inputHint;
    Button *m_send;
    Button *m_stop = nullptr;
    QHBoxLayout *m_actions = nullptr;
    Button *m_newTask = nullptr;
    QWidget *m_composerFooter = nullptr;
    QJsonObject m_chatGraph;
    QString m_preferredBlueprint;
    QStringList m_taskRuns;
    quint64 m_selection = 0;
    bool m_starting = false;
    bool m_readyToSend = false;
    bool m_modelChanging = false;
    bool m_connected = false;
    bool m_dark;
};
