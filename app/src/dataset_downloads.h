#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class BackendClient;
class QJsonDocument;
class QTimer;

// Hugging Face dataset downloads started from this app: Training's import dialog and the Model Hub's
// Datasets view share one list. Each job is the backend's record ({id, repo, config, split, state,
// bytes_done, bytes_total, rows_done, rows_target, dataset, error, error_kind, error_url}); running
// ones are polled until they finish. Finished ones are also kept, across launches, for Models › Downloads.
class DatasetDownloads : public QObject {
    Q_OBJECT
public:
    explicit DatasetDownloads(QObject *parent = nullptr);
    void setBackendClient(BackendClient *client);

    // Starts POST /datasets/hub/pull; done(job id, error) runs once the backend answers.
    void start(const QJsonObject &body, std::function<void(const QString &job, const QString &error)> done = {});
    void cancel(const QString &job);
    void forget(const QString &job);   // drops a finished job from the list

    QList<QJsonObject> jobs() const { return m_jobs; }   // newest first
    QJsonObject job(const QString &id) const;
    int activeCount() const;

    // Finished, failed and cancelled downloads, newest first, saved between launches: the job's record with
    // `finished` (ISO date) and, when this app started it, `request` (what start() was given).
    const QList<QJsonObject> &history() const { return m_history; }
    void retry(const QString &job);              // starts a past download again
    void removeFromHistory(const QString &job);
    void clearHistory();
    // Once per installation: Hugging Face datasets downloaded before this history was kept.
    void importEarlier();

    // The repository in a downloaded dataset's stored source, "hf:<repository>/<subset>/<split>"; "" for any other source.
    static QString hubRepo(const QString &source) { return source.startsWith("hf:") ? source.mid(3).section('/', 0, -3) : QString(); }
    static bool isActive(const QJsonObject &job);
    // "12.3 MB of 40 MB · 3,000 rows" style progress for a job.
    static QString progressText(const QJsonObject &job);
    static int percent(const QJsonObject &job);
    // The backend's error: a plain detail string, or {message, kind, url}.
    static QString errorText(int status, const QJsonDocument &doc);

signals:
    void changed();                              // a job or the history
    void finished(const QJsonObject &dataset);   // the new dataset record
    void failed(const QString &repo, const QString &message);

private:
    void poll();
    void update(const QJsonObject &job);
    void remember(QJsonObject job);
    void saveHistory();

    BackendClient *m_client = nullptr;
    QTimer *m_timer = nullptr;
    QList<QJsonObject> m_jobs;
    QList<QJsonObject> m_history;
    int m_inFlight = 0;
};
