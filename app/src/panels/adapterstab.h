#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>

class BackendClient;
class DownloadManager;
class QPushButton;
class QVBoxLayout;

// A model page's Adapters tab: the LoRA adapters inside the open repository, then the ones the Hub
// lists for its original model. Rows open the adapter's own page; only standard ones can be downloaded.
class AdaptersTab : public QWidget {
    Q_OBJECT
public:
    explicit AdaptersTab(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client) { m_client = client; }
    void setDownloadManager(DownloadManager *downloads);
    void load(const QString &repo);
    bool loaded() const { return !m_repo.isEmpty(); }

    // Why an adapter of this kind cannot be downloaded; empty when it can.
    static QString unavailable(const QString &kind);
    // Library's adapters by lower-case Hub repository, from a GET /adapters reply: repository -> adapter id.
    static QHash<QString, QString> installed(const QJsonArray &adapters);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void openRepository(const QString &repo);
    void openInLibrary(const QString &adapterId);
    // state: base, base_downloaded and base_bytes, as /adapters/hub reports them.
    void downloadRequested(const QString &repo, const QJsonValue &size, const QJsonObject &state);

private:
    void fetch(int offset);
    void render();
    QWidget *row(const QJsonObject &adapter, bool inRepository, QWidget *parent);
    void updateActions();
    void refreshInstalled();   // an adapter may have been added or deleted elsewhere

    BackendClient *m_client = nullptr;
    DownloadManager *m_downloads = nullptr;
    QVBoxLayout *m_body = nullptr;
    QString m_repo;
    QString m_error;
    QJsonObject m_state;       // the latest reply: base, base_downloaded, base_bytes
    QJsonArray m_inRepository;
    QList<QJsonObject> m_adapters;
    int m_next = -1;           // offset of the next page; -1 when there is none
    bool m_loading = false;
    quint64 m_generation = 0;
};
