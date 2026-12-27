#pragma once

#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QJsonDocument;
class QJsonObject;

// Thin JSON-over-HTTP client for the local Python backend.
// All methods are asynchronous; results come back through std::function callbacks.
// 204 responses yield an empty QJsonDocument.
class BackendClient : public QObject {
    Q_OBJECT

public:
    using Callback = std::function<void(int statusCode, const QJsonDocument &doc)>;
    using SseEvent = std::function<void(const QJsonObject &eventJson)>;
    using SseDone = std::function<void(int statusCode)>;

    explicit BackendClient(QObject *parent = nullptr);

    void setBaseUrl(const QString &url);
    // Per-launch secret the backend requires on every request (empty: send none).
    void setAuthToken(const QString &token) { m_authToken = token; }
    QString baseUrl() const { return m_baseUrl; }
    bool isReady() const { return !m_baseUrl.isEmpty(); }

    void get(const QString &path, Callback onDone);
    // Returns the in-flight reply so a caller can cancel just this request (null if not sent).
    QNetworkReply *post(const QString &path, const QJsonObject &body, Callback onDone);
    void put(const QString &path, const QJsonObject &body, Callback onDone);
    void remove(const QString &path, Callback onDone);
    QNetworkReply *streamGet(const QString &path, qint64 after, std::function<void(qint64)> onEvent,
                             SseDone onDone);

    // Streaming POST that parses Server-Sent Events ("data: {...}" blocks).
    void streamPost(const QString &path, const QJsonObject &body,
                    SseEvent onEvent, SseDone onDone);

    // Stream an export into an atomic save file; an error leaves any existing file intact.
    void download(const QString &path, const QString &destination,
                  std::function<void(const QString &error)> onDone);

    void abortAll();
    void abortStream();

signals:
    void baseUrlChanged();
    void runtimeHelpAvailable(const QString &feature);

private:
    QNetworkRequest request(const QString &path) const;
    QNetworkReply *send(const QString &method, const QString &path,
                        const QJsonObject &body, Callback onDone);

    QNetworkAccessManager *m_nam;
    QString m_baseUrl;
    QString m_authToken;
    QNetworkReply *m_streamReply = nullptr;
};
