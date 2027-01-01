#pragma once

#include "panels/basepanel.h"
#include "panels/hubfilterdialog.h"
#include "widgets/emptystate.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <functional>

class AdaptersTab;
class BackendClient;
class DatasetDownloads;
class DatasetHubView;
class DownloadManager;
class QButtonGroup;
class Button;
class ComboBox;
class HubDetailPage;
class QBoxLayout;
class QCheckBox;
class QJsonDocument;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;
class TabWidget;

// Native discovery workspace. Local model management lives in Library.
class ModelHubPanel : public BasePanel {
    Q_OBJECT
public:
    explicit ModelHubPanel(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client);
    // Shares the app-wide download queue; until then the panel uses its own.
    void setDownloadManager(DownloadManager *manager);
    DownloadManager *downloads() const { return m_downloads; }
    // Hugging Face dataset downloads, shared with Training.
    void setDatasetDownloads(DatasetDownloads *downloads);
    DatasetHubView *datasetView() const { return m_datasetView; }
    QString settingsJson() const override;
    void applySettingsJson(const QString &json) override;

signals:
    void loadRequested(const QString &id);
    void modelsChanged();
    void searchFinished(bool succeeded);
    void deviceUpdated();
    void downloadFinished(bool success);
    void downloadActivity(const QString &repo, const QString &status, const QString &detail);
    void modelRemoved(const QString &id);
    void downloadsRequested();
    void adapterInLibraryRequested(const QString &adapterId);
    // Back on a model page opened by revealRepositoryFrom: return to that workspace.
    void returnRequested();
    // A dataset was downloaded, imported or deleted from the Datasets view.
    void datasetsChanged();

public slots:
    void refresh();
    void revealRepository(const QString &repo) { m_returnTo.clear(); openDetails(repo); }
    // Opens a model page whose Back button returns to another workspace ("Library").
    void revealRepositoryFrom(const QString &repo, const QString &returnTo) { m_returnTo = returnTo; openDetails(repo); }
    void refreshLocalState();
    // The Datasets view instead of models; with a repository, its download dialog too.
    void showDatasets(const QString &repo = {});
    // A dataset's page, opened from another workspace; Back returns there (returnRequested).
    void revealDatasetFrom(const QString &repo, const QString &returnTo);
    void showModels();

protected:
    void showEvent(QShowEvent *event) override;

private:
    using Reply = std::function<void(int, const QJsonDocument &)>;
    void request(const QString &path, Reply reply);
    void setupDiscovery();
    void search(bool append = false);
    void renderCards();
    void openFilters();
    void applyFilters(const HubFilters &filters);
    double availableMemory() const;   // bytes free now; 0 when unknown
    void toggleComparison(const QString &repo, bool checked);
    void showComparison();
    void openDetails(const QString &repo);
    void renderDetails();
    void loadSimilar(const QString &repo, quint64 generation);
    void renderSimilar();
    void backToDiscovery();
    void goBack();
    void updateEstimate();
    void refreshDevice();
    void updateDeviceUi();
    void showDeviceDetails();
    void updateFitBadges();
    void updateVariantTable();
    void startDownload();
    void startAdapterDownload(const QString &file = {});   // the open page is an adapter's
    void ggufAdapterAction();
    void confirmAdapterDownload(const QString &repo, const QString &file, const QJsonValue &size, const QJsonObject &state);
    void startVariantDownload();
    void updateCompareAvailability();
    void updateVariantAction();
    void cancelDownload();
    void deleteLocalModel();
    void confirmAndDelete(const QString &id, double sizeMb, int dependentAdapters);
    void onDownloadFinished(const QString &repo, bool success, const QString &message);
    bool downloading(const QString &repo) const;
    bool downloadingModel(const QString &repo) const;
    void updateDownloadUi();
    void status(const QString &message, const QString &tone = {});

    BackendClient *m_client = nullptr;
    QStackedWidget *m_pages = nullptr;
    QButtonGroup *m_viewTabs = nullptr;    // Models | Datasets
    DatasetHubView *m_datasetView = nullptr;
    int m_modelsPage = 0;                  // the models page to return to (discovery or details)
    QWidget *m_discovery = nullptr;
    QWidget *m_details = nullptr;
    QVBoxLayout *m_detailLayout = nullptr;
    QWidget *m_kind = nullptr;           // Models | Datasets
    QWidget *m_modelTools = nullptr;     // search, sort and Filters: the model list's toolbar
    QLineEdit *m_search = nullptr;
    QTimer *m_searchDelay = nullptr;     // search runs once typing pauses
    QPushButton *m_filterButton = nullptr;
    QLabel *m_filterBadge = nullptr;
    QLabel *m_activeFilters = nullptr;
    HubFilters m_filters;
    ComboBox *m_sort = nullptr;
    QWidget *m_deviceStrip = nullptr;
    QLabel *m_deviceFree = nullptr;
    QLabel *m_device = nullptr;
    QLabel *m_deviceMeta = nullptr;
    QProgressBar *m_deviceUsage = nullptr;
    QPushButton *m_deviceButton = nullptr;
    QLabel *m_detailDevice = nullptr;
    QLabel *m_estimateDetail = nullptr;
    QLabel *m_memoryStatus = nullptr;
    QWidget *m_memoryBar = nullptr;
    QString m_deviceError;
    QLabel *m_status = nullptr;
    QLabel *m_resultCount = nullptr;
    EmptyState *m_empty = nullptr;
    QWidget *m_listRule = nullptr;
    QWidget *m_toolbar = nullptr;
    QWidget *m_toolbarRule = nullptr;
    QWidget *m_listHeader = nullptr;
    QWidget *m_rowHost = nullptr;
    QVBoxLayout *m_rows = nullptr;
    QString m_selectedRepo;              // the row whose page was opened last
    QPushButton *m_loadMore = nullptr;
    QWidget *m_compareTray = nullptr;
    QLabel *m_compareCount = nullptr;
    QPushButton *m_compareButton = nullptr;
    QWidget *m_downloadStrip = nullptr;
    QLabel *m_downloadText = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_detailAction = nullptr;
    QPushButton *m_variantDownload = nullptr;   // downloads the selected GGUF variant alone
    QPushButton *m_detailDelete = nullptr;
    QLabel *m_detailStatus = nullptr;
    ComboBox *m_weight = nullptr;
    ComboBox *m_context = nullptr;
    QLabel *m_estimate = nullptr;
    TabWidget *m_tabs = nullptr;
    HubDetailPage *m_page = nullptr;
    QLabel *m_detailFit = nullptr;
    QTableWidget *m_variantTable = nullptr;
    DownloadManager *m_downloads = nullptr;
    QWidget *m_detailProgress = nullptr;
    QLabel *m_detailProgressText = nullptr;
    QProgressBar *m_detailProgressBar = nullptr;
    QPushButton *m_detailCancel = nullptr;
    QPushButton *m_viewDownloads = nullptr;
    AdaptersTab *m_adapters = nullptr;
    QPushButton *m_detailGguf = nullptr;   // an adapter page's GGUF files
    QWidget *m_similarHost = nullptr;   // "Similar models" at the foot of a model's page

    QList<QJsonObject> m_models;
    QHash<QString, QJsonObject> m_metadata;
    QSet<QString> m_compared;
    QHash<QString, QJsonObject> m_comparisonData;
    QString m_renderedRepo;
    QJsonObject m_detailData;
    QString m_detailRepo;
    QString m_returnTo;   // a workspace name when the open page came from it
    QString m_query;
    int m_offset = 0;
    quint64 m_searchGeneration = 0;
    quint64 m_detailGeneration = 0;
    bool m_searching = false;
    bool m_loaded = false;
    bool m_hasMore = false;
    bool m_detailLoading = false;
    QString m_detailError;
    QString m_similarFor;               // the repo the similar models below were found for
    QString m_similarNote;              // what the list is: the model's family, or its task
    QList<QJsonObject> m_similar;
    bool m_similarLoading = false;
    QJsonObject m_telemetry;
    bool m_deviceLoading = false;
    bool m_deleting = false;
    int m_discoveryScroll = -1;   // list position to return to from a model's details
    QHash<QString, QJsonObject> m_localModels;   // lower-case repo -> registry record
};
