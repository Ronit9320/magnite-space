#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QWidget>

class PanelResizer;
class BackendClient;
class DatasetDownloads;
class EmptyState;
class HubDetailPage;
class QBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QVBoxLayout;
class TabWidget;

// Discover's Datasets view, built like the models view: Hugging Face datasets as rows (name,
// shape, rows, size, license, downloads, whether it is in the library or ready to train). A row
// opens the dataset's page: Overview, Splits and columns, First rows and the Dataset card.
// Imported datasets are managed in Library › Datasets; downloads go through the import dialog and
// show above the list while they run.
class DatasetHubView : public QWidget {
    Q_OBJECT
public:
    explicit DatasetHubView(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client);
    void setDatasetDownloads(DatasetDownloads *downloads);
    // Loads popular datasets and the local list the first time the view is shown.
    void activate();
    void openDownload(const QString &repo);   // the import dialog on a Hub repository
    // The dataset's page. returnTo names the workspace that asked for it ("Library"), which Back returns to.
    void openDetails(const QString &repo, const QString &returnTo = {});
    void backToList();
    bool showingDetails() const;

signals:
    void datasetsChanged();
    void returnRequested();   // Back on a page opened with returnTo
    void pageChanged();   // the list or a dataset's page is shown: the hub scrolls to the top

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void search(bool append = false);   // append: the next page of the same search
    void renderResults(int from = 0);   // from: the first result without a row yet
    void renderDetails();
    void refreshLocal();                // which Hub datasets are in the library
    void renderDownloads();
    void status(const QString &message, const QString &state = {});
    bool downloaded(const QString &repo) const;
    void updateColumns();

    BackendClient *m_client = nullptr;
    QPointer<DatasetDownloads> m_downloads;
    QWidget *m_list = nullptr;
    QWidget *m_details = nullptr;
    QVBoxLayout *m_detailLayout = nullptr;
    QBoxLayout *m_detailColumns = nullptr;   // tabs beside the side panel, or above it when narrow
    QWidget *m_rail = nullptr;
    QPointer<PanelResizer> m_railResizer;
    TabWidget *m_tabs = nullptr;
    QWidget *m_discover = nullptr;
    QLineEdit *m_search = nullptr;
    QTimer *m_searchDelay = nullptr;
    QLabel *m_resultNote = nullptr;
    QWidget *m_listRule = nullptr;
    QLabel *m_resultCount = nullptr;
    QLabel *m_status = nullptr;
    QWidget *m_downloadsBox = nullptr;
    QVBoxLayout *m_downloadsList = nullptr;
    QWidget *m_listHeader = nullptr;
    QWidget *m_rowHost = nullptr;
    QVBoxLayout *m_rows = nullptr;
    HubDetailPage *m_page = nullptr;
    QString m_selectedRepo;             // the row whose page was opened last
    QJsonArray m_results;
    QPushButton *m_loadMore = nullptr;
    bool m_hasMore = false;
    QSet<QString> m_localRepos;   // Hub repositories already imported (lower case)
    QHash<QString, QJsonObject> m_detailCache;
    QString m_query;
    QString m_detailRepo;
    QString m_returnTo;
    QJsonObject m_detail;
    QString m_detailError;
    bool m_detailLoading = false;
    bool m_searching = false;
    bool m_loaded = false;
    int m_searchGeneration = 0;
    int m_detailGeneration = 0;
};
