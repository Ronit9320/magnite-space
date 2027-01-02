#pragma once

#include "panels/chatstore.h"

#include <QDateTime>
#include <QList>
#include <QSet>
#include <functional>
#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPushButton;
class QTimer;

// A Recents row that is not a chat: a training run or a blueprint project.
struct RecentItem {
    QString id, kind /* "run" | "blueprint" */, title, meta /* a live run's percent */;
    bool live = false;
    QDateTime updated;   // places it among the chats, newest first
    bool operator==(const RecentItem &) const = default;
};

// The saved chats under "Playground" in the left menu: a "New chat" row and a list that shows about
// five chats and scrolls for the rest. It only asks (signals); the controller does the work.
class ChatHistoryList : public QWidget {
    Q_OBJECT

public:
    static constexpr int kVisibleRows = 5;
    static constexpr int kRowHeight = 30;
    static constexpr int kSectionKeyRole = Qt::UserRole + 1;   // set on heading rows only
    // The Conversations workspace paints its own rows (ConversationRowDelegate) from these roles.
    static constexpr int kKindRole = Qt::UserRole + 2;      // RowKind
    static constexpr int kNestedRole = Qt::UserRole + 3;    // a chat listed under a project
    static constexpr int kUpdatedRole = Qt::UserRole + 4;   // a chat's last change, for its age
    static constexpr int kCountRole = Qt::UserRole + 5;     // a project's chat count
    static constexpr int kFoldedRole = Qt::UserRole + 6;    // a heading whose group is folded
    static constexpr int kRecentKindRole = Qt::UserRole + 7; // "chat", "run" or "blueprint": the row's kind icon
    static constexpr int kLiveRole = Qt::UserRole + 8;      // a run still training
    static constexpr int kMetaRole = Qt::UserRole + 9;      // shown instead of the age (a live run's percent)
    static constexpr int kShownRole = Qt::UserRole + 10;    // the row of what the workspace on screen shows
    static constexpr int kWorkspaceRowHeight = 28;
    static constexpr int kWorkspaceSectionHeight = 34;   // a section label sits low, with air above it
    enum RowKind { ChatRow = 0, SectionRow = 1, ProjectRow = 2 };

    // How long ago, in the few characters a row has room for: "now", "5m", "2h", "3d", "2w", "3mo", "1y".
    static QString relativeAge(const QDateTime &when, const QDateTime &now);

    explicit ChatHistoryList(QWidget *parent = nullptr);

    void useConversationWorkspace();
    void setProjectLookup(std::function<QStringList(const QString &)> lookup);

    // What the workspace on screen shows, which is the only row that reads as selected: the open chat (kind
    // "chat", no id), one run or Blueprint project, or nothing (an empty kind).
    void setShown(const QString &kind, const QString &id = {});
    QString shownKind() const { return m_shownKind; }
    // Replaces the rows. The shown row is highlighted; the scroll position is kept.
    void setChats(const QList<ChatSummary> &chats, const QString &openId);
    // True while a saved chat is open; false on a new, not yet saved conversation.
    bool hasOpenChat() const { return !m_openId.isEmpty(); }
    // Training runs and blueprint projects listed with the chats.
    void setExtraItems(const QList<RecentItem> &items);
    QList<RecentItem> extraItems() const { return m_extraItems; }
    // "N chats could not be read" under the list (hidden at zero). Damaged chat files are never touched.
    void setUnreadableCount(int count);
    // While busy (a reply streaming, a send prepared, a model loading, an editor open): New chat and opening
    // are off, and so are the open chat's own actions.
    void setBusy(bool busy);
    // Re-tints icons for the current light or dark theme.
    void refreshIcons();
    // The Pin / Rename / Archive / Delete menu for one chat. The caller shows it (exec) and deletes it.
    QMenu *contextMenuFor(const QString &id);

signals:
    void newChatRequested();
    void openRequested(const QString &id);
    // A row that is not a chat (kind "run" or "blueprint") was opened.
    void itemOpenRequested(const QString &kind, const QString &id);
    void renameRequested(const QString &id);
    void pinRequested(const QString &id, bool pinned);
    void archiveRequested(const QString &id);
    void deleteRequested(const QString &id);
    void openChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QString idOf(int row) const;
    void highlightShown();
    void requestOpen(const QString &id);
    void requestDelete(const QString &id);
    bool isSection(int row) const;
    void toggleSection(const QString &key);
    QIcon sectionIcon(const QString &key, bool project) const;
    void showMenuAt(const QPoint &viewportPos);
    void showMenuFor(const QString &id, const QPoint &globalPos);
    void updateHeights();
    void rebuild();

    std::function<QStringList(const QString &)> m_projectLookup;
    QList<ChatSummary> m_chats;
    QList<RecentItem> m_extraItems;
    QLineEdit *m_search = nullptr;
    QPushButton *m_searchToggle = nullptr;
    QPushButton *m_new = nullptr;
    QListWidget *m_list = nullptr;
    QLabel *m_notice = nullptr;
    QTimer *m_ageTimer = nullptr;   // repaints the ages once a minute
    QString m_openId;
    QString m_shownKind = QStringLiteral("chat"), m_shownId;
    QSet<QString> m_collapsed;   // section keys the user folded: "pinned", "projects", "recents", "project:<name>"
    bool m_busy = false;
};
