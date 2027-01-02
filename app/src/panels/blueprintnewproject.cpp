#include "panels/blueprintnewproject.h"

#include "panels/blueprintlauncher.h"
#include "panels/blueprintpreview.h"
#include "panels/documentpicker.h"
#include "theme.h"
#include "widgets/busydots.h"
#include "widgets/progressbar.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollArea>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <algorithm>
#include <utility>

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
    auto *descriptionLabel = fieldLabel("Description", m_description, this);
    form->addWidget(descriptionLabel);
    form->addWidget(m_description);
    m_extras = {descriptionLabel, m_description};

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
    m_extras << tintLabel;
    for (auto *swatch : m_tints->buttons()) m_extras << swatch;

    if (m_projectId.isEmpty()) {
        m_progress = new QWidget(this);
        auto *progress = new QVBoxLayout(m_progress);
        progress->setContentsMargins(0, 0, 0, 0);
        progress->setSpacing(6);
        auto *line = new QHBoxLayout;
        line->setSpacing(8);
        m_progressDots = new BusyDots(16, m_progress);
        line->addWidget(m_progressDots);
        m_progressText = new QLabel(m_progress);
        m_progressText->setObjectName("projectProgress");
        m_progressText->setTextFormat(Qt::PlainText);
        m_progressText->setWordWrap(true);
        line->addWidget(m_progressText, 1);
        progress->addLayout(line);
        m_progressBar = new ProgressBar(m_progress);
        m_progressBar->setTextVisible(false);
        m_progressBar->hide();
        progress->addWidget(m_progressBar);
        auto *note = new QLabel("If you cancel, documents already added stay in Knowledge.", m_progress);
        note->setObjectName("hubMeta");
        note->setWordWrap(true);
        progress->addWidget(note);
        m_progress->hide();
        form->addWidget(m_progress);
        m_activity = new QTimer(this);
        m_activity->setInterval(500);
        connect(m_activity, &QTimer::timeout, this, [this] {
            m_preview->knowledgeActivity([self = QPointer(this)](const QJsonObject &activity, const QString &error) {
                if (!self || !self->m_reply || !error.isEmpty() || !activity["active"].toBool()) return;
                const int total = activity["total"].toInt(), count = activity["done"].toInt();
                self->m_progressBar->setVisible(total > 0);
                if (total <= 0) return;
                self->m_progressBar->setRange(0, total);
                self->m_progressBar->setValue(qMin(count, total));
            });
        });
    }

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
    addDocumentChoices(form);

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

    m_templatePending = !templateId.isEmpty();
    m_preview->templates([self = QPointer(this), templateId](const QJsonObject &reply, const QString &) {
        if (!self) return;
        self->m_templatePending = false;
        for (const auto &value : reply["items"].toArray()) {
            const auto item = value.toObject();
            self->m_template->addItem(item["name"].toString(), item["id"].toString());
            self->m_template->setItemData(self->m_template->count() - 1, item["needs"].toArray().contains("documents"),
                                          Qt::UserRole + 1);
        }
        const int chosen = self->m_template->findData(templateId);
        if (!templateId.isEmpty() && chosen >= 0) {
            self->m_template->setCurrentIndex(chosen);
        } else if (!templateId.isEmpty() && self->m_formError) {
            self->m_formError->setText("The template could not be loaded. Close this window and try again, "
                                       "or click Create for an empty project.");
            self->m_formError->show();
            self->fit();
        }
        self->updateAccept();
    });
}

// The documents and the model of a template that needs them, hidden for the others.
void BlueprintNewProjectDialog::addDocumentChoices(QVBoxLayout *form) {
    m_choices = new QWidget(this);
    auto *choices = new QVBoxLayout(m_choices);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setSpacing(8);
    auto *title = new QLabel("Documents to ask about", m_choices);
    title->setObjectName("cardMeta");
    choices->addWidget(title);
    auto *scroll = new QScrollArea(m_choices);
    scroll->setObjectName("projectDocuments");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *holder = new QWidget;
    auto *held = new QVBoxLayout(holder);
    held->setContentsMargins(0, 0, 0, 0);
    m_documentList = new DocumentList(holder);
    held->addWidget(m_documentList);
    held->addStretch(1);
    scroll->setWidget(holder);
    choices->addWidget(scroll);
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    auto *add = new Button("Add PDF…", m_choices);
    add->setObjectName("projectAddPdf");
    auto *choose = new Button("Choose from Knowledge…", m_choices);
    choose->setObjectName("projectChooseDocuments");
    for (auto *button : {add, choose}) {
        button->setAutoDefault(false);
        buttons->addWidget(button);
    }
    buttons->addStretch(1);
    choices->addLayout(buttons);

    m_model = new QComboBox(m_choices);
    m_model->setObjectName("projectModel");
    choices->addWidget(fieldLabel("Model that answers", m_model, m_choices));
    choices->addWidget(m_model);
    m_modelNote = new QLabel(m_choices);
    m_modelNote->setObjectName("hubMeta");
    m_modelNote->setWordWrap(true);
    choices->addWidget(m_modelNote);
    form->addWidget(m_choices);

    connect(add, &QPushButton::clicked, this, [this] {
        addFiles(QFileDialog::getOpenFileNames(this, "Add documents", QDir::homePath(),
                                               "PDF files (*.pdf);;Documents (*.pdf *.txt *.md *.html)"));
    });
    connect(choose, &QPushButton::clicked, this, &BlueprintNewProjectDialog::chooseDocuments);
    connect(m_documentList, &DocumentList::removed, this, [this](const QString &key) {
        m_documents.removeIf([&key](const Document &document) { return key == (document.id.isEmpty() ? document.path : document.id); });
        m_formError->hide();
        refreshDocuments();
    });
    connect(m_model, &QComboBox::currentIndexChanged, this, &BlueprintNewProjectDialog::updateAccept);
    connect(m_template, &QComboBox::currentIndexChanged, this, &BlueprintNewProjectDialog::showChoices);
    connect(m_preview, &BlueprintPreview::optionsChanged, this, &BlueprintNewProjectDialog::refreshModels);
    m_choices->hide();
    refreshModels();
    refreshDocuments();
    if (m_preview->live()) m_preview->refreshOptions();
}

bool BlueprintNewProjectDialog::asks() const { return m_template && m_template->currentData(Qt::UserRole + 1).toBool(); }

void BlueprintNewProjectDialog::showChoices() {
    m_choices->setVisible(asks());
    // Room for what the template needs: the description and tint can be set later with Edit project.
    for (auto *extra : std::as_const(m_extras)) extra->setVisible(!asks());
    if (m_formError) m_formError->hide();
    updateAccept();
    fit();
}

// As tall as its fields, at the width it has: adjustSize() stops at two thirds of the screen and squashes them.
void BlueprintNewProjectDialog::fit() {
    if (!isVisible()) return;
    layout()->activate();
    const int wanted = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width()) : sizeHint().height();
    resize(width(), wanted);
}

void BlueprintNewProjectDialog::refreshModels() {
    const auto before = m_model->currentData().toString();
    {
        const QSignalBlocker blocker(m_model);
        m_model->clear();
        for (const auto &value : m_preview->fixtures()["models"].toArray()) {
            const auto model = value.toObject();
            if (!model["generates"].toBool(true)) continue;   // a Knowledge embedding model
            m_model->addItem(model["name"].toString() + (model["format"] == "gguf" ? " · GGUF" : ""), model["id"].toString());
        }
        const bool any = m_model->count() > 0;
        // One model is the answer; with several, which one is the person's choice.
        if (m_model->count() != 1) m_model->insertItem(0, any ? "Choose a model" : "No models yet", QString());
        m_model->setEnabled(any);
        m_model->setCurrentIndex(qMax(0, m_model->findData(before)));
        m_modelNote->setText(any ? "Larger models answer better and need more memory."
                                 : "Download a model in Models first.");
    }
    updateAccept();
}

void BlueprintNewProjectDialog::refreshDocuments() {
    QList<DocumentList::Row> rows;
    for (const auto &document : std::as_const(m_documents)) {
        const bool added = !document.id.isEmpty();
        rows.append({added ? document.id : document.path, document.name,
                     !document.problem.isEmpty() ? document.problem : added ? "In Knowledge" : "Added when you click Create",
                     !document.problem.isEmpty()});
    }
    m_documentList->setRows(rows);
    // The list grows with its rows up to a few, then scrolls.
    if (auto *scroll = m_choices->findChild<QScrollArea *>("projectDocuments")) {
        scroll->setVisible(!rows.isEmpty());
        m_documentList->layout()->activate();
        scroll->setFixedHeight(qMin(m_documentList->sizeHint().height(), 176));
    }
    updateAccept();
    fit();
}

void BlueprintNewProjectDialog::addFiles(const QStringList &paths) {
    for (const auto &path : paths) {
        const bool listed = std::any_of(m_documents.cbegin(), m_documents.cend(),
                                        [&path](const Document &document) { return document.path == path; });
        if (!listed) m_documents.append({{}, path, QFileInfo(path).fileName(), {}});
    }
    refreshDocuments();
}

void BlueprintNewProjectDialog::chooseDocuments() {
    QStringList chosen;
    for (const auto &document : std::as_const(m_documents))
        if (!document.id.isEmpty()) chosen << document.id;
    DocumentPickerDialog dialog(m_preview->documents(), chosen,
                                m_preview->documentsKnown() ? QString() : QString("The Knowledge documents could not be read."),
                                this);
    if (dialog.exec() != QDialog::Accepted) return;
    m_documents.removeIf([](const Document &document) { return !document.id.isEmpty(); });
    const auto picked = dialog.chosen();
    for (const auto &value : m_preview->documents()) {
        const auto document = value.toObject();
        if (picked.contains(document["id"].toString()))
            m_documents.append({document["id"].toString(), document["path"].toString(), document["name"].toString(), {}});
    }
    refreshDocuments();
}

void BlueprintNewProjectDialog::updateAccept() {
    const bool chosen = !asks() || (!m_documents.isEmpty() && m_documents.size() <= DocumentPickerDialog::kLimit
                                    && !m_model->currentData().toString().isEmpty());
    acceptButton()->setEnabled(!m_pending && !m_templatePending && chosen && !m_name->text().trimmed().isEmpty()
                               && (!m_folder || !m_folder->text().trimmed().isEmpty()));
}

QJsonObject BlueprintNewProjectDialog::body() const {
    QJsonObject body{{"name", m_name->text().trimmed()}, {"description", m_description->toPlainText().trimmed()},
                     {"tint", m_tints->checkedButton() ? m_tints->checkedButton()->property("tint").toString() : QString("orange")}};
    if (m_folderEdited) body["folder"] = expanded(m_folder->text());   // else the service picks a free one
    const auto chosen = m_template ? m_template->currentData().toString() : QString();
    if (!chosen.isEmpty()) body["template"] = chosen;
    if (asks()) {
        QJsonArray documents;
        for (const auto &document : m_documents)
            if (!document.id.isEmpty() && !documents.contains(document.id)) documents.append(document.id);
        body["documents"] = documents;
        body["model_id"] = m_model->currentData().toString();
    }
    return body;
}

void BlueprintNewProjectDialog::submit() {
    if (m_pending || m_name->text().trimmed().isEmpty()) return;
    m_pending = true;
    updateAccept();
    m_nameError->hide();
    if (m_folderError) m_folderError->hide();
    m_formError->hide();
    if (!asks()) { create(); return; }
    for (auto &document : m_documents) document.problem.clear();
    refreshDocuments();
    setAdding(true);
    addNextFile();
}

void BlueprintNewProjectDialog::setAdding(bool adding) {
    m_choices->setEnabled(!adding);
    m_template->setEnabled(!adding);
    m_progress->setVisible(adding);
    m_progressBar->hide();
    m_progressDots->setRunning(adding);
    if (adding) m_activity->start();
    else m_activity->stop();
    fit();
}

// Adds the files that are not in Knowledge yet, one at a time, then makes the project.
void BlueprintNewProjectDialog::addNextFile() {
    const auto next = std::find_if(m_documents.begin(), m_documents.end(), [](const Document &document) {
        return document.id.isEmpty() && document.problem.isEmpty();
    });
    if (next == m_documents.end()) {
        setAdding(false);
        const auto failed = std::count_if(m_documents.cbegin(), m_documents.cend(),
                                          [](const Document &document) { return !document.problem.isEmpty(); });
        if (!failed) { create(); return; }
        m_pending = false;
        refreshDocuments();
        m_formError->setText(QString("The project was not created. Remove the %1 that could not be added, or click Create to try again.")
                                 .arg(failed == 1 ? "document" : "documents"));
        m_formError->show();
        fit();
        return;
    }
    const auto path = next->path;
    m_progressBar->hide();
    m_progressText->setText(QString("Adding %1 to Knowledge. The first time can take a few minutes.").arg(next->name));
    m_reply = m_preview->addDocument(path, [self = QPointer(this), path](int status, const QJsonObject &added, const QString &error) {
        if (!self || self->m_closed) return;
        self->m_reply = nullptr;
        for (auto &document : self->m_documents) {
            if (document.path != path || !document.id.isEmpty()) continue;
            if (error.isEmpty()) document.id = added["id"].toString();
            else document.problem = error;
        }
        // No service or no Knowledge support: the other files would fail the same way.
        if (status == 0 || status == 503)
            for (auto &document : self->m_documents)
                if (document.id.isEmpty() && document.problem.isEmpty()) document.problem = "Not added";
        self->refreshDocuments();
        self->addNextFile();
    });
}

// Closing stops the file being added; the service stores nothing of it.
void BlueprintNewProjectDialog::done(int result) {
    m_closed = true;
    if (m_activity) m_activity->stop();
    if (m_reply) m_reply->abort();
    Ui::LibraryDialog::done(result);
}

void BlueprintNewProjectDialog::create() {
    const auto finished = [self = QPointer(this)](const QJsonObject &project, const QString &error) {
        if (!self) return;
        self->m_pending = false;
        self->updateAccept();
        if (!error.isEmpty()) { self->showError(error); return; }
        if (self->m_projectId.isEmpty()) emit self->created(project, self->asks());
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
