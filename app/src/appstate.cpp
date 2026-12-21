#include "appstate.h"

AppState::AppState(QObject *parent) : QObject(parent) {}

bool AppState::setModel(Model model, const LoadedModel &loaded, const QString &error) {
    if (m_model == model && m_loaded == loaded && m_error == error) return false;
    m_model = model;
    m_loaded = loaded;
    m_error = error;
    return true;
}

void AppState::setBackend(Backend backend) {
    bool changedAny = m_backend != backend;
    m_backend = backend;
    if (backend == Backend::Reconnecting || backend == Backend::Stopped)
        changedAny |= setModel(Model::None, {}, {});
    if (changedAny) emit changed();
}

void AppState::modelLoading(const QString &name) {
    LoadedModel loading;
    loading.name = name;
    if (setModel(Model::Loading, loading, {})) emit changed();
}

void AppState::modelLoaded(const LoadedModel &model) {
    if (setModel(Model::Loaded, model, {})) emit changed();
}

void AppState::modelGenerating(bool on) {
    if (on && m_model == Model::Loaded) m_model = Model::Generating;
    else if (!on && m_model == Model::Generating) m_model = Model::Loaded;
    else return;
    emit changed();
}

void AppState::modelFailed(const QString &name, const QString &reason) {
    LoadedModel failed;
    failed.name = name;
    if (setModel(Model::Failed, failed, reason)) emit changed();
}

void AppState::modelUnloaded() {
    if (setModel(Model::None, {}, {})) emit changed();
}

void AppState::upsertActivity(const Activity &activity) {
    for (auto &existing : m_activities) {
        if (existing.id != activity.id) continue;
        if (existing == activity) return;
        existing = activity;
        emit changed();
        return;
    }
    m_activities.append(activity);
    emit changed();
}

void AppState::removeActivity(const QString &id) {
    const auto removed = m_activities.removeIf([&id](const Activity &a) { return a.id == id; });
    if (removed) emit changed();
}
