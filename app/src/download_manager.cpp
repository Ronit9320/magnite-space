#include "download_manager.h"

#include "backend_client.h"
#include "panels/modelcard.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>

namespace {
constexpr int kHistoryLimit = 60;
constexpr int kPollMs = 500;

QString stateKey(DownloadManager::State state) {
    switch (state) {
    case DownloadManager::State::Done: return "done";
    case DownloadManager::State::Cancelled: return "cancelled";
    default: return "failed";
    }
}

DownloadManager::State stateFromKey(const QString &key) {
    if (key == "done") return DownloadManager::State::Done;
    if (key == "cancelled") return DownloadManager::State::Cancelled;
    return DownloadManager::State::Failed;
}

qint64 nowMs() {
    static QElapsedTimer clock;
    if (!clock.isValid()) clock.start();
    return clock.elapsed();
}
}  // namespace

DownloadManager::DownloadManager(QObject *parent) : QObject(parent) {
    m_poll = new QTimer(this);
    m_poll->setInterval(kPollMs);
    connect(m_poll, &QTimer::timeout, this, &DownloadManager::poll);
    loadHistory();
}

void DownloadManager::setBackendClient(BackendClient *client) {
    m_client = client;
}

QString DownloadManager::stateLabel(State state) {
    switch (state) {
    case State::Queued: return "Queued";
    case State::Starting: return "Starting";
    case State::Running: return "Downloading";
    case State::Cancelling: return "Cancelling";
    case State::Done: return "Completed";
    case State::Failed: return "Failed";
    case State::Cancelled: return "Cancelled";
    }
    return {};
}

QString DownloadManager::formatRate(double bytesPerSecond) {
    if (bytesPerSecond < 1) return {};
    return ModelCard::formatBytes(static_cast<qint64>(bytesPerSecond)) + "/s";
}

void DownloadManager::noteEstimate(Item &item, qint64 now) {
    if (item.bytesPerSecond < 1 || item.bytesTotal <= item.bytesDone) {
        item.etaSteady = false;
        item.lastEtaSeconds = -1;
        if (item.bytesPerSecond < 1) item.rateSinceMs = -1;
        return;
    }
    if (item.rateSinceMs < 0) item.rateSinceMs = now;
    const double eta = (item.bytesTotal - item.bytesDone) / item.bytesPerSecond;
    item.etaSteady = now - item.rateSinceMs >= 10000 && item.lastEtaSeconds > 0
                     && qAbs(eta - item.lastEtaSeconds) <= qMax(0.25 * item.lastEtaSeconds, 5.0);
    item.lastEtaSeconds = eta;
}

QString DownloadManager::formatEta(const Item &item) {
    if (!item.etaSteady || item.bytesPerSecond < 1 || item.bytesTotal <= item.bytesDone) return {};
    const qint64 seconds = static_cast<qint64>((item.bytesTotal - item.bytesDone) / item.bytesPerSecond);
    if (seconds >= 48 * 3600) return {};
    if (seconds >= 3600) return QString("%1 h %2 min left").arg(seconds / 3600).arg((seconds % 3600) / 60);
    if (seconds >= 60) return QString("%1 min left").arg((seconds + 30) / 60);
    return QString("%1 s left").arg(qMax<qint64>(1, seconds));
}

bool DownloadManager::isPending(const QString &repo) const {
    for (const auto &item : m_pending)
        if (item.repo.compare(repo, Qt::CaseInsensitive) == 0) return true;
    return false;
}

const DownloadManager::Item *DownloadManager::find(const QString &repo) const {
    for (const auto &item : m_pending)
        if (item.repo.compare(repo, Qt::CaseInsensitive) == 0) return &item;
    for (const auto &item : m_history)
        if (item.repo.compare(repo, Qt::CaseInsensitive) == 0) return &item;
    return nullptr;
}

const DownloadManager::Item *DownloadManager::activeItem() const {
    return !m_pending.isEmpty() && m_pending.first().active() ? &m_pending.first() : nullptr;
}

DownloadManager::Item *DownloadManager::activeMutable() {
    return !m_pending.isEmpty() && m_pending.first().active() ? &m_pending.first() : nullptr;
}

QList<DownloadManager::Item> DownloadManager::pending() const { return m_pending; }

int DownloadManager::pendingCount() const { return m_pending.size(); }

void DownloadManager::enqueue(const QString &repo, const QString &file) {
    Item item;
    item.repo = repo;
    item.file = file;
    append(item);
}

void DownloadManager::enqueueAdapter(const QString &repo, const QString &base, const QString &file) {
    Item item;
    item.repo = repo;
    item.file = file;
    item.adapterBase = base;
    append(item);
}

void DownloadManager::append(const Item &wanted) {
    Item item = wanted;
    item.repo = item.repo.trimmed();
    if (item.repo.isEmpty() || isPending(item.repo)) return;
    item.state = State::Queued;
    m_pending.append(item);
    emit changed();
    startNext();
}

void DownloadManager::retry(const QString &repo) {
    const Item *previous = find(repo);
    if (previous && !previous->adapterBase.isEmpty()) enqueueAdapter(repo, QString(previous->adapterBase), QString(previous->file));
    else enqueue(repo, previous ? previous->file : QString());
}

DownloadManager::FailureAction DownloadManager::failureAction(const Item &item) {
    if (item.state != State::Failed) return {};
    const QString &kind = item.errorKind;
    // Only Hugging Face pages are opened from a failure, whatever the backend sent.
    const bool hubPage = item.errorUrl.startsWith("https://huggingface.co/");
    if (kind == "access_required" && hubPage) return {"Request access", item.errorUrl, false};
    if (kind == "token_permission" && hubPage) return {"Token settings", item.errorUrl, false};
    if (kind == "sign_in_required" || kind == "token_rejected") return {"Sign in", {}, true};
    return {};
}

void DownloadManager::downloadNext(const QString &repo) {
    const auto at = std::find_if(m_pending.begin(), m_pending.end(), [&repo](const Item &item) {
        return item.repo.compare(repo, Qt::CaseInsensitive) == 0 && item.state == State::Queued;
    });
    if (at == m_pending.end()) return;
    const int from = int(at - m_pending.begin());
    const int front = activeItem() ? 1 : 0;   // the running download keeps its place
    if (from == front) return;
    m_pending.move(from, front);
    emit changed();
}

void DownloadManager::startNext() {
    if (m_pending.isEmpty() || activeItem() || !m_client || !m_client->isReady()) return;
    Item &item = m_pending.first();
    item.state = State::Starting;
    item.started = QDateTime::currentDateTime();
    item.progress = 0;
    item.bytesDone = item.bytesTotal = 0;
    item.bytesPerSecond = 0;
    item.rateSinceMs = -1;
    item.lastEtaSeconds = -1;
    item.etaSteady = false;
    item.message.clear();
    item.error.clear();
    item.errorKind.clear();
    item.errorUrl.clear();
    m_rateBytes = 0;
    m_rateAtMs = nowMs();
    const QString repo = item.repo;
    QJsonObject body{{"ref", repo}, {"source", "huggingface"}};
    if (!item.file.isEmpty()) body["file"] = item.file;
    emit started(repo);
    emit changed();
    QPointer<DownloadManager> guard(this);
    const auto accepted = [guard, repo](int code, const QJsonDocument &document) {
        if (!guard) return;
        Item *active = guard->activeMutable();
        if (!active || active->repo != repo) return;
        const QString id = document.object().value("id").toString();
        if (code != 202 || id.isEmpty()) {
            const QString detail = document.object().value("detail").toString();
            guard->finishActive(State::Failed, detail.isEmpty() ? QString("Could not start the download (HTTP %1).").arg(code)
                                                                : "Could not start the download. " + detail);
            return;
        }
        active->job = id;
        if (active->state == State::Cancelling) guard->sendCancel();
        else active->state = State::Running;
        guard->m_poll->start();
        guard->poll();
        emit guard->changed();
    };
    if (item.adapterBase.isEmpty()) m_client->post("/models/pull", body, accepted);
    else {
        QJsonObject adapter{{"repo", repo}, {"base_model", item.adapterBase}};
        if (!item.file.isEmpty()) adapter["file"] = item.file;
        m_client->post("/adapters/pull", adapter, accepted);
    }
}

void DownloadManager::cancel(const QString &repo) {
    for (int i = 0; i < m_pending.size(); ++i) {
        Item &item = m_pending[i];
        if (item.repo.compare(repo, Qt::CaseInsensitive) != 0) continue;
        if (item.state == State::Queued) {
            m_pending.removeAt(i);
            emit changed();
            return;
        }
        if (item.state == State::Cancelling) return;
        item.state = State::Cancelling;
        emit changed();
        if (!item.job.isEmpty()) sendCancel();
        return;
    }
}

void DownloadManager::sendCancel() {
    Item *active = activeMutable();
    if (!active || active->job.isEmpty()) return;
    if (!m_client || !m_client->isReady()) {
        active->state = State::Running;
        emit notice("Could not cancel the download: the local service is not ready.", true);
        emit changed();
        return;
    }
    const QString job = active->job;
    QPointer<DownloadManager> guard(this);
    m_client->post("/models/pull/" + job + "/cancel", {}, [guard, job](int code, const QJsonDocument &document) {
        if (!guard) return;
        Item *item = guard->activeMutable();
        if (!item || item->job != job) return;
        if (code == 200 || code == 202) return;   // the poll reports "cancelled"
        if (code == 404) { guard->finishActive(State::Cancelled, "Download cancelled."); return; }
        item->state = State::Running;
        const QString detail = document.object().value("detail").toString();
        emit guard->notice("Could not cancel the download of " + item->repo + ". " +
                           (detail.isEmpty() ? QString("HTTP %1").arg(code) : detail), true);
        emit guard->changed();
    });
}

void DownloadManager::poll() {
    Item *active = activeMutable();
    if (!active || active->job.isEmpty() || m_polling || !m_client || !m_client->isReady()) return;
    m_polling = true;
    const QString job = active->job;
    QPointer<DownloadManager> guard(this);
    m_client->get("/models/pull/" + job, [guard, job](int code, const QJsonDocument &document) {
        if (!guard) return;
        guard->m_polling = false;
        Item *item = guard->activeMutable();
        if (!item || item->job != job) return;
        if (code == 404) {
            guard->finishActive(State::Failed, "The download stopped because the local service restarted. Retry to resume it.");
            return;
        }
        if (code != 200) return;   // transient; keep polling
        const QJsonObject status = document.object();
        const qint64 done = static_cast<qint64>(status.value("bytes_done").toDouble());
        const qint64 now = nowMs();
        if (done > guard->m_rateBytes && now > guard->m_rateAtMs) {
            const double instant = 1000.0 * (done - guard->m_rateBytes) / double(now - guard->m_rateAtMs);
            item->bytesPerSecond = item->bytesPerSecond <= 0 ? instant : 0.75 * item->bytesPerSecond + 0.25 * instant;
            guard->m_rateBytes = done;
            guard->m_rateAtMs = now;
        } else if (now - guard->m_rateAtMs > 5000) {
            item->bytesPerSecond = 0;   // stalled (e.g. waiting to retry)
        }
        item->bytesDone = done;
        item->bytesTotal = static_cast<qint64>(status.value("bytes_total").toDouble());
        noteEstimate(*item, now);
        item->progress = status.value("progress").toDouble();
        item->message = status.value("message").toString();
        const QString value = status.value("status").toString();
        if (value == "done") guard->finishActive(State::Done, item->adapterBase.isEmpty() ? "Downloaded and ready in Library."
                                                                                    : "Downloaded. Find it in Library → Adapters.");
        else if (value == "cancelled") guard->finishActive(State::Cancelled, "Download cancelled. Partial files were removed.");
        else if (value == "error") {
            const QString error = status.value("error").toString();
            item->errorKind = status.value("error_kind").toString();
            item->errorUrl = status.value("error_url").toString();
            guard->finishActive(State::Failed, error.isEmpty() ? "Download failed." : error);
        } else emit guard->changed();
    });
}

void DownloadManager::finishActive(State state, const QString &message) {
    Item *active = activeMutable();
    if (!active) return;
    m_poll->stop();
    m_polling = false;
    Item done = *active;
    m_pending.removeFirst();
    done.state = state;
    done.finished = QDateTime::currentDateTime();
    done.bytesPerSecond = 0;
    if (state == State::Done) { done.progress = 100; done.bytesDone = qMax(done.bytesDone, done.bytesTotal); }
    done.error = state == State::Done ? QString() : message;
    done.message = message;
    for (int i = m_history.size() - 1; i >= 0; --i)
        if (m_history[i].repo.compare(done.repo, Qt::CaseInsensitive) == 0) m_history.removeAt(i);
    m_history.prepend(done);
    while (m_history.size() > kHistoryLimit) m_history.removeLast();
    saveHistory();
    emit changed();
    emit finished(done.repo, state == State::Done, message);
    if (state == State::Cancelled) emit cancelled(done.repo, message);
    if (state == State::Failed) emit failed(done.repo, message);
    if (state != State::Done) refreshPartials();
    startNext();
}

void DownloadManager::removeFromHistory(const QString &repo) {
    bool removed = false;
    for (int i = m_history.size() - 1; i >= 0; --i)
        if (m_history[i].repo.compare(repo, Qt::CaseInsensitive) == 0) { m_history.removeAt(i); removed = true; }
    if (!removed) return;
    saveHistory();
    emit changed();
}

void DownloadManager::clearHistory() {
    if (m_history.isEmpty()) return;
    m_history.clear();
    saveHistory();
    emit changed();
}

void DownloadManager::refreshPartials() {
    if (!m_client || !m_client->isReady()) return;
    QPointer<DownloadManager> guard(this);
    m_client->get("/models/partials", [guard](int code, const QJsonDocument &document) {
        if (!guard || code != 200 || !document.isArray()) return;
        guard->m_partials.clear();
        for (const auto &entry : document.array()) guard->m_partials << entry.toObject();
        emit guard->partialsChanged();
    });
    // Starting from a backend that just became ready: run anything that was queued meanwhile.
    startNext();
}

void DownloadManager::deletePartial(const QString &repo) {
    if (!m_client || !m_client->isReady()) return;
    QUrlQuery query;
    query.addQueryItem("repo", repo);
    QPointer<DownloadManager> guard(this);
    m_client->remove("/models/partials?" + query.toString(QUrl::FullyEncoded), [guard, repo](int code, const QJsonDocument &document) {
        if (!guard) return;
        if (code != 200 && code != 204 && code != 404) {
            const QString detail = document.object().value("detail").toString();
            emit guard->notice("Could not remove the partial files of " + repo + ". " +
                               (detail.isEmpty() ? QString("HTTP %1").arg(code) : detail), true);
        }
        guard->refreshPartials();
    });
}

void DownloadManager::loadHistory() {
    const auto document = QJsonDocument::fromJson(QSettings().value("downloads/history").toByteArray());
    for (const auto &value : document.array()) {
        const QJsonObject entry = value.toObject();
        Item item;
        item.repo = entry.value("repo").toString();
        if (item.repo.isEmpty()) continue;
        item.file = entry.value("file").toString();
        item.adapterBase = entry.value("adapter_base").toString();
        item.errorKind = entry.value("error_kind").toString();
        item.errorUrl = entry.value("error_url").toString();
        item.state = stateFromKey(entry.value("state").toString());
        item.bytesDone = static_cast<qint64>(entry.value("bytes_done").toDouble());
        item.bytesTotal = static_cast<qint64>(entry.value("bytes_total").toDouble());
        item.progress = entry.value("progress").toDouble();
        item.message = entry.value("message").toString();
        item.error = item.state == State::Done ? QString() : item.message;
        item.started = QDateTime::fromString(entry.value("started").toString(), Qt::ISODate);
        item.finished = QDateTime::fromString(entry.value("finished").toString(), Qt::ISODate);
        m_history << item;
    }
}

void DownloadManager::saveHistory() const {
    QJsonArray entries;
    for (const auto &item : m_history) {
        entries.append(QJsonObject{
            {"repo", item.repo}, {"state", stateKey(item.state)}, {"file", item.file}, {"adapter_base", item.adapterBase},
            {"error_kind", item.errorKind}, {"error_url", item.errorUrl},
            {"bytes_done", double(item.bytesDone)}, {"bytes_total", double(item.bytesTotal)},
            {"progress", item.progress}, {"message", item.message},
            {"started", item.started.toString(Qt::ISODate)}, {"finished", item.finished.toString(Qt::ISODate)},
        });
    }
    QSettings().setValue("downloads/history", QJsonDocument(entries).toJson(QJsonDocument::Compact));
}
