#pragma once

#include "widgets/librarydialog.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

class BlueprintPreview;
class BusyDots;
class DocumentList;
class ProgressBar;
class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QNetworkReply;
class QPlainTextEdit;
class QTimer;
class QVBoxLayout;

// New project: a name (required), a description, the folder (~/Magnite/projects/<slug> until edited by hand),
// an optional template and a tint. Create posts the ProjectCreate fields; a refusal from the service is shown
// under the field it concerns and the dialog stays open. Given a project, it edits that project's name,
// description and tint instead (its folder is changed with Locate…).
//
// A template that needs documents and a model ("Ask my documents") asks for both. Files picked here are added to
// Knowledge when Create is clicked; if one cannot be added, no project is made and the file says why.
class BlueprintNewProjectDialog : public Ui::LibraryDialog {
    Q_OBJECT
public:
    BlueprintNewProjectDialog(BlueprintPreview *preview, const QString &templateId = {}, QWidget *parent = nullptr,
                              const QJsonObject &project = {});
    // What Create or Save sends: name, description and tint; for a new project also a folder and template when chosen.
    QJsonObject body() const;
    // Files to add to Knowledge for the template, as Add PDF… picks them.
    void addFiles(const QStringList &paths);
    void done(int result) override;

signals:
    // asks: the template was one that answers questions from documents.
    void created(const QJsonObject &project, bool asks);

private:
    void addFolderAndTemplate(QVBoxLayout *form, const QString &templateId);
    void addDocumentChoices(QVBoxLayout *form);
    // The chosen template needs documents and a model.
    bool asks() const;
    void showChoices();
    void fit();
    void refreshModels();
    void refreshDocuments();
    void chooseDocuments();
    void addNextFile();
    void setAdding(bool adding);
    void create();
    void updateAccept();
    void submit();
    void showError(const QString &error);

    BlueprintPreview *m_preview;
    QString m_projectId;   // the project being edited, or empty for a new one
    QLineEdit *m_name = nullptr;
    QPlainTextEdit *m_description = nullptr;
    QLineEdit *m_folder = nullptr;
    QComboBox *m_template = nullptr;
    QButtonGroup *m_tints = nullptr;
    QLabel *m_nameError = nullptr;
    QLabel *m_folderError = nullptr;
    QLabel *m_formError = nullptr;
    // A document of the template: in Knowledge once it has an id, until then a file to add.
    struct Document { QString id; QString path; QString name; QString problem; };
    QList<Document> m_documents;
    QWidget *m_choices = nullptr;
    QList<QWidget *> m_extras;  // fields left out while the template asks for more
    DocumentList *m_documentList = nullptr;
    QComboBox *m_model = nullptr;
    QLabel *m_modelNote = nullptr;
    QWidget *m_progress = nullptr;
    QLabel *m_progressText = nullptr;
    ProgressBar *m_progressBar = nullptr;
    BusyDots *m_progressDots = nullptr;
    QTimer *m_activity = nullptr;
    QPointer<QNetworkReply> m_reply;   // the file being added
    bool m_closed = false;
    bool m_folderEdited = false;
    bool m_pending = false;
    bool m_templatePending = false;   // the template the dialog was opened for has not arrived
};
