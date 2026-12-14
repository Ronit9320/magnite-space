#pragma once

#include <QJsonArray>
#include <QPointer>
#include <QWidget>

class BackendClient;
class DatasetDownloads;
class FlowLayout;
class QLabel;
class QLineEdit;
class QVBoxLayout;

// The Model Hub's Datasets view: search Hugging Face datasets and download one for training
// (through the import dialog), follow downloads, and remove datasets already imported.
class DatasetHubView : public QWidget {
    Q_OBJECT
public:
    explicit DatasetHubView(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client);
    void setDatasetDownloads(DatasetDownloads *downloads);
    // Loads popular datasets and the local list the first time the view is shown.
    void activate();
    void openDownload(const QString &repo);   // the import dialog on a Hub repository

signals:
    void datasetsChanged();

private:
    void search();
    void renderResults(const QJsonArray &results);
    void refreshLocal();
    void renderLocal(const QJsonArray &datasets);
    void renderDownloads();
    void deleteDataset(const QString &id, const QString &name);
    void status(const QString &message, const QString &state = {});

    BackendClient *m_client = nullptr;
    QPointer<DatasetDownloads> m_downloads;
    QLineEdit *m_search = nullptr;
    QLabel *m_status = nullptr;
    QWidget *m_downloadsBox = nullptr;
    QVBoxLayout *m_downloadsList = nullptr;
    QWidget *m_cardHost = nullptr;
    FlowLayout *m_flow = nullptr;
    QLabel *m_resultsTitle = nullptr;
    QVBoxLayout *m_localList = nullptr;
    QLabel *m_localEmpty = nullptr;
    bool m_loaded = false;
    int m_searchGeneration = 0;
};
