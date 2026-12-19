#pragma once
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QWidget>

class BackendClient;
class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

// Settings → Files on this device: an overview, then one card per section, from what to act on
// (leftovers to delete, files that need setup) to reference (what it linked, places scanned, other
// data, items you removed). Long sections fold after five rows behind "Show all".
class DeviceFilesView : public QWidget {
    Q_OBJECT
public:
    explicit DeviceFilesView(BackendClient *client, QWidget *parent = nullptr);

    void setClient(BackendClient *client) { m_client = client; }
    void refresh();                              // GET /storage/scan
    void setResults(const QJsonObject &results); // render a /storage/scan answer (public for checks)
    const QJsonObject &results() const { return m_results; }
    // Library's "From other tools" acts through these (each asks first).
    void scan(bool all);
    void deleteLeftovers(const QString &id, qint64 bytes, const QString &what);
    void deleteOther(const QString &id, const QString &label, qint64 bytes);
    void deleteFile(const QJsonObject &item);

    // For checks.
    QPushButton *deleteAllButton() const { return m_deleteAll; }
    QPushButton *removeFolderButton(const QString &path) const;
    bool sectionShown(const QString &name) const;   // places | linked | needs | leftovers | other | ignored
    QPushButton *deleteFileButton(const QString &id) const;
    QString deleteFileMessage(const QJsonObject &item) const;   // the confirmation for Delete file…
    QString summaryText() const;
    QStringList sectionOrder() const;               // section names, top to bottom
    int visibleRows(const QString &section) const;  // rows shown (a long section folds after five)
    QPushButton *showAllButton(const QString &section) const;

signals:
    void librariesChanged();
    void resultsChanged();                       // a new /storage/scan answer was shown                     // links were added or removed
    void setupRequested(const QString &path);    // a dataset that needs its columns chosen

private:
    QWidget *section(const QString &name, const QString &title, const QString &about);
    QWidget *rowWidget(const QString &title, const QString &facts, const QString &size, const QString &tooltip,
                       QWidget *parent);
    void finishSection(const QString &name, int count, const QString &countText);
    QWidget *metric(const QString &name, const QString &caption);
    void addFolder();
    void removeFolder(const QString &path, int links);
    void restore(const QString &path);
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
    QHash<QString, QLabel *> m_counts;          // "17 · 2.6 GB" beside each section's title
    QHash<QString, QPushButton *> m_showAll;    // folds a long section
    QHash<QString, QLabel *> m_metrics;         // overview figures: linked, leftovers, places
    QSet<QString> m_expanded;                   // sections the user unfolded (kept across refreshes)
    QStringList m_order;
};
