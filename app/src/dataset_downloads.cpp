#include "dataset_downloads.h"

#include "backend_client.h"
#include "textformat.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <algorithm>

namespace {
QString size(double bytes) {
    return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}
const QString kHistoryKey = QStringLiteral("downloads/datasets");
constexpr int kHistoryKept = 100;
}

DatasetDownloads::DatasetDownloads(QObject *parent) : QObject(parent), m_timer(new QTimer(this)) {
    m_timer->setInterval(700);
    connect(m_timer, &QTimer::timeout, this, &DatasetDownloads::poll);
    for (const auto &entry : QJsonDocument::fromJson(QSettings().value(kHistoryKey).toByteArray()).array())
        if (!entry.toObject().value("repo").toString().isEmpty()) m_history << entry.toObject();
}

void DatasetDownloads::setBackendClient(BackendClient *client) { m_client = client; }

bool DatasetDownloads::isActive(const QJsonObject &job) {
    const auto state = job.value("state").toString();
    return state == "queued" || state == "running" || state == "ingesting";
}

int DatasetDownloads::activeCount() const {
    return int(std::count_if(m_jobs.begin(), m_jobs.end(), [](const QJsonObject &job) { return isActive(job); }));
}

QJsonObject DatasetDownloads::job(const QString &id) const {
    for (const auto &job : m_jobs) if (job.value("id").toString() == id) return job;
    return {};
}

int DatasetDownloads::percent(const QJsonObject &job) {
    const double total = job.value("bytes_total").toDouble();
    if (job.value("state").toString() == "done") return 100;
    if (total <= 0) return 0;
    return qBound(0, int(job.value("bytes_done").toDouble() * 100.0 / total), 100);
}

QString DatasetDownloads::progressText(const QJsonObject &job) {
    const auto state = job.value("state").toString();
    if (state == "done") {
        const int rows = job.value("dataset").toObject().value("rows").toInt();
        return QString("Ready · %1").arg(countOf(rows, "row"));
    }
    if (state == "failed") return job.value("error").toString("Download failed");
    if (state == "cancelled") return "Cancelled";
    if (state == "ingesting") return "Preparing rows for training…";
    if (state == "queued") return "Starting…";
    const double done = job.value("bytes_done").toDouble(), total = job.value("bytes_total").toDouble();
    if (total <= 0) return job.value("message").toString("Starting…") + "…";
    return QString("%1 of %2").arg(size(done), size(total));
}

QString DatasetDownloads::errorText(int status, const QJsonDocument &doc) {
    const auto detail = doc.object().value("detail");
    if (detail.isObject()) return detail.toObject().value("message").toString();
    if (detail.isString()) return detail.toString();
    if (detail.isArray()) return "The request was not valid.";
    return status == 0 ? QStringLiteral("The backend is not reachable.") : QString("Request failed (HTTP %1).").arg(status);
}

void DatasetDownloads::start(const QJsonObject &body, std::function<void(const QString &, const QString &)> done) {
    if (!m_client || !m_client->isReady()) {
        if (done) done({}, "The backend is not ready yet.");
        return;
    }
    m_client->post("/datasets/hub/pull", body, [this, body, done](int status, const QJsonDocument &doc) {
        if (status != 202 || !doc.isObject()) {
            if (done) done({}, errorText(status, doc));
            return;
        }
        auto job = doc.object();
        job["request"] = body;
        m_jobs.prepend(job);
        if (!m_timer->isActive()) m_timer->start();
        emit changed();
        if (done) done(doc.object().value("id").toString(), {});
    });
}

void DatasetDownloads::cancel(const QString &id) {
    if (!m_client || id.isEmpty()) return;
    m_client->post("/datasets/hub/pull/" + id + "/cancel", {}, [this](int status, const QJsonDocument &doc) {
        if (status == 202 && doc.isObject()) update(doc.object());
    });
}

void DatasetDownloads::forget(const QString &id) {
    for (int i = 0; i < m_jobs.size(); ++i) {
        if (m_jobs[i].value("id").toString() == id && !isActive(m_jobs[i])) {
            m_jobs.removeAt(i);
            emit changed();
            return;
        }
    }
}

void DatasetDownloads::poll() {
    if (!m_client || !m_client->isReady() || m_inFlight) return;
    for (const auto &job : m_jobs) {
        if (!isActive(job)) continue;
        ++m_inFlight;
        m_client->get("/datasets/hub/pull/" + job.value("id").toString(), [this, job](int status, const QJsonDocument &doc) {
            --m_inFlight;
            if (status == 200 && doc.isObject()) { update(doc.object()); return; }
            if (status == 404) {   // the backend restarted: the job is gone
                auto lost = job;
                lost["state"] = "failed";
                lost["error"] = "The download stopped when the backend restarted. Start it again.";
                update(lost);
            }
        });
    }
    if (!activeCount()) m_timer->stop();
}

void DatasetDownloads::update(const QJsonObject &job) {
    const auto id = job.value("id").toString();
    for (auto &known : m_jobs) {
        if (known.value("id").toString() != id) continue;
        const bool wasActive = isActive(known);
        const auto request = known.value("request");   // the backend's record does not repeat it
        known = job;
        if (request.isObject()) known["request"] = request;
        if (wasActive && !isActive(known)) remember(known);
        emit changed();
        if (wasActive && !isActive(job)) {
            const auto state = job.value("state").toString();
            if (state == "done") emit finished(job.value("dataset").toObject());
            else if (state == "failed") emit failed(job.value("repo").toString(), job.value("error").toString());
        }
        return;
    }
}

void DatasetDownloads::remember(QJsonObject job) {
    // Downloading the same split again replaces its row, as for models.
    const auto same = [&job](const QJsonObject &entry) {
        for (const char *key : {"repo", "config", "split"})
            if (entry.value(QLatin1String(key)).toString() != job.value(QLatin1String(key)).toString()) return false;
        return true;
    };
    m_history.erase(std::remove_if(m_history.begin(), m_history.end(), same), m_history.end());
    job["finished"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_history.prepend(job);
    while (m_history.size() > kHistoryKept) m_history.removeLast();
    saveHistory();
}

void DatasetDownloads::saveHistory() {
    QJsonArray entries;
    for (const auto &entry : m_history) entries.append(entry);
    QSettings().setValue(kHistoryKey, QJsonDocument(entries).toJson(QJsonDocument::Compact));
}

void DatasetDownloads::retry(const QString &id) {
    for (const auto &entry : std::as_const(m_history)) {
        if (entry.value("id").toString() != id) continue;
        const auto request = entry.value("request").toObject();
        if (request.isEmpty()) return;
        start(request, [self = QPointer<DatasetDownloads>(this), id](const QString &, const QString &error) {
            if (!self || error.isEmpty()) return;
            for (auto &known : self->m_history) {   // it did not start: its row says why
                if (known.value("id").toString() != id) continue;
                known["error"] = error;
                known["tried"] = known.value("tried").toInt() + 1;
            }
            self->saveHistory();
            emit self->changed();
        });
        return;
    }
}

void DatasetDownloads::removeFromHistory(const QString &id) {
    const auto before = m_history.size();
    m_history.erase(std::remove_if(m_history.begin(), m_history.end(),
                                   [&id](const QJsonObject &entry) { return entry.value("id").toString() == id; }), m_history.end());
    if (m_history.size() == before) return;
    saveHistory();
    emit changed();
}

void DatasetDownloads::clearHistory() {
    m_history.clear();
    saveHistory();
    emit changed();
}

void DatasetDownloads::importEarlier() {
    if (QSettings().contains(kHistoryKey) || !m_client || !m_client->isReady()) return;
    m_client->get("/datasets", [self = QPointer<DatasetDownloads>(this)](int status, const QJsonDocument &doc) {
        if (!self || status != 200 || !doc.isArray() || QSettings().contains(kHistoryKey)) return;
        for (const auto &value : doc.array()) {
            const auto dataset = value.toObject();
            const auto source = dataset.value("source").toString();   // hf:<org>/<name>/<subset>/<split>
            const auto repo = hubRepo(source);
            if (repo.isEmpty()) continue;
            self->m_history << QJsonObject{{"id", "dataset:" + dataset.value("id").toString()}, {"state", "done"},
                                           {"repo", repo}, {"config", source.section('/', -2, -2)},
                                           {"split", source.section('/', -1)}, {"dataset", dataset},
                                           {"finished", dataset.value("created_at")}};
        }
        std::stable_sort(self->m_history.begin(), self->m_history.end(), [](const QJsonObject &a, const QJsonObject &b) {
            return a.value("finished").toString() > b.value("finished").toString();
        });
        self->saveHistory();
        emit self->changed();
    });
}
