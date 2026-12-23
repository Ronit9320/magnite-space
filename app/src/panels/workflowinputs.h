#pragma once

#include "attachments.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <optional>

class AttachmentTray;
class QLabel;
class QPlainTextEdit;

// The inputs of a workflow run: one text box for what is typed (plain text for a single text Input, otherwise
// a JSON object keyed by Input) and an attach button for file and folder Inputs, whose paths show as chips.
class WorkflowInputsForm : public QWidget {
    Q_OBJECT
public:
    explicit WorkflowInputsForm(QWidget *parent = nullptr);

    // Shows the Inputs of this revision or, for a node test, the input ports of one of its nodes.
    // Another workflow starts empty; the same one keeps what was filled in.
    void setRevision(const QJsonObject &revision, const QString &node = {});
    // What the run is given, keyed by Input. Empty while error() says why it can't be used.
    QJsonObject values() const;
    QString error() const;
    // Every Input has a path or some text.
    bool isComplete() const;

    QString text() const;
    void setText(const QString &text);
    // Replaces what the box says about the Inputs (sample data has its own wording).
    void setHint(const QString &placeholder, const QString &hint);
    // Shows the text box even though the graph names no Input to type.
    void setTextShown(bool shown);
    // An attached path fills at least one Input.
    bool hasPaths() const;

    static constexpr int kTextLimit = 128000;
    // Each attached path fills its Input; the typed text fills the others.
    static QJsonObject merge(const QJsonObject &contracts, const QList<Attachment> &files, const QString &text,
                             QString *error);

signals:
    void changed();
    void submitted();   // Enter in the text box

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QList<QJsonObject> pathInputs() const;
    // The Inputs no attached path fills.
    QJsonObject typedContracts() const;
    void refresh();
    void showError(const QString &text);
    QStringList pickPath();
    std::optional<Attachment> acceptPath(const QString &path, QString *error);

    QJsonObject m_revision;
    QString m_node;
    QString m_picked;   // the Input the attach menu chose for the next path
    QString m_ownPlaceholder;
    QString m_ownHint;
    bool m_forceText = false;
    bool m_textNeeded = false;
    AttachmentTray *m_paths = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QLabel *m_hint = nullptr;
    QLabel *m_error = nullptr;
};
