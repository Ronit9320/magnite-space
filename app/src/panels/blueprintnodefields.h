#pragma once

#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QWidget>

class BlueprintPreview;
class ComboBox;
class DocumentList;
class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QVBoxLayout;

// The fields that configure one Blueprint node: kind, operation, name, the operation's
// setting, a live checkpoint or adapter binding, and the port editors. The Configure node
// dialog and the in-place inspector both host it.
class BlueprintNodeFields : public QWidget {
    Q_OBJECT
public:
    BlueprintNodeFields(BlueprintPreview &preview, const QString &kind, const QJsonObject &node,
                        QWidget *parent = nullptr);

    // The node as edited, or an empty object while error() is not empty.
    QJsonObject node() const;
    // Why the current fields cannot be saved, or empty.
    QString error() const;
    // Shows error() below the fields and focuses the field it is about. Returns false when valid.
    bool showError();
    // Port ids or types differ from the node the fields were built for.
    bool portsChanged() const;
    QJsonObject original() const { return m_original; }
    QWidget *firstField() const;
    // Leaves the live checkpoint or adapter picker out (a host that shows its own binding).
    void setBindingShown(bool shown);
    // Leaves out the descriptions and port notes (a host whose info panel explains the node).
    void setHelpShown(bool shown);
    // The blueprint being edited, which a Workflow step cannot run.
    void setCurrentBlueprint(const QString &id);

signals:
    void edited();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct PortEditor {
        QJsonObject port;
        QString direction;
        QLineEdit *name;
        ComboBox *type;
        QLineEdit *key;
        QWidget *row;
    };

    void loadOperations(const QString &preferred = {});
    void loadOptions();
    QString defaultName() const;
    static bool editableKeys(const QString &operation, const QString &side);
    void refreshBindings(const QString &selection);
    void appendPort(QVBoxLayout *rows, const QString &side, const QJsonObject &port, bool chooseType, bool editable);
    QJsonObject build(QString *error, QWidget **focus) const;
    void fail(const QString &message);
    void watchLine(QLineEdit *edit);

    BlueprintPreview &m_preview;
    const QJsonObject m_original;
    ComboBox *m_kind;
    ComboBox *m_choice = nullptr;
    ComboBox *m_operation;
    QLineEdit *m_name;
    QLabel *m_detail;
    bool m_helpShown = true;
    QLabel *m_error;
    QVBoxLayout *m_options;
    QWidget *m_fields = nullptr;
    QLineEdit *m_line = nullptr;
    ComboBox *m_binding = nullptr;
    QJsonObject m_resourcePort;
    QString m_resourceSide;
    QPlainTextEdit *m_text = nullptr;
    // Workflow steps: the child blueprint, its loaded revision (an editor graph), and the item Input.
    void pickChild(bool announce);
    // Search documents: every document, or only the chosen ones.
    void addDocumentScope(QVBoxLayout *body, const QJsonObject &node);
    void refreshDocuments();
    void chooseDocuments();
    ComboBox *m_scope = nullptr;
    DocumentList *m_documents = nullptr;
    QWidget *m_scopeRows = nullptr;
    QStringList m_documentIds;
    void refreshItemInputs();
    ComboBox *m_onFailure = nullptr;
    ComboBox *m_retries = nullptr;
    ComboBox *m_childPick = nullptr;
    ComboBox *m_itemPick = nullptr;
    QJsonObject m_childGraph;
    QString m_currentBlueprint;
    int m_childFetch = 0;
    // Operations with several settings (spec "settings"): node key → its field.
    QList<QPair<QString, QWidget *>> m_settings;
    struct Wire { QString title; QString type; QCheckBox *toggle; };
    QList<QPair<QString, Wire>> m_wires;
    QList<PortEditor> m_ports;
    bool m_bindingShown = true;
};
