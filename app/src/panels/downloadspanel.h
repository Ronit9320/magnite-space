#pragma once

#include "panels/basepanel.h"

#include <QHash>
#include <QPointer>

class DatasetDownloads;
class DownloadManager;
class ProgressBar;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Models › Downloads in four groups: In progress (progress, speed, time left, Cancel), Queued
// (Download next, Remove), Unfinished (partial files left in the model cache: Resume, Delete
// files) and History (finished, failed and cancelled, with Retry and the fix a failure needs).
// Dataset downloads, which run on their own rather than in the queue, share In progress and History.
class DownloadsPanel : public BasePanel {
    Q_OBJECT
public:
    explicit DownloadsPanel(DownloadManager *downloads, QWidget *parent = nullptr);
    void setDatasetDownloads(DatasetDownloads *datasets);
    void useAsTab();
    // "Clear history", which the Models header shows (it is visible only while there is history).
    QWidget *headerAction() const;

signals:
    void openRepository(const QString &repo);
    void openDataset(const QString &id);           // a downloaded dataset, in the Library
    void signInRequested();                        // a failure needs a Hugging Face sign-in
    void browseRequested();
    void closeRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void rebuild();
    QWidget *m_title = nullptr;
    QWidget *m_close = nullptr;
    void updateLive();
    void renderPending();     // In progress and Queued
    void renderPartials();
    void renderHistory();
    void addDatasetHistory(const QJsonObject &job, bool first);
    void updateEmpty();       // one page-level empty state when every group is empty
    QString structure() const;

    struct LiveRow {
        QPointer<QLabel> status;
        QPointer<QLabel> time;
        QPointer<QLabel> pill;
        QPointer<ProgressBar> bar;
        QPointer<QPushButton> cancel;
    };

    DownloadManager *m_downloads;
    QPointer<DatasetDownloads> m_datasets;
    QVBoxLayout *m_pending = nullptr;
    QVBoxLayout *m_queued = nullptr;
    QWidget *m_queuedCard = nullptr;
    QVBoxLayout *m_partials = nullptr;
    QVBoxLayout *m_history = nullptr;
    QWidget *m_partialCard = nullptr;
    QPushButton *m_clearHistory = nullptr;
    QLabel *m_summary = nullptr;
    QWidget *m_empty = nullptr;
    QWidget *m_browse = nullptr;
    QHash<QString, LiveRow> m_live;
    QString m_structure;
};
