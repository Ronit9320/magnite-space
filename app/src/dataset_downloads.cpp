#include "dataset_downloads.h"

#include "backend_client.h"
#include "textformat.h"

#include <QJsonDocument>
#include <QLocale>
#include <QTimer>

namespace {
QString size(double bytes) {
    return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}
}

DatasetDownloads::DatasetDownloads(QObject *parent) : QObject(parent), m_timer(new QTimer(this)) {
    m_timer->setInterval(700);
    connect(m_timer, &QTimer::timeout, this, &DatasetDownloads::poll);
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
    m_client->post("/datasets/hub/pull", body, [this, done](int status, const QJsonDocument &doc) {
        if (status != 202 || !doc.isObject()) {
            if (done) done({}, errorText(status, doc));
            return;
        }
        m_jobs.prepend(doc.object());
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
        known = job;
        emit changed();
        if (wasActive && !isActive(job)) {
            const auto state = job.value("state").toString();
            if (state == "done") emit finished(job.value("dataset").toObject());
            else if (state == "failed") emit failed(job.value("repo").toString(), job.value("error").toString());
        }
        return;
    }
}
