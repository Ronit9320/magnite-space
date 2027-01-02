#include "panels/settingspanel.h"

#include "panels/archivedchats.h"
#include "panels/graphicscard.h"
#include "backend_client.h"
#include "hub_credentials.h"
#include "panels/chatpanel.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "theme.h"
#include "update_config.h"
#include "build_features.h"
#include "update_manager.h"
#include "panels/datasetimportdialog.h"
#include "panels/devicefilesview.h"
#include "widgets/brandmark.h"
#include "widgets/tabwidget.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/confirmation.h"
#include "widgets/contextmeter.h"
#include "widgets/motion.h"
#include "widgets/settingssummary.h"
#include "widgets/runtimesetup.h"
#include "widgets/settingswindow.h"
#include "widgets/shortcuts.h"
#include "widgets/themechoice.h"
#include "widgets/toggleswitch.h"
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSysInfo>
#include <QKeyEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

namespace {
// Page indexes are stable (other code selects them by number). The sidebar lists them in
// kNavigation order, grouped like a desktop preferences window.
const QStringList titles = {"General",           "Appearance",    "Chat",        "Runtime",
                            "Storage & privacy", "Notifications", "Diagnostics", "Updates", "Profile"};
const QStringList icons = {"sliders-horizontal", "palette", "message-circle", "cpu",
                           "hard-drive",         "bell",    "activity",       "refresh-cw", "user"};
constexpr int kProfilePage = 8;
// -1 starts a group: the next string in kGroups is its label.
const QList<int> kNavigation = {kProfilePage, 0, 1, 2, 5, -1, 3, 4, -1, 6, 7};
const QStringList kGroups = {"Models", "Support"};
// Storage & privacy's tabs.
const QStringList kStorageTabs = {"Storage", "Files on this device", "Account & privacy"};
constexpr int kFilesTab = 1;
// The readable width of a page; wider windows centre the column.
constexpr int kColumnWidth = 780;
// A one-line label that keeps its own font's line height as an explicit minimum, so a
// layout that measured it before its stylesheet font applied can never squeeze it.
class LineLabel : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void changeEvent(QEvent* event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            setMinimumHeight(fontMetrics().height() + contentsMargins().top() + contentsMargins().bottom());
    }
};
// The sidebar search field: a search icon in front and the shortcut that focuses it at the end.
class SearchField : public QLineEdit {
public:
    explicit SearchField(QWidget* parent = nullptr) : QLineEdit(parent) {
        setObjectName("settingsSearch");
        setPlaceholderText("Search");
        setAccessibleName("Search settings");
        m_icon = addAction(QIcon(), QLineEdit::LeadingPosition);
        m_key = new QLabel(Shortcuts::label(QKeySequence(QKeySequence::Find)), this);
        m_key->setObjectName("settingsSearchKey");
        m_key->setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(this, &QLineEdit::textChanged, m_key, [this](const QString& text) {
            m_key->setVisible(text.isEmpty());
        });
        refreshIcon();
    }
    void refreshIcon() { m_icon->setIcon(Theme::coloredIcon("search", QColor(Theme::textMuted()), 14)); }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QLineEdit::resizeEvent(event);
        m_key->adjustSize();
        m_key->move(width() - m_key->width() - 8, (height() - m_key->height()) / 2);
        setTextMargins(0, 0, m_key->width() + 6, 0);
    }
    void changeEvent(QEvent* event) override {
        QLineEdit::changeEvent(event);
        if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange)
            resizeEvent(nullptr);
    }

private:
    QAction* m_icon;
    QLabel* m_key;
};
QLabel* label(const QString& text, const char* name, QWidget* parent = nullptr) {
    auto* result = new QLabel(text, parent);
    result->setObjectName(name);
    result->setWordWrap(true);
    result->setTextFormat(Qt::PlainText);
    return result;
}
QPushButton* button(const QString& text, const char* name = "secondaryBtn") {
    auto* result = new Button(text);
    result->setObjectName(name);
    return result;
}
void line(QVBoxLayout* layout) {
    auto* rule = new QFrame;
    rule->setObjectName("settingsRule");
    rule->setFixedHeight(1);
    layout->addWidget(rule);
}
// Rows inside a card are separated by a hairline; the first one is not.
void separate(QVBoxLayout* card) {
    if (card->count() > 0)
        line(card);
}
QWidget* signature(bool large) {
    auto* host = new QWidget;
    host->setObjectName(large ? "settingsUpdateBrand" : "settingsSidebarBrand");
    auto* body = new QVBoxLayout(host);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(6);
    body->addWidget(new BrandLockup(large ? 200 : 132, host));
    body->addWidget(label(QCoreApplication::applicationVersion(), "settingsHint"));
    return host;
}
void repolish(QWidget* widget) {
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}
} // namespace

SettingsPanel::SettingsPanel(QWidget* parent) : BasePanel("Settings", parent, true) {
    setupUi();
}
QVBoxLayout* SettingsPanel::addSection(int page, const QString& title) {
    auto* column = m_columns[page];
    if (column->count() > 0)
        column->addSpacing(22);
    auto* heading = label(title, "settingsSectionTitle");
    column->addWidget(heading);
    column->addSpacing(10);
    m_searchIndex.append({page, title, {}, heading});
    auto* card = new QFrame;
    card->setObjectName("settingsCard");
    auto* body = new QVBoxLayout(card);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    column->addWidget(card);
    return body;
}
QWidget* SettingsPanel::addRow(QVBoxLayout* card, int page, const QString& title,
                               const QString& description, QWidget* control) {
    separate(card);
    auto* host = new QWidget;
    host->setObjectName("settingsRow");
    host->setAttribute(Qt::WA_StyledBackground);
    auto* body = new QHBoxLayout(host);
    body->setContentsMargins(18, 14, 18, 14);
    body->setSpacing(24);
    auto* copy = new QVBoxLayout;
    copy->setSpacing(4);
    copy->addWidget(label(title, "settingsRowTitle"));
    if (!description.isEmpty())
        copy->addWidget(label(description, "settingsHint"));
    body->addLayout(copy, 1);
    if (control)
        body->addWidget(control, 0, Qt::AlignVCenter);
    card->addWidget(host);
    m_searchIndex.append({page, title, description, host});
    return host;
}
QVBoxLayout* SettingsPanel::addBlock(QVBoxLayout* card, int page, const QString& title,
                                     const QString& description) {
    separate(card);
    auto* host = new QWidget;
    host->setObjectName("settingsRow");
    host->setAttribute(Qt::WA_StyledBackground);
    auto* body = new QVBoxLayout(host);
    body->setContentsMargins(18, 14, 18, 16);
    body->setSpacing(10);
    if (!title.isEmpty()) {
        auto* copy = new QVBoxLayout;
        copy->setSpacing(4);
        copy->addWidget(label(title, "settingsRowTitle"));
        if (!description.isEmpty())
            copy->addWidget(label(description, "settingsHint"));
        body->addLayout(copy);
        m_searchIndex.append({page, title, description, host});
    }
    card->addWidget(host);
    return body;
}
void SettingsPanel::addCardHint(int page, const QString& text) {
    auto* hint = label(text, "settingsCardHint");
    m_columns[page]->addSpacing(8);
    m_columns[page]->addWidget(hint);
}
void SettingsPanel::setupUi() {
    setObjectName("settingsPanel");
    auto* root = contentLayout();
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* shell = new QHBoxLayout;
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);
    root->addLayout(shell);

    // ── Sidebar: search, grouped categories, signature ──────────────────────
    auto* nav = new QWidget;
    nav->setObjectName("settingsNavigation");
    nav->setFixedWidth(226);
    auto* navFrame = new QVBoxLayout(nav);
    navFrame->setContentsMargins(12, 14, 12, 0);
    navFrame->setSpacing(0);
    auto* search = new SearchField;
    m_search = search;
    navFrame->addWidget(m_search);
    navFrame->addSpacing(12);
    // The sidebar scrolls when it is taller than the window (large interface sizes,
    // short screens) instead of squeezing its labels.
    auto* navScroll = new QScrollArea;
    navScroll->setObjectName("settingsScroll");
    navScroll->setFrameShape(QFrame::NoFrame);
    navScroll->setWidgetResizable(true);
    navScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    navFrame->addWidget(navScroll, 1);
    auto* navContent = new QWidget;
    navScroll->setWidget(navContent);
    auto* navBody = new QVBoxLayout(navContent);
    navBody->setContentsMargins(0, 0, 0, 18);
    navBody->setSpacing(0);
    m_categoryList = new QWidget;
    auto* categories = new QVBoxLayout(m_categoryList);
    categories->setContentsMargins(0, 0, 0, 0);
    categories->setSpacing(2);
    m_navigation.resize(titles.size());
    int group = 0;
    for (int i : kNavigation) {
        if (i < 0) {
            categories->addSpacing(14);
            categories->addWidget(label(kGroups[group++], "settingsNavGroup"));
            categories->addSpacing(4);
            continue;
        }
        auto* item = button(QString(titles[i]).replace("&", "&&"), "settingsCategory");
        item->setCheckable(true);
        item->setFlat(true);
        item->setProperty("leftAligned", true);
        item->setProperty("category", i);
        item->setAccessibleName(titles[i]);
        item->setIconSize(QSize(16, 16));
        m_navigation[i] = item;
        categories->addWidget(item);
        if (i == kProfilePage)
            categories->addSpacing(8);   // your workspace first, then preferences
        connect(item, &QPushButton::clicked, this, [this, i] { selectCategory(i); });
    }
    navBody->addWidget(m_categoryList);
    m_results = new QWidget;
    m_results->setObjectName("settingsSearchResults");
    m_resultsBody = new QVBoxLayout(m_results);
    m_resultsBody->setContentsMargins(0, 0, 0, 0);
    m_resultsBody->setSpacing(2);
    m_results->hide();
    navBody->addWidget(m_results);
    navBody->addStretch();
    navBody->addSpacing(18);
    auto* brand = signature(false);
    brand->setContentsMargins(10, 0, 0, 0);
    navBody->addWidget(brand);
    shell->addWidget(nav);
    connect(m_search, &QLineEdit::textChanged, this, &SettingsPanel::runSearch);
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        if (!m_resultButtons.isEmpty())
            m_resultButtons.first()->click();
    });
    m_search->installEventFilter(this);
    auto* find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] {
        m_search->setFocus(Qt::ShortcutFocusReason);
        m_search->selectAll();
    });

    // ── Content: breadcrumb header, page, status ────────────────────────────
    auto* right = new QWidget;
    right->setObjectName("settingsContent");
    auto* rightBody = new QVBoxLayout(right);
    rightBody->setContentsMargins(0, 0, 0, 0);
    rightBody->setSpacing(0);
    auto* header = new QWidget;
    header->setObjectName("settingsHeader");
    header->setAttribute(Qt::WA_StyledBackground);
    header->setProperty("windowDragRegion", true);
    auto* heading = new QHBoxLayout(header);
    heading->setContentsMargins(22, 10, 12, 10);
    heading->setSpacing(10);
    auto* crumb = label("Settings", "settingsCrumb");
    crumb->setWordWrap(false);
    crumb->setProperty("windowDragRegion", true);
    heading->addWidget(crumb);
    auto* slash = label("/", "settingsCrumbSeparator");
    slash->setWordWrap(false);
    slash->setProperty("windowDragRegion", true);
    heading->addWidget(slash);
    m_title = label("", "settingsTitle");
    m_title->setWordWrap(false);
    m_title->setProperty("windowDragRegion", true);
    heading->addWidget(m_title, 1);
    auto* reset = button("Restore defaults", "settingsHeaderAction");
    reset->setObjectName("resetPreferencesButton");
    reset->setProperty("settingsHeaderAction", true);
    reset->setToolTip("Restore app preferences. Your name, data directory and saved content stay in place.");
    reset->setIconSize(QSize(14, 14));
    heading->addWidget(reset, 0, Qt::AlignVCenter);
    connect(reset, &QPushButton::clicked, this, &SettingsPanel::resetPreferences);
    auto* close = button("×", "settingsClose");
    close->setAccessibleName("Close settings");
    close->setFixedSize(30, 30);
    heading->addWidget(close, 0, Qt::AlignVCenter);
    connect(close, &QPushButton::clicked, this, &SettingsPanel::closeRequested);
    rightBody->addWidget(header);
    m_pages = new QStackedWidget;
    m_pages->setObjectName("settingsPages");
    for (int i = 0; i < titles.size(); ++i) {
        auto* scroll = new QScrollArea;
        scroll->setObjectName("settingsScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* page = new QWidget;
        auto* centre = new QHBoxLayout(page);
        centre->setContentsMargins(28, 26, 22, 28);
        centre->addStretch();
        auto* columnHost = new QWidget;
        columnHost->setObjectName("settingsColumn");
        columnHost->setMaximumWidth(kColumnWidth);
        columnHost->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto* column = new QVBoxLayout(columnHost);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        centre->addWidget(columnHost, 100);
        centre->addStretch();
        scroll->setWidget(page);
        m_pages->addWidget(scroll);
        m_columns << column;
    }
    rightBody->addWidget(m_pages, 1);
    m_statusLabel = label("Changes save automatically on this device.", "settingsFooter");
    m_statusLabel->setAccessibleName("Settings status");
    rightBody->addWidget(m_statusLabel);
    shell->addWidget(right, 1);

    // ── General ─────────────────────────────────────────────────────────────
    {
        auto* card = addSection(0, "Profile");
        m_profileName = new QLineEdit;
        m_profileName->setObjectName("profileName");
        m_profileName->setAccessibleName("Your name");
        m_profileName->setPlaceholderText("Your name (optional)");
        m_profileName->setMaxLength(80);
        m_profileName->setFixedWidth(220);
        addRow(card, 0, "What should we call you?",
               "Used in the greeting when you start a new chat. Your name stays on this computer.",
               m_profileName);
        card = addSection(0, "Startup");
        m_startMaximized = new ToggleSwitch("", this);
        m_startMaximized->setObjectName("startMaximizedToggle");
        m_startMaximized->setAccessibleName("Open maximized");
        addRow(card, 0, "Open maximized", "Fill the screen when Magnite Space starts.", m_startMaximized);
        card = addSection(0, "Confirmations");
        m_confirmChatDelete = new ToggleSwitch("", this);
        m_confirmChatDelete->setObjectName("confirmChatDeleteToggle");
        m_confirmChatDelete->setAccessibleName("Delete confirmation");
        addRow(card, 0, "Delete confirmation",
               "Ask before deleting a conversation and all its versions from the chat list.",
               m_confirmChatDelete);
        auto* always = label("Always asked", "settingsValue");
        always->setWordWrap(false);
        addRow(card, 0, "Bulk and storage deletions",
               "Deleting all chats, partial downloads or models always asks first.", always);
        card = addSection(0, "Keyboard");
        auto* shortcuts = button("View shortcuts");
        shortcuts->setObjectName("settingsShortcuts");
        addRow(card, 0, "Keyboard shortcuts",
               "Review the shortcuts available throughout Magnite Space.", shortcuts);
        connect(shortcuts, &QPushButton::clicked, this, &SettingsPanel::showShortcuts);
        auto* findKey = label(Shortcuts::label(QKeySequence(QKeySequence::Find)), "settingsKeycapSmall");
        findKey->setWordWrap(false);
        addRow(card, 0, "Search settings", "Jump to any setting from the search field in the sidebar.",
               findKey);
    }

    // ── Appearance ──────────────────────────────────────────────────────────
    {
        m_theme = new ComboBox(this);
        m_theme->setObjectName("settingsTheme");
        m_theme->addItem("Light", "light");
        m_theme->addItem("Dark", "dark");
        m_theme->addItem("System", "system");
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
        m_theme->setToolTip("System uses the desktop appearance at launch on this Qt version. Restart "
                            "after changing your system theme.");
#endif
        m_theme->hide();
        auto* column = m_columns[1];
        auto* heading = label("Color theme", "settingsSectionTitle");
        column->addWidget(heading);
        m_searchIndex.append({1, "Color theme", "Light Dark System theme mode", heading});
        column->addSpacing(10);
        auto* choices = new QHBoxLayout;
        choices->setSpacing(12);
        auto* themeGroup = new QButtonGroup(this);
        themeGroup->setExclusive(true);
        for (int i = 0; i < 3; ++i) {
            auto* choice = new ThemeChoice(m_theme->itemData(i).toString());
            choice->setObjectName("themeChoice" + QString::number(i));
            themeGroup->addButton(choice, i);
            choices->addWidget(choice);
            connect(choice, &QPushButton::clicked, this, [this, i] { m_theme->setCurrentIndex(i); });
        }
        column->addLayout(choices);
        addCardHint(1, "Choose a theme, or let Magnite Space follow your system.");
        connect(m_theme, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [themeGroup](int index) {
                    if (auto* choice = themeGroup->button(index))
                        choice->setChecked(true);
                });
        auto* card = addSection(1, "Display");
        m_scale = new ComboBox;
        m_scale->setObjectName("settingsInterfaceSize");
        m_scale->addItems({"Compact", "Default", "Large"});
        m_scale->setMinimumWidth(170);
        addRow(card, 1, "Interface size", "Adjust text size across Magnite Space.", m_scale);
        m_grid = new ToggleSwitch("", this);
        m_grid->setObjectName("gridToggle");
        m_grid->setAccessibleName("Instrument grid");
        addRow(card, 1, "Instrument grid", "A subtle grid behind your workspace.", m_grid);
        card = addSection(1, "Accessibility");
        m_reducedMotion = new ToggleSwitch("", this);
        m_reducedMotion->setObjectName("reducedMotionToggle");
        m_reducedMotion->setAccessibleName("Reduce motion");
        addRow(card, 1, "Reduce motion", "Keep activity indicators still and simplify animations.",
               m_reducedMotion);
    }

    // ── Chat ────────────────────────────────────────────────────────────────
    {
        auto* card = addSection(2, "Layout");
        m_chatWidth = new ComboBox;
        m_chatWidth->setObjectName("chatWidthCombo");
        m_chatWidth->addItem("Centered", "centered");
        m_chatWidth->addItem("Full width", "full");
        m_chatWidth->setMinimumWidth(170);
        addRow(card, 2, "Chat width", "A centered column, or the whole width of the window.", m_chatWidth);
        card = addSection(2, "Composer");
        m_sendKey = new ComboBox;
        m_sendKey->setObjectName("sendKeyCombo");
        m_sendKey->addItem("Enter to send", "enter");
        m_sendKey->addItem(Shortcuts::label(Shortcuts::modifiedSend()), "modified");
        m_sendKey->setMinimumWidth(170);
        addRow(card, 2, "Send message with",
               Shortcuts::label(Shortcuts::newLine()) + " always adds a new line.", m_sendKey);
        card = addSection(2, "Context window");
        m_meterStyle = new ComboBox;
        m_meterStyle->setObjectName("meterStyleCombo");
        m_meterStyle->addItem("Ring", "ring");
        m_meterStyle->addItem("Bar", "bar");
        m_meterStyle->addItem("Ring + banner", "ringBanner");
        m_meterStyle->addItem("Off", "off");
        m_meterStyle->setMinimumWidth(170);
        addRow(card, 2, "Context meter", "Show context usage. Warnings begin at 70%.", m_meterStyle);
        m_autoCompact = new ComboBox;
        m_autoCompact->setObjectName("autoCompactCombo");
        m_autoCompact->addItem("Off", 0);
        for (int percent = 70; percent <= 90; percent += 5)
            m_autoCompact->addItem(QString::number(percent) + "%", percent);
        m_autoCompact->setMinimumWidth(170);
        addRow(card, 2, "Auto-compact", "Summarize older messages when you send at this threshold.",
               m_autoCompact);
        addCardHint(2, "Compacting summarizes older context for the model. Your original messages stay "
                       "visible in the chat.");
        card = addSection(2, "History");
        m_archivedOpen = button("Open");
        m_archivedOpen->setObjectName("archivedChatsOpen");
        m_archivedOpen->setAccessibleName("Open archived chats");
        m_archivedRow = addRow(card, 2, "Archived chats",
                               "Chats you archived from Recents. Restore them or delete them here.", m_archivedOpen);
        m_archivedCount = label("", "settingsValue");
        m_archivedCount->setWordWrap(false);
        qobject_cast<QHBoxLayout*>(m_archivedRow->layout())->insertWidget(1, m_archivedCount, 0, Qt::AlignVCenter);
        connect(m_archivedOpen, &QPushButton::clicked, this, [this] {
            if (!m_store || !m_chat) return;
            ArchivedChatsDialog(m_store, m_chat, this).exec();
        });
        auto* manage = button("Open");
        manage->setAccessibleName("Open Storage & privacy");
        addRow(card, 2, "Export or delete chats",
               "Save every conversation to JSON, or remove them all, from Storage & privacy.", manage);
        connect(manage, &QPushButton::clicked, this, [this] { selectCategory(4); });
    }

    // ── Runtime ─────────────────────────────────────────────────────────────
    {
        auto* card = addSection(3, "Inference");
        m_engineOverride = new ComboBox;
        m_engineOverride->setAccessibleName("Default inference engine");
        m_engineOverride->addItems({"Auto (detect hardware)", "Local (vLLM)", "Local (llama.cpp)"});
        m_engineOverride->setMinimumWidth(200);
        addRow(card, 3, "Default inference engine",
               "Auto chooses a compatible engine for your model and hardware.", m_engineOverride);
        m_contextSize = new ComboBox;
        m_contextSize->setAccessibleName("Context size");
        m_contextSize->addItem("Automatic", 0);
        for (const int tokens : {4096, 8192, 16384, 32768, 65536, 131072})
            m_contextSize->addItem(QString("%1K tokens").arg(tokens / 1024), tokens);
        m_contextSize->setMinimumWidth(200);
        addRow(card, 3, "Context size",
               "How much text a model can read at once. A larger size uses more memory.", m_contextSize);
        addCardHint(3, "Both apply to the next model you load. Automatic uses 8K tokens for GGUF models, and what the "
                       "server chooses for vLLM and Ollama. A model never gets more than it was trained for.");
        addCardHint(3, "Your current model keeps its engine and size. "
                       "Per-model overrides, including torch and Ollama, live in Conversation → Model "
                       "settings.");
        card = addSection(3, "Graphics card");
        auto* gpuBlock = addBlock(card, 3);
        m_graphicsCard = new GraphicsCardView;
        gpuBlock->addWidget(m_graphicsCard);
        m_searchIndex.append({3, "Graphics card", "gpu vulkan cuda nvidia amd radeon intel arc vram", gpuBlock->parentWidget()});
        m_useGpu = new ToggleSwitch("", this);
        m_useGpu->setObjectName("useGpuToggle");
        m_useGpu->setAccessibleName("Use the graphics card");
        auto* gpuRow = addRow(card, 3, "Use the graphics card",
                              "Turn this off if models fail to load or replies look wrong. It applies to the next GGUF "
                              "model you load.", m_useGpu);
        gpuRow->setEnabled(false);   // until a card is known
        connect(m_graphicsCard, &GraphicsCardView::cardAvailable, gpuRow, &QWidget::setEnabled);
        connect(m_useGpu, &QCheckBox::toggled, m_graphicsCard, &GraphicsCardView::setUseGpu);
        card = addSection(3, "Local runtime");
        auto* setup = button("Set up runtime");
        setup->setObjectName("openRuntimeSetup");
        addRow(card, 3, "Runtime setup",
               "Review your hardware and optional downloads for Transformers, training and Knowledge.", setup);
        connect(setup, &QPushButton::clicked, this, [this] {
            showRuntimeSetup(this);
        });
        auto* details = button("View diagnostics");
        addRow(card, 3, "Runtime details",
               "Check backend connectivity, installed engines and detected hardware.", details);
        connect(details, &QPushButton::clicked, this, [this] { selectCategory(6); });
        auto* packages = button("Manage packages");
        addRow(card, 3, "Optional runtime packages",
               "Install llama.cpp, PyTorch and other engines into Magnite Space's own packages folder.",
               packages);
        connect(packages, &QPushButton::clicked, this, [this] { selectCategory(6); });
    }

    // ── Storage & privacy: three tabs, each a column of sections ──────────────
    {
        auto* page = m_columns[4];
        m_storageTabs = new SegmentedTabBar(this);
        m_storageTabs->setObjectName("storageTabs");
        m_storageTabs->setAccessibleName("Storage & privacy sections");
        m_storageTabs->setProperty("compact", true);
        m_storageTabs->setFixedHeight(30);
        for (const auto& name : kStorageTabs)
            m_storageTabs->addTab(QString(name).replace("&", "&&"));   // "&" would mark a shortcut key
        page->addWidget(m_storageTabs, 0, Qt::AlignLeft);
        page->addSpacing(18);
        for (int i = 0; i < kStorageTabs.size(); ++i) {
            auto* pane = new QWidget;
            auto* paneBody = new QVBoxLayout(pane);
            paneBody->setContentsMargins(0, 0, 0, 0);
            paneBody->setSpacing(0);
            page->addWidget(pane);
            pane->setVisible(i == 0);   // hidden panes take no space; once parented, or it would open as a window
            m_storagePanes << pane;
        }
        connect(m_storageTabs, &QTabBar::currentChanged, this, [this](int index) { selectStorageTab(index); });
        // Each tab's sections are built by pointing the page's column at that tab's pane.
        auto into = [this](int tab) { m_columns[4] = qobject_cast<QVBoxLayout*>(m_storagePanes[tab]->layout()); };

        into(0);
        auto* column = m_columns[4];
        auto* heading = label("Storage", "settingsSectionTitle");
        column->addWidget(heading);
        column->addSpacing(10);
        m_searchIndex.append({4, "Storage", "disk space usage free", heading});
        m_storageInfo = new StorageSummary;
        column->addWidget(m_storageInfo);
        auto* card = addSection(4, "Data folder");
        auto* data = addBlock(card, 4, "Active data folder",
                              "Chats, datasets, adapters and settings live here. A new folder takes effect "
                              "after a restart; existing data is not moved. MAGNITE_HOME, when set, takes "
                              "precedence.");
        m_effectivePath = label("", "settingsPath");
        m_effectivePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
        data->addWidget(m_effectivePath);
        m_dataDir = new QLineEdit;
        m_dataDir->setObjectName("settingsDataDirectory");
        m_dataDir->setAccessibleName("Data directory");
        m_dataDir->setPlaceholderText("Move to another folder…");
        auto* paths = new QHBoxLayout;
        paths->setSpacing(8);
        paths->addWidget(m_dataDir, 1);
        auto* browse = button("Browse…");
        auto* open = button("Open");
        m_storageSave = button("Save", "primaryBtn");
        m_storageSave->setObjectName("settingsStorageSave");
        m_storageSave->setProperty("primary", true);
        paths->addWidget(browse);
        paths->addWidget(m_storageSave);
        paths->addSpacing(8);
        paths->addWidget(open);
        data->addLayout(paths);
        connect(browse, &QPushButton::clicked, this, &SettingsPanel::onBrowseDataDir);
        connect(open, &QPushButton::clicked, this, [this] {
            if (!m_activeDataPath.isEmpty() &&
                !QDesktopServices::openUrl(QUrl::fromLocalFile(m_activeDataPath)))
                setStatus("Could not open the data directory.");
        });
        connect(m_storageSave, &QPushButton::clicked, this, &SettingsPanel::onSave);

        card = addSection(4, "Model files");
        auto* cacheBlock = addBlock(card, 4, "Hugging Face model cache",
                                    "Shared with other apps; it may be outside the data folder.");
        auto* cacheRow = new QHBoxLayout;
        cacheRow->setSpacing(12);
        m_cachePath = label("Connect to the local service to resolve the shared model cache.", "settingsPath");
        m_cachePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
        cacheRow->addWidget(m_cachePath, 1);
        auto* cache = button("Open folder");
        cache->setAccessibleName("Open cache folder");
        cacheRow->addWidget(cache, 0, Qt::AlignVCenter);
        cacheBlock->addLayout(cacheRow);
        connect(cache, &QPushButton::clicked, this, [this] {
            if (m_cacheDirectory.isEmpty()) {
                setStatus("The cache path is not available yet.");
                return;
            }
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(m_cacheDirectory)))
                setStatus("Could not open the cache folder.");
        });
        auto* models = button("Manage models");
        addRow(card, 4, "Downloaded models", "Review and remove model files one by one in the Library.",
               models);
        connect(models, &QPushButton::clicked, this, &SettingsPanel::modelsRequested);
        auto* review = button("Review files");
        review->setObjectName("deviceFilesOpen");
        addRow(card, 4, "Files on this device",
               "Models and datasets found elsewhere on this computer, and cache leftovers you can delete.",
               review);
        connect(review, &QPushButton::clicked, this, [this] { selectStorageTab(kFilesTab); });

        into(kFilesTab);
        m_columns[4]->addWidget(label("Files on this device", "settingsSectionTitle"));
        m_columns[4]->addSpacing(10);
        m_deviceFiles = new DeviceFilesView(m_client, this);
        m_columns[4]->addWidget(m_deviceFiles);
        m_searchIndex.append({4, "Files on this device",
                              "scan leftovers partial downloads linked models datasets folders", m_deviceFiles});
        connect(m_deviceFiles, &DeviceFilesView::setupRequested, this, [this](const QString& path) {
            auto* dialog = new DatasetImportDialog(m_client, nullptr, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(dialog, &DatasetImportDialog::imported, this, [this] { m_deviceFiles->refresh(); });
            dialog->openLink(path);
        });

        into(2);
        card = addSection(4, "Hugging Face account");
        auto* hub = addBlock(card, 4);
        m_hubStatus = label("Connect to the local service to check your Hugging Face account.", "settingsRowTitle");
        m_hubStatus->setObjectName("hubAccountStatus");
        m_hubStatus->setAccessibleName("Hugging Face account status");
        hub->addWidget(m_hubStatus);
        m_hubEntry = new QWidget;
        {
            auto* entry = new QHBoxLayout(m_hubEntry);
            entry->setContentsMargins(0, 0, 0, 0);
            entry->setSpacing(8);
            m_hubToken = new QLineEdit;
            m_hubToken->setObjectName("hubAccountToken");
            m_hubToken->setAccessibleName("Hugging Face access token");
            m_hubToken->setPlaceholderText("Paste an access token (hf_…)");
            m_hubToken->setEchoMode(QLineEdit::Password);
            m_hubToken->setMaxLength(512);
            entry->addWidget(m_hubToken, 1);
            m_hubSignIn = button("Sign in", "primaryBtn");
            m_hubSignIn->setObjectName("hubAccountSignIn");
            entry->addWidget(m_hubSignIn);
            m_hubCreate = button("Create a token");
            m_hubCreate->setObjectName("hubAccountCreateToken");
            connect(m_hubCreate, &QPushButton::clicked, this, [] {
                QDesktopServices::openUrl(QUrl("https://huggingface.co/settings/tokens"));
            });
            entry->addWidget(m_hubCreate);
        }
        hub->addWidget(m_hubEntry);
        connect(m_hubSignIn, &QPushButton::clicked, this, &SettingsPanel::hubSignIn);
        connect(m_hubToken, &QLineEdit::returnPressed, this, &SettingsPanel::hubSignIn);
        m_hubSignOut = button("Sign out");
        m_hubSignOut->setObjectName("hubAccountSignOut");
        m_hubSignOut->hide();
        connect(m_hubSignOut, &QPushButton::clicked, this, &SettingsPanel::hubSignOut);
        hub->addWidget(m_hubSignOut, 0, Qt::AlignLeft);
        addCardHint(4, "Signing in raises download rate limits and allows gated models once you accept "
                       "their license on huggingface.co. A read-only token is enough. It is kept in " +
                           HubCredentials::storeName() + ", never in Magnite Space's files.");

        card = addSection(4, "Chats");
        auto* exportButton = button("Export JSON");
        exportButton->setObjectName("exportAllChats");
        auto* exportRow = addRow(card, 4, "Export chats",
                                 "Save messages, branches and chat metadata to one JSON file.", exportButton);
        m_chatCount = label("", "settingsValue");
        m_chatCount->setWordWrap(false);
        qobject_cast<QHBoxLayout*>(exportRow->layout())->insertWidget(1, m_chatCount, 0, Qt::AlignVCenter);
        connect(exportButton, &QPushButton::clicked, this, &SettingsPanel::exportChats);
        m_deleteChats = button("Delete chats…", "destructiveBtn");
        m_deleteChats->setObjectName("deleteAllChats");
        addRow(card, 4, "Delete all chats",
               "Permanently remove saved conversations, archived ones too. Other workspace data stays in place.",
               m_deleteChats);
        connect(m_deleteChats, &QPushButton::clicked, this, &SettingsPanel::deleteChats);
        addCardHint(4, "Local by default: inference and training run on this computer. Hub search, "
                       "downloads and update checks use the internet.");
        m_columns[4] = page;
    }

    // ── Profile ─────────────────────────────────────────────────────────────
    {
        auto* profile = m_columns[kProfilePage];
        auto* card = new QFrame;
        card->setObjectName("settingsStorageOverview");
        auto* body = new QHBoxLayout(card);
        body->setContentsMargins(20, 18, 20, 18);
        body->setSpacing(16);
        m_profileAvatar = new QLabel;
        m_profileAvatar->setObjectName("settingsProfileAvatar");
        m_profileAvatar->setFixedSize(52, 52);
        m_profileAvatar->setAlignment(Qt::AlignCenter);
        m_profileAvatar->setAccessibleName("Profile");
        body->addWidget(m_profileAvatar, 0, Qt::AlignTop);
        auto* copy = new QVBoxLayout;
        copy->setSpacing(4);
        m_profileTitle = label("Your workspace", "settingsStorageTotal");
        copy->addWidget(m_profileTitle);
        m_profileSince = label("Everything below is counted from this computer.", "settingsHint");
        copy->addWidget(m_profileSince);
        // Actions sit under the name so the card fits the narrow Settings window at every text size.
        auto* actions = new QHBoxLayout;
        actions->setContentsMargins(0, 8, 0, 0);
        actions->setSpacing(8);
        auto* editName = button("Edit name");
        connect(editName, &QPushButton::clicked, this, [this] {
            selectCategory(0);
            m_profileName->setFocus();
        });
        actions->addWidget(editName);
        auto* refresh = button("Refresh");
        refresh->setObjectName("profileRefresh");
        connect(refresh, &QPushButton::clicked, this, &SettingsPanel::refreshProfile);
        actions->addWidget(refresh);
        actions->addStretch();
        copy->addLayout(actions);
        body->addLayout(copy, 1);
        profile->addWidget(card);
        profile->addSpacing(22);
        profile->addWidget(label("Your work", "settingsSectionTitle"));
        profile->addSpacing(10);
        struct Stat { const char *key, *title, *icon; };
        const Stat stats[] = {{"models", "Models", "box"},           {"adapters", "Adapters", "layers"},
                              {"training", "Training runs", "chart-line"}, {"datasets", "Datasets", "file-text"},
                              {"knowledge", "Knowledge documents", "database"}, {"blueprints", "Blueprints", "workflow"},
                              {"tasks", "Tool tasks", "cpu"},       {"conversations", "Conversations", "message-circle"}};
        auto* grid = new QGridLayout;
        grid->setSpacing(10);
        int index = 0;
        for (const auto& stat : stats) {
            const QString key = stat.key;
            if (!Features::blueprintsAndTools && (key == "blueprints" || key == "tasks"))
                continue; // Not part of this build.
            auto* tile = new QFrame;
            tile->setObjectName("settingsMetric");
            tile->setProperty("profileStat", stat.key);
            auto* l = new QVBoxLayout(tile);
            l->setContentsMargins(16, 14, 16, 14);
            l->setSpacing(4);
            auto* head = new QHBoxLayout;
            head->setSpacing(7);
            auto* icon = new QLabel;
            icon->setProperty("themeIcon", stat.icon);
            icon->setPixmap(Theme::coloredIcon(stat.icon, QColor(Theme::textSecondary()), 14).pixmap(14, 14));
            head->addWidget(icon);
            head->addWidget(label(stat.title, "settingsHint"), 1);
            l->addLayout(head);
            // A short number on one line; see LineLabel.
            auto* value = new LineLabel("—");
            value->setObjectName("settingsProfileValue");
            value->setTextFormat(Qt::PlainText);
            value->setAccessibleName(stat.title);
            m_statValues.insert(stat.key, value);
            l->addWidget(value);
            auto* detail = label(" ", "settingsHint");
            m_statDetails.insert(stat.key, detail);
            l->addWidget(detail);
            grid->addWidget(tile, index / 2, index % 2);
            ++index;
        }
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        profile->addLayout(grid);
        profile->addSpacing(10);
        m_profileStatus = label("Counts come from data stored on this computer. Nothing leaves your device.",
                                "settingsCardHint");
        profile->addWidget(m_profileStatus);
    }

    // ── Notifications ───────────────────────────────────────────────────────
    {
        auto* card = addSection(5, "Desktop notifications");
        m_trainingNotice = new ToggleSwitch("", this);
        m_trainingNotice->setAccessibleName("Training notifications");
        addRow(card, 5, "Training finished or failed", "Know when a run completes or needs attention.",
               m_trainingNotice);
        m_downloadNotice = new ToggleSwitch("", this);
        m_downloadNotice->setAccessibleName("Download notifications");
        addRow(card, 5, "Download finished or failed",
               "Know when a model is ready or a download needs attention.", m_downloadNotice);
        m_sound = new ToggleSwitch("", this);
        m_sound->setAccessibleName("Notification sound");
        addRow(card, 5, "Notification sound", "Allow an alert sound with completion notifications.", m_sound);
        auto* test = button("Send test");
        test->setAccessibleName("Test notification");
        addRow(card, 5, "Test notification", "Check that your system shows Magnite Space notifications.",
               test);
        connect(test, &QPushButton::clicked, this, &SettingsPanel::notificationPreviewRequested);
        addCardHint(5, "Desktop notifications appear while Magnite Space is in the background and your "
                       "system allows them. They contain no prompts, responses or document content.");
        card = addSection(5, "In-app notifications");
        m_inAppNotice = new ToggleSwitch("", this);
        m_inAppNotice->setObjectName("inAppNoticeToggle");
        m_inAppNotice->setAccessibleName("In-app notifications");
        addRow(card, 5, "Completion toasts",
               "Show a toast when a model loads or a download finishes while Magnite Space is in front. "
               "Problems are always shown.",
               m_inAppNotice);
    }

    // ── Diagnostics ─────────────────────────────────────────────────────────
    {
        auto* card = addSection(6, "System");
        auto* block = addBlock(card, 6);
        m_diagnostics = new DiagnosticsSummary;
        m_diagnostics->setInstallHandlers([this](const QJsonObject& package) { installPackage(package); },
                                          [this] { cancelInstall(); });
        m_diagnostics->setRestartHandler([this] { emit restartRequested(); });
        connect(this, &SettingsPanel::runtimeMessage, this, &SettingsPanel::setStatus);
        m_installPoll = new QTimer(this);
        m_installPoll->setInterval(1500);
        connect(m_installPoll, &QTimer::timeout, this, &SettingsPanel::pollInstall);
        block->addWidget(m_diagnostics);
        auto* refresh = button("Refresh details");
        block->addWidget(refresh, 0, Qt::AlignLeft);
        connect(refresh, &QPushButton::clicked, this, &SettingsPanel::refreshDetails);
        m_searchIndex.append({6, "Runtime packages", "install llama.cpp vLLM torch PEFT engines", block->parentWidget()});
        card = addSection(6, "Troubleshooting");
        auto* report = button("Review report");
        addRow(card, 6, "Diagnostic summary",
               "Review app and runtime details before saving a report. Personal paths and credentials "
               "are omitted.",
               report);
        connect(report, &QPushButton::clicked, this, &SettingsPanel::reviewReport);
        auto* logs = button("View logs");
        addRow(card, 6, "Local logs",
               "Inspect backend messages locally. Logs may contain model names and personal file paths.",
               logs);
        connect(logs, &QPushButton::clicked, this, &SettingsPanel::viewLogs);
        auto* copyVersion = button("Copy");
        copyVersion->setObjectName("copyVersionDetails");
        copyVersion->setAccessibleName("Copy version details");
        addRow(card, 6, "Version details",
               "Copy the app, backend, system and Qt versions to paste into a bug report.", copyVersion);
        connect(copyVersion, &QPushButton::clicked, this, &SettingsPanel::copyVersionDetails);
    }

    // ── Updates ─────────────────────────────────────────────────────────────
    {
        auto* card = addSection(7, "Magnite Space");
        auto* block = addBlock(card, 7);
        block->setSpacing(12);
        block->addWidget(signature(true));
        auto* channel = label("Preview channel", "settingsValue");
        block->addWidget(channel);
        m_updateStatus = label("Check for a new preview release.", "updateStatus");
        block->addWidget(m_updateStatus);
        auto* buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        m_updateCheck = button("Check for updates");
        m_updateDownload = button("Download update", "primaryBtn");
        m_updateInstall = button("Restart to install", "primaryBtn");
        m_updateCancel = button("Cancel download");
        for (auto* control : {m_updateCheck, m_updateDownload, m_updateInstall, m_updateCancel}) {
            buttons->addWidget(control);
            control->setEnabled(false);
            // Only the action for the current update state shows (see setUpdateManager).
            control->setVisible(control == m_updateCheck);
        }
        buttons->addStretch();
        block->addLayout(buttons);
        m_searchIndex.append({7, "Check for updates", "version release download install", block->parentWidget()});
        addCardHint(7, "Updates replace the app and bundled runtime. Your models and application data stay "
                       "in place. Installation waits while the backend has active work.");
        card = addSection(7, "Preferences");
        m_automatic = new ToggleSwitch("", this);
        m_automatic->setAccessibleName("Check for updates on startup");
        addRow(card, 7, "Check on startup", "Look for new preview releases when Magnite Space opens.",
               m_automatic);
        card = addSection(7, "Links");
        const QString repository = "https://github.com/" + QStringLiteral(MAGNITE_RELEASE_REPOSITORY);
        auto* notes = button("Open");
        notes->setAccessibleName("Release notes");
        addRow(card, 7, "Release notes", "See what changed in each preview release.", notes);
        connect(notes, &QPushButton::clicked, this,
                [repository] { QDesktopServices::openUrl(QUrl(repository + "/releases")); });
        auto* issue = button("Open");
        issue->setAccessibleName("Report an issue");
        addRow(card, 7, "Report an issue",
               "Open a new issue on GitHub. Copy version details from Diagnostics to include them.", issue);
        connect(issue, &QPushButton::clicked, this,
                [repository] { QDesktopServices::openUrl(QUrl(repository + "/issues/new")); });
    }
    for (auto* column : m_columns)
        column->addStretch();
    m_pageEffect = new QGraphicsOpacityEffect(m_pages);
    m_pages->setGraphicsEffect(m_pageEffect);
    m_pageEffect->setOpacity(1);
    m_pageMotion = new MotionValue(this, [this](qreal value) {
        m_pageEffect->setOpacity(value);
        // Off at rest: Qt misplaces a widget with an effect when its window is rendered into a painter (--film).
        m_pageEffect->setEnabled(value < 1);
    });
    m_pageMotion->snap(1);
    loadFromSettings();
    for (auto* combo : {m_theme, m_scale, m_chatWidth, m_sendKey, m_meterStyle, m_autoCompact, m_engineOverride, m_contextSize})
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this] { saveImmediate(); });
    for (auto* control : {m_grid, m_reducedMotion, m_startMaximized, m_trainingNotice, m_downloadNotice,
                          m_sound, m_automatic, m_inAppNotice, m_confirmChatDelete, m_useGpu})
        connect(control, &QCheckBox::toggled, this, [this] { saveImmediate(); });
    connect(m_profileName, &QLineEdit::editingFinished, this, [this] {
        Greeting::setUserName(m_profileName->text());
        m_profileName->setText(Greeting::userName());
        emit settingsChanged();
    });
    connect(m_dataDir, &QLineEdit::textChanged, this, [this] {
        if (m_loading)
            return;
        m_storageSave->setEnabled(true);
        setStatus("You have an unsaved data directory change.");
    });
    selectCategory(0);
}
void SettingsPanel::runSearch(const QString& query) {
    m_resultButtons.clear();
    while (auto* item = m_resultsBody->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    const QStringList words = query.simplified().split(' ', Qt::SkipEmptyParts);
    m_categoryList->setVisible(words.isEmpty());
    m_results->setVisible(!words.isEmpty());
    if (words.isEmpty())
        return;
    int lastPage = -1;
    // Page names match too, so "storage" finds the page as well as its rows.
    QList<SearchEntry> entries;
    for (int page : kNavigation)
        if (page >= 0) {
            for (const auto& entry : m_searchIndex)
                if (entry.page == page)
                    entries << entry;
        }
    for (const auto& entry : entries) {
        const QString haystack = entry.title + ' ' + entry.text + ' ' + titles[entry.page];
        bool all = true;
        for (const auto& word : words)
            all = all && haystack.contains(word, Qt::CaseInsensitive);
        if (!all || m_resultButtons.size() >= 14)
            continue;
        if (entry.page != lastPage) {
            if (lastPage >= 0)
                m_resultsBody->addSpacing(10);
            m_resultsBody->addWidget(label(titles[entry.page], "settingsNavGroup"));
            m_resultsBody->addSpacing(2);
            lastPage = entry.page;
        }
        auto* item = button(QString(entry.title).replace("&", "&&"), "settingsSearchResult");
        item->setFlat(true);
        item->setProperty("leftAligned", true);
        item->setAccessibleName(entry.title + ", " + titles[entry.page]);
        item->setToolTip(entry.text);
        m_resultsBody->addWidget(item);
        m_resultButtons << item;
        connect(item, &QPushButton::clicked, this, [this, entry] { openSearchResult(entry); });
    }
    if (m_resultButtons.isEmpty())
        m_resultsBody->addWidget(label("No settings match “" + query.simplified() + "”.", "settingsHint"));
}
void SettingsPanel::openSearchResult(const SearchEntry& entry) {
    selectCategory(entry.page);
    for (int i = 0; i < m_storagePanes.size(); ++i)
        if (entry.target && m_storagePanes[i]->isAncestorOf(entry.target))
            selectStorageTab(i);
    QPointer<QWidget> target(entry.target);
    auto* scroll = qobject_cast<QScrollArea*>(m_pages->widget(entry.page));
    QTimer::singleShot(0, this, [target, scroll] {
        if (!target)
            return;
        if (scroll)
            scroll->ensureWidgetVisible(target, 0, 48);
        target->setProperty("searchHit", true);
        repolish(target);
        QTimer::singleShot(1400, target, [target] {
            if (!target)
                return;
            target->setProperty("searchHit", false);
            repolish(target);
        });
    });
}
bool SettingsPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_search && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape && !m_search->text().isEmpty()) {
            m_search->clear();
            return true;   // the first Escape clears the search; the next one closes Settings
        }
        if (key->key() == Qt::Key_Down && !m_resultButtons.isEmpty()) {
            m_resultButtons.first()->setFocus(Qt::TabFocusReason);
            return true;
        }
    }
    return BasePanel::eventFilter(watched, event);
}
void SettingsPanel::copyVersionDetails() {
    QStringList lines{"Magnite Space " + QCoreApplication::applicationVersion(),
                      "Qt " + QString::fromLatin1(qVersion()),
                      "OS " + QSysInfo::prettyProductName() + " (" + QSysInfo::currentCpuArchitecture() + ")"};
    if (!m_info.isEmpty()) {
        lines << "Backend " + m_info["version"].toString();
        if (!m_info["python"].toString().isEmpty())
            lines << "Python " + m_info["python"].toString();
    } else
        lines << "Backend not connected";
    QApplication::clipboard()->setText(lines.join('\n'));
    setStatus("Version details copied to the clipboard.");
}

void SettingsPanel::loadFromSettings() {
    m_loading = true;
    QSettings s;
    s.remove("hosted/apiKey");
    s.remove("hosted/endpoint");
    m_engineOverride->setCurrentIndex(qBound(0, s.value("engine/override", 0).toInt(), 2));
    m_useGpu->setChecked(s.value("engine/useGpu", true).toBool());
    m_graphicsCard->setUseGpu(m_useGpu->isChecked());   // a switch that did not change sends no signal
    m_contextSize->setCurrentIndex(qMax(0, m_contextSize->findData(s.value("engine/contextSize", 0).toInt())));
    m_dataDir->setText(s.value("storage/dataDir").toString());
    m_profileName->setText(Greeting::userName());
    m_grid->setChecked(s.value("appearance/studio3Ambient", true).toBool());
    m_reducedMotion->setChecked(s.value("appearance/studio3ReducedMotion", false).toBool());
    m_startMaximized->setChecked(s.value("appearance/startMaximized", true).toBool());
    m_theme->setCurrentIndex(qMax(
        0, m_theme->findData(s.value("appearance/themeMode", Theme::isDark() ? "dark" : "light"))));
    m_scale->setCurrentIndex(qBound(0, s.value("appearance/interfaceSize", 1).toInt(), 2));
    m_chatWidth->setCurrentIndex(s.value("chat/width").toString() == "full" ? 1 : 0);
    m_sendKey->setCurrentIndex(s.value("chat/sendKey", "enter") == "modified" ? 1 : 0);
    const auto style = ContextMeterLogic::styleKey(
        ContextMeterLogic::parseStyle(s.value("chat/meterStyle").toString()));
    m_meterStyle->setCurrentIndex(qMax(0, m_meterStyle->findData(style)));
    m_autoCompact->setCurrentIndex(
        qMax(0, m_autoCompact->findData(
                    ContextMeterLogic::parseAutoCompact(s.value("chat/autoCompactPercent")))));
    m_trainingNotice->setChecked(s.value("notifications/training", true).toBool());
    m_downloadNotice->setChecked(s.value("notifications/downloads", true).toBool());
    m_sound->setChecked(s.value("notifications/sound", false).toBool());
    m_automatic->setChecked(s.value("updates/checkOnStartup", true).toBool());
    m_inAppNotice->setChecked(s.value("notifications/inApp", true).toBool());
    m_confirmChatDelete->setChecked(s.value("chat/confirmDelete", true).toBool());
    m_loading = false;
    m_storageSave->setEnabled(false);
}
void SettingsPanel::saveImmediate() {
    if (m_loading)
        return;
    QSettings s;
    s.setValue("appearance/themeMode", m_theme->currentData());
    s.setValue("appearance/interfaceSize", m_scale->currentIndex());
    s.setValue("appearance/studio3Ambient", m_grid->isChecked());
    s.setValue("appearance/studio3ReducedMotion", m_reducedMotion->isChecked());
    s.setValue("appearance/startMaximized", m_startMaximized->isChecked());
    s.setValue("chat/width", m_chatWidth->currentData());
    s.setValue("chat/sendKey", m_sendKey->currentData());
    s.setValue("chat/meterStyle", m_meterStyle->currentData());
    s.setValue("chat/autoCompactPercent", m_autoCompact->currentData());
    s.setValue("notifications/training", m_trainingNotice->isChecked());
    s.setValue("notifications/downloads", m_downloadNotice->isChecked());
    s.setValue("notifications/sound", m_sound->isChecked());
    s.setValue("updates/checkOnStartup", m_automatic->isChecked());
    s.setValue("notifications/inApp", m_inAppNotice->isChecked());
    s.setValue("chat/confirmDelete", m_confirmChatDelete->isChecked());
    s.setValue("engine/override", m_engineOverride->currentIndex());
    s.setValue("engine/contextSize", m_contextSize->currentData());
    s.setValue("engine/useGpu", m_useGpu->isChecked());
    s.sync();
    if (MotionValue::reduced())
        m_pageMotion->snap(1);
    Theme::applyPreferences(true);
    refreshNavigation();
    setStatus(s.status() == QSettings::NoError
                  ? "Preferences saved on this device."
                  : "Could not save preferences. Check your settings file permissions.");
    emit settingsChanged();
}
void SettingsPanel::onSave() {
    const QString path = m_dataDir->text().trimmed();
    if (!path.isEmpty() &&
        (!QDir::isAbsolutePath(path) || (QFileInfo::exists(path) && !QFileInfo(path).isDir()))) {
        setStatus("Choose an absolute directory path, or leave it empty for the default.");
        m_dataDir->setFocus();
        return;
    }
    QSettings s;
    s.setValue("storage/dataDir", path);
    s.sync();
    if (s.status() != QSettings::NoError) {
        setStatus("Could not save the data directory.");
        return;
    }
    m_storageSave->setEnabled(false);
    setStatus("Saved. Storage changes apply after restart; existing data is not moved.");
    emit settingsChanged();
}
void SettingsPanel::onBrowseDataDir() {
    const QString path = QFileDialog::getExistingDirectory(
        this, "Select data directory",
        m_dataDir->text().isEmpty() ? m_activeDataPath : m_dataDir->text());
    if (!path.isEmpty())
        m_dataDir->setText(path);
}
void SettingsPanel::setStatus(const QString& text) {
    m_statusLabel->setText(text);
    m_statusLabel->setAccessibleDescription(text);
}
void SettingsPanel::selectStorageTab(int index) {
    if (index < 0 || index >= m_storagePanes.size())
        return;
    if (m_storageTabs->currentIndex() != index)
        m_storageTabs->setCurrentIndex(index);   // its currentChanged comes back here and finds nothing to do
    for (int i = 0; i < m_storagePanes.size(); ++i)
        m_storagePanes[i]->setVisible(i == index);
    if (index == kFilesTab)
        m_deviceFiles->refresh();
}
void SettingsPanel::selectCategory(int index) {
    if (index < 0 || index >= titles.size())
        return;
    const bool change = index != m_pages->currentIndex();
    m_pages->setCurrentIndex(index);
    m_title->setText(titles[index]);
    m_pages->setAccessibleName(titles[index]);
    refreshNavigation();
    if (change && isVisible()) {
        m_pageMotion->snap(.86);
        m_pageMotion->to(1, true, Theme::motionFastMs());
    }
    if (index == 4 || index == 6)
        refreshDetails();
    if (index == kProfilePage)
        refreshProfile();
}
void SettingsPanel::refreshNavigation() {
    for (int i = 0; i < 3; ++i)
        if (auto* choice = findChild<QPushButton*>("themeChoice" + QString::number(i)))
            choice->setChecked(i == m_theme->currentIndex());
    for (int i = 0; i < m_navigation.size(); ++i) {
        auto* item = m_navigation[i];
        if (!item)
            continue;
        item->setChecked(i == m_pages->currentIndex());
        item->setIcon(Theme::coloredIcon(
            icons[i],
            QColor(i == m_pages->currentIndex() ? Theme::accentLabel() : Theme::textSecondary()),
            16));
    }
    if (auto* reset = findChild<QPushButton*>("resetPreferencesButton"))
        reset->setIcon(Theme::coloredIcon("rotate-ccw", QColor(Theme::textSecondary()), 14));
    if (auto* search = dynamic_cast<SearchField*>(m_search))
        search->refreshIcon();
}
void SettingsPanel::showEvent(QShowEvent* event) {
    BasePanel::showEvent(event);
    if (!m_profileName->hasFocus())
        m_profileName->setText(Greeting::userName());
    {
        QSignalBlocker block(m_theme);
        m_theme->setCurrentIndex(
            qMax(0, m_theme->findData(QSettings().value("appearance/themeMode",
                                                        Theme::isDark() ? "dark" : "light"))));
    }
    refreshNavigation();
    refreshDetails();
}
void SettingsPanel::setBackendClient(BackendClient* client) {
    m_client = client;
    m_deviceFiles->setClient(client);
    if (client) {
        connect(client, &BackendClient::baseUrlChanged, this, [this] {
            ++m_packageRevision;
            ++m_jobRevision;
            m_startingJob = {};
            if (m_client->isReady()) m_restarting = false;
            m_installPoll->stop();
            m_installPolling = false;
        });
    }
}
void SettingsPanel::setChatContext(ChatStore* store, ChatPanel* chat) {
    m_store = store;
    m_chat = chat;
    auto update = [this] {
        m_chatCount->setText(QString::number(m_store->count()) + " saved conversations");
        m_deleteChats->setEnabled(!m_chat->isBusy() && m_store->count() > 0);
        m_archivedCount->setText(QString::number(m_store->archived().size()));
    };
    connect(store, &ChatStore::changed, this, update);
    connect(chat, &ChatPanel::busyChanged, this, [update](bool) { update(); });
    update();
    m_activeDataPath = QFileInfo(store->directory()).absolutePath();
    m_effectivePath->setText(m_activeDataPath);
}
void SettingsPanel::refreshDetails() {
    if (!m_client || !m_client->isReady()) {
        m_info = {};
        m_diagnostics->setUnavailable(
            "Local backend not connected. Details will be available once it is ready.");
        return;
    }
    if (m_detailsPending)
        return;
    m_detailsPending = true;
    m_client->get("/system/info", [this](int status, const QJsonDocument& doc) {
        if (status != 200 || !doc.isObject()) {
            m_info = {};
            m_diagnostics->setUnavailable(
                "Could not read local runtime details. Check the connection and retry.");
            return;
        }
        m_info = doc.object();
        m_diagnostics->setDetails(m_info);
    });
    refreshPackages();
    refreshGpu();
    m_deviceFiles->refresh();
    refreshHubAccount();
    m_client->get("/system/storage", [this](int status, const QJsonDocument& doc) {
        m_detailsPending = false;
        if (status != 200 || !doc.isObject()) {
            m_storageInfo->setUnavailable(
                "Could not measure storage usage. Refresh details to retry.");
            return;
        }
        const auto o = doc.object();
        m_cacheDirectory = o["model_cache"].toString();
        m_cachePath->setText(m_cacheDirectory);
        m_activeDataPath = o["data_directory"].toString();
        m_effectivePath->setText(m_activeDataPath);
        m_storageInfo->setMeasurements(o);
    });
}
void SettingsPanel::refreshProfile() {
    m_profileAvatar->setPixmap(Theme::coloredIcon("user", QColor(Theme::accentLabel()), 26).pixmap(26, 26));
    const QString name = Greeting::userName();
    m_profileTitle->setText(name.isEmpty() ? "Your workspace" : name);
    const auto count = [](qint64 n) { return QLocale().toString(n); };
    const auto set = [this](const QString& key, const QString& value, const QString& detail) {
        m_statValues[key]->setText(value);
        m_statDetails[key]->setText(detail.isEmpty() ? " " : detail);
    };
    if (m_store)
        set("conversations", count(m_store->count()), "Saved chats on this computer");
    if (!m_client || !m_client->isReady()) {
        m_profileStatus->setText("Connect to the local service to count models, runs and documents.");
        return;
    }
    if (m_profileBusy)
        return;
    m_profileBusy = true;
    QPointer<SettingsPanel> guard(this);
    m_client->get("/system/stats", [guard, count, set](int status, const QJsonDocument& doc) {
        if (!guard)
            return;
        guard->m_profileBusy = false;
        if (status != 200 || !doc.isObject()) {
            guard->m_profileStatus->setText(QString("Could not read workspace statistics (HTTP %1).").arg(status));
            return;
        }
        const auto o = doc.object();
        const QLocale locale;
        const auto plural = [](qint64 n, const QString& word) { return word + (n == 1 ? "" : "s"); };
        const auto section = [&o](const char* key) { return o[key].toObject(); };
        const auto missing = [&o](const char* key) { return !o[key].isObject(); };
        auto num = [](const QJsonObject& s, const char* key) { return s[key].toVariant().toLongLong(); };
        QStringList unavailable;
        if (missing("models")) unavailable << "models";
        else {
            const auto m = section("models");
            QStringList parts;
            if (num(m, "downloaded")) parts << QString("%1 downloaded").arg(count(num(m, "downloaded")));
            if (num(m, "imported")) parts << QString("%1 imported").arg(count(num(m, "imported")));
            if (m["size_mb"].toDouble() > 0)
                parts << locale.formattedDataSize(qint64(m["size_mb"].toDouble() * 1024 * 1024), 1,
                                                  QLocale::DataSizeTraditionalFormat);
            set("models", count(num(m, "total")), parts.join(" · "));
        }
        if (missing("adapters")) unavailable << "adapters";
        else {
            const auto a = section("adapters");
            set("adapters", count(num(a, "total")),
                num(a, "total") ? QString("%1 trained here").arg(count(num(a, "trained"))) : QString());
        }
        if (missing("training")) unavailable << "training";
        else {
            const auto t = section("training");
            QStringList parts;
            if (num(t, "runs")) parts << QString("%1 of %2 completed").arg(count(num(t, "completed")), count(num(t, "runs")));
            if (num(t, "steps")) parts << QString("%1 %2").arg(count(num(t, "steps")), plural(num(t, "steps"), "step"));
            set("training", count(num(t, "runs")), parts.join(" · "));
        }
        if (missing("datasets")) unavailable << "datasets";
        else {
            const auto d = section("datasets");
            set("datasets", count(num(d, "total")),
                num(d, "rows") ? QString("%1 %2").arg(count(num(d, "rows")), plural(num(d, "rows"), "example")) : QString());
        }
        if (missing("knowledge")) unavailable << "Knowledge";
        else {
            const auto k = section("knowledge");
            set("knowledge", count(num(k, "documents")),
                num(k, "chunks") ? QString("%1 indexed %2").arg(count(num(k, "chunks")), plural(num(k, "chunks"), "passage")) : QString());
        }
        if (!Features::blueprintsAndTools) {
            // This build has no Blueprints or Tool mode, so there is nothing to count.
        } else if (missing("blueprints")) unavailable << "Blueprints";
        else {
            const auto b = section("blueprints");
            set("blueprints", count(num(b, "blueprints")),
                num(b, "runs") ? QString("%1 workflow %2").arg(count(num(b, "runs")), plural(num(b, "runs"), "run")) : QString());
            set("tasks", count(num(b, "tool_tasks")), "Tasks in Tool mode");
        }
        const auto since = QDate::fromString(o["since"].toString().left(10), Qt::ISODate);
        guard->m_profileSince->setText(since.isValid()
            ? QString("In Magnite Space since %1 · %2").arg(locale.toString(since, "MMMM yyyy"), QCoreApplication::applicationVersion())
            : QString("A fresh workspace · %1").arg(QCoreApplication::applicationVersion()));
        guard->m_profileStatus->setText(unavailable.isEmpty()
            ? "Counts come from data stored on this computer. Nothing leaves your device."
            : "Not available right now: " + unavailable.join(", ") + ". Install the optional ML features or retry.");
    });
}
void SettingsPanel::refreshHubAccount() {
    if (!m_client || !m_client->isReady() || m_hubBusy)
        return;
    QPointer<SettingsPanel> guard(this);
    m_client->get("/system/huggingface", [guard](int status, const QJsonDocument& doc) {
        if (!guard || guard->m_hubBusy)
            return;
        guard->m_hubAccount = status == 200 && doc.isObject() ? doc.object() : QJsonObject{};
        guard->renderHubAccount();
    });
}
void SettingsPanel::renderHubAccount() {
    const QString state = m_hubAccount["status"].toString();
    const QString source = m_hubAccount["source"].toString();
    const QString name = m_hubAccount["name"].toString();
    QString text;
    if (m_hubBusy)
        text = "Checking with Hugging Face…";
    else if (state.isEmpty())
        text = "Could not check your Hugging Face account. Open Settings again to retry.";
    else if (state == "signed_out")
        text = "Not signed in. Downloads are anonymous: lower rate limits and no gated models.";
    else if (state == "invalid" || state == "unverified")
        text = m_hubAccount["detail"].toString();
    else
        text = name.isEmpty() ? "Signed in." : "Signed in as " + name + ".";
    if (!m_hubBusy && state != "signed_out" && !state.isEmpty()) {
        if (source == "environment")
            text += " The token comes from HF_TOKEN in Magnite Space's environment; change it there.";
        else if (source == "cli")
            text += " Using the Hugging Face CLI login on this computer; sign out there with hf auth logout.";
        else if (state == "invalid")
            text += " Sign in again with a new token.";
    }
    if (!m_hubBusy && m_hubAccount["role"].toString() == "write")
        text += " This token can also change your Hugging Face account; a read-only token is enough.";
    if (!m_hubNotice.isEmpty())
        text += "\n" + m_hubNotice;
    m_hubStatus->setText(text);
    const bool ready = m_client && m_client->isReady();
    // A token is asked for only when none works: signed out, or the saved one was rejected.
    const bool needsToken = source != "environment" && (state == "signed_out" || state == "invalid");
    m_hubEntry->setVisible(needsToken);
    m_hubCreate->setVisible(needsToken);
    m_hubSignIn->setEnabled(ready && !m_hubBusy);
    m_hubToken->setEnabled(!m_hubBusy);
    m_hubSignOut->setVisible(source == "app");
    m_hubSignOut->setEnabled(ready && !m_hubBusy);
}
void SettingsPanel::hubSignIn() {
    const QString token = m_hubToken->text().trimmed();
    if (token.isEmpty() || m_hubBusy || !m_client || !m_client->isReady())
        return;
    m_hubBusy = true;
    m_hubNotice.clear();
    renderHubAccount();
    QPointer<SettingsPanel> guard(this);
    m_client->put("/system/huggingface/token", QJsonObject{{"token", token}},
                  [guard, token](int status, const QJsonDocument& doc) {
        if (!guard)
            return;
        guard->m_hubBusy = false;
        if (status != 200 || !doc.isObject()) {
            const QString detail = doc.object()["detail"].toString();
            guard->m_hubNotice = detail.isEmpty()
                ? QString("Could not sign in (HTTP %1).").arg(status) : detail;
            guard->renderHubAccount();
            return;
        }
        guard->m_hubToken->clear();
        guard->m_hubAccount = doc.object();
        const auto saved = HubCredentials::save(token);
        if (!saved.ok)
            guard->m_hubNotice = "Signed in for this session only: the token could not be saved to " +
                                 HubCredentials::storeName() + " (" + saved.error +
                                 "). Sign in again after restarting.";
        guard->renderHubAccount();
    });
}
void SettingsPanel::hubSignOut() {
    if (m_hubBusy || !m_client || !m_client->isReady())
        return;
    m_hubBusy = true;
    m_hubNotice.clear();
    renderHubAccount();
    QPointer<SettingsPanel> guard(this);
    m_client->remove("/system/huggingface/token", [guard](int status, const QJsonDocument& doc) {
        if (!guard)
            return;
        guard->m_hubBusy = false;
        if (status != 200 || !doc.isObject()) {
            const QString detail = doc.object()["detail"].toString();
            guard->m_hubNotice = detail.isEmpty()
                ? QString("Could not sign out (HTTP %1).").arg(status) : detail;
            guard->renderHubAccount();
            return;
        }
        guard->m_hubAccount = doc.object();
        const auto removed = HubCredentials::remove();
        if (!removed.ok)
            guard->m_hubNotice = "Signed out, but the token could not be removed from " +
                                 HubCredentials::storeName() + " (" + removed.error + ").";
        guard->renderHubAccount();
    });
}
void SettingsPanel::refreshGpu() {
    if (!m_client || !m_client->isReady())
        return;
    m_client->get("/system/gpu", [this](int status, const QJsonDocument& doc) {
        if (status == 200 && doc.isObject())
            m_graphicsCard->setState(doc.object());
    });
}
void SettingsPanel::showGraphicsCard() {
    openSearchResult({3, {}, {}, m_graphicsCard});
}

void SettingsPanel::showRuntimeSetup(QWidget* owner, const QString& feature) {
    SettingsDetailDialog dialog(owner);
    dialog.setWindowTitle("Runtime setup");
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* view = createRuntimeSetup(false, &dialog);
    view->setFeature(feature);
    layout->addWidget(view);
    dialog.resize(660, 600);
    connect(view, &RuntimeSetup::finished, &dialog, &QDialog::accept);
    view->focusContinue();
    dialog.exec();
}

RuntimeSetup* SettingsPanel::createRuntimeSetup(bool firstLaunch, QWidget* parent) {
    auto* view = new RuntimeSetup(firstLaunch, parent);
    connect(this, &SettingsPanel::runtimeReport, view, &RuntimeSetup::setReport);
    connect(this, &SettingsPanel::runtimeJob, view, &RuntimeSetup::setJob);
    connect(this, &SettingsPanel::runtimeMessage, view, &RuntimeSetup::setMessage);
    connect(view, &RuntimeSetup::installRequested, this,
            [this, view](const QJsonObject& row) { installPackage(row, view); });
    connect(view, &RuntimeSetup::cancelRequested, this, &SettingsPanel::cancelInstall);
    connect(view, &RuntimeSetup::restartRequested, this, &SettingsPanel::restartRequested);
    if (m_client) {
        connect(m_client, &BackendClient::baseUrlChanged, view, [this, view] {
            if (m_restarting && !m_client->isReady()) {
                view->restarting();
                return;
            }
            view->probing();
            refreshPackages();
        });
        if (m_client->isReady()) refreshPackages();
    }
    return view;
}

void SettingsPanel::refreshPackages() {
    if (!m_client || !m_client->isReady())
        return;
    QPointer<SettingsPanel> guard(this);
    const int revision = ++m_packageRevision;
    m_client->get("/system/capabilities", [this, guard, revision](int status, const QJsonDocument& doc) {
        if (!guard || revision != m_packageRevision)
            return;
        if (status != 200 || !doc.object()["packages"].isArray()) {
            emit runtimeReport({});
            m_client->get("/system/packages", [this, guard, revision](int code, const QJsonDocument& fallback) {
                if (guard && revision == m_packageRevision && code == 200)
                    m_diagnostics->setPackages(fallback.object()["packages"].toArray());
            });
            return;
        }
        emit runtimeReport(doc.object());
        auto rows = doc.object()["bundles"].toArray();
        for (const auto& item : doc.object()["packages"].toArray())
            rows.append(item);
        m_diagnostics->setPackages(rows);
    });
    // A reopened setup needs the new hardware report even if the POST is still pending.
    if (!m_startingJob.isEmpty()) {
        showInstallJob(m_startingJob);
        return;
    }
    const int jobRevision = ++m_jobRevision;
    m_client->get("/system/packages/install", [this, guard, jobRevision](int status, const QJsonDocument& doc) {
        if (!guard || jobRevision != m_jobRevision || status != 200 || !doc.isObject())
            return;
        showInstallJob(doc.object());
        if (doc.object()["state"].toString() == "running")
            m_installPoll->start(); // an install started earlier is still going
    });
}
void SettingsPanel::showInstallJob(const QJsonObject& job) {
    m_diagnostics->setInstallJob(job);
    emit runtimeJob(job);
}
void SettingsPanel::installPackage(const QJsonObject& package, QWidget* owner) {
    if (!m_client || !m_client->isReady() || !m_startingJob.isEmpty())
        return;
    const QString label = package["label"].toString(), id = package["id"].toString();
    const bool bundle = package["bundle"].toBool();
    const QString action = package["action"].toString("install");
    const QString verb = action == "remove" ? "Remove" : action != "repair" ? "Install"
                         : package["state"].toString() == "outdated" ? "Update" : "Repair";
    QString size = package["size_hint"].toString();
    if (!size.isEmpty()) size[0] = size[0].toLower();   // mid-sentence, but "GB" stays "GB"
    QString description = action == "remove"
        ? "Remove this optional bundle from Magnite Space's packages folder? Your models and chats will stay in place."
        : label + " will be downloaded from the network (" + size +
              ") and added to Magnite Space's own packages folder. Your models and chats stay in place.";
    if (bundle)
        description += " The local service restarts to apply the change; Magnite Space stays open.";
    const auto endpoint = m_client->baseUrl();
    // The loading page can disappear while this nested event loop is running.
    Ui::MessageDialog confirm(owner ? owner->window() : window(), verb + " " + label + "?", description, verb);
    connect(m_client, &BackendClient::baseUrlChanged, &confirm, &QDialog::reject);
    if (owner) connect(owner, &QObject::destroyed, &confirm, &QDialog::reject);
    if (confirm.exec() != QDialog::Accepted || endpoint != m_client->baseUrl())
        return;
    beginInstall(package);
}
void SettingsPanel::installGpuTraining(QWidget* owner, const QJsonObject& row) {
    beginInstall(row);
    showRuntimeSetup(owner, "torch-cuda");
}
void SettingsPanel::beginInstall(const QJsonObject& package) {
    if (!m_client || !m_client->isReady() || !m_startingJob.isEmpty())
        return;
    const QString label = package["label"].toString(), id = package["id"].toString();
    const bool bundle = package["bundle"].toBool();
    const QString action = package["action"].toString("install");
    const auto endpoint = m_client->baseUrl();
    ++m_jobRevision;
    m_startingJob = {{"state", "starting"}, {"id", id}, {"action", action}};
    showInstallJob(m_startingJob);
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(id));
    QString path = "/system/packages/" + encoded + "/install";
    if (bundle)
        path = QString("/system/bundles/%1/%2").arg(encoded, action);
    QPointer<SettingsPanel> guard(this);
    m_client->post(path, QJsonObject{}, [this, guard, label, action, endpoint](int status, const QJsonDocument& doc) {
        if (!guard || endpoint != m_client->baseUrl())
            return;
        m_startingJob = {};
        if (status != 202 || !doc.isObject()) {
            showInstallJob({});
            const auto error = doc.object()["detail"].toString("Could not start the install.");
            setStatus(error);
            emit runtimeMessage(error);
            return;
        }
        showInstallJob(doc.object());
        m_installPoll->start();
        setStatus((action == "remove" ? "Removing " : "Installing ") + label + "…");
    });
}
void SettingsPanel::cancelInstall() {
    if (!m_client || !m_client->isReady())
        return;
    QPointer<SettingsPanel> guard(this);
    m_client->post("/system/packages/install/cancel", QJsonObject{},
                   [guard](int, const QJsonDocument&) { if (guard) guard->pollInstall(); });
}
void SettingsPanel::pollInstall() {
    if (!m_client || !m_client->isReady() || m_installPolling)
        return;
    m_installPolling = true;
    QPointer<SettingsPanel> guard(this);
    const auto endpoint = m_client->baseUrl();
    m_client->get("/system/packages/install", [this, guard, endpoint](int status, const QJsonDocument& doc) {
        if (!guard || endpoint != m_client->baseUrl())
            return;
        m_installPolling = false;
        if (status != 200 || !doc.isObject())
            return;
        const auto job = doc.object();
        const QString state = job["state"].toString();
        ++m_jobRevision;
        showInstallJob(job);
        if (state == "running")
            return;
        m_installPoll->stop();
        refreshPackages();
        if (state == "done" && job["restart_required"].toBool())
            setStatus("Restart the local service to apply the package changes.");
        else if (state == "done")
            setStatus("Installed " + job["id"].toString() + ". It is ready to use.");
        else if (state == "failed")
            setStatus("Install failed. The details are shown on the package.");
        else if (state == "cancelled")
            setStatus("Install cancelled.");
    });
}
void SettingsPanel::resetPreferences() {
    if (!Ui::confirmRemoval(
            this, "Reset preferences?",
            "Restore appearance, chat, notifications, confirmations, runtime and startup-update "
            "preferences? Your name, data directory and saved content stay in place.",
            "Reset preferences"))
        return;
    QSettings s;
    for (const auto& key :
         {"appearance/themeMode", "appearance/interfaceSize", "appearance/studio3Ambient",
          "appearance/studio3ReducedMotion", "appearance/startMaximized", "chat/width", "chat/sendKey", "chat/meterStyle",
          "chat/autoCompactPercent", "notifications/training", "notifications/downloads",
          "notifications/sound", "notifications/inApp", "chat/confirmDelete", "engine/override",
          "engine/contextSize", "engine/useGpu", "gpu/setupOffered",
          "updates/checkOnStartup"})
        s.remove(key);
    s.setValue("appearance/themeMode", "dark");
    s.sync();
    loadFromSettings();
    Theme::applyPreferences();
    refreshNavigation();
    m_pageMotion->snap(1);
    emit settingsChanged();
    setStatus("Preferences reset. Saved content and the data directory were preserved.");
}
bool SettingsPanel::writeJson(const QString& title, const QJsonObject& object) {
    const QString path =
        QFileDialog::getSaveFileName(this, title, QString(), "JSON files (*.json)");
    if (path.isEmpty())
        return false;
    QSaveFile file(path);
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        setStatus("Could not save the export: " + file.errorString());
        return false;
    }
    setStatus("Export saved to " + path);
    return true;
}
void SettingsPanel::exportChats() {
    if (!m_store || !m_chat)
        return;
    if (!m_chat->flushSave()) {
        setStatus("Could not save the current conversation. Export cancelled.");
        return;
    }
    QJsonObject object;
    QString error;
    if (!m_store->exportAll(&object, &error)) {
        setStatus("Export cancelled: " + error);
        return;
    }
    writeJson("Export all chats", object);
}
void SettingsPanel::deleteChats() {
    if (!m_store || !m_chat)
        return;
    if (m_chat->isBusy()) {
        setStatus("Wait for the current response or compaction to finish before deleting chats.");
        return;
    }
    if (!Ui::confirmRemoval(this, "Delete all chats?",
                            QString("Permanently delete %1 saved conversations, archived ones included? This cannot be "
                                    "undone. Export your chats first if you want a copy. Models, "
                                    "documents and training runs stay in place.")
                                .arg(m_store->count()),
                            "Delete all chats"))
        return;
    if (m_chat->isBusy())
        return;
    const auto chats = m_store->list() + m_store->archived();
    int removed = 0;
    for (const auto& chat : chats) {
        if (!m_chat->deleteChat(chat.id)) {
            setStatus(QString("Deleted %1 chats; could not delete the rest: %2")
                          .arg(removed)
                          .arg(m_store->lastError()));
            return;
        }
        ++removed;
    }
    setStatus(QString("Deleted %1 saved conversations.").arg(removed));
}
void SettingsPanel::showText(const QString& title, const QString& text, bool exportable) {
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.resize(620, 430);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(24, 22, 24, 22);
    auto* heading = new QHBoxLayout;
    auto *dragTitle = label(title, "settingsTitle");
    dragTitle->setProperty("windowDragRegion", true);
    heading->addWidget(dragTitle, 1);
    heading->addWidget(Ui::dialogCloseButton(&dialog));
    body->addLayout(heading);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText("Filter lines…");
    filter->setAccessibleName("Filter report or log lines");
    body->addWidget(filter);
    auto* view = new QPlainTextEdit;
    view->setReadOnly(true);
    view->setPlainText(text);
    body->addWidget(view, 1);
    connect(filter, &QLineEdit::textChanged, &dialog, [view, text](const QString& query) {
        QStringList lines;
        for (const auto& line : text.split('\n'))
            if (query.isEmpty() || line.contains(query, Qt::CaseInsensitive))
                lines << line;
        view->setPlainText(lines.join('\n'));
    });
    auto* actions = new QHBoxLayout;
    auto* copy = button("Copy visible text");
    actions->addWidget(copy);
    connect(copy, &QPushButton::clicked, &dialog,
            [view] { QApplication::clipboard()->setText(view->toPlainText()); });
    actions->addStretch();
    if (exportable) {
        auto* save = button("Save report", "primaryBtn");
        actions->addWidget(save);
        connect(save, &QPushButton::clicked, &dialog, [this, text] {
            writeJson("Save diagnostic report", QJsonDocument::fromJson(text.toUtf8()).object());
        });
    }
    auto* close = button("Close");
    actions->addWidget(close);
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    body->addLayout(actions);
    dialog.exec();
}
void SettingsPanel::reviewReport() {
    if (m_info.isEmpty()) {
        setStatus("Refresh diagnostics before creating a report.");
        return;
    }
    // Deliberately select fields. Device descriptions, paths, logs and model ids are not exported.
    QJsonObject report{{"application", QCoreApplication::applicationVersion()},
                       {"backend", m_info["version"]},
                       {"system", m_info["system"]},
                       {"architecture", m_info["architecture"]},
                       {"python", m_info["python"]},
                       {"engines", m_info["engines"]}};
    const auto device = m_info["device"].toObject();
    report["memory_kind"] = device["kind"];
    report["memory_total_bytes"] = device["total_bytes"];
    report["accelerator"] = device["accelerator"];
    showText("Review diagnostic report",
             QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented)), true);
}
void SettingsPanel::viewLogs() {
    const QString desktop =
        m_runtimeLogs ? m_runtimeLogs() : QString("No desktop runtime messages available.");
    if (!m_client || !m_client->isReady()) {
        showText("Local logs", desktop);
        return;
    }
    m_client->get("/system/logs", [this, desktop](int status, const QJsonDocument& doc) {
        if (!isVisible())
            return;
        showText("Local logs", desktop + "\n\n— vLLM runtime —\n" +
                                   (status == 200 ? doc.object()["text"].toString()
                                                  : "Could not read the vLLM log."));
    });
}
void SettingsPanel::setUpdateManager(UpdateManager* manager) {
    m_updater = manager;
    connect(m_updateCheck, &QPushButton::clicked, manager, &UpdateManager::check);
    connect(m_updateDownload, &QPushButton::clicked, manager, &UpdateManager::download);
    connect(m_updateInstall, &QPushButton::clicked, manager, &UpdateManager::installRequested);
    connect(m_updateCancel, &QPushButton::clicked, manager, &UpdateManager::cancel);
    auto refresh = [this, manager] {
        const auto state = manager->state();
        m_updateStatus->setText(manager->status());
        m_updateCheck->setEnabled(state == UpdateManager::Idle ||
                                  state == UpdateManager::Available ||
                                  state == UpdateManager::Failed);
        m_updateDownload->setVisible(state == UpdateManager::Available);
        m_updateDownload->setEnabled(state == UpdateManager::Available && manager->canInstall());
        m_updateInstall->setVisible(state == UpdateManager::Ready);
        m_updateInstall->setEnabled(state == UpdateManager::Ready && manager->canInstall());
        m_updateCancel->setVisible(state == UpdateManager::Downloading);
        m_updateCancel->setEnabled(state == UpdateManager::Downloading);
    };
    connect(manager, &UpdateManager::changed, this, refresh);
    refresh();
}

void SettingsPanel::changeEvent(QEvent* event) {
    BasePanel::changeEvent(event);
    if (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::StyleChange) {
        refreshNavigation();
        if (m_profileAvatar)
            m_profileAvatar->setPixmap(Theme::coloredIcon("user", QColor(Theme::accentLabel()), 26).pixmap(26, 26));
    }
}

void SettingsPanel::showShortcuts() {
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Keyboard shortcuts");
    dialog.resize(600, 540);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(28, 24, 28, 24);
    body->setSpacing(14);
    auto* heading = new QHBoxLayout;
    auto* copy = new QVBoxLayout;
    copy->addWidget(label("QUICK REFERENCE", "settingsEyebrow"));
    auto *dragTitle = label("Keyboard shortcuts", "settingsTitle");
    dragTitle->setProperty("windowDragRegion", true);
    copy->addWidget(dragTitle);
    heading->addLayout(copy, 1);
    heading->addWidget(Ui::dialogCloseButton(&dialog), 0, Qt::AlignTop);
    body->addLayout(heading);
    const QList<QPair<QString, QString>> shortcuts = {
        {"Open settings", Shortcuts::label(Shortcuts::settings())},
        {"New chat", Shortcuts::label(Shortcuts::newChat())},
        {"Switch workspace", Shortcuts::label(Shortcuts::workspace(0)) + " … " +
                                 Shortcuts::label(Shortcuts::workspace(5))},
        {"Open settings from sidebar", Shortcuts::label(Shortcuts::workspace(6))},
        {"Collapse sidebar", Shortcuts::label(Shortcuts::collapseSidebar())},
        {"Close a dialog", Shortcuts::label(QKeySequence(Qt::Key_Escape))},
        {"New line in a message", Shortcuts::label(Shortcuts::newLine())}};
    for (const auto& shortcut : shortcuts) {
        auto* row = new QHBoxLayout;
        row->addWidget(label(shortcut.first, "settingsRowTitle"), 1);
        auto* key = label(shortcut.second, "settingsKeycap");
        key->setAlignment(Qt::AlignCenter);
        row->addWidget(key);
        body->addLayout(row);
        line(body);
    }
    body->addStretch();
    body->addWidget(
        label("Your Chat preferences control which shortcut sends a message.", "settingsHint"));
    dialog.exec();
}

QList<SearchItem> SettingsPanel::searchItems() const {
    QList<SearchItem> items;
    for (int page = 0; page < titles.size(); ++page)
        items.append({"setting", QString("page:%1").arg(page), titles[page], tr("Settings"), {}});
    for (int i = 0; i < m_searchIndex.size(); ++i) {
        const SearchEntry& entry = m_searchIndex[i];
        if (entry.title.isEmpty() || entry.title == titles.value(entry.page)) continue;
        items.append({"setting", QString("entry:%1").arg(i), entry.title, titles.value(entry.page), entry.text});
    }
    return items;
}

void SettingsPanel::openSearchItem(const QString& id) {
    bool ok = false;
    const int n = id.section(':', 1).toInt(&ok);
    if (!ok) return;
    if (id.startsWith("page:") && n >= 0 && n < titles.size()) selectCategory(n);
    else if (id.startsWith("entry:") && n >= 0 && n < m_searchIndex.size()) openSearchResult(m_searchIndex[n]);
}
