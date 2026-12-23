#pragma once

#include "widgets/chathistorylist.h"

#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QString>

class AppState;
class BlueprintPreview;
class QTimer;

// What the rest of the app shows about Blueprint projects: their rows in Recents, the runs on Home, the active
// runs in the status bar and one notice per action waiting for approval. It follows BlueprintPreview and draws
// nothing. Tool mode's tasks are runs too, but Chat shows those itself, so they are left out here.
class BlueprintActivity : public QObject {
    Q_OBJECT
public:
    BlueprintActivity(BlueprintPreview *preview, AppState *state, QObject *parent = nullptr);

    // Every project the user made, and a built-in one once one of its workflows has run.
    QList<RecentItem> recents() const;
    // BlueprintPreview::recentRuns() without Tool mode's tasks; each has its project's name as "project".
    QJsonArray runs() const;
    // The run behind a status bar item ("blueprint:<project>"): the one waiting for approval, else the oldest.
    QString activeRun(const QString &activityId) const;
    // Asks the service for active runs every few seconds: a schedule or folder watch can start one at any time.
    void watch(int intervalMs = 10000);

signals:
    void changed();   // recents() or runs() may read differently
    void approvalNeeded(const QString &runId, const QString &project);

private:
    QString projectOf(const QJsonObject &run) const;
    void sync();

    BlueprintPreview *m_preview;
    AppState *m_state;
    QTimer *m_sync;
    QTimer *m_watch = nullptr;
    QSet<QString> m_asked;   // "<run>/<decision>" already announced
};
