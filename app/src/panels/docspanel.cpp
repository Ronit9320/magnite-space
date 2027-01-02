#include "panels/docspanel.h"
#include "theme.h"
#include "widgets/panelresizer.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/docscontentview.h"
#include "widgets/edgescrollbar.h"
#include "widgets/motion.h"
#include "widgets/settingswindow.h"
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {
// Topic titles take the list's width and wrap onto a second line instead of running past its edge.
void topicTitleWraps(QPushButton *button) {
    button->setProperty("wordWrap", true);
    QSizePolicy policy = button->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored);
    policy.setVerticalPolicy(QSizePolicy::Minimum);   // Fixed would cap the height at one line
    button->setSizePolicy(policy);
}
QLabel *text(const QString &value, const char *name = "docsBody") {
    auto *label = new QLabel(value);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    return label;
}
QLabel *rich(const QString &value, const char *name = "docsBody") {
    auto *label = text(value, name);
    label->setTextFormat(Qt::RichText);
    return label;
}
void transparentToMouse(QWidget *host) {
    for (auto *label : host->findChildren<QLabel *>())
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
}
QLabel *symbol(const QString &name, int size = 18) {
    auto *label = new QLabel;
    label->setObjectName("docsIcon");
    label->setProperty("themeIcon", name);
    label->setPixmap(Theme::coloredIcon(name, QColor(Theme::accentLabel()), size).pixmap(size, size));
    label->setFixedSize(size, size);
    return label;
}
QFrame *frame(const char *name) {
    auto *result = new QFrame;
    result->setObjectName(name);
    return result;
}
void rule(QVBoxLayout *layout) {
    auto *line = frame("docsRule");
    line->setFixedHeight(1);
    layout->addWidget(line);
}
QString literal(QString value) { return value.replace('&', "&&"); }
class NavScrim : public QWidget {
  public:
    NavScrim(QWidget *parent, std::function<void()> close) : QWidget(parent), m_close(std::move(close)) {
        hide();
        setAccessibleName("Close topic navigation");
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        QColor color(Theme::brandInk());
        color.setAlpha(85);
        p.fillRect(rect(), color);
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton)
            m_close();
    }

  private:
    std::function<void()> m_close;
};
int matchingClose(const QString &html, int start, const QString &tag) {
    QRegularExpression tags("<" + tag + "\\b[^>]*>|</" + tag + ">", QRegularExpression::CaseInsensitiveOption);
    auto matches = tags.globalMatch(html, start);
    int depth = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (match.captured().startsWith("</"))
            --depth;
        else
            ++depth;
        if (depth == 0)
            return match.capturedEnd();
    }
    return html.size();
}
} // namespace
DocsPanel::DocsPanel(QWidget *parent) : BasePanel("Docs", parent, true) {
    setObjectName("docsPanel");
    setAttribute(Qt::WA_StyledBackground);
    openExternalUrl = [](const QUrl &url) { return QDesktopServices::openUrl(url); };
    chooseExampleDestination = [this](const QString &filename) {
        return QFileDialog::getSaveFileName(this, "Save dataset example", filename, "Dataset examples (*.jsonl *.csv)");
    };
    m_library.load();
    QSettings settings;
    for (const auto &id : settings.value("docs/savedArticles").toStringList())
        if (m_library.article(id))
            m_saved.insert(id);
    // Every subject starts collapsed when Docs opens; expanding one lasts for this session only.
    m_lastArticle = settings.value("docs/lastArticle").toString();
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(180);
    connect(m_saveTimer, &QTimer::timeout, this, &DocsPanel::savePosition);
    m_resizeTimer = new QTimer(this);
    m_resizeTimer->setSingleShot(true);
    m_resizeTimer->setInterval(45);
    connect(m_resizeTimer, &QTimer::timeout, this, [this] {
        updateResponsive();
        if (m_layoutClass != layoutClass())
            render(true);
    });
    setupUi();
    m_history << m_route;
    m_ready = true;
    render();
    qApp->installEventFilter(this);
}
DocsPanel::~DocsPanel() {
    savePosition();
    qApp->removeEventFilter(this);
}
QPushButton *DocsPanel::action(const QString &value, const std::function<void()> &callback, const char *name) {
    auto *button = new Button(literal(value));
    button->setObjectName(name);
    button->setAutoDefault(false);
    button->setAccessibleName(value);
    connect(button, &QPushButton::clicked, this, callback);
    return button;
}
void DocsPanel::setupUi() {
    auto *root = contentLayout();
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto *toolbar = frame("docsToolbar");
    auto *top = new QHBoxLayout(toolbar);
    top->setContentsMargins(22, 12, 22, 12);
    top->setSpacing(12);
    m_menu = action("☰", [this] { toggleNavigation(); }, "docsMenu");
    m_menu->setAccessibleName("Open topic navigation");
    m_menu->setFixedWidth(30);
    top->addWidget(m_menu);
    m_back = action("", [this] { goHistory(-1); }, "docsHistoryBack");
    m_back->setProperty("themeIcon", "chevron-left");
    m_back->setIcon(Theme::coloredIcon("chevron-left", QColor(Theme::textSecondary()), 14));
    m_back->setAccessibleName("Back in Docs");
    m_back->setToolTip("Back in Docs · Alt+Left");
    m_back->setFixedWidth(28);
    top->addWidget(m_back);
    m_forward = action("", [this] { goHistory(1); }, "docsHistoryForward");
    m_forward->setProperty("themeIcon", "chevron-right");
    m_forward->setIcon(Theme::coloredIcon("chevron-right", QColor(Theme::textSecondary()), 14));
    m_forward->setAccessibleName("Forward in Docs");
    m_forward->setToolTip("Forward in Docs · Alt+Right");
    m_forward->setFixedWidth(28);
    top->addWidget(m_forward);
    top->addWidget(text("Docs", "docsToolbarTitle"));
    top->addStretch();
    m_search = new QLineEdit;
    m_search->setObjectName("docsSearch");
    m_search->setPlaceholderText("Search guides, concepts, settings…");
    m_search->setAccessibleName("Search the reference library");
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(100);
    m_search->setMaximumWidth(330);
    m_search->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    top->addWidget(m_search);
    connect(m_search, &QLineEdit::textEdited, this, [this](const QString &query) { showSearch(query); });
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        const QUrl link(m_search->text());
        if (link.scheme() == "magnite-docs" && !openLink(link))
            setStatus("This Docs link does not identify a bundled article and section.");
    });
    root->addWidget(toolbar);
    m_shell = new QWidget;
    m_shellLayout = new QHBoxLayout(m_shell);
    m_shellLayout->setContentsMargins(0, 0, 0, 0);
    m_shellLayout->setSpacing(0);
    root->addWidget(m_shell, 1);
    m_navigation = new QWidget(m_shell);
    m_navigation->setObjectName("docsNavigation");
    m_navigation->setAttribute(Qt::WA_StyledBackground);
    m_navigationResizer = new PanelResizer(m_navigation, Qt::RightEdge, "docsNavigation", {222, 190, 380, 480});
    m_navigationResizer->onChanged([this](int) { if (m_ready) m_resizeTimer->start(); });
    m_navigationBody = new QVBoxLayout(m_navigation);
    m_navigationBody->setContentsMargins(16, 23, 16, 17);
    m_navigationBody->setSpacing(5);
    m_shellLayout->addWidget(m_navigation);
    m_scroll = new QScrollArea;
    m_scroll->setObjectName("docsScroll");
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setMinimumWidth(0);
    m_shellLayout->addWidget(m_scroll, 1);
    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        updateBackToTop();
        if (m_restoring)
            return;
        updateContents();
        m_saveTimer->start();
    });
    // A round arrow floats over the reading area's lower corner once the reader has scrolled down.
    m_backToTop = new Button(m_shell);
    m_backToTop->setObjectName("docsBackToTop");
    m_backToTop->setAutoDefault(false);
    m_backToTop->setProperty("themeIcon", "arrow-up");
    m_backToTop->setIconSize(QSize(16, 16));
    m_backToTop->setFixedSize(40, 40);
    m_backToTop->setAccessibleName("Back to top");
    m_backToTop->setToolTip("Back to top");
    m_backToTop->hide();
    m_topMotion = new MotionValue(this, [this](qreal value) { m_scroll->verticalScrollBar()->setValue(qRound(value)); });
    connect(m_backToTop, &QPushButton::clicked, this, [this] { scrollToTop(); });
    m_status = text("", "docsStatus");
    m_status->setAccessibleName("Docs status");
    m_status->hide();
    root->addWidget(m_status);
    m_scrim = new NavScrim(m_shell, [this] { closeNavigation(); });
    // Ctrl K is the window's search (it finds help articles too); a second Ctrl K here would make both ambiguous.
    for (const auto &sequence : {QKeySequence(Qt::ALT | Qt::Key_Left), QKeySequence(Qt::ALT | Qt::Key_Right)}) {
        auto *shortcut = new QShortcut(sequence, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, sequence] {
            goHistory(sequence == QKeySequence(Qt::ALT | Qt::Key_Left) ? -1 : 1);
        });
    }
}
int DocsPanel::navigationWidth() const { return m_navigationResizer ? m_navigationResizer->panelWidth() : 222; }
QString DocsPanel::currentArticleId() const { return m_route.kind == "article" ? m_route.id : QString(); }
int DocsPanel::mainWidth() const { return qMax(200, width() - ((!m_compact && !m_focus) ? navigationWidth() : 0)); }
QString DocsPanel::layoutClass() const {
    const int width = mainWidth();
    return QString("%1/%2/%3/%4")
        .arg(m_compact)
        .arg(m_focus)
        .arg(width >= 860)
        .arg(width >= 700   ? 3
             : width >= 500 ? 2
                            : 1);
}
void DocsPanel::navigate(const Route &route, bool replace) {
    savePosition();
    closeNavigation();
    if (route == m_route)
        return;
    if (m_focus && route.kind != "article") {
        m_focus = false;
        emit focusModeChanged(false);
    }
    if (replace) {
        if (!m_history.isEmpty())
            m_history[m_historyIndex] = route;
    } else {
        while (m_history.size() > m_historyIndex + 1)
            m_history.removeLast();
        m_history << route;
        m_historyIndex = m_history.size() - 1;
    }
    m_route = route;
    render();
}
bool DocsPanel::openArticle(const QString &id, const QString &section) {
    const auto *article = m_library.article(id);
    if (!article)
        return false;
    if (!section.isEmpty()) {
        bool found = false;
        for (const auto &s : article->sections)
            found |= s.id == section;
        if (!found)
            return false;
    }
    if (m_route.kind == "article" && m_route.id == id && !section.isEmpty()) {
        savePosition();
        Route route = m_route;
        route.section = section;
        if (route != m_route) {
            while (m_history.size() > m_historyIndex + 1)
                m_history.removeLast();
            m_history << route;
            m_historyIndex = m_history.size() - 1;
            m_route = route;
        }
        scrollToSection(section);
        m_back->setEnabled(m_historyIndex > 0);
        m_forward->setEnabled(m_historyIndex + 1 < m_history.size());
        return true;
    }
    Route route;
    route.kind = "article";
    route.id = id;
    route.section = section;
    navigate(route);
    return true;
}
bool DocsPanel::openLink(const QUrl &link) {
    QString id, section;
    return DocsLibrary::parseArticleLink(link, &id, &section) && openArticle(id, section);
}
void DocsPanel::showLibrary(bool saved) {
    Route route;
    route.kind = saved ? "saved" : "library";
    navigate(route);
}
void DocsPanel::showSearch(const QString &query) {
    if (query.startsWith("magnite-docs:", Qt::CaseInsensitive))
        return;
    if (query.trimmed().isEmpty()) {
        if (m_route.kind == "search")
            goHistory(-1);
        return;
    }
    Route route;
    route.kind = "search";
    route.query = query;
    const bool replace = m_route.kind == "search";
    navigate(route, replace);
    m_search->setFocus();
}
void DocsPanel::goHistory(int direction) {
    const int index = m_historyIndex + direction;
    if (index < 0 || index >= m_history.size())
        return;
    savePosition();
    closeNavigation();
    m_historyIndex = index;
    m_route = m_history[index];
    if (m_focus && m_route.kind != "article") {
        m_focus = false;
        emit focusModeChanged(false);
    }
    render();
}
void DocsPanel::setStatus(const QString &message) {
    m_status->setText(message);
    m_status->setAccessibleDescription(message);
    m_status->setVisible(!message.isEmpty());
}
void DocsPanel::flushPosition() {
    m_saveTimer->stop();
    savePosition();
    QSettings().sync();
}
void DocsPanel::savePosition() {
    // The article being read counts as the last one even before its position has been restored,
    // so leaving it quickly still offers "Continue reading" for it.
    if (m_route.kind == "article" && !m_route.id.isEmpty() && m_lastArticle != m_route.id) {
        QSettings().setValue("docs/lastArticle", m_route.id);
        m_lastArticle = m_route.id;
    }
    if (!m_ready || m_restoring || m_route.kind != "article" || !m_scroll->widget())
        return;
    auto *bar = m_scroll->verticalScrollBar();
    const double ratio = bar->maximum() > 0 ? double(bar->value()) / bar->maximum() : 0.;
    QSettings settings;
    settings.setValue("docs/positions/" + m_route.id, QVariantMap{{"offset", bar->value()},
                                                                  {"ratio", ratio},
                                                                  {"width", m_scroll->viewport()->width()},
                                                                  {"section", m_activeSection}});
    settings.setValue("docs/lastArticle", m_route.id);
    m_lastArticle = m_route.id;
}

void DocsPanel::scrollToTop() {
    auto *bar = m_scroll->verticalScrollBar();
    m_topMotion->snap(bar->value());
    m_topMotion->to(0, true, Theme::motionScrollMs());
    // Keyboard users land on the page's first control rather than on a button that is about to hide.
    if (m_backToTop->hasFocus())
        m_search->setFocus(Qt::OtherFocusReason);
}
void DocsPanel::updateBackToTop() {
    if (!m_backToTop)
        return;
    auto *bar = m_scroll->verticalScrollBar();
    const QRect view(m_scroll->viewport()->mapTo(m_shell, QPoint()), m_scroll->viewport()->size());
    m_backToTop->move(view.right() - m_backToTop->width() - 18, view.bottom() - m_backToTop->height() - 18);
    const bool show = !m_navOpen && bar->maximum() > 0 && bar->value() > qMax(240, view.height() / 2);
    if (show && m_backToTop->isHidden()) {
        m_backToTop->setIcon(Theme::coloredIcon("arrow-up", QColor(Theme::textPrimary()), 16));
        m_backToTop->show();
        m_backToTop->raise();
    } else if (!show && m_backToTop->isVisible())
        m_backToTop->hide();
}
void DocsPanel::renderNavigation() {
    const int previous = m_topicScroll ? m_topicScroll->verticalScrollBar()->value() : 0;
    while (auto *item = m_navigationBody->takeAt(0)) {
        if (item->widget()) {
            item->widget()->hide();
            item->widget()->deleteLater();
        }
        delete item;
    }
    m_groupButtons.clear();
    if (m_compact)
        m_navigationBody->addWidget(action("Explore Docs    ×", [this] { closeNavigation(); }, "docsCloseNavigation"));
    auto nav = [this](const QString &title, const QString &kind, const std::function<void()> &callback) {
        auto *b = action(title, callback, "docsNav");
        b->setProperty("leftAligned", true);
        b->setFlat(true);
        b->setCheckable(true);
        b->setChecked(m_route.kind == kind);
        const QString icon = kind == "library" ? "layers" : "bookmark";
        b->setIcon(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 15));
        b->setIconSize(QSize(15, 15));
        m_navigationBody->addWidget(b);
        return b;
    };
    nav(QString("All articles   %1").arg(m_library.articles().size()), "library", [this] { showLibrary(); });
    m_savedButton = nav(QString("Saved articles   %1").arg(m_saved.size()), "saved", [this] { showLibrary(true); });
    m_navigationBody->addSpacing(18);
    m_navigationBody->addWidget(text("BROWSE TOPICS", "docsEyebrow"));
    m_topicScroll = new QScrollArea;
    m_topicScroll->setFrameShape(QFrame::NoFrame);
    m_topicScroll->setWidgetResizable(true);
    m_topicScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    EdgeScrollBar::attachInside(m_topicScroll);   // the bar floats over the list's edge instead of narrowing it
    auto *topics = new QWidget;
    auto *list = new QVBoxLayout(topics);
    list->setContentsMargins(0, 7, 0, 0);
    list->setSpacing(3);
    for (const auto &group : m_library.groups()) {
        const bool expanded = m_expanded.contains(group);
        auto *title = action(group,
                             [this, group] {
                                 if (m_expanded.contains(group))
                                     m_expanded.remove(group);
                                 else
                                     m_expanded.insert(group);
                                 renderNavigation();
                                 if (QPushButton *again = m_groupButtons.value(group))
                                     again->setFocus(Qt::OtherFocusReason);
                             },
                             "docsSubject");
        title->setProperty("leftAligned", true);
        title->setProperty("expanded", expanded);
        const char *chevron = expanded ? "chevron-down" : "chevron-right";
        title->setProperty("themeIcon", chevron);
        title->setIcon(Theme::coloredIcon(chevron, QColor(Theme::textMuted()), 12));
        title->setIconSize(QSize(12, 12));
        topicTitleWraps(title);
        title->setFlat(true);
        title->setToolTip(group);
        title->setAccessibleName((expanded ? "Collapse " : "Expand ") + group);
        list->addWidget(title);
        m_groupButtons[group] = title;
        if (!expanded)
            continue;
        // Articles sit inside an indented branch with a guide line, so they read as the subject's children.
        auto *branch = new QWidget;
        branch->setObjectName("docsTopicBranch");
        auto *branchRow = new QHBoxLayout(branch);
        branchRow->setContentsMargins(15, 0, 0, 0);
        branchRow->setSpacing(0);
        auto *guide = frame("docsTreeGuide");
        guide->setFixedWidth(1);
        branchRow->addWidget(guide);
        auto *children = new QVBoxLayout;
        children->setContentsMargins(8, 2, 0, 2);
        children->setSpacing(2);
        branchRow->addLayout(children, 1);
        for (const auto &article : m_library.articles())
            if (article.group == group) {
                auto *b = action(article.shortTitle, [this, id = article.id] { openArticle(id); }, "docsArticleNav");
                b->setProperty("articleId", article.id);
                b->setProperty("leftAligned", true);
                topicTitleWraps(b);
                b->setFlat(true);
                b->setCheckable(true);
                b->setChecked(m_route.kind == "article" && m_route.id == article.id);
                b->setToolTip(article.title);
                children->addWidget(b);
            }
        list->addWidget(branch);
        list->addSpacing(6);
    }
    list->addStretch();
    m_topicScroll->setWidget(topics);
    m_navigationBody->addWidget(m_topicScroll, 1);
    rule(m_navigationBody);
    m_navigationBody->addSpacing(8);
    m_navigationBody->addWidget(text("A reference to return to.", "docsSmallTitle"));
    m_navigationBody->addWidget(text("Guides, concepts and sources.", "docsHint"));
    auto *sources = action("Sources & offline access ↗", [this] { showSources(); }, "docsSources");
    sources->setFlat(true);
    sources->setProperty("leftAligned", true);
    m_navigationBody->addWidget(sources);
    QTimer::singleShot(0, m_topicScroll, [this, previous] { m_topicScroll->verticalScrollBar()->setValue(previous); });
}
void DocsPanel::render(bool keepOffset, const QString &focusObject) {
    const int offset = m_scroll->verticalScrollBar()->value();
    const int maximum = m_scroll->verticalScrollBar()->maximum();
    const double ratio = maximum ? double(offset) / maximum : 0.;
    m_restoring = true;
    const int ticket = ++m_generation;
    m_sections.clear();
    m_sectionLinks.clear();
    m_activeSection.clear();
    m_exampleTabs.clear();
    m_exampleText.clear();
    m_exampleFile.clear();
    m_topicFilter = nullptr;
    m_typeFilter = nullptr;
    if (m_readerTools) {
        m_readerTools->hide();
        delete m_readerTools;
        m_readerTools = nullptr;
    }
    if (m_toc) {
        m_toc->hide();
        delete m_toc;
        m_toc = nullptr;
    }
    if (auto *old = m_scroll->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    m_content = new QWidget;
    m_content->setObjectName("docsPage");
    m_content->setMinimumWidth(0);
    // Text reads best in a bounded column, so wide windows centre the page instead of stretching lines.
    auto *outer = new QHBoxLayout(m_content);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *column = new QWidget;
    column->setObjectName("docsColumn");
    column->setMinimumWidth(0);
    // Articles keep a readable line length; lists span the page like Library.
    const bool reading = m_route.kind == "article";
    column->setMaximumWidth(reading ? 880 : QWIDGETSIZE_MAX);
    column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    if (reading)
        outer->addStretch(1);
    outer->addWidget(column, 100);
    if (reading)
        outer->addStretch(1);
    auto *body = new QVBoxLayout(column);
    const int side = m_compact ? 22 : reading ? 38 : 32;   // 32 matches Library's page margins
    body->setContentsMargins(side, reading ? 30 : 24, side, 36);
    body->setSpacing(20);
    updateResponsive();
    if (const auto *open = m_library.article(currentArticleId()))
        m_expanded.insert(open->group);   // the open article stays visible in the topic list
    renderNavigation();
    {
        QSignalBlocker block(m_search);
        m_search->setText(m_route.kind == "search" ? m_route.query : QString());
    }
    m_back->setEnabled(m_historyIndex > 0);
    m_forward->setEnabled(m_historyIndex + 1 < m_history.size());
    setStatus({});
    if (!m_library.error().isEmpty()) {
        body->addWidget(text("The reference library is unavailable.", "docsHeading"));
        body->addWidget(text(m_library.error()));
    } else if (m_route.kind == "article")
        renderReader(body);
    else if (m_route.kind == "search")
        renderSearch(body);
    else if (m_route.kind == "library" || m_route.kind == "saved")
        renderCollection(body);
    else
        renderCollection(body);
    body->addStretch();
    m_scroll->setWidget(m_content);
    m_layoutClass = layoutClass();
    m_backToTop->setIcon(Theme::coloredIcon("arrow-up", QColor(Theme::textPrimary()), 16));
    m_backToTop->hide();
    if (!keepOffset && m_route.kind != "search") {
        auto *effect = new QGraphicsOpacityEffect(m_content);
        m_content->setGraphicsEffect(effect);
        auto *motion = new MotionValue(effect, [effect](qreal value) { effect->setOpacity(value); });
        motion->snap(.92);
        motion->to(1., true, Theme::motionFastMs());
    }
    // Let the rich-text documents and height-for-width layouts settle before
    // restoring.
    QTimer::singleShot(0, this, [this, ticket, keepOffset, offset, ratio, focusObject] {
        if (ticket != m_generation)
            return;
        m_content->layout()->activate();
        QTimer::singleShot(0, this, [this, ticket, keepOffset, offset, ratio, focusObject] {
            if (ticket != m_generation)
                return;
            auto *bar = m_scroll->verticalScrollBar();
            if (keepOffset)
                bar->setValue(qRound(ratio * bar->maximum()));
            else if (m_route.kind == "article" && !m_route.section.isEmpty())
                scrollToSection(m_route.section, false);
            else if (m_route.kind == "article") {
                const auto position = QSettings().value("docs/positions/" + m_route.id).toMap();
                const bool same = position.value("width").toInt() == m_scroll->viewport()->width() &&
                                  !position.value("large").toBool();
                bar->setValue(same ? position.value("offset").toInt()
                                   : qRound(position.value("ratio").toDouble() * bar->maximum()));
            } else
                bar->setValue(0);
            Q_UNUSED(offset);
            m_restoring = false;
            updateContents();
            updateBackToTop();
            if (!focusObject.isEmpty())
                if (auto *target = findChild<QWidget *>(focusObject))
                    target->setFocus(Qt::OtherFocusReason);
        });
    });
}
DocsCard *DocsPanel::articleCard(const DocsArticle &article, bool libraryCard) {
    auto *card = new DocsCard;
    card->setProperty("articleId", article.id);
    card->setAccessibleName(article.title);
    card->setAccessibleDescription(article.description);
    auto *row = new QHBoxLayout(card);
    row->setContentsMargins(18, 20, 18, 20);
    row->setSpacing(12);
    row->addWidget(symbol(article.icon), 0, Qt::AlignTop);
    auto *detail = new QVBoxLayout;
    detail->setSpacing(9);
    detail->addWidget(text(libraryCard ? article.type : article.group, "docsHint"));
    detail->addWidget(text(article.title, "docsCardTitle"));
    detail->addWidget(text(article.description, "docsCardDescription"));
    detail->addStretch();
    row->addLayout(detail, 1);
    row->addWidget(text("↗", "docsHint"), 0, Qt::AlignTop);
    transparentToMouse(card);
    connect(card, &QPushButton::clicked, this, [this, id = article.id] { openArticle(id); });
    return card;
}
QWidget *DocsPanel::collectionRow(const DocsArticle &article) {
    // One row of the article list: the card opens the article, the bookmark beside it saves it.
    auto *row = new QFrame;
    row->setObjectName("docsListRow");
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 10, 0);
    line->setSpacing(4);
    auto *card = new DocsCard;
    card->setFlat(true);
    card->setProperty("docsRole", "listRow");
    card->setProperty("articleId", article.id);
    card->setAccessibleName(article.title);
    card->setAccessibleDescription(article.type + " · " + article.description);
    auto *content = new QHBoxLayout(card);
    content->setContentsMargins(14, 12, 8, 12);
    content->setSpacing(14);
    auto *tile = frame("docsRowIcon");
    tile->setFixedSize(34, 34);
    auto *tileLayout = new QVBoxLayout(tile);
    tileLayout->setContentsMargins(0, 0, 0, 0);
    tileLayout->addWidget(symbol(article.icon, 16), 0, Qt::AlignCenter);
    content->addWidget(tile, 0, Qt::AlignTop);
    auto *identity = new QVBoxLayout;
    identity->setSpacing(3);
    identity->addWidget(text(article.title, "docsRowTitle"));
    identity->addWidget(text(article.description, "docsRowMeta"));
    content->addLayout(identity, 1);
    auto *type = text(article.type.left(1) + article.type.mid(1).toLower(), "docsTypeChip");
    type->setWordWrap(false);
    content->addWidget(type, 0, Qt::AlignVCenter);
    if (mainWidth() < 560)
        type->hide();   // only after it has a parent: showing a parentless widget opens it as a window
    transparentToMouse(card);
    connect(card, &QPushButton::clicked, this, [this, id = article.id] { openArticle(id); });
    line->addWidget(card, 1);
    const bool saved = m_saved.contains(article.id);
    auto *bookmark = action("", [this, id = article.id] { toggleSaved(id); }, "docsBookmark");
    bookmark->setProperty("articleId", article.id);
    bookmark->setProperty("themeIcon", "bookmark");
    bookmark->setCheckable(true);
    bookmark->setChecked(saved);
    bookmark->setFlat(true);
    bookmark->setFixedSize(32, 32);
    bookmark->setIconSize(QSize(15, 15));
    bookmark->setIcon(Theme::coloredIcon("bookmark", QColor(saved ? Theme::accentLabel() : Theme::textMuted()), 15));
    bookmark->setAccessibleName((saved ? "Unsave " : "Save ") + article.title);
    bookmark->setToolTip(saved ? "Saved · select to remove" : "Save article");
    line->addWidget(bookmark, 0, Qt::AlignVCenter);
    auto *open = new QLabel;
    open->setObjectName("docsIcon");
    open->setPixmap(Theme::coloredIcon("chevron-right", QColor(Theme::textMuted()), 14).pixmap(14, 14));
    open->setFixedSize(14, 14);
    open->setAttribute(Qt::WA_TransparentForMouseEvents);
    line->addWidget(open, 0, Qt::AlignVCenter);
    return row;
}
void DocsPanel::renderCollection(QVBoxLayout *body) {
    const bool saved = m_route.kind == "saved";
    body->setSpacing(14);
    // Header in the shape the Library and Training pages use: title, then a quiet facts strip.
    auto *header = new QVBoxLayout;
    header->setSpacing(4);
    header->addWidget(text(saved ? "Saved articles" : "All articles", "docsPageTitle"));
    body->addLayout(header);
    {
        auto *facts = frame("docsFacts");
        auto *row = new QHBoxLayout(facts);
        row->setContentsMargins(14, 10, 14, 10);
        row->setSpacing(10);
        const int articles = m_library.articles().size();
        row->addWidget(text(QString("%1 articles  ·  %2 subjects  ·  guides, concepts and references")
                                .arg(articles)
                                .arg(m_library.groups().size()),
                            "docsRowMeta"),
                       1);
        auto *offline = text("●  Available offline", "docsOffline");
        offline->setWordWrap(false);
        row->addWidget(offline);
        body->addWidget(facts);
    }
    if (const auto *recent = m_library.article(m_lastArticle); recent && !saved) {
        auto *resume = action("Continue reading: " + recent->title, [this, id = recent->id] { openArticle(id); },
                              "docsRecent");
        resume->setFlat(true);
        resume->setProperty("leftAligned", true);
        resume->setIcon(Theme::coloredIcon("file-text", QColor(Theme::accentLabel()), 14));
        resume->setProperty("themeIcon", "file-text");
        body->addWidget(resume, 0, Qt::AlignLeft);
    }
    auto *filters = new QHBoxLayout;
    filters->setSpacing(8);
    m_topicFilter = new ComboBox;
    m_topicFilter->setObjectName("docsTopicFilter");
    m_topicFilter->setAccessibleName("Filter articles by subject");
    m_topicFilter->addItem("All subjects", "");
    for (const auto &group : m_library.groups())
        m_topicFilter->addItem(group, group);
    m_topicFilter->setCurrentIndex(qMax(0, m_topicFilter->findData(m_route.topic)));
    m_typeFilter = new ComboBox;
    m_typeFilter->setObjectName("docsTypeFilter");
    m_typeFilter->setAccessibleName("Filter articles by format");
    m_typeFilter->addItem("All formats", "");
    for (const auto &type : m_library.types())
        m_typeFilter->addItem(type.left(1) + type.mid(1).toLower(), type);
    m_typeFilter->setCurrentIndex(qMax(0, m_typeFilter->findData(m_route.type)));
    connect(m_topicFilter, qOverload<int>(&QComboBox::activated), this, [this] {
        auto route = m_route;
        route.topic = m_topicFilter->currentData().toString();
        navigate(route);
    });
    connect(m_typeFilter, qOverload<int>(&QComboBox::activated), this, [this] {
        auto route = m_route;
        route.type = m_typeFilter->currentData().toString();
        navigate(route);
    });
    QList<const DocsArticle *> shown;
    for (const auto &article : m_library.articles())
        if ((!saved || m_saved.contains(article.id)) && (m_route.topic.isEmpty() || m_route.topic == article.group) &&
            (m_route.type.isEmpty() || m_route.type == article.type))
            shown << &article;
    auto *count = text(QString("%1 %2").arg(shown.size()).arg(shown.size() == 1 ? "article" : "articles"), "docsRowMeta");
    count->setWordWrap(false);
    if (mainWidth() >= 620) {
        filters->addWidget(text(count->text(), "docsListHeading"), 1);
        m_topicFilter->setMinimumWidth(190);
        m_typeFilter->setMinimumWidth(140);
        filters->addWidget(m_topicFilter);
        filters->addWidget(m_typeFilter);
        body->addLayout(filters);
    } else {
        filters->addWidget(m_topicFilter, 3);
        filters->addWidget(m_typeFilter, 2);
        body->addLayout(filters);
    }
    if (shown.isEmpty()) {
        auto *empty = frame("docsEmpty");
        auto *l = new QVBoxLayout(empty);
        l->setContentsMargins(24, 40, 24, 40);
        l->setSpacing(8);
        auto *icon = symbol(saved ? "bookmark" : "search", 22);
        l->addWidget(icon, 0, Qt::AlignHCenter);
        auto *title = text(saved && m_route.topic.isEmpty() && m_route.type.isEmpty() ? "Keep useful references nearby."
                                                                                       : "No articles match these filters.",
                           "docsListHeading");
        title->setAlignment(Qt::AlignHCenter);
        l->addWidget(title);
        auto *hint = text(saved ? "Select the bookmark beside an article to find it here whenever you need it."
                                : "Choose another subject or clear the filters.",
                          "docsRowMeta");
        hint->setAlignment(Qt::AlignHCenter);
        l->addWidget(hint);
        l->addSpacing(6);
        l->addWidget(action("Browse all articles", [this] { showLibrary(); }, "primaryBtn"), 0, Qt::AlignHCenter);
        body->addWidget(empty);
        return;
    }
    // Grouped by subject in reading order, each subject in one rounded list surface.
    for (const auto &group : m_library.groups()) {
        QList<const DocsArticle *> rows;
        for (const auto *article : shown)
            if (article->group == group)
                rows << article;
        if (rows.isEmpty())
            continue;
        body->addSpacing(8);
        auto *block = new QVBoxLayout;
        block->setSpacing(3);
        auto *heading = new QHBoxLayout;
        heading->setSpacing(10);
        heading->addWidget(text(group, "docsGroupTitle"), 0, Qt::AlignBottom);
        auto *n = text(QString::number(rows.size()), "docsCountChip");
        n->setWordWrap(false);
        heading->addWidget(n, 0, Qt::AlignVCenter);
        heading->addStretch();
        block->addLayout(heading);
        if (!m_library.groupDescription(group).isEmpty())
            block->addWidget(text(m_library.groupDescription(group), "docsRowMeta"));
        body->addLayout(block);
        auto *surface = frame("docsListSurface");
        auto *list = new QVBoxLayout(surface);
        list->setContentsMargins(4, 4, 4, 4);
        list->setSpacing(0);
        for (int i = 0; i < rows.size(); ++i) {
            if (i)
                list->addWidget(frame("docsListDivider"));
            list->addWidget(collectionRow(*rows[i]));
        }
        for (auto *divider : surface->findChildren<QFrame *>("docsListDivider"))
            divider->setFixedHeight(1);
        body->addWidget(surface);
    }
    if (mainWidth() < 620) {
        body->addSpacing(4);
        body->addWidget(count);
    } else
        delete count;
}
void DocsPanel::renderSearch(QVBoxLayout *body) {
    const auto results = m_library.search(m_route.query);
    const auto words = DocsLibrary::terms(m_route.query);
    body->addWidget(text("SEARCH THE LOCAL LIBRARY", "docsEyebrow"));
    body->addWidget(text(QString("%1 %2 for “%3”")
                             .arg(results.size())
                             .arg(results.size() == 1 ? "article" : "articles", m_route.query.trimmed()),
                         "docsHeading"));
    body->addWidget(text("Search matches article titles, concepts and sections. "
                         "Results stay on this device.",
                         "docsIntro"));
    auto *suggestions = new QHBoxLayout;
    for (const auto &word : QStringList{"memory", "JSONL", "validation", "LoRA"}) {
        auto *b = action(word, [this, word] { showSearch(word); }, "docsSuggestion");
        suggestions->addWidget(b);
    }
    suggestions->addStretch();
    body->addLayout(suggestions);
    for (const auto &match : results) {
        const auto *article = m_library.article(match.articleId);
        auto *card = new DocsCard;
        card->setAccessibleName(article->title + " — " + match.heading);
        auto *l = new QVBoxLayout(card);
        l->setContentsMargins(22, 20, 22, 20);
        l->setSpacing(9);
        l->addWidget(text(article->group + "   /   " + article->type, "docsEyebrow"));
        l->addWidget(rich(DocsLibrary::highlight(article->title, words) + " ↗", "docsCardTitle"));
        l->addWidget(rich(DocsLibrary::highlight(match.snippet, words), "docsBody"));
        if (!match.sectionId.isEmpty())
            l->addWidget(rich("In this article: " + DocsLibrary::highlight(match.heading, words) + " →", "docsHint"));
        transparentToMouse(card);
        connect(card, &QPushButton::clicked, this, [this, match] { openArticle(match.articleId, match.sectionId); });
        body->addWidget(card);
    }
    if (results.isEmpty()) {
        body->addWidget(text("Try a broader term.", "docsSectionTitle"));
        body->addWidget(text("You can search for “dataset”, “memory”, “adapter” or “loss”."));
        body->addWidget(action("Browse the library →", [this] { showLibrary(); }, "primaryBtn"), 0, Qt::AlignLeft);
    }
}
void DocsPanel::renderReader(QVBoxLayout *body) {
    const auto *article = m_library.article(m_route.id);
    if (!article)
        return;
    m_readerTools = frame("docsReaderTools");
    auto *tools = new QHBoxLayout(m_readerTools);
    tools->setContentsMargins(22, 8, 22, 8);
    tools->setSpacing(12);
    auto *back = action("← All articles", [this] { showLibrary(); }, "docsTextButton");
    back->setFlat(true);
    tools->addWidget(back);
    tools->addWidget(text(article->shortTitle, "docsHint"), 1);
    auto *focus = action(m_focus ? "Show navigation" : "Focus mode", [this] { setFocusMode(!m_focus); }, "docsFocus");
    focus->setCheckable(true);
    focus->setChecked(m_focus);
    tools->addWidget(focus);
    contentLayout()->insertWidget(1, m_readerTools);
    auto *crumbs = new QHBoxLayout;
    auto *all = action("All articles", [this] { showLibrary(); }, "docsTextButton");
    all->setFlat(true);
    crumbs->addWidget(all);
    crumbs->addWidget(text("/", "docsHint"));
    auto *group = action(
        article->group,
        [this, topic = article->group] {
            Route r;
            r.kind = "library";
            r.topic = topic;
            navigate(r);
        },
        "docsTextButton");
    group->setFlat(true);
    crumbs->addWidget(group);
    crumbs->addStretch();
    body->addLayout(crumbs);
    {
        int position = 0, total = 0;
        for (const auto &a : m_library.articles())
            if (a.group == article->group) {
                ++total;
                if (a.id == article->id)
                    position = total;
            }
        body->addWidget(text(QString("%1 OF %2 IN %3").arg(position).arg(total).arg(article->group.toUpper()),
                             "docsEyebrow"));
    }
    body->addWidget(text(article->title, "docsHeading"));
    body->addWidget(text(article->description, "docsIntro"));
    {
        // Facts about the article as quiet chips: format, reading time, sections and incoming links.
        auto *facts = new QHBoxLayout;
        facts->setSpacing(8);
        const int links = m_library.backlinks(article->id).size();
        QStringList chips{article->type.left(1) + article->type.mid(1).toLower(),
                          QString("%1 min read").arg(m_library.readingMinutes(article->id)),
                          QString("%1 sections").arg(article->sections.size())};
        if (links)
            chips << QString("Linked from %1 %2").arg(links).arg(links == 1 ? "article" : "articles");
        for (const auto &chip : chips) {
            auto *label = text(chip, "docsTypeChip");
            label->setWordWrap(false);
            facts->addWidget(label);
        }
        facts->addStretch();
        body->addLayout(facts);
    }
    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto *save = action(
        m_saved.contains(article->id) ? "Saved article ✓" : "Save article",
        [this, id = article->id] { toggleSaved(id); }, "docsSaveArticle");
    save->setCheckable(true);
    save->setChecked(m_saved.contains(article->id));
    actions->addWidget(save);
    const auto place = workspaceFor(article->id);
    if (!place.first.isEmpty()) {
        auto *go = action("Open " + place.second, [this, key = place.first] { emit workspaceRequested(key); },
                          "docsOpenWorkspace");
        go->setProperty("workspace", place.first);
        go->setToolTip("Go to " + place.second + " in Magnite Space");
        go->setIcon(Theme::coloredIcon("chevron-right", QColor(Theme::textSecondary()), 14));
        go->setProperty("themeIcon", "chevron-right");
        actions->addWidget(go);
    }
    actions->addStretch();
    body->addLayout(actions);
    rule(body);
    if (mainWidth() >= 860) {
        m_toc = new QWidget;
        m_toc->setObjectName("docsContents");
        auto *contents = new QVBoxLayout(m_toc);
        contents->setContentsMargins(12, 32, 18, 16);
        contents->setSpacing(8);
        contents->addWidget(text("IN THIS ARTICLE", "docsEyebrow"));
        for (const auto &section : article->sections) {
            auto *b = action(section.title, [this, id = section.id] { scrollToSection(id); }, "docsSectionLink");
            b->setFlat(true);
            b->setProperty("leftAligned", true);
            b->setCheckable(true);
            b->setToolTip(section.title);
            QStringList lines;
            QString line;
            for (const auto &word : section.title.split(' ')) {
                if (!line.isEmpty() && line.size() + word.size() > 23) {
                    lines << line;
                    line.clear();
                }
                line += (line.isEmpty() ? "" : " ") + word;
            }
            if (!line.isEmpty())
                lines << line;
            b->setText(lines.join('\n'));
            contents->addWidget(b);
            m_sectionLinks[section.id] = b;
        }
        contents->addSpacing(20);
        contents->addWidget(text("Local reference.\nSources below.", "docsHint"));
        contents->addStretch();
        m_shellLayout->addWidget(m_toc);
        new PanelResizer(m_toc, Qt::LeftEdge, "docsContents", {190, 160, 340, 480});
    } else {
        auto *toc = frame("docsInlineContents");
        auto *contents = new QVBoxLayout(toc);
        contents->setContentsMargins(16, 14, 16, 14);
        contents->setSpacing(4);
        auto *heading = action(
            QString("In this article   ·   %1 sections   ⌄").arg(article->sections.size()), [] {},
            "docsContentsToggle");
        heading->setFlat(true);
        heading->setCheckable(true);
        contents->addWidget(heading);
        auto *links = new QWidget;
        auto *ll = new QVBoxLayout(links);
        ll->setContentsMargins(0, 0, 0, 0);
        ll->setSpacing(2);
        for (const auto &section : article->sections) {
            auto *b = action(section.title, [this, id = section.id] { scrollToSection(id); }, "docsSectionLink");
            b->setFlat(true);
            b->setProperty("leftAligned", true);
            b->setCheckable(true);
            ll->addWidget(b);
            m_sectionLinks[section.id] = b;
        }
        contents->addWidget(links);
        links->hide();
        connect(heading, &QPushButton::toggled, links, &QWidget::setVisible);
        body->addWidget(toc);
    }
    bool firstSection = true;
    for (const auto &section : article->sections) {
        if (!firstSection)
            rule(body);
        firstSection = false;
        auto *host = new QWidget;
        host->setObjectName("docsSection");
        host->setProperty("sectionId", section.id);
        host->setFocusPolicy(Qt::StrongFocus);
        auto *sectionBody = new QVBoxLayout(host);
        sectionBody->setContentsMargins(0, 12, 0, 8);
        sectionBody->setSpacing(16);
        auto *title = new QHBoxLayout;
        title->addWidget(text(section.title, "docsSectionTitle"), 1);
        auto *permalink = action(
            "#",
            [this, id = article->id, section = section.id] {
                QApplication::clipboard()->setText(DocsLibrary::articleLink(id, section).toString());
                setStatus("Section link copied. Paste it into Docs search to open it.");
            },
            "docsPermalink");
        permalink->setAccessibleName("Copy link to " + section.title);
        permalink->setToolTip("Copy section link");
        permalink->setFlat(true);
        title->addWidget(permalink);
        sectionBody->addLayout(title);
        addArticleBody(sectionBody, section.html);
        body->addWidget(host);
        m_sections[section.id] = host;
    }
    {
        auto *pager = new QHBoxLayout;
        pager->setSpacing(12);
        for (const int direction : {-1, 1}) {
            const auto *other = m_library.neighbor(article->id, direction);
            if (!other) {
                pager->addStretch(1);
                continue;
            }
            auto *card = new DocsCard;
            card->setProperty("docsRole", direction < 0 ? "previous" : "next");
            card->setProperty("articleId", other->id);
            card->setAccessibleName((direction < 0 ? "Previous article: " : "Next article: ") + other->title);
            auto *l = new QVBoxLayout(card);
            l->setContentsMargins(18, 16, 18, 16);
            l->setSpacing(6);
            const QString where = other->group == article->group ? QString() : "   ·   " + other->group;
            auto *label = text(direction < 0 ? "←  PREVIOUS" + where.toUpper() : "NEXT" + where.toUpper() + "  →", "docsEyebrow");
            auto *title = text(other->title, "docsCardTitle");
            if (direction > 0) {
                label->setAlignment(Qt::AlignRight);
                title->setAlignment(Qt::AlignRight);
            }
            l->addWidget(label);
            l->addWidget(title);
            transparentToMouse(card);
            connect(card, &QPushButton::clicked, this, [this, id = other->id] { openArticle(id); });
            pager->addWidget(card, 1);
        }
        body->addSpacing(8);
        body->addLayout(pager);
    }
    const auto incoming = m_library.backlinks(article->id);
    if (!incoming.isEmpty()) {
        rule(body);
        auto *heading = new QVBoxLayout;
        heading->setSpacing(3);
        heading->addWidget(text("Linked from", "docsSectionTitle"));
        heading->addWidget(text("Articles that point here, and the section that does.", "docsRowMeta"));
        body->addLayout(heading);
        auto *surface = frame("docsListSurface");
        auto *list = new QVBoxLayout(surface);
        list->setContentsMargins(4, 4, 4, 4);
        list->setSpacing(0);
        for (int i = 0; i < incoming.size(); ++i) {
            const auto *from = m_library.article(incoming[i].articleId);
            if (!from)
                continue;
            if (i) {
                auto *divider = frame("docsListDivider");
                divider->setFixedHeight(1);
                list->addWidget(divider);
            }
            auto *row = new DocsCard;
            row->setFlat(true);
            row->setProperty("docsRole", "backlink");
            row->setProperty("articleId", from->id);
            row->setProperty("sectionId", incoming[i].sectionId);
            row->setAccessibleName(from->title + ", section " + incoming[i].heading);
            auto *line = new QHBoxLayout(row);
            line->setContentsMargins(12, 10, 12, 10);
            line->setSpacing(12);
            auto *tile = frame("docsRowIcon");
            tile->setFixedSize(30, 30);
            auto *tileLayout = new QVBoxLayout(tile);
            tileLayout->setContentsMargins(0, 0, 0, 0);
            tileLayout->addWidget(symbol(from->icon, 14), 0, Qt::AlignCenter);
            line->addWidget(tile, 0, Qt::AlignVCenter);
            auto *copy = new QVBoxLayout;
            copy->setSpacing(2);
            copy->addWidget(text(from->title, "docsRowTitle"));
            copy->addWidget(text("In “" + incoming[i].heading + "”", "docsRowMeta"));
            line->addLayout(copy, 1);
            auto *arrow = new QLabel;
            arrow->setPixmap(Theme::coloredIcon("chevron-right", QColor(Theme::textMuted()), 14).pixmap(14, 14));
            line->addWidget(arrow, 0, Qt::AlignVCenter);
            transparentToMouse(row);
            connect(row, &QPushButton::clicked, this,
                    [this, id = from->id, section = incoming[i].sectionId] { openArticle(id, section); });
            list->addWidget(row);
        }
        body->addWidget(surface);
    }
    if (!article->related.isEmpty()) {
        rule(body);
        auto *heading = new QVBoxLayout;
        heading->setSpacing(3);
        heading->addWidget(text("Related reading", "docsSectionTitle"));
        heading->addWidget(text("Other explanations connected to this subject.", "docsRowMeta"));
        body->addLayout(heading);
        auto *related = new QGridLayout;
        related->setSpacing(12);
        int i = 0;
        const int columns = mainWidth() >= 860 ? 2 : 1;
        for (const auto &id : article->related)
            if (const auto *a = m_library.article(id)) {
                related->addWidget(articleCard(*a), i / columns, i % columns);
                ++i;
            }
        for (int c = 0; c < columns; ++c)
            related->setColumnStretch(c, 1);
        body->addLayout(related);
    }
    rule(body);
    body->addWidget(text("SOURCES & FURTHER READING", "docsEyebrow"));
    body->addWidget(text("Concepts are linked to primary references. Magnite Space-specific "
                         "behavior is checked against the local app documentation.",
                         "docsCardDescription"));
    for (const auto &id : article->sources)
        if (const auto *source = m_library.source(id)) {
            auto *b = action(
                source->label + "   ·   " + (source->local ? "Local reference ↗" : "Web reference ↗"),
                [this, id] { openSource(id); }, "docsSourceLink");
            b->setProperty("sourceId", id);
            b->setProperty("leftAligned", true);
            b->setFlat(true);
            b->setToolTip(source->local ? "Read bundled reference" : "Open official reference in your browser");
            body->addWidget(b);
        }
}
QPair<QString, QString> DocsPanel::workspaceFor(const QString &id) {
    static const QMap<QString, QPair<QString, QString>> places{
        {"first-model", {"hub", "Model hub"}},          {"hub-library", {"hub", "Model hub"}},
        {"conversations", {"chat", "Conversations"}},   {"tool-mode", {"chat", "Conversations"}},
        {"knowledge", {"chat", "Conversations"}},       {"blueprints", {"blueprints", "Blueprints"}},
        {"blueprint-nodes", {"blueprints", "Blueprints"}}, {"blueprint-examples", {"blueprints", "Blueprints"}},
        {"blueprint-runs", {"blueprints", "Blueprints"}}, {"blueprint-safety", {"blueprints", "Blueprints"}},
        {"blueprint-models", {"blueprints", "Blueprints"}}, {"training-studio", {"training", "Training"}},
        {"first-run", {"training", "Training"}},        {"dataset-format", {"training", "Training"}},
        {"settings-data", {"settings", "Settings"}},    {"shortcuts", {"settings", "Settings"}},
        {"install-updates", {"settings", "Settings"}},  {"adapters", {"library", "Library"}}};
    return places.value(id);
}
void DocsPanel::addArticleBody(QVBoxLayout *body, const QString &html) {
    QRegularExpression special("<(div|figure) "
                               "(?:class=\"(concept-flow|flow-diagram|article-callout|distribution-"
                               "example|screenshot)\"[^>]*|id=\"dataset-example\")>");
    int cursor = 0;
    while (cursor < html.size()) {
        const auto match = special.match(html, cursor);
        const int end = match.hasMatch() ? match.capturedStart() : html.size();
        if (end > cursor) {
            auto *view = new DocsTextView;
            view->setContent(html.mid(cursor, end - cursor));
            connect(view, &QTextBrowser::anchorClicked, this, &DocsPanel::handleTextLink);
            body->addWidget(view);
        }
        if (!match.hasMatch())
            break;
        const int close = matchingClose(html, end, match.captured(1));
        const auto part = html.mid(end, close - end);
        const auto kind = match.captured(2);
        if (part.startsWith("<div id="))
            addExample(body);
        else if (kind == "screenshot")
            addFigure(body, part);
        else if (kind == "article-callout") {
            auto *box = frame("docsCallout");
            auto *l = new QVBoxLayout(box);
            l->setContentsMargins(17, 14, 17, 14);
            auto *view = new DocsTextView;
            // Qt rich text does not implement the preview's display:block on
            // <strong>. Use paragraphs and leave padding to the native frame.
            const int start = part.indexOf('>') + 1;
            QString content = part.mid(start, part.lastIndexOf("</div>") - start);
            content.replace("</strong>", "</strong></p><p>");
            view->setContent("<p>" + content + "</p>");
            connect(view, &QTextBrowser::anchorClicked, this, &DocsPanel::handleTextLink);
            l->addWidget(view);
            body->addWidget(box);
        } else if (kind == "concept-flow") {
            QStringList steps;
            static const QRegularExpression span("<span>(.*?)</span>");
            for (auto it = span.globalMatch(part); it.hasNext();)
                steps << DocsLibrary::plainText(it.next().captured(1)).trimmed();
            body->addWidget(new DocsDiagram(steps));
        } else
            body->addWidget(new DocsDiagram(kind == "distribution-example" ? DocsDiagram::Distribution
                                            : kind == "flow-diagram"       ? DocsDiagram::LoRA
                                            : part.contains("Tokenizer", Qt::CaseInsensitive) ? DocsDiagram::Tokens
                                                                                              : DocsDiagram::Learning));
        cursor = close;
    }
}
void DocsPanel::addFigure(QVBoxLayout *body, const QString &part) {
    static const QRegularExpression imageAttr("data-image=\"([a-z0-9-]+)\"");
    static const QRegularExpression captionTag("<figcaption>(.*?)</figcaption>");
    const QString image = imageAttr.match(part).captured(1);
    const QString caption = DocsLibrary::plainText(captionTag.match(part).captured(1)).trimmed();
    auto *figure = new DocsFigure(image, caption);
    if (!figure->isValid()) {
        delete figure;
        return;
    }
    auto *host = new QWidget;
    host->setObjectName("docsFigureHost");
    auto *layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 4, 0, 4);
    layout->setSpacing(8);
    figure->setProperty("image", image);
    layout->addWidget(figure);
    if (!caption.isEmpty())
        layout->addWidget(text(caption, "docsFigureCaption"));
    connect(figure, &DocsFigure::activated, this, [this, image, caption] { showFigure(image, caption); });
    body->addWidget(host);
}
void DocsPanel::showFigure(const QString &image, const QString &caption) {
    const QPixmap pixmap(DocsFigure::resourceFor(image, Theme::isDark()));
    if (pixmap.isNull())
        return;
    SettingsDetailDialog dialog(this);
    dialog.setObjectName("docsFigureDialog");
    dialog.setWindowTitle(caption.isEmpty() ? QStringLiteral("Screenshot") : caption);
    const QSize available = window()->size() - QSize(60, 60);
    const QSize natural = pixmap.size() / pixmap.devicePixelRatio();
    const QSize shown = natural.boundedTo(available - QSize(48, 110)).expandedTo(QSize(1, 1));
    const QSize fitted = natural.scaled(shown, Qt::KeepAspectRatio);
    auto *root = new QVBoxLayout(&dialog);
    root->setContentsMargins(24, 20, 24, 20);
    root->setSpacing(12);
    auto *header = new QHBoxLayout;
    header->addWidget(text(caption.isEmpty() ? QStringLiteral("Screenshot") : caption, "docsRowTitle"), 1);
    header->addWidget(Ui::dialogCloseButton(&dialog));
    root->addLayout(header);
    auto *picture = new QLabel;
    picture->setObjectName("docsFigureFull");
    picture->setAccessibleName(caption);
    const qreal ratio = devicePixelRatioF();
    QPixmap scaled = pixmap.scaled(fitted * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(ratio);
    picture->setPixmap(scaled);
    picture->setAlignment(Qt::AlignCenter);
    root->addWidget(picture, 1);
    root->addWidget(text("Captured from the app with sample data. Your screen shows your own models and files.",
                         "docsHint"));
    dialog.resize(fitted.width() + 48, fitted.height() + 110);
    dialog.exec();
}
void DocsPanel::addExample(QVBoxLayout *body) {
    auto *box = frame("docsExample");
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(12);
    auto *tabs = new QHBoxLayout;
    for (const auto &id : QStringList{"jsonl", "messages", "csv"})
        if (const auto *example = m_library.example(id)) {
            auto *b = action(
                example->name,
                [this, id] {
                    m_example = id;
                    updateExample();
                },
                "docsExampleTab");
            b->setProperty("format", id);
            b->setCheckable(true);
            tabs->addWidget(b);
            m_exampleTabs[id] = b;
        }
    tabs->addStretch();
    m_copyExample = action(
        "Copy",
        [this] {
            if (const auto *e = m_library.example(m_example)) {
                QApplication::clipboard()->setText(e->content);
                m_copyExample->setText("Copied ✓");
                QPointer<QPushButton> button = m_copyExample;
                QTimer::singleShot(1600, this, [button] {
                    if (button)
                        button->setText("Copy");
                });
            }
        },
        "docsCopyExample");
    tabs->addWidget(m_copyExample);
    layout->addLayout(tabs);
    auto *file = new QHBoxLayout;
    m_exampleFile = text("", "docsHint");
    m_exampleFile->setWordWrap(false);
    file->addWidget(m_exampleFile, 1);
    m_wrapExample = action(
        "Wrap lines",
        [this] {
            m_wrap = !m_wrap;
            updateExample();
        },
        "docsWrapExample");
    m_wrapExample->setCheckable(true);
    file->addWidget(m_wrapExample);
    layout->addLayout(file);
    m_exampleText = new QPlainTextEdit;
    m_exampleText->setObjectName("docsExampleCode");
    m_exampleText->setReadOnly(true);
    m_exampleText->setCursorWidth(0);
    m_exampleText->setMinimumWidth(0);
    m_exampleText->setFixedHeight(210);
    layout->addWidget(m_exampleText);
    auto *footer = new QHBoxLayout;
    auto *records = text("UTF-8 · 2 sample records", "docsHint");
    records->setWordWrap(false);
    footer->addWidget(records);
    footer->addStretch();
    footer->addWidget(action("Download example ↓", [this] { downloadExample(); }, "docsDownloadExample"));
    layout->addLayout(footer);
    body->addWidget(box);
    updateExample();
}
void DocsPanel::updateExample() {
    const auto *example = m_library.example(m_example);
    if (!example || !m_exampleText)
        return;
    m_exampleText->setPlainText(example->content);
    m_exampleText->setAccessibleName(example->name + " dataset example");
    m_exampleText->setLineWrapMode(m_wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    m_exampleFile->setText(example->filename);
    m_wrapExample->setChecked(m_wrap);
    for (auto it = m_exampleTabs.begin(); it != m_exampleTabs.end(); ++it)
        if (it.value())
            it.value()->setChecked(it.key() == m_example);
    m_copyExample->setText("Copy");
}
void DocsPanel::downloadExample() {
    const auto *example = m_library.example(m_example);
    if (!example)
        return;
    const QString destination = chooseExampleDestination(example->filename);
    if (destination.isEmpty())
        return;
    QSaveFile file(destination);
    const auto bytes = example->content.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        setStatus("Could not save the example: " + file.errorString());
        return;
    }
    setStatus("Example saved to " + destination);
}
void DocsPanel::toggleSaved(const QString &id) {
    if (!m_library.article(id))
        return;
    if (m_saved.contains(id))
        m_saved.remove(id);
    else
        m_saved.insert(id);
    QSettings().setValue("docs/savedArticles", QStringList(m_saved.begin(), m_saved.end()));
    if (m_route.kind == "saved") {
        savePosition();
        render(true);
        return;
    }
    if (m_savedButton)
        m_savedButton->setText(QString("Saved articles   %1").arg(m_saved.size()));
    for (auto *b : findChildren<QPushButton *>())
        if ((b->objectName() == "docsSaveArticle" && m_route.id == id) ||
            (b->objectName() == "docsBookmark" && b->property("articleId").toString() == id)) {
            const bool saved = m_saved.contains(id);
            b->setChecked(saved);
            if (b->objectName() == "docsBookmark") {
                b->setIcon(Theme::coloredIcon("bookmark", QColor(saved ? Theme::accentLabel() : Theme::textMuted()), 15));
                b->setToolTip(saved ? "Saved · select to remove" : "Save article");
            } else
                b->setText(saved ? "Saved article ✓" : "Save article");
            b->setAccessibleName((saved ? "Unsave " : "Save ") + m_library.article(id)->title);
        }
}
void DocsPanel::updateContents() {
    const auto *article = m_library.article(currentArticleId());
    if (!article)
        return;
    const int threshold = m_scroll->verticalScrollBar()->value() + 40;
    QString active = article->sections.first().id;
    for (const auto &section : article->sections)
        if (m_sections.value(section.id) && m_sections[section.id]->mapTo(m_content, QPoint()).y() <= threshold)
            active = section.id;
    m_activeSection = active;
    for (auto it = m_sectionLinks.begin(); it != m_sectionLinks.end(); ++it)
        if (it.value())
            it.value()->setChecked(it.key() == active);
}
void DocsPanel::scrollToSection(const QString &section, bool focus) {
    const auto widget = m_sections.value(section);
    if (!widget)
        return;
    m_scroll->verticalScrollBar()->setValue(widget->mapTo(m_content, QPoint()).y() - 16);
    updateContents();
    if (focus)
        widget->setFocus(Qt::OtherFocusReason);
}
void DocsPanel::showSources() {
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Sources & offline access");
    dialog.resize(qMin(700, qMax(320, width() - 40)), qMin(700, qMax(420, height() - 50)));
    auto *root = new QVBoxLayout(&dialog);
    root->setContentsMargins(26, 24, 26, 24);
    root->setSpacing(18);
    auto *header = new QHBoxLayout;
    header->addWidget(text("BUILT FOR LOCAL WORK", "docsEyebrow"), 1);
    header->addWidget(Ui::dialogCloseButton(&dialog));
    root->addLayout(header);
    root->addWidget(text("A small library. Always with you.", "docsSectionTitle"));
    root->addWidget(text("Core articles are available locally. External "
                         "references open only when you choose them."));
    auto *view = new DocsTextView(nullptr, false);
    QString html = "<h3>Local articles</h3><p>Original explanations of ML concepts and "
                   "Magnite Space behavior, with examples and small diagrams. Reviewed alongside "
                   "the app.</p><h3>Primary references</h3><p>Links to official ML, data "
                   "and model documentation. Internet is needed only to open these external "
                   "pages.</p><h3>What already exists locally</h3>";
    int bundled = 0;
    for (const auto &id : m_library.sourceIds())
        if (const auto *source = m_library.source(id); source && source->local) {
            ++bundled;
            html += "<p><a href=\"magnite-source:" + id + "\">" + source->label.toHtmlEscaped() + " ↗</a></p>";
        }
    html += "<p>" + QString::number(bundled) + " reference documents are bundled with the app. Docs does not "
            "download documentation in the background or connect to an AI "
            "service. Saved articles and reading positions stay in this app’s "
            "local preferences.</p>";
    view->setContent(html);
    connect(view, &QTextBrowser::anchorClicked, &dialog, [this](const QUrl &url) {
        if (url.scheme() == "magnite-source")
            openSource(url.path());
    });
    root->addWidget(view, 1);
    dialog.exec();
}
void DocsPanel::openSource(const QString &id) {
    const auto *source = m_library.source(id);
    if (!source)
        return;
    if (!source->local) {
        if (!openExternalUrl(QUrl(source->location)))
            setStatus("Could not open the reference in your browser.");
        return;
    }
    QFile file(":/docs/" + source->location);
    if (!file.open(QIODevice::ReadOnly)) {
        setStatus("The bundled reference could not be opened.");
        return;
    }
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle(source->label);
    dialog.resize(qMin(800, qMax(320, width() - 30)), qMin(760, qMax(420, height() - 30)));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 24, 24, 24);
    auto *header = new QHBoxLayout;
    header->addWidget(text(source->label, "docsSectionTitle"), 1);
    header->addWidget(Ui::dialogCloseButton(&dialog));
    layout->addLayout(header);
    auto *view = new DocsTextView(nullptr, false);
    view->setReferenceMarkdown(QString::fromUtf8(file.readAll()));
    auto *notice = text("", "docsHint");
    notice->hide();
    connect(view, &QTextBrowser::anchorClicked, &dialog, [this, view, notice](const QUrl &url) {
        if (url.isRelative() && url.path().isEmpty() && !url.fragment().isEmpty()) {
            view->scrollToAnchor(url.fragment());
            return;
        }
        if (url.scheme() == "https") {
            if (!openExternalUrl(url)) {
                notice->setText("Could not open the reference in your browser.");
                notice->show();
            }
            return;
        }
        if (url.isRelative())
            for (const auto &key : m_library.sourceIds())
                if (const auto *target = m_library.source(key);
                    target && target->local && target->location.section('/', -1) == url.path().section('/', -1)) {
                    openSource(key);
                    return;
                }
        notice->setText("That reference is not bundled. Sources & offline "
                        "access lists the available local documents.");
        notice->show();
    });
    layout->addWidget(view, 1);
    layout->addWidget(notice);
    dialog.exec();
}
void DocsPanel::handleTextLink(const QUrl &url) {
    if (url.scheme() == "magnite-docs") {
        if (!openLink(url))
            setStatus("This article link is unavailable.");
    } else if (url.scheme() == "https" && !url.host().isEmpty()) {
        if (!openExternalUrl(url))
            setStatus("Could not open the reference in your browser.");
    }
}
void DocsPanel::setFocusMode(bool focus) {
    if (m_focus == focus || m_route.kind != "article")
        return;
    savePosition();
    m_focus = focus;
    closeNavigation();
    emit focusModeChanged(focus);
    render(true, "docsFocus");
}
void DocsPanel::toggleNavigation() {
    if (!m_compact)
        return;
    if (m_navOpen) {
        closeNavigation();
        return;
    }
    m_navOpen = true;
    m_backToTop->hide();
    m_scrim->setGeometry(m_shell->rect());
    m_scrim->show();
    m_scrim->raise();
    m_navigation->setGeometry(0, 0, qMin(270, m_shell->width() - 32), m_shell->height());
    m_navigation->show();
    m_navigation->raise();
    m_scroll->setEnabled(false);
    if (m_toc)
        m_toc->setEnabled(false);
    m_menu->setAccessibleName("Close topic navigation");
    if (auto *first = m_navigation->findChild<QPushButton *>())
        first->setFocus();
}
void DocsPanel::closeNavigation() {
    if (!m_navOpen)
        return;
    m_navOpen = false;
    m_scrim->hide();
    m_navigation->setVisible(!m_compact && !m_focus);
    m_scroll->setEnabled(true);
    if (m_toc)
        m_toc->setEnabled(true);
    m_menu->setAccessibleName("Open topic navigation");
    m_menu->setFocus();
    updateBackToTop();
}
void DocsPanel::updateResponsive() {
    const bool compact = width() < 760;
    if (compact != m_compact) {
        closeNavigation();
        m_compact = compact;
    }
    m_shellLayout->removeWidget(m_navigation);
    if (!m_compact && !m_focus) {
        m_shellLayout->insertWidget(0, m_navigation);
        m_navigationResizer->setActive(true);
        m_navigation->show();
    } else {
        m_navigationResizer->setActive(false);   // over the page, it is a drawer of the same width
        m_navigation->setVisible(m_navOpen);
    }
    m_menu->setVisible(m_compact && !m_focus);
    if (m_navOpen) {
        m_scrim->setGeometry(m_shell->rect());
        m_navigation->setGeometry(0, 0, m_navigation->minimumWidth(), m_shell->height());
    }
    m_shellLayout->activate();   // hand the reading area the sidebar's width now, before the page is laid out
}
void DocsPanel::scheduleRefresh() {
    if (m_refreshPending)
        return;
    m_refreshPending = true;
    QTimer::singleShot(0, this, [this] {
        m_refreshPending = false;
        if (!m_ready)
            return;
        savePosition();
        render(true);
    });
}
void DocsPanel::resizeEvent(QResizeEvent *event) {
    BasePanel::resizeEvent(event);
    if (m_ready)
        m_resizeTimer->start();
}
void DocsPanel::showEvent(QShowEvent *event) {
    BasePanel::showEvent(event);
    if (m_ready) {
        updateResponsive();
        if (m_layoutClass != layoutClass())
            render(true);
    }
}
void DocsPanel::hideEvent(QHideEvent *event) {
    savePosition();
    closeNavigation();
    BasePanel::hideEvent(event);
}
void DocsPanel::changeEvent(QEvent *event) {
    BasePanel::changeEvent(event);
    if (m_ready && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange ||
                    event->type() == QEvent::FontChange))
        scheduleRefresh();
}
bool DocsPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_scroll && event->type() == QEvent::Resize)
        QTimer::singleShot(0, this, [this] { updateBackToTop(); });
    if (event->type() != QEvent::KeyPress || !isVisible())
        return BasePanel::eventFilter(watched, event);
    auto *target = qobject_cast<QWidget *>(watched);
    if (!target || !(target == this || isAncestorOf(target)) || target->window() != window())
        return BasePanel::eventFilter(watched, event);
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Escape) {
        if (m_navOpen) {
            closeNavigation();
            return true;
        }
        if (m_focus) {
            setFocusMode(false);
            return true;
        }
        if (!m_search->text().isEmpty()) {
            m_search->clear();
            showSearch({});
            return true;
        }
    }
    if (key->key() == Qt::Key_Slash && key->modifiers() == Qt::NoModifier && !qobject_cast<QLineEdit *>(target) &&
        !qobject_cast<QPlainTextEdit *>(target) && !qobject_cast<QTextEdit *>(target)) {
        closeNavigation();
        m_search->setFocus();
        return true;
    }
    if (target->objectName() == "docsExampleTab" && (key->key() == Qt::Key_Right || key->key() == Qt::Key_Left ||
                                                     key->key() == Qt::Key_Home || key->key() == Qt::Key_End)) {
        const QStringList ids{"jsonl", "messages", "csv"};
        int index = ids.indexOf(target->property("format").toString());
        index = key->key() == Qt::Key_Home  ? 0
                : key->key() == Qt::Key_End ? 2
                                            : (index + (key->key() == Qt::Key_Right ? 1 : 2)) % 3;
        m_example = ids[index];
        updateExample();
        if (m_exampleTabs[m_example])
            m_exampleTabs[m_example]->setFocus();
        return true;
    }
    if (m_navOpen && (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab)) {
        QList<QWidget *> items;
        for (auto *b : m_navigation->findChildren<QPushButton *>())
            if (b->isVisible() && b->isEnabled())
                items << b;
        if (!items.isEmpty()) {
            int index = items.indexOf(QApplication::focusWidget());
            index = (index + ((key->modifiers().testFlag(Qt::ShiftModifier) || key->key() == Qt::Key_Backtab)
                                  ? items.size() - 1
                                  : 1)) %
                    items.size();
            items[index]->setFocus(Qt::TabFocusReason);
            return true;
        }
    }
    return BasePanel::eventFilter(watched, event);
}
