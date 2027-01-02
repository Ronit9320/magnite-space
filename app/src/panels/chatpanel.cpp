#include "appstate.h"
#include "widgets/motion.h"
#include "widgets/panelresizer.h"
#include "widgets/spinbox.h"
#include <QPlainTextEdit>
#include <QTime>
#include <QRandomGenerator>
#include <QKeyEvent>
#include <QTextCursor>
#include "panels/chatpanel.h"
#include "modellabels.h"

#include "attachments.h"
#include "widgets/attachmenttray.h"
#include "panels/adapterdialogs.h"
#include "panels/blueprintpanel.h"
#include "panels/chatstore.h"
#include "panels/ragpanel.h"
#include "reasoning.h"
#include "theme.h"
#include "widgets/uikit.h"
#include "widgets/edgescrollbar.h"
#include "panels/greeting.h"

#include "backend_client.h"
#include "widgets/surface.h"
#include "widgets/studiocanvas.h"
#include "widgets/brandmark.h"
#include <QPainter>
#include "widgets/contextmeter.h"
#include "widgets/librarydialog.h"
#include "widgets/flowlayout.h"
#include "panels/chatbubble.h"
#include "panels/messagerow.h"

#include <QSettings>
#include "widgets/shortcuts.h"
#include <QStyle>
#include <QHash>
#include <cmath>
#include <utility>
#include "widgets/toggleswitch.h"
#include "widgets/combobox.h"
#include "widgets/modelpicker.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkReply>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionButton>
#include <QPushButton>
#include "widgets/button.h"
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {
// The header's chat title: shows as much of the title as fits (… and a tooltip otherwise), with a
// chevron, and opens the chat's menu. Painted here so its width is exactly padding + title + chevron.
class TitleButton : public QPushButton {
public:
    static constexpr int kPad = 8, kGap = 6, kChevron = 12;
    explicit TitleButton(QWidget *parent) : QPushButton(parent) {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(30);
        setProperty("alwaysChevron", true);
    }
    void setTitle(const QString &title) {
        m_title = title;
        setToolTip(title);
        setAccessibleName("Chat: " + title);
        fit();
        updateGeometry();
        update();
    }
    QSize sizeHint() const override {
        // +2: elidedText measures a pixel or two wider than horizontalAdvance for the same string.
        return {2 * kPad + fontMetrics().horizontalAdvance(m_title) + 2 + kGap + kChevron, 30};
    }
    QSize minimumSizeHint() const override { return {qMin(sizeHint().width(), 96), 30}; }

protected:
    void resizeEvent(QResizeEvent *event) override { QPushButton::resizeEvent(event); fit(); }
    void changeEvent(QEvent *event) override {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::FontChange) { fit(); updateGeometry(); }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        QStyleOptionButton option;
        initStyleOption(&option);
        option.text.clear();
        option.features &= ~QStyleOptionButton::HasMenu;
        style()->drawControl(QStyle::CE_PushButtonBevel, &option, &painter, this);
        const QColor ink = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText);
        painter.setPen(ink);
        painter.setFont(font());
        const QRect textBox(kPad, 0, width() - 2 * kPad - kGap - kChevron, height());
        painter.drawText(textBox, Qt::AlignVCenter | Qt::AlignLeft, text());
        // C1: the chevron shows on a new chat too (muted further while there is nothing to rename).
        const QRect chevron(width() - kPad - kChevron, (height() - kChevron) / 2, kChevron, kChevron);
        Theme::coloredIcon("chevron-down", QColor(Theme::textMuted()), kChevron).paint(&painter, chevron);
    }

private:
    void fit() {
        const QString shown = fontMetrics().elidedText(m_title, Qt::ElideRight, qMax(0, width() - 2 * kPad - kGap - kChevron));
        if (shown != text()) setText(shown);
    }
    QString m_title;
};

QPushButton *toolbarIcon(QWidget *parent, const QString &label, const QString &icon) {
    auto *button = new QPushButton(parent);
    button->setProperty("conversationIcon", true);
    button->setProperty("themeIcon", icon);
    button->setIcon(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 18));
    button->setIconSize(QSize(18, 18));
    button->setFixedSize(34, 34);
    button->setAccessibleName(label);
    button->setToolTip(label);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}
}

ChatPanel::ChatPanel(QWidget *parent)
    : BasePanel("Conversation", parent, true)
    , m_client(nullptr)
    , m_engineCombo(nullptr)
    , m_maxTokensSpin(nullptr)
    , m_tempSpin(nullptr)
    , m_ragCheck(nullptr)
    , m_enginePill(nullptr)
    , m_modelPill(nullptr)
    , m_adapterPill(nullptr)
    , m_chatScroll(nullptr)
    , m_chatHost(nullptr)
    , m_chatLayout(nullptr)
    , m_input(nullptr)
    , m_sendButton(nullptr)
    , m_stopButton(nullptr)
    , m_statusLabel(nullptr)
    , m_streamBubble(nullptr)
    , m_streaming(false)
{
    setupUi();
    showBlankChat();
}

void ChatPanel::showBlankChat() {
    const int hour = m_hourProvider ? m_hourProvider() : QTime::currentTime().hour();
    m_greetingName = Greeting::userName();
    // C7: the same wording Home shows for this hour.
    m_greeting = Greeting::variants(hour, m_greetingName).first();
    m_emptyConversation->setText(m_greeting);
}

void ChatPanel::setupUi() {
    m_modeBar = new QWidget(this);
    auto *modeBar = new QHBoxLayout(m_modeBar);
    modeBar->setContentsMargins(0, 0, 0, 0);
    modeBar->setSpacing(4);
    m_modes = new QButtonGroup(m_modeBar);
    // Running a saved workflow lives in Blueprints (its "Run a workflow" page); Chat is for chatting.
    const QStringList names{"Chat", "Tool mode"};
    const QStringList descriptions{"Test messages with a local model or adapter",
        "Give a task to the local model through Pi"};
    for (int index = 0; index < names.size(); ++index) {
        auto *button = new Button(names.at(index), m_modeBar);
        button->setObjectName("conversationMode");
        button->setCheckable(true);
        button->setChecked(index == 0);
        button->setToolTip(descriptions.at(index));
        button->setAccessibleDescription(descriptions.at(index));
        m_modes->addButton(button, index);
        modeBar->addWidget(button);
    }
    modeBar->addStretch();
    m_modeBar->hide();   // placed in the composer row by placeModeBar() (Tool mode moves it under its own composer)

    // K1: the chat column (header, divider, conversation) keeps the page padding; the drawers sit beside it,
    // flush with the page's edges, so the Knowledge pane runs the full height.
    static_cast<QBoxLayout *>(layout())->setContentsMargins(0, 0, 0, 0);
    m_shell = new QHBoxLayout;
    m_shell->setContentsMargins(0, 0, 0, 0);
    m_shell->setSpacing(0);
    contentLayout()->addLayout(m_shell, 1);
    auto *chatColumn = new QWidget(this);
    chatColumn->setObjectName("chatColumn");
    m_column = new QVBoxLayout(chatColumn);
    m_column->setContentsMargins(0, 18, 0, 20);   // the divider runs edge to edge; what is above and below it is inset
    m_column->setSpacing(8);
    m_shell->addWidget(chatColumn, 1);

    // One header row: the chat's title (rename, pin, delete), its adapter, context use, model
    // settings and Knowledge. The ring joins once the context meter exists (below).
    m_modelToolbar = new QWidget(this);
    m_modelToolbar->setObjectName("chatHeader");
    m_modelToolbar->setFixedHeight(kHeaderHeight);
    auto *toolbar = new QHBoxLayout(m_modelToolbar);
    m_headerLayout = toolbar;
    toolbar->setContentsMargins(kGutter, 0, kGutter, 0);
    toolbar->setSpacing(6);
    m_titleButton = new TitleButton(m_modelToolbar);
    m_titleButton->setObjectName("chatTitleMenu");
    m_titleMenu = new QMenu(m_titleButton);
    m_titleMenu->setObjectName("chatTitleActions");
    m_titleButton->setMenu(m_titleMenu);
    toolbar->addWidget(m_titleButton);
    m_adapterChip = new Button("No adapter", m_modelToolbar);
    m_adapterChip->setObjectName("chatAdapterChip");
    m_adapterChip->setToolTip("Adapters for this model");
    m_adapterChip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // C1: a plug before the adapter's name and a chevron after it (the QSS right padding leaves its room).
    m_adapterChip->setProperty("chipIcon", "plug");
    m_adapterChip->setProperty("themeIcon", "plug");
    m_adapterChip->setIcon(Theme::coloredIcon("plug", QColor(Theme::textSecondary()), 14));
    m_adapterChip->setIconSize(QSize(14, 14));
    {
        auto *row = new QHBoxLayout(m_adapterChip);
        row->setContentsMargins(0, 0, 8, 0);
        row->addStretch(1);
        auto *chevron = new QLabel(m_adapterChip);
        chevron->setObjectName("chatAdapterChevron");
        chevron->setFixedSize(12, 12);
        chevron->setAttribute(Qt::WA_TransparentForMouseEvents);
        chevron->setPixmap(Theme::coloredIcon("chevron-down", QColor(Theme::textMuted()), 12).pixmap(12, 12));
        row->addWidget(chevron);
    }
    connect(m_adapterChip, &QPushButton::clicked, this, [this] { openAdapterMenu(); });
    // The model choice lives in the composer, beside Send (placeModelPicker); picking a model loads it.
    m_modelPicker = new ModelPicker(this);
    connect(m_modelPicker, &ModelPicker::chosen, this, [this](const QString &id) {
        const QString engine = currentEngineName();
        if (m_modelLoaded && modelRow(m_loadedRef) >= 0 && modelRow(m_loadedRef) == modelRow(id) &&
            (engine.isEmpty() || engine == m_loadedEngine)) return;   // already loaded
        selectModelId(id);
        loadModelRef(id);
    });
    connect(m_modelPicker, &ModelPicker::unloadRequested, this, &ChatPanel::onUnloadModel);
    connect(m_modelPicker, &ModelPicker::engineChosen, this, &ChatPanel::setEngineName);
    toolbar->addStretch(1);
    toolbar->addWidget(m_adapterChip);
    m_settingsToggle = toolbarIcon(this, "Model settings", "sliders-horizontal");
    m_settingsToggle->setObjectName("chatSettingsButton");
    m_settingsToggle->setCheckable(true);
    toolbar->addWidget(m_settingsToggle);
    m_knowledgeToggle = toolbarIcon(this, "Knowledge", "database");
    m_knowledgeToggle->setObjectName("conversationKnowledgeToggle");
    m_knowledgeToggle->setCheckable(true);
    toolbar->addWidget(m_knowledgeToggle);
    m_knowledgeToggle->hide();
    m_column->addWidget(m_modelToolbar);
    // C1: a divider under the header.
    auto *headerRule = UiKit::hairline(Qt::Horizontal, this);
    headerRule->setProperty("chatHeaderRule", true);
    m_column->addWidget(headerRule);
    auto *inset = new QVBoxLayout;
    inset->setContentsMargins(kGutter, 0, kGutter, 0);
    inset->setSpacing(8);
    m_column->addLayout(inset, 1);
    m_toolModelStatus = new QLabel(this);
    m_toolModelStatus->setObjectName("cardMeta");
    m_toolModelStatus->setTextFormat(Qt::PlainText);
    m_toolModelStatus->setWordWrap(true);
    m_toolModelStatus->hide();
    inset->addWidget(m_toolModelStatus);
    m_chatAdapter = new QLabel(this);
    m_chatAdapter->setObjectName("cardMeta");
    m_chatAdapter->setTextFormat(Qt::PlainText);
    m_chatAdapter->setWordWrap(true);
    m_chatAdapter->hide();
    inset->addWidget(m_chatAdapter);

    connect(m_settingsToggle, &QPushButton::toggled, this, [this](bool open) {
        if (open) m_knowledgeToggle->setChecked(false);
    });
    connect(m_knowledgeToggle, &QPushButton::toggled, this, [this](bool open) {
        if (open) m_settingsToggle->setChecked(false);
    });

    m_workspace = new QHBoxLayout;
    m_workspace->setSpacing(12);
    inset->addLayout(m_workspace, 1);
    m_chatContents = new QStackedWidget(this);
    auto *regularChat = new QWidget;
    auto *layout = new QVBoxLayout(regularChat);
    layout->setContentsMargins(0, 0, 0, 0);
    m_chatContents->addWidget(regularChat);
    m_workspace->addWidget(m_chatContents, 1);
    auto *controls = addDrawer("Model settings", "chatSettings", m_settingsToggle);
    m_engineCombo = new ComboBox(this);
    m_engineCombo->addItems({"Auto (global setting)", "Local (vLLM)", "Local (llama.cpp)", "Local (torch)", "Local (Ollama)"});
    Surface::field(controls, "Engine", m_engineCombo);
    connect(m_engineCombo, &QComboBox::currentIndexChanged, this, [this] {
        m_engineFresh = true;
        m_modelPicker->setEngine(currentEngineName());
        emit engineNameChanged(currentEngineName());
    });
    m_maxTokensSpin = new SpinBox(this);
    m_maxTokensSpin->setRange(1, 8192);
    m_maxTokensSpin->setValue(256);
    Surface::field(controls, "Response tokens", m_maxTokensSpin);
    m_tempSpin = new DoubleSpinBox(this);
    m_tempSpin->setRange(0.0, 2.0);
    m_tempSpin->setValue(0.7);
    m_tempSpin->setSingleStep(0.05);
    m_tempSpin->setDecimals(2);
    Surface::field(controls, "Temperature", m_tempSpin);
    controls->addSpacing(8);
    m_enginePill = new QLabel("engine: —", this);
    m_modelPill = new QLabel("model: —", this);
    m_adapterPill = new QLabel("adapter: —", this);
    for (auto *pill : {m_enginePill, m_modelPill, m_adapterPill}) {
        pill->setObjectName("chatPill");
        pill->setTextFormat(Qt::PlainText);
        pill->setWordWrap(true);
        controls->addWidget(pill);
    }
    m_adapterPill->hide();
    auto *graphics = new Button("GGUF graphics settings", this);
    graphics->setObjectName("secondaryBtn");
    connect(graphics, &QPushButton::clicked, this, &ChatPanel::graphicsSettingsRequested);
    controls->addWidget(graphics, 0, Qt::AlignLeft);
    auto *manageAdapters = new Button("Manage adapters", this);
    connect(manageAdapters, &QPushButton::clicked, this, &ChatPanel::adaptersRequested);
    controls->addWidget(manageAdapters, 0, Qt::AlignLeft);
    auto *refreshBtn = new Button("Refresh", this);
    controls->addWidget(refreshBtn, 0, Qt::AlignLeft);
    controls->addStretch();
    connect(refreshBtn, &QPushButton::clicked, this, [this]() { refreshModels(); refreshEngineStatus(); });

    // A readable, centered conversation column, without a permanent inspector.
    auto *centerRow = new QHBoxLayout();
    auto *column = new QWidget(this);
    m_conversationColumn = column;
    auto *conversation = new QVBoxLayout(column);
    conversation->setContentsMargins(12, 0, 12, 0);
    conversation->setSpacing(12);
    centerRow->addStretch();
    centerRow->addWidget(column, 1);
    centerRow->addStretch();
    layout->addLayout(centerRow, 1);
    m_chatScroll = new QScrollArea(this);
    m_chatScroll->setWidgetResizable(true);
    m_chatScroll->setFrameShape(QFrame::NoFrame);
    m_chatScroll->viewport()->setAutoFillBackground(false);
    m_chatScroll->setMinimumHeight(180);
    // New text is followed until the reader scrolls up, and again once they are back at the end.
    connect(m_chatScroll->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value) {
        if (m_ownScroll) return;
        const bool up = value < std::exchange(m_lastScroll, value);
        m_followOutput = value >= m_chatScroll->verticalScrollBar()->maximum() - (up ? 1 : 24);
        if (!m_followOutput) m_glide->stop();
        updateJumpButton();
    });
    connect(m_chatScroll->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] { updateJumpButton(); });
    m_glide = new QTimer(this);
    m_glide->setInterval(16);
    m_glide->setTimerType(Qt::PreciseTimer);
    connect(m_glide, &QTimer::timeout, this, [this] {
        const auto *bar = m_chatScroll->verticalScrollBar();
        const int left = bar->maximum() - bar->value();
        if (left > 0) scrollTo(bar->value() + qMax(1, int(std::ceil(left * 0.2))));
        else if (!m_streamBubble || m_streamBubble->settled()) m_glide->stop();
    });
    m_chatHost = new QWidget(this);
    m_chatLayout = new QVBoxLayout(m_chatHost);
    m_chatLayout->setContentsMargins(4, 8, 12, 8);
    m_chatLayout->setSpacing(14);
    m_welcome = new QWidget(m_chatHost);
    auto *welcome = new QVBoxLayout(m_welcome);
    welcome->setSpacing(8);
    welcome->setContentsMargins(0,4,0,4);
    welcome->addStretch();
    // Home carries the welcome; an empty chat keeps its greeting and starter prompts.
    m_emptyConversation = new QLabel("Your model. Your way.", m_welcome);
    m_emptyConversation->setObjectName("emptyConversation");
    m_emptyConversation->setAlignment(Qt::AlignCenter);
    m_emptyConversation->setWordWrap(true);
    welcome->addWidget(m_emptyConversation);
    auto *hint = new QLabel("Test a local model or adapter with a prompt.", m_welcome);
    hint->setObjectName("cardMeta");
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    welcome->addWidget(hint);
    // A flow keeps the three cards on one row when there is room and moves
    // one down when an open drawer narrows the column, instead of squeezing labels.
    auto *suggestionHost = new QWidget(m_welcome);
    // C8: the three starters share one row and shrink with it (their text wraps), Knowledge pane open or not.
    auto *suggestions = new QHBoxLayout(suggestionHost);
    suggestions->setContentsMargins(0, 0, 0, 0);
    suggestions->setSpacing(10);
    struct WorkspaceAction {
        QString label;
        QString description;
    };
    const WorkspaceAction workspaceActions[] = {
        {"Test a prompt", "Draft a reasoning prompt for your selected model."},
        {"Ask docs", "Enable Knowledge and draft a question about your ingested documents."},
        {"Test an adapter", "Choose trained weights for your local model."}
    };
    for (int i = 0; i < 3; ++i) {
        auto *button = new Button(workspaceActions[i].label, m_welcome);
        button->setObjectName("promptSuggestion");
        button->setProperty("wordWrap", true);
        QSizePolicy cardPolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        cardPolicy.setHeightForWidth(true);   // the card wraps its text, so its height depends on its width
        button->setSizePolicy(cardPolicy);
        button->setToolTip(workspaceActions[i].description);
        suggestions->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, i]() {
            if (i == 2) {
                emit adaptersRequested();
                return;
            }
            if (i == 1) {
                m_ragCheck->setChecked(true);
                showKnowledge();
            }
            m_input->setPlainText(i == 0
                ? "Walk me through your reasoning on this problem: "
                : "Using my documents, help me understand: ");
            auto cursor = m_input->textCursor();
            cursor.movePosition(QTextCursor::End);
            m_input->setTextCursor(cursor);
            m_input->setFocus();
        });
    }
    welcome->addWidget(suggestionHost);
    welcome->addStretch();
    m_chatLayout->addWidget(m_welcome, 1);
    m_chatScroll->setWidget(m_chatHost);
    conversation->addWidget(m_chatScroll, 1);
    EdgeScrollBar::attach(m_chatScroll);
    m_jump = new Button(column);
    m_jump->setObjectName("chatJumpToEnd");
    m_jump->setProperty("themeIcon", "arrow-down");
    m_jump->setIcon(Theme::coloredIcon("arrow-down", QColor(Theme::textSecondary()), 16));
    m_jump->setIconSize(QSize(16, 16));
    m_jump->setFixedSize(34, 34);
    m_jump->setProperty("roundSend", true);
    m_jump->setProperty("floating", true);
    m_jump->setCursor(Qt::PointingHandCursor);
    m_jump->setAccessibleName("Go to the latest message");
    m_jump->setToolTip("Go to the latest message");
    m_jump->hide();
    connect(m_jump, &QPushButton::clicked, this, [this] {
        scrollToBottom(true);
        m_jump->hide();
    });

    auto *composer = Surface::card(this);
    composer->parentWidget()->setObjectName("chatComposer");
    composer->setContentsMargins(16, 12, 12, 10);
    m_input = new QPlainTextEdit(this);
    m_input->setObjectName("chatInput");
    m_input->setPlaceholderText("Enter a prompt to test the loaded model…");
    m_input->setAccessibleName("Chat message");
    m_input->setFixedHeight(64);
    m_input->setTabChangesFocus(true);
    m_input->installEventFilter(this);
    m_attachments = new AttachmentTray(AttachmentTray::Mode::Extract, this);
    m_attachments->addDropTarget(composer->parentWidget());
    m_attachments->addDropTarget(m_input->viewport());
    m_attachments->setExtractor([this](const QString &path, int reserve, AttachmentTray::Reply done) {
        if (!m_client || !m_client->isReady()) { done(0, QJsonObject{{"detail", "the local service is not connected."}}); return; }
        m_client->post("/attachments/extract", QJsonObject{{"path", path}, {"max_tokens", reserve}},
                       [done](int status, const QJsonDocument &doc) { done(status, doc.object()); });
    });
    composer->addWidget(m_attachments->chips());
    composer->addWidget(m_input);
    auto *actions = new QHBoxLayout();
    m_chatActions = actions;
    actions->addWidget(m_attachments->button());
    // The switch itself lives in the Knowledge drawer ("Use in this conversation"); until the drawer
    // takes it, it stays hidden. Under the composer there is only an icon that flips it.
    m_ragCheck = new ToggleSwitch(QString(), this);
    m_ragCheck->setAccessibleName("Use in this conversation");
    m_ragCheck->setToolTip("Include matching passages from documents in your Knowledge workspace.");
    m_ragCheck->hide();
    // C2: an icon like the paperclip beside it, tinted with the accent while Knowledge is on.
    m_composerKnowledge = new Button(this);
    m_composerKnowledge->setObjectName("composerKnowledgeToggle");
    m_composerKnowledge->setFlat(true);
    m_composerKnowledge->setCursor(Qt::PointingHandCursor);
    m_composerKnowledge->setIconSize(QSize(18, 18));
    m_composerKnowledge->setProperty("conversationIcon", true);   // no text padding, so it keeps its square size
    m_composerKnowledge->setProperty("themeIcon", "database");
    m_composerKnowledge->setFixedSize(34, 34);
    actions->addWidget(m_composerKnowledge);
    // C2: Chat | Tool mode sit in the composer's own row (placeModeBar puts the switch here in Chat).
    m_chatModeSlot = new QWidget(this);
    m_chatModeSlot->setObjectName("chatModeSlot");
    auto *modeSlot = new QHBoxLayout(m_chatModeSlot);
    modeSlot->setContentsMargins(4, 0, 0, 0);
    actions->addWidget(m_chatModeSlot);
    connect(m_composerKnowledge, &QPushButton::clicked, m_ragCheck, &QCheckBox::toggle);
    connect(m_ragCheck, &QCheckBox::toggled, this, &ChatPanel::updateKnowledgeContext);
    updateKnowledgeContext();
    m_activity = new StudioCanvas(this);
    m_activity->setProperty("brandMark",true);
    m_activity->setProperty("activityIndicator",true);
    m_activity->setObjectName("chatActivity");
    m_activity->setFixedSize(32,32);
    m_activity->hide();
    actions->addWidget(m_activity);
    actions->addStretch();
    m_meter = new ContextMeter(this);
    m_headerLayout->insertWidget(m_headerLayout->indexOf(m_settingsToggle), m_meter->ring());
    // Stop takes Send's place while there is something to stop.
    m_stopButton = new Button(this);
    m_stopButton->setObjectName("chatStop");
    m_stopButton->setAccessibleName("Stop");
    m_stopButton->setToolTip("Stop");
    m_stopButton->setProperty("roundSend", true);
    m_stopButton->setProperty("themeIcon", "square-filled");
    m_stopButton->setProperty("themeIconTone", "primary");
    m_stopButton->setIcon(Theme::coloredIcon("square-filled", QColor(Theme::textPrimary()), 14));
    m_stopButton->setIconSize(QSize(14, 14));
    m_stopButton->setFixedSize(32, 32);
    m_stopButton->setEnabled(false);
    m_stopButton->hide();   // only shown while there is something to stop (see eventFilter)
    m_stopButton->installEventFilter(this);
    // C2: a quiet hint, then a round accent send button. Its accessible name says Send or Responding….
    auto *composerHint = new QLabel("Shift+Enter for a new line", this);
    composerHint->setObjectName("composerHint");
    actions->addWidget(composerHint);
    actions->addWidget(m_stopButton);
    m_sendButton = new Button(this);
    m_sendButton->setObjectName("primaryBtn");
    m_sendButton->setProperty("roundSend", true);
    m_sendButton->setFixedSize(32, 32);
    m_sendButton->setIconSize(QSize(16, 16));
    setSendState(false);
    actions->addWidget(m_sendButton);
    composer->addLayout(actions);
    placeModelPicker(0);
    placeModeBar(m_chatModeSlot);   // C2: the Chat | Tool switch lives in this row from the start
    conversation->addWidget(m_meter->banner());
    conversation->addWidget(composer->parentWidget());
    conversation->addWidget(m_meter->bar());
    m_chatFooter = new QWidget(column);
    auto *chatFooter = new QHBoxLayout(m_chatFooter);
    chatFooter->setContentsMargins(0, 0, 0, 0);
    m_chatFooter->hide();
    conversation->addWidget(m_chatFooter);
    // C4: no hint lines under the composer; the status line shows only problems (setStatus).
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName("statusLabel");
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setAlignment(Qt::AlignCenter);
    conversation->addWidget(m_statusLabel);
    connect(m_sendButton, &QPushButton::clicked, this, &ChatPanel::onSend);
    connect(m_stopButton, &QPushButton::clicked, this, &ChatPanel::onStop);
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(150);
    connect(m_saveTimer, &QTimer::timeout, this, &ChatPanel::flushSave);
    connect(m_input,&QPlainTextEdit::textChanged,this,&ChatPanel::updateActions);
    m_usageTimer = new QTimer(this);
    m_usageTimer->setSingleShot(true);
    m_usageTimer->setInterval(400);
    connect(m_usageTimer, &QTimer::timeout, this, &ChatPanel::refreshContextUsage);
    auto usageMayHaveChanged = [this]() { if (m_modelLoaded) m_usageTimer->start(); };
    connect(m_input, &QPlainTextEdit::textChanged, this, usageMayHaveChanged);
    connect(m_maxTokensSpin, qOverload<int>(&QSpinBox::valueChanged), this, usageMayHaveChanged);
    m_attachments->setReserve(m_maxTokensSpin->value());
    connect(m_maxTokensSpin, qOverload<int>(&QSpinBox::valueChanged), m_attachments, &AttachmentTray::setReserve);
    connect(m_attachments, &AttachmentTray::changed, this, [this, usageMayHaveChanged] {
        updateActions();
        usageMayHaveChanged();
    });
    connect(m_attachments, &AttachmentTray::warning, this, [this](const QString &text) {
        if (text.isEmpty()) {
            if (!m_attachWarning.isEmpty() && m_statusLabel->text() == m_attachWarning) setStatus("Ready.");
        } else {
            setStatus(text, "warn");
        }
        m_attachWarning = text;
    });
    connect(m_meter, &ContextMeter::newChatRequested, this, &ChatPanel::onClearChat);
    reloadContextSettings();
    updateActions();
    setStatus("Choose and load a model to get started.");
}

QString ChatPanel::displayModelName(const QJsonObject &model) {
    return ModelLabels::displayName(model);
}

int ChatPanel::modelRow(const QString &ref) const {
    if (ref.isEmpty()) return -1;
    if (const int row = m_modelPicker->findId(ref); row >= 0) return row;
    for (const auto &value : m_models) {
        const auto model = value.toObject();
        const QString path = model["path"].toString();
        const bool samePath = !path.isEmpty() && (ref == path || ref.startsWith(path + '/'));
        if (samePath || (!model["ref"].toString().isEmpty() && model["ref"].toString() == ref))
            if (const int row = m_modelPicker->findId(model["id"].toString()); row >= 0) return row;
    }
    return -1;
}

QString ChatPanel::modelLabel(const QString &ref) const {
    const int row = modelRow(ref);
    return row >= 0 ? m_modelPicker->itemText(row) : ModelLabels::nameFromRef(ref);
}

QString ChatPanel::selectedModelId() const {
    return m_modelPicker->selectedId().trimmed();   // a listed ID or a typed-in one
}

void ChatPanel::selectModelId(const QString &id) {
    const int idx = modelRow(id);
    if (idx >= 0) { m_pendingModel.clear(); m_modelPicker->setSelectedId(m_modelPicker->itemId(idx)); return; }
    if (id.isEmpty()) return;
    // Not listed yet (downloaded since the list was read, or reported as a path):
    // refresh once and select it then; only an unknown model shows its raw reference.
    if (m_client && m_client->isReady() && m_pendingModel != id) {
        m_pendingModel = id;
        refreshModels();
        return;
    }
    m_modelPicker->setSelectedId(id);
}

bool ChatPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_stopButton && event->type() == QEvent::EnabledChange) {
        const bool focused = m_stopButton->hasFocus();
        m_stopButton->setVisible(m_stopButton->isEnabled());
        m_sendButton->setVisible(!m_stopButton->isEnabled());
        if (focused) m_input->setFocus();
    }
    if (watched == m_input && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        auto *composer = m_input->parentWidget();
        composer->setProperty("focused",event->type() == QEvent::FocusIn);
        composer->style()->unpolish(composer);
        composer->style()->polish(composer);
        composer->update();
    }
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (Shortcuts::sends(key)) {
            if (!key->isAutoRepeat() && m_sendButton->isEnabled()) onSend();
            return true;
        }
    }
    return BasePanel::eventFilter(watched, event);
}

void ChatPanel::setAppState(AppState *state) {
    m_appState = state;
}

void ChatPanel::setModelPickerAnchor(QWidget *anchor) { m_modelPicker->setAnchor(anchor); }

void ChatPanel::openModelPicker() {
    if (!m_modelPicker->isEnabled()) return;
    m_modelPicker->showPopup();
}

void ChatPanel::setEngineName(const QString &engine) {
    static const QStringList engines{"", "vllm", "llamacpp", "torch", "ollama"};
    const int index = engines.indexOf(engine);
    if (index >= 0 && m_engineCombo->isEnabled()) m_engineCombo->setCurrentIndex(index);
}

void ChatPanel::setBackendClient(BackendClient *client) {
    m_client = client;
    applyEngineStatus({});
    setStatus(client && client->isReady()
                  ? "Backend connected. Loading model list…"
                  : "Backend not connected.");
    refreshModels();
    refreshEngineStatus();
}

void ChatPanel::refreshModels() {
    if (!m_client || !m_client->isReady()) return;
    m_client->get("/models", [panel = QPointer<ChatPanel>(this)](int status, const QJsonDocument &doc) {
        if (!panel || status != 200) return;
        auto *picker = panel->m_modelPicker;
        const QJsonArray models = doc.array();
        const QString pending = std::exchange(panel->m_pendingModel, QString());
        const QString prev = pending.isEmpty() ? panel->selectedModelId() : pending;
        panel->m_models = models;
        // Show readable names ("Qwen3-0.6B") and keep the full ID; a repeated name gets its
        // publisher ("Smol-GGUF · bartowski"), the full ID is the row's tooltip.
        QList<QPair<QString, QString>> rows;
        for (const auto &entry : ModelLabels::entries(models)) rows.append({entry.label, entry.model["id"].toString()});
        picker->setModels(rows);
        const int row = panel->modelRow(prev);
        picker->setSelectedId(row >= 0 ? picker->itemId(row) : prev);
        panel->updateActions();   // the closed picker names the loaded model, which the new list may now know
    });
}

void ChatPanel::refreshEngineStatus() {
    requestEngineStatus();
}

void ChatPanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    refreshTitle();
}

void ChatPanel::requestEngineStatus(const QString &error) {
    if (m_modelOperation != ModelOperation::Idle) return;
    const quint64 request = ++m_engineStatusRequest;
    if (!m_client || !m_client->isReady()) {
        applyEngineStatus({});
        setStatus("Backend not connected.");
        return;
    }
    m_client->get("/inference/status", [panel = QPointer<ChatPanel>(this), request, error](int status, const QJsonDocument &doc) {
        if (!panel || request != panel->m_engineStatusRequest) return;
        panel->applyEngineStatus(status == 200 ? doc.object() : QJsonObject{});
        if (!error.isEmpty()) panel->setStatus(error, "error");
        else if (status != 200) panel->setStatus("Inference status unavailable.");
        else if (panel->m_modelLoaded) panel->setStatus("Engine ready.");
        else panel->setStatus("No inference engine loaded. Load a model to begin.");
    });
}

void ChatPanel::applyEngineStatus(const QJsonObject &status) {
    const auto engine = status["engine"].toObject();
    m_modelLoaded = !engine.isEmpty();
    m_loadedEngine = engine["name"].toString();
    m_activeAdapterId = m_modelLoaded ? status["active_adapter_id"].toString() : QString();
    m_activeAdapterName = m_modelLoaded ? status["active_adapter"].toString() : QString();
    m_enginePill->setText("engine: " + (m_modelLoaded ? engine["description"].toString() : QStringLiteral("none")));
    const auto loadedModel = m_modelLoaded ? status["loaded_model"].toString() : QString();
    if (!loadedModel.isEmpty() && loadedModel != m_loadedRef) selectModelId(loadedModel);
    m_loadedRef = loadedModel;
    // The engine reports a resolved cache path; the pill names the model and keeps the path as a tooltip.
    m_modelPill->setText("model: " + (loadedModel.isEmpty() ? QStringLiteral("—") : modelLabel(loadedModel)));
    m_modelPill->setToolTip(loadedModel);
    const QString adapter = status["active_adapter"].toString();
    if (m_appState) {
        static const QHash<QString, QString> engineNames{{"llamacpp", "llama.cpp"}, {"vllm", "vLLM"},
                                                        {"torch", "torch"}, {"ollama", "Ollama"}};
        const QString engineId = engine["name"].toString();
        if (m_modelLoaded)
            m_appState->modelLoaded({modelLabel(loadedModel), engineNames.value(engineId, engineId), adapter,
                                     qint64(status["memory_bytes"].toDouble(-1))});
        else if (m_appState->model() != AppState::Model::Failed)
            m_appState->modelUnloaded();   // a failed load keeps its reason until the next load or unload
    }
    m_adapterPill->setText("adapter: " + adapter);
    m_adapterPill->setVisible(m_modelLoaded && !adapter.isEmpty());
    m_chatAdapter->setText(adapter.isEmpty() ? QString{} : "Active adapter · " + adapter);
    m_adapterChip->setText(m_modelLoaded && !adapter.isEmpty() ? adapter : QStringLiteral("No adapter"));
    if (m_toolMode) m_toolMode->modelChanged(false);
    refreshContextUsage();
    updateActions();
}

QString ChatPanel::currentEngineName() const {
    switch (m_engineCombo->currentIndex()) {
        case 1: return "vllm";
        case 2: return "llamacpp";
        case 3: return "torch";
        case 4: return "ollama";
        default: return QString();
    }
}

void ChatPanel::onLoadModel() {
    loadModelRef(selectedModelId());
}

void ChatPanel::loadModelRef(const QString &modelRef) {
    if (isBusy() || (m_toolMode && m_toolMode->hasActiveTask())) return;
    if (!m_client || !m_client->isReady()) {
        setStatus("Backend not connected.", "error");
        return;
    }
    if (modelRef.isEmpty() || modelRef.startsWith("(")) {
        setStatus("Enter or select a model id.", "error");
        return;
    }
    // An engine chosen for another model does not follow to this one.
    const bool sameModel = m_engineModel == modelRef || (modelRow(modelRef) >= 0 && modelRow(m_engineModel) == modelRow(modelRef));
    if (!m_engineFresh && !sameModel) m_engineCombo->setCurrentIndex(0);
    m_engineFresh = false;
    m_engineModel = modelRef;
    loadWith(modelRef, currentEngineName());
}

void ChatPanel::loadWith(const QString &modelRef, const QString &engine) {
    QJsonObject body{{"model", modelRef}};
    if (!engine.isEmpty()) body["engine"] = engine;

    ++m_engineStatusRequest;
    m_loadingRef = modelRef;
    m_modelOperation = ModelOperation::Loading;
    if (m_toolMode) m_toolMode->modelChanged(true);
    updateActions();
    setStatus("Loading model… First use may download model files.");
    if (m_appState) m_appState->modelLoading(modelLabel(modelRef));

    m_client->post("/inference/load", body, [panel = QPointer<ChatPanel>(this), requested = body["model"].toString()](int status, const QJsonDocument &doc) {
        if (!panel) return;
        panel->m_modelOperation = ModelOperation::Idle;
        if (status == 200) {
            const auto model = doc.object();
            panel->applyEngineStatus(model);
            // The toast confirms the load; the line under the composer stays clear instead of showing a cache path.
            panel->setStatus({});
            emit panel->modelLoaded(panel->modelLabel(requested.isEmpty() ? model["loaded_model"].toString() : requested));
            if (panel->m_chatContents->currentIndex() == 0) panel->m_input->setFocus();
        } else {
            panel->updateActions();
            const auto detail = doc.object()["detail"].toString(QString("HTTP %1").arg(status));
            const auto error = "Load failed: " + detail;
            if (panel->m_appState) panel->m_appState->modelFailed(panel->modelLabel(requested), detail);
            panel->setStatus(error, "error");
            panel->requestEngineStatus(error);
        }
    });
}

void ChatPanel::openAdapterMenu(QWidget *anchor) {
    const QPointer<QWidget> at(anchor ? anchor : m_adapterChip);
    if (!m_client || !m_client->isReady()) { showAdapterMenu(at, {}); return; }
    m_client->get("/adapters", [panel = QPointer<ChatPanel>(this), at](int status, const QJsonDocument &doc) {
        if (!panel || !at) return;
        if (status != 200) { panel->setStatus(QString("Could not read the adapters (HTTP %1).").arg(status), "error"); return; }
        panel->showAdapterMenu(at, doc.array());
    });
}

void ChatPanel::showAdapterMenu(QWidget *anchor, const QJsonArray &adapters) {
    if (m_adapterMenu) m_adapterMenu->close();
    auto *menu = new QMenu(this);
    m_adapterMenu = menu;
    menu->setObjectName("chatAdapterMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setToolTipsVisible(true);
    const bool idle = !isBusy() && !(m_toolMode && m_toolMode->hasActiveTask()) && m_client && m_client->isReady();
    auto *none = menu->addAction("No adapter", this, &ChatPanel::clearAdapter);
    none->setCheckable(true);
    none->setChecked(m_activeAdapterId.isEmpty());
    none->setEnabled(idle);
    menu->addSeparator();
    int listed = 0;
    for (const auto &value : adapters) {
        const auto adapter = value.toObject();
        if (adapter["status"].toString() != "ready" || adapter["missing"].toBool()) continue;
        const QString id = adapter["id"].toString(), name = adapter["name"].toString(id), base = adapter["base_model"].toString();
        // "support-tone · Qwen3-0.6B": the model it was made for, which decides where it can be used.
        QString text = menu->fontMetrics().elidedText(name, Qt::ElideMiddle, 260);
        if (!base.isEmpty()) text += " · " + menu->fontMetrics().elidedText(modelLabel(base), Qt::ElideMiddle, 200);
        auto *action = menu->addAction(text.replace('&', "&&"), this, [this, id, name] {
            if (id != m_activeAdapterId) useAdapter(id, name);
        });
        action->setCheckable(true);
        action->setChecked(id == m_activeAdapterId);
        action->setData(id);
        action->setToolTip(base.isEmpty() ? name : name + "\nMade for " + base);
        action->setEnabled(idle);
        ++listed;
    }
    if (!listed) menu->addAction("No adapters yet")->setEnabled(false);
    menu->addSeparator();
    menu->addAction("Manage adapters…", this, &ChatPanel::adaptersRequested);
    // Under the chip, right edges in line: the chip sits near the window's right side.
    menu->popup(anchor->mapToGlobal(QPoint(anchor->width() - menu->sizeHint().width(), anchor->height() + 4)));
}

void ChatPanel::clearAdapter() {
    if (m_activeAdapterId.isEmpty() || !m_modelLoaded || isBusy() || (m_toolMode && m_toolMode->hasActiveTask()) ||
        !m_client || !m_client->isReady()) return;
    loadWith(m_loadedRef, m_loadedEngine);
}

void ChatPanel::useAdapter(const QString &adapterId, const QString &name) {
    // The model being talked to comes first: its own adapters load on it without a question.
    AdapterDialogs::Loaded loaded;
    if (const int row = m_modelLoaded ? modelRow(m_loadedRef) : -1; row >= 0) {
        loaded.id = m_modelPicker->itemId(row);
        loaded.gguf = m_loadedEngine == "llamacpp";
        for (const auto &value : m_models)
            if (value.toObject()["id"].toString() == loaded.id) loaded.repo = value.toObject()["ref"].toString();
    }
    tryAdapter(adapterId, name, loaded);
}

void ChatPanel::tryAdapter(const QString &adapterId, const QString &name) { tryAdapter(adapterId, name, {}); }

void ChatPanel::tryAdapter(const QString &adapterId, const QString &name, const AdapterDialogs::Loaded &loaded) {
    if (isBusy() || (m_toolMode && m_toolMode->hasActiveTask()) || adapterId.isEmpty()) return;
    if (!m_client || !m_client->isReady()) {
        setStatus("Backend not connected.", "error");
        return;
    }
    AdapterDialogs::chooseModel(this, m_client, adapterId,
                                [this, adapterId, name](const QString &model) { loadAdapter(adapterId, name, model); },
                                [this](const QString &repo) { emit findModelRequested(repo); }, loaded);
}

void ChatPanel::loadAdapter(const QString &adapterId, const QString &name, const QString &model) {
    // Something else may have started while the question was open.
    if (isBusy() || (m_toolMode && m_toolMode->hasActiveTask()) || !m_client || !m_client->isReady()) return;
    ++m_engineStatusRequest;
    m_loadingRef = name;   // the picker reads "Loading <adapter>…"
    m_modelOperation = ModelOperation::Loading;
    if (m_toolMode) m_toolMode->modelChanged(true);
    updateActions();
    setStatus(model.isEmpty() || model == "original" ? "Loading the base model with the " + name + " adapter…"
                                                     : "Preparing the " + name + " adapter and loading the model…");
    if (m_appState) m_appState->modelLoading(name);
    QJsonObject body{{"adapter_id", adapterId}};
    if (!model.isEmpty()) body["model"] = model;
    m_client->post("/inference/adapter", body,
                   [panel = QPointer<ChatPanel>(this), name](int status, const QJsonDocument &doc) {
        if (!panel) return;
        panel->m_modelOperation = ModelOperation::Idle;
        if (status == 200) {
            panel->applyEngineStatus(doc.object());
            panel->setStatus({});
            emit panel->modelLoaded(name + " adapter");
            if (panel->m_chatContents->currentIndex() == 0) panel->m_input->setFocus();
        } else {
            panel->updateActions();
            const auto detail = doc.object()["detail"].toString(QString("HTTP %1").arg(status));
            const auto error = "Adapter failed to load: " + detail;
            if (panel->m_appState) panel->m_appState->modelFailed(name, detail);
            panel->setStatus(error, "error");
            panel->requestEngineStatus(error);
        }
    });
}

void ChatPanel::onUnloadModel() {
    if ((m_toolMode && m_toolMode->hasActiveTask()) || isBusy() || !m_modelLoaded || !m_client || !m_client->isReady()) return;

    ++m_engineStatusRequest;
    m_modelOperation = ModelOperation::Unloading;
    if (m_toolMode) m_toolMode->modelChanged(true);
    updateActions();
    setStatus("Unloading model…");

    m_client->post("/inference/unload", {}, [panel = QPointer<ChatPanel>(this)](int status, const QJsonDocument &doc) {
        if (!panel) return;
        panel->m_modelOperation = ModelOperation::Idle;
        if (status == 200) {
            panel->applyEngineStatus({});
            panel->setStatus("Model unloaded. Load a model to continue.");
        } else {
            panel->updateActions();
            const auto error = "Unload failed: " + doc.object()["detail"].toString(QString("HTTP %1").arg(status));
            panel->setStatus(error, "error");
            panel->requestEngineStatus(error);
        }
    });
}

void ChatPanel::ensureTrailingStretch() {
    for (int i = 0; i < m_chatLayout->count(); ++i) {
        if (m_chatLayout->itemAt(i)->spacerItem()) {
            delete m_chatLayout->takeAt(i);
            --i;
        }
    }
    m_chatLayout->addStretch(1);
}

void ChatPanel::onSend() {
    if (m_modelOperation != ModelOperation::Idle || m_preparing) return;
    const QString text = m_input->toPlainText().trimmed();
    if ((text.isEmpty() && m_attachments->isEmpty()) || m_streaming) return;
    if (m_attachments->busy()) {
        setStatus("Still reading the attached files…", "warn");
        return;
    }
    if (anyEditing()) {
        setStatus("Finish or cancel your edit first.", "warn");
        return;
    }
    beginSend(PendingSend{PendingSend::NewMessage, ChatTree::kRoot, text, Attachments::toJsonArray(m_attachments->attachments())});
}

bool ChatPanel::beginSend(const PendingSend &send) {
    if (m_modelOperation != ModelOperation::Idle || m_preparing || m_streaming) return false;
    if (!m_client || !m_client->isReady()) {
        setStatus("Backend not connected.", "error");
        return false;
    }
    if (!m_modelLoaded) {
        setStatus("Load a model to continue.", "warn");
        return false;
    }
    m_activeSend = send;
    // Only a conversation longer than what compaction keeps verbatim can be compacted.
    const int prefix = prefixCount(send);
    const int uncompacted = prefix - m_tree.compaction(prefix).covered + (send.kind == PendingSend::Retry ? 0 : 1);
    if (m_autoCompactPercent > 0 && m_modelLoaded && uncompacted > kKeepRecent)
        measureThenSend(send);
    else
        startSend(send);
    return true;
}

MessageRow *ChatPanel::makeRow(ChatBubble::Role role, ChatTree::NodeId node, const QString &text) {
    auto *row = new MessageRow(role, node, text, m_chatHost);
    connect(row, &MessageRow::versionStep, this, &ChatPanel::onVersionStep);
    connect(row, &MessageRow::retryClicked, this, &ChatPanel::onRetry);
    connect(row, &MessageRow::editRequested, this, &ChatPanel::onEditRequested);
    connect(row, &MessageRow::editSaved, this, &ChatPanel::onEditSaved);
    connect(row, &MessageRow::editCancelled, this, [this]() { updateActions(); });
    if (role == ChatBubble::User) row->setAttachments(Attachments::fromJsonArray(m_tree.attachments(node)));
    addCitations(row, m_tree.citations(node));
    row->setReplyMeta(replyMetaText(m_tree.author(node)));
    return row;
}

MessageRow *ChatPanel::rowForNode(ChatTree::NodeId node) const {
    if (!m_chatHost) return nullptr;
    for (MessageRow *row : m_chatHost->findChildren<MessageRow *>())
        if (row->node() == node) return row;
    return nullptr;
}

bool ChatPanel::anyEditing() const {
    if (!m_chatHost) return false;
    for (MessageRow *row : m_chatHost->findChildren<MessageRow *>())
        if (row->isEditing()) return true;
    return false;
}

void ChatPanel::refreshRows() {
    if (!m_chatHost) return;
    const bool busy = m_streaming || m_preparing || m_modelOperation != ModelOperation::Idle;
    const bool editing = anyEditing();
    const ChatTree::NodeId last = m_tree.lastOnPath();
    const bool canRetry = !busy && !editing && last != ChatTree::kRoot && m_tree.role(last) == "assistant";
    for (MessageRow *row : m_chatHost->findChildren<MessageRow *>()) {
        row->setActionsEnabled(!busy);
        row->setSwitcherEnabled(!busy && !editing);   // a redraw would destroy an open editor
        row->setRetryAvailable(canRetry && row->node() == last);
        row->setResendable(row->node() == last && m_tree.role(last) == "user");
        if (row->node() != ChatTree::kRoot) row->setVersion(m_tree.versionIndex(row->node()), m_tree.versionCount(row->node()));
    }
}

void ChatPanel::onVersionStep(ChatTree::NodeId node, int delta) {
    if (m_streaming || m_preparing || m_modelOperation != ModelOperation::Idle || anyEditing()) return;
    const QList<ChatTree::NodeId> versions = m_tree.versionsOf(node);
    const int target = m_tree.versionIndex(node) + delta;
    if (target < 0 || target >= versions.size()) return;
    m_tree.activate(versions.at(target));
    markDirty();
    // Keep the reader where they were rather than jumping to the bottom.
    QScrollBar *bar = m_chatScroll->verticalScrollBar();
    const int position = bar->value();
    renderTranscript();
    QTimer::singleShot(0, this, [bar, position]() { bar->setValue(qMin(position, bar->maximum())); });
    refreshContextUsage();
}

void ChatPanel::onEditRequested(ChatTree::NodeId node) {
    if (m_streaming || m_preparing || m_modelOperation != ModelOperation::Idle) return;
    for (MessageRow *row : m_chatHost->findChildren<MessageRow *>())
        if (row->isEditing() && row->node() != node) row->cancelEdit();
    if (MessageRow *row = rowForNode(node)) row->beginEdit(row->bubble()->text());
    updateActions();
}

void ChatPanel::onEditSaved(ChatTree::NodeId node, const QString &text) {
    // The editor has already closed. If the send cannot start, give the text back.
    // Saving a message that never got a reply, unchanged, sends it again rather than adding a second copy.
    const bool resend = node == m_tree.lastOnPath() && m_tree.role(node) == "user" && text == m_tree.content(node);
    if (!beginSend(PendingSend{resend ? PendingSend::Retry : PendingSend::Edit, node, text, m_tree.attachments(node)})) {
        if (MessageRow *row = rowForNode(node)) row->beginEdit(text);
    }
    updateActions();
}

int ChatPanel::prefixCount(const PendingSend &send) const {
    if (send.kind == PendingSend::NewMessage) return m_tree.activePath().size();
    // A retry anchored on a user message (one that never got a reply) keeps that message in the prefix.
    return m_tree.pathIndexOf(send.anchor) + (send.kind == PendingSend::Retry && m_tree.role(send.anchor) == "user" ? 1 : 0);
}

bool ChatPanel::commitReply() {
    const bool retry = m_streamKind == PendingSend::Retry;
    const QStringList notes = m_pendingNotes;   // a retry's compaction dividers wait here until its reply exists
    m_pendingNotes.clear();
    m_pathLimit = -1;
    const std::optional<ChatTree::Compaction> retryCompaction = m_retryCompaction;
    m_retryCompaction.reset();
    const QPointer<MessageRow> row = m_streamRow;
    m_streamRow = nullptr;
    if (m_pendingResponse.isEmpty()) {
        if (retry) renderTranscript();   // nothing came back: put the previous reply back on screen
        return false;
    }
    const ChatTree::NodeId reply = m_tree.addChild(m_replyParent, "assistant", m_pendingResponse);
    if (retry) {
        for (const QString &note : notes) m_tree.addNote(reply, note);
        if (retryCompaction) m_tree.setCompaction(reply, *retryCompaction);
    }
    m_tree.setCitations(reply, m_pendingSources);
    m_streamAuthor.speed = replySpeed(m_streamPieces, m_streamClock.isValid() ? m_streamClock.elapsed() / 1000.0 : 0);
    m_tree.setAuthor(reply, m_streamAuthor);
    if (row) {
        row->setNode(reply);
        row->setReplyMeta(replyMetaText(m_streamAuthor));
        addCitations(row, m_pendingSources);
    }
    markDirty();
    return true;
}

void ChatPanel::onRetry(ChatTree::NodeId reply) {
    if (m_streaming || m_preparing || m_modelOperation != ModelOperation::Idle || anyEditing()) return;
    if (reply == ChatTree::kRoot || reply != m_tree.lastOnPath() || m_tree.role(reply) != "assistant") return;
    beginSend(PendingSend{PendingSend::Retry, reply, m_tree.content(m_tree.parentOf(reply)), {}});   // the tree already holds its attachments
}

void ChatPanel::measureThenSend(const PendingSend &send) {
    m_preparing = true;
    updateActions();
    m_stopButton->setEnabled(true);
    QJsonArray messages = effectiveMessages(prefixCount(send));
    if (send.kind != PendingSend::Retry)
        messages.append(QJsonObject{{"role", "user"}, {"content", Attachments::compose(send.attachments, send.text)}});
    QJsonObject body;
    body["messages"] = messages;
    body["max_tokens"] = m_maxTokensSpin->value();
    const quint64 requestId = ++m_prepareRequest;
    m_prepareReply = m_client->post("/inference/context-usage", body, [this, panel = QPointer<ChatPanel>(this), requestId, send](int status, const QJsonDocument &doc) {
        if (!panel || requestId != m_prepareRequest) return;
        bool compact = false;
        if (status == 200) {
            const QJsonObject usage = doc.object();
            const int limit = usage["limit"].toInt();
            // Compaction cannot help when the reply reserve alone is already at the threshold.
            compact = limit > 0 &&
                      ContextMeterLogic::shouldCompact(usage["fill"].toDouble(), m_autoCompactPercent) &&
                      double(usage["reserved"].toInt()) / limit < m_autoCompactPercent / 100.0;
        }
        if (compact) {
            compactThenSend(send);
        } else {
            m_preparing = false;
            m_stopButton->setEnabled(false);
            updateActions();
            startSend(send);
        }
    });
}

void ChatPanel::compactThenSend(const PendingSend &send) {
    setStatus("Compacting…");
    const int prefix = prefixCount(send);
    const ChatTree::Compaction base = m_tree.compaction(prefix);
    const QList<QJsonObject> path = m_tree.messages(prefix);
    QJsonArray posted;
    for (int i = base.covered; i < path.size(); ++i) posted.append(path.at(i));
    if (send.kind != PendingSend::Retry)
        posted.append(QJsonObject{{"role", "user"}, {"content", Attachments::compose(send.attachments, send.text)}});
    QJsonObject body;
    body["messages"] = posted;
    body["previous_summary"] = base.summary;
    body["max_tokens"] = m_maxTokensSpin->value();
    body["target_fill"] = m_autoCompactPercent / 100.0;
    body["keep_recent"] = kKeepRecent;
    const quint64 requestId = m_prepareRequest;
    m_prepareReply = m_client->post("/inference/compact", body, [this, panel = QPointer<ChatPanel>(this), requestId, send, base](int status, const QJsonDocument &doc) {
        if (!panel || requestId != m_prepareRequest) return;
        m_preparing = false;
        m_stopButton->setEnabled(false);
        updateActions();
        if (status == 200) {
            const QJsonObject result = doc.object();
            const int covered = result["covered"].toInt();
            if (covered > 0) {
                const bool summarized = result["method"].toString() == "summary";
                ChatTree::Compaction next = base;
                next.covered += covered;
                if (summarized) next.summary = result["summary"].toString();
                m_pendingCompaction = next;
                const QString note = summarized ? "Context compacted — earlier messages were summarized"
                                                : "Context compacted — earlier messages were dropped to make room";
                m_pendingNotes.append(note);
            }
        } else {
            m_pendingNotes.append("Could not compact earlier messages; sent as is.");
        }
        startSend(send);
    });
}

void ChatPanel::cancelPreparing() {
    ++m_prepareRequest;
    // Abort only the request being awaited (the backend cancels a compaction when its
    // connection closes); other panels' requests share this client and must go on.
    if (m_prepareReply) m_prepareReply->abort();
    m_preparing = false;
    m_stopButton->setEnabled(false);
    if (m_activeSend.kind == PendingSend::Edit) {   // give the typed edit back
        if (MessageRow *row = rowForNode(m_activeSend.anchor)) row->beginEdit(m_activeSend.text);
    }
    m_activeSend = PendingSend();
    updateActions();
    setStatus("Compaction stopped.");
}

void ChatPanel::addContextDivider(const QString &text) {
    auto *divider = new QLabel(text, m_chatHost);
    divider->setObjectName("contextDivider");
    divider->setAlignment(Qt::AlignCenter);
    divider->setWordWrap(true);
    m_chatLayout->addWidget(divider);
    ensureTrailingStretch();
}

void ChatPanel::renderTranscript(int pathCount, const QStringList &trailingNotes, bool keepRows) {
    // With keepRows, messages already on screen stay as they are (a new one is only added under them).
    QHash<ChatTree::NodeId, MessageRow *> kept;
    // Remove everything but the welcome panel. Detach first so findChildren() never sees stale widgets.
    while (QLayoutItem *item = m_chatLayout->takeAt(0)) {
        if (auto *row = qobject_cast<MessageRow *>(item->widget()); keepRows && row && row->node() != ChatTree::kRoot && row->bubble()->settled()) {
            kept.insert(row->node(), row);
        } else if (QWidget *w = item->widget(); w && w != m_welcome) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    if (pathCount < 0) pathCount = m_pathLimit;
    const QList<ChatTree::NodeId> path = m_tree.activePath();
    const int count = pathCount < 0 ? path.size() : qMin(pathCount, int(path.size()));
    if (count == 0 && trailingNotes.isEmpty()) {
        m_welcome->show();
        m_chatLayout->addWidget(m_welcome, 1);
    } else {
        m_welcome->hide();
    }
    for (int i = 0; i < count; ++i) {
        const ChatTree::NodeId id = path.at(i);
        for (const QString &note : m_tree.notes(id)) addContextDivider(note);
        const auto role = m_tree.role(id) == "user" ? ChatBubble::User : ChatBubble::Assistant;
        MessageRow *row = kept.take(id);
        m_chatLayout->addWidget(row ? row : makeRow(role, id, m_tree.content(id)));
    }
    for (MessageRow *row : std::as_const(kept)) {
        row->hide();
        row->setParent(nullptr);
        row->deleteLater();
    }
    for (const QString &note : trailingNotes) addContextDivider(note);
    ensureTrailingStretch();
    refreshRows();
}

void ChatPanel::redrawForTest() { renderTranscript(); }

void ChatPanel::startSend(const PendingSend &send) {
    const QString text = send.text;
    m_activeSend = PendingSend();
    m_followOutput = true;
    if (send.kind == PendingSend::NewMessage) {   // an edit leaves the composer's draft alone
        m_input->clear();
        m_attachments->clear();
    }

    // Add the user message to the conversation (an edit becomes a new version of the message it
    // replaces), with the compaction and dividers that led to it.
    m_streamKind = send.kind;
    if (send.kind == PendingSend::Retry) {
        // No new user message: the reply is made for the existing one. Only the messages up to it
        // count until the new reply exists, and the old reply is not drawn while it streams.
        const bool onUserMessage = m_tree.role(send.anchor) == "user";
        m_streamHadReply = !onUserMessage;
        m_replyParent = onUserMessage ? send.anchor : m_tree.parentOf(send.anchor);
        m_pathLimit = prefixCount(send);
        m_retryCompaction = m_pendingCompaction;   // stored on the new reply once it has text
        m_pendingCompaction.reset();
        renderTranscript(m_pathLimit, m_pendingNotes);   // the dividers join the tree with the new reply
    } else {
        const ChatTree::NodeId parent = send.kind == PendingSend::Edit ? m_tree.parentOf(send.anchor) : m_tree.lastOnPath();
        m_replyParent = m_tree.addChild(parent, "user", text);
        m_tree.setAttachments(m_replyParent, send.attachments);
        if (m_pendingCompaction) m_tree.setCompaction(m_replyParent, *m_pendingCompaction);
        for (const QString &note : m_pendingNotes) m_tree.addNote(m_replyParent, note);
        m_pendingCompaction.reset();
        m_pendingNotes.clear();
        markDirty();
        // Draw the conversation, then an empty reply row that is streamed into below.
        renderTranscript(-1, {}, send.kind == PendingSend::NewMessage);
    }
    m_streamRow = makeRow(ChatBubble::Assistant, ChatTree::kRoot, QString());
    m_chatLayout->addWidget(m_streamRow);
    m_streamBubble = m_streamRow->bubble();
    connect(m_streamBubble, &ChatBubble::grew, this, &ChatPanel::followReply);
    m_streamBubble->setStreaming(true);   // the dot shows until the first word
    ensureTrailingStretch();
    followReply();

    m_pendingResponse.clear();
    m_pendingSources = {};
    m_streamFailed = false;
    m_streamAuthor = m_modelLoaded ? ChatTree::Author{modelLabel(m_loadedRef), m_activeAdapterName, 0} : ChatTree::Author{};
    const quint64 requestId = ++m_requestId;
    m_streaming = true;
    updateActions();
    m_activity->setActivity(StudioCanvas::Chat);
    m_activity->setMotionEnabled(!QSettings().value("appearance/studio3ReducedMotion",false).toBool());
    m_activity->show();
    setSendState(true);
    m_streamPieces = 0;
    m_streamClock.invalidate();
    m_sendButton->setEnabled(false);
    m_stopButton->setEnabled(true);

    QJsonObject body;
    body["messages"] = effectiveMessages();
    body["max_tokens"] = m_maxTokensSpin->value();
    const int responseTokens = m_maxTokensSpin->value();
    body["temperature"] = m_tempSpin->value();
    body["stream"] = true;
    QJsonObject knowledge{{"enabled", m_ragCheck->isChecked()}};
    if (m_knowledge && m_knowledge->documentScope().isArray())
        knowledge["document_ids"] = m_knowledge->documentScope();
    body["rag"] = knowledge;

    setStatus("Generating…");
    m_client->streamPost(
        "/inference/chat",
        body,
        // onEvent
        [this, requestId, responseTokens](const QJsonObject &event) {
            if (requestId != m_requestId) return;
            if (event.contains("error")) {
                m_streamFailed = true;
                setStatus("Generation error: " + event.value("error").toString(), "error");
                updateStreamingBubble(m_pendingResponse, false);
                return;
            }
            if (event["sources"].isArray()) m_pendingSources = event["sources"].toArray();
            const QString delta = event.value("delta").toString();
            if (!delta.isEmpty()) {
                // C6: the reply's speed, measured from its first streamed piece (each is about a token).
                if (m_streamPieces++ == 0) m_streamClock.start();
                m_pendingResponse += delta;
                updateStreamingBubble(m_pendingResponse, true);
            }
            if (event.value("done").toBool()) {
                updateStreamingBubble(m_pendingResponse, false);
                const auto reply = Reasoning::parse(m_pendingResponse);
                const bool committed = commitReply();
                const bool retryFailed = !committed && m_streamKind == PendingSend::Retry;
                m_streamBubble = nullptr;
                m_streaming = false;
                m_activity->hide();
                setSendState(false);
                updateActions();
                m_stopButton->setEnabled(false);
                if (retryFailed) setStatus(m_streamHadReply ? "Retry failed; kept the previous reply." : "No reply received.", "warn");
                else if (event["finish_reason"].toString() == "length")
                    setStatus(QString(reply.answer.trimmed().isEmpty() && (reply.open || reply.hasThinking)
                                  ? "The model ran out of room while thinking, before it answered. Raise Response tokens (now %1) "
                                    "in Model settings, then retry."
                                  : "The reply stopped at its length limit. Raise Response tokens (now %1) in Model settings "
                                    "for longer replies.").arg(responseTokens), "warn");
                else setStatus("Ready.");
                refreshContextUsage();
            }
        },
        // onDone
        [this, requestId](int statusCode) {
            if (requestId != m_requestId) return;
            if (!m_streamFailed && statusCode != 200) {
                const QString err = m_pendingResponse.isEmpty()
                                       ? QString("HTTP %1").arg(statusCode)
                                       : m_pendingResponse;
                setStatus("Generation error: " + err, "error");
            } else if (!m_streamFailed && m_streaming) {
                setStatus("Generation ended unexpectedly. Check the backend and retry.", "error");
            }
            // If not already finalized by done event
            if (m_streaming) {
                updateStreamingBubble(m_pendingResponse, false);
                commitReply();
                m_streamBubble = nullptr;
                m_streaming = false;
                m_activity->hide();
                setSendState(false);
                updateActions();
                m_stopButton->setEnabled(false);
                refreshContextUsage();
            }
        });
}

void ChatPanel::onStop() {
    if (m_preparing) {
        cancelPreparing();
        return;
    }
    if (!m_streaming || !m_client) return;
    ++m_requestId;
    m_client->abortStream();
    updateStreamingBubble(m_pendingResponse, false);
    if (m_streamBubble) m_streamBubble->showAll();
    commitReply();   // keeps any text so far; for a retry with none, puts the previous reply back
    m_streamBubble = nullptr;
    m_streaming = false;
    m_activity->hide();
    setSendState(false);
    updateActions();
    m_stopButton->setEnabled(false);
    setStatus("Generation stopped.");
    refreshContextUsage();
}

void ChatPanel::stopActivity() {
    if (m_preparing) cancelPreparing();
    if (m_streaming) onStop();
}

QString ChatPanel::chosenModelLabel() const {
    const QString id = selectedModelId();
    return id.isEmpty() ? QString() : modelLabel(id);
}

bool ChatPanel::startChatWith(const QString &text, bool toolMode) {
    if (isBusy()) return false;
    if (toolMode && m_toolMode) {
        if (m_toolMode->hasActiveTask()) return false;
        showMode(1);
        if (auto *task = m_toolMode->findChild<QPlainTextEdit *>("toolTaskInput")) {
            task->setPlainText(text);
            task->moveCursor(QTextCursor::End);
            task->setFocus();
        }
        return true;
    }
    onClearChat();
    m_input->setPlainText(text);
    if (m_modelLoaded) onSend();
    return true;
}

void ChatPanel::onClearChat() {
    showOrdinaryChat();
    // "New chat": the chat on screen stays saved, a blank one takes its place.
    stopActivity();
    flushSave();
    m_chatId.clear();
    resetConversation();
    restoreKnowledge();
    setStatus("New conversation.");
    refreshContextUsage();
    refreshTitle();
    emit currentChatChanged(QString());
}

void ChatPanel::resetConversation(bool showBlank) {
    m_tree.clear();
    m_replyParent = ChatTree::kRoot;
    m_pathLimit = -1;
    m_retryCompaction.reset();
    m_streamKind = PendingSend::NewMessage;
    m_streamRow = nullptr;
    m_pendingCompaction.reset();
    m_pendingNotes.clear();
    m_activeSend = PendingSend();
    // Tear down streaming state.
    m_streaming = false;
    m_activity->hide();
    setSendState(false);
    m_streamBubble = nullptr;
    m_pendingResponse.clear();
    m_pendingSources = {};
    // Remove every bubble and show the welcome panel.
    while (QLayoutItem *item = m_chatLayout->takeAt(0)) {
        if (QWidget *w = item->widget(); w && w != m_welcome) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    m_welcome->show();
    m_chatLayout->addWidget(m_welcome, 1);
    m_chatLayout->invalidate();
    m_chatHost->updateGeometry();
    if (showBlank) showBlankChat();   // opening a saved chat does not use up a greeting nobody sees
    updateActions();
    m_stopButton->setEnabled(false);
}

QVBoxLayout *ChatPanel::addDrawer(const QString &title, const QString &name, QPushButton *toggle) {
    auto *drawer = new QFrame(this);
    drawer->setObjectName(name);
    drawer->setProperty("conversationDrawer", true);
    drawer->setProperty("leftDivider", true);   // K1: a full-height divider on its left
    auto *outer = new QVBoxLayout(drawer);
    // The top margin and spacing match the chat column's, so the pane's title sits in line with the chat's title
    // and the two dividers read as one.
    outer->setContentsMargins(0, 18, 0, 18);
    outer->setSpacing(8);
    // The header row is as tall as the chat's, so the two titles line up (K1).
    auto *headerRow = new QWidget(drawer);
    headerRow->setFixedHeight(kHeaderHeight);
    auto *header = new QHBoxLayout(headerRow);
    header->setContentsMargins(kDrawerLeft, 0, kDrawerRight, 0);
    auto *label = new QLabel(title, drawer);
    label->setObjectName("hubSectionTitle");
    header->addWidget(label, 1);
    auto *close = toolbarIcon(drawer, "Close " + title, "window-close");
    header->addWidget(close);
    outer->addWidget(headerRow);
    outer->addWidget(UiKit::hairline(Qt::Horizontal, drawer));
    auto *body = new QVBoxLayout;
    body->setContentsMargins(kDrawerLeft, 4, kDrawerRight, 0);
    outer->addLayout(body, 1);
    m_shell->addWidget(drawer);
    auto *resizer = new PanelResizer(drawer, Qt::LeftEdge, name, {kDrawerWidth, kDrawerWidth - 36, 620, 420});
    if (name == QLatin1String("conversationKnowledge")) m_knowledgeResizer = resizer;
    drawer->hide();
    connect(toggle, &QPushButton::toggled, drawer, &QWidget::setVisible);
    connect(close, &QPushButton::clicked, this, [toggle] {
        toggle->setChecked(false);
        toggle->setFocus();
    });
    return body;
}

void ChatPanel::setKnowledgePanel(RagPanel *panel) {
    m_knowledge = panel;
    auto *body = addDrawer("Knowledge", "conversationKnowledge", m_knowledgeToggle);
    m_knowledgeDrawer = body->parentWidget();
    // The switch that matters most, as its own row: what it does on the left, the switch on the right.
    auto *use = new QFrame(body->parentWidget());
    use->setObjectName("knowledgeUseCard");
    auto *useRow = new QHBoxLayout(use);
    useRow->setContentsMargins(12, 10, 10, 10);
    useRow->setSpacing(10);
    auto *useCopy = new QVBoxLayout;
    useCopy->setSpacing(2);
    auto *useTitle = new QLabel("Use in this chat", use);
    useTitle->setObjectName("ragSectionTitle");
    useCopy->addWidget(useTitle);
    m_knowledgeUseHint = new QLabel(use);
    m_knowledgeUseHint->setObjectName("ragHint");
    m_knowledgeUseHint->setWordWrap(true);
    m_knowledgeUseHint->setTextFormat(Qt::PlainText);
    useCopy->addWidget(m_knowledgeUseHint);
    useRow->addLayout(useCopy, 1);
    useRow->addWidget(m_ragCheck, 0, Qt::AlignVCenter);
    m_ragCheck->show();
    body->addSpacing(4);
    body->addWidget(use);
    body->addSpacing(6);
    const auto describeUse = [this] {
        // K2: one line under the switch, the same whether it is on or off.
        m_knowledgeUseHint->setText("Replies quote matching passages");
        m_knowledgeUseHint->setToolTip(m_ragCheck->isChecked()
            ? "Matching passages are added to each prompt and shown with the reply."
            : "Off. Replies use only the model and this chat.");
    };
    describeUse();
    connect(m_ragCheck, &QCheckBox::toggled, this, describeUse);
    panel->setCompact(true);   // K3–K5: sources as plain rows, Add files, one question box
    auto *scroll = new QScrollArea(body->parentWidget());
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(panel);
    EdgeScrollBar::attachInside(scroll);   // the bar floats over the edge and takes no width from the drawer
    panel->setAutoFillBackground(false);
    body->addWidget(scroll, 1);
    // Sources are managed in Models › Library › Knowledge; this pane keeps the per-chat switch and quick add.
    // K6: an accent link at the bottom of the pane.
    auto *manage = new Button(QString("Manage sources and retrieval in Models › Knowledge %1").arg(QChar(0x2192)), body->parentWidget());
    manage->setObjectName("knowledgeManageLink");
    manage->setFlat(true);
    manage->setProperty("accentInk", true);
    manage->setProperty("wordWrap", true);
    manage->setProperty("leftAligned", true);
    connect(manage, &QPushButton::clicked, this, &ChatPanel::manageKnowledgeRequested);
    body->addWidget(manage, 0, Qt::AlignLeft);
    m_knowledgeToggle->show();
    connect(panel, &RagPanel::sourceScopeChanged, this, &ChatPanel::updateKnowledgeContext);
    connect(m_knowledgeToggle, &QPushButton::toggled, this, [this](bool open) { if (open) fitKnowledgeDrawer(); });
    updateKnowledgeContext();
    fitKnowledgeDrawer();
}

void ChatPanel::fitKnowledgeDrawer() {
    if (!m_knowledgeDrawer || !m_knowledge) return;
    // The panel scrolls its own content, so its minimum hides what that content needs: ask the content.
    int panelNeeds = m_knowledge->minimumSizeHint().width();
    if (auto *inner = m_knowledge->findChild<QScrollArea *>("cardScroll"); inner && inner->widget()) {
        const QMargins panelMargins = m_knowledge->layout() ? m_knowledge->layout()->contentsMargins() : QMargins();
        panelNeeds = qMax(panelNeeds, inner->widget()->minimumSizeHint().width() + panelMargins.left() + panelMargins.right());
    }
    const int needed = panelNeeds + kDrawerLeft + kDrawerRight;
    m_knowledgeResizer->setLeast(qMax(kDrawerWidth - 36, needed));
    m_knowledgeResizer->setNormal(qMax(kDrawerWidth, needed));
}

void ChatPanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    // A new interface size changes how much room the drawer's buttons need; measure once the new style has settled.
    if ((event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange) && m_knowledgeDrawer && !m_drawerFitPending) {
        m_drawerFitPending = true;
        QTimer::singleShot(0, this, [this] { m_drawerFitPending = false; fitKnowledgeDrawer(); });
    }
}

void ChatPanel::addCitations(MessageRow *row, const QJsonArray &sources) {
    if (sources.isEmpty()) return;
    auto *citations = new FlowLayout;
    citations->setContentsMargins(15, 0, 0, 0);
    // C6: the sources sit under the reply's text, above its actions.
    auto *column = qobject_cast<QVBoxLayout *>(row->layout());
    auto *actions = row->findChild<QWidget *>("replyActions");
    const int at = actions ? column->indexOf(actions) : -1;
    if (at >= 0) column->insertLayout(at, citations);
    else column->addLayout(citations);
    for (const auto &value : sources) {
        const auto source = value.toObject();
        const QString title = source["document_name"].toString();
        auto *chip = new Button(title, row);
        chip->setObjectName("sourceChip");
        chip->setProperty("themeIcon", "file-text");
        chip->setIcon(Theme::coloredIcon("file-text", QColor(Theme::textSecondary()), 14));
        chip->setIconSize(QSize(14, 14));
        chip->setProperty("wordWrap", true);
        chip->setMaximumWidth(250);
        chip->setToolTip(title);
        citations->addWidget(chip);
        connect(chip, &QPushButton::clicked, this, [this, source, title] {
            Ui::LibraryDialog dialog(this, "Source passage", "Done");
            dialog.acceptButton()->hide();
            auto *heading = new QLabel(title, &dialog);
            heading->setTextFormat(Qt::PlainText);
            heading->setWordWrap(true);
            heading->setObjectName("hubSectionTitle");
            dialog.form()->addWidget(heading);
            auto *passage = new QPlainTextEdit(source["text"].toString(), &dialog);
            passage->setReadOnly(true);
            passage->setAccessibleName("Source passage");
            dialog.form()->addWidget(passage);
            dialog.resize(540, 300);
            dialog.exec();
        });
    }
}

void ChatPanel::updateKnowledgeContext() {
    const bool enabled = m_ragCheck->isChecked();
    const int count = m_knowledge ? m_knowledge->enabledSourceCount() : 0;
    // On: the accent; off: the quiet toolbar tone. The tone is kept as a property so a theme change repaints it.
    m_composerKnowledge->setIcon(Theme::coloredIcon("database",
        QColor(enabled ? Theme::accentPrimary() : Theme::textSecondary()), 18));
    m_composerKnowledge->setProperty("themeIconTone", enabled ? QVariant("accent") : QVariant());
    m_composerKnowledge->setProperty("accentOn", enabled);
    m_composerKnowledge->update();
    // C1: the header's Knowledge icon says the same.
    m_knowledgeToggle->setProperty("themeIconTone", enabled ? QVariant("accent") : QVariant());
    m_knowledgeToggle->setIcon(Theme::coloredIcon("database", QColor(enabled ? Theme::accentPrimary() : Theme::textSecondary()), 18));
    const QString sources = !m_knowledge ? QString()
        : count == 0 ? QString(" · select sources") : count == 1 ? QString(" · 1 source") : QString(" · %1 sources").arg(count);
    const QString state = enabled ? "Knowledge on" + sources : QString("Knowledge off");
    m_composerKnowledge->setAccessibleName(state);
    m_composerKnowledge->setToolTip(state + (enabled ? "\nClick to stop using your documents in this conversation."
                                                     : "\nClick to use your documents in this conversation."));
    if (!m_knowledge || m_restoringKnowledge) return;
    QJsonObject knowledge{{"enabled", enabled}};
    if (m_knowledge->documentScope().isArray()) knowledge["document_ids"] = m_knowledge->documentScope();
    if (m_tree.knowledge() == knowledge) return;
    m_tree.setKnowledge(knowledge);
    markDirty();
}

void ChatPanel::restoreKnowledge() {
    if (!m_knowledge) return;
    m_restoringKnowledge = true;
    const auto state = m_tree.knowledge();
    m_ragCheck->setChecked(state["enabled"].toBool());
    m_knowledge->setDocumentScope(state["document_ids"]);
    m_restoringKnowledge = false;
}

void ChatPanel::setRunPanels(ConversationRunPanel *tool) {
    m_toolMode = tool;
    tool->setFullWidth(m_chatHost->property("fullWidth").toBool());
    m_chatContents->addWidget(tool);
    placeModeBar(m_chatModeSlot);
    connect(m_modes, &QButtonGroup::idClicked, this, [this](int mode) { showMode(mode); });
    connect(tool, &ConversationRunPanel::activityChanged, this, &ChatPanel::updateActions);
}

void ChatPanel::showMode(int mode) {
    if (mode >= m_chatContents->count()) return;
    m_modes->button(mode)->setChecked(true);
    m_chatContents->setCurrentIndex(mode);
    placeModeBar(mode == 1 ? m_toolMode->composerFooter() : m_chatModeSlot);
    placeModelPicker(mode);
    updateActions();
    m_toolModelStatus->setVisible(mode == 1 && !m_toolModelStatus->text().isEmpty());
    m_knowledgeToggle->setVisible(mode == 0 && m_knowledge);
    if (mode != 0) m_knowledgeToggle->setChecked(false);
    // The title and adapter belong to the chat; Tool mode keeps the model settings.
    m_adapterChip->setVisible(mode == 0);
    refreshTitle();
    if (mode == 1) {
        m_toolMode->activate();
    } else {
        m_input->setFocus();
    }
    emit modeChanged();
}

bool ChatPanel::showsToolMode() const { return m_chatContents->currentIndex() == 1; }

// One row of mode buttons follows the visible mode, sitting right under that mode's composer.
QString ChatPanel::replyMetaText(const ChatTree::Author &author) {
    if (author.model.isEmpty()) return {};   // saved before replies recorded their model
    QString meta = author.model;
    if (!author.adapter.isEmpty()) meta += QStringLiteral(" + ") + author.adapter;
    if (author.speed > 0) meta += QString(" · %1 tok/s").arg(author.speed);
    return meta;
}

int ChatPanel::replySpeed(int pieces, double seconds) { return pieces > 1 && seconds >= 0.05 ? qRound((pieces - 1) / seconds) : 0; }

void ChatPanel::setSendState(bool responding) {
    m_sendButton->setAccessibleName(responding ? "Responding…" : "Send");
    m_sendButton->setToolTip(responding ? "Responding…" : "Send (Enter)");
    QIcon arrow = Theme::coloredIcon("arrow-up", QColor(Theme::accentText()), 16);
    arrow.addPixmap(Theme::coloredIcon("arrow-up", QColor(Theme::textMuted()), 16).pixmap(16, 16), QIcon::Disabled);
    m_sendButton->setIcon(arrow);
}

void ChatPanel::placeModeBar(QWidget *footer) {
    if (!footer || m_modeBar->parentWidget() == footer) return;
    auto *previous = m_modeBar->parentWidget();
    const bool hadFocus = m_modeBar->isAncestorOf(QApplication::focusWidget());
    if (previous && previous->layout()) previous->layout()->removeWidget(m_modeBar);
    if (previous && previous != this) previous->hide();
    m_modeBar->setParent(footer);
    footer->layout()->addWidget(m_modeBar);
    m_modeBar->show();
    footer->show();
    if (hadFocus) {
        if (auto *checked = m_modes->checkedButton()) checked->setFocus(Qt::OtherFocusReason);
    }
}

// The model picker sits in the visible composer's action row, just before Stop and Send.
void ChatPanel::placeModelPicker(int mode) {
    if (mode == 1) { m_toolMode->placeModelPicker(m_modelPicker); return; }
    if (m_modelPicker->parentWidget() && m_modelPicker->parentWidget()->layout())
        m_modelPicker->parentWidget()->layout()->removeWidget(m_modelPicker);
    m_modelPicker->setParent(m_stopButton->parentWidget());
    m_chatActions->insertWidget(m_chatActions->indexOf(m_stopButton) - 1, m_modelPicker);   // before the hint
    m_modelPicker->show();
}

void ChatPanel::showOrdinaryChat() { showMode(0); }

void ChatPanel::showKnowledge() {
    showOrdinaryChat();
    if (m_knowledgeDrawer) m_knowledgeToggle->setChecked(true);
}

void ChatPanel::setChatStore(ChatStore *store) {
    if (m_store == store) return;
    flushSave();
    if (m_store) disconnect(m_store, nullptr, this, nullptr);
    m_store = store;
    // Whatever is on screen belongs to the previous store (or to none): it is not saved into the new one.
    m_saveDirty = false;
    m_saveTimer->stop();
    m_chatId.clear();
    // A rename or pin from anywhere (Recents too) shows in the header.
    if (m_store) connect(m_store, &ChatStore::changed, this, &ChatPanel::refreshTitle);
    refreshTitle();
}

bool ChatPanel::isBusy() const { return m_streaming || m_preparing || m_modelOperation != ModelOperation::Idle || anyEditing(); }

void ChatPanel::markDirty() {
    if (!m_store || m_tree.isEmpty()) return;
    m_saveDirty = true;
    if (m_chatId.isEmpty()) {
        // The first change of a new chat is written at once, so a crash never loses the first message.
        m_chatId = m_store->create();
        flushSave();
        refreshTitle();
        emit currentChatChanged(m_chatId);
        return;
    }
    m_saveTimer->start();
}

bool ChatPanel::flushSave() {
    if (!m_store || m_chatId.isEmpty() || !m_saveDirty) return true;
    m_saveTimer->stop();
    m_saveDirty = false;
    if (!m_store->save(m_chatId, m_tree)) {
        m_saveDirty = true;   // still unsaved: the next flush (switching chats, closing) tries again
        setStatus("Could not save this chat: " + m_store->lastError(), "warn");
        return false;
    }
    return true;
}

bool ChatPanel::openChat(const QString &id) {
    if (!m_store || isBusy()) return false;
    if (id == m_chatId) {
        showOrdinaryChat();
        return true;
    }
    const std::optional<ChatTree> loaded = m_store->load(id);
    if (!loaded) {
        setStatus("That chat could not be opened.", "error");
        return false;
    }
    showOrdinaryChat();
    flushSave();
    resetConversation(false);
    m_tree = *loaded;
    m_chatId = id;
    restoreKnowledge();
    renderTranscript();
    scrollToBottom();
    updateActions();
    setStatus("Ready.");
    refreshContextUsage();
    refreshTitle();
    emit currentChatChanged(m_chatId);
    return true;
}

bool ChatPanel::renameChat(const QString &id, const QString &title) {
    if (!m_store || (id == m_chatId && isBusy())) return false;
    if (m_store->rename(id, title)) return true;
    setStatus("Could not rename that chat" + (m_store->lastError().isEmpty() ? QString(".") : ": " + m_store->lastError()), "warn");
    return false;
}

bool ChatPanel::pinChat(const QString &id, bool pinned) {
    if (!m_store || (id == m_chatId && isBusy())) return false;
    if (m_store->setPinned(id, pinned)) return true;
    setStatus(QString("Could not %1 that chat").arg(pinned ? "pin" : "unpin") + (m_store->lastError().isEmpty() ? QString(".") : ": " + m_store->lastError()), "warn");
    return false;
}

bool ChatPanel::deleteChat(const QString &id) {
    if (!m_store) return false;
    auto removeOrReport = [this](const QString &target) {
        if (m_store->remove(target)) return true;
        setStatus("Could not delete that chat" + (m_store->lastError().isEmpty() ? QString(".") : ": " + m_store->lastError()), "warn");
        return false;
    };
    if (id != m_chatId || m_chatId.isEmpty()) return removeOrReport(id);
    if (isBusy() || !removeOrReport(id)) return false;
    leaveSavedChat("Conversation deleted.");
    return true;
}

bool ChatPanel::archiveChat(const QString &id) {
    if (!m_store) return false;
    const bool open = !id.isEmpty() && id == m_chatId;
    if (open && (isBusy() || !flushSave())) return false;
    if (!m_store->setArchived(id, true)) {
        setStatus("Could not archive that chat" + (m_store->lastError().isEmpty() ? QString(".") : ": " + m_store->lastError()), "warn");
        return false;
    }
    const QString done = "Chat archived. Find it in Settings → Chat → Archived chats.";
    if (open) leaveSavedChat(done);
    else setStatus(done);
    return true;
}

// The open chat is gone from the lists: show an empty conversation in its place.
void ChatPanel::leaveSavedChat(const QString &status) {
    m_saveDirty = false;
    m_saveTimer->stop();
    m_chatId.clear();
    resetConversation();
    restoreKnowledge();
    setStatus(status);
    refreshContextUsage();
    refreshTitle();
    emit currentChatChanged(QString());
}

QJsonArray ChatPanel::effectiveMessages(int pathCount) const {
    if (pathCount < 0) pathCount = m_pathLimit;
    const QList<QJsonObject> path = m_tree.messages(pathCount);
    const ChatTree::Compaction compaction = m_retryCompaction ? *m_retryCompaction : m_tree.compaction(pathCount);
    QJsonArray messages;
    if (compaction.covered > 0 && !compaction.summary.isEmpty())
        messages.append(QJsonObject{{"role", "system"},
                                    {"content", "Summary of the earlier conversation: " + compaction.summary}});
    for (int i = compaction.covered; i < path.size(); ++i) messages.append(path.at(i));
    return messages;
}

void ChatPanel::reloadContextSettings() {
    using namespace ContextMeterLogic;
    QSettings settings;
    for(auto* label:findChildren<QLabel*>()) if(label->property("chatShortcutHint").toBool()) {
        const auto send=settings.value("chat/sendKey","enter").toString()=="modified"?Shortcuts::modifiedSend():QKeySequence(Qt::Key_Enter);
        label->setText(Shortcuts::label(send)+" to send · "+Shortcuts::label(Shortcuts::newLine())+" for a new line");
    }
    setFullWidth(settings.value("chat/width").toString() == QLatin1String("full"));
    m_meter->setStyle(parseStyle(settings.value("chat/meterStyle").toString()));
    m_autoCompactPercent = parseAutoCompact(settings.value("chat/autoCompactPercent"));
    m_meter->setAutoCompact(m_autoCompactPercent);
    applyMeterWarning();
    // A new name in Settings changes the greeting of a blank chat straight away.
    if (m_emptyConversation && m_tree.isEmpty() && Greeting::userName() != m_greetingName) showBlankChat();
}

void ChatPanel::setFullWidth(bool full) {
    if (m_toolMode) m_toolMode->setFullWidth(full);
    m_conversationColumn->setMaximumWidth(full ? QWIDGETSIZE_MAX : 840);
    if (m_chatHost->property("fullWidth").toBool() == full) return;
    m_chatHost->setProperty("fullWidth", full);
    for (auto *bubble : m_chatHost->findChildren<ChatBubble *>()) bubble->setWidthReference(m_chatHost);   // measures again
}

void ChatPanel::refreshContextUsage() {
    if (!m_client || !m_client->isReady() || !m_modelLoaded) {
        ++m_usageRequest;
        m_meter->clearUsage();
        applyMeterWarning();
        return;
    }
    QJsonArray messages = effectiveMessages();
    const QString draft = Attachments::compose(m_attachments->attachments(), m_input->toPlainText().trimmed());
    if (!draft.isEmpty()) messages.append(QJsonObject{{"role", "user"}, {"content", draft}});
    QJsonObject body;
    body["messages"] = messages;
    body["max_tokens"] = m_maxTokensSpin->value();
    const quint64 requestId = ++m_usageRequest;
    // The client outlives this panel, so a reply can arrive after the panel is gone (e.g. at shutdown).
    m_client->post("/inference/context-usage", body, [this, panel = QPointer<ChatPanel>(this), requestId](int status, const QJsonDocument &doc) {
        if (!panel || requestId != m_usageRequest) return;
        if (status == 200) {
            const QJsonObject usage = doc.object();
            m_meter->setUsage(usage["used"].toInt(), usage["reserved"].toInt(), usage["limit"].toInt(),
                              usage["exact"].toBool(true));
        } else {
            m_meter->clearUsage();
        }
        applyMeterWarning();
    });
}

// Mirrors the meter's warning in the status line (all styles except Off) without
// ever replacing an error, and removes it again once the warning goes away.
void ChatPanel::applyMeterWarning() {
    // Off shows no warning at all; the banner already is the warning when it is visible.
    const bool bannerShown = m_meter->style() == ContextMeter::Style::RingBanner &&
                             m_meter->level() == ContextMeter::Level::Critical;
    const QString warning = (m_meter->style() == ContextMeter::Style::Off || bannerShown)
                                ? QString() : m_meter->warningText();
    const bool ours = !m_shownWarning.isEmpty() && m_statusLabel->text() == m_shownWarning;
    if (warning.isEmpty()) {
        if (ours) setStatus("Ready.");
        m_shownWarning.clear();
        return;
    }
    if (m_streaming || m_modelOperation != ModelOperation::Idle) return;
    if (!ours && m_statusLabel->property("state").toString() == "error") return;
    setStatus(warning, "warn");
    m_shownWarning = warning;
}

void ChatPanel::updateStreamingBubble(const QString &text, bool streaming) {
    if (!m_streamBubble) return;
    m_streamBubble->setStreaming(streaming);   // before the text, so an unclosed <think> reads "Thinking…" only while it streams
    m_streamBubble->setText(text);
    followReply();
}

// The transcript takes a streaming reply's new height at once, and the view glides down with it.
void ChatPanel::followReply() {
    m_chatLayout->invalidate();
    m_chatLayout->activate();
    m_chatHost->updateGeometry();
    if (m_followOutput) scrollToBottom(true);
}

void ChatPanel::scrollToBottom(bool smooth) {
    m_followOutput = true;
    if (smooth && !MotionValue::reduced() && isVisible()) {
        if (!m_glide->isActive()) m_glide->start();
        return;
    }
    m_glide->stop();
    QTimer::singleShot(0, this, [this] { scrollTo(m_chatScroll->verticalScrollBar()->maximum()); });
}

void ChatPanel::scrollTo(int value) {
    m_ownScroll = true;   // not the reader's doing
    m_chatScroll->verticalScrollBar()->setValue(value);
    m_ownScroll = false;
    m_lastScroll = m_chatScroll->verticalScrollBar()->value();
    updateJumpButton();
}

void ChatPanel::updateJumpButton() {
    if (!m_jump) return;   // still being set up
    const auto *bar = m_chatScroll->verticalScrollBar();
    m_jump->setVisible(!m_followOutput && bar->maximum() - bar->value() > 80 && m_welcome->isHidden());
    if (m_jump->isHidden()) return;
    const QRect area(m_chatScroll->mapTo(m_jump->parentWidget(), QPoint(0, 0)), m_chatScroll->size());
    m_jump->move(area.center().x() - m_jump->width() / 2, area.bottom() - m_jump->height() - 10);
    m_jump->raise();
}

void ChatPanel::updateActions() {
    const bool busy = isBusy();
    const bool ready = m_client && m_client->isReady();
    const bool toolBusy = m_toolMode && m_toolMode->hasActiveTask();
    for (auto *button : m_modes->buttons()) button->setEnabled(!busy);
    const bool attached = m_attachments && !m_attachments->isEmpty();
    const bool hasDraft = !m_input->toPlainText().trimmed().isEmpty() || attached;
    m_sendButton->setEnabled(m_modelLoaded && !busy && !toolBusy && hasDraft && !(attached && m_attachments->busy()));
    // The closed picker names the loaded model (never a pick that failed to load). Until one is
    // loaded, choosing one is the next step, so the picker takes the accent.
    m_modelPicker->setEnabled(ready && !busy && !toolBusy);
    const int loadedRow = m_modelLoaded ? modelRow(m_loadedRef) : -1;
    m_modelPicker->setLoadedId(loadedRow >= 0 ? m_modelPicker->itemId(loadedRow) : m_modelLoaded ? m_loadedRef : QString());
    switch (m_modelOperation) {
    case ModelOperation::Loading: m_modelPicker->setDisplay("Loading " + modelLabel(m_loadingRef) + "…", false); break;
    case ModelOperation::Unloading: m_modelPicker->setDisplay("Unloading…", false); break;
    case ModelOperation::Idle:
        m_modelPicker->setDisplay(m_modelLoaded ? modelLabel(m_loadedRef) : QStringLiteral("Choose a model"), !m_modelLoaded);
        break;
    }
    // C3: in Chat the title bar's model chip changes the model, so the composer drops its picker once one is
    // loaded; until then choosing one is the composer's next step. Tool mode keeps its picker.
    const bool chatMode = m_chatContents->currentIndex() == 0;
    if (chatMode) m_modelPicker->setVisible(!m_modelLoaded || m_modelOperation != ModelOperation::Idle);
    // C5: "Reply to Qwen3-0.6B…" in a conversation with a model.
    m_input->setPlaceholderText(m_modelLoaded ? QString("Reply to %1…").arg(modelLabel(m_loadedRef)) : QString("Enter a prompt to test the loaded model…"));
    m_engineCombo->setEnabled(!busy && !toolBusy);
    m_input->setReadOnly(m_preparing);
    refreshRows();
    if (m_appState) m_appState->modelGenerating(m_streaming);
    if (busy != m_busyReported) {
        m_busyReported = busy;
        emit busyChanged(busy);
    }
}

void ChatPanel::setStatus(const QString &text, const QString &tone) {
    m_statusLabel->setText(text);
    applyStatusTone(m_statusLabel, tone);
    // C4: routine states ("Ready.", "Engine ready.") stay out of sight; errors and warnings show.
    m_statusLabel->setVisible(!text.isEmpty() && (tone == "error" || tone == "warning" || tone == "warn"));
    m_toolModelStatus->setText(tone == "error" ? text : QString{});
    m_toolModelStatus->setVisible(m_chatContents->currentIndex() == 1 && !m_toolModelStatus->text().isEmpty());
    applyStatusTone(m_toolModelStatus, tone);
}

QString ChatPanel::settingsJson() const {
    QJsonObject obj;
    obj["engine"] = m_engineCombo->currentIndex();
    obj["engineFresh"] = m_engineFresh;
    obj["engineModel"] = m_engineModel;
    obj["maxTokens"] = m_maxTokensSpin->value();
    obj["temperature"] = m_tempSpin->value();
    if (!m_knowledge) obj["rag"] = m_ragCheck->isChecked();
    obj["model"] = selectedModelId();
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void ChatPanel::applySettingsJson(const QString &json) {
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    auto o = doc.object();
    if (o.contains("maxTokens")) m_maxTokensSpin->setValue(o["maxTokens"].toInt());
    if (o.contains("temperature")) m_tempSpin->setValue(o["temperature"].toDouble());
    if (!m_knowledge && o.contains("rag")) m_ragCheck->setChecked(o["rag"].toBool());
    if (o.contains("model")) {
        selectModelId(o["model"].toString());
    }
    if (o.contains("engine")) {
        m_engineCombo->setCurrentIndex(o["engine"].toInt());
        // Saved with the model it was used for. A choice nothing was loaded with yet still waits for the next load.
        m_engineFresh = o["engineFresh"].toBool();
        m_engineModel = o["engineModel"].toString(o["model"].toString());
    }
}
void ChatPanel::loadModel(const QString &id) {
    if (isBusy() || (m_toolMode && m_toolMode->hasActiveTask())) return;
    if (m_chatContents->currentIndex() == 2) showOrdinaryChat();
    selectModelId(id);
    loadModelRef(id);   // the picker may still be refreshing; load what was asked for
}

void ChatPanel::refreshTitle() {
    if (!m_titleButton) return;
    auto *title = static_cast<TitleButton *>(m_titleButton);
    const bool toolMode = m_chatContents && m_chatContents->currentIndex() == 1;
    QString name;
    bool pinned = false;
    if (m_store && !m_chatId.isEmpty())
        for (const ChatSummary &row : m_store->list())
            if (row.id == m_chatId) { name = row.title; pinned = row.pinned; }
    const bool saved = !toolMode && !name.isEmpty();
    title->setTitle(toolMode ? QStringLiteral("Tool mode") : saved ? name : QStringLiteral("New chat"));
    title->setEnabled(saved);
    m_titleMenu->clear();
    if (!saved) return;
    const QString id = m_chatId;
    m_titleMenu->addAction("Rename…", this, [this, id] { emit renameRequested(id); });
    m_titleMenu->addAction(pinned ? "Unpin" : "Pin", this, [this, id, pinned] { pinChat(id, !pinned); refreshTitle(); });
    m_titleMenu->addAction("Archive", this, [this, id] { archiveChat(id); });
    m_titleMenu->addAction("Delete…", this, [this, id] { emit deleteRequested(id); });
}

void ChatPanel::pickAttachments() {
    if (auto *attach = findChild<QPushButton *>("composerAttach"); attach && attach->isEnabled()) attach->click();
}
