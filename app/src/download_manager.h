#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

class BackendClient;
class QTimer;

// One place that owns every model download: the active job, the queue behind it,
// finished history and unfinished (partial) downloads left in the model cache.
// The Hub, the Downloads workspace and the main window all read from it.
class DownloadManager : public QObject {
    Q_OBJECT
public:
    enum class State { Queued, Starting, Running, Cancelling, Done, Failed, Cancelled };

    struct Item {
        QString repo;
        QString file;             // one GGUF file, or empty for the whole repository (or its standard adapter)
        QString adapterBase;      // the model an adapter is for; empty for models
        QString job;
        State state = State::Queued;
        double progress = 0;      // 0..100
        qint64 bytesDone = 0;
        qint64 bytesTotal = 0;
        double bytesPerSecond = 0;
        qint64 rateSinceMs = -1;      // when the current run of rate samples began
        double lastEtaSeconds = -1;
        bool etaSteady = false;       // set by noteEstimate()
        QString message;          // backend's live status ("Retrying in 8s…")
        QString error;
        QString errorKind;        // backend's failure kind ("access_required", "network", ...), empty if unknown
        QString errorUrl;         // a page that fixes the failure, if any
        QDateTime started;
        QDateTime finished;
        bool active() const { return state == State::Starting || state == State::Running || state == State::Cancelling; }
        bool pending() const { return state == State::Queued || active(); }
    };

    explicit DownloadManager(QObject *parent = nullptr);
    void setBackendClient(BackendClient *client);

    // Starts at once when nothing else is downloading; otherwise waits in the queue.
    void enqueue(const QString &repo, const QString &file = {});
    // A LoRA adapter for the model `base`: it goes to the adapter store, not the model library.
    // `file` is one GGUF adapter of the repository; without it the standard adapter is fetched.
    void enqueueAdapter(const QString &repo, const QString &base, const QString &file = {});
    // Downloads the same thing again: the repository, the one GGUF variant or the adapter it was.
    void retry(const QString &repo);
    // Cancels the running download or takes a queued one out of the queue.
    void cancel(const QString &repo);
    // Moves a queued download to the front of the queue: it starts when the current one ends.
    void downloadNext(const QString &repo);
    void removeFromHistory(const QString &repo);
    void clearHistory();

    bool isPending(const QString &repo) const;
    const Item *find(const QString &repo) const;   // pending first, then the latest history entry
    const Item *activeItem() const;
    QList<Item> pending() const;                   // active first, then the queue in order
    const QList<Item> &history() const { return m_history; }
    int pendingCount() const;

    // Unfinished downloads left in the Hub cache: {repo, bytes, files, modified, ...}.
    void refreshPartials();
    void deletePartial(const QString &repo);
    const QList<QJsonObject> &partials() const { return m_partials; }

    // What fixes a failed download besides retrying it: open a page, or sign in to Hugging Face.
    struct FailureAction {
        QString label;            // empty when retrying is the only remedy
        QString url;              // opened in the browser
        bool signIn = false;      // open Settings at the Hugging Face account instead
    };
    static FailureAction failureAction(const Item &item);

    static QString stateLabel(State state);
    static QString formatRate(double bytesPerSecond);
    static QString formatEta(const Item &item);
    // After each rate sample: the estimate is steady once the rate has been measured for 10 s
    // and two consecutive estimates agree within 25% (or 5 s), so a first sample never shows "40 h".
    static void noteEstimate(Item &item, qint64 nowMs);

signals:
    void changed();                                // any item, queue or history changed
    void partialsChanged();
    void started(const QString &repo);
    void finished(const QString &repo, bool success, const QString &message);
    void cancelled(const QString &repo, const QString &message);
    void failed(const QString &repo, const QString &message);
    void notice(const QString &message, bool error);   // cancel/start problems worth telling the user

private:
    void append(const Item &item);
    void startNext();
    void poll();
    void sendCancel();
    void finishActive(State state, const QString &message);
    void loadHistory();
    void saveHistory() const;
    Item *activeMutable();

    BackendClient *m_client = nullptr;
    QTimer *m_poll = nullptr;
    QList<Item> m_pending;   // [0] is the active one when it is active()
    QList<Item> m_history;   // newest first
    QList<QJsonObject> m_partials;
    bool m_polling = false;
    qint64 m_rateBytes = 0;
    qint64 m_rateAtMs = 0;
};
