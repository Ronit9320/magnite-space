#pragma once

#include "panels/activityentry.h"
#include "panels/basepanel.h"

#include <QElapsedTimer>
#include <QHash>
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
    // The newest Blueprint run (empty object: none).
    void setLastBlueprintRun(const QJsonObject &run);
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
    void promptSubmitted(const QString &text);
    void newRunRequested();
    void findModelRequested();
    void newBlueprintRequested();
    void openChatRequested(const QString &id);
    void openRunRequested(const QString &id);
    void openDownloadsRequested();
    void openBlueprintRunRequested(const QString &id);
    // Load this model; an empty id asks for the model picker.
    void loadModelRequested(const QString &id);

protected:
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct Card {
        QString kind, tone, meta, title, body;
        int percent = -1;   // a determinate bar only where a real percentage exists
        QString footer, target;
    };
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
    QJsonObject m_lastRun, m_telemetry, m_stats, m_storage;
    QList<ActivityEntry> m_activity;
    QStringList m_cards;
    QHash<QString, QPushButton *> m_cardWidgets;
    bool m_statsPending = false, m_storagePending = false;
    QElapsedTimer m_storageAge;   // /system/storage walks the model cache: at most every 30 s
    QString m_chatKey;            // id and time of the chat whose preview is cached below
    QString m_chatPreview;
    int m_chatMessages = 0;

    QLabel *m_greeting = nullptr;
    QLabel *m_summary = nullptr;
    QWidget *m_promptBox = nullptr;
    QLineEdit *m_prompt = nullptr;
    Button *m_send = nullptr;
    Button *m_loadModel = nullptr;
    BusyMessage *m_loading = nullptr;
    QLabel *m_promptError = nullptr;
    QLabel *m_promptHint = nullptr;
    QWidget *m_continue = nullptr;
    QGridLayout *m_continueGrid = nullptr;
    QWidget *m_machine = nullptr;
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
