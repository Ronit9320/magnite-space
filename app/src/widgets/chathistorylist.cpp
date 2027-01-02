#include "widgets/chathistorylist.h"

#include "theme.h"
#include "widgets/uikit.h"
#include "widgets/button.h"

#include "widgets/shortcuts.h"

#include <QAction>
#include <algorithm>
#include <QHash>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QListWidget>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QVBoxLayout>

namespace {
constexpr int kPad = 8;          // a row's inner left and right padding
constexpr int kChevron = 12;
constexpr int kFolder = 14;
constexpr int kKindIcon = 13;
constexpr int kLiveDot = 7;   // a running project's dot, where a chat has its age
constexpr int kGuideX = kPad + kChevron + 6 + kFolder / 2;   // the nesting line runs under the folder icon
constexpr int kNestedLeft = 40;  // a nested chat's title lines up with its project's name
constexpr int kMoreWidth = 24;
constexpr int kRadius = 6;

QRect pillRect(const QRect &row, bool nested) {
    return row.adjusted(nested ? kNestedLeft : 0, 1, 0, -1);
}

// The ⋯ a hovered chat row shows in place of its age; a click there opens the row's menu.
QRect moreRect(const QRect &row, bool nested) {
    const QRect pill = pillRect(row, nested);
    return QRect(pill.right() - kMoreWidth - 2, pill.top(), kMoreWidth, pill.height());
}

// Paints the Conversations rows: small capital section labels with a fold chevron, projects with a
// chevron, folder and chat count, chats with their age (or ⋯ while hovered), and a guide line down the
// left of a project's chats.
class ConversationRowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override {
        const bool section = index.data(ChatHistoryList::kKindRole).toInt() == ChatHistoryList::SectionRow;
        return {0, section ? ChatHistoryList::kWorkspaceSectionHeight : ChatHistoryList::kWorkspaceRowHeight};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const int kind = index.data(ChatHistoryList::kKindRole).toInt();
        // Only the row of what is on screen reads as selected. The list's own current row, which a press, a
        // right click or the arrow keys move, is at most as strong as a hover.
        const bool selected = index.data(ChatHistoryList::kShownRole).toBool();
        const bool pointed = option.state & QStyle::State_MouseOver;
        const bool hover = pointed || (option.state & QStyle::State_Selected);
        const QString text = index.data(Qt::DisplayRole).toString();
        const QRect row = option.rect;
        QFont small = option.font;
        small.setPixelSize(11);

        if (kind == ChatHistoryList::SectionRow) {
            QFont label = small;
            label.setWeight(QFont::Medium);
            label.setCapitalization(QFont::AllUppercase);
            label.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
            const QFontMetrics metrics(label);
            const QRect area = row.adjusted(kPad, 0, -kPad, -5);
            const int midY = area.bottom() - metrics.height() / 2;
            const QColor ink(selected || hover ? Theme::textPrimary() : Theme::textMuted());
            painter->setFont(label);
            painter->setPen(ink);
            painter->drawText(area.adjusted(0, 0, -kChevron - 6, 0), Qt::AlignLeft | Qt::AlignBottom,
                              metrics.elidedText(text, Qt::ElideRight, area.width() - kChevron - 6));
            const bool folded = index.data(ChatHistoryList::kFoldedRole).toBool();
            icon(folded ? "chevron-right" : "chevron-down", ink, kChevron)
                .paint(painter, QRect(area.right() - kChevron + 1, midY - kChevron / 2, kChevron, kChevron));
            painter->restore();
            return;
        }

        const bool nested = index.data(ChatHistoryList::kNestedRole).toBool();
        if (nested) {
            painter->setPen(QPen(QColor(Theme::divider()), 1));
            const qreal x = row.left() + kGuideX + 0.5;
            painter->drawLine(QPointF(x, row.top()), QPointF(x, row.bottom() + 1));
        }
        const QRect pill = pillRect(row, nested);
        if (selected || hover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(selected ? Theme::listSelectedFill() : Theme::surfaceFillHover()));
            painter->drawRoundedRect(QRectF(pill), kRadius, kRadius);
        }
        const QFontMetrics titleMetrics(option.font);
        const QFontMetrics smallMetrics(small);
        int left = pill.left() + kPad;
        int right = pill.right() - kPad;

        if (kind == ChatHistoryList::ProjectRow) {
            const bool folded = index.data(ChatHistoryList::kFoldedRole).toBool();
            icon(folded ? "chevron-right" : "chevron-down", QColor(Theme::textMuted()), kChevron)
                .paint(painter, QRect(left, pill.center().y() - kChevron / 2 + 1, kChevron, kChevron));
            left += kChevron + 6;
            icon("folder", QColor(Theme::textSecondary()), kFolder)
                .paint(painter, QRect(left, pill.center().y() - kFolder / 2 + 1, kFolder, kFolder));
            left += kFolder + 8;
            const QString count = QString::number(index.data(ChatHistoryList::kCountRole).toInt());
            painter->setFont(small);
            painter->setPen(QColor(Theme::textMuted()));
            painter->drawText(QRect(left, pill.top(), right - left + 1, pill.height()), Qt::AlignRight | Qt::AlignVCenter, count);
            right -= smallMetrics.horizontalAdvance(count) + 8;
            painter->setFont(option.font);
            painter->setPen(QColor(Theme::textPrimary()));
            painter->drawText(QRect(left, pill.top(), right - left + 1, pill.height()), Qt::AlignLeft | Qt::AlignVCenter,
                              titleMetrics.elidedText(text, Qt::ElideRight, right - left + 1));
            painter->restore();
            return;
        }

        // A chat: its age at the right, or ⋯ while the pointer is over it. A run has no menu; a live one shows its percent.
        const QString recentKind = index.data(ChatHistoryList::kRecentKindRole).toString();
        const bool chat = recentKind.isEmpty() || recentKind == QStringLiteral("chat");
        const QString meta = index.data(ChatHistoryList::kMetaRole).toString();
        if (pointed && chat) {
            const QRect more = moreRect(row, nested);
            icon("ellipsis", QColor(Theme::textSecondary()), 14)
                .paint(painter, QRect(more.center().x() - 6, more.center().y() - 6, 14, 14));
            right = more.left() - 2;
        } else if (index.data(ChatHistoryList::kLiveRole).toBool() && !meta.isEmpty()) {
            painter->setFont(small);
            painter->setPen(QColor(Theme::statusSuccess()));
            painter->drawText(QRect(left, pill.top(), right - left + 1, pill.height()), Qt::AlignRight | Qt::AlignVCenter, meta);
            right -= smallMetrics.horizontalAdvance(meta) + 8;
        } else if (index.data(ChatHistoryList::kLiveRole).toBool()) {   // running, with no percent to show
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(Theme::statusSuccess()));
            painter->drawEllipse(QRectF(right - kLiveDot, pill.center().y() - kLiveDot / 2.0 + 0.5, kLiveDot, kLiveDot));
            painter->setBrush(Qt::NoBrush);
            right -= kLiveDot + 8;
        } else {
            const QString age = ChatHistoryList::relativeAge(index.data(ChatHistoryList::kUpdatedRole).toDateTime(),
                                                             QDateTime::currentDateTimeUtc());
            if (!age.isEmpty()) {
                painter->setFont(small);
                painter->setPen(QColor(Theme::textMuted()));
                painter->drawText(QRect(left, pill.top(), right - left + 1, pill.height()), Qt::AlignRight | Qt::AlignVCenter, age);
                right -= smallMetrics.horizontalAdvance(age) + 8;
            }
        }
        // The kind icon: Recents also holds training runs and blueprint projects.
        static const QHash<QString, QString> kindIcons{{"chat", "message-circle"}, {"run", "chart-line"}, {"blueprint", "workflow"}};
        icon(kindIcons.value(recentKind.isEmpty() ? QStringLiteral("chat") : recentKind, QStringLiteral("message-circle")),
             QColor(Theme::textMuted()), kKindIcon)
            .paint(painter, QRect(left, pill.center().y() - kKindIcon / 2, kKindIcon, kKindIcon));
        left += kKindIcon + 8;
        painter->setFont(option.font);
        painter->setPen(QColor(selected || hover ? Theme::textPrimary() : Theme::textSecondary()));
        painter->drawText(QRect(left, pill.top(), right - left + 1, pill.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          titleMetrics.elidedText(text, Qt::ElideRight, right - left + 1));
        painter->restore();
    }

private:
    // Icons are cached by name, colour and size: a theme switch changes the colour and so the key.
    QIcon icon(const QString &name, const QColor &color, int size) const {
        const QString key = name + color.name(QColor::HexArgb) + QString::number(size);
        auto it = m_icons.find(key);
        if (it == m_icons.end()) it = m_icons.insert(key, Theme::coloredIcon(name, color, size));
        return it.value();
    }
    mutable QHash<QString, QIcon> m_icons;
};
}   // namespace

QString ChatHistoryList::relativeAge(const QDateTime &when, const QDateTime &now) {
    if (!when.isValid()) return {};
    const qint64 seconds = qMax<qint64>(0, when.secsTo(now));
    if (seconds < 60) return QStringLiteral("now");
    if (seconds < 3600) return QStringLiteral("%1m").arg(seconds / 60);
    if (seconds < 86400) return QStringLiteral("%1h").arg(seconds / 3600);
    const qint64 days = seconds / 86400;
    if (days < 14) return QStringLiteral("%1d").arg(days);
    if (days < 60) return QStringLiteral("%1w").arg(days / 7);
    if (days < 365) return QStringLiteral("%1mo").arg(days / 30);
    return QStringLiteral("%1y").arg(days / 365);
}

ChatHistoryList::ChatHistoryList(QWidget *parent)
    : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    m_new = new QPushButton("New chat", this);
    m_new->setObjectName("historyNew");
    m_new->setAccessibleName("New chat");
    m_new->setCursor(Qt::PointingHandCursor);
    m_new->setMinimumHeight(kRowHeight);
    layout->addWidget(m_new);

    m_list = new QListWidget(this);
    m_list->setObjectName("historyList");
    m_list->setAccessibleName("Saved chats");
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_list->installEventFilter(this);
    layout->addWidget(m_list);
    m_notice = new QLabel(this);
    m_notice->setObjectName("historyNotice");
    m_notice->setWordWrap(true);
    m_notice->setToolTip("Damaged chat files are left untouched in the chats folder.");
    m_notice->hide();
    layout->addWidget(m_notice);
    const auto saved = QSettings().value("sidebar/collapsedSections").toStringList();
    m_collapsed = QSet<QString>(saved.cbegin(), saved.cend());
    layout->addStretch(1);   // spare height stays below the list rather than spreading between the rows

    connect(m_new, &QPushButton::clicked, this, &ChatHistoryList::newChatRequested);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const QString key = item->data(kSectionKeyRole).toString();
        if (!key.isEmpty()) {
            toggleSection(key);
            return;
        }
        const QString kind = item->data(kRecentKindRole).toString();
        if (!kind.isEmpty() && kind != QStringLiteral("chat")) {
            emit itemOpenRequested(kind, item->data(Qt::UserRole).toString());
            highlightShown();
            return;
        }
        requestOpen(item->data(Qt::UserRole).toString());
        highlightShown();   // a refused or failed open must not leave another row looking opened
    });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) { showMenuAt(pos); });
    refreshIcons();
    updateHeights();
}

void ChatHistoryList::refreshIcons() {
    if (m_searchToggle)
        m_searchToggle->setIcon(Theme::coloredIcon("search", QColor(Theme::textSecondary()), 16));
    m_new->setIcon(Theme::coloredIcon("plus", QColor(m_new->isEnabled() ? Theme::accentLabel() : Theme::textMuted()), 14));
    if (m_search) {   // the Conversations rows draw their own icons in the current theme
        if (m_list) m_list->viewport()->update();
        return;
    }
    for (int row = 0; m_list && row < m_list->count(); ++row) {
        auto *item = m_list->item(row);
        const QString key = item->data(kSectionKeyRole).toString();
        if (!key.isEmpty()) item->setIcon(sectionIcon(key, key.startsWith("project:")));
    }
}

QIcon ChatHistoryList::sectionIcon(const QString &key, bool project) const {
    if (project) return Theme::coloredIcon("folder", QColor(Theme::textSecondary()), 14);
    return Theme::coloredIcon(m_collapsed.contains(key) ? "chevron-right" : "chevron-down", QColor(Theme::textSecondary()), 14);
}

bool ChatHistoryList::isSection(int row) const {
    return row >= 0 && row < m_list->count() && !m_list->item(row)->data(kSectionKeyRole).toString().isEmpty();
}

void ChatHistoryList::toggleSection(const QString &key) {
    if (!m_collapsed.remove(key)) m_collapsed.insert(key);
    QSettings().setValue("sidebar/collapsedSections", QStringList(m_collapsed.cbegin(), m_collapsed.cend()));
    rebuild();
}

QString ChatHistoryList::idOf(int row) const {
    return row >= 0 && row < m_list->count() ? m_list->item(row)->data(Qt::UserRole).toString() : QString();
}

void ChatHistoryList::setChats(const QList<ChatSummary> &chats, const QString &openId) {
    const bool changed = m_openId != openId;
    m_openId = openId;
    m_chats = chats;
    rebuild();
    if (changed) emit openChanged();
}

void ChatHistoryList::useConversationWorkspace() {
    auto *box = qobject_cast<QVBoxLayout *>(layout());
    auto *heading = new QLabel("Recents", this);
    heading->setObjectName("hubSectionTitle");
    UiKit::makeEyebrow(heading);   // S6: a small-caps RECENTS like the other section headings
    auto *header = new QHBoxLayout;
    header->setContentsMargins(kPad, 0, 0, 4);   // the title lines up with the rows' text
    header->addWidget(heading, 1);
    m_searchToggle = new Button(this);
    m_searchToggle->setObjectName("conversationSearchToggle");
    m_searchToggle->setFlat(true);
    m_searchToggle->setCheckable(true);
    m_searchToggle->setFixedSize(30, 30);
    m_searchToggle->setIconSize(QSize(16, 16));
    m_searchToggle->setAccessibleName("Search recents");
    m_searchToggle->setToolTip("Search recents");
    header->addWidget(m_searchToggle);
    box->insertLayout(0, header);
    // The sidebar's own New chat button leads the menu (S1), so Recents has no New conversation row.
    m_new->setVisible(false);
    m_new->setProperty("conversationAction", true);
    m_new->setText("New conversation");
    m_new->setAccessibleName("New conversation");
    m_new->setFixedHeight(32);
    {   // the shortcut, quiet at the right edge of the button
        auto *row = new QHBoxLayout(m_new);
        row->setContentsMargins(0, 0, 10, 0);
        row->addStretch(1);
        auto *keys = new QLabel(Shortcuts::label(Shortcuts::newChat()), m_new);
        keys->setObjectName("historyNewShortcut");
        keys->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(keys);
    }
    m_list->setItemDelegate(new ConversationRowDelegate(m_list));
    m_list->setMouseTracking(true);
    m_list->viewport()->setAttribute(Qt::WA_Hover);
    m_list->viewport()->installEventFilter(this);
    m_list->setCursor(Qt::PointingHandCursor);
    m_ageTimer = new QTimer(this);
    m_ageTimer->setInterval(60 * 1000);
    connect(m_ageTimer, &QTimer::timeout, this, [this] { if (m_list->isVisible()) m_list->viewport()->update(); });
    m_ageTimer->start();
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search recents");
    m_search->setAccessibleName("Search recents");
    m_search->setClearButtonEnabled(true);
    m_search->hide();
    m_search->installEventFilter(this);
    box->insertWidget(1, m_search);
    connect(m_searchToggle, &QPushButton::toggled, this, [this](bool open) {
        m_search->setVisible(open);
        if (open) {
            m_search->setFocus();
        } else {
            m_search->clear();
            m_searchToggle->setFocus();
        }
    });
    refreshIcons();
    box->setStretchFactor(m_list, 1);
    connect(m_search, &QLineEdit::textChanged, this, &ChatHistoryList::rebuild);
    updateHeights();
}

void ChatHistoryList::setProjectLookup(std::function<QStringList(const QString &)> lookup) {
    m_projectLookup = std::move(lookup);
    rebuild();
}

void ChatHistoryList::rebuild() {
    const int scroll = m_list->verticalScrollBar()->value();
    m_list->clear();
    const bool sections = m_search != nullptr;   // the Conversations workspace; the older flat list has no headings
    const auto addChat = [this, sections](const ChatSummary &chat, bool nested = false) {
        auto *item = new QListWidgetItem(chat.title, m_list);
        item->setData(Qt::UserRole, chat.id);
        item->setToolTip(chat.title);
        item->setSizeHint(QSize(0, kRowHeight));
        if (sections) {   // painted by ConversationRowDelegate
            item->setData(kKindRole, ChatRow);
            item->setData(kNestedRole, nested);
            item->setData(kUpdatedRole, chat.updated);
            item->setData(kRecentKindRole, QStringLiteral("chat"));
            return;
        }
        if (nested) {   // a blank icon indents the title under its project heading
            QPixmap blank(14, 14);
            blank.fill(Qt::transparent);
            item->setIcon(QIcon(blank));
        }
    };
    // A heading row folds and unfolds its group when clicked (or on Enter / Space from the keyboard).
    const auto addHeading = [this](const QString &key, const QString &title, bool project, int count = 0) {
        auto *item = new QListWidgetItem(title, m_list);
        item->setData(kSectionKeyRole, key);
        item->setData(kKindRole, project ? ProjectRow : SectionRow);
        item->setData(kCountRole, count);
        item->setData(kFoldedRole, m_collapsed.contains(key) && (m_search == nullptr || m_search->text().trimmed().isEmpty()));
        item->setIcon(sectionIcon(key, project));
        item->setForeground(QColor(project ? Theme::textPrimary() : Theme::textSecondary()));
        auto font = m_list->font();
        font.setBold(!project);
        item->setFont(font);
        item->setToolTip(title);
        item->setSizeHint(QSize(0, kRowHeight));
    };
    const QString query = m_search ? m_search->text().trimmed() : QString();
    // While searching, every group opens so a match is never hidden inside a folded one.
    const auto open = [this, &query](const QString &key) { return !query.isEmpty() || !m_collapsed.contains(key); };
    QList<ChatSummary> pinned, other;
    QMap<QString, QList<ChatSummary>> projects;
    for (const auto &chat : m_chats) {
        const auto names = m_projectLookup ? m_projectLookup(chat.id) : QStringList();
        const bool titleMatches = chat.title.contains(query, Qt::CaseInsensitive);
        // A pinned chat is a shortcut: it also stays under its project, and a project's chats never go to Recents.
        if (sections && chat.pinned && titleMatches) pinned.append(chat);
        // A pinned chat outside any project lives under Pinned only, so it is never listed twice.
        if (names.isEmpty() && titleMatches && !(sections && chat.pinned)) other.append(chat);
        for (const auto &name : names) {
            if (titleMatches || name.contains(query, Qt::CaseInsensitive)) projects[name].append(chat);
        }
    }
    if (!sections) {
        for (auto it = projects.cbegin(); it != projects.cend(); ++it) {
            auto *item = new QListWidgetItem(it.key(), m_list);
            item->setFlags(Qt::NoItemFlags);
            item->setForeground(QColor(Theme::textSecondary()));
            auto font = m_list->font();
            font.setWeight(QFont::Medium);   // DM Sans ships Regular and Medium only
            item->setFont(font);
            item->setSizeHint(QSize(0, kRowHeight));
            for (const auto &chat : it.value()) addChat(chat);
        }
        if (!projects.isEmpty() && !other.isEmpty()) {
            auto *item = new QListWidgetItem("Other conversations", m_list);
            item->setFlags(Qt::NoItemFlags);
            item->setForeground(QColor(Theme::textSecondary()));
            auto font = m_list->font();
            font.setWeight(QFont::Medium);   // DM Sans ships Regular and Medium only
            item->setFont(font);
            item->setSizeHint(QSize(0, kRowHeight));
        }
        for (const auto &chat : other) addChat(chat);
    } else {
        if (!pinned.isEmpty()) {
            addHeading("pinned", "Pinned", false);
            if (open("pinned"))
                for (const auto &chat : pinned) addChat(chat);
        }
        if (!projects.isEmpty()) {
            addHeading("projects", "Projects", false);
            if (open("projects")) {
                for (auto it = projects.cbegin(); it != projects.cend(); ++it) {
                    const QString key = "project:" + it.key();
                    addHeading(key, it.key(), true, it.value().size());
                    if (open(key))
                        for (const auto &chat : it.value()) addChat(chat, true);
                }
            }
        }
        // Runs (and later projects) join the chats here, newest first.
        // S8: runs and blueprints of the same name are listed once, the newest (Training lists every run).
        QList<RecentItem> extras;
        QSet<QString> named;
        QList<RecentItem> sorted = m_extraItems;
        std::stable_sort(sorted.begin(), sorted.end(), [](const RecentItem &a, const RecentItem &b) { return a.updated > b.updated; });
        for (const auto &extra : sorted)
            if (extra.title.contains(query, Qt::CaseInsensitive) && !named.contains(extra.kind + '\n' + extra.title)) {
                named.insert(extra.kind + '\n' + extra.title);
                extras.append(extra);
            }
        if (!other.isEmpty() || !extras.isEmpty()) {
            // S6: one flat list; a label only parts it from Pinned or Projects when those are shown.
            const bool grouped = !pinned.isEmpty() || !projects.isEmpty();
            if (grouped) addHeading("recents", "Recent", false);
            if (!grouped || open("recents")) {
                int next = 0;
                const auto addExtra = [this](const RecentItem &extra) {
                    auto *item = new QListWidgetItem(extra.title, m_list);
                    item->setData(Qt::UserRole, extra.id);
                    item->setToolTip(extra.meta.isEmpty() ? extra.title : extra.title + " · " + extra.meta);
                    item->setSizeHint(QSize(0, kRowHeight));
                    item->setData(kKindRole, ChatRow);
                    item->setData(kNestedRole, false);
                    item->setData(kUpdatedRole, extra.updated);
                    item->setData(kRecentKindRole, extra.kind);
                    item->setData(kLiveRole, extra.live);
                    item->setData(kMetaRole, extra.meta);
                };
                for (const auto &chat : other) {
                    while (next < extras.size() && extras.at(next).updated > chat.updated) addExtra(extras.at(next++));
                    addChat(chat);
                }
                while (next < extras.size()) addExtra(extras.at(next++));
            }
        }
    }
    highlightShown();
    updateHeights();
    m_list->doItemsLayout();   // brings the scroll range up to date so the old position can be restored
    m_list->verticalScrollBar()->setValue(scroll);
}

void ChatHistoryList::setExtraItems(const QList<RecentItem> &items) {
    m_extraItems = items;
    rebuild();
}

void ChatHistoryList::setUnreadableCount(int count) {
    m_notice->setText(count == 1 ? QStringLiteral("1 chat could not be read")
                                 : QStringLiteral("%1 chats could not be read").arg(count));
    m_notice->setVisible(count > 0);
}

void ChatHistoryList::updateHeights() {
    const int rows = m_list->count();
    m_list->setVisible(rows > 0);
    if (m_search) {
        auto *box = qobject_cast<QVBoxLayout *>(layout());
        box->setStretch(box->count() - 1, rows > 0 ? 0 : 1);
        m_list->setMaximumHeight(QWIDGETSIZE_MAX);
        m_list->setMinimumHeight(0);
        return;
    }
    // Up to five rows; in a short window it gives way down to two rows rather than growing the window.
    m_list->setMaximumHeight(qMin(rows, kVisibleRows) * kRowHeight);
    m_list->setMinimumHeight(qMin(rows, 2) * kRowHeight);
}

void ChatHistoryList::setBusy(bool busy) {
    if (m_busy == busy) return;
    m_busy = busy;
    m_new->setEnabled(!busy);
    refreshIcons();
}

void ChatHistoryList::setShown(const QString &kind, const QString &id) {
    if (kind == m_shownKind && id == m_shownId) return;
    m_shownKind = kind;
    m_shownId = id;
    highlightShown();
}

void ChatHistoryList::highlightShown() {
    const bool chat = m_shownKind == QStringLiteral("chat");
    const QString id = chat ? m_openId : m_shownId;
    int shown = -1;
    for (int row = 0; row < m_list->count(); ++row) {
        auto *item = m_list->item(row);
        const QString kind = item->data(kRecentKindRole).toString();
        const bool match = shown < 0 && !id.isEmpty() && !m_shownKind.isEmpty() && idOf(row) == id &&
                           (kind == m_shownKind || (chat && kind.isEmpty()));
        if (match) shown = row;
        if (item->data(kShownRole).toBool() != match) item->setData(kShownRole, match);
    }
    m_list->setCurrentRow(shown);
}

void ChatHistoryList::requestOpen(const QString &id) {
    if (!id.isEmpty() && !m_busy) emit openRequested(id);
}

void ChatHistoryList::requestDelete(const QString &id) {
    if (id.isEmpty() || (m_busy && id == m_openId)) return;
    emit deleteRequested(id);
}

QMenu *ChatHistoryList::contextMenuFor(const QString &id) {
    auto *menu = new QMenu(this);
    menu->setObjectName("conversationOptions");
    menu->setAccessibleName("Conversation options");
    const bool allowed = !(m_busy && id == m_openId);   // the open chat's own actions wait for the busy work to end
    const bool isPinned = std::any_of(m_chats.cbegin(), m_chats.cend(), [&id](const ChatSummary &c) { return c.id == id && c.pinned; });
    QAction *pin = menu->addAction(Theme::coloredIcon(isPinned ? "pin-off" : "pin", QColor(Theme::textSecondary()), 16), isPinned ? "Unpin" : "Pin");
    pin->setEnabled(allowed);
    connect(pin, &QAction::triggered, this, [this, id, isPinned]() { emit pinRequested(id, !isPinned); });
    QAction *rename = menu->addAction(Theme::coloredIcon("pencil", QColor(Theme::textSecondary()), 16), "Rename");
    rename->setEnabled(allowed);
    connect(rename, &QAction::triggered, this, [this, id]() { emit renameRequested(id); });
    QAction *archive = menu->addAction(Theme::coloredIcon("archive", QColor(Theme::textSecondary()), 16), "Archive");
    archive->setEnabled(allowed);
    connect(archive, &QAction::triggered, this, [this, id]() { emit archiveRequested(id); });
    QAction *remove = menu->addAction(Theme::coloredIcon("trash", QColor(Theme::statusError()), 16), "Delete");
    remove->setEnabled(allowed);
    connect(remove, &QAction::triggered, this, [this, id]() { emit deleteRequested(id); });
    return menu;
}

void ChatHistoryList::showMenuAt(const QPoint &viewportPos) {
    // From the keyboard's menu key the position is not on a row: use the current row then.
    QListWidgetItem *item = m_list->itemAt(viewportPos);
    if (!item) item = m_list->currentItem();
    if (!item) return;
    const QString kind = item->data(kRecentKindRole).toString();
    if (!kind.isEmpty() && kind != QStringLiteral("chat")) return;   // runs have no menu
    showMenuFor(item->data(Qt::UserRole).toString(), m_list->viewport()->mapToGlobal(viewportPos));
}

void ChatHistoryList::showMenuFor(const QString &id, const QPoint &globalPos) {
    if (id.isEmpty()) return;
    QMenu *menu = contextMenuFor(id);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    connect(menu, &QMenu::aboutToHide, this, &ChatHistoryList::highlightShown);   // the right click moved the current row
    menu->popup(globalPos);
}

bool ChatHistoryList::eventFilter(QObject *watched, QEvent *event) {
    // The ⋯ on a hovered chat row opens its menu, just under the ⋯, without opening the chat.
    if (m_search && watched == m_list->viewport() && event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint pos = mouse->position().toPoint();
        QListWidgetItem *item = m_list->itemAt(pos);
        const QString rowKind = item ? item->data(kRecentKindRole).toString() : QString();
        if (mouse->button() == Qt::LeftButton && item && item->data(kKindRole).toInt() == ChatRow &&
            (rowKind.isEmpty() || rowKind == QStringLiteral("chat"))) {
            const QRect more = moreRect(m_list->visualItemRect(item), item->data(kNestedRole).toBool());
            if (more.contains(pos)) {
                showMenuFor(item->data(Qt::UserRole).toString(), m_list->viewport()->mapToGlobal(more.bottomLeft()));
                return true;
            }
        }
    }
    // A press moves the current row; one let go elsewhere, or focus leaving after the arrow keys, puts it back.
    if ((watched == m_list->viewport() && event->type() == QEvent::MouseButtonRelease) ||
        (watched == m_list && event->type() == QEvent::FocusOut && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason))
        QTimer::singleShot(0, this, &ChatHistoryList::highlightShown);
    if (watched == m_search && event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        m_searchToggle->setChecked(false);
        return true;
    }
    if (watched == m_list && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const QString id = idOf(m_list->currentRow());
        if (isSection(m_list->currentRow()) &&
            (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Space)) {
            toggleSection(m_list->currentItem()->data(kSectionKeyRole).toString());
            return true;
        }
        const QString rowKind = m_list->currentItem() ? m_list->currentItem()->data(kRecentKindRole).toString() : QString();
        const bool chatRow = rowKind.isEmpty() || rowKind == QStringLiteral("chat");
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !chatRow) {
            emit itemOpenRequested(rowKind, id);
            return true;
        }
        if (key->key() == Qt::Key_Delete && !chatRow) return true;
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            requestOpen(id);
            return true;
        }
        if (key->key() == Qt::Key_Delete) {
            requestDelete(id);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
