#include "panels/librarypanel.h"
#include "widgets/clickfeedback.h"
#include "widgets/brandmark.h"
#include <QShortcut>
#include "mainwindow.h"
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
#include "download_manager.h"
#include "widgets/floatingpanel.h"
#include "widgets/button.h"
#include <QFontMetrics>
#include <QRegularExpression>
#include <QResizeEvent>
#include "panels/trainingpanel.h"
#include "panels/trainingrunpanel.h"
#include "panels/ragpanel.h"
#include "testing/ragparams_tests.h"
#include "panels/adapterspanel.h"
#include "panels/chatpanel.h"
#include "panels/chatbubble.h"
#include "widgets/attachmenttray.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintpreview.h"
#include "panels/chathistorycontroller.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "widgets/chathistorylist.h"
#include "widgets/sidebar.h"
#include "widgets/sidebarstate.h"
#include "widgets/namedialog.h"
#include "panels/settingspanel.h"
#include "panels/docspanel.h"
#include "widgets/settingswindow.h"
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
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QHideEvent>
#include <QPainter>
#include <QPdfWriter>
#include <QShowEvent>
#include <QEasingCurve>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QDoubleSpinBox>
#include <QRandomGenerator>
#include "panels/chatbubble.h"
#include "widgets/overviewtile.h"
#include "widgets/confirmation.h"
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QVariant>
#include <QSaveFile>

#include <memory>

namespace {
class ConnectingDots : public QWidget {
public:
    explicit ConnectingDots(QWidget *parent) : QWidget(parent) {
        setFixedSize(20, 20);
        connect(&m_timer, &QTimer::timeout, this, [this] { update(); });
    }

protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        if (!QSettings().value("appearance/studio3ReducedMotion", false).toBool()) {
            m_elapsed.start();
            m_timer.start(33);
        }
    }

    void hideEvent(QHideEvent *event) override {
        m_timer.stop();
        QWidget::hideEvent(event);
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(width() / 2.0, height() / 2.0);
        if (m_timer.isActive()) painter.rotate(360.0 * (m_elapsed.elapsed() % 1200) / 1200.0);
        painter.setPen(Qt::NoPen);
        for (qreal opacity : {1.0, 0.75, 0.5}) {
            painter.setOpacity(opacity);
            painter.setBrush(QColor(Theme::accentPrimary()));
            painter.drawEllipse(QPointF(0, -6), 2.2, 2.2);
            painter.rotate(120);
        }
    }

private:
    QTimer m_timer;
    QElapsedTimer m_elapsed;
};

// Runs that must never touch the user's real chats or ask questions.
bool verificationRun() {
    const auto args = QCoreApplication::arguments();
    return args.contains("--selftest") || args.contains("--screenshot") || args.contains("--ui-check");
}
}  // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_stack(new QStackedWidget(this))
    , m_backend(new BackendManager(this))
    , m_backendClient(new BackendClient(this))
    , m_updater(new UpdateManager(this))
    , m_modelsPanel(nullptr)
    , m_trainingPanel(nullptr)
    , m_ragPanel(nullptr)
    , m_adaptersPanel(nullptr)
    , m_chatPanel(nullptr)
    , m_settingsPanel(nullptr)
    , m_statusPill(nullptr)
    , m_skipFade(false)
    , m_selfTest(QCoreApplication::arguments().contains("--selftest"))
{
    setupUi();
    setWindowTitle(QApplication::applicationDisplayName());
    setWindowIcon(BrandMark::icon());
    resize(1280, 820);
    setMinimumSize(Theme::minWindowWidth(), Theme::minWindowHeight());

    auto finishStartup = [this] {
        if (!m_startupPage || !m_backendClient->isReady()) return;
        showWorkspace();
        if (!verificationRun()) QTimer::singleShot(0, this, &MainWindow::askForNameIfNeeded);
    };
    auto *startupTimeout = new QTimer(this);
    startupTimeout->setSingleShot(true);
    startupTimeout->setInterval(4000);
    connect(startupTimeout, &QTimer::timeout, this, finishStartup);
    connect(m_modelHubPanel, &ModelHubPanel::searchFinished, this, [startupTimeout, finishStartup] {
        if (!startupTimeout->isActive()) return;
        startupTimeout->stop();
        finishStartup();
    });
    connect(m_backend, &BackendManager::started, this, [this, startupTimeout] {
        if (m_startupPage) {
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
        // The old process and its per-launch token are gone: drop in-flight requests, show it, no dialog.
        m_backendClient->abortAll();
        m_backendClient->setBaseUrl(QString());
        m_backendClient->setAuthToken(QString());
        m_chatPanel->refreshEngineStatus();
        setPillState("starting", "Reconnecting");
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
    const bool verification = m_selfTest || args.contains("--ui-check") || args.contains("--screenshot");
    if (!verification && QSettings().value("updates/checkOnStartup", true).toBool())
        QTimer::singleShot(5000, m_updater, &UpdateManager::check);
}

void MainWindow::setSelfTestMode(bool enabled) {
    m_selfTest = enabled;
    m_backend->setAutoRestart(!enabled);   // a self-test must fail on a crash, not recover from it
}

MainWindow::~MainWindow() {
    m_settingsWindow->hide();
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
    auto *mainLayout = new QHBoxLayout(central);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // ---- Left menu ----
    QList<Sidebar::NavItem> workspaces{{"Model hub", "search", PanelHub},
                                    {"Library", "box", PanelModels},
                                    {"Training", "graduation-cap", PanelTraining}};
    if (Features::blueprintsAndTools) workspaces.append({"Blueprints", "layers", PanelBlueprints});
    workspaces.append({"Docs", "file-text", PanelDocs});
    m_sidebar = new Sidebar(workspaces, {"Settings", "settings", PanelSettings}, PanelChat);
    m_history = m_sidebar->history();
    connect(m_sidebar, &Sidebar::panelRequested, this, &MainWindow::switchPanel);

    auto *mode = new QPushButton(central);
    m_themeButton=mode;
    mode->setObjectName("themeToggle");
    mode->setCheckable(true);
    mode->setChecked(Theme::isDark());
    mode->setFixedSize(32, 32);
    mode->setIconSize(QSize(16, 16));
    mode->setCursor(Qt::PointingHandCursor);
    syncThemeButton();
    connect(mode, &QPushButton::toggled, this, [this, mode](bool dark) {
        Theme::setDark(dark, true);
        QSettings().setValue("appearance/studio3Dark", dark);
        QSettings().setValue("appearance/themeMode", dark?"dark":"light");
        syncThemeButton();
        m_sidebar->refreshIcons();
    });

    // Quiet, non-interactive service status; details are available on hover.
    auto *connection = new QFrame(central);
    connection->setObjectName("connectionStatus");
    connection->setFixedHeight(28);
    connection->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto *connectionLayout = new QHBoxLayout(connection);
    connectionLayout->setContentsMargins(10, 0, 10, 0);
    connectionLayout->setSpacing(7);
    m_connectionDot = new QLabel(connection);
    m_connectionDot->setObjectName("connectionDot");
    m_connectionDot->setFixedSize(6, 6);
    m_statusPill = new QLabel(connection);
    m_statusPill->setObjectName("statusPill");
    connectionLayout->addWidget(m_connectionDot);
    connectionLayout->addWidget(m_statusPill);
    setPillState("starting", "Connecting");

    connect(m_backend, &BackendManager::started, this, [this]() {
        setPillState("ok", "Connected");
    });
    connect(m_backend, &BackendManager::errorOccurred, this,
            [this](QProcess::ProcessError) {
        setPillState("err", "Unavailable");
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
    m_ragPanel = new RagPanel();
    m_adaptersPanel = new AdaptersPanel();
    m_adaptersPanel->useLibraryWorkspace();
    m_libraryPanel = new LibraryPanel(m_modelsPanel, m_adaptersPanel);
    m_chatPanel = new ChatPanel();
    m_chatPanel->setKnowledgePanel(m_ragPanel);
    connect(m_chatPanel, &ChatPanel::adaptersRequested, this, [this] { switchPanel(PanelAdapters); });
    // Switched-off builds never create the Blueprint surfaces, so nothing calls
    // their (unmounted) backend routes; Conversation keeps only ordinary chat.
    if (Features::blueprintsAndTools) setUpBlueprints();
    // Verification runs keep their chats in a throwaway folder unless a data folder was chosen explicitly.
    m_chatTemp = verificationRun() && qEnvironmentVariableIsEmpty("MAGNITE_HOME") ? std::make_unique<QTemporaryDir>() : nullptr;
    m_chatStore = new ChatStore(m_chatTemp ? m_chatTemp->path() + "/chats" : ChatStore::defaultDir(), this);
    m_chatPanel->setChatStore(m_chatStore);
    m_libraryPanel->setChatStore(m_chatStore);
    connect(m_libraryPanel, &LibraryPanel::openChatRequested, this, [this](const QString &id) {
        if (m_chatPanel->openChat(id)) switchPanel(PanelChat);
    });
    m_historyController = new ChatHistoryController(m_chatStore, m_chatPanel, m_history, this, this);
    m_history->setProjectLookup([this](const QString &id) { return m_libraryPanel->chatProjects(id); });
    connect(m_libraryPanel, &LibraryPanel::organizationChanged, m_historyController, &ChatHistoryController::refresh);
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

    connect(m_modelsPanel,&ModelsPanel::workspaceRequested,this,&MainWindow::switchPanel);
    connect(m_modelsPanel, &ModelsPanel::hubRequested, this, [this] { switchPanel(PanelHub); });
    connect(m_modelsPanel, &ModelsPanel::modelsChanged, m_modelHubPanel, &ModelHubPanel::refreshLocalState);

    connect(m_modelsPanel,&ModelsPanel::loadRequested,this,[this](const QString &id) {
        switchPanel(PanelChat);
        m_chatPanel->loadModel(id);
    });
    m_stack->addWidget(m_libraryPanel);
    m_stack->addWidget(m_trainingPanel);
    m_stack->addWidget(new QWidget); // Legacy Knowledge index opens the Conversation drawer.
    m_stack->addWidget(new QWidget); // Preserve the existing workspace indices.
    m_stack->addWidget(m_chatPanel);
    m_docsPanel = new DocsPanel;
    m_stack->addWidget(m_docsPanel);
    m_stack->addWidget(m_modelHubPanel);
    if (m_blueprintPanel) m_stack->addWidget(m_blueprintPanel);
    else m_stack->addWidget(new QWidget); // Keep PanelBlueprints' index stable.
    // Downloads opens as a large window above the workspace, like Settings.
    m_downloadsWindow = new SettingsWindow(m_downloadsPanel, "Downloads", "downloadsWindow", this);
    connect(m_downloadsPanel, &DownloadsPanel::browseRequested, this, [this] { m_downloadsWindow->reject(); switchPanel(PanelHub); });
    connect(m_downloadsPanel, &DownloadsPanel::openRepository, this, [this](const QString &repo) {
        m_downloadsWindow->reject();
        switchPanel(PanelHub);
        m_modelHubPanel->revealRepository(repo);
    });
    connect(m_modelHubPanel, &ModelHubPanel::downloadsRequested, this, [this] { switchPanel(PanelDownloads); });
    connect(m_libraryPanel, &LibraryPanel::downloadsRequested, this, [this] { switchPanel(PanelDownloads); });
    connect(m_downloads, &DownloadManager::finished, this, [this](const QString &repo, bool success, const QString &message) {
        const auto *item = m_downloads->find(repo);
        const bool cancelled = item && item->state == DownloadManager::State::Cancelled;
        if (success) {
            showToast(QString("%1 downloaded.").arg(repo), "ok", "Open", [this, repo] {
                switchPanel(PanelHub);
                m_modelHubPanel->revealRepository(repo);
            });
        } else {
            showToast(cancelled ? QString("Download of %1 cancelled.").arg(repo)
                                : QString("Download of %1 failed: %2").arg(repo, message),
                      "error", cancelled ? "Downloads" : "Retry", [this, repo, cancelled] {
                if (cancelled) switchPanel(PanelDownloads);
                else m_downloads->enqueue(repo);
            });
        }
    });
    connect(m_downloads, &DownloadManager::notice, this, [this](const QString &message, bool error) {
        showToast(message, error ? "error" : QString(), "Downloads", [this] { switchPanel(PanelDownloads); });
    });
    connect(m_downloads, &DownloadManager::changed, this, [this] {
        const int count = m_downloads->pendingCount();
        m_libraryPanel->setDownloadBadge(count > 0 ? QString::number(count) : QString());
        updateDownloadIndicator();
    });
    connect(m_modelHubPanel, &ModelHubPanel::loadRequested, this, [this](const QString &id) {
        switchPanel(PanelChat);
        m_chatPanel->loadModel(id);
    });
    connect(m_trainingPanel, &TrainingPanel::adapterTryRequested, this, [this](const QString &id, const QString &name) {
        switchPanel(PanelChat);
        m_chatPanel->tryAdapter(id, name);
    });
    // The Adapters page shows which adapter is active.
    connect(m_chatPanel, &ChatPanel::modelLoaded, m_adaptersPanel, &AdaptersPanel::refresh);
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_modelsPanel, &ModelsPanel::refresh);
    connect(m_modelsPanel, &ModelsPanel::modelImported, m_libraryPanel, [this](const QString &name) {
        m_libraryPanel->recordActivity(name, "Import", "Completed");
    });
    connect(m_modelsPanel, &ModelsPanel::modelRemoved, m_libraryPanel, [this](const QString &id) {
        m_libraryPanel->recordActivity(id, "Removal", "Completed");
    });
    connect(m_adaptersPanel, &AdaptersPanel::adapterActivity, m_libraryPanel,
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
    connect(m_libraryPanel, &LibraryPanel::retryDownload, this, [this](const QString &repo) {
        switchPanel(PanelHub);
        m_modelHubPanel->revealRepository(repo);
    });
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_chatPanel, &ChatPanel::refreshModels);
    connect(m_modelHubPanel, &ModelHubPanel::modelsChanged, m_trainingPanel, &TrainingPanel::refreshOptions);
    connect(m_modelHubPanel, &ModelHubPanel::downloadFinished, this, [this](bool success) { notifyCompletion("downloads", success); });
    connect(m_docsPanel, &DocsPanel::focusModeChanged, this, [this](bool focus){
        m_sidebar->setVisible(!(m_stack->currentWidget()==m_docsPanel && focus));
    });
    m_settingsWindow=new SettingsWindow(m_settingsPanel,this);
    m_settingsPanel->setBackendClient(m_backendClient);
    m_settingsPanel->setChatContext(m_chatStore,m_chatPanel);
    m_settingsPanel->setRuntimeLogs([this]{return m_backend->recentLogs();});
    connect(m_settingsPanel,&SettingsPanel::modelsRequested,this,[this]{m_settingsWindow->accept();switchPanel(PanelModels);});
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

    connect(m_settingsPanel,&SettingsPanel::settingsChanged,this,[this,mode]{
        QSignalBlocker block(mode);mode->setChecked(Theme::isDark());syncThemeButton();m_sidebar->refreshIcons();
    });
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, this, &MainWindow::savePanelSettings);
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, m_chatPanel, &ChatPanel::reloadContextSettings);
    connect(m_settingsPanel, &SettingsPanel::settingsChanged, this, [this]() {
        if (m_backendClient->isReady()) {
            m_backendClient->post("/inference/settings",
                QJsonObject{{"engine_override", QSettings().value("engine/override", 0).toInt()}},
                [this](int status, const QJsonDocument &) {
                    if (status != 200) onBackendError(QProcess::UnknownError);
                });
        }
    });

    auto *workspace = new QWidget(central);
    auto *workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0,0,0,0);
    workspaceLayout->setSpacing(0);
    auto *bar = new QFrame(workspace);
    bar->setObjectName("workspaceBar");
    bar->setFixedHeight(52);
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(16,0,16,0);
    auto *breadcrumb = new QLabel("LOCAL WORKSPACE   /   Intelligence, on your terms.",bar);
    breadcrumb->setObjectName("cardMeta");
    breadcrumb->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    breadcrumb->setToolTip(breadcrumb->text());
    barLayout->addWidget(breadcrumb, 1);
    barLayout->setSpacing(12);
    // Shown only while a model downloads or waits: progress at a glance, and the Downloads window.
    m_downloadIndicator = new Button(bar);
    m_downloadIndicator->setObjectName("downloadIndicator");
    m_downloadIndicator->setFlat(true);
    m_downloadIndicator->setProperty("themeIcon", "download");
    m_downloadIndicator->setIcon(Theme::coloredIcon("download", QColor(Theme::textSecondary()), 16));
    m_downloadIndicator->setIconSize(QSize(16, 16));
    m_downloadIndicator->setCursor(Qt::PointingHandCursor);
    m_downloadIndicator->hide();
    connect(m_downloadIndicator, &QPushButton::clicked, this, [this] { switchPanel(PanelDownloads); });
    barLayout->addWidget(m_downloadIndicator);
    barLayout->addWidget(connection);
    auto *separator = new QFrame(bar);
    separator->setObjectName("headerDivider");
    separator->setFixedSize(1, 16);
    barLayout->addWidget(separator);
    barLayout->addWidget(mode);
    WindowChrome::attachMainWindow(this, bar);
    workspaceLayout->addWidget(bar);
    m_background = new StudioCanvas(workspace);
    auto *canvasLayout = new QVBoxLayout(m_background);
    canvasLayout->setContentsMargins(0,0,0,0);
    m_workspacePages=new QStackedWidget(this);
    m_runPanel=new TrainingRunPanel();
    m_workspacePages->addWidget(m_stack); m_workspacePages->addWidget(m_runPanel);
    auto openRun=[this](const QString &id) {
        m_runReturnPanel=m_stack->currentIndex();
        m_workspacePages->setCurrentWidget(m_runPanel); m_runPanel->openRun(id);
    };
    connect(m_trainingPanel,&TrainingPanel::runDetailsRequested,this,openRun);
    connect(m_adaptersPanel,&AdaptersPanel::runDetailsRequested,this,openRun);
    connect(m_runPanel,&TrainingRunPanel::backRequested,this,[this] { switchPanel(m_runReturnPanel); });
    canvasLayout->addWidget(m_workspacePages);
    workspaceLayout->addWidget(m_background,1);
    mainLayout->addWidget(workspace, 1);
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

        auto *brand = new BrandLockup(380, m_startupPage);
        layout->addStretch(1);
        layout->addWidget(brand, 0, Qt::AlignHCenter);
        layout->addStretch(1);

        auto *footer = new QWidget(m_startupPage);
        auto *footerLayout = new QHBoxLayout(footer);
        footerLayout->setContentsMargins(0, 0, 0, 28);
        footerLayout->setSpacing(8);
        auto *progress = new ConnectingDots(footer);
        auto *status = new QLabel(tr("Connecting…"), footer);
        status->setObjectName("startupStatus");
        status->setAccessibleName(tr("Connecting to the local backend"));
        footerLayout->addWidget(progress);
        footerLayout->addWidget(status);
        layout->addWidget(footer, 0, Qt::AlignHCenter);

        m_startupPages->addWidget(m_startupPage);
        m_startupPages->setCurrentWidget(m_startupPage);
    }
    new ClickFeedback(this);

    m_stack->setCurrentIndex(PanelHub);
    m_sidebar->setCurrentPanel(m_stack->currentIndex());
}

void MainWindow::setUpBlueprints() {
    auto *blueprintPreview = new BlueprintPreview(*m_backendClient, this);
    m_blueprintPanel = new BlueprintPanel(blueprintPreview);
    auto *toolMode = new ConversationRunPanel(blueprintPreview, ConversationRunPanel::Mode::Tool);
    auto *blueprintMode = new ConversationRunPanel(blueprintPreview, ConversationRunPanel::Mode::Blueprint);
    m_chatPanel->setRunPanels(toolMode, blueprintMode);
    connect(m_modelsPanel, &ModelsPanel::modelsChanged, blueprintPreview, &BlueprintPreview::refreshOptions);
    connect(m_blueprintPanel, &BlueprintPanel::chatRequested, this, [this] { switchPanel(PanelChat); });
    for (auto *mode : {toolMode, blueprintMode}) {
        connect(mode, &ConversationRunPanel::runRequested, this, [this](const QString &id) {
            m_blueprintPanel->openRun(id);
            switchPanel(PanelBlueprints);
        });
    }
    connect(blueprintMode, &ConversationRunPanel::libraryRequested, this, [this] {
        m_blueprintPanel->showLibrary();
        switchPanel(PanelBlueprints);
    });
    connect(m_blueprintPanel, &BlueprintPanel::conversationRequested, this, [this](const QString &id) {
        switchPanel(PanelChat);
        m_chatPanel->showBlueprint(id);
    });
}

void MainWindow::switchPanel(int index) {
    if (m_startupPage) return;
    if (index == PanelBlueprints && !m_blueprintPanel) index = PanelChat;
    if (index == PanelRag) {
        m_chatPanel->showKnowledge();
        index = PanelChat;
    }
    if (index == PanelAdapters) {
        m_libraryPanel->showAdapters();
        index = PanelModels;
    }
    if(index==PanelSettings) {
        if(m_downloadsWindow->isVisible())m_downloadsWindow->reject();
        m_sidebar->setCurrentPanel(m_stack->currentIndex());
        m_settingsWindow->openSettings();return;
    }
    if(index==PanelDownloads) {
        if(m_settingsWindow->isVisible())m_settingsWindow->reject();
        m_sidebar->setCurrentPanel(m_stack->currentIndex());
        m_downloadsWindow->openWindow();return;
    }
    if(index<0 || index>=m_stack->count())return;
    if(m_settingsWindow->isVisible())m_settingsWindow->reject();
    if(m_downloadsWindow->isVisible())m_downloadsWindow->reject();
    // Persist whichever panel we're leaving, then show the new one. The nav
    // buttons mirror the active panel (also on programmatic switches, e.g.
    // selftest), then the incoming panel crossfades in.
    const bool fade = panelFadeWanted() && m_workspacePages->currentWidget() == m_stack && m_stack->currentIndex() != index;
    QPixmap outgoing;
    if (fade) {
        if (m_panelFade) delete m_panelFade.data();   // a quick second switch fades from what is on screen now
        outgoing = m_stack->grab();
    }
    m_workspacePages->setCurrentWidget(m_stack);
    m_stack->setCurrentIndex(index);
    m_sidebar->setVisible(!(index==PanelDocs && m_docsPanel->focusMode()));
    m_sidebar->setCurrentPanel(index);
    startPanelFade(outgoing);
    savePanelSettings();
}

void MainWindow::askForNameIfNeeded() {
    if (Greeting::nameAsked()) return;
    NameDialog dialog(Greeting::accountNameSuggestion(), this);
    if (dialog.exec() == QDialog::Accepted) Greeting::setUserName(dialog.name());
    Greeting::setNameAsked(true);   // Save and Skip both end the question for good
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

void MainWindow::setPillState(const char *state, const QString &text) {
    m_statusPill->setText(text);
    const QString detail = QString::fromLatin1(state) == "ok"
        ? "Magnite Space’s local service is connected.\n" + m_backend->baseUrl()
        : QString::fromLatin1(state) == "err"
            ? "Magnite Space’s local service is unavailable. Check the backend error for details."
            : text == "Reconnecting"
                ? "Magnite Space’s local service stopped unexpectedly. Reconnecting…"
                : "Starting Magnite Space’s local service…";
    m_statusPill->parentWidget()->setToolTip(detail);
    m_statusPill->setAccessibleName("Local service: " + text);
    m_connectionDot->setProperty("state", state);
    m_connectionDot->style()->unpolish(m_connectionDot);
    m_connectionDot->style()->polish(m_connectionDot);
    m_connectionDot->update();
    m_statusPill->setProperty("state", state);
    m_statusPill->style()->unpolish(m_statusPill);
    m_statusPill->style()->polish(m_statusPill);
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
    // MAGNITE_SCREENSHOT_THEME=dark shows the dark theme without storing it.
    if (qEnvironmentVariable("MAGNITE_SCREENSHOT_THEME") == "dark") {
        Theme::setDark(true);
        if(m_themeButton) {
            QSignalBlocker block(m_themeButton);
            m_themeButton->setChecked(true);
        }
        syncThemeButton();
        m_sidebar->refreshIcons();
    }
    m_skipFade = true;
    m_background->setMotionEnabled(false);
    captureNextPanel(0);
}

void MainWindow::captureNextPanel(int index) {
    if (index >= PanelCount) {
        fprintf(stderr, "[screenshot] done\n");
        QCoreApplication::exit(0);
        return;
    }
    switchPanel(index);
    // MAGNITE_SCREENSHOT_SETTINGS_CATEGORY picks which Settings page is captured.
    if (index == PanelSettings && qEnvironmentVariableIsSet("MAGNITE_SCREENSHOT_SETTINGS_CATEGORY"))
        m_settingsPanel->selectCategory(qEnvironmentVariableIntValue("MAGNITE_SCREENSHOT_SETTINGS_CATEGORY"));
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
        const QPixmap pm = index==PanelSettings ? m_settingsWindow->grab() : index==PanelDownloads ? m_downloadsWindow->grab() : this->grab();
        const QString path = QStringLiteral("%1/panel-%2.png").arg(m_shotDir).arg(index);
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

void MainWindow::showWorkspace() {
    if (!m_startupPage) return;
    for (auto *button : m_startupWindowControls)
        m_workspaceHeader->layout()->addWidget(button);
    m_startupWindowControls.clear();
    m_startupPages->setCurrentIndex(0);
    m_startupPages->removeWidget(m_startupPage);
    m_startupPage->deleteLater();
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
    m_runPanel->setBackendClient(m_backendClient);
    m_ragPanel->setBackendClient(m_backendClient);
    m_adaptersPanel->setBackendClient(m_backendClient);
    m_chatPanel->setBackendClient(m_backendClient);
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
            m_adaptersPanel, &AdaptersPanel::refresh, Qt::UniqueConnection);
    connect(m_adaptersPanel, &AdaptersPanel::adapterActivated,
            m_chatPanel, &ChatPanel::refreshEngineStatus, Qt::UniqueConnection);
}

void MainWindow::onBackendDataDirInUse() {
    const QString msg = "Magnite Space is already running. Another Magnite Space window is using your data folder; "
                        "switch to it, or quit it and open Magnite Space again.";
    m_backendClient->abortAll();
    m_backendClient->setBaseUrl(QString());
    m_backendClient->setAuthToken(QString());
    showWorkspace();
    setPillState("error", "Already running");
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
    setPillState("error", msg);
    m_settingsPanel->refreshDetails();
    if (m_selfTest) fprintf(stderr, "[selftest] backend error: %s\n", qUtf8Printable(msg));
    else Ui::showNotice(this, "Backend Error", msg);
}

void MainWindow::runSelfTest() {
    auto failCount = std::make_shared<int>(0);

    // A QTimer-gated sequence so async backend checks can complete before exit.
    QTimer::singleShot(0, this, [this, failCount]() {
        const auto finish = [this, failCount]() {
            fprintf(stderr, "[selftest] %s (%d failures)\n",
                    *failCount == 0 ? "PASS" : "FAIL", *failCount);
            fflush(stderr);
            QCoreApplication::exit(*failCount == 0 ? 0 : 1);
        };

        auto checkC = [failCount](bool ok, const char *name) {
            if (!ok) ++(*failCount);
            fprintf(stderr, "[selftest] %s %s\n", ok ? "ok:" : "FAIL:", name);
        };

#ifdef Q_OS_MACOS
        checkC(!windowFlags().testFlag(Qt::FramelessWindowHint) &&
               !findChild<QPushButton *>("windowClose") && !findChild<QPushButton *>("windowMinimize") &&
               !findChild<QPushButton *>("windowMaximize"), "main window keeps native macOS window controls");
#else
        checkC(windowFlags().testFlag(Qt::FramelessWindowHint) &&
               findChild<QPushButton *>("windowClose") && findChild<QPushButton *>("windowMinimize") &&
               findChild<QPushButton *>("windowMaximize"), "main window uses app-owned window controls");
#endif
        auto *mode = findChild<QPushButton *>("themeToggle");
        const bool initialDark = Theme::isDark();
        checkC(mode->text().isEmpty() && !mode->icon().isNull() && !mode->accessibleName().isEmpty() &&
               mode->toolTip() == mode->accessibleName(), "theme button is icon-only with a spoken name");
        mode->click();
        checkC(mode->text().isEmpty() && !mode->icon().isNull() &&
               mode->accessibleName() == (Theme::isDark() ? "Switch to light mode" : "Switch to dark mode"),
               "theme button icon and name follow the mode");
        checkC(Theme::isDark() != initialDark &&
               QSettings().value("appearance/studio3Dark").toBool() == Theme::isDark(),
               "theme switch applies and persists");
        mode->click();
        checkC(Theme::isDark() == initialDark, "theme switch restores original mode");

        // Overview shortcuts are native buttons: keyboard activation must navigate.
        const auto tiles = m_modelsPanel->findChildren<OverviewTile *>();
        checkC(tiles.size() == 4, "four accessible overview shortcuts");
        for (auto *tile : tiles) {
            switchPanel(PanelModels);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
            QApplication::sendEvent(tile, &press);
            QApplication::sendEvent(tile, &release);
            checkC(m_stack->currentIndex() == (tile->panel() == PanelAdapters ? PanelModels : tile->panel() == PanelRag ? PanelChat : tile->panel()), "Space activates overview shortcut");
        }
        switchPanel(PanelChat);
        QMetaObject::invokeMethod(m_chatPanel, "onClearChat", Qt::DirectConnection);
        auto *emptyChat = m_chatPanel->findChild<QLabel *>("emptyConversation");
        checkC(emptyChat && emptyChat->isVisibleTo(m_chatPanel), "clearing chat restores empty guidance");

        auto *composer = m_chatPanel->findChild<QPlainTextEdit *>("chatInput");
        composer->setPlainText("First line");
        auto cursor = composer->textCursor();
        cursor.movePosition(QTextCursor::End);
        composer->setTextCursor(cursor);
        QKeyEvent newline(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier, "\n");
        QApplication::sendEvent(composer, &newline);
        checkC(composer->toPlainText() == "First line\n", "Shift+Enter inserts composer newline");
        composer->clear();
        QKeyEvent send(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\n");
        QApplication::sendEvent(composer, &send);
        checkC(composer->toPlainText().isEmpty(), "Enter does not insert composer newline");
        auto *chatSettings = m_chatPanel->findChild<QWidget *>("chatSettings");
        auto *settingsToggle = m_chatPanel->findChild<QPushButton *>("chatSettingsToggle");
        checkC(chatSettings->isHidden(), "chat model settings collapsed by default");
        settingsToggle->click();
        checkC(!chatSettings->isHidden(), "chat model settings expand");
        settingsToggle->click();
        QWidget bubbleHost;
        bubbleHost.resize(700, 400);
        ChatBubble oneLine(ChatBubble::Assistant, "First line", &bubbleHost);
        ChatBubble twoLines(ChatBubble::Assistant, "First line\nSecond line", &bubbleHost);
        checkC(twoLines.height() > oneLine.height(), "chat bubbles respect explicit newlines");

        // Exercise every panel by switching to it.
        for (int i = 0; i < PanelCount; ++i) {
            switchPanel(i);
        }

        // Switched-off builds redirect the Blueprints slot to Conversation.
        const int lastWorkspace = Features::blueprintsAndTools ? int(PanelBlueprints) : int(PanelChat);
        checkC(m_settingsWindow->isVisible() && !m_downloadsWindow->isVisible() && m_stack->currentIndex()==lastWorkspace, "settings opens as a window above the current workspace");
        checkC((m_blueprintPanel != nullptr) == Features::blueprintsAndTools, "Blueprints exist only when the build profile enables them");
        checkC(m_stack->count() == PanelCount-2, "eight workspace slots plus Downloads and Settings windows");
        switchPanel(PanelDocs);
        checkC(m_docsPanel->openArticle("model-learning"), "Docs opens a bundled reference in the real workspace");
        const bool sidebarCollapsed=m_sidebar->isCollapsed();
        m_docsPanel->setFocusMode(true);
        checkC(m_sidebar->isHidden(), "Docs focus mode hides the app sidebar");
        switchPanel(PanelModels);
        checkC(!m_sidebar->isHidden() && m_sidebar->isCollapsed()==sidebarCollapsed, "leaving Docs restores the sidebar preference");
        switchPanel(PanelDocs);
        m_docsPanel->setFocusMode(false);
        checkC(!m_sidebar->isHidden(), "leaving focus mode restores the app sidebar");


        switchPanel(PanelTraining);
        m_trainingPanel->runDetailsRequested("selftest-missing-run");
        checkC(m_workspacePages->currentWidget()==m_runPanel,"training opens contextual run page");
        m_runPanel->backRequested();
        checkC(m_workspacePages->currentWidget()==m_stack && m_stack->currentIndex()==PanelTraining,"run review returns to training");
        switchPanel(PanelAdapters);
        m_adaptersPanel->runDetailsRequested("selftest-missing-run");
        checkC(m_workspacePages->currentWidget()==m_runPanel,"adapters opens contextual run page");
        switchPanel(PanelSettings);
        checkC(m_workspacePages->currentWidget()==m_runPanel && m_settingsWindow->isVisible(),"settings preserves the contextual run review underneath");

        // The collapsed sidebar keeps the new conversation action available.
        {
            const SidebarState storedSidebar = SidebarState::load();
            m_sidebar->setAnimationsEnabled(false);
            m_sidebar->setCollapsed(false);   // start from expanded whatever was stored
            auto *toggle = m_sidebar->findChild<QPushButton *>("sidebarToggle");
            auto *plus = m_sidebar->findChild<QPushButton *>("sidebarNewChat");
            auto *listNew = m_history->findChild<QPushButton *>("historyNew");
            checkC(toggle && plus && listNew && m_sidebar->width() == SidebarState::kExpandedWidth, "sidebar: the real window has the toggle, the + and the New chat row");
            if (toggle && plus && listNew) {
                toggle->click();
                checkC(m_sidebar->isCollapsed() && m_sidebar->width() == 52, "sidebar: the toggle collapses the real menu to 52px");
                switchPanel(PanelChat);
                checkC(plus->isVisibleTo(m_sidebar) && !m_history->isVisibleTo(m_sidebar), "sidebar: collapsed shows the + and hides the conversation list");
                emit m_chatPanel->busyChanged(true);
                checkC(!plus->isEnabled() && !listNew->isEnabled(), "sidebar: a busy chat turns off the + and the New chat row");
                emit m_chatPanel->busyChanged(false);
                checkC(plus->isEnabled() && listNew->isEnabled(), "sidebar: an idle chat turns them back on");
                int asked = 0;
                const auto spy = connect(m_history, &ChatHistoryList::newChatRequested, this, [&asked]() { ++asked; });
                plus->click();
                disconnect(spy);
                checkC(asked == 1, "sidebar: the + sends the same new-chat request as the list's New chat row");
                checkC(m_chatPanel->currentChatId().isEmpty(), "sidebar: the + leaves a blank new chat");
                toggle->click();
                checkC(!m_sidebar->isCollapsed() && m_sidebar->width() == SidebarState::kExpandedWidth && m_history->isVisibleTo(m_sidebar), "sidebar: the toggle brings the real menu back");
            }
            storedSidebar.save();   // leave the user's stored choice as it was
            switchPanel(PanelSettings);
        }

        ragParamsChecks(checkC);
        switchPanel(PanelRag);
        auto *drawer = m_chatPanel->findChild<QWidget *>("conversationKnowledge");
        auto *knowledgeToggle = m_chatPanel->findChild<QPushButton *>("conversationKnowledgeToggle");
        checkC(m_stack->currentIndex() == PanelChat && drawer && drawer->isVisibleTo(m_chatPanel),
               "Knowledge opens inside Conversation");
        settingsToggle->click();
        checkC(chatSettings->isVisibleTo(m_chatPanel) && drawer && !drawer->isVisibleTo(m_chatPanel),
               "Model settings replaces the Knowledge drawer");
        if (knowledgeToggle) knowledgeToggle->click();
        checkC(drawer && drawer->isVisibleTo(m_chatPanel) && !chatSettings->isVisibleTo(m_chatPanel),
               "Knowledge replaces the Model settings drawer");
        if (knowledgeToggle) knowledgeToggle->click();
        checkC(drawer && !drawer->isVisibleTo(m_chatPanel), "Knowledge can be closed while keeping Conversation open");
        checkC(m_chatPanel->findChild<QWidget *>("conversationLogo") && emptyChat && emptyChat->isVisibleTo(m_chatPanel),
               "New conversation shows the static logo and greeting");
        switchPanel(PanelSettings);

        // Settings round-trips.
        const QList<BasePanel*> panels = {
            m_modelsPanel, m_trainingPanel, m_ragPanel, m_chatPanel};
        for (BasePanel *p : panels) {
            if (!p) continue;
            const QString before = p->settingsJson();
            p->applySettingsJson(before);
            checkC(p->settingsJson() == before,
                   QString("settings round-trip (%1)").arg(p->title()).toUtf8().constData());
        }

        // Persist and reload: values must survive savePanelSettings -> QSettings.
        {
            QSettings s;
            savePanelSettings();
            s.sync();
            bool allPersist = true;
            for (const auto *panel : panels)
                allPersist = allPersist && s.contains("panels/" + panel->title());
            checkC(allPersist, "settings persisted to QSettings");
        }

        // Backend IPC check: GET /models should return 200 once connected.
        // Phase selftests (training/adapter/pull/inference) depend on the
        // backend being up, so they wait for readiness first.
        auto beginIpcStage = [this, failCount, finish]() {
            m_backendClient->get("/models", [this, failCount, finish](int status, const QJsonDocument &doc) {
                fprintf(stderr, "[selftest] %s GET /models status=%d, count=%d\n",
                        status == 200 ? "ok:" : "FAIL:",
                        status, static_cast<int>(doc.array().size()));
                if (status != 200) ++(*failCount);

                // Inference status check
                m_backendClient->get("/inference/status", [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    fprintf(stderr, "[selftest] %s GET /inference/status status=%d, engine=%s\n",
                            s2 == 200 ? "ok:" : "FAIL:",
                            s2, qUtf8Printable(d2.object().value("engine").toObject().value("name").toString()));
                    if (s2 != 200) ++(*failCount);

                    if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_TRAINING")) {
                        trainingSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_ADAPTER")) {
                        adapterSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_PULL")) {
                        pullModelSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_INFERENCE")) {
                        inferenceSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_RAG")) {
                        ragSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_TOOLMODE")) {
                        toolModeSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_ATTACH")) {
                        attachmentSelfTest(failCount, finish);
                    } else {
                        chatErrorSelfTest(failCount, finish);
                    }
                });
            });
        };

        waitForBackend(failCount, finish, beginIpcStage);
    });
}

void MainWindow::chatErrorSelfTest(std::shared_ptr<int> failures,
                                  std::function<void()> finish, int scenario) {
    if (scenario == 4) { finish(); return; }
    auto *probe = new ChatPanel(this);
    probe->hide();
    auto *server = new QTcpServer(probe);
    if (!server->listen(QHostAddress::LocalHost, 0)) {
        ++*failures;
        probe->deleteLater();
        finish();
        return;
    }
    connect(server, &QTcpServer::newConnection, probe, [server, scenario, probe]() {
        while (auto *socket = server->nextPendingConnection()) {
            auto data = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, probe, [socket, data, scenario]() {
                data->append(socket->readAll());
                if (!data->contains("\r\n\r\n") || socket->property("answered").toBool()) return;
                socket->setProperty("answered", true);
                const bool chat = data->startsWith("POST /inference/chat ");
                if (chat && scenario == 2) { socket->abort(); return; }
                QByteArray body = data->startsWith("GET /models ") ? "[]" : "{}";
                if (data->startsWith("GET /inference/status "))
                    body = R"({"engine":{"description":"Fixture"},"loaded_model":"fixture"})";
                QByteArray status = "200 OK";
                QByteArray type = "application/json";
                if (chat) {
                    if (scenario == 1) { status = "400 Bad Request"; body = "{\"detail\":\"audit HTTP failure\"}"; }
                    else {
                        type = "text/event-stream";
                        body = scenario == 0 ? "data: {\"error\":\"audit SSE failure\"}\n\n"
                                             : "data: {\"delta\":\"partial\"}\n\n";
                    }
                }
                socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type +
                              "\r\nContent-Length: " + QByteArray::number(body.size()) +
                              "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
    auto *client = new BackendClient(probe);
    client->setBaseUrl(QString("http://127.0.0.1:%1").arg(server->serverPort()));
    probe->setBackendClient(client);
    QTimer::singleShot(150, probe, [this, probe, failures, finish, scenario]() {
        probe->findChild<QPlainTextEdit *>("chatInput")->setPlainText("audit question");
        QMetaObject::invokeMethod(probe, "onSend");
        auto *timer = new QTimer(probe);
        auto attempts = std::make_shared<int>(0);
        connect(timer, &QTimer::timeout, probe, [this, probe, timer, attempts, failures, finish, scenario]() {
            const QString status = probe->findChild<QLabel *>("statusLabel")->text();
            auto *send = probe->findChild<QPushButton *>("primaryBtn");
            const bool ready = probe->findChild<QWidget *>("chatActivity")->isHidden() && status.startsWith("Generation ") && status != "Generating...";
            if (!ready && ++*attempts < 100) return;
            timer->stop();
            const bool visible = scenario == 0 ? status.contains("audit SSE failure") :
                                 scenario == 1 ? status.contains("audit HTTP failure") :
                                 scenario == 3 ? status.contains("unexpectedly") : status.contains("error");
            const bool activityStopped = probe->findChild<QWidget *>("chatActivity")->isHidden()
                && send->text() == QStringLiteral("Send  ↑");
            probe->findChild<QPlainTextEdit *>("chatInput")->setPlainText("Retry message");
            const bool ok = ready && visible && activityStopped && send->isEnabled();
            if (!ok) ++*failures;
            fprintf(stderr, "[selftest] %s chat error recovery scenario %d: %s\n",
                    ok ? "ok:" : "FAIL:", scenario, qUtf8Printable(status));
            probe->deleteLater();
            chatErrorSelfTest(failures, finish, scenario + 1);
        });
        timer->start(25);
    });
}

void MainWindow::waitForBackend(std::shared_ptr<int> failCount,
                                std::function<void()> finish,
                                std::function<void()> proceed, int attempt) {
    if (m_backendClient && m_backendClient->isReady()) {
        proceed();
        return;
    }
    if (m_backend && !m_backend->isRunning()) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: backend process died during startup\n");
        finish();
        return;
    }
    if (attempt > 60) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: backend never became ready (timeout)\n");
        proceed();
        return;
    }
    QTimer::singleShot(500, this,
        [this, failCount, finish, proceed, attempt]() {
            waitForBackend(failCount, finish, proceed, attempt + 1);
        });
}

void MainWindow::pullModelSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    QJsonObject body;
    body["ref"] = "sshleifer/tiny-gpt2";
    body["source"] = "huggingface";
    m_backendClient->post("/models/pull", body,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 202 || !doc.object().contains("id")) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull start (status=%d)\n", status);
                finish();
                return;
            }
            const QString jobId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: pull started job=%s\n",
                    qUtf8Printable(jobId));
            pollPullSelfTest(jobId, 0, failCount, finish);
        });
}

void MainWindow::pollPullSelfTest(const QString &jobId, int attempts,
                                  std::shared_ptr<int> failCount,
                                  std::function<void()> finish) {
    m_backendClient->get("/models/pull/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] pull %s: %s\n",
                    qUtf8Printable(jobStatus), qUtf8Printable(job["message"].toString()));
            if (jobStatus == "done") {
                m_backendClient->get("/models", [failCount, finish](int s, const QJsonDocument &d) {
                    const bool ok = (s == 200 && !d.array().isEmpty());
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s pull e2e: models now registered=%d\n",
                            ok ? "ok:" : "FAIL:", static_cast<int>(d.array().size()));
                    finish();
                });
            } else if (jobStatus == "error") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull job error: %s\n",
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (attempts > 120) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollPullSelfTest(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::inferenceSelfTest(std::shared_ptr<int> failCount,
                                   std::function<void()> finish) {
    // Load a tiny GGUF repo through the real /inference/load path, then
    // stream a chat through BackendClient::streamPost and count the deltas.
    const QString ref = qEnvironmentVariable("MAGNITE_SELFTEST_INFERENCE_MODEL",
        "aladar/tiny-random-LlamaForCausalLM-GGUF");
    QJsonObject body;
    body["model"] = ref;
    body["engine"] = "llamacpp";

    m_backendClient->post("/inference/load", body,
        [this, failCount, finish](int loadStatus, const QJsonDocument &doc) {
            if (loadStatus != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: inference load (status=%d, %s)\n",
                        loadStatus, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            fprintf(stderr, "[selftest] ok: inference load engine=%s\n",
                    qUtf8Printable(doc.object()["engine"].toObject()["name"].toString()));

            QJsonObject chatBody;
            chatBody["messages"] = QJsonArray{
                QJsonObject{{"role", "user"}, {"content", "Hello"}}};
            chatBody["max_tokens"] = 8;
            chatBody["temperature"] = 0.7;

            int *deltaCount = new int(0);
            m_backendClient->streamPost("/inference/chat", chatBody,
                [deltaCount](const QJsonObject &event) {
                    if (event.contains("delta")) ++(*deltaCount);
                },
                [this, failCount, finish, deltaCount](int streamStatus) {
                    const int dc = *deltaCount;
                    delete deltaCount;
                    const bool ok = (streamStatus == 200 && dc > 0);
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s inference e2e: status=%d, deltas=%d\n",
                            ok ? "ok:" : "FAIL:", streamStatus, dc);
                    m_backendClient->post("/inference/unload", QJsonObject(),
                        [this, failCount, finish](int s, const QJsonDocument &) {
                            if (s != 200) ++(*failCount);
                            fprintf(stderr, "[selftest] %s inference unload\n",
                                    s == 200 ? "ok:" : "FAIL:");
                            finish();
                        });
                });
        });
}

void MainWindow::attachmentSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    const QString model = qEnvironmentVariable("MAGNITE_SELFTEST_ATTACH_MODEL", "HuggingFaceTB/SmolLM2-135M-Instruct");
    const QString engine = qEnvironmentVariable("MAGNITE_SELFTEST_ATTACH_ENGINE", "torch");
    const QString digits = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
    const QString codeword = "MAGNOLIA-" + digits;
    // Two files, as a person would attach them: Markdown notes, and a PDF that holds the codeword.
    const QString notesPath = QDir::temp().filePath(QString("magnite-selftest-agenda-%1.md").arg(digits));
    const QString path = QDir::temp().filePath(QString("magnite-selftest-minutes-%1.pdf").arg(digits));
    QFile notes(notesPath);
    if (!notes.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write attachment files\n");
        finish();
        return;
    }
    notes.write("# Agenda\n\n- Budget review\n- Hiring plan\n");
    notes.close();
    {
        QPdfWriter pdf(path);
        QPainter painter(&pdf);
        painter.setFont(QFont("Helvetica", 12));
        painter.drawText(QRect(0, 0, pdf.width(), pdf.height() / 4), Qt::TextWordWrap,
                         QString("Meeting minutes, 2 December. The secret codeword is %1. Nothing else was decided.").arg(codeword));
    }
    // Ends the test: unloads the model, removes the file and the probe panel.
    auto done = [this, failCount, finish, path, notesPath](ChatPanel *probe) {
        QFile::remove(path);
        QFile::remove(notesPath);
        if (probe) probe->deleteLater();
        m_backendClient->post("/inference/unload", QJsonObject(), [failCount, finish](int s, const QJsonDocument &) {
            if (s != 200) ++(*failCount);
            fprintf(stderr, "[selftest] %s attachment unload\n", s == 200 ? "ok:" : "FAIL:");
            finish();
        });
    };
    // Calls `next(true)` once `ready` holds, or `next(false)` after `timeoutMs`.
    auto poll = std::make_shared<std::function<void(std::function<bool()>, int, std::function<void(bool)>)>>();
    *poll = [this, poll](std::function<bool()> ready, int timeoutMs, std::function<void(bool)> next) {
        if (ready()) { next(true); return; }
        if (timeoutMs <= 0) { next(false); return; }
        QTimer::singleShot(200, this, [poll, ready, timeoutMs, next] { (*poll)(ready, timeoutMs - 200, next); });
    };

    m_backendClient->post("/inference/load", QJsonObject{{"model", model}, {"engine", engine}},
        [this, failCount, model, codeword, digits, path, notesPath, done, poll](int loadStatus, const QJsonDocument &doc) {
            if (loadStatus != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: attachment model load %s (status=%d, %s)\n", qUtf8Printable(model),
                        loadStatus, qUtf8Printable(doc.object()["detail"].toString()));
                done(nullptr);
                return;
            }
            fprintf(stderr, "[selftest] ok: attachment model loaded %s\n", qUtf8Printable(model));
            auto *probe = new ChatPanel(this);
            probe->setAttribute(Qt::WA_DontShowOnScreen);
            probe->resize(1000, 700);
            probe->setBackendClient(m_backendClient);
            probe->show();
            probe->refreshEngineStatus();
            if (auto *temperature = probe->findChild<QDoubleSpinBox *>()) temperature->setValue(0.0);
            auto *tray = probe->findChild<AttachmentTray *>();
            auto *input = probe->findChild<QPlainTextEdit *>("chatInput");
            auto *send = probe->findChild<QPushButton *>("primaryBtn");
            if (!tray || !input || !send) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: chat composer pieces missing\n");
                done(probe);
                return;
            }
            tray->addPaths({notesPath, path});
            (*poll)([tray] { return !tray->busy(); }, 30000, [=](bool read) {
                const auto files = tray->attachments();
                const bool attached = read && files.size() == 2 && files.last().kind == "pdf" && files.last().text.contains(codeword)
                                      && files.first().kind == "md";
                if (!attached) ++(*failCount);
                fprintf(stderr, "[selftest] %s attachment extracted (%d file(s), %d tokens)\n", attached ? "ok:" : "FAIL:",
                        int(files.size()), files.isEmpty() ? 0 : files.last().tokens);
                if (!attached) { done(probe); return; }
                input->setPlainText("What is the secret codeword in the meeting minutes? Reply with the codeword only.");
                (*poll)([send] { return send->isEnabled(); }, 15000, [=](bool enabled) {
                    if (!enabled) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: Send never enabled\n");
                        done(probe);
                        return;
                    }
                    send->click();
                    auto reply = [probe] {
                        QString text;
                        for (auto *bubble : probe->findChildren<ChatBubble *>())
                            if (bubble->role() == ChatBubble::Assistant) text = bubble->answerText();
                        return text;
                    };
                    (*poll)([probe, reply] { return !probe->isBusy() && !reply().isEmpty(); }, 180000, [=](bool finished) {
                        const QString answer = reply();
                        const bool ok = finished && answer.contains(digits);
                        if (!ok) ++(*failCount);
                        fprintf(stderr, "[selftest] %s attachment reached the model: reply=\"%s\" (codeword %s)\n",
                                ok ? "ok:" : "FAIL:", qUtf8Printable(answer.left(200).simplified()), qUtf8Printable(codeword));
                        done(probe);
                    });
                });
            });
        });
}

void MainWindow::trainingSelfTest(std::shared_ptr<int> failCount,
                                  std::function<void()> finish) {
    // Write a tiny JSONL dataset, ingest it, then run a 3-step QLoRA job and
    // confirm the adapter gets registered via GET /adapters.
    const QString path = QDir::temp().filePath("magnite-selftest-train.jsonl");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write training dataset\n");
        finish();
        return;
    }
    const char *const lines[] = {
        R"({"text":"The quick brown fox jumps over the lazy dog."})",
        R"({"text":"Magnite Space trains local language models efficiently."})",
        R"({"text":"LoRA adapters are small and composable."})",
        R"({"text":"Quantum entanglement links distant particles."})",
        R"({"text":"The train station is north of the river."})",
        R"({"text":"Fine-tuning improves model behavior on new data."})",
    };
    for (const char *line : lines) {
        f.write(line);
        f.write("\n", 1);
    }
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/datasets/ingest", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: ingest dataset (status=%d)\n", status);
                finish();
                return;
            }
            const QString datasetId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: ingested dataset %s\n",
                    qUtf8Printable(datasetId));

            QJsonObject body;
            body["base_model"] = "sshleifer/tiny-gpt2";
            body["dataset_id"] = datasetId;
            body["name"] = "selftest-adapter";
            body["rank"] = 4;
            body["alpha"] = 8;
            body["target_modules"] = "all-linear";
            body["epochs"] = 3;
            body["max_steps"] = 3;
            body["learning_rate"] = 2e-4;
            body["batch_size"] = 1;
            body["warmup_ratio"] = 0.03;
            body["max_length"] = 64;

            withSelfTestQuantization(body, [this, failCount, finish](const QJsonObject &request) {
            m_backendClient->post("/training/start", request,
                [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    if (s2 != 202) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: training start (status=%d)\n", s2);
                        finish();
                        return;
                    }
                    const QString jobId = d2.object()["id"].toString();
                    fprintf(stderr, "[selftest] ok: training started job=%s\n",
                            qUtf8Printable(jobId));
                    pollTrainingSelfTest(jobId, 0, failCount, finish);
                });
            });
        });
}

// QLoRA where the backend can run it (bitsandbytes on Linux), plain LoRA elsewhere.
void MainWindow::withSelfTestQuantization(QJsonObject body,
                                          std::function<void(const QJsonObject &)> next) {
    m_backendClient->get("/training/capabilities",
        [body, next](int status, const QJsonDocument &caps) mutable {
            const bool qlora = status != 200 || caps.object()["quantization"].toBool(true);
            body["quantization"] = qlora ? "4bit" : "none";
            fprintf(stderr, "[selftest] ok: training quantization=%s\n",
                    qUtf8Printable(body["quantization"].toString()));
            next(body);
        });
}

void MainWindow::pollTrainingSelfTest(const QString &jobId, int attempts,
                                      std::shared_ptr<int> failCount,
                                      std::function<void()> finish) {
    m_backendClient->get("/training/status/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] train %s: %s (step %lld/%lld)\n",
                    qUtf8Printable(jobStatus),
                    qUtf8Printable(job["message"].toString()),
                    job["current_step"].toVariant().toLongLong(),
                    job["total_steps"].toVariant().toLongLong());
            if (jobStatus == "done") {
                m_backendClient->get("/adapters",
                    [this, jobId, failCount, finish](int s, const QJsonDocument &d) {
                        bool found = false;
                        if (s == 200) {
                            for (const auto &v : d.array()) {
                                if (v.toObject()["training_job_id"].toString() == jobId)
                                    found = true;
                            }
                        }
                        if (!found) ++(*failCount);
                        fprintf(stderr, "[selftest] %s training e2e: adapter registered for job\n",
                                found ? "ok:" : "FAIL:");
                        finish();
                    });
            } else if (jobStatus == "error") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training job error: %s\n",
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (jobStatus == "cancelled") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training job cancelled unexpectedly\n");
                finish();
            } else if (attempts > 240) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollTrainingSelfTest(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::adapterSelfTest(std::shared_ptr<int> failCount,
                                 std::function<void()> finish) {
    // End-to-end Phase 5: train a tiny QLoRA adapter, activate it for
    // inference (torch/PEFT engine), stream a chat through it, then clear it.
    const QString path = QDir::temp().filePath("magnite-selftest-adapter.jsonl");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write adapter dataset\n");
        finish();
        return;
    }
    const char *const lines[] = {
        R"({"instruction":"Introduce Magnite Space","output":"Magnite Space is a local LLM workstation."})",
        R"({"instruction":"What is QLoRA?","output":"A memory-efficient way to fine-tune large models."})",
        R"({"instruction":"Define an adapter","output":"A small trainable module layered on a frozen base."})",
        R"({"instruction":"Name a reptile","output":"A crocodile basks beside the river."})",
        R"({"instruction":"Pick a color","output":"Teal feels calm and precise."})",
        R"({"instruction":"Sum one and two","output":"One plus two equals three."})",
    };
    for (const char *line : lines) {
        f.write(line);
        f.write("\n", 1);
    }
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/datasets/ingest", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: ingest adapter dataset (status=%d)\n", status);
                finish();
                return;
            }
            const QString datasetId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: ingested adapter dataset %s\n",
                    qUtf8Printable(datasetId));

            QJsonObject body;
            body["base_model"] = "sshleifer/tiny-gpt2";
            body["dataset_id"] = datasetId;
            body["name"] = "selftest-activate";
            body["rank"] = 4;
            body["alpha"] = 8;
            body["target_modules"] = "all-linear";
            body["epochs"] = 3;
            body["max_steps"] = 3;
            body["learning_rate"] = 2e-4;
            body["batch_size"] = 1;
            body["warmup_ratio"] = 0.03;
            body["max_length"] = 64;

            withSelfTestQuantization(body, [this, failCount, finish](const QJsonObject &request) {
            m_backendClient->post("/training/start", request,
                [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    if (s2 != 202) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: adapter training start (status=%d)\n", s2);
                        finish();
                        return;
                    }
                    const QString jobId = d2.object()["id"].toString();
                    fprintf(stderr, "[selftest] ok: adapter training started job=%s\n",
                            qUtf8Printable(jobId));
                    pollTrainingForAdapter(jobId, 0, failCount, finish);
                });
            });
        });
}

void MainWindow::pollTrainingForAdapter(const QString &jobId, int attempts,
                                        std::shared_ptr<int> failCount,
                                        std::function<void()> finish) {
    m_backendClient->get("/training/status/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] train %s: %s (step %lld/%lld)\n",
                    qUtf8Printable(jobStatus),
                    qUtf8Printable(job["message"].toString()),
                    job["current_step"].toVariant().toLongLong(),
                    job["total_steps"].toVariant().toLongLong());
            if (jobStatus == "done") {
                m_backendClient->get("/adapters",
                    [this, jobId, failCount, finish](int s, const QJsonDocument &d) {
                        QString adapterId;
                        if (s == 200) {
                            for (const auto &v : d.array()) {
                                if (v.toObject()["training_job_id"].toString() == jobId)
                                    adapterId = v.toObject()["id"].toString();
                            }
                        }
                        if (adapterId.isEmpty()) {
                            ++(*failCount);
                            fprintf(stderr, "[selftest] FAIL: no adapter for training job\n");
                            finish();
                            return;
                        }
                        fprintf(stderr, "[selftest] ok: adapter registered %s\n",
                                qUtf8Printable(adapterId));
                        activateAdapterSelfTest(adapterId, failCount, finish);
                    });
            } else if (jobStatus == "error" || jobStatus == "cancelled") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training %s: %s\n",
                        qUtf8Printable(jobStatus),
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (attempts > 240) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollTrainingForAdapter(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::activateAdapterSelfTest(const QString &adapterId,
                                         std::shared_ptr<int> failCount,
                                         std::function<void()> finish) {
    // Activate via the real /inference/adapter path; the engine should be
    // "torch" and the status should report the active adapter.
    QJsonObject activateBody;
    activateBody["adapter_id"] = adapterId;
    m_backendClient->post("/inference/adapter", activateBody,
        [this, adapterId, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter activate (status=%d, %s)\n",
                        status, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            const QJsonObject obj = doc.object();
            const QString engineName = obj["engine"].toObject()["name"].toString();
            const bool ok = (obj["active_adapter_id"].toString() == adapterId &&
                             engineName == "torch");
            if (!ok) ++(*failCount);
            fprintf(stderr, "[selftest] %s adapter activate: engine=%s active=%s\n",
                    ok ? "ok:" : "FAIL:", qUtf8Printable(engineName),
                    qUtf8Printable(obj["active_adapter"].toString()));

            // Stream a chat through the adapter and count token deltas.
            QJsonObject chatBody;
            chatBody["messages"] = QJsonArray{
                QJsonObject{{"role", "user"}, {"content", "Hello from the adapter"}}};
            chatBody["max_tokens"] = 8;
            chatBody["temperature"] = 0.7;

            int *deltaCount = new int(0);
            m_backendClient->streamPost("/inference/chat", chatBody,
                [deltaCount](const QJsonObject &event) {
                    if (event.contains("delta")) ++(*deltaCount);
                },
                [this, adapterId, failCount, finish, deltaCount](int streamStatus) {
                    const int dc = *deltaCount;
                    delete deltaCount;
                    const bool ok = (streamStatus == 200 && dc > 0);
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s adapter e2e: status=%d, deltas=%d\n",
                            ok ? "ok:" : "FAIL:", streamStatus, dc);

                    // Clear the adapter to leave a clean state.
                    QJsonObject clearBody;
                    clearBody["adapter_id"] = "";
                    m_backendClient->post("/inference/adapter", clearBody,
                        [this, failCount, finish](int s, const QJsonDocument &d) {
                            const bool cleared =
                                (s == 200 && d.object()["active_adapter_id"].toString().isEmpty());
                            if (!cleared) ++(*failCount);
                            fprintf(stderr, "[selftest] %s adapter cleared\n",
                                    cleared ? "ok:" : "FAIL:");
                            finish();
                        });
                });
        });
}

void MainWindow::ragSelfTest(std::shared_ptr<int> failCount,
                             std::function<void()> finish) {
    // Phase 6 e2e: ingest a small document, retrieve it back through the
    // vector store, then delete it and confirm cleanup. (Chat-context
    // injection shares the same store/embedding code paths.)
    const QString path = QDir::temp().filePath("magnite-selftest-rag.txt");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write rag document\n");
        finish();
        return;
    }
    f.write("Magnite Space RAG knowledge base.\n");
    f.write("The Eiffel Tower is a wrought-iron lattice tower in Paris.\n");
    f.write("Retrieval-augmented generation injects matching passages into chat context.\n");
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/rag/documents", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: rag ingest (status=%d, %s)\n",
                        status, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            const QString docId = doc.object()["id"].toString();
            const int chunks = doc.object()["chunks"].toInt();
            if (chunks < 1) ++(*failCount);
            fprintf(stderr, "[selftest] %s rag ingest: id=%s chunks=%d\n",
                    chunks >= 1 ? "ok:" : "FAIL:", qUtf8Printable(docId), chunks);

            QJsonObject query;
            query["query"] = "What is the Eiffel Tower made of?";
            query["top_k"] = 3;
            m_backendClient->post("/rag/query", query,
                [this, failCount, finish, docId](int s, const QJsonDocument &d) {
                    bool found = false;
                    double score = 0.0;
                    if (s == 200) {
                        const QJsonArray results = d.object()["results"].toArray();
                        for (const auto &v : results) {
                            if (v.toObject()["document_id"].toString() == docId) {
                                found = true;
                                score = v.toObject()["score"].toDouble();
                                break;
                            }
                        }
                    }
                    if (!found) ++(*failCount);
                    fprintf(stderr, "[selftest] %s rag query: status=%d score=%.3f\n",
                            found ? "ok:" : "FAIL:", s, score);

                    m_backendClient->remove("/rag/documents/" + docId,
                        [this, failCount, finish, docId](int del, const QJsonDocument &) {
                            const bool deleted = (del == 204);
                            if (!deleted) ++(*failCount);
                            fprintf(stderr, "[selftest] %s rag delete\n",
                                    deleted ? "ok:" : "FAIL:");
                            m_backendClient->get("/rag/documents",
                                [this, failCount, finish, docId](int list,
                                                                const QJsonDocument &ld) {
                                    bool gone = (list == 200);
                                    if (list == 200) {
                                        for (const auto &v : ld.array()) {
                                            if (v.toObject()["id"].toString() == docId)
                                                gone = false;
                                        }
                                    }
                                    if (!gone) ++(*failCount);
                                    fprintf(stderr, "[selftest] %s rag cleanup\n",
                                            gone ? "ok:" : "FAIL:");
                                    finish();
                                });
                        });
                });
        });
}

void MainWindow::showToast(const QString &message, const QString &tone, const QString &action,
                           std::function<void()> onAction) {
    // With the Downloads window open the outcome is already in front of the user, in its list.
    if (m_downloadsWindow && m_downloadsWindow->isVisible()) return;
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
    const bool error = tone == "error";
    m_toastText->setProperty("tone", tone);
    m_toastText->style()->unpolish(m_toastText);
    m_toastText->style()->polish(m_toastText);
    m_toastText->setText(message);
    const QString icon = error ? "info" : tone == "ok" ? "check" : "download";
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
    m_toastTimer->start(error ? 12000 : 6000);
}

void MainWindow::updateDownloadIndicator() {
    if (!m_downloadIndicator) return;
    const auto *active = m_downloads->activeItem();
    const int count = m_downloads->pendingCount();
    m_downloadIndicator->setVisible(count > 0);
    if (!count) return;
    QString text = active ? (active->state == DownloadManager::State::Running
                                 ? QString("Downloading %1%").arg(qBound(0, int(active->progress), 100))
                                 : DownloadManager::stateLabel(active->state) + "…")
                          : QString("%1 queued").arg(count);
    if (active && count > 1) text += QString(" · %1 queued").arg(count - 1);
    m_downloadIndicator->setText(text);
    // As wide as the label at 100%, so the header does not shift while the percentage counts up.
    QString widest = text;
    widest.replace(QRegularExpression("\\d+%"), "100%");
    const QFontMetrics metrics(m_downloadIndicator->font());
    m_downloadIndicator->setMinimumWidth(m_downloadIndicator->sizeHint().width() - metrics.horizontalAdvance(text) + metrics.horizontalAdvance(widest));
    const QString detail = active ? active->repo : QString();
    m_downloadIndicator->setToolTip(detail.isEmpty() ? "Open Downloads" : detail + " — open Downloads");
    m_downloadIndicator->setAccessibleName(text + (detail.isEmpty() ? QString() : ", " + detail));
}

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
    if(!preview && (verificationRun() || isActiveWindow() || m_settingsWindow->isActiveWindow() || m_downloadsWindow->isActiveWindow()))return;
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

// The theme button shows only an icon: the sun while dark (click for light), the moon while light.
// The words live in the tooltip and accessible name.
void MainWindow::syncThemeButton() {
    if(!m_themeButton) return;
    const bool dark=Theme::isDark();
    const QString action=dark ? "Switch to light mode" : "Switch to dark mode";
    m_themeButton->setIcon(Theme::coloredIcon(dark ? "sun" : "moon", QColor(Theme::textSecondary()), 16));
    m_themeButton->setToolTip(action);
    m_themeButton->setAccessibleName(action);
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if(event->type()==QEvent::ApplicationPaletteChange && m_themeButton && m_sidebar) {
        QSignalBlocker block(m_themeButton);
        m_themeButton->setChecked(Theme::isDark());
        syncThemeButton();
        m_sidebar->refreshIcons();
    }
}

namespace {

ConversationRunPanel *visibleRunPanel(QWidget *root) {
    for (auto *panel : root->findChildren<ConversationRunPanel *>())
        if (panel->isVisible()) return panel;
    return nullptr;
}

QAbstractButton *visibleButton(QWidget *root, const QString &text) {
    for (auto *button : root->findChildren<QAbstractButton *>())
        if (button->text() == text && button->isVisible()) return button;
    return nullptr;
}

QString visibleText(QWidget *root) {
    QStringList lines;
    for (auto *label : root->findChildren<QLabel *>())
        if (label->isVisible()) lines << label->text();
    return lines.join("\n");
}

// Calls `done` every 250 ms until it returns true or the budget runs out, then `then(succeeded)`.
void pollUntil(QObject *context, int budgetMs, std::function<bool()> done,
               std::function<void(bool)> then, int waited = 0) {
    if (done()) { then(true); return; }
    if (waited >= budgetMs) { then(false); return; }
    QTimer::singleShot(250, context, [=] { pollUntil(context, budgetMs, done, then, waited + 250); });
}

}  // namespace

void MainWindow::toolModeSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    // Drives the real Tool mode tab: load a model, open the tab, type a task, press Send, decide
    // the approval card the way a user would, then read what the transcript shows.
    const QString model = qEnvironmentVariable("MAGNITE_SELFTEST_TOOLMODE_MODEL", "Qwen/Qwen3-0.6B");
    const QString engine = qEnvironmentVariable("MAGNITE_SELFTEST_TOOLMODE_ENGINE", "torch");
    const QString path = QDir::temp().filePath("magnite-selftest-toolmode.txt");
    QFile note(path);
    if (!note.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write tool mode file\n");
        finish();
        return;
    }
    note.write("The secret word is purple-walrus-42.\n");
    note.close();

    auto report = [failCount](bool ok, const QString &what) {
        if (!ok) ++(*failCount);
        fprintf(stderr, "[selftest] %s tool mode: %s\n", ok ? "ok:" : "FAIL:", qUtf8Printable(what));
        return ok;
    };

    // One task: type it, send it, press `decision` on the approval card, wait for the run to settle.
    auto runTask = [this, report](const QString &task, const QString &decision,
                                  std::function<void(const QString &)> check, std::function<void()> next) {
        auto *panel = visibleRunPanel(m_chatPanel);
        if (!report(panel != nullptr, "Tool mode panel is showing")) { next(); return; }
        // By name: a cleared card's file content box can still exist and would be found first.
        auto *input = panel->findChild<QPlainTextEdit *>("toolTaskInput");
        if (!report(input != nullptr, "composer found")) { next(); return; }
        input->setPlainText(task);
        pollUntil(this, 60000, [panel] {
            auto *send = visibleButton(panel, "Send ↑");
            return send && send->isEnabled();
        }, [=](bool ready) {
            if (!report(ready, "Send enabled for a loaded model")) { next(); return; }
            visibleButton(panel, "Send ↑")->click();
            pollUntil(this, 180000, [panel, decision] {
                auto *button = visibleButton(panel, decision);
                return button && button->isEnabled();
            }, [=](bool shown) {
                if (!report(shown, QString("approval card shows '%1'").arg(decision))) { next(); return; }
                visibleButton(panel, decision)->click();
                pollUntil(this, 180000, [panel] { return !panel->hasActiveTask(); }, [=](bool settled) {
                    report(settled, "task finished after the decision");
                    const auto text = visibleText(panel);
                    fprintf(stderr, "[selftest] transcript after '%s':\n%s\n", qUtf8Printable(decision),
                            qUtf8Printable(text.right(1200)));
                    check(text);
                    next();
                });
            });
        });
    };

    // Starts a fresh task, then runs `then`; ends the test when that is not possible.
    auto newTask = [this, report, finish](std::function<void()> then) {
        auto *panel = visibleRunPanel(m_chatPanel);
        auto *fresh = panel ? visibleButton(panel, "New task") : nullptr;
        if (!report(fresh && fresh->isEnabled(), "New task available")) { finish(); return; }
        fresh->click();
        then();
    };

    const QString written = QDir::temp().filePath("magnite-selftest-write.txt");
    QFile::remove(written);
    const QString writeTask = QString("Create a file at %1 containing: purple walrus").arg(written);

    auto unload = [this, report, finish] {
        m_backendClient->post("/inference/unload", QJsonObject(), [=](int unloaded, const QJsonDocument &) {
            report(unloaded == 200, "unload");
            finish();
        });
    };

    // A write that is denied leaves no file; an approved one creates it.
    auto writeTasks = [=] {
        newTask([=] {
            runTask(writeTask, "Deny",
                [=](const QString &) { report(!QFile::exists(written), "a denied write creates no file"); },
                [=] {
                    newTask([=] {
                        runTask(writeTask, "Approve once",
                            [=](const QString &) {
                                QFile file(written);
                                report(file.open(QIODevice::ReadOnly) && file.readAll().contains("purple walrus"),
                                       "an approved write created the file with its content");
                            },
                            unload);
                    });
                });
        });
    };

    QJsonObject body;
    body["model"] = model;
    body["engine"] = engine;
    m_backendClient->post("/inference/load", body,
        [=](int status, const QJsonDocument &doc) {
            if (!report(status == 200, QString("load %1 (status=%2, %3)").arg(model).arg(status)
                                           .arg(doc.object()["detail"].toString()))) {
                finish();
                return;
            }
            switchPanel(PanelChat);
            auto *modeButton = visibleButton(m_chatPanel, "Tool mode");
            if (!report(modeButton != nullptr, "Tool mode tab exists")) { finish(); return; }
            modeButton->click();
            runTask(QString("Read the file %1 and tell me the secret word.").arg(path), "Approve once",
                [=](const QString &text) {
                    report(text.contains("purple-walrus-42"), "approved read reached the model and its answer");
                },
                [=] {
                    auto *panel = visibleRunPanel(m_chatPanel);
                    auto *fresh = panel ? visibleButton(panel, "New task") : nullptr;
                    if (!report(fresh && fresh->isEnabled(), "New task available")) { finish(); return; }
                    fresh->click();
                    runTask("Run the command python3 --version and tell me the output.", "Deny",
                        [=](const QString &text) {
                            report(!text.contains("Python 3.1"), "a denied command shows no command output");
                        },
                        [=] {
                            auto *panel = visibleRunPanel(m_chatPanel);
                            auto *again = panel ? visibleButton(panel, "New task") : nullptr;
                            if (!report(again && again->isEnabled(), "New task available")) { finish(); return; }
                            again->click();
                            runTask("Run the command python3 --version and tell me the output.", "Approve once",
                                [=](const QString &text) {
                                    report(text.contains("Python 3."), "an approved command ran and its output reached the model");
                                },
                                writeTasks);
                        });
                });
        });
}
