#pragma once

#include "searchindex.h"
#include <QPointer>
#include <QPixmap>

#include <QMainWindow>
#include <QStackedWidget>
#include <QPushButton>
#include <QVBoxLayout>
#include <QLabel>
#include <QProcess>

#include <QJsonObject>
#include <QList>
#include <memory>
#include <functional>

#include "notice_tracker.h"
#include "panelhistory.h"
#include "panels/modelsworkspace.h"

class SettingsWindow;
class QSystemTrayIcon;
class StudioCanvas;
class BackendManager;
class BackendClient;
class LibraryPanel;
class BasePanel;
class BlueprintPanel;
class BlueprintPreview;
class BlueprintActivity;
class HomePanel;
class ModelsPanel;
class ModelHubPanel;
class TrainingPanel;
class RagPanel;
class ChatPanel;
class SettingsPanel;
class DocsPanel;
class DownloadsPanel;
class DownloadManager;
class FloatingPanel;
class QTimer;
class QPropertyAnimation;
class QLabel;
class UpdateManager;
class ChatStore;
class ChatHistoryList;
class Sidebar;
class ChatHistoryController;
class QTemporaryDir;
class AppState;
class ModelChip;
class AppStatusBar;
class SearchField;
class SearchPalette;

class Button;
class RuntimeSetup;
class SystemDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Title-bar back/forward button (also built by --ui-check to verify its icon states).
    static Button *makeNavButton(QWidget *parent, const char *name, const char *icon, const QString &tip);

    void setSelfTestMode(bool enabled);
    void runSelfTest();
    void captureScreenshots(const QString &dir);
    // --film: plays a script against this window and records it (mainwindow_film.cpp).
    void runFilm(const QString &scriptPath, const QString &outDir);

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private slots:
    void onBackendStarted();
    void onBackendError(QProcess::ProcessError error);
    void onBackendDataDirInUse();
    void setUpBlueprints();
    void switchPanel(int index);
    void goBack();
    void goForward();
    // Models › Library / Discover. focusId: "adapters" (Library's adapters), a repository
    // to reveal in Discover, or empty.
    void openModels(ModelsTab tab, const QString &focusId = {});
    void openDownloads();   // the Downloads window: what is downloading, and the history
    // Knowledge lives in Chat's drawer until Models › Library gains its Knowledge section.
    void openKnowledge();
    // The title-bar search: opens the palette (built on first use, over the window) and routes what is chosen.
    void openSearch();
    void openSearchItem(const SearchItem &item);
    void refreshSearchItems();
    void openTrainingRun(const QString &id);
    void openBlueprintRun(const QString &id);
    void openBlueprintProject(const QString &id);
    void savePanelSettings();

private:
    void chatErrorSelfTest(std::shared_ptr<int> failures, std::function<void()> finish, int scenario = 0);
    void setupUi();
    void showWorkspace();
    void startBackend();
    // Applies staged runtime packages: they are picked up when a new backend process starts.
    void restartBackendForRuntime();
    void quiesceAndRestart(QPointer<QWidget> owner, int attempts);
    void dropBackendConnection();
    void offerGpuSetup();   // once, to people who used the app before runtime setup existed
    void notifyCompletion(const QString &kind, bool success, bool preview=false);
    void openSystem();      // the sidebar's hardware card: this computer's details
    void openStorageSettings(int tab = 0);   // Settings > Storage & privacy, at one of its tabs
    void openHubSignIn();   // Settings at the Hugging Face account
    // A short in-app notice in the window's corner; "error" tone reads in the error colour.
    void showToast(const QString &message, const QString &tone = {}, const QString &action = {},
                   std::function<void()> onAction = {});
    void placeToast();
    // First launch only: asks what to call the user (for the greeting). Never during verification runs.
    void askForNameIfNeeded();
    void loadPanelSettings();
    bool panelFadeWanted() const;
    void startPanelFade(const QPixmap &outgoing);
    void setBackendState(const char *state, const QString &text);
    void captureNextPanel(int index);
    void pullModelSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void pollPullSelfTest(const QString &jobId, int attempts,
                          std::shared_ptr<int> failCount, std::function<void()> finish);
    void inferenceSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void trainingSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void pollTrainingSelfTest(const QString &jobId, int attempts,
                              std::shared_ptr<int> failCount, std::function<void()> finish);
    void withSelfTestQuantization(QJsonObject body, std::function<void(const QJsonObject &)> next);
    void adapterSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void restartSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void ragSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void toolModeSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    // Loads a small instruct model, attaches a file holding a random codeword in the real Chat composer,
    // sends, and passes when the reply contains the codeword (MAGNITE_SELFTEST_ATTACH=1).
    void attachmentSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish);
    void pollTrainingForAdapter(const QString &jobId, int attempts,
                                std::shared_ptr<int> failCount, std::function<void()> finish);
    void activateAdapterSelfTest(const QString &adapterId,
                                 std::shared_ptr<int> failCount, std::function<void()> finish);
    void waitForBackend(std::shared_ptr<int> failCount, std::function<void()> finish,
                        std::function<void()> proceed, int attempt = 0);

    StudioCanvas *m_background = nullptr;
    QStackedWidget *m_stack;
    QStackedWidget *m_startupPages = nullptr;
    QWidget *m_startupPage = nullptr;
    RuntimeSetup *m_runtimeSetup = nullptr;
    QJsonObject m_runtimeReport;        // the latest hardware and package report
    bool m_runtimeRestarting = false;   // waiting for the idle check
    QWidget *m_workspaceHeader = nullptr;
    QList<QPushButton *> m_startupWindowControls;
    QStackedWidget *m_workspacePages = nullptr;
    BackendManager *m_backend;
    BackendClient *m_backendClient;
    UpdateManager *m_updater;
    AppState *m_appState;
    void syncDownloadActivities();

    ModelHubPanel *m_modelHubPanel = nullptr;
    ModelsPanel *m_modelsPanel;
    LibraryPanel *m_libraryPanel = nullptr;
    TrainingPanel *m_trainingPanel;
    RagPanel *m_ragPanel;
    ChatPanel *m_chatPanel;
    BlueprintPanel *m_blueprintPanel = nullptr;
    BlueprintPreview *m_blueprintPreview = nullptr;
    BlueprintActivity *m_blueprintActivity = nullptr;   // projects and their runs, for the rest of the app
    HomePanel *m_homePanel = nullptr;
    DocsPanel *m_docsPanel = nullptr;
    DownloadManager *m_downloads = nullptr;
    DownloadsPanel *m_downloadsPanel = nullptr;
    FloatingPanel *m_toast = nullptr;
    QLabel *m_toastIcon = nullptr;
    QLabel *m_toastText = nullptr;
    QPushButton *m_toastAction = nullptr;
    QTimer *m_toastTimer = nullptr;
    std::function<void()> m_toastCallback;
    ChatStore *m_chatStore = nullptr;
    ChatHistoryList *m_history = nullptr;
    ChatHistoryController *m_historyController = nullptr;
    std::unique_ptr<QTemporaryDir> m_chatTemp;   // verification runs keep their chats here, never in the real data folder
    SettingsPanel *m_settingsPanel;
    SettingsWindow *m_settingsWindow=nullptr;
    SettingsWindow *m_downloadsWindow = nullptr;
    ModelsWorkspace *m_modelsWorkspace = nullptr;
    QSystemTrayIcon *m_notificationTray=nullptr;
    SystemDialog *m_systemDialog = nullptr;   // built on first use

    Sidebar *m_sidebar = nullptr;
    ModelChip *m_modelChip = nullptr;
    SearchField *m_searchField = nullptr;
    SearchIndex m_searchIndex;
    SearchPalette *m_searchPalette = nullptr;
    QPushButton *m_navBack = nullptr;
    QPushButton *m_navForward = nullptr;
    PanelHistory m_panelHistory;
    bool m_walkingHistory = false;
    void syncNavButtons();
    // What Home shows from other panels: the chat picker's model, the last Blueprint run, library activity.
    void refreshHome();
    void syncRecentsShown();   // Recents marks what the open workspace shows
    void refreshRecents();   // training runs and Blueprint projects, among the chats
    AppStatusBar *m_statusBar = nullptr;
    bool m_telemetryPending = false;
    QJsonObject m_telemetry;   // the latest reading
    QPointer<QWidget> m_panelFade;
    bool m_skipFade;
    bool m_selfTest;
    NoticeTracker m_notices;   // startup repair notices already shown (a restarted backend sends a new list)
    QString m_shotDir;

    // Panel indices
    // Workspace slots in m_stack, in sidebar order; Docs is reached from Help/F1, Settings is a window.
    enum Panel { PanelHome, PanelChat, PanelModels, PanelTraining, PanelBlueprints, PanelDocs, PanelSettings, PanelCount };
};
