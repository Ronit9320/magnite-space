#pragma once

#include "widgets/librarydialog.h"

#include <QScrollArea>
#include <functional>

class ChatPanel;
class ChatStore;

// Settings → Chat → Archived chats: every archived conversation, to restore to Recents or delete.
class ArchivedChatsDialog : public Ui::LibraryDialog {
    Q_OBJECT

public:
    ArchivedChatsDialog(ChatStore *store, ChatPanel *chat, QWidget *parent);

    // Asks before deleting (Settings → General → Confirmations can turn that off). Replaceable for checks.
    std::function<bool(const QString &title)> confirmDelete;

private:
    void rebuild();

    ChatStore *m_store;
    ChatPanel *m_chat;
    QScrollArea *m_scroll;
    QLabel *m_status;
};
