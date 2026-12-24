#pragma once

#include "widgets/librarydialog.h"

#include <QJsonObject>

class BlueprintPreview;
class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QVBoxLayout;

// New project: a name (required), a description, the folder (~/Magnite/projects/<slug> until edited by hand),
// an optional template and a tint. Create posts the ProjectCreate fields; a refusal from the service is shown
// under the field it concerns and the dialog stays open. Given a project, it edits that project's name,
// description and tint instead (its folder is changed with Locate…).
class BlueprintNewProjectDialog : public Ui::LibraryDialog {
    Q_OBJECT
public:
    BlueprintNewProjectDialog(BlueprintPreview *preview, const QString &templateId = {}, QWidget *parent = nullptr,
                              const QJsonObject &project = {});
    // What Create or Save sends: name, description and tint; for a new project also a folder and template when chosen.
    QJsonObject body() const;

signals:
    void created(const QJsonObject &project);

private:
    void addFolderAndTemplate(QVBoxLayout *form, const QString &templateId);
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
    bool m_folderEdited = false;
    bool m_pending = false;
};
