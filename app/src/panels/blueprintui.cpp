// Shared building blocks for the Blueprints workspace and the conversation run panel.
#include "panels/blueprintui.h"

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
#include <QDir>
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

namespace BlueprintUi {

QString literalButtonText(QString text) { return text.replace('&', "&&"); }

QLabel *label(const QString &text, const char *style) {
    auto *result = new QLabel(text);
    result->setTextFormat(Qt::PlainText);
    if (style) result->setObjectName(style);
    return result;
}

QLabel *wrapped(const QString &text, const char *style) {
    auto *result = label(text, style);
    result->setWordWrap(true);
    result->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return result;
}

Button *action(const QString &text, bool primary, bool flat) {
    auto *result = new Button(literalButtonText(text));
    result->setProperty("primary", primary);
    result->setFlat(flat);
    return result;
}

Button *iconAction(const QString &icon, const QString &name) {
    auto *button = action({}, false, true);
    button->setObjectName("blueprintIconButton");
    button->setAccessibleName(name);
    button->setToolTip(name);
    button->setFixedSize(32, 32);
    button->setProperty("themeIcon", icon);
    button->setIcon(Theme::coloredIcon(icon, QColor(Theme::textSecondary()), 16));
    return button;
}

void clear(QLayout *layout) {
    while (auto *item = layout->takeAt(0)) {
        if (auto *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        } else if (auto *child = item->layout()) clear(child);
        delete item;
    }
}

// The graph without the first edge matching all four fields of edge; found reports whether one matched.
QJsonObject withoutEdge(QJsonObject graph, const QJsonObject &edge, bool *found) {
    QJsonArray edges;
    bool matched = false;
    for (const auto &value : graph["edges"].toArray()) {
        const auto existing = value.toObject();
        if (!matched && existing["from"] == edge["from"] && existing["out"] == edge["out"]
                && existing["to"] == edge["to"] && existing["in"] == edge["in"]) {
            matched = true;
            continue;
        }
        edges.append(existing);
    }
    graph["edges"] = edges;
    if (found) *found = matched;
    return graph;
}

QFrame *rule() {
    auto *line = new QFrame;
    line->setObjectName("blueprintRule");
    line->setFixedHeight(1);
    return line;
}

QScrollArea *scroller(QVBoxLayout **body) {
    auto *scroll = new QScrollArea;
    auto *content = new QWidget;
    *body = new QVBoxLayout(content);
    (*body)->setContentsMargins(0, 0, 6, 0);
    (*body)->setSpacing(0);
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    EdgeScrollBar::attach(scroll);
    return scroll;
}

QJsonObject findById(const QJsonArray &array, const QString &id) {
    for (const auto &v : array) {
        const auto item = v.toObject();
        if (item["id"].toString() == id) return item;
    }
    return {};
}

QString sampleText(const QJsonObject &sample) {
    QStringList lines;
    for (const auto &line : sample["lines"].toArray()) lines.append(line.toString());
    return lines.join(' ');
}

void titleBar(QVBoxLayout *body, const QString &title) {
    body->addWidget(label(title, "headingLabel"));
    body->addWidget(rule());
}

QDialogButtonBox *dialogButtons(QDialog *dialog, QVBoxLayout *body, const QString &submit) {
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
    buttons->addButton(submit, QDialogButtonBox::AcceptRole);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    body->addWidget(buttons);
    return buttons;
}

QColor statusTone(const QString &status) {
    if (status == "passed" || status == "approved") return QColor(Theme::statusSuccess());
    if (status == "failed" || status == "denied") return QColor(Theme::statusError());
    if (status == "waiting" || status == "expired" || status == "rejected") return QColor(Theme::statusWarning());
    if (status == "running") return QColor(Theme::comparisonSeries());
    return QColor(Theme::textMuted());
}

QString statusIcon(const QString &status) {
    if (status == "passed" || status == "approved") return "check";
    if (status == "failed" || status == "denied") return "window-close";
    if (status == "running") return "play";
    if (status == "queued" || status == "waiting") return "square";
    return "window-minimize";
}

// A run or step status as a small tinted pill.
QLabel *statusLabel(const QString &status) {
    QString tone = "idle";
    if (status == "passed" || status == "approved") tone = "ok";
    else if (status == "failed" || status == "denied") tone = "err";
    else if (status == "waiting" || status == "expired" || status == "rejected") tone = "warn";
    else if (status == "running" || status == "queued") tone = "run";
    auto *pill = label(BlueprintPreview::statusLabel(status), "blueprintStatusPill");
    pill->setProperty("tone", tone);
    pill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return pill;
}

bool running(const QJsonObject &run) {
    const auto status = run["status"].toString();
    return status == "running" || status == "waiting" || status == "queued";
}

// Where a run was started from, in the words the app uses for that place.
QString runSource(const QJsonObject &run) {
    const auto source = run["source"].toString();
    return source != "Local chat" ? source : run["toolChat"].toBool() ? QString("Tool mode") : QString("Conversation");
}

QString runTime(const QJsonObject &run) {
    return QDateTime::fromMSecsSinceEpoch(run["created"].toInteger()).toString("d MMM, h:mm AP");
}

// One rounded surface holding divided rows, as in the Library panel.
QVBoxLayout *listSurface(QVBoxLayout *parent) {
    auto *surface = new QFrame;
    surface->setObjectName("libraryListSurface");
    auto *layout = new QVBoxLayout(surface);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);
    parent->addWidget(surface);
    return layout;
}

// A row with an icon, a title and a detail line; the caller adds its badges and actions.
QHBoxLayout *listRow(QVBoxLayout *list, const QString &icon, const QColor &tone, const QString &title, const QString &detail) {
    auto *frame = new QFrame;
    frame->setObjectName("libraryListRow");
    auto *row = new QHBoxLayout(frame);
    row->setContentsMargins(14, 11, 14, 11);
    row->setSpacing(8);
    auto *glyph = label({});
    glyph->setPixmap(Theme::coloredIcon(icon, tone, 16).pixmap(16, 16));
    row->addWidget(glyph);
    row->addSpacing(4);
    auto *identity = new QVBoxLayout;
    identity->setSpacing(3);
    identity->addWidget(wrapped(title, "hubSectionTitle"));
    identity->addWidget(wrapped(detail, "hubMeta"));
    row->addLayout(identity, 1);
    if (list->count()) list->itemAt(list->count() - 1)->widget()->setProperty("lastRow", false);
    frame->setProperty("lastRow", true);
    list->addWidget(frame);
    return row;
}

QJsonArray decisionsFor(const QJsonObject &run) {
    if (run["decisions"].isArray()) return run["decisions"].toArray();
    return run["decision"].isObject() ? QJsonArray{run["decision"]} : QJsonArray{};
}

// Plain text that scrolls both ways, so nothing in it can be hidden or read as markup.
QPlainTextEdit *codeBox(QWidget *parent, const QString &name, const QString &text) {
    auto *box = new QPlainTextEdit(parent);
    box->setObjectName("blueprintCode");
    box->setAccessibleName(name);
    box->setReadOnly(true);
    box->setLineWrapMode(QPlainTextEdit::NoWrap);
    box->setPlainText(text);
    const auto lines = qMin(text.count('\n') + 1, qsizetype(10));
    box->setFixedHeight(qBound(56, int(lines) * box->fontMetrics().lineSpacing() + 32, 200));
    return box;
}

QWidget *approvalView(BlueprintPreview *preview, const QJsonObject &run, const QJsonObject &decision) {
    auto *pane = new QFrame;
    pane->setObjectName("runToolCall");
    auto *body = new QVBoxLayout(pane);
    body->setContentsMargins(12, 8, 12, 8);
    body->setSpacing(6);
    const auto status = decision["status"].toString();
    const auto outcome = decision["outcome"].toString();
    auto *header = new QHBoxLayout;
    auto *icon = label({});
    const auto kind = decision["type"].toString();
    const bool writeKind = kind == "Create file" || kind == "Replace file" || kind == "Add to file"
        || kind == "Write file";
    icon->setPixmap(Theme::coloredIcon(kind == "Read file or folder" ? "file-text"
        : writeKind ? "file-down"
        : kind != "Run command" && (decision.contains("target") || kind == "Open target" || kind == "Read files")
            ? "folder" : "play",
        statusTone(status), 16).pixmap(16, 16));
    header->addWidget(icon);
    header->addWidget(label(decision["type"].toString(), "headingLabel"));
    header->addStretch();
    header->addWidget(statusLabel(status));
    body->addLayout(header);
    auto *fields = new QWidget(pane);
    auto *fieldLayout = new QVBoxLayout(fields);
    fieldLayout->setContentsMargins(0, 0, 0, 0);
    fieldLayout->setSpacing(4);
    const auto detail = [fieldLayout](const QString &name, const QJsonValue &value) {
        // Text reads as itself; lists and objects as JSON.
        auto *line = wrapped(name + "  " + (value.isString() ? value.toString() : BlueprintPreview::jsonText(value)),
                             "blueprintCode");
        line->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        fieldLayout->addWidget(line);
    };
    // Short writes show their whole text (and what a replacement removes); long ones a preview.
    const bool writes = decision.contains("content");
    const bool previewed = !writes && decision.contains("bytes");
    if (kind == "Start training") {
        detail("Dataset", QString("%1 · %2 rows").arg(decision["dataset"].toString()).arg(decision["rows"].toInt()));
        detail("Base checkpoint", decision["base_model"]);
        detail("Settings", QString("%1 epochs · rank %2 · learning rate %3").arg(decision["epochs"].toInt())
            .arg(decision["rank"].toInt()).arg(decision["learning_rate"].toDouble()));
        if (!decision["name"].toString().isEmpty()) detail("Adapter name", decision["name"]);
    } else if (decision.contains("executable")) {
        detail("Executable", decision["executable"]);
        detail("Arguments", decision["args"]);
        if (decision.contains("cwd")) detail("Working directory", decision["cwd"]);
        if (decision.contains("timeout")) detail("Time limit", QString("%1 s").arg(decision["timeout"].toInt()));
    } else if (kind == "Read files") {
        detail("Folder", decision["target"]);
        detail("Pattern", decision["pattern"]);
        QStringList sample;
        for (const auto &name : decision["sample"].toArray()) sample << name.toString();
        const int count = decision["files"].toInt();
        const auto more = count > sample.size() ? QString(", and %1 more").arg(count - sample.size()) : QString();
        detail("Files", QString("%1 · %2%3").arg(count).arg(sample.join(", "), more));
    } else if (decision.contains("target")) {
        detail(writes || previewed || writeKind ? "Path" : "Target", decision["target"]);
    }
    if (decision["renamed_from"].isString())
        detail("Saves as", QString("%1, because %2 exists")
            .arg(QFileInfo(decision["target"].toString()).fileName(), decision["renamed_from"].toString()));
    if (previewed) {
        detail("Size", QString("%1 bytes").arg(decision["bytes"].toInteger()));
        if (decision["replaces"].isObject()) {
            // Replacing is the one write that loses data, so it says so in the approval itself.
            const auto old = decision["replaces"].toObject();
            auto *warning = wrapped(QString("Replaces the existing file (%1 bytes, modified %2).")
                .arg(old["bytes"].toInteger())
                .arg(QDateTime::fromString(old["modified"].toString(), Qt::ISODate).toLocalTime().toString("d MMM, h:mm AP")),
                "blueprintWarning");
            warning->setAccessibleName("Replaces an existing file");
            fieldLayout->addWidget(warning);
        }
        if (decision["preview"].isString()) {
            auto *toggle = action("Show preview", false, true);
            toggle->setCheckable(true);
            auto *preview = wrapped(decision["preview"].toString(), "blueprintCode");
            preview->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            preview->hide();
            QObject::connect(toggle, &Button::toggled, preview, [preview, toggle](bool open) {
                toggle->setText(open ? "Hide preview" : "Show preview");
                preview->setVisible(open);
            });
            fieldLayout->addWidget(toggle, 0, Qt::AlignLeft);
            fieldLayout->addWidget(preview);
        }
    }
    if (writes) {
        const auto size = QLocale().formattedDataSize(decision["existingBytes"].toInteger());
        const bool append = decision["append"].toBool();
        if (append) {
            QString note = QString("This adds to the end of the file (%1 now). Nothing in it is removed.").arg(size);
            if (decision["newlineFirst"].toBool()) note += " A line break is added first.";
            fieldLayout->addWidget(wrapped(note));
        } else if (decision["replaces"].isObject()) {
            QString note = QString("This replaces the current contents (%1).").arg(size);
            if (decision["content"].toString().isEmpty()) note += " This erases everything in the file.";
            else if (decision.contains("removedLines")) {
                const int removed = decision["removedLines"].toInt();
                note += removed ? QString(" %1 of the file's %2 lines will be removed.")
                                      .arg(removed).arg(decision["totalLines"].toInt())
                                : QString(" Every existing line is kept.");
            } else {  // Too large, binary or unreadable.
                note += " Magnite did not compare the old and new contents.";
            }
            fieldLayout->addWidget(wrapped(note, "blueprintWarning"));
            if (status == "waiting" && decision["canAppend"].toBool())
                fieldLayout->addWidget(wrapped("To keep what is there, choose Add to end instead. It keeps the "
                                               "file and adds the new contents on a new line at the end."));
            const auto lost = decision["removed"].toString();
            if (!lost.isEmpty()) {
                fieldLayout->addWidget(label("Lines that will be removed", "cardMeta"));
                fieldLayout->addWidget(codeBox(fields, "Lines that will be removed", lost));
                fieldLayout->addWidget(label("New contents", "cardMeta"));
            }
        }
        fieldLayout->addWidget(codeBox(fields, append ? "Added text" : "File content", decision["content"].toString()));
    }
    // What a command or read produced is what the user checks the answer against, so it is never folded away.
    const bool produced = decision.contains("output");
    if (produced) {
        const int code = decision["exitCode"].toInt();
        fieldLayout->addWidget(label(code ? QString("Output · exit code %1").arg(code) : QString("Output"),
                                     "headingLabel"));
        const auto printed = decision["output"].toString();
        fieldLayout->addWidget(codeBox(fields, "Action output",
                                       printed.trimmed().isEmpty() ? QString("(no output)") : printed));
    }
    if (fieldLayout->count() && !produced && status != "waiting" && status != "rejected") {
        auto *toggle = action("Show action details", false, true);
        toggle->setCheckable(true);
        body->addWidget(toggle, 0, Qt::AlignLeft);
        fields->hide();
        QObject::connect(toggle, &Button::toggled, fields, [fields, toggle](bool open) {
            toggle->setText(open ? "Hide action details" : "Show action details");
            fields->setVisible(open);
        });
    }
    if (fieldLayout->count()) body->addWidget(fields);
    else delete fields;
    if (status == "waiting") {
        const auto expiry = decision["expires"].toInteger();
        auto *actions = new QHBoxLayout;
        auto *expires = label({}, "cardMeta");
        auto update = [expiry, expires] {
            expires->setText(QString("Expires in %1s")
                .arg(qMax(qint64(0), (expiry - QDateTime::currentMSecsSinceEpoch() + 999) / 1000)));
        };
        auto *timer = new QTimer(expires);
        QObject::connect(timer, &QTimer::timeout, expires, update);
        timer->start(250);
        update();
        auto *deny = action("Deny");
        auto *approve = action("Approve once", true);
        const auto id = run["id"].toString();
        auto *instead = decision["canAppend"].toBool() ? action("Add to end instead") : nullptr;
        for (auto *button : {deny, instead, approve}) {
            if (!button) continue;
            button->setProperty("approvalFocus", id + decision["id"].toString() + button->text());
            button->setEnabled(!preview->live() || preview->connected());
            QObject::connect(button, &Button::clicked, preview, [preview, id, decision, button, approve, instead] {
                if (button == instead) preview->addInstead(id, decision);
                else preview->decide(id, button == approve, decision);
            });
        }
        actions->addWidget(expires);
        actions->addStretch();
        actions->addWidget(deny);
        if (instead) actions->addWidget(instead);
        actions->addWidget(approve);
        body->addLayout(actions);
    } else if (status == "rejected") {
        static const QHash<QString, QString> reasons{
            {"not_found", "The file does not exist."},
            {"folder_not_found", "The folder does not exist."},
            {"not_a_file", "That is not a regular file."},
            {"shell_syntax", "Shell syntax such as | and > is not supported."},
            {"protected_location", "Magnite's own data folder cannot be written to."},
            {"invalid_request", "The request was not valid."},
            {"action_limit", "The action limit for this task was reached."},
            {"unknown_tool", "Magnite does not have that tool."},
            {"incomplete_call", "The model's tool call was incomplete."}
        };
        body->addWidget(wrapped(reasons.value(outcome, reasons.value("invalid_request")), "blueprintWarning"));
    } else if (preview->live()) {
        static const QHash<QString, QString> outcomes{
            {"dispatched", "Passed to the desktop handler."},
            {"handler_unavailable", "No desktop handler was available."},
            {"dispatch_failed", "The action could not be started."},
            {"nonzero_exit", "The process exited with an error."},
            {"timed_out", "The command timed out."},
            {"bridge_stopped", "The tool process stopped, so this did not run."},
            {"result_not_saved", "It may have run. Magnite could not record the result."},
            {"backend_interrupted", "The local service was interrupted."}
        };
        if (outcomes.contains(outcome)) body->addWidget(wrapped(outcomes.value(outcome)));
    } else {
        static const QHash<QString, QString> notes{{"approved", "The preview recorded a simulated approval."},
            {"denied", "The action was denied and the run stopped."}, {"expired", "The approval window expired and the run stopped."},
            {"cancelled", "The approval request was cancelled."}};
        if (!preview->live()) body->addWidget(wrapped(notes.value(status)));
    }
    return pane;
}

// One line of a Workflow step's trace: a name, a status pill, a duration and any error, indented by depth.
void addTraceRow(QVBoxLayout *layout, const QString &name, const QString &status, qint64 duration,
                 const QString &error, int depth) {
    auto *row = new QHBoxLayout;
    row->setContentsMargins(depth * 16, 2, 0, 2);
    row->setSpacing(8);
    row->addWidget(label(name, "blueprintCode"), 1);
    row->addWidget(statusLabel(status));
    row->addWidget(label(BlueprintPreview::duration(duration), "cardMeta"));
    layout->addLayout(row);
    if (!error.isEmpty()) {
        auto *text = wrapped(error, "blueprintStepError");
        text->setContentsMargins(depth * 16, 0, 0, 0);
        layout->addWidget(text);
    }
}

void addChildSteps(QVBoxLayout *layout, const QJsonArray &steps, int depth) {
    for (const auto &value : steps) {
        const auto step = value.toObject();
        const auto status = step["status"].toString(), model = step["usedModel"].toString();
        const bool used = !model.isEmpty() && status != "skipped" && status != "pending";
        addTraceRow(layout, step["name"].toString() + (used ? " · " + model : QString()), status, step["duration"].toInteger(-1),
                    step["error"].toString(), depth);
        addChildSteps(layout, step["children"].toArray(), depth + 1);
    }
}

// For each items and child steps inside a Workflow step's card.
void addWorkflowTrace(QVBoxLayout *details, const QJsonObject &step) {
    const auto items = step["items"].toArray();
    if (!items.isEmpty()) {
        details->addWidget(label("Items", "blueprintCodeCaption"));
        constexpr int shown = 200;
        for (int i = 0; i < qMin(items.size(), qsizetype(shown)); ++i) {
            const auto item = items.at(i).toObject();
            addTraceRow(details, QString("Item %1").arg(item["index"].toInt() + 1), item["status"].toString(),
                        item["status"] == "skipped" ? -1 : qRound64(item["duration_ms"].toDouble()),
                        item["error"].toObject()["message"].toString(), 0);
        }
        if (items.size() > shown) details->addWidget(label(QString("and %1 more").arg(items.size() - shown), "cardMeta"));
        details->addSpacing(6);
    }
    const auto children = step["children"].toArray();
    if (!children.isEmpty()) {
        details->addWidget(label(items.isEmpty() ? "Steps in the blueprint" : "Steps of the failed item",
                                 "blueprintCodeCaption"));
        addChildSteps(details, children, 0);
        details->addSpacing(6);
    }
}

QString shownFolder(const QString &folder) {
    const auto home = QDir::homePath();
    return folder.startsWith(home + "/") ? "~" + folder.mid(home.size()) : folder;
}

QString inputHint(const QJsonObject &contracts, bool nodeOnly) {
    if (contracts.isEmpty()) return "This run needs no inputs.";
    if (contracts.size() == 1 && contracts.begin().value().toObject()["type"] == "string")
        return QString("Enter text for %1.").arg(contracts.begin().key());
    QStringList fields;
    for (auto it = contracts.begin(); it != contracts.end(); ++it)
        fields << it.key() + " (" + it.value().toObject()["type"].toString() + ")";
    return QString("Enter a JSON object keyed by %1: %2.")
        .arg(nodeOnly ? "input port" : "Input node", fields.join(", "));
}

QJsonObject collectInput(const QJsonObject &contracts, const QString &text, QString *error) {
    if (contracts.isEmpty()) return {};
    if (contracts.size() == 1 && contracts.begin().value().toObject()["type"] == "string")
        return {{contracts.begin().key(), text}};
    const auto doc = QJsonDocument::fromJson(text.toUtf8());
    if (!doc.isObject()) { *error = "Enter a JSON object for the shown inputs."; return {}; }
    const auto input = doc.object();
    if (input.keys() != contracts.keys()) {
        *error = "Provide exactly these keys: " + contracts.keys().join(", ") + ".";
        return {};
    }
    return input;
}

namespace {
// A caption over a dark inset block holding one selectable text.
void fillBlock(QVBoxLayout *layout, const QString &title, QLabel *content) {
    auto *block = new QFrame;
    block->setObjectName("blueprintCodeBlock");
    auto *inner = new QVBoxLayout(block);
    inner->setContentsMargins(10, 8, 10, 10);
    inner->setSpacing(4);
    inner->addWidget(label(title, "blueprintCodeCaption"));
    content->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    inner->addWidget(content);
    inner->addStretch();
    layout->addWidget(block, 1);
}
}  // namespace

void fillCode(QVBoxLayout *layout, const QString &title, const QJsonValue &value) {
    fillBlock(layout, title, wrapped(BlueprintPreview::jsonText(value), "blueprintCode"));
}

void fillResult(QVBoxLayout *layout, const QJsonObject &run) {
    const auto results = run["result"].toObject();
    if (results.isEmpty() || !run["target"].toString().isEmpty()) {
        fillCode(layout, "Result", run["result"]);
        return;
    }
    const auto add = [&](const QString &name, const QJsonValue &value) {
        if (!value.isString()) fillCode(layout, name, value);
        else if (value.toString().trimmed().isEmpty()) fillBlock(layout, name, wrapped("Empty text", "cardMeta"));
        else fillBlock(layout, name, wrapped(value.toString(), "blueprintResultText"));
    };
    // In the order the steps ran; results are keyed by the Output's id.
    auto left = results;
    for (const auto &value : run["steps"].toArray()) {
        const auto step = value.toObject();
        const auto id = step["id"].toString();
        if (left.contains(id)) add(step["name"].toString(id), left.take(id));
    }
    for (auto it = left.constBegin(); it != left.constEnd(); ++it) add(it.key(), it.value());
}

}  // namespace BlueprintUi
