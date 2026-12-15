#pragma once
#include <QJsonObject>
#include <QPointer>
#include <QWidget>

class BackendClient;
class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

// Settings → Storage → Files on this device: the places the scan looks in, what it linked, files
// that need setup, Hugging Face cache leftovers to delete, and other data with its size.
class DeviceFilesView : public QWidget {
    Q_OBJECT
public:
    explicit DeviceFilesView(BackendClient *client, QWidget *parent = nullptr);

    void setClient(BackendClient *client) { m_client = client; }
    void refresh();                              // GET /storage/scan
    void setResults(const QJsonObject &results); // render a /storage/scan answer (public for checks)

    // For checks.
    QPushButton *deleteAllButton() const { return m_deleteAll; }
    QPushButton *removeFolderButton(const QString &path) const;
    bool sectionShown(const QString &name) const;   // places | linked | needs | leftovers | other | ignored
    QPushButton *deleteFileButton(const QString &id) const;
    QString deleteFileMessage(const QJsonObject &item) const;   // the confirmation for Delete file…
    QString summaryText() const;

signals:
    void librariesChanged();                     // links were added or removed
    void setupRequested(const QString &path);    // a dataset that needs its columns chosen

private:
    QWidget *section(const QString &name, const QString &title);
    QWidget *rowWidget(const QString &title, const QString &facts, QWidget *parent);
    void scan(bool all);
    void addFolder();
    void removeFolder(const QString &path, int links);
    void deleteLeftovers(const QString &id, qint64 bytes, const QString &what);
    void deleteOther(const QString &id, const QString &label, qint64 bytes);
    void restore(const QString &path);
    void deleteFile(const QJsonObject &item);
    void showError(const QString &what, int status, const QJsonObject &body);

    QPointer<BackendClient> m_client;
    QJsonObject m_results;
    QLabel *m_summary = nullptr;
    QPushButton *m_scan = nullptr;
    QPushButton *m_addFolder = nullptr;
    QPushButton *m_deleteAll = nullptr;
    QTimer *m_poll = nullptr;
    bool m_busy = false;
    QHash<QString, QWidget *> m_sections;
    QHash<QString, QVBoxLayout *> m_rows;
};
