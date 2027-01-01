#include "panels/archivedchats.h"

#include "panels/chatpanel.h"
#include "panels/chatstore.h"
#include "widgets/chathistorylist.h"
#include "widgets/confirmation.h"

#include <QSettings>

namespace {
constexpr int kWidth = 560;
constexpr int kMaxHeight = 560;
}

ArchivedChatsDialog::ArchivedChatsDialog(ChatStore *store, ChatPanel *chat, QWidget *parent)
    : LibraryDialog(parent, tr("Archived chats"), tr("Done")), m_store(store), m_chat(chat),
      m_scroll(new QScrollArea(this)), m_status(new QLabel(this)) {
    setObjectName("archivedChatsDialog");
    confirmDelete = [this](const QString &title) {
        return Ui::confirmRemoval(this, tr("Delete conversation?"), tr("Delete “%1” and all its versions? This cannot be undone.").arg(title));
    };
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    form()->addWidget(m_scroll, 1);
    m_status->setObjectName("settingsHint");
    m_status->setWordWrap(true);
    m_status->hide();
    form()->addWidget(m_status);
    addActions(false);
    // A row's own button asks for the change, so the rows are replaced once its click is over.
    connect(store, &ChatStore::changed, this, &ArchivedChatsDialog::rebuild, Qt::QueuedConnection);
    rebuild();
}

void ArchivedChatsDialog::rebuild() {
    auto *host = new QWidget;
    host->setObjectName("archivedChats");
    auto *column = new QVBoxLayout(host);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    const auto chats = m_store->archived();
    if (chats.isEmpty()) {
        auto *none = new QLabel(tr("No archived chats. To archive one, open its menu in Recents and choose Archive."), host);
        none->setObjectName("archivedChatsEmpty");
        none->setWordWrap(true);
        column->addWidget(none);
    }
    const QDateTime now = QDateTime::currentDateTime();
    for (const ChatSummary &chat : chats) {
        auto *row = new QFrame(host);
        row->setObjectName("archivedChatRow");
        row->setProperty("chatId", chat.id);
        row->setProperty("first", column->count() == 0);
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0, 10, 0, 10);
        line->setSpacing(8);
        auto *text = new QVBoxLayout;
        text->setSpacing(2);
        auto *title = new QLabel(row);
        title->setObjectName("settingsRowTitle");
        title->setTextFormat(Qt::PlainText);
        title->ensurePolished();
        title->setText(title->fontMetrics().elidedText(chat.title, Qt::ElideRight, 300));
        title->setToolTip(chat.title);
        text->addWidget(title);
        const QString age = ChatHistoryList::relativeAge(chat.updated, now);
        auto *when = new QLabel(age == "now" ? tr("Last message just now") : tr("Last message %1 ago").arg(age), row);
        when->setObjectName("settingsHint");
        text->addWidget(when);
        line->addLayout(text, 1);
        auto *restore = new Button(tr("Restore"), row);
        restore->setObjectName("archivedRestore");
        restore->setAutoDefault(false);
        restore->setAccessibleName(tr("Restore %1").arg(chat.title));
        line->addWidget(restore);
        auto *remove = new Button(tr("Delete…"), row);
        remove->setObjectName("destructiveBtn");
        remove->setAutoDefault(false);
        remove->setAccessibleName(tr("Delete %1").arg(chat.title));
        line->addWidget(remove);
        const auto report = [this](const QString &what) {
            m_status->setText(what + (m_store->lastError().isEmpty() ? QString() : " " + m_store->lastError()));
            m_status->show();
        };
        connect(restore, &QPushButton::clicked, this, [this, report, id = chat.id] {
            if (!m_store->setArchived(id, false)) report(tr("Could not restore that chat."));
        });
        connect(remove, &QPushButton::clicked, this, [this, report, chat] {
            if (QSettings().value("chat/confirmDelete", true).toBool() && !confirmDelete(chat.title)) return;
            if (!m_chat->deleteChat(chat.id)) report(tr("Could not delete that chat."));
        });
        column->addWidget(row);
    }
    column->addStretch(1);
    const bool refocus = focusWidget() && m_scroll->isAncestorOf(focusWidget());
    m_scroll->setWidget(host);   // deletes the rows it replaces
    fitToContent(m_scroll, kWidth, kMaxHeight);
    if (refocus) acceptButton()->setFocus();   // the row that had it is gone
}
