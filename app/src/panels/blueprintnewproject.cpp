#include "panels/blueprintnewproject.h"

#include "panels/blueprintlauncher.h"
#include "panels/blueprintpreview.h"
#include "theme.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextCursor>
#include <QToolButton>

namespace {

const QStringList kTints{"orange", "purple", "blue", "green", "amber", "slate"};

QLabel *fieldLabel(const QString &text, QWidget *editor, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setObjectName("cardMeta");
    label->setBuddy(editor);
    editor->setAccessibleName(text);
    return label;
}

QLabel *errorLabel(const char *name, QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->hide();
    return label;
}

// A folder as people type it: "~" stands for the home folder.
QString expanded(const QString &folder) {
    const auto text = folder.trimmed();
    if (text == "~") return QDir::homePath();
    if (text.startsWith("~/")) return QDir::homePath() + text.mid(1);
    return text;
}

QString shown(const QString &folder) {
    const auto home = QDir::homePath();
    return folder.startsWith(home + "/") ? "~" + folder.mid(home.size()) : folder;
}

// What the service will pick when the folder is left alone: the slug, or slug-2, slug-3… when it is taken.
QString freeFolder(const QString &slug) {
    const auto base = QDir::homePath() + "/Magnite/projects/" + slug;
    auto folder = base;
    for (int number = 2; QFileInfo(folder).exists() || QFileInfo(folder).isSymLink(); ++number)
        folder = base + "-" + QString::number(number);
    return folder;
}

// A round swatch of a tint; the checked one gets a ring from the stylesheet.
class TintSwatch : public QToolButton {
public:
    TintSwatch(const QString &tint, QWidget *parent) : QToolButton(parent), m_tint(tint) {
        setObjectName("projectTint");
        setProperty("tint", tint);
        setCheckable(true);
        setFixedSize(28, 28);
        setCursor(Qt::PointingHandCursor);
        auto name = tint;
        name[0] = name[0].toUpper();
        setAccessibleName(name);
        setToolTip(name);
    }
protected:
    void paintEvent(QPaintEvent *event) override {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(BlueprintLauncher::tintColor(m_tint));
        painter.drawEllipse(rect().adjusted(6, 6, -6, -6));
    }
private:
    QString m_tint;
};

}  // namespace

BlueprintNewProjectDialog::BlueprintNewProjectDialog(BlueprintPreview *preview, const QString &templateId, QWidget *parent,
                                                     const QJsonObject &project)
    : Ui::LibraryDialog(parent, project.isEmpty() ? "New project" : "Edit project", project.isEmpty() ? "Create" : "Save"),
      m_preview(preview), m_projectId(project["id"].toString()) {
    setObjectName(m_projectId.isEmpty() ? "blueprintNewProject" : "blueprintEditProject");
    setMinimumWidth(520);
    auto *form = this->form();

    m_name = new QLineEdit(this);
    m_name->setObjectName("projectNameField");
    m_name->setMaxLength(80);
    m_name->setPlaceholderText("e.g. Invoice sorter");
    form->addWidget(fieldLabel("Name", m_name, this));
    form->addWidget(m_name);
    m_nameError = errorLabel("projectNameError", this);
    form->addWidget(m_nameError);

    m_description = new QPlainTextEdit(this);
    m_description->setObjectName("projectDescriptionField");
    m_description->setPlaceholderText("What this project's workflows are for (optional)");
    m_description->setTabChangesFocus(true);
    m_description->setFixedHeight(72);
    connect(m_description, &QPlainTextEdit::textChanged, this, [this] {
        constexpr int limit = 500;   // the service refuses longer ones
        if (m_description->toPlainText().size() <= limit) return;
        auto cursor = m_description->textCursor();
        const int at = cursor.position();
        const int extra = int(m_description->toPlainText().size()) - limit;
        cursor.setPosition(qMax(0, at - extra));
        cursor.setPosition(qMax(extra, at), QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    });
    form->addWidget(fieldLabel("Description", m_description, this));
    form->addWidget(m_description);

    if (m_projectId.isEmpty()) addFolderAndTemplate(form, templateId);

    auto *tintRow = new QHBoxLayout;
    tintRow->setSpacing(4);
    m_tints = new QButtonGroup(this);
    m_tints->setExclusive(true);
    for (const auto &tint : kTints) {
        auto *swatch = new TintSwatch(tint, this);
        m_tints->addButton(swatch);
        tintRow->addWidget(swatch);
        if (tint == project["tint"].toString("orange")) swatch->setChecked(true);
    }
    tintRow->addStretch(1);
    auto *tintLabel = new QLabel("Tint", this);
    tintLabel->setObjectName("cardMeta");
    form->addWidget(tintLabel);
    form->addLayout(tintRow);

    m_formError = errorLabel("projectFormError", this);
    form->addWidget(m_formError);

    auto *create = acceptButton();
    create->setObjectName("projectCreate");
    create->setEnabled(false);
    disconnect(create, &QPushButton::clicked, this, &QDialog::accept);
    connect(create, &QPushButton::clicked, this, &BlueprintNewProjectDialog::submit);
    addActions();

    connect(m_name, &QLineEdit::textChanged, this, [this](const QString &name) {
        m_nameError->hide();
        m_formError->hide();
        const auto trimmed = name.trimmed();
        if (m_folder && !m_folderEdited) {
            m_folder->setText(trimmed.isEmpty() ? QString()
                                                : shown(freeFolder(BlueprintPreview::projectSlug(trimmed))));
            m_folderError->hide();
        }
        updateAccept();
    });
    connect(m_name, &QLineEdit::returnPressed, this, [this] { if (acceptButton()->isEnabled()) submit(); });
    if (!m_projectId.isEmpty()) {
        m_name->setText(project["name"].toString());
        m_description->setPlainText(project["description"].toString());
        m_name->selectAll();
    }
    m_name->setFocus();
}

// Where a new project's files go, and what it starts with.
void BlueprintNewProjectDialog::addFolderAndTemplate(QVBoxLayout *form, const QString &templateId) {
    m_folder = new QLineEdit(this);
    m_folder->setObjectName("projectFolderField");
    m_folder->setPlaceholderText("~/Magnite/projects/…");
    auto *browse = new Button("Browse…", this);
    browse->setObjectName("projectBrowse");
    browse->setAutoDefault(false);
    auto *folderRow = new QHBoxLayout;
    folderRow->setSpacing(8);
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(browse);
    form->addWidget(fieldLabel("Folder", m_folder, this));
    form->addLayout(folderRow);
    m_folderError = errorLabel("projectFolderError", this);
    form->addWidget(m_folderError);
    auto *folderNote = new QLabel("Input files and results are kept in this folder. Workflows and run history stay in Magnite.", this);
    folderNote->setObjectName("hubMeta");
    folderNote->setWordWrap(true);
    form->addWidget(folderNote);

    m_template = new QComboBox(this);
    m_template->setObjectName("projectTemplate");
    m_template->addItem("None", QString());
    form->addWidget(fieldLabel("Template", m_template, this));
    form->addWidget(m_template);

    connect(m_folder, &QLineEdit::textEdited, this, [this] { m_folderEdited = true; });
    connect(m_folder, &QLineEdit::textChanged, this, [this] {
        m_folderError->hide();
        updateAccept();
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto start = QDir(expanded(m_folder->text())).exists() ? expanded(m_folder->text()) : QDir::homePath();
        const auto chosen = QFileDialog::getExistingDirectory(this, "Choose the project folder", start);
        if (chosen.isEmpty()) return;
        m_folderEdited = true;
        m_folder->setText(shown(chosen));
    });

    m_preview->templates([self = QPointer(this), templateId](const QJsonObject &reply, const QString &) {
        if (!self) return;
        for (const auto &value : reply["items"].toArray()) {
            const auto item = value.toObject();
            self->m_template->addItem(item["name"].toString(), item["id"].toString());
        }
        const int chosen = self->m_template->findData(templateId);
        if (!templateId.isEmpty() && chosen >= 0) self->m_template->setCurrentIndex(chosen);
    });
}

void BlueprintNewProjectDialog::updateAccept() {
    acceptButton()->setEnabled(!m_pending && !m_name->text().trimmed().isEmpty()
                               && (!m_folder || !m_folder->text().trimmed().isEmpty()));
}

QJsonObject BlueprintNewProjectDialog::body() const {
    QJsonObject body{{"name", m_name->text().trimmed()}, {"description", m_description->toPlainText().trimmed()},
                     {"tint", m_tints->checkedButton() ? m_tints->checkedButton()->property("tint").toString() : QString("orange")}};
    if (m_folderEdited) body["folder"] = expanded(m_folder->text());   // else the service picks a free one
    const auto chosen = m_template ? m_template->currentData().toString() : QString();
    if (!chosen.isEmpty()) body["template"] = chosen;
    return body;
}

void BlueprintNewProjectDialog::submit() {
    if (m_pending || m_name->text().trimmed().isEmpty()) return;
    m_pending = true;
    updateAccept();
    m_nameError->hide();
    if (m_folderError) m_folderError->hide();
    m_formError->hide();
    const auto finished = [self = QPointer(this)](const QJsonObject &project, const QString &error) {
        if (!self) return;
        self->m_pending = false;
        self->updateAccept();
        if (!error.isEmpty()) { self->showError(error); return; }
        if (self->m_projectId.isEmpty()) emit self->created(project);
        self->accept();
    };
    if (m_projectId.isEmpty()) m_preview->createProject(body(), finished);
    else m_preview->updateProject(m_projectId, body(), finished);
}

// A refusal goes under the field it is about: the name, the folder, or (anything else) above the buttons.
void BlueprintNewProjectDialog::showError(const QString &error) {
    QLabel *target = m_formError;
    if (error.startsWith("A project with that name")) target = m_nameError;
    else if (m_folderError && (error.contains("folder", Qt::CaseInsensitive) || error.startsWith("Magnite cannot write in "))) target = m_folderError;
    else if (error.contains("name", Qt::CaseInsensitive)) target = m_nameError;
    target->setText(error);
    target->show();
}
