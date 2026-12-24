#include "panels/workflowinputs.h"

#include "panels/blueprintpreview.h"
#include "panels/blueprintui.h"
#include "widgets/attachmenttray.h"
#include "widgets/shortcuts.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <utility>

using namespace BlueprintUi;

WorkflowInputsForm::WorkflowInputsForm(QWidget *parent) : QWidget(parent) {
    setObjectName("workflowInputs");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    m_text = new QPlainTextEdit;
    m_text->setObjectName("workflowInput");
    m_text->setAccessibleName("Run input");
    m_text->setFixedHeight(112);
    m_text->setTabChangesFocus(true);
    m_text->installEventFilter(this);
    m_paths = new AttachmentTray(AttachmentTray::Mode::PathOnly, this);
    m_paths->addDropTarget(this);
    m_paths->addDropTarget(m_text->viewport());
    m_paths->setPicker([this] { return pickPath(); });
    m_paths->setPathHandler([this](const QString &path, QString *error) { return acceptPath(path, error); });
    layout->addWidget(m_paths->chips());
    layout->addWidget(m_text);
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    row->addWidget(m_paths->button(), 0, Qt::AlignTop);
    m_hint = wrapped({});
    row->addWidget(m_hint, 1);
    layout->addLayout(row);
    m_error = wrapped({}, "blueprintError");
    m_error->hide();
    layout->addWidget(m_error);

    connect(m_text, &QPlainTextEdit::textChanged, this, [this] {
        showError(m_text->toPlainText().size() > kTextLimit ? error() : QString());
        emit changed();
    });
    connect(m_paths, &AttachmentTray::changed, this, [this] {
        refresh();
        emit changed();
    });
    connect(m_paths, &AttachmentTray::warning, this, &WorkflowInputsForm::showError);
    refresh();
}

void WorkflowInputsForm::setRevision(const QJsonObject &revision, const QString &node) {
    if (revision == m_revision && node == m_node) return;
    const bool another = revision["id"] != m_revision["id"];
    m_revision = revision;
    m_node = node;
    const QSignalBlocker blocker(this);   // the caller is already showing this workflow
    if (another) {
        m_text->clear();
        m_paths->clear();
        showError({});
    } else {
        // An Input that was deleted, or that this node test doesn't have, takes its path with it.
        QSet<QString> left;
        for (const auto &input : pathInputs()) left.insert(input["id"].toString());
        const auto files = m_paths->attachments();
        for (int i = int(files.size()) - 1; i >= 0; --i)
            if (!left.contains(files[i].input)) m_paths->remove(i);
    }
    refresh();
}

QJsonObject WorkflowInputsForm::values() const {
    QString error;
    const auto input = merge(BlueprintPreview::inputContracts(m_revision, m_node), m_paths->attachments(), text(), &error);
    return this->error().isEmpty() ? input : QJsonObject{};
}

QString WorkflowInputsForm::error() const {
    if (m_textNeeded && text().size() > kTextLimit)
        return QString("Inputs can contain up to %1 characters. This is %2.")
            .arg(QLocale(QLocale::English).toString(kTextLimit), QLocale(QLocale::English).toString(text().size()));
    QString error;
    merge(BlueprintPreview::inputContracts(m_revision, m_node), m_paths->attachments(), text(), &error);
    return error;
}

bool WorkflowInputsForm::isComplete() const {
    return !m_textNeeded || (!text().trimmed().isEmpty() && text().size() <= kTextLimit);
}

QString WorkflowInputsForm::text() const { return m_text->toPlainText(); }

void WorkflowInputsForm::setText(const QString &text) { m_text->setPlainText(text); }

bool WorkflowInputsForm::hasPaths() const { return !m_paths->isEmpty(); }

void WorkflowInputsForm::setHint(const QString &placeholder, const QString &hint) {
    m_ownPlaceholder = placeholder;
    m_ownHint = hint;
    refresh();
}

void WorkflowInputsForm::setTextShown(bool shown) {
    m_forceText = shown;
    refresh();
}

void WorkflowInputsForm::showError(const QString &text) {
    m_error->setText(text);
    m_error->setVisible(!text.isEmpty());
}

QJsonObject WorkflowInputsForm::merge(const QJsonObject &contracts, const QList<Attachment> &files, const QString &text,
                                      QString *error) {
    QJsonObject typed = contracts;
    for (const auto &file : files) typed.remove(file.input);
    QJsonObject input = collectInput(typed, text, error);
    if (!error->isEmpty()) return {};
    for (const auto &file : files)
        if (contracts.contains(file.input)) input[file.input] = file.path;
    return input;
}

QList<QJsonObject> WorkflowInputsForm::pathInputs() const {
    QList<QJsonObject> out;
    if (!m_node.isEmpty()) return out;
    for (const auto &value : m_revision["nodes"].toArray()) {
        const auto node = value.toObject();
        const auto type = node["input_type"].toString();
        if (node["kind"] == "input" && (type == "file" || type == "folder")) out.append(node);
    }
    return out;
}

QJsonObject WorkflowInputsForm::typedContracts() const {
    auto contracts = BlueprintPreview::inputContracts(m_revision, m_node);
    for (const auto &file : m_paths->attachments()) contracts.remove(file.input);
    return contracts;
}

// The text box, its hint and the attach button follow which Inputs are still to be typed.
void WorkflowInputsForm::refresh() {
    const bool takesPaths = !pathInputs().isEmpty();
    m_paths->button()->setVisible(m_node.isEmpty());
    m_paths->button()->setEnabled(takesPaths);
    m_paths->button()->setToolTip(takesPaths ? "Attach a file or folder for this workflow's Input"
                                             : "This workflow doesn't take files.");
    const auto contracts = typedContracts();
    m_textNeeded = m_forceText || !contracts.isEmpty();
    m_text->setVisible(m_textNeeded);
    const bool plain = contracts.size() == 1 && contracts.begin().value().toObject()["type"] == "string";
    m_text->setPlaceholderText(!m_ownPlaceholder.isEmpty() ? m_ownPlaceholder : plain ? "Enter text…" : "Enter JSON…");
    QString hint = m_ownHint;
    if (hint.isEmpty()) {
        hint = contracts.isEmpty() && hasPaths() ? QString("Ready to run with the attached path.")
                                                 : inputHint(contracts, !m_node.isEmpty());
        if (takesPaths && !hasPaths()) hint += " Or attach it with the paperclip.";
    }
    m_hint->setText(hint);
}

QStringList WorkflowInputsForm::pickPath() {
    const auto inputs = pathInputs();
    if (inputs.isEmpty()) return {};
    QJsonObject node = inputs.first();
    if (inputs.size() > 1) {
        QMenu menu(this);
        for (const auto &candidate : inputs) {
            auto *item = menu.addAction(candidate["name"].toString() + " (" + candidate["input_type"].toString() + ")");
            item->setData(candidate["id"].toString());
        }
        auto *button = m_paths->button();
        const auto *chosen = menu.exec(button->mapToGlobal(QPoint(0, button->height())));
        if (!chosen) return {};
        for (const auto &candidate : inputs)
            if (candidate["id"].toString() == chosen->data().toString()) node = candidate;
    }
    const auto name = node["name"].toString();
    const auto path = node["input_type"] == "folder"
        ? QFileDialog::getExistingDirectory(this, "Choose a folder for " + name)
        : QFileDialog::getOpenFileName(this, "Choose a file for " + name);
    if (path.isEmpty()) return {};
    m_picked = node["id"].toString();
    return {path};
}

std::optional<Attachment> WorkflowInputsForm::acceptPath(const QString &path, QString *error) {
    const QFileInfo info(path);
    const QString picked = std::exchange(m_picked, QString());
    if (!info.exists()) { *error = info.fileName() + " wasn't found."; return std::nullopt; }
    const QString type = info.isDir() ? "folder" : "file";
    const auto inputs = pathInputs();
    QJsonObject target;
    for (const auto &node : inputs)
        if (node["id"].toString() == picked) target = node;
    if (target.isEmpty()) {
        // A drop: the first Input of the right type, preferring one that has no path yet.
        QSet<QString> filled;
        for (const auto &file : m_paths->attachments()) filled.insert(file.input);
        for (const auto &node : inputs) {
            if (node["input_type"] != type) continue;
            if (target.isEmpty() || (filled.contains(target["id"].toString()) && !filled.contains(node["id"].toString())))
                target = node;
        }
    }
    if (target.isEmpty() || target["input_type"] != type) {
        *error = type == "folder" ? "This workflow doesn't take folders." : "This workflow doesn't take files.";
        return std::nullopt;
    }
    const auto files = m_paths->attachments();
    for (int index = 0; index < files.size(); ++index)
        if (files[index].input == target["id"].toString()) { m_paths->remove(index); break; }   // one path per Input
    Attachment item;
    item.name = target["name"].toString() + ": " + info.fileName();
    item.path = info.absoluteFilePath();
    item.kind = type;
    item.input = target["id"].toString();
    return item;
}

bool WorkflowInputsForm::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_text && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (Shortcuts::sends(key)) {
            if (!key->isAutoRepeat()) emit submitted();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
