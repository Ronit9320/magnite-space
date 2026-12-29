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
// lists for its original model. Rows open the adapter's own page. A repository can offer a standard adapter,
// GGUF ones (each file is an adapter of its own), or both.
class AdaptersTab : public QWidget {
    Q_OBJECT
public:
    explicit AdaptersTab(QWidget *parent = nullptr);
    void setBackendClient(BackendClient *client) { m_client = client; }
    void setDownloadManager(DownloadManager *downloads);
    void load(const QString &repo);
    bool loaded() const { return !m_repo.isEmpty(); }

    // Why nothing in a repository of this kind can be downloaded; empty when something can.
    static QString unavailable(const QString &kind, const QJsonArray &files);
    // Library's Hub adapters, from a GET /adapters reply: installedKey() -> adapter id.
    static QHash<QString, QString> installed(const QJsonArray &adapters);
    static QString installedKey(const QString &repo, const QString &file = {});
    // Marks the entries of a "files" list that are in the Library.
    static QJsonArray markFiles(const QJsonArray &files, const QString &repo, const QHash<QString, QString> &installed);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void openRepository(const QString &repo);
    void openInLibrary(const QString &adapterId);
    // state: base, base_downloaded, base_bytes, base_gguf and base_gguf_converts, as /adapters/hub reports them.
    // `file` is one GGUF adapter, or empty for the standard one.
    void downloadRequested(const QString &repo, const QString &file, const QJsonValue &size, const QJsonObject &state);

private:
    void fetch(int offset);
    void render();
    QWidget *row(const QJsonObject &adapter, bool inRepository, QWidget *parent);
    QPushButton *action(const QString &repo, bool gguf, const QString &file, QWidget *row);
    QJsonArray filesOf(const QString &repo, const QString &file) const;   // one file's entry, or all of them
    void act(const QString &repo, bool gguf, const QString &file);
    void updateActions();
    void refreshInstalled();   // an adapter may have been added or deleted elsewhere
    void refreshBase();        // a model was downloaded: adapters may be able to run now

    BackendClient *m_client = nullptr;
    DownloadManager *m_downloads = nullptr;
    QVBoxLayout *m_body = nullptr;
    QString m_repo;
    QString m_error;
    QJsonObject m_state;       // the latest reply: base, base_downloaded, base_bytes, base_gguf, base_gguf_converts
    QJsonArray m_inRepository;
    QList<QJsonObject> m_adapters;
    int m_next = -1;           // offset of the next page; -1 when there is none
    bool m_loading = false;
    quint64 m_generation = 0;
};
