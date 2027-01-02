#pragma once
#include <QHash>
#include <QElapsedTimer>

#include "panels/adapterdialogs.h"
#include "panels/basepanel.h"
#include "panels/chatbubble.h"
#include "panels/chattree.h"

#include <functional>
#include <optional>

#include <QList>
#include <QPointer>
#include <QJsonArray>
#include <QJsonObject>

class StudioCanvas;
class AppState;
class ConversationRunPanel;
class QButtonGroup;
class QStackedWidget;
class QComboBox;
class ComboBox;
class ModelPicker;
class QHBoxLayout;
class QPlainTextEdit;
class QPushButton;
class QCheckBox;
class QLabel;
class QScrollArea;
class QSpinBox;
class QDoubleSpinBox;
class QVBoxLayout;
class QHBoxLayout;
class QTimer;
class BackendClient;
class ChatBubble;
class MessageRow;
class ContextMeter;
class ChatStore;
class RagPanel;
class QNetworkReply;
class QShowEvent;
class QMenu;
class AttachmentTray;

// Chat / Inference panel: converse with the active model.
// Presentation: real chat bubbles (Variant B) in a scroll area, with a pinned
// engine/model/adapter pill row at the top. All streaming plumbing is untouched.
class ChatPanel : public BasePanel {
    Q_OBJECT

public:
    explicit ChatPanel(QWidget *parent = nullptr);

    void setBackendClient(BackendClient *client);
    // Reports load, unload, failure and generation to the shared app state (may be null).
    void setAppState(AppState *state);
    // The title bar's model chip drives these.
    void openModelPicker();
    void unloadModel() { onUnloadModel(); }
    // The engine to load with: "", "vllm", "llamacpp", "torch" or "ollama". It applies to the next load and stays
    // with that model; choosing another model goes back to automatic, so one GGUF model does not leave the rest
    // stuck on llama.cpp.
    void setEngineName(const QString &engine);
    QString currentEngineName() const;
    // The adapters to use with the loaded model, listed under `anchor` (the header's adapter chip by default).
    void openAdapterMenu(QWidget *anchor = nullptr);
    void refreshModels();
    void setKnowledgePanel(RagPanel *panel);
    void showKnowledge();
    // Tool mode is Chat's second mode; saved workflows run from Blueprints.
    void setRunPanels(ConversationRunPanel *tool);

    QString settingsJson() const override;

    // Saved chats. Without a store (the default) nothing is saved and nothing can be opened.
    void setChatStore(ChatStore *store);
    QString currentChatId() const { return m_chatId; }   // empty for a blank, unsaved chat
    // Streaming, preparing a send, changing the loaded model, or a message editor open.
    bool isBusy() const;
    // Writes any pending change now.
    bool flushSave();
    // Test hook: the hour the greeting uses (default: the clock). An empty function restores the clock.
    void setHourProviderForTest(std::function<int()> provider) { m_hourProvider = std::move(provider); }
    // Open a saved chat. False, changing nothing, when busy, unknown or unreadable.
    bool openChat(const QString &id);
    // False for an empty title, an unknown chat, or the open chat while busy.
    bool renameChat(const QString &id, const QString &title);
    bool pinChat(const QString &id, bool pinned);
    // False for an unknown chat, or the open chat while busy. Deleting the open chat leaves a blank one.
    bool deleteChat(const QString &id);
    // Puts a chat away: it leaves Recents, Home and search, and waits in Settings → Chat → Archived chats.
    bool archiveChat(const QString &id);
    // The picker's model (registry id and readable name), offered on Home when nothing is loaded.
    QString chosenModelId() const { return selectedModelId(); }
    QString chosenModelLabel() const;
    // A new blank chat with `text` in the composer, sent at once when a model is loaded. With `toolMode`
    // the text goes to Tool mode's task box instead, for the user to start. False while busy.
    bool startChatWith(const QString &text, bool toolMode = false);

private:
    void useAdapter(const QString &adapterId, const QString &name);
    void tryAdapter(const QString &adapterId, const QString &name, const AdapterDialogs::Loaded &loaded);
    void showAdapterMenu(QWidget *anchor, const QJsonArray &adapters);
    // Back to the loaded model on its own, on the engine it is running on.
    void clearAdapter();
    void loadWith(const QString &modelRef, const QString &engine);
    void loadAdapter(const QString &adapterId, const QString &name, const QString &model);
    // The picker shows readable names; these map between them and backend model IDs.
    static QString displayModelName(const QJsonObject &model);
    QString selectedModelId() const;
    // Select by registry id, cache path or Hub ref; an unknown model refreshes the list first.
    void selectModelId(const QString &id);
    // The picker's name for a model reference (id or resolved path), else a readable fallback.
    QString modelLabel(const QString &ref) const;

protected:
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void applySettingsJson(const QString &json) override;

public slots:
    // Opens the composer's file picker (Home's + starts a chat this way).
    void pickAttachments();
    // Where the model list opens when the composer has no picker of its own (the title bar's model chip).
    void setModelPickerAnchor(QWidget *anchor);
    // C6: "Qwen3-0.6B · 41 tok/s": the streamed pieces after the first, over the time they took.
    static QString replyMetaText(const ChatTree::Author &author);
    static int replySpeed(int pieces, double seconds);
    void refreshEngineStatus();
    void loadModel(const QString &id);
    // Load a trained adapter on its base model (from Training's "Try in Conversation").
    // Asks which model to use first when it is a GGUF adapter.
    void tryAdapter(const QString &adapterId, const QString &name);
    // Re-read the chat/meterStyle and chat/autoCompactPercent settings and apply them.
    void reloadContextSettings();
    // Ask the backend how full the context is (history + typed draft + reserved reply).
    void refreshContextUsage();

    bool showsToolMode() const;

signals:
    void modeChanged();        // between Chat and Tool mode
    void graphicsSettingsRequested();
    void currentChatChanged(const QString &id);   // "" when a blank chat is shown
    void busyChanged(bool busy);
    void adaptersRequested();   // manage adapters in the Library
    void engineNameChanged(const QString &engine);
    void findModelRequested(const QString &repo);   // no GGUF model here fits the adapter
    // The Knowledge pane's "Manage in Models › Knowledge" link.
    void manageKnowledgeRequested();
    // The header's title menu: the window asks for the new name / confirms (ChatHistoryController).
    void renameRequested(const QString &id);
    void deleteRequested(const QString &id);
    // A model finished loading; `name` is the short name shown in the picker. The window shows a toast.
    void modelLoaded(const QString &name);

private slots:
    void onLoadModel();
    void onUnloadModel();
    void onSend();
    void onStop();
    void onClearChat();
    void redrawForTest();   // test hook: redraw the transcript from the conversation tree
    void onEditRequested(ChatTree::NodeId node);
    void onVersionStep(ChatTree::NodeId node, int delta);
    void onRetry(ChatTree::NodeId reply);
    void onEditSaved(ChatTree::NodeId node, const QString &text);

private:
    // What a send is about to do: send a new message at the end of the conversation, replace an
    // earlier user message (Edit), or replace the latest reply (Retry).
    struct PendingSend {
        enum Kind { NewMessage, Edit, Retry } kind = NewMessage;
        ChatTree::NodeId anchor = ChatTree::kRoot;   // Edit: the message being replaced; Retry: the reply being replaced
        QString text;                                // NewMessage/Edit: the user text; Retry: the user message's text
        QJsonArray attachments;                      // NewMessage/Edit: files sent ahead of the text
    };

    void setupUi();
    void showOrdinaryChat();
    void showMode(int mode);
    // The header title and its menu follow the open chat (and its pinned state).
    void refreshTitle();
    void leaveSavedChat(const QString &status);
    void placeModeBar(QWidget *footer);
    void placeModelPicker(int mode);
    QVBoxLayout *addDrawer(const QString &title, const QString &name, QPushButton *toggle);
    void requestEngineStatus(const QString &error = {});
    void applyEngineStatus(const QJsonObject &status);
    void updateKnowledgeContext();
    void restoreKnowledge();
    void addCitations(MessageRow *row, const QJsonArray &sources);
    // Shows the blank chat's welcome with a fresh greeting (a different wording from the last one).
    void showBlankChat();
    // Stops whatever is streaming or being prepared.
    void stopActivity();
    // Empties the conversation and every piece of send state, and shows the blank chat (with a fresh greeting when showBlank).
    void resetConversation(bool showBlank = true);
    // Call after any change to the tree: the first change of a new chat saves at once, later ones shortly after.
    void markDirty();
    void setStatus(const QString &text, const QString &tone = QString());
    void updateStreamingBubble(const QString &text, bool streaming);
    void scrollToBottom(bool smooth = false);
    void scrollTo(int value);
    void followReply();
    void updateJumpButton();
    void setFullWidth(bool full);   // Settings › Chat › Chat width
    void updateActions();
    void ensureTrailingStretch();
    // What is sent to the model: the compaction summary (if any) plus the uncompacted messages,
    // over the first `pathCount` messages of the active path (-1 = all of it).
    QJsonArray effectiveMessages(int pathCount = -1) const;
    // Path messages that come before the message a send adds or replaces.
    int prefixCount(const PendingSend &send) const;
    // Entry point for every send (new message, edit, retry). Returns false, doing nothing, when a
    // send cannot start now (busy, or the backend is not connected).
    bool beginSend(const PendingSend &send);
    MessageRow *makeRow(ChatBubble::Role role, ChatTree::NodeId node, const QString &text);
    MessageRow *rowForNode(ChatTree::NodeId node) const;
    bool anyEditing() const;
    // Enables or disables the per-message actions to match what the panel is doing.
    void refreshRows();
    // Adds the finished reply (if it has any text) under the message it answers. Returns whether a
    // reply was added; a retry that produced nothing leaves the previous reply on screen instead.
    bool commitReply();
    void applyMeterWarning();
    // Send flow: onSend decides whether to measure/compact first, startSend streams the reply.
    void startSend(const PendingSend &send);
    void measureThenSend(const PendingSend &send);
    void compactThenSend(const PendingSend &send);
    void cancelPreparing();
    void addContextDivider(const QString &text);
    // Draws the first `pathCount` messages of the active path (-1 = all) as rows, each preceded by
    // its notes (compaction dividers), then `trailingNotes`. The streaming reply row is added by the caller.
    void renderTranscript(int pathCount = -1, const QStringList &trailingNotes = QStringList(), bool keepRows = false);

    QPointer<AppState> m_appState;
    BackendClient *m_client;
    ModelPicker *m_modelPicker = nullptr;
    QComboBox *m_engineCombo;
    bool m_engineFresh = false;   // chosen since the last load
    QString m_engineModel;        // otherwise the model it was chosen for
    QString m_loadedEngine, m_activeAdapterId, m_activeAdapterName;
    QPointer<QMenu> m_adapterMenu;
    QSpinBox *m_maxTokensSpin;
    QDoubleSpinBox *m_tempSpin;
    QCheckBox *m_ragCheck;
    QPushButton *m_settingsToggle = nullptr;
    QPushButton *m_knowledgeToggle = nullptr;
    QPushButton *m_composerKnowledge = nullptr;   // the icon under the composer that flips m_ragCheck
    QWidget *m_knowledgeDrawer = nullptr;
    class PanelResizer *m_knowledgeResizer = nullptr;
    void fitKnowledgeDrawer();   // wide enough for its content at the current interface size
    bool m_drawerFitPending = false;
    QHBoxLayout *m_workspace = nullptr;
    RagPanel *m_knowledge = nullptr;
    bool m_restoringKnowledge = false;

    // Pinned indicator pills (design doc §8).
    QLabel *m_enginePill;
    QLabel *m_modelPill;
    QLabel *m_adapterPill;

    // Chat bubble area.
    QScrollArea *m_chatScroll;
    QWidget *m_chatHost;
    QLabel *m_emptyConversation = nullptr;
    QLabel *m_knowledgeUseHint = nullptr;
    QWidget *m_welcome = nullptr;
    QVBoxLayout *m_chatLayout;

    // Input row.
    QStackedWidget *m_chatContents = nullptr;
    QButtonGroup *m_modes = nullptr;
    QWidget *m_modeBar = nullptr;
    QWidget *m_chatFooter = nullptr;   // row under the Chat composer that holds m_modeBar in Chat mode
    QWidget *m_modelToolbar = nullptr;
    QLabel *m_toolModelStatus = nullptr;
    QLabel *m_chatAdapter = nullptr;
    ConversationRunPanel *m_toolMode = nullptr;
    QPlainTextEdit *m_input;
    AttachmentTray *m_attachments = nullptr;
    QWidget *m_chatModeSlot = nullptr;
    static constexpr int kGutter = 32;         // beside the header and the conversation
    static constexpr int kDrawerWidth = 316, kDrawerLeft = 20, kDrawerRight = 16;   // as designed, at the default interface size
    static constexpr int kHeaderHeight = 36;   // the chat header and the drawers' headers
    QHBoxLayout *m_shell = nullptr;    // the chat column, then the drawers at full height
    QVBoxLayout *m_column = nullptr;   // header, divider and conversation, with the page padding   // the Chat | Tool switch's place in the composer row
    void setSendState(bool responding);
    int m_streamPieces = 0;
    QElapsedTimer m_streamClock;
    ChatTree::Author m_streamAuthor;   // the model and adapter the streaming reply was asked of
    QString m_attachWarning;                    // the tray's warning while it is in the status line
    QPushButton *m_sendButton;
    QHBoxLayout *m_chatActions = nullptr;   // the Chat composer's action row (the picker sits before Stop)
    QHBoxLayout *m_headerLayout = nullptr;
    QPushButton *m_titleButton = nullptr;
    QMenu *m_titleMenu = nullptr;
    QPushButton *m_adapterChip = nullptr;
    enum class ModelOperation { Idle, Loading, Unloading };
    ModelOperation m_modelOperation = ModelOperation::Idle;
    quint64 m_engineStatusRequest = 0;
    bool m_followOutput = true;     // the view goes along with new text
    bool m_ownScroll = false;
    int m_lastScroll = 0;
    QTimer *m_glide = nullptr;
    QPushButton *m_jump = nullptr;       // over the transcript while its end is out of sight
    QWidget *m_conversationColumn = nullptr;
    QPushButton *m_stopButton;
    QLabel *m_statusLabel;
    StudioCanvas *m_activity = nullptr;

    // The conversation: a tree of messages whose active path is what is on screen and what is
    // sent. Compaction snapshots (`covered` leading messages represented by `summary`) live on
    // the tree nodes, so the transcript itself is never trimmed.
    ChatTree m_tree;
    std::function<int()> m_hourProvider;   // test hook; empty = the clock
    QString m_greeting;                    // the greeting on the blank chat, and the name it was made for
    QString m_greetingName;
    ChatStore *m_store = nullptr;
    QString m_chatId;                    // the saved chat on screen; empty until its first message
    QTimer *m_saveTimer = nullptr;
    bool m_saveDirty = false;
    bool m_busyReported = false;
    ChatTree::NodeId m_replyParent = ChatTree::kRoot;   // the user message the streaming reply answers
    // While a retry streams, only this many path messages count (the user message, not the reply
    // being replaced); -1 otherwise.
    int m_pathLimit = -1;
    // A retry's compaction waits here (not on the tree) until its reply has text, so a failed or
    // stopped retry changes nothing; it is then stored on the new reply.
    std::optional<ChatTree::Compaction> m_retryCompaction;
    bool m_streamHadReply = false;   // the retry replaces an existing reply (false: first reply to a message)
    PendingSend::Kind m_streamKind = PendingSend::NewMessage;   // what the streaming reply belongs to
    PendingSend m_activeSend;                                   // the send being measured or compacted
    std::optional<ChatTree::Compaction> m_pendingCompaction;   // compaction result not yet attached to a message
    QStringList m_pendingNotes;                                // divider texts not yet attached to a message
    ContextMeter *m_meter = nullptr;
    QTimer *m_usageTimer = nullptr;
    quint64 m_usageRequest = 0;
    bool m_modelLoaded = false;
    QJsonArray m_models;            // last /models list, for matching paths back to entries
    QString m_pendingModel;         // selected before the list knew it; applied after the refresh
    QString m_loadedRef;            // engine's loaded_model, as last reported
    QString m_loadingRef;           // the model a load in progress asked for
    int modelRow(const QString &ref) const;
    void loadModelRef(const QString &modelRef);
    int m_autoCompactPercent = 85;
    bool m_preparing = false;          // measuring or compacting before a send
    quint64 m_prepareRequest = 0;
    QPointer<QNetworkReply> m_prepareReply;   // the usage/compact request being awaited
    static constexpr int kKeepRecent = 4;   // messages kept verbatim when compacting
    QString m_shownWarning;
    ChatBubble *m_streamBubble;
    QPointer<MessageRow> m_streamRow;   // the row holding the streaming reply
    QString m_pendingResponse;
    QJsonArray m_pendingSources;
    bool m_streaming;
    bool m_streamFailed = false;
    quint64 m_requestId = 0;
};
