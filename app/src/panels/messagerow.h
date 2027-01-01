#pragma once
class QLabel;

#include "panels/chatbubble.h"
#include "attachments.h"
#include "panels/chattree.h"

#include <QWidget>

class QEnterEvent;
class QFocusEvent;
class QPlainTextEdit;
class QPushButton;
class VersionSwitcher;

// One message in the transcript: its bubble, aligned to the right for the user and to the
// left for the model. User rows have an edit pencil (shown on hover), an inline editor and,
// when the message has several versions, a version switcher underneath. Reply rows have an
// action row under the bubble that is always visible: copy, retry (latest reply only) and the
// version switcher. It knows the conversation-tree node it shows (0 until a streaming reply is committed).
class MessageRow : public QWidget {
    Q_OBJECT

public:
    MessageRow(ChatBubble::Role role, ChatTree::NodeId node, const QString &text, QWidget *parent);

    ChatBubble *bubble() const { return m_bubble; }
    ChatTree::NodeId node() const { return m_node; }
    void setNode(ChatTree::NodeId node);
    // User rows: read-only chips for the files sent with the message, above the bubble. A message with
    // files and no text shows only the chips.
    void setAttachments(const QList<Attachment> &items);

    // `index` is 0-based; the switcher is hidden unless `total` is above 1.
    void setVersion(int index, int total);
    // false disables the version arrows and the edit pencil (a reply is streaming, a send is being prepared…).
    void setActionsEnabled(bool enabled);
    // User rows only: true for a message that never got a reply, so saving it unchanged sends it again
    // instead of counting as a cancel.
    void setResendable(bool resendable) { m_resendable = resendable; }
    // Reply rows only: whether the retry button is offered (it is shown, and usable, only on the latest reply).
    void setRetryAvailable(bool available);
    // C6: "Qwen3-0.6B + my-adapter · 41 tok/s" under the reply, after its actions; long names are shortened in the middle.
    void setReplyMeta(const QString &text);
    // Turns only the version arrows on or off (they also stay off while an editor is open elsewhere).
    void setSwitcherEnabled(bool enabled);

    // User rows only. Swaps the bubble for an inline editor holding `text`. Silent: no signal.
    void beginEdit(const QString &text);
    // Closes the editor without a signal (used when another editor opens or the panel resets).
    void cancelEdit();
    bool isEditing() const { return m_editing; }

signals:
    void versionStep(ChatTree::NodeId node, int delta);
    void retryClicked(ChatTree::NodeId node);                        // the retry button was clicked
    void editRequested(ChatTree::NodeId node);                       // the pencil was clicked
    void editSaved(ChatTree::NodeId node, const QString &text);      // trimmed, non-empty and changed; the editor is already closed
    void editCancelled(ChatTree::NodeId node);                       // Esc, Cancel, or an empty/unchanged Save

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateEditButton();
    void updateRetryButton();
    void updateCopyButton();
    void updateActionsRow();        // reply rows: the row under the bubble shows only while it has something to offer
    void copyReply();
    void updateFocusPolicy();       // a row is a tab stop only while it has an action to offer
    void updateFocusWithin();       // keyboard focus on the row or one of its buttons keeps the buttons shown
    void closeEditor();
    void userCancel();
    void userSave();
    void resizeEditor();

    ChatBubble::Role m_role;
    QWidget *m_lineHost;          // holds the bubble and the pencil
    ChatBubble *m_bubble;
    QPushButton *m_editButton;    // null on reply rows
    QWidget *m_actionsRow;        // null on user rows: [copy] [retry] [version switcher] under the bubble
    QPushButton *m_copyButton;    // null on user rows
    QPushButton *m_retryButton;   // null on user rows
    QWidget *m_editor;            // null on reply rows
    QPlainTextEdit *m_editBox;
    VersionSwitcher *m_switcher;
    ChatTree::NodeId m_node;
    bool m_hover = false;
    bool m_focusWithin = false;
    bool m_editing = false;
    bool m_actionsEnabled = true;
    bool m_retryAvailable = false;
    bool m_resendable = false;
    QLabel *m_replyMeta = nullptr;
};
