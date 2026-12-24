#include "panels/blueprintactivity.h"

#include "appstate.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprintui.h"

#include <QDateTime>
#include <QJsonObject>
#include <QTimer>

using namespace BlueprintUi;

namespace {
const QString kItem = QStringLiteral("blueprint:");

bool isActive(const QJsonObject &run) {
    const auto status = run["status"].toString();
    return status == "queued" || status == "running" || status == "waiting";
}

QDateTime dateOf(const QJsonObject &run) {
    const auto created = run["created"].toInteger();
    return created > 0 ? QDateTime::fromMSecsSinceEpoch(created) : QDateTime();
}
}  // namespace

BlueprintActivity::BlueprintActivity(BlueprintPreview *preview, AppState *state, QObject *parent)
    : QObject(parent), m_preview(preview), m_state(state), m_sync(new QTimer(this)) {
    // A run reports many changes at once; one pass covers them.
    m_sync->setSingleShot(true);
    m_sync->setInterval(0);
    connect(m_sync, &QTimer::timeout, this, &BlueprintActivity::sync);
    const auto later = [this] { if (!m_sync->isActive()) m_sync->start(); };
    connect(preview, &BlueprintPreview::runChanged, this, later);
    connect(preview, &BlueprintPreview::savedChanged, this, later);
    connect(preview, &BlueprintPreview::projectsChanged, this, later);
    connect(preview, &BlueprintPreview::serviceChanged, this, later);
    later();
}

void BlueprintActivity::watch(int intervalMs) {
    if (!m_watch) {
        m_watch = new QTimer(this);
        connect(m_watch, &QTimer::timeout, m_preview, &BlueprintPreview::refreshActiveRuns);
    }
    m_watch->start(intervalMs);
}

// The project of the run's workflow, or empty when that workflow is gone.
QString BlueprintActivity::projectOf(const QJsonObject &run) const {
    const auto entry = findById(m_preview->saved(), run["blueprintId"].toString());
    return entry.isEmpty() ? QString() : m_preview->projectOf(entry);
}

QJsonArray BlueprintActivity::runs() const {
    QJsonArray result;
    for (const auto &value : m_preview->recentRuns()) {
        auto run = value.toObject();
        if (run["toolChat"].toBool()) continue;
        run["project"] = m_preview->project(projectOf(run))["name"].toString();
        result.append(run);
    }
    return result;
}

QList<RecentItem> BlueprintActivity::recents() const {
    QHash<QString, QDateTime> lastRun;
    QSet<QString> live;
    for (const auto &value : runs()) {   // newest first
        const auto run = value.toObject();
        const auto project = projectOf(run);
        if (!lastRun.contains(project)) lastRun.insert(project, dateOf(run));
        if (isActive(run) && (!m_preview->live() || m_preview->connected())) live.insert(project);
    }
    QList<RecentItem> items;
    for (const auto &value : m_preview->projects()) {
        const auto project = value.toObject();
        const auto id = project["id"].toString();
        const auto last = project["last_run"].toObject();
        auto when = lastRun.value(id);
        if (!when.isValid()) when = QDateTime::fromString(last["created_at"].toString(), Qt::ISODateWithMs);
        if (project["builtin"].isString()) {
            if (!when.isValid()) continue;   // made by Magnite and never used
        } else {
            const auto updated = QDateTime::fromString(project["updated_at"].toString(), Qt::ISODateWithMs);
            if (!when.isValid() || updated > when) when = updated;
        }
        items.append({id, "blueprint", project["name"].toString(), {}, live.contains(id), when});
    }
    return items;
}

QString BlueprintActivity::activeRun(const QString &activityId) const {
    QString oldest;
    for (const auto &value : runs()) {
        const auto run = value.toObject();
        if (!isActive(run) || kItem + projectOf(run) != activityId) continue;
        oldest = run["id"].toString();
        if (run["status"] == "waiting") break;
    }
    return oldest;
}

void BlueprintActivity::sync() {
    // The runs of each project, the one its item opens first; runs left over from a lost service are not running.
    QStringList order;
    QHash<QString, QList<QJsonObject>> active;
    if (!m_preview->live() || m_preview->connected())
        for (const auto &value : runs()) {
            const auto run = value.toObject();
            if (!isActive(run)) continue;
            const auto item = kItem + projectOf(run);
            if (!active.contains(item)) order << item;
            active[item] << run;
        }
    for (const auto &item : order) {
        const auto id = activeRun(item);
        QJsonObject run;
        for (const auto &one : active[item]) if (one["id"] == id) run = one;
        const auto project = run["project"].toString();
        const auto name = run["name"].toString();
        QStringList detail;
        if (run["status"] == "waiting") detail << "needs approval";
        else if (!project.isEmpty()) detail << name;
        if (active[item].size() > 1) detail << QString("%1 more").arg(active[item].size() - 1);
        m_state->upsertActivity({item, "blueprint", project.isEmpty() ? name : project, detail.join(" · "), -1});
    }
    for (const auto &activity : m_state->activities())
        if (activity.kind == "blueprint" && !order.contains(activity.id)) m_state->removeActivity(activity.id);

    emit changed();
    // The notice names the project, so it waits until the projects and workflows are listed.
    if ((m_preview->projects().isEmpty() && m_preview->projectsError().isEmpty()) || m_preview->saved().isEmpty()) return;
    for (const auto &runs : std::as_const(active))
        for (const auto &run : runs)
            for (const auto &value : run["decisions"].toArray()) {
                const auto decision = value.toObject();
                const auto key = run["id"].toString() + '/' + decision["id"].toString();
                if (decision["status"] != "waiting" || m_asked.contains(key)) continue;
                m_asked.insert(key);
                const auto project = run["project"].toString();
                emit approvalNeeded(run["id"].toString(), project.isEmpty() ? run["name"].toString() : project);
            }
}
