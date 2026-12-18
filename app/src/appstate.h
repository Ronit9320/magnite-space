#pragma once
#include <QList>
#include <QObject>
#include <QString>

// The app's backend state, model state and background work in one place. The title bar, status
// bar, sidebar and Home render from it; panels report into it instead of keeping their own copy.
class AppState : public QObject {
    Q_OBJECT
public:
    enum class Backend { Starting, Ready, Reconnecting, Stopped, Updating };
    enum class Model { None, Loading, Loaded, Generating, Failed };
    struct LoadedModel {
        QString name, engine, adapter;
        qint64 memoryBytes = -1;
        bool operator==(const LoadedModel &) const = default;
    };
    struct Activity {
        QString id, kind /* "training"|"download"|"indexing"|"blueprint" */, title, detail;
        int percent = -1;
        bool operator==(const Activity &) const = default;
    };

    explicit AppState(QObject *parent = nullptr);

    Backend backend() const { return m_backend; }
    Model model() const { return m_model; }
    LoadedModel loadedModel() const { return m_loaded; }   // while Loading, only the name is set
    QString modelError() const { return m_error; }
    QList<Activity> activities() const { return m_activities; }

    // Reconnecting and Stopped clear the model: the next /inference/status read reports it again.
    void setBackend(Backend backend);
    void modelLoading(const QString &name);
    void modelLoaded(const LoadedModel &model);
    void modelGenerating(bool on);
    void modelFailed(const QString &name, const QString &reason);
    void modelUnloaded();
    void upsertActivity(const Activity &activity);
    void removeActivity(const QString &id);

signals:
    void changed();   // once per mutation that changed something

private:
    bool setModel(Model model, const LoadedModel &loaded, const QString &error);
    Backend m_backend = Backend::Starting;
    Model m_model = Model::None;
    LoadedModel m_loaded;
    QString m_error;
    QList<Activity> m_activities;
};
