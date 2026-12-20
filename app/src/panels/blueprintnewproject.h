#pragma once

#include "widgets/librarydialog.h"

#include <QJsonObject>

class BlueprintPreview;
class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

// New project: a name (required), a description, the folder (~/Magnite/projects/<slug> until edited by hand),
// an optional template and a tint. Create posts the ProjectCreate fields; a refusal from the service is shown
// under the field it concerns and the dialog stays open.
class BlueprintNewProjectDialog : public Ui::LibraryDialog {
    Q_OBJECT
public:
    BlueprintNewProjectDialog(BlueprintPreview *preview, const QString &templateId = {}, QWidget *parent = nullptr);
    // The ProjectCreate body Create sends: name, description, tint, folder and, when chosen, template.
    QJsonObject body() const;

signals:
    void created(const QJsonObject &project);

private:
    void submit();
    void showError(const QString &error);

    BlueprintPreview *m_preview;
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
