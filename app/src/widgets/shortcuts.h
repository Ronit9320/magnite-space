#pragma once
#include <QKeyEvent>
#include <QKeySequence>
#include <QSettings>

// Use these sequences for both activation and platform-native reference text.
namespace Shortcuts {
inline QKeySequence settings() {
    return QKeySequence(Qt::CTRL | Qt::Key_Comma);
}
inline QKeySequence keyboardShortcuts() {
    return QKeySequence(Qt::CTRL | Qt::Key_Slash);
}
inline QKeySequence newChat() {
    return QKeySequence(QKeySequence::New);
}
inline QKeySequence workspace(int index) {
    return QKeySequence(Qt::CTRL | (Qt::Key_1 + index));
}
inline QKeySequence collapseSidebar() {
    return QKeySequence(Qt::CTRL | Qt::Key_B);
}
inline QKeySequence modifiedSend() {
    return QKeySequence(Qt::CTRL | Qt::Key_Enter);
}
inline QKeySequence newLine() {
    return QKeySequence(Qt::SHIFT | Qt::Key_Enter);
}
// Whether a key press in a message box sends it, following Settings > Send messages with.
inline bool sends(const QKeyEvent* key) {
    return (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
        && !(key->modifiers() & Qt::ShiftModifier)
        && (QSettings().value("chat/sendKey", "enter").toString() != "modified"
            || (key->modifiers() & Qt::ControlModifier));
}
inline QString label(const QKeySequence& sequence) {
    return sequence.toString(QKeySequence::NativeText);
}
} // namespace Shortcuts
