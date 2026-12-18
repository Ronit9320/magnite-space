#include "panels/homepanel.h"

#include "appstate.h"
#include "backend_client.h"
#include "panels/blueprintpreview.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "textformat.h"
#include "theme.h"
#include "widgets/busydots.h"
#include "widgets/button.h"
#include "widgets/chathistorylist.h"
#include "widgets/progressbar.h"

#include <QDir>
#include <QFrame>
#include <QStyle>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTime>
#include <QVBoxLayout>

namespace {

constexpr int kColumnWidth = 1080;   // Home's content column, centred in wider windows
constexpr int kMachineWidth = 300;
constexpr int kActivityRows = 6;
constexpr int kCardColumns = 3;

// A one-line label that shows as much of its text as fits, ending in "…", with the whole text as its tooltip.
class ElideLabel : public QLabel {
public:
    explicit ElideLabel(const QString &objectName, QWidget *parent, Qt::TextElideMode mode = Qt::ElideRight)
        : QLabel(parent), m_mode(mode) {
        setObjectName(objectName);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(24);
    }
    void setFullText(const QString &text) {
        if (text == m_full && !this->text().isEmpty()) return;
        m_full = text;
        refit();
    }
    QSize sizeHint() const override {
        const QSize hint = QLabel::sizeHint();
        return {fontMetrics().horizontalAdvance(m_full) + 2, hint.height()};
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QLabel::resizeEvent(event);
        refit();
    }
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) refit();
    }

private:
    void refit() {
        const QString shown = fontMetrics().elidedText(m_full, m_mode, qMax(0, width()));
        if (shown != text()) setText(shown);
        setToolTip(shown == m_full ? QString() : m_full);
    }
    QString m_full;
    Qt::TextElideMode m_mode;
};

// A Continue card: a keyboard button laid out like a card. QPushButton's own size hints ignore a child
// layout, so a card added while Home is on screen would be squeezed to a button's height.
class CardButton : public QPushButton {
public:
    using QPushButton::QPushButton;
    QSize sizeHint() const override { return layout() ? layout()->sizeHint() : QPushButton::sizeHint(); }
    QSize minimumSizeHint() const override { return layout() ? layout()->minimumSize() : QPushButton::minimumSizeHint(); }
    bool hasHeightForWidth() const override { return layout() && layout()->hasHeightForWidth(); }
    int heightForWidth(int width) const override { return layout() ? layout()->totalHeightForWidth(width) : QPushButton::heightForWidth(width); }
};

QLabel *label(const QString &text, const QString &objectName, QWidget *parent) {
    auto *result = new QLabel(text, parent);
    result->setObjectName(objectName);
    return result;
}

// "2h ago", "now", "Dec 12": the sidebar's short age, read as a phrase.
QString ageText(const QDateTime &when) {
    if (!when.isValid()) return {};
    const QString age = ChatHistoryList::relativeAge(when, QDateTime::currentDateTime());
    const bool unit = !age.isEmpty() && age.back().isLetter() && age.front().isDigit();
    return unit ? age + " ago" : age;
}

QString shortPath(const QString &path) {
    const QString home = QDir::homePath();
    if (!home.isEmpty() && (path == home || path.startsWith(home + '/'))) return "~" + path.mid(home.size());
    return QDir::toNativeSeparators(path);
}

void setTone(QLabel *target, const QString &tone) {
    if (target->property("tone").toString() == tone) return;
    target->setProperty("tone", tone);
    target->style()->unpolish(target);
    target->style()->polish(target);
}

// One meter row of "This machine": a caption and value over a determinate bar.
QWidget *meterRow(const QString &caption, QLabel **value, ProgressBar **bar, QWidget *parent) {
    auto *row = new QWidget(parent);
    auto *layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto *line = new QHBoxLayout;
    line->setSpacing(8);
    line->addWidget(label(caption, "homeMeterCaption", row));
    line->addStretch();
    *value = label({}, "homeMeterValue", row);
    line->addWidget(*value);
    layout->addLayout(line);
    *bar = new ProgressBar(row);
    (*bar)->setObjectName("homeMeter");
    (*bar)->setTextVisible(false);
    (*bar)->setRange(0, 100);
    (*bar)->setFixedHeight(5);
    layout->addWidget(*bar);
    return row;
}

}  // namespace

HomePanel::HomePanel(BackendClient *client, AppState *state, QWidget *parent)
    : BasePanel("Home", parent, true), m_client(client), m_state(state) {
    setObjectName("homePanel");
    m_hour = [] { return QTime::currentTime().hour(); };

    // A centred column, at most kColumnWidth wide.
    auto *centre = new QHBoxLayout;
    centre->setContentsMargins(0, 0, 0, 0);
    centre->addStretch(1);
    auto *column = new QWidget(this);
    column->setObjectName("homeColumn");
    column->setMaximumWidth(kColumnWidth);
    centre->addWidget(column, 100);
    centre->addStretch(1);
    contentLayout()->addLayout(centre);
    contentLayout()->addStretch(1);
    auto *page = new QVBoxLayout(column);
    page->setContentsMargins(8, 10, 8, 8);
    page->setSpacing(22);

    // Greeting, summary and quick actions.
    auto *header = new QHBoxLayout;
    header->setSpacing(24);
    auto *greeting = new QVBoxLayout;
    greeting->setSpacing(6);
    m_greeting = label({}, "homeGreeting", column);
    m_greeting->setAccessibleName("Greeting");
    m_summary = label({}, "homeSummary", column);
    m_summary->setWordWrap(true);
    greeting->addWidget(m_greeting);
    greeting->addWidget(m_summary);
    header->addLayout(greeting, 1);
    auto *actions = new QWidget(column);
    actions->setObjectName("homeActions");
    auto *actionRow = new QHBoxLayout(actions);
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(8);
    const auto action = [&](const QString &text, const QString &icon, void (HomePanel::*signal)()) {
        auto *button = new Button(text, actions);
        button->setObjectName("homeAction");
        button->setProperty("homeIcon", icon);
        connect(button, &QPushButton::clicked, this, signal);
        actionRow->addWidget(button);
    };
    action("New training run", "graduation-cap", &HomePanel::newRunRequested);
    action("Find a model", "search", &HomePanel::findModelRequested);
    action("New blueprint", "layers", &HomePanel::newBlueprintRequested);
    header->addWidget(actions, 0, Qt::AlignBottom);
    page->addLayout(header);

    // The prompt: what it offers depends on the model state.
    m_promptBox = new QFrame(column);
    m_promptBox->setObjectName("homePromptBox");
    auto *box = new QVBoxLayout(m_promptBox);
    box->setContentsMargins(16, 14, 12, 12);
    box->setSpacing(12);
    m_prompt = new QLineEdit(m_promptBox);
    m_prompt->setObjectName("homePrompt");
    m_prompt->setAccessibleName("Ask the loaded model");
    box->addWidget(m_prompt);
    m_loading = new BusyMessage(m_promptBox);
    m_loading->setObjectName("homeLoading");
    box->addWidget(m_loading);
    m_promptError = label({}, "homePromptError", m_promptBox);
    m_promptError->setWordWrap(true);
    box->addWidget(m_promptError);
    auto *promptActions = new QHBoxLayout;
    promptActions->setSpacing(8);
    m_loadModel = new Button(m_promptBox);
    m_loadModel->setObjectName("homeLoadModel");
    m_loadModel->setProperty("homeIcon", "box");
    promptActions->addWidget(m_loadModel);
    m_promptHint = label("Enter starts a new chat", "homePromptHint", m_promptBox);
    promptActions->addWidget(m_promptHint);
    promptActions->addStretch();
    m_send = new Button(m_promptBox);
    m_send->setObjectName("homeSend");
    m_send->setAccessibleName("Start a chat with this message");
    m_send->setToolTip("Start a chat with this message");
    promptActions->addWidget(m_send);
    box->addLayout(promptActions);
    page->addWidget(m_promptBox);
    const auto submit = [this] {
        const QString text = m_prompt->text().trimmed();
        if (text.isEmpty() || !m_prompt->isEnabled()) return;
        m_prompt->clear();
        emit promptSubmitted(text);
    };
    connect(m_prompt, &QLineEdit::returnPressed, this, submit);
    connect(m_send, &QPushButton::clicked, this, submit);
    connect(m_prompt, &QLineEdit::textChanged, this, [this] { m_send->setEnabled(m_prompt->isEnabled() && !m_prompt->text().trimmed().isEmpty()); });
    connect(m_loadModel, &QPushButton::clicked, this, [this] {
        const bool failed = m_state && m_state->model() == AppState::Model::Failed;
        emit loadModelRequested(failed ? QString() : m_lastModelId);
    });

    // Continue: one card per piece of work that applies, never placeholders.
    m_continue = new QWidget(column);
    m_continue->setObjectName("homeContinue");
    auto *continueLayout = new QVBoxLayout(m_continue);
    continueLayout->setContentsMargins(0, 0, 0, 0);
    continueLayout->setSpacing(10);
    continueLayout->addWidget(label("Continue", "homeSectionLabel", m_continue));
    m_continueGrid = new QGridLayout;
    m_continueGrid->setSpacing(12);
    for (int i = 0; i < kCardColumns; ++i) m_continueGrid->setColumnStretch(i, 1);
    continueLayout->addLayout(m_continueGrid);
    page->addWidget(m_continue);

    // Recent activity beside this machine.
    auto *lower = new QHBoxLayout;
    lower->setSpacing(12);
    m_activitySection = new QFrame(column);
    m_activitySection->setObjectName("homeActivity");
    auto *activity = new QVBoxLayout(m_activitySection);
    activity->setContentsMargins(0, 0, 0, 6);
    activity->setSpacing(0);
    auto *activityHead = label("Recent activity", "homeCardHeading", m_activitySection);
    activityHead->setContentsMargins(14, 12, 14, 10);
    activity->addWidget(activityHead);
    m_activityRows = new QVBoxLayout;
    m_activityRows->setSpacing(0);
    activity->addLayout(m_activityRows);
    lower->addWidget(m_activitySection, 1, Qt::AlignTop);

    m_machine = new QFrame(column);
    m_machine->setObjectName("homeMachine");
    auto *machine = new QVBoxLayout(m_machine);
    machine->setContentsMargins(16, 12, 16, 14);
    machine->setSpacing(12);
    auto *machineHead = new QHBoxLayout;
    machineHead->addWidget(label("This machine", "homeCardHeading", m_machine));
    machineHead->addStretch();
    m_device = new ElideLabel("homeDevice", m_machine);
    m_device->setMaximumWidth(150);
    m_device->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    machineHead->addWidget(m_device, 1);
    machine->addLayout(machineHead);
    m_tiles = new QWidget(m_machine);
    auto *tiles = new QHBoxLayout(m_tiles);
    tiles->setContentsMargins(0, 0, 0, 0);
    tiles->setSpacing(8);
    const QStringList tileNames{"Models", "Adapters", "Knowledge"};
    for (int i = 0; i < 3; ++i) {
        auto *tile = new QFrame(m_tiles);
        tile->setObjectName("homeMachineTile");
        auto *tileLayout = new QVBoxLayout(tile);
        tileLayout->setContentsMargins(10, 8, 10, 8);
        tileLayout->setSpacing(2);
        m_machineValues[i] = label({}, "homeMachineValue", tile);
        tileLayout->addWidget(m_machineValues[i]);
        tileLayout->addWidget(label(tileNames[i], "homeMachineName", tile));
        tiles->addWidget(tile, 1);
    }
    machine->addWidget(m_tiles);
    m_vramRow = meterRow("VRAM", &m_vramText, &m_vramBar, m_machine);
    machine->addWidget(m_vramRow);
    m_storageRow = meterRow("Model storage", &m_storageText, &m_storageBar, m_machine);
    machine->addWidget(m_storageRow);
    m_folderRow = new QFrame(m_machine);
    m_folderRow->setObjectName("homeFolderRow");
    auto *folder = new QHBoxLayout(m_folderRow);
    folder->setContentsMargins(0, 8, 0, 0);
    folder->setSpacing(12);
    folder->addWidget(label("Data folder", "homeMeterCaption", m_folderRow));
    m_folderText = new ElideLabel("homeFolder", m_folderRow, Qt::ElideMiddle);
    m_folderText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    folder->addWidget(m_folderText, 1);
    machine->addWidget(m_folderRow);
    lower->addWidget(m_machine, 0, Qt::AlignTop);
    page->addLayout(lower);

    if (m_state) connect(m_state, &AppState::changed, this, &HomePanel::renderState);
    applyIcons();
    render();
}

void HomePanel::applyIcons() {
    for (auto *button : findChildren<QPushButton *>()) {
        const QString name = button->property("homeIcon").toString();
        if (!name.isEmpty()) button->setIcon(Theme::coloredIcon(name, QColor(Theme::textSecondary()), 16));
    }
    // The send arrow sits on the accent fill; disabled, on the inset fill.
    QIcon send = Theme::coloredIcon("arrow-up", QColor(Theme::accentText()), 16);
    send.addPixmap(Theme::coloredIcon("arrow-up", QColor(Theme::textMuted()), 16).pixmap(16, 16), QIcon::Disabled);
    m_send->setIcon(send);
    m_send->setIconSize(QSize(16, 16));
}

void HomePanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) applyIcons();
}

void HomePanel::setChatStore(ChatStore *store) {
    if (m_store) disconnect(m_store, nullptr, this, nullptr);
    m_store = store;
    if (store) connect(store, &ChatStore::changed, this, &HomePanel::renderContinue);
    renderContinue();
}

void HomePanel::setLastModel(const QString &id, const QString &label) {
    if (id == m_lastModelId && label == m_lastModelLabel) return;
    m_lastModelId = id;
    m_lastModelLabel = label;
    renderPrompt();
}

void HomePanel::setLastBlueprintRun(const QJsonObject &run) {
    if (run == m_lastRun) return;
    m_lastRun = run;
    renderContinue();
}

void HomePanel::setRecentActivity(const QList<ActivityEntry> &entries) {
    const auto shown = entries.mid(0, kActivityRows);
    if (shown == m_activity) return;
    m_activity = shown;
    renderActivity();
}

void HomePanel::setTelemetry(const QJsonObject &telemetry) {
    m_telemetry = telemetry;
    renderMachine();
}

void HomePanel::applyStats(const QJsonObject &stats) {
    m_stats = stats;
    renderMachine();
}

void HomePanel::applyStorage(const QJsonObject &storage) {
    m_storage = storage;
    renderMachine();
}

void HomePanel::refreshMachine() {
    if (!m_client || !m_client->isReady()) return;
    const QPointer<HomePanel> guard(this);
    if (!m_statsPending) {
        m_statsPending = true;
        m_client->get("/system/stats", [guard](int status, const QJsonDocument &doc) {
            if (!guard) return;
            guard->m_statsPending = false;
            if (status == 200 && doc.isObject()) guard->applyStats(doc.object());
        });
    }
    if (!m_storagePending && !(m_storageAge.isValid() && m_storageAge.elapsed() < 30000)) {
        m_storagePending = true;
        m_storageAge.start();
        m_client->get("/system/storage", [guard](int status, const QJsonDocument &doc) {
            if (!guard) return;
            guard->m_storagePending = false;
            if (status == 200 && doc.isObject()) guard->applyStorage(doc.object());
        });
    }
}

void HomePanel::setHourProviderForTest(std::function<int()> provider) {
    m_hour = provider ? std::move(provider) : std::function<int()>([] { return QTime::currentTime().hour(); });
    render();
}

QStringList HomePanel::continueCards() const { return m_cards; }

QString HomePanel::greetingText() const { return Greeting::variants(m_hour(), Greeting::userName()).first(); }

QString HomePanel::summaryText() const {
    QString model = "No model is loaded.";
    if (m_state) {
        const QString name = m_state->loadedModel().name;
        switch (m_state->model()) {
        case AppState::Model::Loading: model = QString("Loading %1…").arg(name); break;
        case AppState::Model::Loaded:
        case AppState::Model::Generating: model = QString("%1 is loaded.").arg(name); break;
        case AppState::Model::Failed: model = QString("%1 could not be loaded.").arg(name); break;
        case AppState::Model::None: break;
        }
    }
    int training = 0, downloads = 0;
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind == "training") ++training;
            else if (activity.kind == "download") ++downloads;
        }
    QStringList work;
    if (training) work << countOf(training, "run") + (training == 1 ? " is" : " are") + " training";
    if (downloads) work << countOf(downloads, "model") + (downloads == 1 ? " is" : " are") + " downloading";
    return work.isEmpty() ? model : model + " " + work.join(" and ") + ".";
}

void HomePanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    render();
    refreshMachine();
}

void HomePanel::render() {
    m_greeting->setText(greetingText());
    m_summary->setText(summaryText());
    renderPrompt();
    renderContinue();
    renderMachine();
    renderActivity();
}

void HomePanel::renderState() {
    m_summary->setText(summaryText());
    renderPrompt();
    renderContinue();
}

void HomePanel::renderPrompt() {
    using Model = AppState::Model;
    const bool ready = m_state && m_state->backend() == AppState::Backend::Ready;
    const Model model = m_state ? m_state->model() : Model::None;
    const QString name = m_state ? m_state->loadedModel().name : QString();
    QString placeholder, loadText, error;
    bool enabled = false, loading = false;
    if (!ready) {
        placeholder = "Waiting for the local service…";
    } else {
        switch (model) {
        case Model::None:
            placeholder = "Choose a model to start";
            loadText = m_lastModelId.isEmpty() ? "Choose a model" : "Load " + (m_lastModelLabel.isEmpty() ? m_lastModelId : m_lastModelLabel);
            break;
        case Model::Loading: loading = true; break;
        case Model::Loaded: placeholder = QString("Ask %1 anything").arg(name); enabled = true; break;
        case Model::Generating: placeholder = QString("%1 is responding…").arg(name); break;
        case Model::Failed:
            placeholder = QString("%1 could not be loaded").arg(name);
            loadText = "Choose another model";
            error = m_state->modelError();
            break;
        }
    }
    m_prompt->setPlaceholderText(placeholder);
    m_prompt->setEnabled(enabled);
    m_prompt->setVisible(!loading);
    if (loading) {
        const QString text = QString("Loading %1…").arg(name);
        if (m_loading->text() != text || m_loading->isHidden()) m_loading->start(text);
        m_loading->setToolTip("First use may download files");
    } else {
        m_loading->stop();
    }
    m_promptError->setText(error);
    m_promptError->setVisible(!error.isEmpty());
    m_loadModel->setText(loadText);
    m_loadModel->setVisible(!loadText.isEmpty());
    m_promptHint->setVisible(enabled);
    m_send->setVisible(ready && (model == Model::Loaded || model == Model::Generating));
    m_send->setEnabled(enabled && !m_prompt->text().trimmed().isEmpty());
}

QPushButton *HomePanel::makeCard(const QString &key) {
    auto *card = new CardButton(m_continue);
    card->setObjectName("homeCard");
    card->setProperty("card", key);
    card->setCursor(Qt::PointingHandCursor);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    card->setSizePolicy(policy);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *kind = label({}, "homeCardKind", card);
    head->addWidget(kind);
    head->addStretch();
    auto *meta = label({}, "homeCardMeta", card);
    head->addWidget(meta);
    layout->addLayout(head);
    layout->addWidget(new ElideLabel("homeCardTitle", card));
    auto *body = label({}, "homeCardBody", card);
    body->setWordWrap(true);
    layout->addWidget(body);
    auto *bar = new ProgressBar(card);
    bar->setObjectName("homeCardProgress");
    bar->setTextVisible(false);
    bar->setRange(0, 100);
    bar->setFixedHeight(5);
    layout->addWidget(bar);
    layout->addWidget(new ElideLabel("homeCardFooter", card));
    layout->addStretch();
    for (auto *child : card->findChildren<QWidget *>()) child->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(card, &QPushButton::clicked, this, [this, card] {
        const QString target = card->property("target").toString();
        const QString which = card->property("card").toString();
        if (which == "training") emit openRunRequested(target);
        else if (which == "chat") emit openChatRequested(target);
        else if (which == "download") emit openDownloadsRequested();
        else if (which == "blueprint") emit openBlueprintRunRequested(target);
    });
    return card;
}

void HomePanel::fillCard(QPushButton *card, const Card &content) {
    card->setProperty("target", content.target);
    auto *kind = card->findChild<QLabel *>("homeCardKind");
    kind->setText(content.kind);
    setTone(kind, content.tone);
    card->findChild<QLabel *>("homeCardMeta")->setText(content.meta);
    static_cast<ElideLabel *>(card->findChild<QLabel *>("homeCardTitle"))->setFullText(content.title);
    auto *body = card->findChild<QLabel *>("homeCardBody");
    body->setText(content.body);
    body->setVisible(!content.body.isEmpty());
    auto *bar = card->findChild<ProgressBar *>("homeCardProgress");
    bar->setVisible(content.percent >= 0);
    if (content.percent >= 0) bar->setValue(content.percent);
    auto *footer = static_cast<ElideLabel *>(card->findChild<QLabel *>("homeCardFooter"));
    footer->setFullText(content.footer);
    footer->setVisible(!content.footer.isEmpty());
    card->setAccessibleName(QString("Continue: %1, %2").arg(content.kind, content.title));
    card->setToolTip(content.title);
}

void HomePanel::renderContinue() {
    QList<QPair<QString, Card>> wanted;
    QList<AppState::Activity> downloads;
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind == "download") downloads << activity;
        }
    if (m_state)
        for (const auto &activity : m_state->activities()) {
            if (activity.kind != "training") continue;
            Card card{"Training", "live", activity.percent >= 0 ? QString("%1%").arg(activity.percent) : QString(), activity.title, {},
                      activity.percent, activity.detail.isEmpty() ? QString() : activity.detail.left(1).toUpper() + activity.detail.mid(1),
                      activity.id.mid(QString("training:").size())};
            wanted.append({"training", card});
            break;
        }
    if (m_store && !m_store->list().isEmpty()) {
        const ChatSummary chat = m_store->list().first();
        // The preview needs the chat file: read it only when that chat changed, not on every progress tick.
        const QString key = chat.id + '@' + QString::number(chat.updated.toMSecsSinceEpoch());
        if (key != m_chatKey) {
            m_chatKey = key;
            m_chatPreview.clear();
            m_chatMessages = 0;
            if (const auto tree = m_store->load(chat.id)) {
                const auto path = tree->activePath();
                m_chatMessages = path.size();
                for (auto it = path.crbegin(); it != path.crend(); ++it)
                    if (tree->role(*it) == "assistant") { m_chatPreview = tree->content(*it).simplified(); break; }
            }
            if (m_chatPreview.size() > 140) m_chatPreview = m_chatPreview.left(139).trimmed() + QChar(0x2026);
        }
        wanted.append({"chat", Card{"Conversation", {}, ageText(chat.updated), chat.title.isEmpty() ? QString("New chat") : chat.title,
                                    m_chatPreview, -1, m_chatMessages ? countOf(m_chatMessages, "message") : QString(), chat.id}});
    }
    if (!downloads.isEmpty()) {
        const auto &download = downloads.first();
        QStringList footer;
        if (!download.detail.isEmpty()) footer << download.detail;
        if (downloads.size() > 1) footer << countOf(downloads.size() - 1, "more queued", "more queued");
        wanted.append({"download", Card{"Downloading", {}, download.percent >= 0 ? QString("%1%").arg(download.percent) : QString(),
                                        download.title, {}, download.percent, footer.join(" · "), download.id}});
    }
    if (!m_lastRun.isEmpty() && !m_lastRun["id"].toString().isEmpty()) {
        const QString status = m_lastRun["status"].toString();
        const auto created = m_lastRun["created"].toVariant().toLongLong();
        wanted.append({"blueprint", Card{"Blueprint run", status == "running" ? "live" : QString(),
                                         created > 0 ? ageText(QDateTime::fromMSecsSinceEpoch(created)) : QString(),
                                         m_lastRun["name"].toString("Blueprint run"), {}, -1,
                                         BlueprintPreview::statusLabel(status), m_lastRun["id"].toString()}});
    }

    QStringList keys;
    for (const auto &[key, content] : wanted) keys << key;
    // Cards that no longer apply go; the rest are updated in place so focus and hover survive progress ticks.
    for (auto it = m_cardWidgets.begin(); it != m_cardWidgets.end();) {
        if (!keys.contains(it.key())) { delete it.value(); it = m_cardWidgets.erase(it); }
        else ++it;
    }
    for (auto *card : std::as_const(m_cardWidgets)) m_continueGrid->removeWidget(card);
    for (int i = 0; i < wanted.size(); ++i) {
        const auto &[key, content] = wanted[i];
        QPushButton *&card = m_cardWidgets[key];
        if (!card) card = makeCard(key);
        fillCard(card, content);
        m_continueGrid->addWidget(card, i / kCardColumns, i % kCardColumns);
    }
    m_cards = keys;
    m_continue->setVisible(!m_cards.isEmpty());
}

void HomePanel::renderMachine() {
    const bool hasStats = !m_stats.isEmpty();
    const double used = m_telemetry["used_bytes"].toDouble(-1), total = m_telemetry["total_bytes"].toDouble(-1);
    const bool hasMemory = used >= 0 && total > 0;
    const double models = m_storage["models"].toObject()["bytes"].toDouble(-1);
    const double free = m_storage["free_bytes"].toDouble(-1), disk = m_storage["disk_total_bytes"].toDouble(-1);
    const bool hasStorage = models >= 0 && free >= 0;
    const QString folder = m_storage["data_directory"].toString();

    m_tiles->setVisible(hasStats);
    if (hasStats) {
        const auto count = [this](const char *section, const char *key) {
            const auto value = m_stats[section].toObject()[key];
            return value.isDouble() ? QLocale().toString(value.toInteger()) : QString("–");
        };
        m_machineValues[0]->setText(count("models", "total"));
        m_machineValues[1]->setText(count("adapters", "total"));
        m_machineValues[2]->setText(count("knowledge", "documents"));
    }
    m_vramRow->setVisible(hasMemory);
    if (hasMemory) {
        const QString kind = m_telemetry["kind"].toString();
        m_vramRow->findChild<QLabel *>("homeMeterCaption")->setText(kind.isEmpty() ? QString("Memory") : kind);
        m_vramText->setText(QString("%1 of %2").arg(formatBytes(qint64(used)), formatBytes(qint64(total))));
        m_vramBar->setValue(qBound(0, qRound(used * 100 / total), 100));
    }
    m_storageRow->setVisible(hasStorage);
    if (hasStorage) {
        m_storageText->setText(QString("%1 · %2 free").arg(formatBytes(qint64(models)), formatBytes(qint64(free))));
        // A share of the disk only when the model cache is on the disk that was measured.
        const bool sameDisk = m_storage["cache_on_data_volume"].toBool(true);
        m_storageBar->setValue(disk > 0 && sameDisk ? qBound(0, qRound(models * 100 / disk), 100) : 0);
        m_storageBar->setVisible(disk > 0 && sameDisk);
    }
    m_folderRow->setVisible(!folder.isEmpty());
    static_cast<ElideLabel *>(m_folderText)->setFullText(shortPath(folder));
    m_folderText->setToolTip(QDir::toNativeSeparators(folder));
    const QString device = m_telemetry["device"].toString();
    static_cast<ElideLabel *>(m_device)->setFullText(device);
    m_device->setVisible(!device.isEmpty());
    m_machine->setVisible(hasStats || hasMemory || hasStorage || !folder.isEmpty());
}

void HomePanel::renderActivity() {
    while (auto *item = m_activityRows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &entry : std::as_const(m_activity)) {
        auto *row = new QFrame(m_activitySection);
        row->setObjectName("homeActivityRow");
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(14, 0, 14, 0);
        layout->setSpacing(12);
        row->setFixedHeight(40);
        auto *dot = new QLabel(row);
        dot->setObjectName("homeActivityDot");
        dot->setFixedSize(8, 8);
        dot->setProperty("tone", entry.status == "Completed" ? "ok" : entry.status == "Failed" ? "error" : QString());
        layout->addWidget(dot);
        auto *name = new ElideLabel("homeActivityName", row);
        name->setFullText(entry.name);
        if (!entry.detail.isEmpty()) name->setToolTip(entry.name + "\n" + entry.detail);
        layout->addWidget(name, 1);
        auto *what = label(entry.action, "homeActivityMeta", row);
        what->setFixedWidth(90);
        layout->addWidget(what);
        auto *status = label(entry.status, "homeActivityMeta", row);
        status->setFixedWidth(90);
        layout->addWidget(status);
        auto *when = label(ageText(entry.time), "homeActivityWhen", row);
        when->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        when->setMinimumWidth(64);
        layout->addWidget(when);
        m_activityRows->addWidget(row);
    }
    m_activitySection->setVisible(!m_activity.isEmpty());
    // Alone, this machine spans the column; beside the activity list it keeps a fixed width.
    m_machine->setMinimumWidth(m_activity.isEmpty() ? 0 : kMachineWidth);
    m_machine->setMaximumWidth(m_activity.isEmpty() ? QWIDGETSIZE_MAX : kMachineWidth);
}
