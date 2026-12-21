#pragma once
#include <QFrame>
#include <QJsonObject>
#include <QMap>
#include <QIcon>
#include <QWidget>

class AppState;
class BusyDots;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QVBoxLayout;

// The status bar's downloads popover: each download running now with its progress, and Open
// Downloads (Models › Downloads). It follows AppState while open.
class DownloadsPopover : public QFrame {
    Q_OBJECT
public:
    explicit DownloadsPopover(AppState *state, QWidget *parent = nullptr);
    void popup(QWidget *anchor);   // above anchor, inside its screen

signals:
    void openDownloadsRequested();

private:
    void render();
    AppState *m_state;
    QVBoxLayout *m_rows = nullptr;
};

// The 28 px strip under the workspace: the local service, the model, any background work, the
// GPU or CPU reading and the version. Each item opens its place (itemActivated); a download opens
// the downloads popover first. Background work shows only while it runs.
class AppStatusBar : public QWidget {
    Q_OBJECT
public:
    explicit AppStatusBar(AppState *state, QWidget *parent = nullptr);
    // Item kinds in display order: backend, model, one per activity kind, gpu, version.
    QStringList visibleItems() const;
    QString itemText(const QString &kind) const;   // first visible item of that kind
    QString itemTooltip(const QString &kind) const;
    // A /training/telemetry reading: utilization_percent or cpu_percent, used_bytes, total_bytes, kind.
    void applyTelemetry(const QJsonObject &telemetry);
    void setVersion(const QString &version);
    void setBackendDetail(const QString &detail);
    static QString formatBytes(qint64 bytes);
    QIcon dot(const QString &colour) const;
    // "GPU 94% · VRAM 7.3/12 GB" (or "CPU 12% · RAM …") from a /training/telemetry reading.
    // "GPU 94% · VRAM 7.3 GB of 12.0 GB"; compact gives "GPU 94% · VRAM 7.3/12 GB" (the status bar's reading).
    static QString hardwareText(const QJsonObject &telemetry, bool compact = false);

signals:
    void itemActivated(const QString &kind, const QString &id);
    void restartRequested();

private:
    QPushButton *makeItem(const QString &kind, const QString &id = {});
    void sync();
    AppState *m_state;
    QHBoxLayout *m_row;
    QHBoxLayout *m_activityRow;
    BusyDots *m_backendDots;
    BusyDots *m_modelDots;
    QPushButton *m_backend;
    QPushButton *m_restart;
    QPushButton *m_model;
    QPushButton *m_gpu;
    QPushButton *m_version;
    QMap<QString, QPushButton *> m_activities;   // by activity id
    DownloadsPopover *m_downloads = nullptr;
    QString m_downloadId;                        // the download item the popover opened from
};
