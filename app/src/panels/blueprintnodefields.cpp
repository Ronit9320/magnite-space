#include "panels/blueprintnodefields.h"

#include "panels/blueprintpreview.h"
#include "panels/documentpicker.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/surface.h"
#include "widgets/toggleswitch.h"

#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
QLabel *caption(const QString &text, const char *style = "cardMeta") {
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(style);
    label->setWordWrap(true);
    return label;
}

QJsonObject findPort(const QJsonArray &ports, const QString &id) {
    for (const auto &value : ports) {
        const auto port = value.toObject();
        if (port["id"].toString() == id) return port;
    }
    return {};
}

QScrollArea *scrollAreaOf(QWidget *widget) {
    for (auto *parent = widget ? widget->parentWidget() : nullptr; parent; parent = parent->parentWidget())
        if (auto *scroll = qobject_cast<QScrollArea *>(parent)) return scroll;
    return nullptr;
}
}  // namespace

BlueprintNodeFields::BlueprintNodeFields(BlueprintPreview &preview, const QString &kind, const QJsonObject &node,
                                         QWidget *parent)
    : QWidget(parent), m_preview(preview), m_original(node) {
    setObjectName("blueprintNodeFields");
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(7);
    m_kind = new ComboBox;
    // Not shown: the node library adds each operation as its own node. It still tracks the current one.
    m_operation = new ComboBox(this);
    m_operation->hide();
    for (const auto &value : m_preview.fixtures()["nodeTypes"].toArray()) {
        const auto entry = value.toObject();
        m_kind->addItem(entry["label"].toString(), entry["id"].toString());
    }
    // A kind the catalog no longer lists stays selected, so editing never turns the node into another one.
    if (!kind.isEmpty() && m_kind->findData(kind) < 0) m_kind->addItem("Unavailable · " + kind, kind);
    m_kind->setCurrentIndex(qMax(0, m_kind->findData(kind)));
    Surface::field(body, "Node kind", m_kind);
    m_detail = caption({});
    body->addWidget(m_detail);
    m_name = new QLineEdit(node["name"].toString());
    m_name->setMaxLength(60);
    Surface::field(body, "Name (optional)", m_name);
    watchLine(m_name);

    auto *options = new QWidget;
    m_options = new QVBoxLayout(options);
    m_options->setContentsMargins(0, 0, 0, 0);
    m_options->setSpacing(6);
    m_options->setAlignment(Qt::AlignTop);
    body->addWidget(options, 1);
    m_error = caption({}, "blueprintError");
    m_error->hide();
    body->addWidget(m_error);

    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] {
        loadOperations();
        emit edited();
    });
    connect(m_operation, &QComboBox::currentIndexChanged, this, [this] {
        // A name that was only the previous default follows the newly chosen operation.
        if (m_name->text() == m_name->placeholderText()) m_name->clear();
        m_name->setPlaceholderText(defaultName());
        loadOptions();
        emit edited();
    });
    loadOperations(BlueprintPreview::operationId(node));
    if (m_preview.live()) {
        connect(&m_preview, &BlueprintPreview::optionsChanged, this, [this] {
            if (m_binding) refreshBindings(m_binding->currentData().toString());
            refreshDocuments();
        });
        m_preview.refreshOptions();
    }
}

void BlueprintNodeFields::watchLine(QLineEdit *edit) {
    connect(edit, &QLineEdit::editingFinished, this, [this, edit] {
        if (edit->isModified()) {
            edit->setModified(false);
            emit edited();
        }
    });
}

bool BlueprintNodeFields::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_text && event->type() == QEvent::FocusOut && m_text->document()->isModified()) {
        m_text->document()->setModified(false);
        emit edited();
    }
    return QWidget::eventFilter(watched, event);
}

void BlueprintNodeFields::loadOperations(const QString &preferred) {
    const QSignalBlocker blocker(m_operation);
    m_operation->clear();
    const auto kind = m_kind->currentData().toString();
    for (const auto &value : m_preview.fixtures()["operations"].toArray()) {
        const auto spec = value.toObject();
        const auto id = spec["id"].toString();
        if (spec["kind"].toString() != kind || (spec["legacyOnly"].toBool() && id != preferred)) continue;
        m_operation->addItem(spec["label"].toString(), id);
    }
    if (!preferred.isEmpty() && m_operation->findData(preferred) < 0
        && kind == m_original["kind"].toString(m_preview.operation(preferred)["kind"].toString()))
        m_operation->addItem("Unavailable · " + preferred, preferred);
    m_operation->setCurrentIndex(qMax(0, m_operation->findData(preferred)));
    m_name->setPlaceholderText(defaultName());
    loadOptions();
}

void BlueprintNodeFields::loadOptions() {
    m_ports.clear();
    m_resourcePort = {};
    m_resourceSide.clear();
    m_line = nullptr;
    m_binding = nullptr;
    m_text = nullptr;
    m_choice = nullptr;
    m_settings.clear();
    m_wires.clear();
    m_childPick = nullptr;
    m_itemPick = nullptr;
    m_scope = nullptr;
    m_documents = nullptr;
    m_scopeRows = nullptr;
    m_childGraph = {};
    ++m_childFetch;
    m_error->hide();
    if (m_fields) {
        m_options->removeWidget(m_fields);
        delete m_fields;
    }
    m_fields = new QWidget;
    m_options->addWidget(m_fields);
    auto *body = new QVBoxLayout(m_fields);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(5);
    const auto code = m_operation->currentData().toString();
    const auto spec = m_preview.operation(code);
    const bool sameOperation = code == BlueprintPreview::operationId(m_original);
    m_detail->setText(spec["detail"].toString());

    if (m_bindingShown && m_preview.live() && (code == "generate" || code == "reason" || code == "lora"
                                               || code == "train-lora")) {
        m_binding = new ComboBox;
        m_binding->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_binding->setMinimumContentsLength(12);
        const bool adapter = code == "lora";
        const QString key = adapter ? "adapter" : "model";
        refreshBindings(m_original["kind"] == spec["kind"] ? m_original[key].toString() : QString{});
        Surface::field(body, adapter ? "Trained adapter" : code == "train-lora" ? "Base checkpoint" : "Local checkpoint",
                       m_binding);
        connect(m_binding, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
    }
    const auto config = spec["setting"].toObject();
    if (!config.isEmpty()) {
        const auto title = config["label"].toString();
        const auto initial = sameOperation ? m_original["setting"].toString() : config["default"].toString();
        if (config["options"].isArray()) {
            m_choice = new ComboBox;
            m_choice->setAccessibleName(title);
            for (const auto &value : config["options"].toArray())
                m_choice->addItem(value.toArray().at(1).toString(), value.toArray().at(0).toString());
            m_choice->setCurrentIndex(qMax(0, m_choice->findData(initial)));
            Surface::field(body, title, m_choice);
            connect(m_choice, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
        } else if (config["multiline"].toBool()) {
            m_text = new QPlainTextEdit(initial);
            m_text->setObjectName("blueprintCode");
            m_text->setPlaceholderText(config["placeholder"].toString());
            m_text->setFixedHeight(92);
            m_text->setTabChangesFocus(true);
            m_text->installEventFilter(this);
            Surface::field(body, title, m_text);
        } else {
            m_line = new QLineEdit(initial);
            m_line->setPlaceholderText(config["placeholder"].toString());
            Surface::field(body, title, m_line);
            watchLine(m_line);
        }
    }

    if (code == "search" && m_preview.live()) addDocumentScope(body, sameOperation ? m_original : QJsonObject{});

    const bool workflow = code == "run-blueprint" || code == "for-each";
    if (workflow && m_preview.live()) {
        m_childPick = new ComboBox;
        m_childPick->setObjectName("Blueprint");
        m_childPick->setAccessibleName("Blueprint");
        m_childPick->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_childPick->setMinimumContentsLength(12);
        m_childPick->addItem("Choose a blueprint", "");
        const auto chosen = sameOperation ? m_original["blueprint"].toString() : QString();
        const auto pinned = m_original["revision"].toInteger();
        const auto add = [this](const QString &title, const QString &id, qint64 revision, const QString &name) {
            m_childPick->addItem(title, id);
            m_childPick->setItemData(m_childPick->count() - 1, revision, Qt::UserRole + 1);
            m_childPick->setItemData(m_childPick->count() - 1, name, Qt::UserRole + 2);
        };
        for (const auto &value : m_preview.published()) {
            const auto entry = value.toObject();
            const auto id = entry["id"].toString();
            if (id == m_currentBlueprint) continue;
            const auto name = entry["name"].toString();
            const auto latest = entry["revision"].toInteger();
            if (id == chosen && pinned > 0 && pinned != latest) {
                // The node keeps its pinned revision until the person chooses the newer one.
                add(QString("%1 · Rev %2 (pinned)").arg(name).arg(pinned), id, pinned, name);
                add(QString("%1 · Rev %2 (latest)").arg(name).arg(latest), id, latest, name);
            } else {
                add(QString("%1 · Rev %2").arg(name).arg(latest), id, latest, name);
            }
        }
        if (!chosen.isEmpty() && m_childPick->findData(chosen) < 0) {
            m_childPick->addItem("Unavailable · " + m_original["blueprintName"].toString(chosen), chosen);
            m_childPick->setItemData(m_childPick->count() - 1, pinned, Qt::UserRole + 1);
        }
        m_childPick->setCurrentIndex(qMax(0, m_childPick->findData(chosen)));
        Surface::field(body, "Blueprint", m_childPick);
        connect(m_childPick, &QComboBox::currentIndexChanged, this, [this] { pickChild(true); });
        if (code == "for-each") {
            m_itemPick = new ComboBox;
            m_itemPick->setObjectName("Item goes to");
            m_itemPick->setAccessibleName("Item goes to");
            const auto item = m_original["itemInput"].toString();
            if (!item.isEmpty()) m_itemPick->addItem(item, item);
            Surface::field(body, "Item goes to", m_itemPick);
            connect(m_itemPick, &QComboBox::currentIndexChanged, this, [this] {
                if (!m_childGraph.isEmpty()) emit edited();
            });
        }
        // Load the pinned child quietly, for the item Input choices and the derived ports.
        if (!chosen.isEmpty()) pickChild(false);
    }
    for (const auto &value : spec["settings"].toArray()) {
        const auto setting = value.toObject();
        const auto key = setting["key"].toString();
        const auto title = setting["label"].toString();
        const auto initial = sameOperation ? m_original[key].toString(setting["default"].toString())
                                           : setting["default"].toString();
        QWidget *field;
        if (setting["options"].isArray()) {
            auto *combo = new ComboBox;
            for (const auto &item : setting["options"].toArray())
                combo->addItem(item.toArray().at(1).toString(), item.toArray().at(0).toString());
            combo->setCurrentIndex(qMax(0, combo->findData(initial)));
            connect(combo, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
            field = combo;
        } else {
            auto *line = new QLineEdit(initial);
            line->setPlaceholderText(setting["placeholder"].toString());
            watchLine(line);
            field = line;
        }
        field->setObjectName(title);
        field->setAccessibleName(title);
        Surface::field(body, title, field);
        m_settings.append({key, field});
        const auto wireType = setting["wireable"].toString();
        if (!wireType.isEmpty() && m_preview.live()) {
            // The value can come from an earlier step instead: the node gets an input pin named after it.
            auto *wire = new ToggleSwitch("Take from a wire");
            wire->setObjectName(key + " wire");
            wire->setAccessibleName(title + ": take from a wire");
            const auto originalIn = m_original["in"].toArray();
            const bool wiredNow = sameOperation && std::any_of(originalIn.cbegin(), originalIn.cend(),
                [&](const QJsonValue &port) { return port.toObject()["id"] == key; });
            wire->setChecked(wiredNow);
            field->setEnabled(!wiredNow);
            body->addWidget(wire);
            connect(wire, &QCheckBox::toggled, this, [this, field](bool on) {
                field->setEnabled(!on);
                emit edited();
            });
            m_wires.append({key, {title, wireType, wire}});
        }
    }

    // On failure: every step that can fail, except Input, Output, Branch and Merge.
    const auto kind = spec["kind"].toString();
    m_onFailure = m_retries = nullptr;
    if (m_preview.live() && !spec.isEmpty() && kind != "input" && kind != "output" && kind != "flow"
        && !spec["legacyOnly"].toBool()) {
        m_onFailure = new ComboBox;
        m_onFailure->setObjectName("If this step fails");
        m_onFailure->setAccessibleName("If this step fails");
        m_onFailure->addItem("Stop the run", "stop");
        m_onFailure->addItem("Take the failure path", "fallback");
        m_onFailure->setCurrentIndex(qMax(0, m_onFailure->findData(sameOperation ? m_original["onFailure"].toString("stop")
                                                                                  : QString("stop"))));
        Surface::field(body, "If this step fails", m_onFailure);
        connect(m_onFailure, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
        if (code == "generate" || code == "reason") {
            m_retries = new ComboBox;
            m_retries->setObjectName("Retries");
            m_retries->setAccessibleName("Retries");
            m_retries->addItem("No retries", "0");
            for (const QString count : {"1", "2", "3"})
                m_retries->addItem(QString("Retry %1 %2 with the error").arg(count, count == "1" ? "time" : "times"), count);
            m_retries->setCurrentIndex(qMax(0, m_retries->findData(sameOperation ? m_original["retries"].toString("0")
                                                                                  : QString("0"))));
            Surface::field(body, "Retries", m_retries);
            connect(m_retries, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
        }
    }

    for (const auto &side : {QString("in"), QString("out")}) {
        if (workflow) break;  // A Workflow step's ports come from its child; the pin rows show them.
        auto ports = spec[side].toArray();
        // A saved checkpoint or imported transform can declare named ports
        // beyond the defaults used for newly created nodes.
        if (m_preview.live() && sameOperation) {
            ports = m_original[side].toArray();
            for (int i = 0; i < ports.size(); ++i) {
                auto port = ports.at(i).toObject();
                const auto definition = findPort(spec[side].toArray(), port["id"].toString());
                port["chooseType"] = definition["chooseType"].toBool() || editableKeys(code, side);
                ports.replace(i, port);
            }
        }
        if (ports.isEmpty()) continue;
        const QString direction = side == "in" ? "Input" : "Output";
        const bool editable = editableKeys(code, side);
        const bool dataPorts = std::any_of(ports.begin(), ports.end(), [](const QJsonValue &value) {
            return value.toObject()["type"] != "adapter-ref";
        });
        if (!dataPorts && !m_helpShown) {
            // Only the LoRA connection: nothing to edit here, the Inputs and Outputs rows show it.
            for (const auto &value : ports) {
                m_resourcePort = sameOperation ? findPort(m_original[side].toArray(), value.toObject()["id"].toString()) : QJsonObject{};
                if (m_resourcePort.isEmpty()) m_resourcePort = value.toObject();
                m_resourceSide = side;
            }
            continue;
        }
        body->addWidget(caption(direction + " ports", m_helpShown ? "headingLabel" : "cardMeta"));
        if (editable && m_helpShown) body->addWidget(caption("Key, display label, and data type."));
        auto *rows = new QVBoxLayout;
        body->addLayout(rows);
        for (const auto &value : ports) {
            const auto definition = value.toObject();
            if (definition["id"] == "failed") continue;  // The failure pin follows "If this step fails".
            const auto settings = spec["settings"].toArray();
            if (std::any_of(settings.cbegin(), settings.cend(), [&](const QJsonValue &s) {
                    return !s.toObject()["wireable"].toString().isEmpty() && s.toObject()["key"] == definition["id"]; }))
                continue;  // A wired setting's pin follows its "Take from a wire" switch.
            auto port = sameOperation ? findPort(m_original[side].toArray(), definition["id"].toString()) : QJsonObject{};
            if (port.isEmpty()) port = definition;
            if (port["type"] == "adapter-ref") {
                if (m_helpShown)
                    rows->addWidget(caption(side == "in" ? "Optional connection from an Adapter node."
                                                         : "Connect this LoRA output to a Model or Reasoning node."));
                m_resourcePort = port;
                m_resourceSide = side;
                continue;
            }
            appendPort(rows, side, port, definition["chooseType"].toBool(), editable);
        }
        if (editable) {
            auto *add = new Button("Add " + direction.toLower() + " port");
            body->addWidget(add, 0, Qt::AlignLeft);
            connect(add, &Button::clicked, m_fields, [this, add, rows, side] {
                QSet<QString> keys;
                for (const auto &editor : m_ports)
                    if (editor.direction == side && editor.key) keys.insert(editor.key->text().trimmed());
                if (std::count_if(m_ports.begin(), m_ports.end(), [&](const auto &editor) {
                    return editor.direction == side;
                }) >= 16) {
                    fail("Use at most 16 data ports per side.");
                    return;
                }
                QString key;
                if (m_operation->currentData() == "merge") {
                    // Merge inputs are named a to h.
                    for (const QChar letter : QStringLiteral("abcdefgh"))
                        if (!keys.contains(QString(letter))) { key = letter; break; }
                    if (key.isEmpty()) {
                        fail("Merge takes at most 8 inputs.");
                        return;
                    }
                } else {
                    const QString prefix = side == "in" ? "input" : "output";
                    int number = 1;
                    while (keys.contains(prefix + QString::number(number))) ++number;
                    key = prefix + QString::number(number);
                }
                appendPort(rows, side, {{"id", key}, {"name", key}, {"type", "text"}}, true, true);
                m_ports.last().key->setFocus();
                m_ports.last().key->selectAll();
                if (auto *scroll = scrollAreaOf(add)) scroll->ensureWidgetVisible(add);
                emit edited();
            });
        }
    }
    if (spec["sameType"].toBool() && m_ports.size() == 2) {
        auto *input = m_ports.first().type;
        auto *output = m_ports.last().type;
        auto syncType = [input, output] { output->setCurrentIndex(output->findData(input->currentData())); };
        connect(input, &QComboBox::currentIndexChanged, output, syncType);
        syncType();
        output->setEnabled(false);
        output->setToolTip("This operation returns the same type it receives.");
    }
}

void BlueprintNodeFields::addDocumentScope(QVBoxLayout *body, const QJsonObject &node) {
    m_documentIds.clear();
    for (const auto &id : node["documents"].toArray()) m_documentIds << id.toString();
    m_scope = new ComboBox;
    m_scope->setObjectName("Search in");
    m_scope->addItem("All documents", "all");
    m_scope->addItem("Only these documents", "some");
    m_scope->setCurrentIndex(node["documents"].isArray() ? 1 : 0);
    Surface::field(body, "Search in", m_scope);
    m_scopeRows = new QWidget;
    auto *rows = new QVBoxLayout(m_scopeRows);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(6);
    m_documents = new DocumentList;
    rows->addWidget(m_documents);
    auto *choose = new Button("Choose documents…");
    choose->setObjectName("chooseDocuments");
    rows->addWidget(choose, 0, Qt::AlignLeft);
    body->addWidget(m_scopeRows);
    refreshDocuments();
    connect(choose, &Button::clicked, this, &BlueprintNodeFields::chooseDocuments);
    connect(m_documents, &DocumentList::removed, this, [this](const QString &id) {
        m_documentIds.removeAll(id);
        refreshDocuments();
        emit edited();
    });
    connect(m_scope, &QComboBox::currentIndexChanged, this, [this] {
        refreshDocuments();
        emit edited();
    });
}

void BlueprintNodeFields::refreshDocuments() {
    if (!m_scope) return;
    QList<DocumentList::Row> rows;
    for (const auto &id : std::as_const(m_documentIds)) {
        const auto document = findPort(m_preview.documents(), id);
        if (!document.isEmpty()) rows.append({id, document["name"].toString(), document["kind"].toString().toUpper()});
        else if (m_preview.documentsKnown()) rows.append({id, "Missing document", "No longer in Knowledge", true});
        else rows.append({id, "Chosen document", "Reading Knowledge…"});
    }
    m_documents->setRows(rows);
    m_scopeRows->setVisible(m_scope->currentData() == "some");
}

void BlueprintNodeFields::chooseDocuments() {
    DocumentPickerDialog dialog(m_preview.documents(), m_documentIds,
                                m_preview.documentsKnown() ? QString() : QString("The Knowledge documents could not be read."),
                                window());
    // The inspector can rebuild these fields while the dialog is open.
    const QPointer<BlueprintNodeFields> self(this);
    if (dialog.exec() != QDialog::Accepted || !self || !m_scope) return;
    m_documentIds = dialog.chosen();
    refreshDocuments();
    emit edited();
}

QString BlueprintNodeFields::defaultName() const {
    const auto kind = m_kind->currentData().toString();
    return kind == "transform" || kind == "knowledge" ? m_operation->currentText() : m_kind->currentText();
}

bool BlueprintNodeFields::editableKeys(const QString &operation, const QString &side) {
    return operation == "generate" || operation == "reason"
        || ((operation == "build-object" || operation == "template" || operation == "merge" || operation == "run-command")
            && side == "in");
}

void BlueprintNodeFields::refreshBindings(const QString &selection) {
    const QSignalBlocker blocked(m_binding);
    const bool adapter = m_operation->currentData() == "lora";
    m_binding->clear();
    m_binding->addItem(adapter ? "Choose a trained adapter" : "Choose a local checkpoint", "");
    const bool reasoning = m_operation->currentData() == "reason";
    for (const auto &value : m_preview.fixtures()[adapter ? "adapters" : "models"].toArray()) {
        const auto option = value.toObject();
        auto title = option["name"].toString();
        if (adapter && option["base_model"].isString()) title += " · " + option["base_model"].toString();
        if (!adapter && option["format"] == "gguf") title += " · GGUF";
        // Reasoning needs a checkpoint whose chat template can switch thinking on.
        // Training needs Transformers weights; GGUF files cannot be trained.
        const bool training = m_operation->currentData() == "train-lora";
        const bool unsupported = (reasoning && option["thinking"] == false) || (training && option["format"] == "gguf");
        m_binding->addItem(unsupported ? title + (training ? " · cannot be trained" : " · no thinking") : title,
                           option["id"].toString());
        if (unsupported) BlueprintPreview::disableItem(m_binding, m_binding->count() - 1);
    }
    if (!selection.isEmpty() && m_binding->findData(selection) < 0)
        m_binding->addItem("Unavailable · " + selection, selection);
    m_binding->setCurrentIndex(qMax(0, m_binding->findData(selection)));
    if (m_binding->count() == 1)
        m_binding->setItemText(0, adapter ? "No trained adapters. See Adapters." : "No ready checkpoints. See Models.");
}

void BlueprintNodeFields::appendPort(QVBoxLayout *rows, const QString &side, const QJsonObject &port, bool chooseType,
                                     bool editable) {
    // An editable port takes two lines (key and label, then type and remove), so each box keeps
    // room for its text; a fixed port is one line of label and type.
    auto *row = new QWidget;
    auto *layout = new QGridLayout(row);
    layout->setContentsMargins(0, 0, 0, editable ? 4 : 0);
    layout->setHorizontalSpacing(6);
    layout->setVerticalSpacing(6);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    rows->addWidget(row);
    const QString direction = side == "in" ? "Input" : "Output";
    QLineEdit *key = nullptr;
    if (editable) {
        key = new QLineEdit(port["id"].toString());
        key->setMaxLength(64);
        key->setAccessibleName(direction + " port key");
        key->setToolTip("Key used in JSON and connections");
        key->setPlaceholderText("Key");
        layout->addWidget(key, 0, 0);
        watchLine(key);
    }
    auto *name = new QLineEdit(port["name"].toString());
    name->setMaxLength(60);
    name->setPlaceholderText(m_preview.portLabel(port));
    name->setAccessibleName(direction + " port name");
    name->setToolTip("Label shown on the node");
    layout->addWidget(name, 0, editable ? 1 : 0);
    watchLine(name);
    auto *type = new ComboBox;
    type->setAccessibleName(direction + " port type");
    type->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    type->setMinimumContentsLength(8);
    const auto fixtures = m_preview.fixtures();
    const auto contracts = fixtures["contracts"].toObject();
    const auto selected = port["type"].toString();
    if (chooseType) {
        for (const auto &value : fixtures["portTypes"].toArray()) {
            const auto id = value.toString();
            type->addItem(contracts.value(id).toObject()["label"].toString(), id);
        }
    }
    if (type->findData(selected) < 0)
        type->addItem(contracts.value(selected).toObject()["label"].toString(), selected);
    type->setCurrentIndex(type->findData(selected));
    type->setEnabled(chooseType);
    if (editable) layout->addWidget(type, 1, 0);
    else layout->addWidget(type, 0, 1);
    connect(type, &QComboBox::currentIndexChanged, this, &BlueprintNodeFields::edited);
    if (editable) {
        auto *remove = new Button("Remove");
        remove->setFlat(true);
        remove->setAccessibleName("Remove " + direction.toLower() + " port");
        layout->addWidget(remove, 1, 1, Qt::AlignLeft);
        connect(remove, &Button::clicked, row, [this, row] {
            m_ports.removeIf([row](const auto &editor) { return editor.row == row; });
            row->hide();
            row->deleteLater();
            emit edited();
        });
    }
    m_ports.append({port, side, name, type, key, row});
}

QJsonObject BlueprintNodeFields::build(QString *error, QWidget **focus) const {
    const auto fail = [&](const QString &message, QWidget *widget = nullptr) {
        if (error) *error = message;
        if (focus) *focus = widget;
        return QJsonObject{};
    };
    const auto code = m_operation->currentData().toString();
    if (code.isEmpty()) return fail("Choose a node kind.", m_kind);
    const auto nodeId = m_original["id"].toString(BlueprintPreview::id());
    auto node = code == BlueprintPreview::operationId(m_original)
        ? m_original : m_preview.makeNode(code, nodeId, m_original["x"].toInt(), m_original["y"].toInt());
    node["kind"] = m_kind->currentData().toString();
    node["operation"] = code;
    const auto name = m_name->text().trimmed();
    node["name"] = name.isEmpty() ? defaultName() : name;
    if (m_line) node["setting"] = m_line->text();
    if (m_text) node["setting"] = m_text->toPlainText();
    if (m_choice) node["setting"] = m_choice->currentData().toString();
    for (const auto &[key, field] : m_settings) {
        if (auto *combo = qobject_cast<QComboBox *>(field)) node[key] = combo->currentData().toString();
        else if (auto *line = qobject_cast<QLineEdit *>(field)) node[key] = line->text().trimmed();
    }
    if (m_scope) {
        // "Only these" with none chosen stays an empty list, which is an issue to fix, never a search of everything.
        if (m_scope->currentData() == "all") node.remove("documents");
        else node["documents"] = QJsonArray::fromStringList(m_documentIds);
    }
    if (m_binding) {
        const auto choice = m_binding->currentData().toString();
        if (code == "lora") node["adapter"] = choice;
        else {
            if (node["model"].toString() != choice) node.remove("adapter");
            node["model"] = choice;
        }
    }
    const auto contracts = m_preview.fixtures()["contracts"].toObject();
    // An operation the catalog doesn't describe has no port editors; its ports stay as they were.
    const bool workflowStep = code == "run-blueprint" || code == "for-each";
    const bool knownOperation = !m_preview.operation(code).isEmpty() && !workflowStep;
    if (workflowStep && m_childPick) {
        const auto child = m_childPick->currentData().toString();
        node["blueprint"] = child;
        node["revision"] = child.isEmpty() ? 0 : m_childPick->currentData(Qt::UserRole + 1).toLongLong();
        node["blueprintName"] = m_childPick->currentData(Qt::UserRole + 2).toString();
        if (m_itemPick) node["itemInput"] = m_itemPick->currentData().toString();
        if (!m_childGraph.isEmpty()) {
            const auto [in, out] = BlueprintPreview::childPorts(m_childGraph, code, node["itemInput"].toString());
            if (in.isEmpty() && out.isEmpty() && code == "for-each")
                return fail("For each needs a blueprint with one Output node and an Input for each item.", m_childPick);
            node["in"] = in;
            node["out"] = out;
        }
    }
    for (const auto &direction : {QString("in"), QString("out")}) {
        if (!knownOperation) continue;
        QJsonArray ports;
        QSet<QString> usedNames, usedKeys;
        for (const auto &editor : m_ports) {
            if (editor.direction != direction) continue;
            const auto customName = editor.name->text().trimmed();
            const auto portName = customName.isEmpty() ? editor.name->placeholderText() : customName;
            if (usedNames.contains(portName.toCaseFolded()))
                return fail("Give each port on the same side a distinct name.", editor.name);
            usedNames.insert(portName.toCaseFolded());
            auto port = editor.port;
            const auto type = editor.type->currentData().toString();
            if (port["type"].toString() != type || !port.contains("schema"))
                port["schema"] = contracts.value(type).toObject()["schema"];
            port.remove("chooseType");
            if (editor.key) {
                const auto key = editor.key->text().trimmed();
                static const QRegularExpression validKey("^[A-Za-z][A-Za-z0-9_-]{0,63}$");
                if (!validKey.match(key).hasMatch() || usedKeys.contains(key)
                    || (key == "adapter" && direction == m_resourceSide && !m_resourcePort.isEmpty()))
                    return fail("Use distinct port keys starting with a letter. Keys can contain numbers, underscores, and hyphens.",
                                editor.key);
                usedKeys.insert(key);
                port["id"] = key;
            }
            port["type"] = type;
            port["name"] = portName;
            ports.append(port);
        }
        if (editableKeys(code, direction) && ports.isEmpty())
            return fail("Keep at least one " + QString(direction == "in" ? "input" : "output") + " data port.");
        if (direction == m_resourceSide && !m_resourcePort.isEmpty()) ports.append(m_resourcePort);
        node[direction] = ports;
    }
    if (m_onFailure) {
        // "Take the failure path" gives the step a Failed pin; Stop takes it away.
        const auto choice = m_onFailure->currentData().toString();
        node["onFailure"] = choice;
        node["retries"] = m_retries ? m_retries->currentData().toString() : QString("0");
        QJsonArray outputs;
        for (const auto &port : node["out"].toArray())
            if (port.toObject()["id"] != "failed") outputs.append(port);
        if (choice == "fallback")
            outputs.append(QJsonObject{{"id", "failed"}, {"name", "Failed"}, {"type", "object"},
                                       {"schema", QJsonObject{{"type", "object"}}}});
        node["out"] = outputs;
    }
    if (!m_wires.isEmpty()) {
        // A wired setting is an input pin named after it; unwired, the pin goes away.
        QJsonArray inputs;
        QSet<QString> wiredKeys;
        for (const auto &[key, wire] : m_wires) wiredKeys.insert(key);
        for (const auto &port : node["in"].toArray())
            if (!wiredKeys.contains(port.toObject()["id"].toString())) inputs.append(port);
        for (const auto &[key, wire] : m_wires) {
            if (!wire.toggle->isChecked()) continue;
            const auto type = wire.type == "integer" ? QString("integer") : QString("text");
            inputs.append(QJsonObject{{"id", key}, {"name", wire.title}, {"type", type},
                                      {"schema", QJsonObject{{"type", type == "integer" ? "integer" : "string"}}}});
        }
        node["in"] = inputs;
    }
    if (m_preview.operation(code)["sameType"].toBool() && node["in"].toArray().size() == 1 && node["out"].toArray().size() == 1) {
        // The output takes the input's type, whatever order the type pickers reported in.
        auto outputs = node["out"].toArray();
        auto output = outputs.first().toObject();
        const auto input = node["in"].toArray().first().toObject();
        output["type"] = input["type"];
        output["schema"] = input["schema"];
        outputs.replace(0, output);
        node["out"] = outputs;
    }
    if (code == "validate") {
        // The rules define both ports, so a connection shows the validated shape.
        const auto rules = BlueprintPreview::parseJsonValue(node["setting"].toString()).toObject();
        const auto type = rules["type"].toString();
        if (!rules.isEmpty() && !type.isEmpty()) {
            const auto editorType = type == "string" ? QString("text") : type;
            for (const auto &direction : {QString("in"), QString("out")}) {
                auto ports = node[direction].toArray();
                auto port = ports.first().toObject();
                port["type"] = editorType;
                port["schema"] = direction == "out" ? rules : QJsonObject{{"type", type}};
                ports.replace(0, port);
                node[direction] = ports;
            }
        }
    }
    if (node["response"] == "text") {
        const auto outputs = node["out"].toArray();
        if (outputs.size() != 1 || outputs.first().toObject()["type"] != "text")
            return fail("Plain text requires one text output. Change the response format in Change binding for typed outputs.");
    }
    const auto settingError = m_preview.settingError(node);
    if (!settingError.isEmpty())
        return fail(settingError, m_line ? static_cast<QWidget *>(m_line)
                                  : m_text ? static_cast<QWidget *>(m_text)
                                  : m_settings.isEmpty() ? nullptr : m_settings.first().second);
    if (error) error->clear();
    return node;
}

QWidget *BlueprintNodeFields::firstField() const { return m_kind; }

void BlueprintNodeFields::setHelpShown(bool shown) {
    if (m_helpShown == shown) return;
    m_helpShown = shown;
    m_detail->setVisible(shown);
    loadOptions();
}

void BlueprintNodeFields::setBindingShown(bool shown) {
    if (m_bindingShown == shown) return;
    m_bindingShown = shown;
    loadOptions();
}

QJsonObject BlueprintNodeFields::node() const { return build(nullptr, nullptr); }

QString BlueprintNodeFields::error() const {
    QString message;
    build(&message, nullptr);
    return message;
}

bool BlueprintNodeFields::showError() {
    QString message;
    QWidget *focus = nullptr;
    build(&message, &focus);
    if (message.isEmpty()) {
        m_error->hide();
        return false;
    }
    fail(message);
    if (focus) focus->setFocus();
    return true;
}

bool BlueprintNodeFields::portsChanged() const {
    const auto edited = node();
    if (edited.isEmpty()) return false;
    for (const auto &side : {QString("in"), QString("out")}) {
        const auto before = m_original[side].toArray();
        const auto after = edited[side].toArray();
        if (before.size() != after.size()) return true;
        for (int i = 0; i < before.size(); ++i) {
            const auto a = before.at(i).toObject();
            const auto b = after.at(i).toObject();
            if (a["id"] != b["id"] || a["type"] != b["type"]) return true;
        }
    }
    return false;
}

void BlueprintNodeFields::fail(const QString &message) {
    m_error->setText(message);
    m_error->show();
}

void BlueprintNodeFields::setCurrentBlueprint(const QString &id) {
    if (m_currentBlueprint == id) return;
    m_currentBlueprint = id;
    loadOptions();
}

void BlueprintNodeFields::pickChild(bool announce) {
    const auto id = m_childPick ? m_childPick->currentData().toString() : QString();
    m_childGraph = {};
    const int ticket = ++m_childFetch;
    if (id.isEmpty()) {
        refreshItemInputs();
        if (announce) emit edited();
        return;
    }
    const auto revision = m_childPick->currentData(Qt::UserRole + 1).toLongLong();
    // The ports apply once the revision arrives, so the host sees the port change and asks before
    // dropping wires.
    m_preview.getBlueprint(id, true, [guard = QPointer(this), ticket, announce](const QJsonObject &graph,
                                                                                const QString &error) {
        if (!guard || ticket != guard->m_childFetch) return;
        if (graph.isEmpty()) {
            guard->fail(error.isEmpty() ? "The chosen blueprint could not be loaded." : error);
            return;
        }
        guard->m_childGraph = graph;
        guard->refreshItemInputs();
        if (announce) emit guard->edited();
    }, revision);
}

void BlueprintNodeFields::refreshItemInputs() {
    if (!m_itemPick) return;
    const auto previous = m_itemPick->currentData().toString();
    const QSignalBlocker blocked(m_itemPick);
    m_itemPick->clear();
    for (const auto &value : m_childGraph["nodes"].toArray()) {
        const auto node = value.toObject();
        if (node["kind"] == "input") m_itemPick->addItem(node["name"].toString(node["id"].toString()), node["id"]);
    }
    m_itemPick->setCurrentIndex(qMax(0, m_itemPick->findData(previous)));
}
