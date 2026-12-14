#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QWidget>

class BackendClient;
class DatasetDownloads;
class FlowLayout;
class QLabel;
class QLineEdit;
class QVBoxLayout;
class TabWidget;

// The Model Hub's Datasets view: search Hugging Face datasets as cards, open a dataset's page
// (card text, splits, columns, first rows and how they map onto training samples), download one
// through the import dialog, follow downloads and remove datasets already imported.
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

signals:
    void datasetsChanged();
    void pageChanged();   // the list or a dataset's page is shown: the hub scrolls to the top

private:
    void search();
    void renderResults();
    void renderDetails();
    void refreshLocal();
    void renderLocal(const QJsonArray &datasets);
    void renderDownloads();
    void deleteDataset(const QString &id, const QString &name);
    void status(const QString &message, const QString &state = {});
    bool downloaded(const QString &repo) const;

    BackendClient *m_client = nullptr;
    QPointer<DatasetDownloads> m_downloads;
    QWidget *m_list = nullptr;
    QWidget *m_details = nullptr;
    QVBoxLayout *m_detailLayout = nullptr;
    TabWidget *m_tabs = nullptr;
    QLineEdit *m_search = nullptr;
    QLabel *m_status = nullptr;
    QWidget *m_downloadsBox = nullptr;
    QVBoxLayout *m_downloadsList = nullptr;
    QWidget *m_cardHost = nullptr;
    FlowLayout *m_flow = nullptr;
    QLabel *m_resultsTitle = nullptr;
    QVBoxLayout *m_localList = nullptr;
    QLabel *m_localEmpty = nullptr;
    QJsonArray m_results;
    QSet<QString> m_localRepos;   // Hub repositories already imported
    QString m_detailRepo;
    QJsonObject m_detail;
    QString m_detailError;
    bool m_detailLoading = false;
    bool m_loaded = false;
    int m_searchGeneration = 0;
    int m_detailGeneration = 0;
};
