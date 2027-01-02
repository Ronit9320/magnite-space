#pragma once
#include "searchindex.h"
#include "panels/basepanel.h"
#include <QJsonObject>
#include <QMap>
#include <functional>

class QTimer;
class StorageSummary;
class DiagnosticsSummary;
class RuntimeSetup;
class DeviceFilesView;
class QComboBox;
class QCheckBox;
class QLineEdit;
class QLabel;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;
class QShowEvent;
class UpdateManager;
class BackendClient;
class ChatStore;
class ChatPanel;
class MotionValue;
class QGraphicsOpacityEffect;

class SettingsPanel : public BasePanel {
    Q_OBJECT
  public:
    // True while Profile statistics are being fetched (tests wait for it before measuring).
    bool profileLoading() const { return m_profileBusy; }
    explicit SettingsPanel(QWidget* parent = nullptr);
    void setUpdateManager(UpdateManager* manager);
    void setBackendClient(BackendClient* client);
    void setChatContext(ChatStore* store, ChatPanel* chat);
    void setRuntimeLogs(std::function<QString()> logs) { m_runtimeLogs = std::move(logs); }
    void selectCategory(int index);
    void selectStorageTab(int index);   // Storage & privacy: 0 Storage, 1 Files on this device, 2 Account & privacy
    void refreshDetails();
    void showRuntimeSetup(QWidget* owner, const QString& feature = {});
    // Installs GPU PyTorch without a second question: the dialog that offered it was the consent.
    void installGpuTraining(QWidget* owner, const QJsonObject& row);
    void refreshPackages();   // re-reads hardware and packages; emits runtimeReport
    void showGraphicsCard();
    // The local service is being restarted on request, so open setup views wait for it.
    void setRestarting(bool on) { m_restarting = on; }
    RuntimeSetup* createRuntimeSetup(bool firstLaunch, QWidget* parent);
    // Re-reads every control from the stored settings (the profile menu can change the theme).
    void loadFromSettings();
    void showShortcuts();
    // Settings pages and every row and section for the title-bar search ("page:<n>", "entry:<n>").
    QList<SearchItem> searchItems() const;
    void openSearchItem(const QString& id);

  signals:
    void settingsChanged();
    void runtimeReport(const QJsonObject& report);
    void runtimeJob(const QJsonObject& job);
    void runtimeMessage(const QString& message);
    void restartRequested();
    void closeRequested();
    void modelsRequested();
    void notificationPreviewRequested();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void setupUi();
    void onSave();
    void onBrowseDataDir();
    void setStatus(const QString& text);
    void saveImmediate();
    void resetPreferences();
    void exportChats();
    void deleteChats();
    void reviewReport();
    void viewLogs();
    void refreshNavigation();
    void showText(const QString& title, const QString& text, bool exportable = false);
    bool writeJson(const QString& title, const QJsonObject& object);
    // Every row and section heading, for the sidebar search.
    struct SearchEntry {
        int page;
        QString title;
        QString text;
        QWidget* target;
    };
    QList<SearchEntry> m_searchIndex;
    QList<QVBoxLayout*> m_columns;
    QLineEdit* m_search = nullptr;
    QWidget* m_categoryList = nullptr;
    QWidget* m_results = nullptr;
    QVBoxLayout* m_resultsBody = nullptr;
    QList<QPushButton*> m_resultButtons;
    QVBoxLayout* addSection(int page, const QString& title);
    QWidget* addRow(QVBoxLayout* card, int page, const QString& title, const QString& description,
                    QWidget* control = nullptr);
    QVBoxLayout* addBlock(QVBoxLayout* card, int page, const QString& title = {},
                          const QString& description = {});
    void addCardHint(int page, const QString& text);
    void runSearch(const QString& query);
    void openSearchResult(const SearchEntry& entry);
    void copyVersionDetails();
    QComboBox* m_engineOverride = nullptr;
    QComboBox* m_contextSize = nullptr;
    QCheckBox* m_useGpu = nullptr;
    class GraphicsCardView* m_graphicsCard = nullptr;
    void refreshGpu();
    QLineEdit* m_dataDir = nullptr;
    QCheckBox* m_grid = nullptr;
    QCheckBox* m_reducedMotion = nullptr;
    QCheckBox* m_startMaximized = nullptr;
    QLineEdit* m_profileName = nullptr;
    QComboBox* m_meterStyle = nullptr;
    QComboBox* m_autoCompact = nullptr;
    QComboBox* m_chatWidth = nullptr;
    QComboBox* m_theme = nullptr;
    QComboBox* m_scale = nullptr;
    QComboBox* m_sendKey = nullptr;
    QCheckBox* m_trainingNotice = nullptr;
    QCheckBox* m_downloadNotice = nullptr;
    QCheckBox* m_sound = nullptr;
    QCheckBox* m_inAppNotice = nullptr;
    QCheckBox* m_confirmChatDelete = nullptr;
    QCheckBox* m_automatic = nullptr;
    QPushButton* m_storageSave = nullptr;
    class SegmentedTabBar* m_storageTabs = nullptr;
    QList<QWidget*> m_storagePanes;
    QPushButton* m_deleteChats = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_updateStatus = nullptr;
    QPushButton* m_updateCheck = nullptr;
    QPushButton* m_updateDownload = nullptr;
    QPushButton* m_updateInstall = nullptr;
    QPushButton* m_updateCancel = nullptr;
    QStackedWidget* m_pages = nullptr;
    QLabel* m_title = nullptr;
    StorageSummary* m_storageInfo = nullptr;
    QLabel* m_cachePath = nullptr;
    QLabel* m_effectivePath = nullptr;
    DiagnosticsSummary* m_diagnostics = nullptr;
    QLabel* m_chatCount = nullptr;
    DeviceFilesView* m_deviceFiles = nullptr;
    QLabel* m_profileAvatar = nullptr;
    QLabel* m_profileTitle = nullptr;
    QLabel* m_profileSince = nullptr;
    QLabel* m_profileStatus = nullptr;
    QMap<QString, QLabel*> m_statValues, m_statDetails;
    bool m_profileBusy = false;
    QList<QPushButton*> m_navigation;
    MotionValue* m_pageMotion = nullptr;
    QGraphicsOpacityEffect* m_pageEffect = nullptr;
    BackendClient* m_client = nullptr;
    ChatStore* m_store = nullptr;
    QWidget* m_archivedRow = nullptr;
    QLabel* m_archivedCount = nullptr;
    QPushButton* m_archivedOpen = nullptr;
    ChatPanel* m_chat = nullptr;
    UpdateManager* m_updater = nullptr;
    QJsonObject m_info;
    QString m_activeDataPath;
    QString m_cacheDirectory;
    std::function<QString()> m_runtimeLogs;
    bool m_loading = false;
    void refreshProfile();
    int m_packageRevision = 0;
    int m_jobRevision = 0;
    QJsonObject m_startingJob;
    void showInstallJob(const QJsonObject& job);
    void beginInstall(const QJsonObject& package);
    void installPackage(const QJsonObject& package, QWidget* owner = nullptr);
    void cancelInstall();
    void pollInstall();
    bool m_detailsPending = false;
    // Hugging Face sign-in (Storage & privacy). The token itself is never kept here.
    void refreshHubAccount();
    void renderHubAccount();
    void hubSignIn();
    void hubSignOut();
    QLabel* m_hubStatus = nullptr;
    QLineEdit* m_hubToken = nullptr;
    QWidget* m_hubEntry = nullptr;
    QPushButton* m_hubSignIn = nullptr;
    QPushButton* m_hubSignOut = nullptr;
    QPushButton* m_hubCreate = nullptr;
    QJsonObject m_hubAccount;
    QString m_hubNotice;
    bool m_hubBusy = false;
    bool m_installPolling = false;
    bool m_restarting = false;
    QTimer* m_installPoll = nullptr;
};
