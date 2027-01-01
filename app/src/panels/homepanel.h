#pragma once

#include "panels/activityentry.h"
#include "panels/basepanel.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QStringList>

#include <functional>

class AppState;
class BackendClient;
class BusyMessage;
class Button;
class ChatStore;
class ProgressBar;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

// The start panel: a greeting with a live summary, quick actions, a prompt that starts a chat with the
// loaded model, Continue cards for the work that applies, this machine, and recent activity.
// It renders from AppState and the stores MainWindow hands it; it never polls on its own except
// /system/stats and /system/storage when it is shown.
class HomePanel : public BasePanel {
    Q_OBJECT
public:
    HomePanel(BackendClient *client, AppState *state, QWidget *parent = nullptr);

    void setChatStore(ChatStore *store);
    // The model the chat picker remembers, offered as "Load <label>" when no model is loaded.
    void setLastModel(const QString &id, const QString &label);
    // Blueprint runs, newest first, each with its project's name as "project": the first is the Continue card,
    // all appear in Recent activity.
    void setBlueprintRuns(const QJsonArray &runs);
    // The active training job as Training reports it (history, loss, config); empty when none runs.
    void setTrainingJob(const QJsonObject &job);
    // The active download's bytes, speed, file and time left (id matches its AppState activity).
    void setDownloadDetail(const QJsonObject &detail);
    // /training/jobs, for Recent activity; refreshMachine() asks for it.
    void applyTrainingJobs(const QJsonArray &jobs);
    void setRecentActivity(const QList<ActivityEntry> &entries);
    // The /training/telemetry reading MainWindow already polls.
    void setTelemetry(const QJsonObject &telemetry);
    // /system/stats and /system/storage replies; refreshMachine() asks for both.
    void applyStats(const QJsonObject &stats);
    void applyStorage(const QJsonObject &storage);
    void refreshMachine();
    // Test hook: the hour the greeting uses (default: the clock).
    void setHourProviderForTest(std::function<int()> provider);

    // Keys of the Continue cards shown, in order: "training", "chat", "download", "blueprint".
    QStringList continueCards() const;
    QString greetingText() const;
    QString summaryText() const;

signals:
    // The /stats reading arrived (the sidebar shows the model count from it).
    void statsChanged(const QJsonObject &stats);
    // The /storage reading arrived (the profile menu names the data folder from it).
    void storageChanged(const QJsonObject &storage);
    void promptSubmitted(const QString &text, bool toolMode);
    void attachRequested();   // the prompt's +: a new chat that asks for files
    void newRunRequested();
    void findModelRequested();
    void newBlueprintProjectRequested();
    void openChatRequested(const QString &id);
    void openRunRequested(const QString &id);
    void openDownloadsRequested();
    void storageSettingsRequested();   // the Model storage meter was clicked
    void openBlueprintRunRequested(const QString &id);
    // Load this model; an empty id asks for the model picker.
    void loadModelRequested(const QString &id);

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct Card {
        QString kind, tone, meta, title, body;
        int percent = -1;   // a determinate bar only where a real percentage exists
        QString footer, target;
        QJsonArray history;   // the training card's loss curve
    };
    // One Recent activity row: a chat, a training or Blueprint run, or a model event from the library record.
    struct Row {
        QString category;   // "chat", "run", "blueprint", "model"
        QString name, kind, model, tone, target;
        QDateTime time;
    };
    QList<Row> activityRows() const;
    void scheduleRowFit();
    void fitActivityRows();
    void render();
    // AppState changed (progress ticks included): only what depends on it, updated in place.
    void renderState();
    void applyIcons();
    void renderPrompt();
    void renderContinue();
    void renderMachine();
    void renderActivity();
    QPushButton *makeCard(const QString &key);
    void fillCard(QPushButton *card, const Card &content);

    BackendClient *m_client;
    AppState *m_state;
    QPointer<ChatStore> m_store;
    std::function<int()> m_hour;
    QString m_lastModelId, m_lastModelLabel;
    QJsonObject m_lastRun, m_telemetry, m_stats, m_storage, m_job, m_download;
    QJsonArray m_runs, m_jobs;
    QString m_filter = "all";
    int m_rowLimit = 6;
    bool m_rowFitPending = false, m_jobsPending = false;
    QStringList m_shownRows;   // identity of the rows on screen, so unchanged data rebuilds nothing
    QList<ActivityEntry> m_activity;
    QStringList m_cards;
    QHash<QString, QPushButton *> m_cardWidgets;
    bool m_statsPending = false, m_storagePending = false;
    QElapsedTimer m_storageAge;   // /system/storage walks the model cache: at most every 30 s
    QString m_chatKey;            // id and time of the chat whose preview is cached below
    QString m_chatPreview;
    int m_chatMessages = 0;
    bool m_chatKnowledge = false;
    QList<QWidget *> m_fillers;
    QPushButton *m_attach = nullptr;   // keep empty Continue columns their width

    QLabel *m_greeting = nullptr;
    QLabel *m_summary = nullptr;
    QWidget *m_promptBox = nullptr;
    QLineEdit *m_prompt = nullptr;
    Button *m_send = nullptr;
    Button *m_loadModel = nullptr;
    BusyMessage *m_loading = nullptr;
    QLabel *m_promptError = nullptr;
    QPushButton *m_chatMode = nullptr;
    QPushButton *m_toolMode = nullptr;
    QWidget *m_continue = nullptr;
    QGridLayout *m_continueGrid = nullptr;
    QWidget *m_machine = nullptr;
    class QBoxLayout *m_lower = nullptr;   // Recent activity | This machine, stacked when narrow
    bool m_stacked = false;
    QWidget *m_tiles = nullptr;
    QLabel *m_device = nullptr;
    QLabel *m_machineValues[3] = {};
    QWidget *m_vramRow = nullptr;
    QLabel *m_vramText = nullptr;
    ProgressBar *m_vramBar = nullptr;
    QWidget *m_storageRow = nullptr;
    QLabel *m_storageText = nullptr;
    ProgressBar *m_storageBar = nullptr;
    QWidget *m_folderRow = nullptr;
    QLabel *m_folderText = nullptr;
    QWidget *m_activitySection = nullptr;
    QVBoxLayout *m_activityRows = nullptr;
};
