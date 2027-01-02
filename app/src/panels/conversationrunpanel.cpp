// ConversationRunPanel (declared in blueprintpanel.h): Tool mode in Chat. Workflows run on the
// Blueprints Run tab (blueprintruns.cpp).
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

// The blank screen of a new task, in the same voice as a new chat.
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

ConversationRunPanel::ConversationRunPanel(BlueprintPreview *preview, QWidget *parent)
    : QWidget(parent), m_preview(preview), m_dark(Theme::isDark()) {
    setObjectName("conversationToolMode");
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *column = new QWidget(this);
    column->setMaximumWidth(840);
    m_column = column;
    outer->addStretch();
    outer->addWidget(column, 1);
    outer->addStretch();
    auto *layout = new QVBoxLayout(column);
    layout->setContentsMargins(12, 4, 12, 4);
    layout->setSpacing(10);

    auto *header = new QHBoxLayout;
    // The session is the runs on screen. New task starts an empty one; history reopens a saved run.
    auto *history = action("Task history", false, true);
    m_newTask = action("New task");
    m_newTask->setIcon(Theme::coloredIcon("plus", QColor(Theme::textSecondary()), 16));
    m_newTask->setProperty("themeIcon", "plus");
    connect(history, &Button::clicked, this, &ConversationRunPanel::openTaskHistory);
    connect(this, &ConversationRunPanel::activityChanged, history, [this, history] {
        history->setEnabled(!hasActiveTask());
    });
    connect(m_newTask, &Button::clicked, this, [this] {
        m_taskRuns.clear();
        m_input->clear();
        m_attachments->clear();
        m_error->hide();
        rebuildTranscript();
        updateActions();
        m_input->setFocus();
    });
    header->addWidget(label("Task conversation", "headingLabel"), 1);
    header->addWidget(history);
    header->addWidget(m_newTask);
    layout->addLayout(header);
    layout->addWidget(rule());

    m_scroll = scroller(&m_messages);
    m_messages->setContentsMargins(0, 8, 6, 8);
    m_messages->setSpacing(12);
    layout->addWidget(m_scroll, 1);
    auto *composer = Surface::card(this);
    composer->parentWidget()->setObjectName("toolTaskComposer");
    m_input = new QPlainTextEdit;
    m_input->setObjectName("toolTaskInput");
    m_input->setAccessibleName("Task message");
    m_input->setTabChangesFocus(true);
    m_input->setFixedHeight(74);
    m_input->installEventFilter(this);
    m_attachments = new AttachmentTray(AttachmentTray::Mode::Extract, this);
    m_attachments->addDropTarget(composer->parentWidget());
    m_attachments->addDropTarget(m_input->viewport());
    m_attachments->setExtractor([this](const QString &path, int reserve, AttachmentTray::Reply done) {
        m_preview->extractAttachment(path, reserve, std::move(done));
    });
    composer->addWidget(m_attachments->chips());
    composer->addWidget(m_input);
    m_error = wrapped({}, "blueprintError");
    m_error->hide();
    composer->addWidget(m_error);
    auto *actions = new QHBoxLayout;
    m_actions = actions;
    actions->addWidget(m_attachments->button());
    m_inputHint = wrapped({});
    actions->addWidget(m_inputHint, 1);
    m_stop = action("Stop");
    m_stop->hide();
    actions->addWidget(m_stop);
    connect(m_stop, &Button::clicked, this, [this] {
        if (!m_taskRuns.isEmpty()) m_preview->cancel(m_taskRuns.last());
    });
    m_send = action("Send ↑", true);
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
    connect(m_attachments, &AttachmentTray::changed, this, &ConversationRunPanel::updateActions);
    connect(m_attachments, &AttachmentTray::warning, this, [this](const QString &text) {
        m_error->setText(text);
        m_error->setVisible(!text.isEmpty());
    });
    connect(m_preview, &BlueprintPreview::runChanged, this, [this](const QString &id) {
        const auto run = m_preview->run(id);
        if (run["source"] != "Local chat" || !isToolTask(run)) return;
        // A task still running from before (e.g. after a restart) resumes here.
        if (m_taskRuns.isEmpty() && !m_starting && running(run)) m_taskRuns.append(id);
        if (m_taskRuns.contains(id)) {
            rebuildTranscript();
            updateActions();
            emit activityChanged();
        }
    });
    connect(m_preview, &BlueprintPreview::serviceChanged, this, [this] {
        const bool connected = m_preview->connected();
        if (connected != m_connected) refreshComposer();
        m_connected = connected;
        rebuildTranscript();
        updateActions();
    });
    m_connected = m_preview->connected();
    refreshComposer();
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

void ConversationRunPanel::setFullWidth(bool full) {
    m_column->setMaximumWidth(full ? QWIDGETSIZE_MAX : 840);
    if (m_fullWidth == full) return;
    m_fullWidth = full;
    rebuildTranscript();
}

void ConversationRunPanel::activate() {
    refreshComposer();
    m_input->setFocus();
}

void ConversationRunPanel::placeModelPicker(QWidget *picker) {
    if (!picker || !m_actions) return;
    QWidget *before = m_stop;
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
    return m_starting || (!m_taskRuns.isEmpty() && running(m_preview->run(m_taskRuns.last())));
}

void ConversationRunPanel::refreshComposer() {
    const auto request = ++m_selection;
    m_readyToSend = false;
    if (m_preview->live() && !m_preview->connected()) {
        m_inputHint->setText("Waiting for the local service.");
        updateActions();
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
    const bool text = !m_input->toPlainText().trimmed().isEmpty() || !m_attachments->isEmpty();
    const bool active = hasActiveTask();
    m_send->setEnabled(m_readyToSend && !m_starting && !active && text && !m_attachments->busy());
    m_newTask->setEnabled(!active && (!m_taskRuns.isEmpty() || text));
    m_stop->setVisible(active && !m_starting);
    m_stop->setEnabled(!m_preview->live() || m_preview->connected());
    m_input->setPlaceholderText(m_taskRuns.isEmpty() ? "Describe a task for your local model…" : "Ask a follow-up…");
}

void ConversationRunPanel::send() {
    if (!m_send->isEnabled()) return;
    const auto typed = m_input->toPlainText();
    const auto files = m_attachments->attachments();
    // Files go ahead of the typed text as <attached_file> blocks (the transcript turns them back into chips).
    const auto original = files.isEmpty() ? typed : Attachments::compose(files, typed.trimmed());
    QString error;
    m_error->hide();
    if (!m_preview->live()) {
        const auto scenario = original.contains("version", Qt::CaseInsensitive) ? "command" : "approval";
        const auto id = m_preview->start({}, original, {}, scenario, "Local chat", &error);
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

    if (original.size() > 128000) {
        m_error->setText(files.isEmpty() ? "A task message can contain up to 128,000 characters."
                                         : "With its attached files this task is " + QLocale(QLocale::English).toString(original.size())
                                               + " characters; a task message can contain up to 128,000.");
        m_error->show();
        return;
    }

    m_starting = true;
    updateActions();
    emit activityChanged();
    const auto done = [self = QPointer(this), typed](const auto &run, const auto &error) {
        if (!self) return;
        self->m_starting = false;
        if (!run.isEmpty() && !self->m_taskRuns.contains(run["id"].toString())) self->m_taskRuns.append(run["id"].toString());
        if (error.isEmpty() && self->m_input->toPlainText() == typed) self->m_input->clear();
        if (error.isEmpty()) self->m_attachments->clear();
        self->m_error->setText(error);
        self->m_error->setVisible(!error.isEmpty());
        self->rebuildTranscript();
        self->updateActions();
        emit self->activityChanged();
        if (!run.isEmpty()) QTimer::singleShot(0, self, [self] {
            auto *bar = self->m_scroll->verticalScrollBar();
            bar->setValue(bar->maximum());
        });
    };
    const auto previous = m_taskRuns.isEmpty() ? QJsonObject{} : m_preview->run(m_taskRuns.last());
    m_preview->runToolTask(taskMessages(previous, original), done);
}

void ConversationRunPanel::openTaskHistory() {
    SettingsDetailDialog dialog(this);
    dialog.setWindowTitle("Task history");
    auto *body = new QVBoxLayout(&dialog);
    titleBar(body, dialog.windowTitle());
    auto *items = new QListWidget;
    items->setAccessibleName("Recent tool tasks");
    const auto runs = m_preview->chatRuns();
    for (auto it = runs.constEnd(); it != runs.constBegin();) {
        const auto run = (*--it).toObject();
        if (!isToolTask(run)) continue;
        const auto prompt = run["input"].toString().simplified();
        const QString summary = prompt.isEmpty() ? run["name"].toString() : prompt.left(85);
        auto *item = new QListWidgetItem(summary + " · " + BlueprintPreview::statusLabel(run["status"].toString()), items);
        item->setData(Qt::UserRole, run["id"]);
    }
    if (!items->count()) body->addWidget(wrapped("Your recent tasks will appear here."));
    body->addWidget(items);
    items->setCurrentRow(0);
    const auto buttons = dialogButtons(&dialog, body, "Open task");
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
    m_messages->parentWidget()->setProperty("fullWidth", m_fullWidth);   // the bubbles measure against it
    QJsonArray runs;
    for (const auto &id : std::as_const(m_taskRuns)) {
        const auto run = m_preview->run(id);
        if (!run.isEmpty()) runs.append(run);
    }
    if (runs.isEmpty()) {
        addWelcome(m_messages, "TOOL MODE", "What would you like to do?",
                   "Choose a local model and describe the task. You can review each action before it runs. "
                   "Very small models often miss steps. Qwen3 1.7B or larger is recommended.");
        return;
    }

    const auto first = runs.first().toObject()["messages"].toArray();
    for (int index = 0; index + 1 < first.size(); ++index) {
        const auto message = first.at(index).toObject();
        if (message["role"] == "user" || message["role"] == "assistant")
            addChatBubble(m_messages, message["role"] == "user" ? ChatBubble::User : ChatBubble::Assistant,
                message["content"].toString());
    }
    for (const auto &value : runs) {
        const auto run = value.toObject();
        const auto status = run["status"].toString();
        const auto id = run["id"].toString();
        QVBoxLayout *body = m_messages;
        if (run["input"].isString()) addChatBubble(body, ChatBubble::User, run["input"].toString());

        const auto steps = run["steps"].toArray();
        const auto cursor = run["cursor"].toInt(-1);
        const auto step = cursor >= 0 && cursor < steps.size() ? steps.at(cursor).toObject() : QJsonObject{};
        if (running(run) && status != "waiting")
            body->addWidget(label(status == "queued" ? "Task queued" : "Working on it…", "blueprintRunning"));
        const auto decisions = decisionsFor(run);
        for (const auto &decision : decisions) body->addWidget(approvalView(m_preview, run, decision.toObject()));

        if (status == "passed") {
            if (run["result"].isString()) {
                const auto model = run["model"].toString();
                auto caption = model.isEmpty() ? QString("Local model") : model;
                // A command that ran and failed still ran.
                const bool ran = std::any_of(decisions.begin(), decisions.end(), [](const auto &value) {
                    const auto item = value.toObject();
                    return item["status"] == "completed" || item["outcome"] == "nonzero_exit" ||
                           item["outcome"] == "timed_out";
                });
                if (m_preview->live() && run["details"].toBool() && !ran)
                    body->addWidget(wrapped("No actions ran. Nothing on your computer was changed or checked "
                                            "for this reply.", "blueprintWarning"));
                addChatBubble(body, ChatBubble::Assistant, run["result"].toString());
                auto *author = wrapped(caption, "replyMeta");   // below the reply, in line with its text, as in Chat
                author->setContentsMargins(15, 0, 0, 0);
                body->addWidget(author);
            } else if (!run["result"].isUndefined()) {
                body->addWidget(label("Result", "headingLabel"));
                auto *text = wrapped(BlueprintPreview::jsonText(run["result"]), "blueprintCode");
                text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
                body->addWidget(text);
            }
        } else if (status == "failed") {
            body->addWidget(wrapped(run["error"].toString(step["error"].toString("The run failed.")), "blueprintError"));
        } else if (status == "cancelled") {
            body->addWidget(label("Task stopped", "cardMeta"));
        }
        if (run["actionError"].isString()) body->addWidget(wrapped(run["actionError"].toString(), "blueprintError"));
        if (!decisions.isEmpty() || status == "failed") {
            auto *actions = new QHBoxLayout;
            auto *open = action("View trace", false, true);
            connect(open, &Button::clicked, this, [this, id] { emit runRequested(id); });
            actions->addWidget(open);
            actions->addStretch();
            body->addLayout(actions);
        }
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
