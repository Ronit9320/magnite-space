#include "panels/librarypanel.h"
#include "widgets/clickfeedback.h"
#include "widgets/brandmark.h"
#include <QDesktopServices>
#include <QUrl>
#include <QShortcut>
#include "mainwindow.h"
#include "panels/gpusetupdialog.h"
#include <QScrollArea>
#include "backend_manager.h"
#include "backend_client.h"
#include "update_manager.h"
#include "update_config.h"
#include "build_features.h"
#include "panels/basepanel.h"
#include "panels/modelspanel.h"
#include "panels/modelhubpanel.h"
#include "panels/downloadspanel.h"
#include "dataset_downloads.h"
#include "download_manager.h"
#include "widgets/floatingpanel.h"
#include "widgets/button.h"
#include <QFontMetrics>
#include <QRegularExpression>
#include <QResizeEvent>
#include "panels/trainingpanel.h"
#include "panels/ragpanel.h"
#include "testing/ragparams_tests.h"
#include "panels/chatpanel.h"
#include "panels/chatbubble.h"
#include "widgets/attachmenttray.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintactivity.h"
#include "panels/blueprintpreview.h"
#include "panels/homepanel.h"
#include "panels/chathistorycontroller.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "widgets/chathistorylist.h"
#include "widgets/sidebar.h"
#include "widgets/systemdialog.h"
#include "widgets/sidebarstate.h"
#include "widgets/uikit.h"
#include "widgets/namedialog.h"
#include "panels/settingspanel.h"
#include "panels/docspanel.h"
#include "panels/datasethubview.h"
#include "widgets/settingswindow.h"
#include "widgets/runtimesetup.h"
#include "widgets/windowchrome.h"
#include "widgets/shortcuts.h"
#include "widgets/brandmark.h"
#include <QSystemTrayIcon>
#include <QShortcut>
#include <QSignalBlocker>
#ifdef MAGNITE_DESKTOP_DBUS
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#endif
#include "theme.h"
#include "widgets/studiocanvas.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QHideEvent>
#include <QPainter>
#include <QShowEvent>
#include <QEasingCurve>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include "panels/chatbubble.h"
#include "widgets/overviewtile.h"
#include "widgets/confirmation.h"
#include <QVariantAnimation>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QStyle>
#include <QTimer>
#include <QSet>
#include "widgets/busydots.h"
#include "appstate.h"
#include "widgets/modelchip.h"
#include "widgets/appstatusbar.h"
#include "widgets/profilemenu.h"
#include "widgets/searchfield.h"
#include "widgets/searchpalette.h"
#include "searchitems.h"
#include <QVariant>
#include <QSaveFile>

#include <memory>
#include <tuple>

namespace {
// Runs that must never touch the user's real chats or ask questions.
bool verificationRun() {
    const auto args = QCoreApplication::arguments();
    return args.contains("--selftest") || args.contains("--screenshot") || args.contains("--ui-check")
        || args.contains("--film");
}
}  // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_stack(new QStackedWidget(this))
    , m_backend(new BackendManager(this))
    , m_backendClient(new BackendClient(this))
    , m_updater(new UpdateManager(this))
    , m_appState(new AppState(this))
    , m_modelsPanel(nullptr)
    , m_trainingPanel(nullptr)
    , m_ragPanel(nullptr)
    , m_chatPanel(nullptr)
    , m_settingsPanel(nullptr)
    , m_skipFade(false)
    , m_selfTest(QCoreApplication::arguments().contains("--selftest"))
{
    setupUi();
    setWindowTitle(QApplication::applicationDisplayName());
    setWindowIcon(BrandMark::icon());
    resize(1280, 820);
    setMinimumSize(Theme::minWindowWidth(), Theme::minWindowHeight());

    auto finishStartup = [this](bool settings = false) {
        if (!m_startupPage) return;
        showWorkspace();
        if (!verificationRun()) QTimer::singleShot(0, this, [this, settings] {
            askForNameIfNeeded();
            if (settings) {
                m_settingsPanel->selectCategory(3);
                m_settingsWindow->openSettings();
            } else {
                offerGpuSetup();
            }
        });
    };
    auto *startupTimeout = new QTimer(this);
    startupTimeout->setSingleShot(true);
    startupTimeout->setInterval(4000);
    // The existing Hub search doubles as the offline fallback. Never wait on a second network probe.
    auto hubFinished = [this, startupTimeout, finishStartup](bool succeeded) {
        startupTimeout->stop();
        if (!m_backendClient->isReady()) return;
        if (!m_runtimeSetup) finishStartup();
        else if (!succeeded) m_runtimeSetup->continueIfIdle();
    };
    connect(startupTimeout, &QTimer::timeout, this, [hubFinished] { hubFinished(false); });
    connect(m_modelHubPanel, &ModelHubPanel::searchFinished, this, [startupTimeout, hubFinished](bool ok) {
        if (startupTimeout->isActive()) hubFinished(ok);
    });
    connect(m_backend, &BackendManager::started, this, [this, startupTimeout, finishStartup] {
        if (m_startupPage) {
            if (!m_runtimeSetup && !verificationRun() && RuntimeSetup::shouldOffer(QSettings())) {
                m_startupPage->findChild<QWidget*>("startupLoading")->hide();
                m_runtimeSetup = m_settingsPanel->createRuntimeSetup(true, m_startupPage);
                m_runtimeSetup->setFixedWidth(660);
                m_runtimeSetup->setMaximumHeight(660);
                auto* layout = static_cast<QVBoxLayout*>(m_startupPage->layout());
                layout->addWidget(m_runtimeSetup, 1, Qt::AlignHCenter);
                layout->addSpacing(24);
                connect(m_runtimeSetup, &RuntimeSetup::finished, this,
                        [this, startupTimeout, finishStartup](const QString& choice, bool settings) {
                    if (!m_runtimeSetup) return;
                    startupTimeout->stop();
                    QSettings preferences;
                    RuntimeSetup::remember(preferences, choice);
                    finishStartup(settings);
                });
                m_runtimeSetup->focusContinue();
            }
            m_startupPage->findChild<QLabel *>("startupStatus")->setText(tr("Loading Model Hub…"));
            startupTimeout->start();
        }
        onBackendStarted();
    });
    connect(m_backend, &BackendManager::errorOccurred, this, &MainWindow::onBackendError);
    connect(m_backend, &BackendManager::dataDirInUse, this, &MainWindow::onBackendDataDirInUse);
    connect(m_backend, &BackendManager::restarting, this, [this, startupTimeout](int, int) {
        startupTimeout->stop();
        if (m_startupPage) m_startupPage->findChild<QLabel *>("startupStatus")->setText(tr("Reconnecting…"));
        dropBackendConnection();   // no dialog: the state shows it
        setBackendState("starting", "Reconnecting");
    });

    loadPanelSettings();
    startBackend();
    m_settingsPanel->setUpdateManager(m_updater);
    connect(m_updater, &UpdateManager::installRequested, this, [this]() {
        if (!m_backendClient->isReady()) {
            Ui::showNotice(this, "Update", "Wait for the local service to become ready before installing."); return;
        }
        if (!Ui::confirmAction(this, "Install preview update",
            "Restart Magnite Space to install the update? Finish your work and export anything you need from this conversation first.", "Install and restart")) return;
        setEnabled(false);
        m_backendClient->post("/updates/quiesce", {}, [this](int status, const QJsonDocument &doc) {
            if (status != 200) {
                setEnabled(true);
                Ui::showNotice(this, "Update postponed", doc.object().value("detail").toString("Could not confirm that the local service is idle. Retry when all work is finished."));
                return;
            }
            m_backendClient->abortAll();
            if (!m_backend->stopForUpdate()) {
                setEnabled(true);
                m_backendClient->post("/updates/resume", {}, [](int, const QJsonDocument &) {});
                Ui::showNotice(this, "Update postponed", "The local service has not finished shutting down. Close and reopen Magnite Space before retrying.");
                return;
            }
            m_updater->install();
        });
    });
    connect(m_updater, &UpdateManager::restartReady, this, []() { QCoreApplication::quit(); });
    connect(m_updater, &UpdateManager::installFailed, this, [this](const QString &reason) {
        setEnabled(true);
        if (!m_backend->isRunning()) startBackend();
        Ui::showNotice(this, "Update", reason);
    });
    connect(m_backend, &BackendManager::started, this, []() {
        QSettings().setValue("updates/highestSequence", qMax(MAGNITE_UPDATE_SEQUENCE,
            QSettings().value("updates/highestSequence", MAGNITE_UPDATE_SEQUENCE).toInt()));
        const auto args = QCoreApplication::arguments();
        const int index = args.indexOf("--update-health-file");
        if (index >= 0 && index + 1 < args.size()) {
            QSaveFile health(args[index + 1]);
            if (health.open(QIODevice::WriteOnly)) {
                health.write(QCoreApplication::applicationVersion().toUtf8());
                health.commit();
            }
        }
    });
    const auto args = QCoreApplication::arguments();
    const bool verification = m_selfTest || args.contains("--ui-check") || args.contains("--screenshot")
        || args.contains("--film");
    if (!verification && QSettings().value("updates/checkOnStartup", true).toBool())
        QTimer::singleShot(5000, m_updater, &UpdateManager::check);
}

void MainWindow::setSelfTestMode(bool enabled) {
    m_selfTest = enabled;
    m_backend->setAutoRestart(!enabled);   // a self-test must fail on a crash, not recover from it
}

MainWindow::~MainWindow() {
    m_settingsWindow->hide();
    m_downloadsWindow->hide();
    m_docsPanel->flushPosition();
    m_chatPanel->flushSave();   // before anything is torn down: the last change must reach disk
    // Settle replies while the panels referenced by their callbacks still exist.
    m_backendClient->abortAll();
    savePanelSettings();
}

void MainWindow::setupUi() {
    auto *central = new QWidget(this);
    // The paper workspace and horizontal masthead share global theme tokens.
    central->setObjectName("appRoot");
    // The title bar and the status bar span the window; the sidebar and the workspace sit between them.
    auto *rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    auto *mainLayout = new QHBoxLayout;
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // ---- Left menu ----
    // Docs is reached from Help and F1; Settings from the profile menu.
    QList<Sidebar::NavItem> workspaces{{"Home", "house", PanelHome},
                                    {"Chat", "message-circle", PanelChat},
                                    {"Models", "box", PanelModels},
                                    {"Training", "chart-line", PanelTraining}};
    if (Features::blueprintsAndTools) workspaces.append({"Blueprints", "workflow", PanelBlueprints});
    m_sidebar = new Sidebar(workspaces, PanelChat);
    m_sidebar->profile()->setProfileName(Greeting::userName());
    connect(m_sidebar, &Sidebar::hardwareRequested, this, &MainWindow::openSystem);
    auto *profile = m_sidebar->profile();
    connect(profile, &ProfileMenu::settingsRequested, this, [this] { switchPanel(PanelSettings); });
    connect(profile, &ProfileMenu::themeRequested, this, [this](const QString &mode) {
        QSettings().setValue("appearance/themeMode", mode);
        Theme::applyPreferences(true);
        m_settingsPanel->loadFromSettings();
        m_sidebar->refreshIcons();
    });
    connect(profile, &ProfileMenu::shortcutsRequested, this, [this] { m_settingsPanel->showShortcuts(); });
    auto *shortcutsKey = new QShortcut(Shortcuts::keyboardShortcuts(), this);   // P3: Ctrl / lists the shortcuts
    connect(shortcutsKey, &QShortcut::activated, this, [this] { if (!m_startupPage) m_settingsPanel->showShortcuts(); });
    connect(profile, &ProfileMenu::helpRequested, this, [this] { switchPanel(PanelDocs); });
    connect(profile, &ProfileMenu::whatsNewRequested, this, [this] { switchPanel(PanelDocs); m_docsPanel->openArticle("whats-new"); });
    connect(profile, &ProfileMenu::updatesRequested, this, [this] {
        m_settingsPanel->selectCategory(7);   // Updates
        switchPanel(PanelSettings);
        m_updater->check();
    });
    connect(profile, &ProfileMenu::aboutRequested, this, [this] {
        Ui::showNotice(this, "About Magnite",
                       QString("Magnite Space %1\nLocal models, training, adapters and knowledge on your own computer.")
                           .arg(QCoreApplication::applicationVersion()));
    });
    auto *helpKey = new QShortcut(QKeySequence(Qt::Key_F1), this);
    connect(helpKey, &QShortcut::activated, this, [this] { if (!m_startupPage) switchPanel(PanelDocs); });
    m_history = m_sidebar->history();
    connect(m_sidebar, &Sidebar::panelRequested, this, &MainWindow::switchPanel);

    m_statusBar = new AppStatusBar(m_appState, central);
    connect(m_statusBar, &AppStatusBar::restartRequested, this, [this] {
        if (m_backend->isRunning()) return;
        setBackendState("starting", "Connecting");
        startBackend();
    });
    connect(m_statusBar, &AppStatusBar::itemActivated, this, [this](const QString &kind, const QString &id) {
        if (kind == "download") openDownloads();
        else if (kind == "training") {
            // A run's activity opens that run; the bare item opens the workspace.
            if (id.startsWith("training:")) openTrainingRun(id.mid(9)); else switchPanel(PanelTraining);
        }
        else if (kind == "blueprint") {
            const auto run = m_blueprintActivity ? m_blueprintActivity->activeRun(id) : QString();
            if (run.isEmpty()) switchPanel(PanelBlueprints); else openBlueprintRun(run);
        }
        else if (kind == "indexing") openKnowledge();
        else if (kind == "backend" || kind == "version") {
            m_settingsPanel->selectCategory(kind == "version" ? 7 : 6);   // Updates, or Diagnostics
            switchPanel(PanelSettings);
        }
    });
    // Hardware readings for the sidebar and Home, every few seconds while the service runs.
    auto *telemetry = new QTimer(this);
    telemetry->setInterval(3000);
    connect(telemetry, &QTimer::timeout, this, [this] {
        if (!m_backendClient->isReady() || m_telemetryPending) return;
        m_telemetryPending = true;
        m_backendClient->get("/training/telemetry", [self = QPointer<MainWindow>(this)](int status, const QJsonDocument &doc) {
            if (!self) return;
            self->m_telemetryPending = false;
            self->m_telemetry = status == 200 ? doc.object() : QJsonObject{};
            self->m_sidebar->setHardware(self->m_telemetry);
            self->m_homePanel->setTelemetry(self->m_telemetry);
            if (self->m_systemDialog) self->m_systemDialog->setTelemetry(self->m_telemetry);
        });
    });
    telemetry->start();
    setBackendState("starting", "Connecting");

    connect(m_backend, &BackendManager::started, this, [this]() {
        setBackendState("ok", "Connected");
    });
    connect(m_backend, &BackendManager::errorOccurred, this,
            [this](QProcess::ProcessError) {
        setBackendState("err", "Unavailable");
    });

    mainLayout->addWidget(m_sidebar);

    // ---- Panels ----
    m_modelsPanel = new ModelsPanel();
    m_modelsPanel->useLibraryWorkspace();
    m_modelHubPanel = new ModelHubPanel();
    m_downloads = new DownloadManager(this);
    m_modelHubPanel->setDownloadManager(m_downloads);
    m_downloadsPanel = new DownloadsPanel(m_downloads);
    m_trainingPanel = new TrainingPanel();
    // One list of Hugging Face dataset downloads: started from Training's import or the Hub's Datasets view.
    m_modelHubPanel->setDatasetDownloads(m_trainingPanel->datasetDownloads());
    m_downloadsPanel->setDatasetDownloads(m_trainingPanel->datasetDownloads());
    connect(m_modelHubPanel, &ModelHubPanel::datasetsChanged, m_trainingPanel, &TrainingPanel::refreshOptions);
    connect(m_downloads, &DownloadManager::changed, this, &MainWindow::syncDownloadActivities);
    connect(m_trainingPanel, &TrainingPanel::activeJobProgress, this, [this](const QJsonObject &job) {
        const int step = job["current_step"].toInt(), total = job["total_steps"].toInt();
        m_appState->upsertActivity({"training:" + job["id"].toString(), "training", job["name"].toString("Training run"),
                                    total > 0 ? QString("step %1/%2").arg(step).arg(total) : QString(),
                                    total > 0 ? qBound(0, step * 100 / total, 100) : -1});
    });
    connect(m_trainingPanel, &TrainingPanel::activeJobEnded, this,
            [this](const QString &id) { m_appState->removeActivity("training:" + id); });
    // Home's training card shows the job's loss curve, loss, step and rank.
    connect(m_trainingPanel, &TrainingPanel::activeJobProgress, this, [this](const QJsonObject &job) { if (m_homePanel) m_homePanel->setTrainingJob(job); });
    connect(m_trainingPanel, &TrainingPanel::activeJobEnded, this, [this] { if (m_homePanel) m_homePanel->setTrainingJob({}); });
    m_ragPanel = new RagPanel();
    m_libraryPanel = new LibraryPanel(m_modelsPanel);
    m_chatPanel = new ChatPanel();
    m_chatPanel->setKnowledgePanel(m_ragPanel);
    connect(m_chatPanel, &ChatPanel::adaptersRequested, this, [this] { openModels(ModelsTab::Library, "adapters"); });
    // Switched-off builds never create the Blueprint surfaces, so nothing calls
    // their (unmounted) backend routes; Conversation keeps only ordinary chat.
    if (Features::blueprintsAndTools) setUpBlueprints();
    // Verification runs keep their chats in a throwaway folder unless a data folder was chosen explicitly.
    m_chatTemp = verificationRun() && qEnvironmentVariableIsEmpty("MAGNITE_HOME") ? std::make_unique<QTemporaryDir>() : nullptr;
    m_chatStore = new ChatStore(m_chatTemp ? m_chatTemp->path() + "/chats" : ChatStore::defaultDir(), this);
    m_chatPanel->setChatStore(m_chatStore);
    m_historyController = new ChatHistoryController(m_chatStore, m_chatPanel, m_history, this, this);
    // Library projects are no longer shown (Task 5.1), so Recents does not group chats under them.
    connect(m_history, &ChatHistoryList::newChatRequested, this, [this] { switchPanel(PanelChat); });
    connect(m_history, &ChatHistoryList::openRequested, this, [this](const QString &id) {
        if (m_chatPanel->currentChatId() == id) switchPanel(PanelChat);
    });
    m_historyController->refresh();
    // The strip's + asks exactly like the list's New chat row, and is busy exactly when the row is.
    connect(m_sidebar, &Sidebar::newChatRequested, m_history, &ChatHistoryList::newChatRequested);
    connect(m_chatPanel, &ChatPanel::busyChanged, m_sidebar, &Sidebar::setBusy);
    connect(m_chatPanel, &ChatPanel::modelLoaded, this, [this](const QString &name) {
        showToast(QString("%1 loaded.").arg(name), "ok");
    });
    m_sidebar->setBusy(m_chatPanel->isBusy());
    m_sidebar->setAnimationsEnabled(!verificationRun());
    m_settingsPanel = new SettingsPanel();

    // The Library overview tiles: 1 Training, 2 Knowledge, 3 Adapters, 4 Chat.
    connect(m_modelsPanel,&ModelsPanel::workspaceRequested,this,[this](int tile) {
        if (tile == 1) switchPanel(PanelTraining);
        else if (tile == 2) openKnowledge();
        else if (tile == 3) openModels(ModelsTab::Library, "adapters");
        else switchPanel(PanelChat);
    });
    connect(m_modelsPanel, &ModelsPanel::hubRequested, this, [this] { openModels(ModelsTab::Discover); });
    connect(m_modelsPanel, &ModelsPanel::modelsChanged, m_modelHubPanel, &ModelHubPanel::refreshLocalState);

    connect(m_modelsPanel,&ModelsPanel::loadRequested,this,[this](const QString &id) {
        switchPanel(PanelChat);
        m_chatPanel->loadModel(id);
    });
    // Slots in Panel order.
    m_homePanel = new HomePanel(m_backendClient, m_appState);
    m_homePanel->setChatStore(m_chatStore);
    connect(m_appState, &AppState::changed, this, &MainWindow::refreshHome);
    connect(m_libraryPanel, &LibraryPanel::organizationChanged, this, &MainWindow::refreshHome);
    if (m_blueprintActivity) connect(m_blueprintActivity, &BlueprintActivity::changed, this, &MainWindow::refreshHome);
    connect(m_homePanel, &HomePanel::promptSubmitted, this, [this](const QString &text, bool toolMode) {
        if (m_chatPanel->isBusy()) return;
        switchPanel(PanelChat);
        m_chatPanel->startChatWith(text, toolMode);
    });
    connect(m_homePanel, &HomePanel::attachRequested, this, [this] {
        if (m_chatPanel->isBusy()) return;
        switchPanel(PanelChat);
        QMetaObject::invokeMethod(m_chatPanel, "onClearChat");
        m_chatPanel->pickAttachments();
    });
    connect(m_homePanel, &HomePanel::newRunRequested, this, [this] { switchPanel(PanelTraining); m_trainingPanel->openNewRun(); });
    connect(m_homePanel, &HomePanel::findModelRequested, this, [this] { openModels(ModelsTab::Discover); });
    connect(m_homePanel, &HomePanel::openDownloadsRequested, this, &MainWindow::openDownloads);
    connect(m_homePanel, &HomePanel::newBlueprintProjectRequested, this, [this] {
        switchPanel(PanelBlueprints);
        if (m_blueprintPanel) m_blueprintPanel->newProject();
    });
    connect(m_homePanel, &HomePanel::openBlueprintRunRequested, this, &MainWindow::openBlueprintRun);
    connect(m_homePanel, &HomePanel::openChatRequested, this, [this](const QString &id) {
        if (m_chatPanel->openChat(id)) switchPanel(PanelChat);
    });
    connect(m_homePanel, &HomePanel::loadModelRequested, this, [this](const QString &id) {
        if (id.isEmpty()) { switchPanel(PanelChat); m_chatPanel->openModelPicker(); }
        else m_chatPanel->loadModel(id);   // Home shows the loading state on its prompt
    });
    m_stack->addWidget(m_homePanel);
    m_stack->addWidget(m_chatPanel);
    m_modelsWorkspace = new ModelsWorkspace(m_libraryPanel, m_modelHubPanel);
    m_modelsWorkspace->setHeaderAction(ModelsTab::Library, m_libraryPanel->headerAction());
    connect(m_modelsWorkspace, &ModelsWorkspace::downloadsRequested, this, &MainWindow::openDownloads);
    m_downloadsWindow = new SettingsWindow(m_downloadsPanel, "Downloads", "downloadsWindow", this);
    m_stack->addWidget(m_modelsWorkspace);
    m_stack->addWidget(m_trainingPanel);
    if (m_blueprintPanel) m_stack->addWidget(m_blueprintPanel);
    else m_stack->addWidget(new QWidget); // Keep PanelBlueprints' index stable.
    m_docsPanel = new DocsPanel;
    m_stack->addWidget(m_docsPanel);
    connect(m_downloadsPanel, &DownloadsPanel::browseRequested, this, [this] { openModels(ModelsTab::Discover); });
    connect(m_downloadsPanel, &DownloadsPanel::openRepository, this, [this](const QString &repo) {
        openModels(ModelsTab::Discover, repo);
    });
    connect(m_modelHubPanel, &ModelHubPanel::adapterInLibraryRequested, this, [this](const QString &id) {
        openModels(ModelsTab::Library, "adapters");
        m_libraryPanel->showSection("adapters", id);
    });
    connect(m_modelHubPanel, &ModelHubPanel::downloadsRequested, this, &MainWindow::openDownloads);
    connect(m_downloads, &DownloadManager::finished, this, [this](const QString &repo, bool success, const QString &message) {
        const auto *item = m_downloads->find(repo);
        const bool cancelled = item && item->state == DownloadManager::State::Cancelled;
        const QString name = item && !item->adapterBase.isEmpty() && !item->file.isEmpty() ? item->file.section('/', -1) : repo;
        if (success) m_libraryPanel->refreshSection("adapters");   // a new adapter, or the model one was waiting for
        if (success && item && !item->adapterBase.isEmpty()) {
            showToast(QString("%1 downloaded.").arg(name), "ok", "Open", [this] { openModels(ModelsTab::Library, "adapters"); });
        } else if (success) {
            showToast(QString("%1 downloaded.").arg(repo), "ok", "Open", [this, repo] {
                openModels(ModelsTab::Discover, repo);
            });
        } else if (cancelled) {
            showToast(QString("Download of %1 cancelled.").arg(name), "error", "Downloads",
                      [this] { openDownloads(); });
        } else {
            // The backend's message says what went wrong and what to do; the action does it.
            const auto fix = item ? DownloadManager::failureAction(*item) : DownloadManager::FailureAction{};
            const QString text = QString("Couldn't download %1. %2").arg(name, message);
            if (fix.signIn)
                showToast(text, "error", fix.label, [this] { openHubSignIn(); });
            else if (!fix.label.isEmpty())
                showToast(text, "error", fix.label, [url = fix.url] { QDesktopServices::openUrl(QUrl(url)); });
            else
                showToast(text, "error", "Retry", [this, repo] { m_downloads->retry(repo); });
        }
    });
    connect(m_downloadsPanel, &DownloadsPanel::signInRequested, this, [this] { openHubSignIn(); });
    connect(m_downloads, &DownloadManager::notice, this, [this](const QString &message, bool error) {
        showToast(message, error ? "error" : QString(), "Downloads", [this] { openDownloads(); });
    });
    const auto countDownloads = [this] {
        m_modelsWorkspace->setDownloadCount(m_downloads->pendingCount() + m_trainingPanel->datasetDownloads()->activeCount());
    };
    connect(m_downloads, &DownloadManager::changed, this, countDownloads);
    connect(m_trainingPanel->datasetDownloads(), &DatasetDownloads::changed, this, countDownloads);
    connect(m_downloadsPanel, &DownloadsPanel::openDataset, this, [this](const QString &id) {
        openModels(ModelsTab::Library);
        m_libraryPanel->showSection("datasets", id);
    });
    connect(m_modelHubPanel, &ModelHubPanel::loadRequested, this, [this](const QString &id) {
        switchPanel(PanelChat);
        m_chatPanel->loadModel(id);
    });
    connect(m_trainingPanel, &TrainingPanel::adapterTryRequested, this, [this](const QString &id, const QString &name) {
        switchPanel(PanelChat);
        m_chatPanel->tryAdapter(id, name);
    });
    connect(m_chatPanel, &ChatPanel::findModelRequested, this, [this](const QString &repo) { openModels(ModelsTab::Discover, repo); });
    // Library shows which model is loaded and which adapter is active.
    connect(m_chatPanel, &ChatPanel::modelLoaded, m_libraryPanel, [this] { m_libraryPanel->refreshSection("adapters"); });
    connect(m_appState, &AppState::changed, m_libraryPanel, [this] {
        const auto model = m_appState->model();
        m_libraryPanel->setLoadedModel(model == AppState::Model::Loaded || model == AppState::Model::Generating ? m_chatPanel->chosenModelId() : QString());
    });
    connect(m_libraryPanel, &LibraryPanel::unloadRequested, m_chatPanel, &ChatPanel::unloadModel);
    connect(m_libraryPanel, &LibraryPanel::chatRequested, this, [this](const QString &id) {
        if (m_chatPanel->isBusy()) return;
        switchPanel(PanelChat);
        QMetaObject::invokeMethod(m_chatPanel, "onClearChat");
        const auto model = m_appState->model();
        const bool loaded = (model == AppState::Model::Loaded || model == AppState::Model::Generating) && m_chatPanel->chosenModelId() == id;
        if (!loaded) m_chatPanel->loadModel(id);
    });
    connect(m_libraryPanel, &LibraryPanel::newRunRequested, this, [this](const QString &datasetId) {
        switchPanel(PanelTraining);
        m_trainingPanel->openNewRunWith(datasetId);
    });
    connect(m_libraryPanel, &LibraryPanel::importDatasetRequested, this, [this] { m_trainingPanel->openDatasetImport(0); });
    connect(m_libraryPanel, &LibraryPanel::datasetSetupRequested, this, [this](const QString &path) { m_trainingPanel->openDatasetImport(0, path); });
    connect(m_libraryPanel, &LibraryPanel::datasetsChanged, m_trainingPanel, &TrainingPanel::refreshOptions);
    connect(m_libraryPanel, &LibraryPanel::knowledgeChanged, m_ragPanel, [this] { m_ragPanel->refresh(true); });
    connect(m_chatPanel, &ChatPanel::manageKnowledgeRequested, this, [this] { openModels(ModelsTab::Library, "knowledge"); });
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_modelsPanel, &ModelsPanel::refresh);
    connect(m_modelsPanel, &ModelsPanel::modelImported, m_libraryPanel, [this](const QString &name) {
        m_libraryPanel->recordActivity(name, "Import", "Completed");
    });
    connect(m_modelsPanel, &ModelsPanel::modelRemoved, m_libraryPanel, [this](const QString &id) {
        m_libraryPanel->recordActivity(id, "Removal", "Completed");
    });
    connect(m_libraryPanel, &LibraryPanel::adapterActivity, m_libraryPanel,
            [this](const QString &name, const QString &action, const QString &status) {
        m_libraryPanel->recordActivity(name, action, status);
    });
    connect(m_modelHubPanel, &ModelHubPanel::modelRemoved, m_libraryPanel, [this](const QString &id) {
        m_libraryPanel->recordActivity(id, "Removal", "Completed");
    });
    connect(m_modelHubPanel, &ModelHubPanel::downloadActivity, m_libraryPanel,
            [this](const QString &repo, const QString &status, const QString &detail) {
        m_libraryPanel->recordActivity(repo, "Download", status, detail);
    });
    connect(m_libraryPanel, &LibraryPanel::openModelRequested, this, [this](const QString &repo) {
        openModels(ModelsTab::Discover);
        m_modelHubPanel->revealRepositoryFrom(repo, "Library");
    });
    connect(m_libraryPanel, &LibraryPanel::openDatasetRequested, this, [this](const QString &repo) {
        openModels(ModelsTab::Discover);
        m_modelHubPanel->revealDatasetFrom(repo, "Library");
    });
    connect(m_libraryPanel, &LibraryPanel::storageSettingsRequested, this, [this] { openStorageSettings(); });
    connect(m_homePanel, &HomePanel::storageSettingsRequested, this, [this] { openStorageSettings(); });
    connect(m_modelHubPanel, &ModelHubPanel::returnRequested, this, [this] { openModels(ModelsTab::Library); });
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_chatPanel, &ChatPanel::refreshModels);
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_trainingPanel, &TrainingPanel::refreshOptions);
    connect(m_modelHubPanel, &ModelHubPanel::downloadFinished, this, [this](bool success) { notifyCompletion("downloads", success); });
    connect(m_docsPanel, &DocsPanel::workspaceRequested, this, [this](const QString &workspace) {
        // Article links name workspaces by their old keys; Model hub and Library now live in Models.
        if (workspace == "hub") openModels(ModelsTab::Discover);
        else if (workspace == "library") openModels(ModelsTab::Library);
        else if (workspace == "downloads") openDownloads();
        else if (workspace == "training") switchPanel(PanelTraining);
        else if (workspace == "blueprints" && Features::blueprintsAndTools) switchPanel(PanelBlueprints);
        else if (workspace == "chat") switchPanel(PanelChat);
        else if (workspace == "settings") switchPanel(PanelSettings);
    });
    connect(m_docsPanel, &DocsPanel::focusModeChanged, this, [this](bool focus){
        m_sidebar->setVisible(!(m_stack->currentWidget()==m_docsPanel && focus));
    });
    m_settingsWindow=new SettingsWindow(m_settingsPanel,this);
    m_settingsPanel->setBackendClient(m_backendClient);
    m_settingsPanel->setChatContext(m_chatStore,m_chatPanel);
    m_settingsPanel->setRuntimeLogs([this]{return m_backend->recentLogs();});
    const auto openGraphics = [this] {
        switchPanel(PanelSettings);
        m_settingsPanel->showGraphicsCard();
    };
    connect(m_chatPanel, &ChatPanel::graphicsSettingsRequested, this, openGraphics);
    connect(m_settingsPanel, &SettingsPanel::restartRequested, this, &MainWindow::restartBackendForRuntime);
    connect(m_trainingPanel, &TrainingPanel::runtimeSetupRequested, this,
            [this] {
                auto* sheet = QApplication::activeModalWidget();
                m_settingsPanel->showRuntimeSetup(sheet ? sheet : this, "training");
            });
    connect(m_trainingPanel, &TrainingPanel::gpuSetupRequested, this, [this] {
        auto* sheet = QApplication::activeModalWidget();
        m_settingsPanel->showRuntimeSetup(sheet ? sheet : this, "torch-cuda");
    });
    connect(m_settingsPanel, &SettingsPanel::runtimeReport, this, [this](const QJsonObject& report) {
        m_runtimeReport = report;
        m_trainingPanel->setGpuSetupAvailable(GpuSetupDialog::trainingOnProcessor(report));
        QTimer::singleShot(0, this, &MainWindow::offerGpuSetup);
    });
    connect(m_ragPanel, &RagPanel::runtimeSetupRequested, this,
            [this] { m_settingsPanel->showRuntimeSetup(this, "rag"); });
    connect(m_backendClient, &BackendClient::runtimeHelpAvailable, this, [this, openGraphics](const QString& feature) {
        if (feature == "graphics") {
            showToast("GGUF load failed after retrying without GPU layers.", "error", "Graphics card", openGraphics);
            return;
        }
        const auto message = feature == "rag" ? "Knowledge or PDF support is unavailable."
                                              : "PyTorch and Transformers are unavailable.";
        showToast(message, "error", "Set up", [this, feature] { m_settingsPanel->showRuntimeSetup(this, feature); });
    });
    connect(m_settingsPanel,&SettingsPanel::modelsRequested,this,[this]{m_settingsWindow->accept();openModels(ModelsTab::Library);});
    auto *settingsKey=new QShortcut(Shortcuts::settings(),this);
    connect(settingsKey,&QShortcut::activated,this,[this]{switchPanel(PanelSettings);});
    auto *newChatKey=new QShortcut(Shortcuts::newChat(),this);
    connect(newChatKey,&QShortcut::activated,this,[this]{if(!m_startupPage && !m_chatPanel->isBusy()){switchPanel(PanelChat);QMetaObject::invokeMethod(m_chatPanel,"onClearChat");}});
    m_notificationTray=new QSystemTrayIcon(BrandMark::icon(),this);
    m_notificationTray->setToolTip(QApplication::applicationDisplayName());
    connect(m_notificationTray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason){showNormal();raise();activateWindow();});
    connect(m_modelsPanel,&ModelsPanel::downloadFinished,this,[this](bool success){notifyCompletion("downloads",success);});
    connect(m_trainingPanel,&TrainingPanel::runFinished,this,[this](bool success){notifyCompletion("training",success);});
    connect(m_settingsPanel,&SettingsPanel::notificationPreviewRequested,this,[this]{notifyCompletion("training",true,true);});

    connect(m_settingsPanel,&SettingsPanel::settingsChanged,this,[this]{
        m_sidebar->refreshIcons();
        m_sidebar->profile()->setProfileName(Greeting::userName());
    });
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, this, &MainWindow::savePanelSettings);
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, m_chatPanel, &ChatPanel::reloadContextSettings);
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, this, [this]() {
        if (m_backendClient->isReady()) {
            m_backendClient->post("/inference/settings",
                QJsonObject{{"engine_override", QSettings().value("engine/override", 0).toInt()},
                            {"context_size", QSettings().value("engine/contextSize", 0).toInt()},
                            {"use_gpu", QSettings().value("engine/useGpu", true).toBool()}},
                [this](int status, const QJsonDocument &) {
                    if (status != 200) onBackendError(QProcess::UnknownError);
                });
        }
    });

    auto *workspace = new QWidget(central);
    auto *workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0,0,0,0);
    workspaceLayout->setSpacing(0);
    auto *bar = new QFrame(central);
    bar->setObjectName("workspaceBar");
    bar->setFixedHeight(52);
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(16,0,16,0);
    barLayout->setSpacing(8);
    // The logo, the wordmark and the sidebar toggle over the sidebar column; then Back / Forward over the
    // panels visited; search in the middle; the model chip at the right.
    auto *brand = new QWidget(bar);
    brand->setObjectName("titleBrand");
    auto *brandLayout = new QHBoxLayout(brand);
    brandLayout->setContentsMargins(0,0,0,0);
    brandLayout->setSpacing(8);
    auto *seal = new BrandSymbol(brand);
    seal->setObjectName("titleLogo");
    seal->setFixedSize(20, 20);
    seal->setToolTip("Magnite Space · Intelligence on your own terms");
    auto *wordmark = new QLabel("Magnite Space", brand);
    wordmark->setObjectName("titleWordmark");
    wordmark->setAccessibleName("Magnite Space");
    brandLayout->addWidget(seal);
    brandLayout->addWidget(wordmark);
    brandLayout->addStretch(1);
    auto *sidebarToggle = makeNavButton(brand, "sidebarToggle", "panel-left", "Collapse sidebar");
    // The sidebar tints this one itself (refreshIcons), so the generic theme refresh leaves it alone.
    sidebarToggle->setProperty("themeIcon", QVariant());
    sidebarToggle->setProperty("themeIconTone", QVariant());
    sidebarToggle->setEnabled(true);
    brandLayout->addWidget(sidebarToggle);
    m_sidebar->bindToggle(sidebarToggle);
    barLayout->addWidget(brand);
    // Expanded, the cluster ends where the sidebar does, so Back sits over the workspace's edge.
    auto fitBrand = [this, brand, barLayout] {
        const int width = m_sidebar->expandedWidth() - barLayout->contentsMargins().left() - barLayout->spacing() + 4;
        if (m_sidebar->isCollapsed()) { brand->setMinimumWidth(0); brand->setMaximumWidth(QWIDGETSIZE_MAX); }
        else brand->setFixedWidth(width);
    };
    connect(m_sidebar, &Sidebar::collapsedChanged, this, fitBrand);
    connect(m_sidebar, &Sidebar::expandedWidthChanged, this, fitBrand);
    fitBrand();
    for (const auto &[name, icon, tip] : {std::tuple{"navBack", "chevron-left", "Back"},
                                          std::tuple{"navForward", "chevron-right", "Forward"}}) {
        auto *nav = makeNavButton(bar, name, icon, tip);
        barLayout->addWidget(nav);
        (QString(name) == "navBack" ? m_navBack : m_navForward) = nav;
    }
    connect(m_navBack, &QPushButton::clicked, this, &MainWindow::goBack);
    connect(m_navForward, &QPushButton::clicked, this, &MainWindow::goForward);
    syncNavButtons();
    barLayout->addStretch(1);
    m_searchField = new SearchField(bar);
    barLayout->addWidget(m_searchField, 3);
    barLayout->addStretch(1);
    auto *searchKey = new QShortcut(QKeySequence("Ctrl+K"), this);
    connect(searchKey, &QShortcut::activated, m_searchField, &SearchField::activated);
    connect(m_searchField, &SearchField::activated, this, &MainWindow::openSearch);
    m_modelChip = new ModelChip(m_appState, bar);
    barLayout->addWidget(m_modelChip);
    m_chatPanel->setModelPickerAnchor(m_modelChip);   // C3: with a model loaded the list drops from the chip
    connect(m_modelChip, &ModelChip::pickRequested, this, [this] { switchPanel(PanelChat); m_chatPanel->openModelPicker(); });
    connect(m_modelChip, &ModelChip::unloadRequested, m_chatPanel, &ChatPanel::unloadModel);
    connect(m_modelChip, &ModelChip::adapterRequested, this, [this] { switchPanel(PanelChat); m_chatPanel->openAdapterMenu(m_modelChip); });
    connect(m_modelChip, &ModelChip::engineRequested, m_chatPanel, &ChatPanel::setEngineName);
    connect(m_chatPanel, &ChatPanel::engineNameChanged, m_modelChip, &ModelChip::setEngine);
    m_modelChip->setEngine(m_chatPanel->currentEngineName());
#ifndef Q_OS_MACOS
    // A short divider sets the window controls apart from the model chip (macOS keeps its own frame).
    auto *controlsDivider = UiKit::hairline(Qt::Vertical, bar);
    controlsDivider->setProperty("titleControlsDivider", true);   // keeps the kit's #hairline look
    controlsDivider->setFixedSize(1, 20);
    barLayout->addSpacing(4);
    barLayout->addWidget(controlsDivider);
    barLayout->addSpacing(4);
#endif
    WindowChrome::attachMainWindow(this, bar);
    m_background = new StudioCanvas(workspace);
    auto *canvasLayout = new QVBoxLayout(m_background);
    canvasLayout->setContentsMargins(0,0,0,0);
    m_workspacePages=new QStackedWidget(this);
    m_workspacePages->addWidget(m_stack);
    // Every route into a run (Home, Library, search, status bar, Recents) selects it in Training's runs list.
    auto openRun=[this](const QString &id) { openTrainingRun(id); };
    connect(m_homePanel,&HomePanel::openRunRequested,this,openRun);
    connect(m_libraryPanel,&LibraryPanel::runDetailsRequested,this,openRun);
    connect(m_history,&ChatHistoryList::itemOpenRequested,this,[this](const QString &kind,const QString &id) {
        if (kind=="run") openTrainingRun(id);
        else if (kind=="blueprint") openBlueprintProject(id);
    });
    connect(m_trainingPanel,&TrainingPanel::shownRunChanged,this,&MainWindow::syncRecentsShown);
    connect(m_chatPanel,&ChatPanel::modeChanged,this,&MainWindow::syncRecentsShown);
    if (m_blueprintPanel) connect(m_blueprintPanel,&BlueprintPanel::shownProjectChanged,this,&MainWindow::syncRecentsShown);
    connect(m_trainingPanel,&TrainingPanel::runsChanged,this,[this] {
        const auto runs = m_trainingPanel->recentRuns();
        refreshRecents();
        int live = 0; for (const auto &run : runs) live += run.live ? 1 : 0;
        m_sidebar->setNavCount(PanelTraining, live, live > 0);   // S4: Training ● 1 while a run trains
    });
    if (m_blueprintActivity) {
        connect(m_blueprintActivity, &BlueprintActivity::changed, this, &MainWindow::refreshRecents);
        connect(m_blueprintActivity, &BlueprintActivity::approvalNeeded, this, [this](const QString &run, const QString &project) {
            if (m_blueprintPanel->showsRun(run)) return;   // its approval card is already in front of the user
            showToast(QString("%1 needs approval to continue.").arg(project), "attention", "Review", [this, run] { openBlueprintRun(run); });
        });
        m_blueprintActivity->watch();
    }
    connect(m_homePanel,&HomePanel::storageChanged,this,[this](const QJsonObject &storage) {
        m_sidebar->profile()->setDataDirectory(storage.value("data_directory").toString());   // P1
    });
    connect(m_homePanel,&HomePanel::statsChanged,this,[this](const QJsonObject &stats) {
        const QJsonValue models = stats.value("models").toObject().value("total");
        m_sidebar->setNavCount(PanelModels, models.isDouble() ? models.toInt() : 0);   // S4: Models 6
    });
    canvasLayout->addWidget(m_workspacePages);
    workspaceLayout->addWidget(m_background,1);
    mainLayout->addWidget(workspace, 1);
    rootLayout->addWidget(bar);
    rootLayout->addLayout(mainLayout, 1);
    rootLayout->addWidget(m_statusBar);
    auto applyAppearance = [this]() {
        QSettings settings;
        m_background->setGridVisible(settings.value("appearance/studio3Ambient",true).toBool());
        m_background->setMotionEnabled(!settings.value("appearance/studio3ReducedMotion",false).toBool());
        for (auto *widget : m_stack->findChildren<QWidget *>()) {
            if (auto *canvas = dynamic_cast<StudioCanvas *>(widget))
                canvas->setMotionEnabled(!settings.value("appearance/studio3ReducedMotion",false).toBool());
        }
    };
    connect(m_settingsPanel, &SettingsPanel::settingsChanged,this,applyAppearance);
    applyAppearance();

    m_startupPages = new QStackedWidget(this);
    m_startupPages->addWidget(central);
    setCentralWidget(m_startupPages);
    if (!m_selfTest) {
        m_startupPage = new QWidget(m_startupPages);
        m_startupPage->setObjectName("startupPage");
        auto *layout = new QVBoxLayout(m_startupPage);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        // Move the existing window controls so the loading screen can be moved,
        // minimized, maximized and closed like the workspace.
        auto *header = new QWidget(m_startupPage);
        header->setProperty("windowDragRegion", true);
        header->setFixedHeight(bar->height());
        auto *headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(16, 0, 16, 0);
        headerLayout->setSpacing(barLayout->spacing());
        headerLayout->addStretch();
        for (const auto *name : {"windowMinimize", "windowMaximize", "windowClose"}) {
            if (auto *button = bar->findChild<QPushButton *>(name)) {
                m_startupWindowControls.append(button);
                headerLayout->addWidget(button);
            }
        }
        m_workspaceHeader = bar;
        layout->addWidget(header);

        auto *loading = new QWidget(m_startupPage);
        loading->setObjectName("startupLoading");
        layout->addWidget(loading, 1);
        auto *loadingLayout = new QVBoxLayout(loading);
        loadingLayout->setContentsMargins(0, 0, 0, 0);
        loadingLayout->setSpacing(0);
        auto *brand = new BrandLockup(380, loading);
        loadingLayout->addStretch(1);
        loadingLayout->addWidget(brand, 0, Qt::AlignHCenter);
        loadingLayout->addStretch(1);

        auto *footer = new QWidget(m_startupPage);
        auto *footerLayout = new QHBoxLayout(footer);
        footerLayout->setContentsMargins(0, 0, 0, 28);
        footerLayout->setSpacing(8);
        auto *progress = new BusyDots(20, footer);
        auto *status = new QLabel(tr("Connecting…"), footer);
        status->setObjectName("startupStatus");
        status->setAccessibleName(tr("Connecting to the local backend"));
        footerLayout->addWidget(progress);
        footerLayout->addWidget(status);
        loadingLayout->addWidget(footer, 0, Qt::AlignHCenter);

        m_startupPages->addWidget(m_startupPage);
        m_startupPages->setCurrentWidget(m_startupPage);
    }
    new ClickFeedback(this);

    refreshHome();
    m_stack->setCurrentIndex(PanelHome);
    m_panelHistory.visit(PanelHome);
    m_sidebar->setCurrentPanel(m_stack->currentIndex());
    syncRecentsShown();
}

void MainWindow::setUpBlueprints() {
    auto *blueprintPreview = new BlueprintPreview(*m_backendClient, this);
    m_blueprintPreview = blueprintPreview;
    m_blueprintActivity = new BlueprintActivity(blueprintPreview, m_appState, this);
    m_blueprintPanel = new BlueprintPanel(blueprintPreview);
    auto *toolMode = new ConversationRunPanel(blueprintPreview);
    m_chatPanel->setRunPanels(toolMode);
    connect(m_modelsPanel, &ModelsPanel::modelsChanged, blueprintPreview, &BlueprintPreview::refreshOptions);
    connect(toolMode, &ConversationRunPanel::runRequested, this, &MainWindow::openBlueprintRun);
}

void MainWindow::switchPanel(int index) {
    if (m_startupPage) return;
    if (index == PanelBlueprints && !m_blueprintPanel) index = PanelChat;
    if (m_downloadsWindow->isVisible()) m_downloadsWindow->reject();
    if(index==PanelSettings) {
        m_sidebar->setCurrentPanel(m_stack->currentIndex());
        m_settingsWindow->openSettings();return;
    }
    if(index<0 || index>=m_stack->count())return;
    if(m_settingsWindow->isVisible())m_settingsWindow->reject();
    // Persist whichever panel we're leaving, then show the new one. The nav
    // buttons mirror the active panel (also on programmatic switches, e.g.
    // selftest), then the incoming panel crossfades in.
    const bool fade = panelFadeWanted() && m_workspacePages->currentWidget() == m_stack && m_stack->currentIndex() != index;
    QPixmap outgoing;
    if (fade) {
        if (m_panelFade) delete m_panelFade.data();   // a quick second switch fades from what is on screen now
        outgoing = m_stack->grab();
    }
    if (index == PanelHome) {
        refreshHome();
        // Runs can start elsewhere while Home is closed; the reply updates the Continue card.
        if (m_blueprintPreview) m_blueprintPreview->refreshHistory({});
    }
    m_workspacePages->setCurrentWidget(m_stack);
    m_stack->setCurrentIndex(index);
    if (!m_walkingHistory) m_panelHistory.visit(index);
    syncNavButtons();
    m_sidebar->setVisible(!(index==PanelDocs && m_docsPanel->focusMode()));
    m_sidebar->setCurrentPanel(index);
    syncRecentsShown();
    startPanelFade(outgoing);
    savePanelSettings();
}

void MainWindow::refreshHome() {
    if (!m_homePanel) return;
    m_homePanel->setLastModel(m_chatPanel->chosenModelId(), m_chatPanel->chosenModelLabel());
    m_homePanel->setRecentActivity(m_libraryPanel->recentActivity(30));
    if (m_blueprintActivity) m_homePanel->setBlueprintRuns(m_blueprintActivity->runs());
}

void MainWindow::syncRecentsShown() {
    switch (m_stack->currentIndex()) {
    case PanelChat: m_history->setShown(m_chatPanel->showsToolMode() ? QString() : QStringLiteral("chat")); break;
    case PanelTraining: m_history->setShown(QStringLiteral("run"), m_trainingPanel->shownRun()); break;
    case PanelBlueprints:
        m_history->setShown(QStringLiteral("blueprint"), m_blueprintPanel ? m_blueprintPanel->shownProject() : QString());
        break;
    default: m_history->setShown({}); break;
    }
}

void MainWindow::refreshRecents() {
    auto items = m_trainingPanel->recentRuns();
    if (m_blueprintActivity) items += m_blueprintActivity->recents();
    if (items != m_history->extraItems()) m_history->setExtraItems(items);
}

void MainWindow::openModels(ModelsTab tab, const QString &focusId) {
    if (m_startupPage) return;
    m_modelsWorkspace->setCurrentTab(tab);
    if (tab == ModelsTab::Library && LibraryPanel::sectionKeys().contains(focusId)) m_libraryPanel->showSection(focusId);
    switchPanel(PanelModels);
    if (tab == ModelsTab::Discover && !focusId.isEmpty()) m_modelHubPanel->revealRepository(focusId);
}

void MainWindow::openDownloads() {
    if (m_startupPage) return;
    if (m_settingsWindow->isVisible()) m_settingsWindow->reject();
    m_downloadsWindow->openWindow();
}

void MainWindow::openTrainingRun(const QString &id) {
    switchPanel(PanelTraining);
    m_trainingPanel->showRun(id);
}

void MainWindow::openBlueprintRun(const QString &id) {
    if (!m_blueprintPanel) return;
    if (m_toast && m_toastText->property("tone") == "attention") m_toast->hide();   // answered by opening the run
    m_blueprintPanel->openRun(id);
    switchPanel(PanelBlueprints);
}

void MainWindow::openBlueprintProject(const QString &id) {
    if (!m_blueprintPanel) return;
    m_blueprintPanel->openProject(id);
    switchPanel(PanelBlueprints);
}

void MainWindow::openSearch() {
    if (m_startupPage) return;
    if (!m_searchPalette) {
        m_searchPalette = new SearchPalette(&m_searchIndex, m_searchField);
        connect(m_searchPalette, &SearchPalette::aboutToOpen, this, &MainWindow::refreshSearchItems);
        connect(m_searchPalette, &SearchPalette::chosen, this, &MainWindow::openSearchItem);
    }
    m_searchPalette->open();
}

void MainWindow::refreshSearchItems() {
    // Local lists at once; the backend's lists replace theirs as they arrive (the palette re-runs the query).
    m_searchIndex.setItems("command", SearchItems::commands());
    if (m_chatStore) m_searchIndex.setItems("chat", m_chatStore->searchItems());
    m_searchIndex.setItems("setting", m_settingsPanel->searchItems());
    QList<SearchItem> help;
    for (const auto &article : m_docsPanel->library().articles())
        help.append({"help", article.id, article.title, article.group, article.description});
    m_searchIndex.setItems("help", help);
    if (m_appState->backend() != AppState::Backend::Ready) return;
    const QList<QPair<QString, std::function<QList<SearchItem>(const QJsonArray &)>>> lists = {
        {"/models", SearchItems::models}, {"/adapters", SearchItems::adapters}, {"/datasets", SearchItems::datasets},
        {"/rag/documents", SearchItems::knowledge}, {"/training/jobs", SearchItems::runs}};
    const QStringList kinds = {"model", "adapter", "dataset", "knowledge", "run"};
    for (int i = 0; i < lists.size(); ++i) {
        const QString kind = kinds[i];
        const auto convert = lists[i].second;
        m_backendClient->get(lists[i].first, [this, kind, convert](int status, const QJsonDocument &doc) {
            if (status != 200) return;
            m_searchIndex.setItems(kind, convert(doc.array()));
            // SP1: each adapter is also a command, found by any search (not only after ">").
            if (kind == "adapter") m_searchIndex.setItems("command", SearchItems::commands() + SearchItems::adapterCommands(doc.array()));
            if (m_searchPalette) m_searchPalette->refresh();
        });
    }
    if (!m_blueprintPreview) return;
    m_backendClient->get("/blueprints/projects", [this](int listed, const QJsonDocument &projects) {
        m_backendClient->get("/blueprints", [this, listed, projects](int status, const QJsonDocument &doc) {
            if (status != 200) return;
            m_searchIndex.setItems("blueprint", SearchItems::blueprints(doc.array(), listed == 200 ? projects.array() : QJsonArray{}));
            if (m_searchPalette) m_searchPalette->refresh();
        });
    });
}

void MainWindow::openSearchItem(const SearchItem &item) {
    const QString &kind = item.kind, &id = item.id;
    if (kind == "chat") {
        if (m_chatPanel->openChat(id)) switchPanel(PanelChat);
    } else if (kind == "model") {
        openModels(ModelsTab::Library);
        m_libraryPanel->showSection("models", id);
    } else if (kind == "adapter") {
        openModels(ModelsTab::Library);
        m_libraryPanel->showSection("adapters", id);
    } else if (kind == "dataset") {
        openModels(ModelsTab::Library);
        m_libraryPanel->showSection("datasets", id);
    } else if (kind == "knowledge") {
        openModels(ModelsTab::Library);
        m_libraryPanel->showSection("knowledge", id);
    } else if (kind == "run") {
        openTrainingRun(id);
    } else if (kind == "blueprint") {
        if (id.startsWith("project:")) { openBlueprintProject(id.mid(8)); return; }
        if (!m_blueprintPanel) return;
        switchPanel(PanelBlueprints);
        m_blueprintPanel->openBlueprint(id);
    } else if (kind == "setting") {
        switchPanel(PanelSettings);
        m_settingsPanel->openSearchItem(id);
    } else if (kind == "help") {
        switchPanel(PanelDocs);
        m_docsPanel->openArticle(id);
    } else if (kind == "command") {
        if (id.startsWith("activate-adapter:")) {
            switchPanel(PanelChat);
            m_chatPanel->tryAdapter(id.mid(QStringLiteral("activate-adapter:").size()), item.title.mid(QStringLiteral("Activate adapter ").size()));
        } else if (id == "new-chat") {
            if (!m_chatPanel->isBusy()) { switchPanel(PanelChat); QMetaObject::invokeMethod(m_chatPanel, "onClearChat"); }
        } else if (id == "new-run") {
            switchPanel(PanelTraining);
            m_trainingPanel->openNewRun();
        } else if (id == "load-model") {
            switchPanel(PanelChat);
            m_chatPanel->openModelPicker();
        } else if (id == "unload-model") {
            m_chatPanel->unloadModel();
        } else if (id == "find-model") {
            openModels(ModelsTab::Discover);
        } else if (id == "import-model") {
            openModels(ModelsTab::Library, "models");
            m_modelsPanel->importModel();
        } else if (id == "open-settings") {
            switchPanel(PanelSettings);
        } else if (id == "toggle-theme") {
            QSettings().setValue("appearance/themeMode", Theme::isDark() ? "light" : "dark");
            Theme::applyPreferences(true);
            m_settingsPanel->loadFromSettings();
            m_sidebar->refreshIcons();
        } else if (id == "open-help") {
            switchPanel(PanelDocs);
        } else if (id == "run-workflow") {
            if (!m_blueprintPanel) return;
            switchPanel(PanelBlueprints);
            m_blueprintPanel->showRunTab();
        }
    }
}

void MainWindow::openKnowledge() {
    m_chatPanel->showKnowledge();
    switchPanel(PanelChat);
}

void MainWindow::goBack() {
    if (!m_panelHistory.canGoBack()) return;
    m_walkingHistory = true;
    switchPanel(m_panelHistory.goBack());
    m_walkingHistory = false;
}

void MainWindow::goForward() {
    if (!m_panelHistory.canGoForward()) return;
    m_walkingHistory = true;
    switchPanel(m_panelHistory.goForward());
    m_walkingHistory = false;
}

Button *MainWindow::makeNavButton(QWidget *parent, const char *name, const char *icon, const QString &tip) {
    auto *nav = new Button(parent);
    nav->setObjectName(name);
    nav->setFlat(true);
    nav->setProperty("themeIcon", icon);
    nav->setProperty("themeIconTone", "primary");
    nav->setProperty("themeIconSize", 18);
    nav->setFixedSize(32, 32);
    nav->setIconSize(QSize(18, 18));
    nav->setIcon(Theme::coloredIcon(icon, QColor(Theme::textPrimary()), 18));
    nav->setToolTip(tip);
    nav->setAccessibleName(tip);
    nav->setEnabled(false);
    return nav;
}

void MainWindow::syncNavButtons() {
    for (auto *nav : {m_navBack, m_navForward}) {
        if (!nav) continue;
        const bool can = nav == m_navBack ? m_panelHistory.canGoBack() : m_panelHistory.canGoForward();
        nav->setEnabled(can);   // the icon carries its own muted disabled state (Theme::coloredIcon)
    }
}

void MainWindow::askForNameIfNeeded() {
    if (Greeting::nameAsked()) return;
    NameDialog dialog(Greeting::accountNameSuggestion(), this);
    if (dialog.exec() == QDialog::Accepted) Greeting::setUserName(dialog.name());
    Greeting::setNameAsked(true);   // Save and Skip both end the question for good
    m_sidebar->profile()->setProfileName(Greeting::userName());
    m_chatPanel->reloadContextSettings();   // a blank chat picks up the name at once
}

namespace {
// The page being left, painted on top of the new one and faded out. Unlike an opacity effect on
// the whole page stack, which re-renders the incoming page offscreen on every animation frame,
// this paints one still image, so switching stays smooth on heavy pages and large windows.
class PanelFade : public QWidget {
public:
    PanelFade(QWidget *host, const QPixmap &still) : QWidget(host), m_still(still) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(host->rect());
        m_fade.setDuration(Theme::motionStandardMs());
        m_fade.setEasingCurve(QEasingCurve::OutCubic);
        m_fade.setStartValue(1.0);
        m_fade.setEndValue(0.0);
        QObject::connect(&m_fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            m_opacity = value.toReal();
            update();
        });
        QObject::connect(&m_fade, &QVariantAnimation::finished, this, &QObject::deleteLater);
        show();
        raise();
        m_fade.start();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setOpacity(m_opacity);
        painter.drawPixmap(rect(), m_still);
    }
private:
    QPixmap m_still;
    QVariantAnimation m_fade;
    qreal m_opacity = 1.0;
};
}  // namespace

bool MainWindow::panelFadeWanted() const {
    return !m_selfTest && !m_skipFade && m_stack->isVisible() &&
           !QSettings().value("appearance/studio3ReducedMotion", false).toBool();
}

void MainWindow::startPanelFade(const QPixmap &outgoing) {
    if (m_panelFade) delete m_panelFade.data();
    if (outgoing.isNull()) return;
    m_panelFade = new PanelFade(m_stack, outgoing);
}

void MainWindow::setBackendState(const char *state, const QString &text) {
    const QString tone = QString::fromLatin1(state);
    m_appState->setBackend(tone == "ok" ? AppState::Backend::Ready
                           : tone == "starting" ? (text == "Reconnecting" || text == "Restarting" ? AppState::Backend::Reconnecting
                                                                          : AppState::Backend::Starting)
                                                : AppState::Backend::Stopped);
    // The status bar names the state; the reason (and where the service runs) is its tooltip.
    m_statusBar->setBackendDetail(tone == "ok" ? "Magnite Space’s local service is connected.\n" + m_backend->baseUrl()
                                  : tone == "starting" ? (text == "Reconnecting"
                                                              ? "Magnite Space’s local service stopped unexpectedly. Reconnecting…"
                                                          : text == "Restarting" ? "Restarting Magnite Space’s local service…"
                                                              : "Starting Magnite Space’s local service…")
                                                       : text);
}

void MainWindow::captureScreenshots(const QString &dir) {
    // Dev tool (+ Phase 5.5.7 review aid): captures each panel to
    // <dir>/panel-<index>.png using an in-process widget grab, which works
    // on Wayland where the X root grab comes back black.
    QDir().mkpath(dir);
    if (m_startupPage) {
        grab().save(QDir(dir).filePath("startup.png"));
        showWorkspace();
    }
    m_shotDir = dir;
    // MAGNITE_SCREENSHOT_SIDEBAR=collapsed shows the strip (not stored in Settings).
    if (qEnvironmentVariable("MAGNITE_SCREENSHOT_SIDEBAR") == "collapsed") m_sidebar->setCollapsed(true);
    // MAGNITE_SCREENSHOT_THEME=dark or =light shows that theme without storing it.
    if (const QString theme = qEnvironmentVariable("MAGNITE_SCREENSHOT_THEME"); theme == "dark" || theme == "light") {
        Theme::setDark(theme == "dark");
        m_sidebar->refreshIcons();
    }
    m_skipFade = true;
    m_background->setMotionEnabled(false);
    captureNextPanel(0);
}

void MainWindow::captureNextPanel(int index) {
    // After the panels, Models' other tab and the Downloads window: models-discover.png and models-downloads.png.
    if (index >= PanelCount + 2) {
        fprintf(stderr, "[screenshot] done\n");
        QCoreApplication::exit(0);
        return;
    }
    if (index == PanelCount) openModels(ModelsTab::Discover);
    else if (index == PanelCount + 1) openDownloads();
    else if (index == PanelModels) openModels(ModelsTab::Library);
    else switchPanel(index);
    // MAGNITE_SCREENSHOT_SETTINGS_CATEGORY picks which Settings page is captured.
    if (index == PanelSettings && qEnvironmentVariableIsSet("MAGNITE_SCREENSHOT_SETTINGS_CATEGORY"))
        m_settingsPanel->selectCategory(qEnvironmentVariableIntValue("MAGNITE_SCREENSHOT_SETTINGS_CATEGORY"));
    // MAGNITE_SCREENSHOT_STORAGE_TAB picks the Storage & privacy tab (0 Storage, 1 Files, 2 Account & privacy).
    if (index == PanelSettings && qEnvironmentVariableIsSet("MAGNITE_SCREENSHOT_STORAGE_TAB"))
        m_settingsPanel->selectStorageTab(qEnvironmentVariableIntValue("MAGNITE_SCREENSHOT_STORAGE_TAB"));
    // MAGNITE_SCREENSHOT_SETTINGS_FOCUS scrolls that Settings widget (by object name) into view.
    if (index == PanelSettings && qEnvironmentVariableIsSet("MAGNITE_SCREENSHOT_SETTINGS_FOCUS")) {
        const QString name = qEnvironmentVariable("MAGNITE_SCREENSHOT_SETTINGS_FOCUS");
        QTimer::singleShot(qBound(100, qEnvironmentVariable("MAGNITE_SCREENSHOT_DWELL_MS", "300").toInt() - 100, 30000), this, [this, name] {
            for (auto *scroll : m_settingsPanel->findChildren<QScrollArea *>())
                if (scroll->isVisible())
                    if (auto *target = scroll->findChild<QWidget *>(name)) scroll->ensureWidgetVisible(target, 0, 40);
        });
    }
    // MAGNITE_SCREENSHOT_DWELL_MS keeps each panel up long enough for its polled data to arrive.
    const int dwell = qBound(300, qEnvironmentVariable("MAGNITE_SCREENSHOT_DWELL_MS", "300").toInt(), 30000);
    QTimer::singleShot(dwell, this, [this, index]() {
        const QPixmap pm = index==PanelSettings ? m_settingsWindow->grab() : this->grab();
        const QString name = index == PanelCount ? QStringLiteral("models-discover")
                             : index == PanelCount + 1 ? QStringLiteral("models-downloads")
                                                       : QStringLiteral("panel-%1").arg(index);
        const QString path = QStringLiteral("%1/%2.png").arg(m_shotDir, name);
        if (!pm.save(path)) {
            fprintf(stderr, "[screenshot] FAIL: %s\n", qUtf8Printable(path));
            QCoreApplication::exit(1);
            return;
        }
        fprintf(stderr, "[screenshot] ok: %s\n", qUtf8Printable(path));
        captureNextPanel(index + 1);
    });
}

void MainWindow::savePanelSettings() {
    QSettings s;
    QList<BasePanel*> panels = {
        m_modelsPanel, m_trainingPanel, m_ragPanel, m_chatPanel, m_modelHubPanel,
    };
    for (auto *p : panels) {
        if (p)
            s.setValue(QString("panels/%1").arg(p->title()), p->settingsJson());
    }
}

void MainWindow::loadPanelSettings() {
    QSettings s;
    QList<BasePanel*> panels = {
        m_modelsPanel, m_trainingPanel, m_ragPanel, m_chatPanel, m_modelHubPanel,
    };
    for (auto *p : panels) {
        if (p)
            p->applySettingsJson(s.value(QString("panels/%1").arg(p->title()), p == m_chatPanel ? s.value("panels/Chat") : QVariant()).toString());
    }
}

void MainWindow::startBackend() {
    m_backend->start();
}

// The old process and its per-launch token are gone: drop in-flight requests.
void MainWindow::dropBackendConnection() {
    m_backendClient->setBaseUrl(QString());
    m_backendClient->abortAll();
    m_backendClient->setAuthToken(QString());
    m_chatPanel->refreshEngineStatus();
}

void MainWindow::offerGpuSetup() {
    // Never over the welcome screen or another dialog; the next report or launch asks instead.
    if (verificationRun() || m_startupPage || !Greeting::nameAsked() || QApplication::activeModalWidget() ||
        m_settingsWindow->isVisible() || m_downloadsWindow->isVisible() ||
        !m_backendClient->isReady() || !GpuSetupDialog::shouldAsk(QSettings(), m_runtimeReport)) return;
    QSettings().setValue("gpu/setupOffered", true);
    const auto report = m_runtimeReport;
    GpuSetupDialog dialog(this, report);
    if (dialog.exec() == QDialog::Accepted) m_settingsPanel->installGpuTraining(this, GpuSetupDialog::offer(report));
}

void MainWindow::restartBackendForRuntime() {
    if (!m_backendClient->isReady() || m_runtimeRestarting) return;
    auto *sheet = QApplication::activeModalWidget();
    QPointer<QWidget> owner = sheet ? sheet : this;
    if (m_appState->model() != AppState::Model::None && !Ui::confirmAction(owner, "Restart the local service?",
            "The loaded model will be unloaded. You can load it again after the restart. Your chats and files stay in place.",
            "Restart now")) return;
    m_runtimeRestarting = true;
    emit m_settingsPanel->runtimeMessage("Waiting for current requests to finish…");
    quiesceAndRestart(owner, 20);
}

// The same check as an update: refuses while training, downloads, workflows or replies are running.
void MainWindow::quiesceAndRestart(QPointer<QWidget> owner, int attempts) {
    m_backendClient->post("/updates/quiesce", {}, [this, owner, attempts](int status, const QJsonDocument &doc) {
        // The app's own short requests (hardware readings, lists) are waited out for up to ten seconds.
        if (status == 409 && attempts > 1 && doc.object().value("transient").toBool()) {
            QTimer::singleShot(500, this, [this, owner, attempts] { quiesceAndRestart(owner, attempts - 1); });
            return;
        }
        m_runtimeRestarting = false;
        if (status != 200) {
            // Without an answer the service may already have closed itself to new work.
            if (status <= 0) m_backendClient->post("/updates/resume", {}, [](int, const QJsonDocument &) {});
            emit m_settingsPanel->runtimeMessage("Restart the local service to finish.");
            const QString reason = doc.object().value("detail").toString("Could not confirm that the local service is idle. Try again when all work is finished.");
            if (verificationRun()) fprintf(stderr, "[restart] %s\n", qUtf8Printable(reason));
            else Ui::showNotice(owner ? owner.data() : this, "Restart postponed", reason);
            return;
        }
        m_settingsPanel->setRestarting(true);
        dropBackendConnection();
        setBackendState("starting", "Restarting");
        // When it is slow to stop, the normal recovery relaunches it as soon as it exits.
        if (m_backend->restart()) return;
        setBackendState("starting", "Reconnecting");
        if (!verificationRun()) Ui::showNotice(owner ? owner.data() : this, "Still shutting down",
            "The local service is finishing its work and restarts when it is done. If it does not come back, close and reopen Magnite Space.");
    });
}

void MainWindow::showWorkspace() {
    if (!m_startupPage) return;
    for (auto *button : m_startupWindowControls)
        m_workspaceHeader->layout()->addWidget(button);
    m_startupWindowControls.clear();
    m_startupPages->setCurrentIndex(0);
    m_startupPages->removeWidget(m_startupPage);
    m_startupPage->deleteLater();
    m_runtimeSetup = nullptr;
    m_startupPage = nullptr;
}

void MainWindow::onBackendStarted() {
    m_backendClient->setAuthToken(m_backend->apiToken());
    m_backendClient->setBaseUrl(m_backend->baseUrl());
    m_modelsPanel->setBackendClient(m_backendClient);
    m_libraryPanel->setBackendClient(m_backendClient);
    m_modelHubPanel->setBackendClient(m_backendClient);
    m_downloads->setBackendClient(m_backendClient);
    m_downloads->refreshPartials();
    m_trainingPanel->setBackendClient(m_backendClient);
    m_ragPanel->setBackendClient(m_backendClient);
    m_chatPanel->setBackendClient(m_backendClient);
    m_chatPanel->setAppState(m_appState);
    m_homePanel->refreshMachine();
    m_settingsPanel->refreshPackages();
    if(m_settingsWindow->isVisible())m_settingsPanel->refreshDetails();
    // A corrupt data file is set aside by the backend rather than stopping it; say so once.
    m_backendClient->get("/health", [this](int status, const QJsonDocument &doc) {
        if (status != 200) return;
        QStringList all;
        for (const QJsonValue &notice : doc.object().value("notices").toArray()) all << notice.toString();
        const QStringList fresh = m_notices.unseen(all);
        if (fresh.isEmpty()) return;
        if (verificationRun()) fprintf(stderr, "[notice] %s\n", qUtf8Printable(fresh.join(" | ")));
        else Ui::showNotice(this, "Magnite Space repaired its data files", fresh.join("\n\n"));
    });
    // onBackendStarted runs again after every automatic restart: connect each pair once only.
    connect(m_modelsPanel, &ModelsPanel::modelsChanged, m_chatPanel, &ChatPanel::refreshModels,
            Qt::UniqueConnection);
    connect(m_modelsPanel, &ModelsPanel::modelsChanged,
            m_trainingPanel, &TrainingPanel::refreshOptions, Qt::UniqueConnection);
    connect(m_trainingPanel, &TrainingPanel::trainingCompleted,
            m_libraryPanel, &LibraryPanel::refresh, Qt::UniqueConnection);
    connect(m_libraryPanel, &LibraryPanel::adapterActivated,
            m_chatPanel, &ChatPanel::refreshEngineStatus, Qt::UniqueConnection);
}

void MainWindow::openSystem() {
    if (!m_systemDialog) {
        m_systemDialog = new SystemDialog(this);
        connect(m_systemDialog, &SystemDialog::graphicsSettingsRequested, m_chatPanel, &ChatPanel::graphicsSettingsRequested);
    }
    m_systemDialog->setTelemetry(m_telemetry);
    if (m_backendClient->isReady())
        m_backendClient->get("/system/capabilities", [self = QPointer<MainWindow>(this)](int status, const QJsonDocument &doc) {
            if (self && status == 200) self->m_systemDialog->setCapabilities(doc.object());
        });
    m_systemDialog->show();
    m_systemDialog->raise();
    m_systemDialog->activateWindow();
}

void MainWindow::syncDownloadActivities() {
    // One activity per pending download; finished, failed and cancelled ones drop out.
    QSet<QString> pendingIds;
    for (const auto &item : m_downloads->pending()) {
        const QString id = "download:" + item.repo;
        pendingIds.insert(id);
        const bool running = item.state == DownloadManager::State::Running;
        m_appState->upsertActivity({id, "download", item.repo, DownloadManager::stateLabel(item.state),
                                    running ? int(item.progress) : -1});
    }
    for (const auto &activity : m_appState->activities())
        if (activity.kind == "download" && !pendingIds.contains(activity.id)) m_appState->removeActivity(activity.id);
    // Home's download card reads bytes, speed, the variant and time left of the active one.
    QJsonObject detail;
    if (const auto *item = m_downloads->activeItem()) {
        const double left = item->lastEtaSeconds >= 0 ? item->lastEtaSeconds
            : item->bytesPerSecond > 0 && item->bytesTotal > item->bytesDone ? (item->bytesTotal - item->bytesDone) / item->bytesPerSecond : -1;
        detail = {{"id", "download:" + item->repo}, {"bytes_done", double(item->bytesDone)}, {"bytes_total", double(item->bytesTotal)},
                  {"bytes_per_second", item->bytesPerSecond}, {"file", item->file}, {"eta_seconds", left}};
    }
    if (m_homePanel) m_homePanel->setDownloadDetail(detail);
}

void MainWindow::onBackendDataDirInUse() {
    const QString msg = "Magnite Space is already running. Another Magnite Space window is using your data folder; "
                        "switch to it, or quit it and open Magnite Space again.";
    m_backendClient->abortAll();
    m_backendClient->setBaseUrl(QString());
    m_backendClient->setAuthToken(QString());
    showWorkspace();
    setBackendState("error", "Already running");
    if (m_selfTest) fprintf(stderr, "[selftest] backend error: %s\n", qUtf8Printable(msg));
    else Ui::showNotice(this, "Magnite Space is already running", msg);
}

void MainWindow::onBackendError(QProcess::ProcessError error) {
    QString msg;
    switch (error) {
        case QProcess::FailedToStart:
            msg = "Backend failed to start. Is Python installed?";
            break;
        case QProcess::Crashed:
            msg = "Backend crashed.";
            break;
        default:
            msg = "Backend error.";
    }
    m_backendClient->abortAll();
    m_backendClient->setBaseUrl(QString());
    m_backendClient->setAuthToken(QString());
    showWorkspace();
    m_chatPanel->refreshEngineStatus();
    setBackendState("error", msg);
    m_settingsPanel->refreshDetails();
    if (m_selfTest) fprintf(stderr, "[selftest] backend error: %s\n", qUtf8Printable(msg));
    else Ui::showNotice(this, "Backend Error", msg);
}

void MainWindow::showToast(const QString &message, const QString &tone, const QString &action,
                           std::function<void()> onAction) {
    // With Downloads open the outcome is already in front of the user, in its list.
    const bool error = tone == "error", attention = tone == "attention";
    if (!attention && m_downloadsWindow->isVisible() && isActiveWindow()) return;
    // Settings > Notifications can turn off completion toasts; problems, and work waiting for an answer, always show.
    if (!error && !attention && !QSettings().value("notifications/inApp", true).toBool()) return;
    if (!m_toast) {
        // A direct child of the window: a stacked page would raise itself above it on every switch.
        m_toast = new FloatingPanel(this);
        m_toast->setObjectName("appToast");
        m_toast->setAccessibleName("Notification");
        auto *row = new QHBoxLayout(m_toast);
        const int inset = FloatingPanel::shadowMargin() + FloatingPanel::padding;
        row->setContentsMargins(inset + 8, inset + 4, inset + 4, inset + 4);
        row->setSpacing(10);
        m_toastIcon = new QLabel(m_toast);
        m_toastIcon->setFixedSize(16, 16);
        row->addWidget(m_toastIcon, 0, Qt::AlignTop);
        m_toastText = new QLabel(m_toast);
        m_toastText->setObjectName("appToastText");
        m_toastText->setWordWrap(true);
        m_toastText->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row->addWidget(m_toastText, 1);
        m_toastAction = new Button({}, m_toast);
        m_toastAction->setAutoDefault(false);
        connect(m_toastAction, &QPushButton::clicked, this, [this] {
            m_toast->hide();
            if (m_toastCallback) m_toastCallback();
        });
        row->addWidget(m_toastAction, 0, Qt::AlignVCenter);
        auto *close = new Button(m_toast);
        close->setObjectName("hubViewDetails");
        close->setProperty("themeIcon", "window-close");
        close->setIcon(Theme::coloredIcon("window-close", QColor(Theme::textSecondary())));
        close->setIconSize(QSize(14, 14));
        close->setFixedSize(28, 28);
        close->setToolTip("Dismiss");
        close->setAccessibleName("Dismiss notification");
        connect(close, &QPushButton::clicked, m_toast, &QWidget::hide);
        row->addWidget(close, 0, Qt::AlignVCenter);
        m_toastTimer = new QTimer(m_toast);
        m_toastTimer->setSingleShot(true);
        connect(m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);
    }
    m_toastText->setProperty("tone", tone);
    m_toastText->style()->unpolish(m_toastText);
    m_toastText->style()->polish(m_toastText);
    m_toastText->setText(message);
    const QString icon = error || attention ? "info" : tone == "ok" ? "check" : "download";
    m_toastIcon->setProperty("themeIcon", icon);
    m_toastIcon->setPixmap(Theme::iconPixmap(icon, QColor(error ? Theme::statusError() : tone == "ok" ? Theme::statusSuccess() : Theme::textSecondary()),
                                             16, devicePixelRatioF()));
    m_toastAction->setText(action);
    m_toastAction->setVisible(!action.isEmpty() && onAction);
    m_toastCallback = std::move(onAction);
    placeToast();
    m_toast->show();
    m_toast->raise();
    // Errors stay longer so they can be read; hovering is not needed to keep them.
    m_toastTimer->start(error || attention ? 12000 : 6000);
}

void MainWindow::openStorageSettings(int tab) {
    m_settingsPanel->selectCategory(4);   // Storage & privacy
    m_settingsPanel->selectStorageTab(tab);
    switchPanel(PanelSettings);
}

void MainWindow::openHubSignIn() { openStorageSettings(2); }   // Account & privacy holds the Hugging Face account

void MainWindow::placeToast() {
    if (!m_toast || !centralWidget()) return;
    const QRect area = centralWidget()->geometry();
    const int width = qMin(460, area.width() - 32);
    m_toast->setFixedWidth(width);
    m_toast->adjustSize();
    const int margin = 20 - FloatingPanel::shadowMargin();
    m_toast->move(area.right() - width - margin, area.bottom() - m_toast->height() - margin);
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    if (m_toast && m_toast->isVisible()) placeToast();
}

void MainWindow::notifyCompletion(const QString &kind,bool success,bool preview) {
    if(!preview && (verificationRun() || isActiveWindow() || m_settingsWindow->isActiveWindow()))return;
    if(!preview && !QSettings().value("notifications/"+kind,true).toBool())return;
    const QString title=kind=="training"?(success?"Training finished":"Training needs attention"):(success?"Model download finished":"Model download needs attention");
    const QString message=preview?"Test notification — your workspace is ready.":title;
    const bool sound=QSettings().value("notifications/sound",false).toBool();
#ifdef MAGNITE_DESKTOP_DBUS
    QDBusInterface service("org.freedesktop.Notifications","/org/freedesktop/Notifications","org.freedesktop.Notifications",QDBusConnection::sessionBus());
    if(service.isValid()) {
        QVariantMap hints;hints.insert("suppress-sound",!sound);if(sound)hints.insert("sound-name","complete");
        const auto name = QApplication::applicationDisplayName();
        const QList<QVariant> args={name,uint(0),QString(),name,message,QStringList(),hints,int(8000)};
        auto *watcher=new QDBusPendingCallWatcher(service.asyncCallWithArgumentList("Notify",args),this);
        connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,preview](QDBusPendingCallWatcher *pending){
            QDBusPendingReply<uint> reply=*pending;
            if(reply.isError()&&preview)Ui::showNotice(m_settingsWindow,"Notifications unavailable","The desktop notification service rejected the request. Check your system notification settings.");
            pending->deleteLater();
        });return;
    }
#endif
    if(!QSystemTrayIcon::isSystemTrayAvailable() || !QSystemTrayIcon::supportsMessages()) {
        if(preview)Ui::showNotice(m_settingsWindow,"Notifications unavailable","This desktop session does not provide notifications. Completion status remains available in the relevant panel.");
        return;
    }
    m_notificationTray->show();
    m_notificationTray->showMessage(QApplication::applicationDisplayName(),message,success?QSystemTrayIcon::Information:QSystemTrayIcon::Warning,8000);
    if(sound)QApplication::beep();
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if(event->type()==QEvent::ApplicationPaletteChange && m_sidebar) {
        m_sidebar->refreshIcons();
        syncNavButtons();
    }
}
