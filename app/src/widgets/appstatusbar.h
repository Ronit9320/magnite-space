#pragma once
#include <QJsonObject>
#include <QMap>
#include <QWidget>

class AppState;
class BusyDots;
class QHBoxLayout;
class QLabel;
class QPushButton;

// The 28 px strip under the workspace: the local service, the model, any background work, the
// GPU or CPU reading and the version. Each item opens its place (itemActivated); background work
// shows only while it runs.
class AppStatusBar : public QWidget {
    Q_OBJECT
public:
    explicit AppStatusBar(AppState *state, QWidget *parent = nullptr);
    // Item kinds in display order: backend, model, one per activity kind, gpu, version.
    QStringList visibleItems() const;
    QString itemText(const QString &kind) const;   // first visible item of that kind
    // A /training/telemetry reading: utilization_percent or cpu_percent, used_bytes, total_bytes, kind.
    void applyTelemetry(const QJsonObject &telemetry);
    void setVersion(const QString &version);
    void setBackendDetail(const QString &detail);
    static QString formatBytes(qint64 bytes);
    // "GPU 94% · VRAM 7.3/12 GB" (or "CPU 12% · RAM …") from a /training/telemetry reading.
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
    QPushButton *m_model;
    QPushButton *m_gpu;
    QPushButton *m_version;
    QMap<QString, QPushButton *> m_activities;   // by activity id
};
