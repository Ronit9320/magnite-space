#pragma once

#include "widgets/librarydialog.h"

#include <QJsonArray>
#include <QStringList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QVBoxLayout;

// One row per chosen document, each with a remove button. Used where something is limited to some of the
// Knowledge documents: a Search documents step, and a new project's template.
class DocumentList : public QWidget {
    Q_OBJECT
public:
    struct Row {
        QString id;
        QString name;
        QString note;          // a second line, such as why the document can't be used
        bool problem = false;  // the note is about something to fix
    };
    explicit DocumentList(QWidget *parent = nullptr);
    void setRows(const QList<Row> &rows);

signals:
    void removed(const QString &id);

private:
    QVBoxLayout *m_rows;
};

// A searchable list of the Knowledge documents; click the ones to use.
class DocumentPickerDialog : public Ui::LibraryDialog {
    Q_OBJECT
public:
    static constexpr int kLimit = 64;  // the most documents one search step takes
    // documents: as GET /rag/documents lists them. error: why they could not be listed, or empty.
    DocumentPickerDialog(const QJsonArray &documents, const QStringList &chosen, const QString &error = {},
                         QWidget *parent = nullptr);
    QStringList chosen() const;

private:
    void refresh();

    QLineEdit *m_filter;
    QListWidget *m_list;
    QLabel *m_count;
};
