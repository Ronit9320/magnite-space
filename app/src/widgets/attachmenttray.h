#pragma once

#include "attachments.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include <functional>
#include <optional>

class QPushButton;
class QWidget;

// A read-only chip for one attachment (file name, kind · size, and an × when `onRemove` is set).
// objectName "attachmentChip"; the × is "attachmentChipRemove" with accessible name "Remove <name>".
QWidget *attachmentChip(const Attachment &item, QWidget *parent, std::function<void()> onRemove = {},
                        bool reading = false);
// A row of read-only chips (objectName "messageAttachments"), or nullptr for none.
QWidget *attachmentChipRow(const QList<Attachment> &items, QWidget *parent);

// The "+" and the chips of one composer. Picking files and dropping them both go through addPaths().
// Extract mode asks the backend for each file's text; PathOnly mode lets the host turn a path into an
// attachment (Blueprint: a workflow file/folder Input).
class AttachmentTray : public QObject {
    Q_OBJECT

public:
    enum class Mode { Extract, PathOnly };
    using Reply = std::function<void(int status, const QJsonObject &body)>;
    using Extractor = std::function<void(const QString &path, int reserve, Reply done)>;
    // PathOnly: returns the attachment for `path`, or nullopt with `error` set to the warning.
    using PathHandler = std::function<std::optional<Attachment>(const QString &path, QString *error)>;
    // Replaces the file dialog behind "+" (Blueprint picks a file or a folder per Input).
    using Picker = std::function<QStringList()>;

    AttachmentTray(Mode mode, QWidget *parent);

    QPushButton *button() const { return m_button; }   // "composerAttach"
    QWidget *chips() const { return m_chips; }         // "attachmentChips", hidden while empty
    // Files dropped on these widgets are attached instead of pasted as text.
    void addDropTarget(QWidget *target);

    void setExtractor(Extractor extractor) { m_extractor = std::move(extractor); }
    void setPathHandler(PathHandler handler) { m_pathHandler = std::move(handler); }
    void setPicker(Picker picker) { m_picker = std::move(picker); }
    void setReserve(int tokens) { m_reserve = tokens; }

    void addPaths(const QStringList &paths);
    void remove(int index);
    void clear();
    QList<Attachment> attachments() const;   // finished ones, in order
    bool busy() const;                        // a file is still being read
    bool isEmpty() const { return m_entries.isEmpty(); }

signals:
    void changed();
    void warning(const QString &text);        // empty: clear the previous warning

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Entry {
        quint64 id = 0;
        Attachment item;
        bool reading = false;
    };
    void pick();
    void finish(quint64 id, int status, const QJsonObject &body);
    void enforceFit();
    void flushWarnings();
    void rebuild();
    int indexOf(quint64 id) const;

    Mode m_mode;
    QPushButton *m_button = nullptr;
    QWidget *m_chips = nullptr;
    QList<Entry> m_entries;
    QStringList m_warnings;   // collected while a pick is being read, shown together
    Extractor m_extractor;
    PathHandler m_pathHandler;
    Picker m_picker;
    int m_reserve = 256;
    int m_contextLimit = 0;   // from the last extraction; 0 = unknown
    quint64 m_nextId = 1;
    QString m_lastFolder;
};
