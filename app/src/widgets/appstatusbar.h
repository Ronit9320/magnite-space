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

// The 28 px strip under the workspace: the local service, any background work and the version.
// The model is in the title bar and the hardware readings are in the sidebar, so neither repeats here. Each item opens its place (itemActivated); a download opens
// the downloads popover first. Background work shows only while it runs.
class AppStatusBar : public QWidget {
    Q_OBJECT
public:
    explicit AppStatusBar(AppState *state, QWidget *parent = nullptr);
    // Item kinds in display order: backend, one per activity kind, version.
    QStringList visibleItems() const;
    QString itemText(const QString &kind) const;   // first visible item of that kind
    QString itemTooltip(const QString &kind) const;
    void setVersion(const QString &version);
    void setBackendDetail(const QString &detail);
    QIcon dot(const QString &colour) const;
    // "GPU 94% · VRAM 7.3 GB of 12.0 GB" (or "CPU 12% · RAM …") from a /training/telemetry reading.
    static QString hardwareText(const QJsonObject &telemetry);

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
    QPushButton *m_backend;
    QPushButton *m_restart;
    QPushButton *m_version;
    QMap<QString, QPushButton *> m_activities;   // by activity id
    DownloadsPopover *m_downloads = nullptr;
    QString m_downloadId;                        // the download item the popover opened from
};
