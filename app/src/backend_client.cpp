#include "backend_client.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QSaveFile>
#include <memory>

BackendClient::BackendClient(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

void BackendClient::setBaseUrl(const QString &url) {
    if (url == m_baseUrl) return;
    m_baseUrl = url;
    emit baseUrlChanged();
}

void BackendClient::abortAll() {
    for (auto *reply : m_nam->findChildren<QNetworkReply*>()) {
        reply->abort();
    }
}

void BackendClient::abortStream() {
    if (m_streamReply) {
        m_streamReply->abort();
        m_streamReply = nullptr;
    }
}

void BackendClient::get(const QString &path, Callback onDone) {
    send("GET", path, QJsonObject(), onDone);
}

QNetworkReply *BackendClient::post(const QString &path, const QJsonObject &body, Callback onDone) {
    return send("POST", path, body, onDone);
}

void BackendClient::remove(const QString &path, Callback onDone) {
    send("DELETE", path, QJsonObject(), onDone);
}

void BackendClient::put(const QString &path, const QJsonObject &body, Callback onDone) {
    send("PUT", path, body, onDone);
}

QNetworkRequest BackendClient::request(const QString &path) const {
    QNetworkRequest req(QUrl(m_baseUrl + path));
    if (!m_authToken.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + m_authToken.toUtf8());
    return req;
}

// Chat can fail before the first streaming event. Both transports use the same error headers.
static QString runtimeHint(QNetworkReply* reply, int status) {
    if (status < 400) return {};
    const auto feature = reply->rawHeader("X-Magnite-Runtime");
    if (feature == "torch-ml" || feature == "rag" || feature == "graphics")
        return QString::fromLatin1(feature);
    return {};
}

QNetworkReply *BackendClient::send(const QString &method, const QString &path,
                                   const QJsonObject &body, Callback onDone) {
    QNetworkRequest req = request(path);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    // Model initialization and embedding can outlast vLLM's 240s startup budget.
    req.setTransferTimeout(600000);

    QNetworkReply *reply = nullptr;
    if (method == "GET") {
        reply = m_nam->get(req);
    } else if (method == "POST") {
        reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    } else if (method == "PUT") {
        reply = m_nam->put(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    } else if (method == "DELETE") {
        reply = m_nam->deleteResource(req);
    } else {
        return nullptr;
    }

    connect(reply, &QNetworkReply::finished, this, [this, reply, onDone]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QByteArray data = reply->readAll();
        QJsonDocument doc;
        if (!data.isEmpty()) {
            QJsonParseError err;
            doc = QJsonDocument::fromJson(data, &err);
            if (err.error != QJsonParseError::NoError) {
                doc = QJsonDocument(QJsonObject{{"error", QString::fromUtf8(data)}});
            }
        }
        if (reply->error() != QNetworkReply::NoError && doc.isNull())
            doc = QJsonDocument(QJsonObject{{"detail", reply->errorString() +
                ". Refresh status before retrying: server work may still be running."}});
        if (const auto feature = runtimeHint(reply, status); !feature.isEmpty())
            emit runtimeHelpAvailable(feature);
        if (onDone) {
            onDone(status, doc);
        }
    });
    return reply;
}

QNetworkReply *BackendClient::streamGet(const QString &path, qint64 after,
    std::function<void(qint64)> onEvent, SseDone onDone) {
    auto req = request(path);
    req.setRawHeader("Accept", "text/event-stream");
    if (after > 0) req.setRawHeader("Last-Event-ID", QByteArray::number(after));
    req.setTransferTimeout(40000); // The backend sends keepalives every 15 seconds.
    auto *reply = m_nam->get(req);
    auto buffer = std::make_shared<QByteArray>();
    const auto drain = [reply, buffer, onEvent] {
        buffer->append(reply->readAll());
        qsizetype end;
        while ((end = buffer->indexOf("\n\n")) >= 0) {
            const auto frame = buffer->left(end);
            buffer->remove(0, end + 2);
            for (const auto &line : frame.split('\n')) {
                if (!line.startsWith("id:")) continue;
                bool ok = false;
                const auto id = line.mid(3).trimmed().toLongLong(&ok);
                if (ok) onEvent(id);
                break;
            }
        }
        if (buffer->size() > 1024 * 1024) reply->abort();
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this, [reply, onDone, drain] {
        drain();
        const int status = reply->error() == QNetworkReply::NoError
            ? reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
        reply->deleteLater();
        onDone(status);
    });
    return reply;
}

void BackendClient::streamPost(const QString &path, const QJsonObject &body,
                               SseEvent onEvent, SseDone onDone) {
    QNetworkRequest req = request(path);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(600000);

    QNetworkReply *reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_streamReply = reply;

    auto *buf = new QByteArray;
    const auto flushEvents = [buf, onEvent]() {
        while (true) {
            const int sep = buf->indexOf("\n\n");
            if (sep < 0) break;
            const QByteArray rawEvent = buf->left(sep);
            buf->remove(0, sep + 2);
            QString data;
            for (const QByteArray &line : rawEvent.split('\n')) {
                if (line.startsWith("data:")) {
                    const QByteArray payload = line.mid(5).trimmed();
                    if (!data.isEmpty()) data += '\n';
                    data += QString::fromUtf8(payload);
                }
            }
            if (data.isEmpty()) continue;
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(data.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject() && onEvent)
                onEvent(doc.object());
        }
    };

    connect(reply, &QNetworkReply::readyRead, this, [reply, buf, flushEvents]() {
        buf->append(reply->readAll());
        flushEvents();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, buf, flushEvents, onEvent, onDone]() {
        buf->append(reply->readAll());
        flushEvents();
        if (m_streamReply == reply) m_streamReply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (const auto feature = runtimeHint(reply, status); !feature.isEmpty())
            emit runtimeHelpAvailable(feature);
        if (onEvent && (status != 200 || reply->error() != QNetworkReply::NoError)) {
            const QJsonObject error = QJsonDocument::fromJson(*buf).object();
            QString detail = error.value("detail").toString();
            if (detail.isEmpty()) detail = reply->errorString();
            onEvent(QJsonObject{{"error", detail}});
        }
        delete buf;
        reply->deleteLater();
        if (onDone) onDone(status);
    });
}

void BackendClient::download(const QString &path, const QString &destination,
                             std::function<void(const QString &)> onDone) {
    auto file = std::make_shared<QSaveFile>(destination);
    if (!file->open(QIODevice::WriteOnly)) { onDone(file->errorString()); return; }
    QNetworkRequest req = request(path);
    req.setTransferTimeout(60000);
    auto *reply = m_nam->get(req);
    reply->setReadBufferSize(1024*1024);
    auto error = std::make_shared<QString>();
    auto drain = [reply,file,error]() {
        const QByteArray bytes = reply->readAll();
        if (error->isEmpty() && file->write(bytes) != bytes.size()) {
            *error = file->errorString();
            reply->abort();
        }
    };
    connect(reply,&QNetworkReply::readyRead,this,drain);
    connect(reply,&QNetworkReply::finished,this,[reply,file,error,drain,onDone]() {
        drain();
        if (error->isEmpty() && (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200))
            *error = reply->errorString();
        if (error->isEmpty() && !file->commit()) *error = file->errorString();
        if (!error->isEmpty()) file->cancelWriting();
        reply->deleteLater();
        onDone(*error);
    });
}
