// ConversationRunPanel (declared in blueprintpanel.h): Tool mode and Blueprint conversation runs in Chat.
#include "panels/blueprintpanel.h"
#include "attachments.h"
#include "widgets/attachmenttray.h"
#include "panels/blueprintautomation.h"
#include "panels/blueprintconnections.h"
#include "textformat.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprintbindingfields.h"
#include "panels/blueprintinspector.h"
#include "panels/blueprintlibrarydock.h"
#include "panels/blueprintquickadd.h"
#include "panels/blueprintdetails.h"
#include "panels/blueprintnodedialog.h"
#include "panels/chatbubble.h"
#include "theme.h"
#include "widgets/blueprintscene.h"
#include "widgets/blueprintstyle.h"
#include "widgets/blueprintview.h"
#include "widgets/brandmark.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/confirmation.h"
#include "widgets/edgescrollbar.h"
#include "widgets/floatingpanel.h"
#include "widgets/settingswindow.h"
#include "widgets/holdpaint.h"
#include "widgets/shortcuts.h"
#include "widgets/spinbox.h"
#include "widgets/surface.h"
#include "widgets/tabwidget.h"
#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QFileDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QPainter>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSet>
#include <utility>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>
#include "panels/blueprintui.h"

using namespace BlueprintUi;

namespace {
bool isToolTask(const QJsonObject &run) {
    return run["toolChat"].toBool(!run["details"].toBool() && run["name"] == "Tool chat");
}

QLabel *resultText(const QJsonValue &value) {
    auto *text = wrapped(value.isString() ? value.toString() : BlueprintPreview::jsonText(value),
        value.isString() ? "blueprintMessage" : "blueprintCode");
    text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return text;
}

void addChatBubble(QVBoxLayout *layout, ChatBubble::Role role, const QString &content) {
    QString text = content;
    if (role == ChatBubble::User) {
        // A task sent with files carries them as <attached_file> blocks ahead of the text: show chips instead.
        QList<Attachment> files;
        text = Attachments::split(content, &files);
        if (QWidget *chips = attachmentChipRow(files, layout->parentWidget())) layout->addWidget(chips);
        if (!files.isEmpty() && text.trimmed().isEmpty()) return;
    }
    auto *bubble = new ChatBubble(role, text, layout->parentWidget());
    bubble->setWidthReference(layout->parentWidget());
    layout->addWidget(bubble, 0, role == ChatBubble::User ? Qt::AlignRight : Qt::AlignLeft);
}

QJsonArray taskMessages(const QJsonObject &previous, const QString &input) {
    auto messages = previous["messages"].toArray();
    if (!messages.isEmpty()) {
        if (previous["status"] == "passed" && previous["result"].isString())
            messages.append(QJsonObject{{"role", "assistant"}, {"content", previous["result"]}});
        else
            messages.removeLast();
    }
    qsizetype length = input.size();
    for (const auto &message : messages) length += message.toObject()["content"].toString().size();
    while (!messages.isEmpty() && (messages.size() >= 64 || length > 128000))
        length -= messages.takeAt(0).toObject()["content"].toString().size();
    while (!messages.isEmpty() && messages.first().toObject()["role"] != "user") messages.removeFirst();
    messages.append(QJsonObject{{"role", "user"}, {"content", input}});
    return messages;
}
}

namespace {
class ConversationRunLogo : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        BrandMark::paint(painter, rect(), QColor(Theme::accentPrimary()));
    }
};

// The blank screen of a new task or workflow session, in the same voice as a new chat.
void addWelcome(QVBoxLayout *layout, const QString &eyebrow, const QString &title, const QString &hint) {
    layout->addStretch();
    auto *seal = new ConversationRunLogo;
    seal->setObjectName("conversationLogo");
    seal->setFixedSize(64, 64);
    seal->setAccessibleName("Magnite Space logo");
    layout->addWidget(seal, 0, Qt::AlignHCenter);
    layout->addSpacing(4);
    auto *marker = label(eyebrow, "chatEyebrow");
    marker->setAlignment(Qt::AlignCenter);
    layout->addWidget(marker);
    // Its own name (styled like the chat greeting) so lookups for the Conversation greeting stay unambiguous.
    auto *heading = wrapped(title, "blueprintRunHeading");
    heading->setAlignment(Qt::AlignCenter);
    layout->addWidget(heading);
    auto *detail = wrapped(hint);
    detail->setAlignment(Qt::AlignCenter);
    layout->addWidget(detail);
    layout->addStretch();
}
}

ConversationRunPanel::ConversationRunPanel(BlueprintPreview *preview, Mode mode, QWidget *parent)
    : QWidget(parent), m_preview(preview), m_mode(mode), m_dark(Theme::isDark()) {
    const bool tool = mode == Mode::Tool;
    setObjectName(tool ? "conversationToolMode" : "conversationBlueprintMode");
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *column = new QWidget(this);
    column->setMaximumWidth(840);
    outer->addStretch();
    outer->addWidget(column, 1);
    outer->addStretch();
    auto *layout = new QVBoxLayout(column);
    layout->setContentsMargins(12, 4, 12, 4);
    layout->setSpacing(10);

    auto *header = new QHBoxLayout;
    // Both modes keep a session: the runs on screen. New starts an empty one; history reopens a saved run.
    auto *history = action(tool ? "Task history" : "Run history", false, true);
    m_newTask = action(tool ? "New task" : "New run");
    m_newTask->setIcon(Theme::coloredIcon("plus", QColor(Theme::textSecondary()), 16));
    m_newTask->setProperty("themeIcon", "plus");
    connect(history, &Button::clicked, this, &ConversationRunPanel::openTaskHistory);
    connect(this, &ConversationRunPanel::activityChanged, history, [this, history] {
        history->setEnabled(!hasActiveTask());
    });
    connect(m_newTask, &Button::clicked, this, [this] {
        m_taskRuns.clear();
        m_input->clear();
        if (m_attachments) m_attachments->clear();
        m_error->hide();
        rebuildTranscript();
        updateActions();
        if (m_input->isVisible()) m_input->setFocus();
        else if (m_blueprint) m_blueprint->setFocus();
    });
    if (tool) {
        header->addWidget(label("Task conversation", "headingLabel"), 1);
        header->addWidget(history);
        header->addWidget(m_newTask);
    } else {
        header->addWidget(label("Workflow", "headingLabel"));
        m_blueprint = new ComboBox;
        m_blueprint->setAccessibleName("Saved blueprint");
        m_blueprint->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_blueprint->setMinimumContentsLength(16);
        header->addWidget(m_blueprint, 1);
        auto *library = action("Open Blueprints", false, true);
        header->addWidget(library);
        header->addWidget(history);
        header->addWidget(m_newTask);
        connect(library, &Button::clicked, this, &ConversationRunPanel::libraryRequested);
        connect(m_blueprint, &ComboBox::currentIndexChanged, this, [this] {
            m_preferredBlueprint.clear();
            m_error->hide();
            refreshComposer();
        });
        connect(m_preview, &BlueprintPreview::savedChanged, this, &ConversationRunPanel::refreshPicker);
    }
    layout->addLayout(header);
    layout->addWidget(rule());

    m_scroll = scroller(&m_messages);
    m_messages->setContentsMargins(0, 8, 6, 8);
    m_messages->setSpacing(12);
    layout->addWidget(m_scroll, 1);
    auto *composer = Surface::card(this);
    composer->parentWidget()->setObjectName(tool ? "toolTaskComposer" : "workflowComposer");
    m_input = new QPlainTextEdit;
    m_input->setObjectName(tool ? "toolTaskInput" : "workflowInput");
    m_input->setAccessibleName(tool ? "Task message" : "Workflow inputs");
    m_input->setTabChangesFocus(true);
    m_input->setFixedHeight(tool ? 74 : 86);
    m_input->installEventFilter(this);
    m_attachments = new AttachmentTray(tool ? AttachmentTray::Mode::Extract : AttachmentTray::Mode::PathOnly, this);
    m_attachments->addDropTarget(composer->parentWidget());
    m_attachments->addDropTarget(m_input->viewport());
    if (tool) {
        m_attachments->setExtractor([this](const QString &path, int reserve, AttachmentTray::Reply done) {
            m_preview->extractAttachment(path, reserve, std::move(done));
        });
    } else {
        m_attachments->setPicker([this] { return pickWorkflowPath(); });
        m_attachments->setPathHandler([this](const QString &path, QString *error) { return workflowPath(path, error); });
    }
    composer->addWidget(m_attachments->chips());
    composer->addWidget(m_input);
    m_error = wrapped({}, "blueprintError");
    m_error->hide();
    composer->addWidget(m_error);
    auto *actions = new QHBoxLayout;
    m_actions = actions;
    if (m_attachments) actions->addWidget(m_attachments->button());
    m_inputHint = wrapped({});
    actions->addWidget(m_inputHint, 1);
    if (tool) {
        m_stop = action("Stop");
        m_stop->hide();
        actions->addWidget(m_stop);
        connect(m_stop, &Button::clicked, this, [this] {
            if (!m_taskRuns.isEmpty()) m_preview->cancel(m_taskRuns.last());
        });
    }
    m_send = action(tool ? "Send ↑" : "Run workflow", true);
    actions->addWidget(m_send);
    composer->addLayout(actions);
    layout->addWidget(composer->parentWidget());
    m_composerFooter = new QWidget(column);
    auto *footer = new QHBoxLayout(m_composerFooter);
    footer->setContentsMargins(0, 0, 0, 0);
    m_composerFooter->hide();
    layout->addWidget(m_composerFooter);

    connect(m_send, &Button::clicked, this, &ConversationRunPanel::send);
    connect(m_input, &QPlainTextEdit::textChanged, this, &ConversationRunPanel::updateActions);
    if (m_attachments) {
        connect(m_attachments, &AttachmentTray::changed, this, [this] {
            if (m_mode == Mode::Blueprint) applyWorkflowInputs();
            updateActions();
        });
        connect(m_attachments, &AttachmentTray::warning, this, [this](const QString &text) {
            m_error->setText(text);
            m_error->setVisible(!text.isEmpty());
        });
    }
    connect(m_preview, &BlueprintPreview::runChanged, this, [this, tool](const QString &id) {
        const auto run = m_preview->run(id);
        if (run["source"] != "Local chat" || tool != isToolTask(run)) return;
        // A task still running from before (e.g. after a restart) resumes in Tool mode. A workflow session only
        // holds runs started or reopened here, so New run stays empty while an earlier run finishes.
        if (tool && m_taskRuns.isEmpty() && !m_starting && running(run)) m_taskRuns.append(id);
        if (m_taskRuns.contains(id)) {
            rebuildTranscript();
            updateActions();
            if (tool) emit activityChanged();
        }
    });
    connect(m_preview, &BlueprintPreview::serviceChanged, this, [this, tool] {
        const bool connected = m_preview->connected();
        if (connected != m_connected || !tool) refreshComposer();
        m_connected = connected;
        rebuildTranscript();
        updateActions();
    });
    m_connected = m_preview->connected();
    if (tool) refreshComposer();
    else refreshPicker();
    rebuildTranscript();
}

bool ConversationRunPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (Shortcuts::sends(key)) {
            if (!key->isAutoRepeat()) send();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ConversationRunPanel::activate(const QString &blueprint) {
    if (m_mode == Mode::Blueprint) {
        if (!blueprint.isEmpty()) m_preferredBlueprint = blueprint;
        refreshPicker();
        m_preview->refreshSaved();
        m_blueprint->setFocus();
    } else {
        refreshComposer();
        m_input->setFocus();
    }
}

void ConversationRunPanel::placeModelPicker(QWidget *picker) {
    if (!picker || !m_actions) return;
    QWidget *before = m_stop ? static_cast<QWidget *>(m_stop) : m_send;
    if (picker->parentWidget() && picker->parentWidget()->layout()) picker->parentWidget()->layout()->removeWidget(picker);
    picker->setParent(before->parentWidget());
    m_actions->insertWidget(m_actions->indexOf(before), picker);
    picker->show();
}

void ConversationRunPanel::modelChanged(bool changing) {
    m_modelChanging = changing;
    if (isVisible()) refreshComposer();
}

bool ConversationRunPanel::hasActiveTask() const {
    return m_mode == Mode::Tool && (m_starting ||
        (!m_taskRuns.isEmpty() && running(m_preview->run(m_taskRuns.last()))));
}

void ConversationRunPanel::refreshPicker() {
    if (!m_blueprint) return;
    const auto selected = m_preferredBlueprint.isEmpty() ? m_blueprint->currentData().toString() : m_preferredBlueprint;
    const auto choices = m_preview->live() ? m_preview->published() : m_preview->saved();
    {
        const QSignalBlocker block(m_blueprint);
        m_blueprint->clear();
        m_blueprint->addItem(choices.isEmpty() ? "No saved revisions" : "Choose a blueprint");
        for (const auto &value : choices) {
            const auto graph = value.toObject();
            const auto revision = graph["revision"].toInteger();
            const auto name = graph["name"].toString();
            m_blueprint->addItem(QString("%1 · Rev %2").arg(name).arg(revision), graph["id"].toString());
            m_blueprint->setItemData(m_blueprint->count() - 1, revision, Qt::UserRole + 1);
        }
        const int match = m_blueprint->findData(selected);
        if (match > 0) m_preferredBlueprint.clear();
        m_blueprint->setCurrentIndex(match > 0 ? match : choices.size() == 1 && m_preferredBlueprint.isEmpty() ? 1 : 0);
        m_blueprint->setEnabled(!choices.isEmpty());
        m_blueprint->setToolTip(m_blueprint->currentText());
    }
    refreshComposer();
}

void ConversationRunPanel::refreshComposer() {
    const auto request = ++m_selection;
    m_readyToSend = false;
    const bool tool = m_mode == Mode::Tool;
    if (m_preview->live() && !m_preview->connected()) {
        m_chatGraph = {};
        m_inputHint->setText("Waiting for the local service.");
        updateActions();
        return;
    }
    if (!tool) {
        const auto id = m_blueprint->currentData().toString();
        const auto revision = m_blueprint->currentData(Qt::UserRole + 1).toLongLong();
        if (!id.isEmpty() && m_chatGraph["id"] == id && m_chatGraph["revision"].toInteger() == revision) {
            m_readyToSend = true;
            updateActions();
            return;
        }
        m_chatGraph = {};
        m_blueprint->setToolTip(m_blueprint->currentText());
        m_input->hide();
        m_attachments->clear();
        applyWorkflowInputs();
        updateActions();
        if (id.isEmpty()) {
            QString hint = "Choose a saved workflow to see its inputs.";
            if (!m_preview->serviceError().isEmpty()) hint = m_preview->serviceError();
            else if (m_blueprint->count() == 1) hint = m_preview->saved().isEmpty()
                ? "Create a workflow in Blueprints, then choose Publish."
                : "Open your draft in Blueprints and choose Publish to make it available here.";
            m_inputHint->setText(hint);
            return;
        }
        const auto apply = [self = QPointer(this), request](const QJsonObject &graph, const QString &error) {
            if (!self || self->m_selection != request) return;
            self->m_chatGraph = graph;
            self->m_attachments->clear();   // chips filled the previous workflow's Inputs
            self->m_readyToSend = error.isEmpty();
            self->applyWorkflowInputs();
            if (!error.isEmpty()) self->m_inputHint->setText(error);
            self->updateActions();
        };
        if (!m_preview->live()) {
            apply(m_preview->blueprint(id), {});
            return;
        }
        m_inputHint->setText("Reading the saved revision…");
        m_preview->getBlueprint(id, true, apply, revision);
        return;
    }
    updateActions();
    if (m_modelChanging) {
        m_inputHint->setText("Updating the loaded model…");
        return;
    }
    if (!m_preview->live()) {
        m_inputHint->setText("Fixture data · Actions require approval");
        m_readyToSend = true;
        updateActions();
        return;
    }
    m_inputHint->setText("Checking the local model and Pi harness…");
    m_preview->toolCapability([self = QPointer(this), request](const auto &capability, const auto &error) {
        if (!self || self->m_selection != request) return;
        self->m_readyToSend = error.isEmpty();
        self->m_inputHint->setText(error.isEmpty()
            ? capability["label"].toString(BlueprintPreview::modelLabel(capability["model"].toString()))
                + " · You approve each action before it runs"
            : error);
        self->updateActions();
    });
}

void ConversationRunPanel::updateActions() {
    const bool attached = m_attachments && !m_attachments->isEmpty();
    const bool text = !m_input->toPlainText().trimmed().isEmpty() || attached;
    const bool tool = m_mode == Mode::Tool;
    const bool active = hasActiveTask();
    const bool needsInput = tool || !typedContracts().isEmpty();
    m_send->setEnabled(m_readyToSend && !m_starting && !active && (!needsInput || text) &&
                       !(attached && m_attachments->busy()));
    m_newTask->setEnabled(!active && (!m_taskRuns.isEmpty() || text));
    if (tool) {
        m_stop->setVisible(active && !m_starting);
        m_stop->setEnabled(!m_preview->live() || m_preview->connected());
        m_input->setPlaceholderText(m_taskRuns.isEmpty() ? "Describe a task for your local model…" : "Ask a follow-up…");
    }
}

void ConversationRunPanel::send() {
    if (!m_send->isEnabled()) return;
    const bool tool = m_mode == Mode::Tool;
    const auto typed = m_input->toPlainText();
    const auto files = m_attachments ? m_attachments->attachments() : QList<Attachment>{};
    // Files go ahead of the typed text as <attached_file> blocks (the transcript turns them back into chips).
    const auto original = files.isEmpty() || !tool ? typed : Attachments::compose(files, typed.trimmed());
    QString error;
    m_error->hide();
    if (!m_preview->live()) {
        const auto scenario = !tool ? "normal" :
            original.contains("version", Qt::CaseInsensitive) ? "command" : "approval";
        QString runInput = original;
        if (!tool && !files.isEmpty()) {
            const auto merged = workflowInput(BlueprintPreview::inputContracts(m_chatGraph, {}), files, original, &error);
            if (error.isEmpty()) runInput = BlueprintPreview::jsonText(merged);
        }
        const auto id = error.isEmpty() ? m_preview->start(m_chatGraph, runInput, {}, scenario, "Local chat", &error) : QString{};
        if (!id.isEmpty() && !m_taskRuns.contains(id)) m_taskRuns.append(id);
        if (error.isEmpty()) {
            m_input->clear();
            m_attachments->clear();
        }
        m_error->setText(error);
        m_error->setVisible(!error.isEmpty());
        rebuildTranscript();
        updateActions();
        return;
    }

    const auto input = tool ? QJsonObject{} :
        workflowInput(BlueprintPreview::inputContracts(m_chatGraph, {}), files, original, &error);
    if (tool && original.size() > 128000)
        error = files.isEmpty() ? "A task message can contain up to 128,000 characters."
                                : "With its attached files this task is " + QLocale(QLocale::English).toString(original.size())
                                      + " characters; a task message can contain up to 128,000.";
    if (!error.isEmpty()) {
        m_error->setText(error);
        m_error->show();
        return;
    }

    m_starting = true;
    updateActions();
    if (tool) emit activityChanged();
    const auto done = [self = QPointer(this), typed, tool](const auto &run, const auto &error) {
        if (!self) return;
        self->m_starting = false;
        if (!run.isEmpty() && !self->m_taskRuns.contains(run["id"].toString())) self->m_taskRuns.append(run["id"].toString());
        if (error.isEmpty() && self->m_input->toPlainText() == typed) self->m_input->clear();
        if (error.isEmpty() && self->m_attachments) self->m_attachments->clear();
        self->m_error->setText(error);
        self->m_error->setVisible(!error.isEmpty());
        self->rebuildTranscript();
        self->updateActions();
        if (tool) emit self->activityChanged();
        if (!run.isEmpty()) QTimer::singleShot(0, self, [self] {
            auto *bar = self->m_scroll->verticalScrollBar();
            bar->setValue(bar->maximum());
        });
    };
    if (tool) {
        const auto previous = m_taskRuns.isEmpty() ? QJsonObject{} : m_preview->run(m_taskRuns.last());
        m_preview->runToolTask(taskMessages(previous, original), done);
    } else {
        m_preview->runLive(m_chatGraph, input, {}, true, done);
    }
}

QJsonObject ConversationRunPanel::workflowInput(const QJsonObject &contracts, const QList<Attachment> &files,
                                               const QString &text, QString *error) {
    QJsonObject typed = contracts;
    for (const auto &file : files) typed.remove(file.input);
    QJsonObject input = collectInput(typed, text, error);
    if (!error->isEmpty()) return {};
    for (const auto &file : files)
        if (contracts.contains(file.input)) input[file.input] = file.path;
    return input;
}

QList<QJsonObject> ConversationRunPanel::pathInputs() const {
    QList<QJsonObject> out;
    for (const auto &value : m_chatGraph["nodes"].toArray()) {
        const auto node = value.toObject();
        const auto type = node["input_type"].toString();
        if (node["kind"] == "input" && (type == "file" || type == "folder")) out.append(node);
    }
    return out;
}

QJsonObject ConversationRunPanel::typedContracts() const {
    auto contracts = BlueprintPreview::inputContracts(m_chatGraph, {});
    if (m_attachments) for (const auto &file : m_attachments->attachments()) contracts.remove(file.input);
    return contracts;
}

// The text box, its hint and the "+" follow which Inputs are still to be typed.
void ConversationRunPanel::applyWorkflowInputs() {
    if (m_mode != Mode::Blueprint) return;
    const bool chosen = !m_chatGraph.isEmpty();
    const bool takesPaths = chosen && m_readyToSend && !pathInputs().isEmpty();
    m_attachments->button()->setEnabled(takesPaths);
    m_attachments->button()->setToolTip(!chosen ? "Choose a saved workflow first."
                                        : takesPaths ? "Attach a file or folder for this workflow's Input"
                                                     : "This workflow doesn't take files.");
    if (!chosen || !m_readyToSend) return;
    const auto contracts = typedContracts();
    m_input->setVisible(!contracts.isEmpty());
    const bool text = contracts.size() == 1 && contracts.begin().value().toObject()["type"] == "string";
    m_input->setPlaceholderText(text ? "Enter text…" : "Enter JSON…");
    QString hint = contracts.isEmpty() ? (m_attachments->isEmpty() ? inputHint(contracts, false)
                                                                   : QString("Ready to run with the attached path."))
                                       : inputHint(contracts, false);
    if (takesPaths && m_attachments->isEmpty()) hint += " Or attach with +.";
    m_inputHint->setText(hint);
}

QStringList ConversationRunPanel::pickWorkflowPath() {
    const auto inputs = pathInputs();
    if (inputs.isEmpty()) return {};
    QJsonObject node = inputs.first();
    if (inputs.size() > 1) {
        QMenu menu(this);
        for (const auto &candidate : inputs) {
            auto *item = menu.addAction(candidate["name"].toString() + " (" + candidate["input_type"].toString() + ")");
            item->setData(candidate["id"].toString());
        }
        auto *button = m_attachments->button();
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
    m_pickInput = node["id"].toString();
    return {path};
}

std::optional<Attachment> ConversationRunPanel::workflowPath(const QString &path, QString *error) {
    const QFileInfo info(path);
    const QString picked = std::exchange(m_pickInput, QString());
    if (!info.exists()) { *error = info.fileName() + " wasn't found."; return std::nullopt; }
    const QString type = info.isDir() ? "folder" : "file";
    const auto inputs = pathInputs();
    QJsonObject target;
    for (const auto &node : inputs)
        if (node["id"].toString() == picked) target = node;
    if (target.isEmpty()) {
        // A drop: the first Input of the right type, preferring one that has no path yet.
        QSet<QString> filled;
        for (const auto &file : m_attachments->attachments()) filled.insert(file.input);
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
    const auto files = m_attachments->attachments();
    for (int index = 0; index < files.size(); ++index)
        if (files[index].input == target["id"].toString()) { m_attachments->remove(index); break; }   // one path per Input
    Attachment item;
    item.name = target["name"].toString() + ": " + info.fileName();
    item.path = info.absoluteFilePath();
    item.kind = type;
    item.input = target["id"].toString();
    return item;
}

void ConversationRunPanel::openTaskHistory() {
    const bool tool = m_mode == Mode::Tool;
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle(tool ? "Task history" : "Run history");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *items = new QListWidget;
    items->setAccessibleName(tool ? "Recent tool tasks" : "Recent workflow runs");
    const auto runs = m_preview->chatRuns();
    for (auto it = runs.constEnd(); it != runs.constBegin();) {
        const auto run = (*--it).toObject();
        if (isToolTask(run) != tool) continue;
        const auto prompt = run["input"].toString().simplified();
        QString summary = prompt.isEmpty() ? run["name"].toString() : prompt.left(85);
        if (!tool) summary = run["name"].toString() + (prompt.isEmpty() ? QString() : " · " + prompt.left(60));
        auto *item = new QListWidgetItem(summary + " · " + BlueprintPreview::statusLabel(run["status"].toString()), items);
        item->setData(Qt::UserRole, run["id"]);
    }
    if (!items->count()) body->addWidget(wrapped(tool ? "Your recent tasks will appear here."
                                                      : "Workflows you run here will appear in this list."));
    body->addWidget(items);
    items->setCurrentRow(0);
    const auto buttons = dialogButtons(&dialog, body, tool ? "Open task" : "Open run");
    for (auto *button : buttons->buttons())
        if (buttons->buttonRole(button) == QDialogButtonBox::AcceptRole) button->setEnabled(items->count() > 0);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(items, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    dialog.resize(500, 340);
    if (dialog.exec() != QDialog::Accepted || !items->currentItem()) return;
    const auto id = items->currentItem()->data(Qt::UserRole).toString();
    if (m_taskRuns.contains(id) && m_taskRuns.last() == id) return;
    m_taskRuns = {id};
    m_input->clear();
    m_error->hide();
    if (!tool) {   // select the run's workflow, so running it again is one step
        const auto blueprint = m_preview->run(id)["blueprintId"].toString();
        if (!blueprint.isEmpty()) {
            m_preferredBlueprint = blueprint;
            refreshPicker();
        }
    }
    rebuildTranscript();
    updateActions();
    emit activityChanged();
    if (m_preview->live() && !m_preview->run(id)["details"].toBool()) m_preview->loadRun(id);
}

void ConversationRunPanel::rebuildTranscript() {
    auto *bar = m_scroll->verticalScrollBar();
    const bool follow = bar->value() >= bar->maximum() - 20;
    const auto *focus = QApplication::focusWidget();
    const auto focusedApproval = focus ? focus->property("approvalFocus").toString() : QString{};
    clear(m_messages);
    const bool tool = m_mode == Mode::Tool;
    QJsonArray runs;
    for (const auto &id : std::as_const(m_taskRuns)) {
        const auto run = m_preview->run(id);
        if (!run.isEmpty()) runs.append(run);
    }
    if (runs.isEmpty()) {
        if (tool)
            addWelcome(m_messages, "TOOL MODE", "What would you like to do?",
                       "Choose a local model and describe the task. You can review each action before it runs. "
                       "Very small models often miss steps. Qwen3 1.7B or larger is recommended.");
        else
            addWelcome(m_messages, "BLUEPRINT", "Run a saved workflow",
                       "Choose a blueprint above to see its inputs. Results and tool approvals appear here.");
        return;
    }

    if (tool) {
        const auto first = runs.first().toObject()["messages"].toArray();
        for (int index = 0; index + 1 < first.size(); ++index) {
            const auto message = first.at(index).toObject();
            if (message["role"] == "user" || message["role"] == "assistant")
                addChatBubble(m_messages, message["role"] == "user" ? ChatBubble::User : ChatBubble::Assistant,
                    message["content"].toString());
        }
    }
    for (const auto &value : runs) {
        const auto run = value.toObject();
        const auto status = run["status"].toString();
        const auto id = run["id"].toString();
        QVBoxLayout *body = m_messages;
        if (tool) {
            if (run["input"].isString()) addChatBubble(body, ChatBubble::User, run["input"].toString());
        } else {
            body = Surface::card(this);
            body->parentWidget()->setObjectName("conversationWorkflowRun");
            auto *head = new QHBoxLayout;
            head->addWidget(wrapped(run["name"].toString(), "headingLabel"), 1);
            head->addWidget(label(QString("Rev %1").arg(run["revision"].toInteger()), "cardMeta"));
            head->addWidget(statusLabel(status));
            body->addLayout(head);
            if (run["input"].isString()) {
                body->addWidget(label("Submitted inputs", "cardMeta"));
                const auto supplied = run["supplied"].toObject();
                const auto single = supplied.size() == 1 ? supplied.begin().value() : QJsonValue{};
                body->addWidget(resultText(supplied.isEmpty() || single.isString() ? run["input"] : run["supplied"]));
            }
        }

        const auto steps = run["steps"].toArray();
        const auto cursor = run["cursor"].toInt(-1);
        const auto step = cursor >= 0 && cursor < steps.size() ? steps.at(cursor).toObject() : QJsonObject{};
        if (running(run)) {
            if (tool && status != "waiting") {
                body->addWidget(label(status == "queued" ? "Task queued" : "Working on it…", "blueprintRunning"));
            } else if (!tool && !steps.isEmpty()) {
                const auto passed = std::count_if(steps.cbegin(), steps.cend(),
                    [](const auto &value) { return value.toObject()["status"] == "passed"; });
                auto *progress = new QProgressBar;
                progress->setObjectName("conversationWorkflowProgress");
                progress->setAccessibleName("Workflow progress");
                progress->setRange(0, steps.size());
                progress->setValue(passed);
                progress->setTextVisible(false);
                progress->setFixedHeight(6);
                const auto count = QString("%1 of %2 steps completed").arg(passed).arg(steps.size());
                const auto stepName = step["name"].toString();
                body->addWidget(wrapped(stepName.isEmpty() ? count : count + " · " + stepName));
                body->addWidget(progress);
            }
        }
        const auto decisions = decisionsFor(run);
        for (const auto &decision : decisions) body->addWidget(approvalView(m_preview, run, decision.toObject()));

        if (status == "passed") {
            if (tool && run["result"].isString()) {
                const auto model = run["model"].toString();
                auto caption = model.isEmpty() ? QString("Local model") : model;
                // A command that ran and failed still ran.
                const bool ran = std::any_of(decisions.begin(), decisions.end(), [](const auto &value) {
                    const auto item = value.toObject();
                    return item["status"] == "completed" || item["outcome"] == "nonzero_exit" ||
                           item["outcome"] == "timed_out";
                });
                body->addWidget(wrapped(caption, "cardMeta"));
                if (m_preview->live() && run["details"].toBool() && !ran)
                    body->addWidget(wrapped("No actions ran. Nothing on your computer was changed or checked "
                                            "for this reply.", "blueprintWarning"));
                addChatBubble(body, ChatBubble::Assistant, run["result"].toString());
            } else if (!run["result"].isUndefined()) {
                body->addWidget(label("Result", "headingLabel"));
                body->addWidget(resultText(run["result"]));
            } else if (!m_preview->live() && !steps.isEmpty() && !tool) {
                body->addWidget(resultText(steps.last().toObject()["output"]));
            }
        } else if (status == "failed") {
            body->addWidget(wrapped(run["error"].toString(step["error"].toString("The run failed.")), "blueprintError"));
        } else if (tool && status == "cancelled") {
            body->addWidget(label("Task stopped", "cardMeta"));
        }
        if (run["actionError"].isString()) body->addWidget(wrapped(run["actionError"].toString(), "blueprintError"));
        if (!tool || !decisions.isEmpty() || status == "failed") {
            auto *actions = new QHBoxLayout;
            auto *open = action(tool ? "View trace" : "Open full run", false, true);
            connect(open, &Button::clicked, this, [this, id] { emit runRequested(id); });
            actions->addWidget(open);
            if (!tool && running(run)) {
                auto *cancel = action("Cancel run", false, true);
                cancel->setEnabled(!m_preview->live() || m_preview->connected());
                connect(cancel, &Button::clicked, this, [this, id] { m_preview->cancel(id); });
                actions->addWidget(cancel);
            }
            actions->addStretch();
            body->addLayout(actions);
        }
        if (!tool) m_messages->addWidget(body->parentWidget());
    }

    m_messages->addStretch();
    if (!focusedApproval.isEmpty()) {
        for (auto *button : m_messages->parentWidget()->findChildren<Button *>())
            if (button->isVisible() && button->property("approvalFocus").toString() == focusedApproval) button->setFocus();
    }
    if (follow) QTimer::singleShot(0, m_scroll, [bar] { bar->setValue(bar->maximum()); });
}

void ConversationRunPanel::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (m_dark == Theme::isDark()) return;
    m_dark = Theme::isDark();
    QTimer::singleShot(0, this, &ConversationRunPanel::rebuildTranscript);
}
