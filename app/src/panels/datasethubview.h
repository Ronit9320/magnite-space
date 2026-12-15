#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QWidget>

class BackendClient;
class DatasetDownloads;
class EmptyState;
class FlowLayout;
class QBoxLayout;
class QButtonGroup;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;
class TabWidget;

// The Model Hub's Datasets view, built like the models view. Discover lists Hugging Face datasets
// as cards; Your datasets lists what is imported. A card opens the dataset's page: its facts, the
// publisher's card, splits, columns and first rows, and whether its columns are ready to train on.
// Downloads go through the import dialog and show above both lists while they run.
class DatasetHubView : public QWidget {
    Q_OBJECT
public:
    explicit DatasetHubView(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client);
    void setDatasetDownloads(DatasetDownloads *downloads);
    // Loads popular datasets and the local list the first time the view is shown.
    void activate();
    void openDownload(const QString &repo);   // the import dialog on a Hub repository
    void openDetails(const QString &repo);    // the dataset's page
    void backToList();
    bool showingDetails() const;
    void showLocal(bool local);               // Your datasets instead of Discover

signals:
    void datasetsChanged();
    void pageChanged();   // the list or a dataset's page is shown: the hub scrolls to the top

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void search(bool append = false);   // append: the next page of the same search
    void renderResults(int from = 0);   // from: the first result without a card yet
    void renderDetails();
    void refreshLocal();
    void renderLocal();
    void renderDownloads();
    void deleteDataset(const QString &id, const QString &name, const QString &linkedFolder = {});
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
    TabWidget *m_tabs = nullptr;
    QButtonGroup *m_views = nullptr;
    QWidget *m_discover = nullptr;
    QWidget *m_local = nullptr;
    QLineEdit *m_search = nullptr;
    QLabel *m_resultCount = nullptr;
    QLabel *m_status = nullptr;
    QWidget *m_downloadsBox = nullptr;
    QVBoxLayout *m_downloadsList = nullptr;
    QWidget *m_cardHost = nullptr;
    FlowLayout *m_flow = nullptr;
    QLabel *m_localCount = nullptr;
    EmptyState *m_localEmpty = nullptr;
    QVBoxLayout *m_localList = nullptr;
    QJsonArray m_results;
    QPushButton *m_loadMore = nullptr;
    bool m_hasMore = false;
    QJsonArray m_localDatasets;
    QSet<QString> m_localRepos;   // Hub repositories already imported (lower case)
    QHash<QString, QJsonObject> m_detailCache;
    QString m_query;
    QString m_detailRepo;
    QJsonObject m_detail;
    QString m_detailError;
    bool m_detailLoading = false;
    bool m_searching = false;
    bool m_loaded = false;
    int m_searchGeneration = 0;
    int m_detailGeneration = 0;
};
