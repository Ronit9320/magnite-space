#include "panels/blueprintpreview.h"
#include "textformat.h"
#include "backend_client.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr auto savedKey = "blueprintsPreview/saved";
constexpr auto nodeLibraryKey = "blueprintsPreview/nodeLibrary";
constexpr auto runsKey = "blueprintsPreview/runs";
constexpr qint64 approvalMs = 45000;

QJsonObject findById(const QJsonArray &entries, const QString &id) {
    for (const auto &value : entries) {
        const auto object = value.toObject();
        if (object["id"].toString() == id) return object;
    }
    return {};
}

QStringList strings(const QJsonArray &values) {
    QStringList result;
    for (const auto &value : values) result.append(value.toString());
    return result;
}

QJsonObject price(QJsonObject fields) {
    const double subtotal = std::round(fields["quantity"].toDouble() * fields["unit_price"].toDouble() * 100) / 100;
    const int shipping = subtotal < 50 ? 5 : 0;
    fields["subtotal"] = subtotal;
    fields["shipping"] = shipping;
    fields["total"] = subtotal + shipping;
    return fields;
}

bool writeEntries(const char *key, const QJsonArray &entries, bool persist) {
    if (!persist) return true;
    QSettings settings;
    settings.setValue(key, QJsonDocument(entries).toJson(QJsonDocument::Compact));
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QString validate(const QJsonValue &value, const QJsonObject &schema, const QString &path) {
    const auto type = schema["type"].toString();
    if (type == "integer" && (!value.isDouble() || std::floor(value.toDouble()) != value.toDouble()))
        return path + " must be an integer";
    if (type == "number" && !value.isDouble()) return path + " must be a number";
    if (type == "boolean" && !value.isBool()) return path + " must be a boolean";
    if (type == "array" && !value.isArray()) return path + " must be an array";
    if (type == "array" && schema.contains("items")) {
        const auto items = value.toArray();
        for (int index = 0; index < items.size(); ++index) {
            const auto error = validate(items.at(index), schema["items"].toObject(),
                QString("%1[%2]").arg(path).arg(index));
            if (!error.isEmpty()) return error;
        }
    }
    if (type == "string" && !value.isString()) return path + " must be text";
    if (type == "null" && !value.isNull()) return path + " must be null";
    if (value.isDouble() && schema.contains("minimum") && value.toDouble() < schema["minimum"].toDouble())
        return path + " must be at least " + QString::number(schema["minimum"].toDouble());
    if (value.isString() && value.toString().size() < schema["minLength"].toInt())
        return path + " needs at least " + countOf(schema["minLength"].toInt(), "character");
    if (type != "object") return {};
    if (!value.isObject()) return path + " must be an object";
    const auto object = value.toObject();
    for (const auto &key : strings(schema["required"].toArray()))
        if (!object.contains(key)) return path + "." + key + " is required";
    const auto properties = schema["properties"].toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it) {
        if (!object.contains(it.key())) continue;
        const auto error = validate(object[it.key()], it.value().toObject(), path + "." + it.key());
        if (!error.isEmpty()) return error;
    }
    return {};
}

QJsonValue exampleValue(const QString &type, const QJsonObject &sample) {
    const auto lines = strings(sample["lines"].toArray());
    if (type == "text") return lines.isEmpty() ? QString("Example text") : lines.join(' ');
    if (type == "index") return sample["active"];
    if (type == "clause") return lines.value(sample["active"].toInt() - 1);
    if (type == "integer" || type == "number") return 3;
    if (type == "boolean") return true;
    if (type == "object") return QJsonObject{{"name", "Example"}};
    if (type == "array") return QJsonArray{QJsonObject{{"name", "Example"}}};
    if (type == "fields") return sample["fields"];
    if (type == "order") return price(sample["fields"].toObject());
    return QJsonObject{{"decision", "approved"}};
}

QJsonObject sampleFor(const QJsonArray &samples, const QString &input) {
    for (const auto &value : samples) {
        const auto sample = value.toObject();
        if (strings(sample["lines"].toArray()).join(' ') == input) return sample;
    }
    return samples.first().toObject();
}

qint64 stepDelay(const QString &kind) {
    static const QHash<QString, qint64> delays{
        {"input", 280}, {"selector", 910}, {"lookup", 290}, {"extractor", 1130},
        {"pricing", 320}, {"tool", 300},
    };
    return delays.value(kind, 360);
}

void finishStep(QJsonObject &run, QJsonArray steps, QJsonObject step, qint64 now, const QString &status) {
    const int cursor = run["cursor"].toInt();
    step["status"] = status;
    if (status == "passed" || status == "failed") step["duration"] = stepDelay(BlueprintPreview::operationId(step));
    steps.replace(cursor, step);
    if (status == "passed" && cursor + 1 < steps.size()) {
        auto next = steps.at(cursor + 1).toObject();
        next["status"] = "running";
        steps.replace(cursor + 1, next);
        run["cursor"] = cursor + 1;
        run["nextAt"] = now + stepDelay(BlueprintPreview::operationId(next));
        run["status"] = "running";
    } else {
        run["status"] = status;
        run["ended"] = now;
        for (int i = cursor + 1; i < steps.size(); ++i) {
            auto later = steps.at(i).toObject();
            later["status"] = "skipped";
            steps.replace(i, later);
        }
    }
    run["steps"] = steps;
}
}

BlueprintPreview::BlueprintPreview(QObject *parent, bool persist)
    : BlueprintPreview(nullptr, parent, persist) {}

BlueprintPreview::BlueprintPreview(BackendClient &backend, QObject *parent)
    : BlueprintPreview(&backend, parent, true) {}

BlueprintPreview::BlueprintPreview(BackendClient *backend, QObject *parent, bool persist)
    : QObject(parent), m_persist(persist), m_timer(new QTimer(this)), m_backend(backend) {
    QFile file(":/blueprints/order-preview.json");
    if (file.open(QIODevice::ReadOnly)) m_fixtures = QJsonDocument::fromJson(file.readAll()).object();
    QFile catalogFile(":/blueprints/node-catalog.json");
    const auto catalog = catalogFile.open(QIODevice::ReadOnly)
        ? QJsonDocument::fromJson(catalogFile.readAll()).object() : QJsonObject{};
    auto contracts = m_fixtures["contracts"].toObject();
    const auto genericContracts = catalog["contracts"].toObject();
    for (auto it = genericContracts.begin(); it != genericContracts.end(); ++it)
        contracts.insert(it.key(), it.value());
    m_fixtures["contracts"] = contracts;
    m_fixtures["nodeTypes"] = catalog["nodeTypes"];
    m_fixtures["portTypes"] = QJsonArray{"text", "integer", "number", "boolean", "object", "array"};

    auto operations = catalog["operations"].toArray();
    const auto legacy = m_fixtures["kinds"].toObject();
    for (const auto &id : {"selector", "extractor", "lookup", "pricing", "tool"}) {
        const auto base = legacy[id].toObject();
        const QString kind = id == QString("selector") || id == QString("extractor") ? "model"
            : id == QString("tool") ? "tool" : "transform";
        QJsonObject spec{{"id", id}, {"kind", kind}, {"label", base["name"].toString() + " (order example)"},
            {"detail", base["detail"]}, {"legacyOnly", id == QString("tool")}};
        for (const auto &side : {QString("in"), QString("out")}) {
            QJsonArray ports;
            for (const auto &type : strings(base[side].toArray()))
                ports.append(QJsonObject{{"id", type}, {"name", contracts.value(type).toObject()["label"]}, {"type", type}});
            spec[side] = ports;
        }
        operations.append(spec);
    }
    m_fixtures["operations"] = operations;

    if (live()) {
        QJsonArray types;
        for (const auto &value : m_fixtures["nodeTypes"].toArray()) {
            types.append(value);
            if (value.toObject()["id"] != "model") continue;
            types.append(QJsonObject{{"id", "reasoning"}, {"label", "Reasoning"},
                {"detail", "Run a thinking checkpoint."}});
            types.append(QJsonObject{{"id", "adapter"}, {"label", "Adapter"},
                {"detail", "Attach trained LoRA weights."}});
            types.append(QJsonObject{{"id", "knowledge"}, {"label", "Knowledge"},
                {"detail", "Search your local documents."}});
            types.append(QJsonObject{{"id", "files"}, {"label", "Files"},
                {"detail", "Read folders and write results."}});
            types.append(QJsonObject{{"id", "workflow"}, {"label", "Workflow"},
                {"detail", "Reuse a saved blueprint."}});
            types.append(QJsonObject{{"id", "flow"}, {"label", "Flow"},
                {"detail", "Choose a path and join paths again."}});
            types.append(QJsonObject{{"id", "training"}, {"label", "Training"},
                {"detail", "Train an adapter from saved rows."}});
        }
        m_fixtures["nodeTypes"] = types;
        contracts["null"] = QJsonObject{{"label", "Null"}, {"schema", QJsonObject{{"type", "null"}}}};
        contracts["receipt"] = QJsonObject{{"label", "Receipt"}, {"schema", QJsonObject{{"type", "object"}}}};
        contracts["adapter-ref"] = QJsonObject{{"label", "LoRA adapter"}, {"schema", QJsonObject{{"type", "string"}}}};
        m_fixtures["contracts"] = contracts;
        m_fixtures["portTypes"] = QJsonArray{"text", "integer", "number", "boolean", "object", "array", "null"};
        QJsonArray catalog;
        for (const auto &value : operations) {
            auto spec = value.toObject();
            const auto op = spec["id"].toString();
            if (op == "selector" || op == "extractor" || op == "tool" || op == "lookup" || op == "pricing") continue;
            if (op == "input") {
                auto port = spec["out"].toArray().first().toObject();
                port["id"] = "value";
                spec["out"] = QJsonArray{port};
                spec["settings"] = QJsonArray{QJsonObject{{"key", "input_type"}, {"label", "Input type"},
                    {"default", "json"}, {"options", QJsonArray{QJsonArray{"json", "Text or JSON"},
                        QJsonArray{"file", "A file (choose it when you run)"},
                        QJsonArray{"folder", "A folder (choose it when you run)"}}}}};
            } else if (op == "first" || op == "count") {
                spec["legacyOnly"] = true;  // Pick item and Summarize rows replace them.
            } else if (op == "field") {
                // Paths (customer.address.city, items[0].price) instead of one field name.
                spec["label"] = "Get field";
                spec["detail"] = "Read a value from an object or list by path, such as customer.city or items[0].price.";
                spec.remove("setting");
                spec["settings"] = QJsonArray{
                    QJsonObject{{"key", "path"}, {"label", "Path"}, {"default", "name"}, {"placeholder", "customer.address.city"},
                                {"wireable", "text"}},
                    QJsonObject{{"key", "default"}, {"label", "If missing (optional)"}, {"placeholder", "Leave empty to fail the step"}}};
                spec["in"] = QJsonArray{QJsonObject{{"id", "value"}, {"name", "Value"}, {"type", "object"}, {"chooseType", true}}};
            } else if (op == "approval") {
                spec["legacyOnly"] = true;  // Run command and Open replace the hand-built action object.
                spec["label"] = "Request approval";
                spec["detail"] = "Request approval for an action supplied as a structured object.";
                spec["in"] = QJsonArray{QJsonObject{{"id", "value"}, {"name", "Action"}, {"type", "object"}}};
            }
            catalog.append(spec);
        }
        const QJsonArray modelIn{QJsonObject{{"id", "value"}, {"name", "Input"}, {"type", "text"}, {"chooseType", true}}};
        const QJsonArray modelOut{QJsonObject{{"id", "value"}, {"name", "Result"}, {"type", "text"}, {"chooseType", true}}};
        // Adapters are chosen in the binding; only older graphs keep a LoRA adapter pin.
        const QJsonObject adapterPort{{"id", "adapter"}, {"name", "LoRA adapter"}, {"type", "adapter-ref"}};
        const auto modelPorts = modelIn;
        catalog.append(QJsonObject{{"id", "generate"}, {"kind", "model"}, {"label", "Generate a response"},
            {"detail", "Send named inputs to a local Transformers or GGUF checkpoint. Return typed JSON or a single plain-text result."},
            {"in", modelPorts}, {"out", modelOut}});
        catalog.append(QJsonObject{{"id", "reason"}, {"kind", "reasoning"}, {"label", "Reason through a task"},
            {"detail", "Use a Transformers or GGUF checkpoint with explicit thinking. The output contains the final answer."},
            {"in", modelPorts}, {"out", modelOut}});
        catalog.append(QJsonObject{{"id", "lora"}, {"kind", "adapter"}, {"label", "Attach trained LoRA"},
            {"detail", "Select local adapter weights and connect them to the LoRA adapter port of a compatible checkpoint."},
            {"legacyOnly", true}, {"out", QJsonArray{adapterPort}}});
        // Retired: kept so older graphs still draw and show the repair message.
        catalog.append(QJsonObject{{"id", "pi-reply"}, {"kind", "agent"}, {"label", "Retired Pi Agent"},
            {"detail", "This node was removed. Replace it with a Model node that has Plain text responses and put its instructions in the system prompt."},
            {"legacyOnly", true},
            {"in", QJsonArray{QJsonObject{{"id", "task"}, {"name", "Task"}, {"type", "text"}}}},
            {"out", QJsonArray{QJsonObject{{"id", "reply"}, {"name", "Reply"}, {"type", "text"}}}},
            {"setting", QJsonObject{{"label", "Agent instructions"}, {"multiline", true},
                                    {"placeholder", "Summarize the request in three sentences."}}}});
        catalog.append(QJsonObject{{"id", "agent"}, {"kind", "tool"}, {"label", "Ask the local tool model"},
            {"detail", "Use the loaded tool model. Each external action requires approval."}, {"in", modelIn},
            {"legacyOnly", true},
            {"out", QJsonArray{QJsonObject{{"id", "receipt"}, {"name", "Result"}, {"type", "receipt"}}}}});
        catalog.append(QJsonObject{{"id", "constant"}, {"kind", "transform"}, {"label", "Provide a constant"},
            {"detail", "Supply a fixed JSON value such as a label, threshold, or default setting."},
            {"setting", QJsonObject{{"label", "Value (JSON)"}, {"default", "\"Example\""}, {"multiline", true}}},
            {"out", QJsonArray{QJsonObject{{"id", "value"}, {"name", "Value"}, {"type", "text"}, {"chooseType", true}}}}});
        catalog.append(QJsonObject{{"id", "build-object"}, {"kind", "transform"}, {"label", "Build an object"},
            {"detail", "Combine connected values into one JSON object. Input keys become its field names."},
            {"in", QJsonArray{QJsonObject{{"id", "field"}, {"name", "Field"}, {"type", "text"}, {"chooseType", true}}}},
            {"out", QJsonArray{QJsonObject{{"id", "value"}, {"name", "Object"}, {"type", "object"}}}}});
        const auto port = [](const char *id, const char *name, const char *type, bool choose = false) {
            QJsonObject entry{{"id", id}, {"name", name}, {"type", type}};
            if (choose) entry["chooseType"] = true;
            return entry;
        };
        catalog.append(QJsonObject{{"id", "template"}, {"kind", "transform"}, {"label", "Fill a text template"},
            {"detail", "Insert named inputs into saved text. Write {key} for an input port; use {{ and }} for literal braces."},
            {"setting", QJsonObject{{"label", "Template"}, {"multiline", true}, {"default", "Summary for {name}"},
                                    {"placeholder", "Dear {name}, your order {order} is {status}."}}},
            {"in", QJsonArray{port("name", "Name", "text", true)}},
            {"out", QJsonArray{port("value", "Text", "text")}}});
        QJsonArray comparisons;
        for (const auto &[id, label] : {std::pair{"equals", "Equals"}, {"not-equals", "Does not equal"},
                 {"greater", "Is greater than"}, {"greater-or-equal", "Is at least"}, {"less", "Is less than"},
                 {"less-or-equal", "Is at most"}, {"contains", "Contains"}})
            comparisons.append(QJsonArray{id, label});
        catalog.append(QJsonObject{{"id", "compare"}, {"kind", "transform"}, {"label", "Compare two values"},
            {"detail", "Return true or false. Ordering compares numbers; Contains looks inside text or an array."},
            {"setting", QJsonObject{{"label", "Comparison"}, {"options", comparisons}, {"default", "equals"}}},
            {"in", QJsonArray{port("left", "Value", "number", true), port("right", "Compared with", "number", true)}},
            {"out", QJsonArray{port("value", "Result", "boolean")}}});
        catalog.append(QJsonObject{{"id", "choose"}, {"kind", "transform"}, {"label", "Choose a value"},
            {"detail", "Return one of two connected values based on a true or false condition. Both values are computed."},
            {"in", QJsonArray{port("condition", "Condition", "boolean"), port("if_true", "If true", "text", true),
                              port("if_false", "If false", "text", true)}},
            {"out", QJsonArray{port("value", "Chosen value", "text", true)}}});
        catalog.append(QJsonObject{{"id", "validate"}, {"kind", "transform"}, {"label", "Validate data"},
            {"detail", "Check a value against saved rules. A mismatch fails this step with the field path, and later steps are skipped."},
            {"setting", QJsonObject{{"label", "Rules (JSON Schema subset)"}, {"multiline", true},
                {"default", "{\n  \"type\": \"object\",\n  \"properties\": {\"id\": {\"type\": \"string\", \"minLength\": 1}},\n  \"required\": [\"id\"]\n}"}}},
            {"in", QJsonArray{port("value", "Value", "object")}},
            {"out", QJsonArray{port("value", "Valid value", "object")}}});
        catalog.append(QJsonObject{{"id", "filter"}, {"kind", "transform"}, {"label", "Filter rows"},
            {"detail", "Keep the rows that pass the rules, one per line. Rows without a rule's field fail that rule."},
            {"setting", QJsonObject{{"label", "Rules, one per line"}, {"default", "amount >= 100"}, {"multiline", true},
                                    {"placeholder", "status = \"open\"\ncustomer.tier = \"gold\""}}},
            {"settings", QJsonArray{QJsonObject{{"key", "match"}, {"label", "Keep rows that pass"}, {"default", "all"},
                {"wireable", "text"},
                {"options", QJsonArray{QJsonArray{"all", "All rules"}, QJsonArray{"any", "Any rule"}}}}}},
            {"sameType", true},
            {"in", QJsonArray{port("rows", "Rows", "array")}}, {"out", QJsonArray{port("rows", "Matching rows", "array")}}});
        catalog.append(QJsonObject{{"id", "sort"}, {"kind", "transform"}, {"label", "Sort rows"},
            {"detail", "Order rows by one field. Add desc for largest first. Rows without the field go last."},
            {"setting", QJsonObject{{"label", "Sort by"}, {"default", "amount desc"}, {"placeholder", "name   ·   amount desc"}}},
            {"sameType", true},
            {"in", QJsonArray{port("rows", "Rows", "array")}}, {"out", QJsonArray{port("rows", "Sorted rows", "array")}}});
        catalog.append(QJsonObject{{"id", "search"}, {"kind", "knowledge"}, {"label", "Search documents"},
            {"detail", "Find passages in the Knowledge panel's documents. Connect Context to a Model prompt, or use Results for scores and sources."},
            {"setting", QJsonObject{{"label", "Number of passages"}, {"placeholder", "Blank uses the Knowledge panel setting"}}},
            {"in", QJsonArray{port("query", "Query", "text")}},
            {"out", QJsonArray{port("results", "Results", "array"), port("context", "Context", "text")}}});
        // Files steps: several settings each (spec "settings"), every read or write approved by a person.
        const auto option = [](const QString &value, const QString &title) { return QJsonArray{value, title}; };
        catalog.append(QJsonObject{{"id", "read-files"}, {"kind", "files"}, {"label", "Read files"},
            {"detail", "Read the text of every matching file in a folder, after one approval."},
            {"settings", QJsonArray{
                QJsonObject{{"key", "pattern"}, {"label", "Pattern"}, {"default", "*"}, {"placeholder", "*.md"},
                            {"wireable", "text"}},
                QJsonObject{{"key", "max_files"}, {"label", "File limit"}, {"default", "200"}, {"placeholder", "1 to 1000"},
                            {"wireable", "integer"}}}},
            {"in", QJsonArray{port("folder", "Folder", "text")}},
            {"out", QJsonArray{port("files", "Files", "array")}}});
        auto writeValue = port("value", "Value", "text");
        writeValue["chooseType"] = true;
        catalog.append(QJsonObject{{"id", "write-file"}, {"kind", "files"}, {"label", "Write a file"},
            {"detail", "Save a value as text, JSON, CSV or Markdown, after approving the exact path."},
            {"settings", QJsonArray{
                QJsonObject{{"key", "format"}, {"label", "Format"}, {"default", "text"}, {"wireable", "text"}, {"options", QJsonArray{
                    option("text", "Text"), option("json", "JSON"), option("csv", "CSV"), option("markdown", "Markdown")}}},
                QJsonObject{{"key", "overwrite"}, {"label", "Overwrite"}, {"default", "no"}, {"options", QJsonArray{
                    option("no", "No, stop if the file exists"), option("both", "Keep both, add a number"),
                    option("yes", "Yes, replace it")}}}}},
            {"in", QJsonArray{writeValue, port("path", "Path", "text")}},
            {"out", QJsonArray{port("receipt", "Receipt", "receipt")}}});
        // Actions (Phase 4): the command is split into words when saved and each {field} fills only its own word,
        // so a value can never add a command. You approve the exact program and arguments.
        catalog.append(QJsonObject{{"id", "run-command"}, {"kind", "tool"}, {"label", "Run command"},
            {"detail", "Run a program with values from wires, after approving the exact command. No shell is used."},
            {"settings", QJsonArray{
                QJsonObject{{"key", "command"}, {"label", "Command"}, {"default", "scripts/notify.sh {path}"},
                            {"placeholder", "scripts/notify.sh {path}"}},
                QJsonObject{{"key", "timeout_s"}, {"label", "Time limit (seconds)"}, {"default", "60"},
                            {"placeholder", "1 to 600"}},
                QJsonObject{{"key", "allow_failure"}, {"label", "If it exits with an error"}, {"default", "no"},
                            {"options", QJsonArray{option("no", "Stop the step"), option("yes", "Continue with the exit code")}}}}},
            {"in", QJsonArray{port("path", "Path", "text", true)}},
            {"out", QJsonArray{port("receipt", "Receipt", "receipt")}}});
        // Learning (Phase 5): save rows to a Training dataset, then queue an adapter on a base checkpoint.
        catalog.append(QJsonObject{{"id", "append-rows"}, {"kind", "dataset"}, {"label", "Save to dataset"},
            {"detail", "Add rows to a Training dataset, found by name or created on first use. No approval: it is the app's own data."},
            {"settings", QJsonArray{QJsonObject{{"key", "dataset_name"}, {"label", "Training dataset"},
                {"default", "Blueprint examples"}, {"placeholder", "Corrected examples"}}}},
            {"in", QJsonArray{port("rows", "Rows", "array")}},
            {"out", QJsonArray{port("receipt", "Receipt", "receipt")}}});
        catalog.append(QJsonObject{{"id", "train-lora"}, {"kind", "training"}, {"label", "Train adapter"},
            {"detail", "Queue a LoRA adapter on a base checkpoint from a Training dataset, after approval. It returns at once."},
            {"settings", QJsonArray{
                QJsonObject{{"key", "epochs"}, {"label", "Epochs"}, {"default", "3"}, {"placeholder", "1 to 100"}},
                QJsonObject{{"key", "rank"}, {"label", "Rank"}, {"default", "8"}, {"placeholder", "1 to 512"}},
                QJsonObject{{"key", "learning_rate"}, {"label", "Learning rate"}, {"default", "0.0002"},
                            {"placeholder", "0.0002"}},
                QJsonObject{{"key", "adapter_name"}, {"label", "Adapter name (optional)"}, {"default", ""},
                            {"placeholder", "Named after the dataset"}}}},
            {"in", QJsonArray{port("dataset_id", "Dataset", "text")}},
            {"out", QJsonArray{port("receipt", "Receipt", "receipt")}}});
        catalog.append(QJsonObject{{"id", "open"}, {"kind", "tool"}, {"label", "Open"},
            {"detail", "Open a file from the working folder or an http(s) address in its usual app, after approval."},
            {"in", QJsonArray{port("target", "File or address", "text")}},
            {"out", QJsonArray{port("receipt", "Receipt", "receipt")}}});
        // Data helpers (Phase 3). A setting marked "wireable" can take its value from a wire instead.
        const auto line = [](const char *key, const char *label, const char *initial, const char *hint,
                              const char *wire = nullptr) {
            QJsonObject setting{{"key", key}, {"label", label}, {"default", initial}, {"placeholder", hint}};
            if (wire) setting["wireable"] = wire;
            return setting;
        };
        const auto choice = [&](const char *key, const char *label, const char *initial, const QJsonArray &options,
                                const char *wire = nullptr) {
            QJsonObject setting{{"key", key}, {"label", label}, {"default", initial}, {"options", options}};
            if (wire) setting["wireable"] = wire;
            return setting;
        };
        const auto typed = [&](const char *id, const char *name, const char *type) {
            auto entry = port(id, name, type);
            entry["chooseType"] = true;
            return entry;
        };
        catalog.append(QJsonObject{{"id", "pick"}, {"kind", "transform"}, {"label", "Pick item"},
            {"detail", "Take one item from a list: the first, the last, or the one at an index."},
            {"settings", QJsonArray{
                choice("position", "Which item", "first", {option("first", "First"), option("last", "Last"),
                                                           option("index", "At an index")}, "text"),
                line("index", "Index", "0", "0 is the first, -1 the last", "integer")}},
            {"in", QJsonArray{port("value", "List", "array")}}, {"out", QJsonArray{typed("value", "Item", "text")}}});
        catalog.append(QJsonObject{{"id", "summarize"}, {"kind", "transform"}, {"label", "Summarize rows"},
            {"detail", "Count rows and total, average or find the smallest and largest values, overall or per group."},
            {"settings", QJsonArray{
                line("measures", "Measures", "count", "count; sum amount as total; average priority"),
                line("group_by", "Group by (optional)", "", "queue")}},
            {"in", QJsonArray{port("rows", "Rows", "array")}}, {"out", QJsonArray{typed("value", "Summary", "object")}}});
        catalog.append(QJsonObject{{"id", "pluck"}, {"kind", "transform"}, {"label", "Pluck field"},
            {"detail", "Take one field from every row, as a list."},
            {"settings", QJsonArray{line("path", "Path", "name", "customer.city", "text"),
                choice("skip_missing", "Rows without it", "no", {option("no", "Fail the step"), option("yes", "Skip them")})}},
            {"in", QJsonArray{port("rows", "Rows", "array")}}, {"out", QJsonArray{port("values", "Values", "array")}}});
        catalog.append(QJsonObject{{"id", "split"}, {"kind", "transform"}, {"label", "Split text"},
            {"detail", "Cut text into a list by lines, paragraphs, sentences, chunks of a size, or a separator."},
            {"settings", QJsonArray{
                choice("mode", "Split by", "paragraphs", {option("lines", "Lines"), option("paragraphs", "Paragraphs"),
                    option("sentences", "Sentences"), option("chunks", "Chunks of a size"), option("separator", "A separator")}),
                line("size", "Chunk size (characters)", "2000", "100 to 100000", "integer"),
                line("overlap", "Chunk overlap", "0", "At most half the size"),
                line("separator", "Separator", "", "---", "text")}},
            {"in", QJsonArray{port("value", "Text", "text")}}, {"out", QJsonArray{port("pieces", "Pieces", "array")}}});
        catalog.append(QJsonObject{{"id", "join"}, {"kind", "transform"}, {"label", "Join"},
            {"detail", "Turn a list into one text, optionally writing each item with a template."},
            {"settings", QJsonArray{line("separator", "Separator", "\\n", "\\n for a new line", "text"),
                line("item_template", "Each item as (optional)", "", "- {title} ({year})")}},
            {"in", QJsonArray{port("items", "Items", "array")}}, {"out", QJsonArray{port("value", "Text", "text")}}});
        catalog.append(QJsonObject{{"id", "extract"}, {"kind", "transform"}, {"label", "Extract with pattern"},
            {"detail", "Find text with a regular expression: the first match, all matches, or named groups."},
            {"settings", QJsonArray{line("pattern", "Pattern", "\\d+", "ORD-\\d+", "text"),
                choice("mode", "Return", "first", {option("first", "The first match"), option("all", "All matches"),
                                                   option("groups", "Named groups")}),
                choice("ignore_case", "Letter case", "no", {option("no", "Must match"), option("yes", "Ignore")})}},
            {"in", QJsonArray{port("value", "Text", "text")}}, {"out", QJsonArray{typed("value", "Match", "text")}}});
        catalog.append(QJsonObject{{"id", "calculate"}, {"kind", "transform"}, {"label", "Calculate"},
            {"detail", "Work out a number or true/false from named inputs, such as price * qty or refund > 100."},
            {"setting", QJsonObject{{"label", "Expression"}, {"default", "a + b"}, {"placeholder", "round(price * qty, 2)"}}},
            {"in", QJsonArray{typed("a", "a", "number"), typed("b", "b", "number")}},
            {"out", QJsonArray{typed("value", "Result", "number")}}});
        catalog.append(QJsonObject{{"id", "merge-objects"}, {"kind", "transform"}, {"label", "Merge objects"},
            {"detail", "Combine 2 to 8 records into one; later inputs win when fields repeat."},
            {"in", QJsonArray{port("a", "A", "object"), port("b", "B", "object")}},
            {"out", QJsonArray{port("value", "Record", "object")}}});
        catalog.append(QJsonObject{{"id", "now"}, {"kind", "transform"}, {"label", "Current date"},
            {"detail", "The date and time this run started, the same for every step and item."},
            {"settings", QJsonArray{line("format", "Format", "YYYY-MM-DD", "iso, date, time or YYYY-MM-DD HH:mm"),
                choice("zone", "Time zone", "local", {option("local", "This computer"), option("utc", "UTC")})}},
            {"out", QJsonArray{port("value", "Date", "text")}}});
        // Flow steps. A typeGroup's ports share one type: wiring any of them re-types the rest.
        auto branchValue = port("value", "Value", "text");
        branchValue["chooseType"] = true;
        catalog.append(QJsonObject{{"id", "branch"}, {"kind", "flow"}, {"label", "Branch"},
            {"detail", "Send the value down the true or the false path; steps on the other path are skipped."},
            {"typeGroup", QJsonArray{"value", "true", "false"}},
            {"in", QJsonArray{port("condition", "Condition", "boolean"), branchValue}},
            {"out", QJsonArray{port("true", "If true", "text"), port("false", "If false", "text")}}});
        auto mergeIn = [&](const char *id, const char *name) {
            auto entry = port(id, name, "text");
            entry["chooseType"] = true;
            return entry;
        };
        catalog.append(QJsonObject{{"id", "merge"}, {"kind", "flow"}, {"label", "Merge"},
            {"detail", "Continue with the value from whichever path ran."},
            {"typeGroup", QJsonArray{"a", "b", "c", "d", "e", "f", "g", "h", "value"}},
            {"in", QJsonArray{mergeIn("a", "A"), mergeIn("b", "B")}}, {"out", QJsonArray{port("value", "Value", "text")}}});
        // Workflow steps: their ports come from the chosen child revision (childPorts).
        catalog.append(QJsonObject{{"id", "run-blueprint"}, {"kind", "workflow"}, {"label", "Run a blueprint"},
            {"detail", "Run a saved blueprint as one step and use its outputs."},
            {"in", QJsonArray{}}, {"out", QJsonArray{}}});
        catalog.append(QJsonObject{{"id", "for-each"}, {"kind", "workflow"}, {"label", "For each item"},
            {"detail", "Run a saved blueprint once for every item in a list, in order."},
            {"settings", QJsonArray{
                QJsonObject{{"key", "on_error"}, {"label", "If an item fails"}, {"default", "stop"}, {"options", QJsonArray{
                    option("stop", "Stop the run"), option("skip", "Skip it and continue")}}},
                QJsonObject{{"key", "max_items"}, {"label", "Item limit"}, {"default", "200"}, {"placeholder", "1 to 1000"},
                            {"wireable", "integer"}}}},
            {"in", QJsonArray{port("items", "Items", "array")}},
            {"out", QJsonArray{port("results", "Results", "array"), port("errors", "Errors", "array")}}});
        for (const auto &op : {QString("order-clause"), QString("order-price")})
            catalog.append(QJsonObject{{"id", op}, {"kind", "transform"}, {"label", op == "order-clause"
                ? "Look up order clause" : "Validate and price order"}, {"legacyOnly", true}});
        m_fixtures["operations"] = catalog;
        for (const auto &key : {"models", "adapters", "samples", "scenarios", "baseline", "starter"})
            m_fixtures.remove(key);
        const QSettings settings;
        const auto home = qEnvironmentVariable("MAGNITE_HOME", settings.value("storage/dataDir").toString().trimmed());
        const auto identity = home.isEmpty() ? QByteArray{} : QFileInfo(home).absoluteFilePath().toUtf8();
        const auto profile = QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex();
        m_draftsKey = "blueprints/" + profile + "/drafts";
        m_templatesKey = "blueprints/" + profile + "/nodes";
        m_saved = QJsonDocument::fromJson(settings.value(QString::fromLatin1(m_draftsKey)).toByteArray()).array();
        m_nodeLibrary = QJsonDocument::fromJson(settings.value(QString::fromLatin1(m_templatesKey)).toByteArray()).array();
        const auto connectionChanged = [this] {
            ++m_session;
            m_streams.clear();
            const auto waiting = std::exchange(m_refreshingRuns, {});
            for (const auto &waiters : waiting)
                for (const auto &waiter : waiters) waiter({}, "The local service connection changed.");
            m_dirtyRuns.clear();
            m_staleRuns.clear();
            m_unsettledRuns.clear();
            m_serviceError = connected() ? QString{} : QString("The local service is disconnected. Reconnecting…");
            emit serviceChanged();
            if (!connected()) return;
            // The bundled examples are saved once per data folder; list blueprints after that.
            request("POST", "/blueprints/examples", {}, [this](int, const QJsonDocument &) {
                refreshSaved();
                refreshProjects();
            });
            refreshRuns("?limit=50");
            refreshRuns("?active=true");
            refreshRuns("?surface=chat&limit=20", true);
            refreshOptions();
        };
        connect(backend, &BackendClient::baseUrlChanged, this, connectionChanged);
        connectionChanged();
        connect(m_timer, &QTimer::timeout, this, [this] {
            if (!connected()) return;
            const auto records = m_runs;
            for (const auto &value : records) {
                const auto record = value.toObject();
                const auto id = record["id"].toString();
                const auto state = record["status"].toString();
                // An open stream only reports new events: a failed load has to be asked for again.
                const bool changing = (state == "queued" || state == "running" || state == "waiting") &&
                                      (!m_streams.contains(id) || m_staleRuns.contains(id));
                if ((changing || m_unsettledRuns.contains(id)) && !m_refreshingRuns.contains(id)) loadRun(id);
            }
        });
        m_timer->start(2500);
        return;
    }

    seedFixtureProjects();
    if (m_persist) {
        const QSettings settings;
        m_nodeLibrary = QJsonDocument::fromJson(settings.value(nodeLibraryKey).toByteArray()).array();
        m_saved = QJsonDocument::fromJson(settings.value(savedKey).toByteArray()).array();
        m_runs = QJsonDocument::fromJson(settings.value(runsKey).toByteArray()).array();
    }
    const auto starter = m_fixtures["starter"].toObject();
    if (!starter.isEmpty() && runs(starter["id"].toString()).isEmpty()) {
        // Seed the same completed and failed traces as the browser preview.
        QString error;
        for (const auto &scenario : {QString("failure"), QString("normal")}) {
            const auto sample = m_fixtures["samples"].toArray().at(scenario == "normal" ? 1 : 0).toObject();
            const auto runId = start(starter, strings(sample["lines"].toArray()).join(' '), {}, scenario, "Blueprints", &error);
            if (runId.isEmpty()) continue;
            auto run = m_runs.first().toObject();
            const qint64 stamp = QDateTime::currentMSecsSinceEpoch() - (scenario == "normal" ? 3600000 : 7200000);
            run["created"] = stamp;
            run["nextAt"] = stamp + stepDelay("input");
            while (run["status"].toString() == "running") advance(run, run["nextAt"].toInteger());
            m_runs.replace(0, run);
        }
        storeRuns();
    }
    connect(m_timer, &QTimer::timeout, this, &BlueprintPreview::tick);
    m_timer->start(200);
}

QJsonObject BlueprintPreview::example() const {
    const auto savedExample = findById(m_saved, "order-intake");
    return savedExample.isEmpty() ? m_fixtures["starter"].toObject() : savedExample;
}

QJsonObject BlueprintPreview::blueprint(const QString &id) const {
    return findById(m_saved, id);
}

bool BlueprintPreview::saveBlueprint(const QJsonObject &blueprint) {
    auto saved = m_saved;
    const auto key = blueprint["id"].toString();
    int index = 0;
    while (index < saved.size() && saved.at(index).toObject()["id"].toString() != key) ++index;
    // A blueprint stays in its project: a saved one keeps the project it had, a new one joins the open project.
    auto entry = blueprint;
    if (!entry.contains("project_id")) {
        const auto server = findById(m_published, key);
        const auto project = !server.isEmpty() ? server["project_id"].toString()
            : index < saved.size() ? saved.at(index).toObject()["project_id"].toString() : m_currentProject;
        if (!project.isEmpty()) entry["project_id"] = project;
    }
    if (index == saved.size()) saved.prepend(entry);
    else saved.replace(index, entry);
    return storeBlueprints(saved);
}

bool BlueprintPreview::deleteBlueprint(const QString &id) {
    if (id.isEmpty()) return false;
    auto saved = m_saved;
    for (int index = 0; index < saved.size(); ++index) {
        if (saved.at(index).toObject()["id"].toString() != id) continue;
        saved.removeAt(index);
        return storeBlueprints(saved);
    }
    return false;
}

QJsonArray BlueprintPreview::compatibleAdapters(const QString &model, const QString &kind) const {
    QJsonArray result;
    for (const auto &value : m_fixtures["adapters"].toArray()) {
        const auto adapter = value.toObject();
        if (adapter["model"].toString() == model && adapter["kind"].toString() == kind) result.append(adapter);
    }
    return result;
}

bool BlueprintPreview::storeBlueprints(const QJsonArray &saved) {
    if (!writeEntries(live() ? m_draftsKey.constData() : savedKey, saved, m_persist)) return false;
    m_saved = saved;
    emit savedChanged();
    return true;
}

bool BlueprintPreview::storeNodeLibrary(const QJsonArray &nodes) {
    if (!writeEntries(live() ? m_templatesKey.constData() : nodeLibraryKey, nodes, m_persist)) return false;
    m_nodeLibrary = nodes;
    emit nodeLibraryChanged();
    return true;
}

bool BlueprintPreview::saveNodeTemplate(const QString &name, QJsonObject node) {
    if (name.trimmed().isEmpty() || operation(operationId(node)).isEmpty()) return false;
    node.remove("id");
    node.remove("x");
    node.remove("y");
    auto entries = m_nodeLibrary;
    entries.prepend(QJsonObject{{"id", id()}, {"name", name.trimmed()}, {"node", node}});
    return storeNodeLibrary(entries);
}

bool BlueprintPreview::removeNodeTemplate(const QString &entryId) {
    auto entries = m_nodeLibrary;
    for (int index = 0; index < entries.size(); ++index) {
        if (entries.at(index).toObject()["id"].toString() != entryId) continue;
        entries.removeAt(index);
        return storeNodeLibrary(entries);
    }
    return false;
}

QString BlueprintPreview::operationId(const QJsonObject &node) {
    return node["operation"].toString(node["kind"].toString());
}

QJsonObject BlueprintPreview::operation(const QString &id) const {
    return findById(m_fixtures["operations"].toArray(), id);
}

QStringList BlueprintPreview::commandWords(const QString &command) {
    // POSIX word splitting, as the backend does: quotes group words, a backslash escapes outside single quotes.
    // An unmatched quote or a trailing backslash returns no words.
    QStringList words;
    QString word;
    bool inWord = false;
    QChar quote;
    for (int i = 0; i < command.size(); ++i) {
        const QChar ch = command[i];
        if (quote == '\'') {
            if (ch == '\'') quote = QChar();
            else word += ch;
        } else if (quote == '"') {
            if (ch == '"') quote = QChar();
            else if (ch == '\\' && i + 1 < command.size() && QStringLiteral("\\\"$`").contains(command[i + 1])) word += command[++i];
            else if (ch == '\\' && i + 1 >= command.size()) return {};
            else word += ch;
        } else if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (inWord) words << word;
            word.clear();
            inWord = false;
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
            inWord = true;
        } else if (ch == '\\') {
            if (i + 1 >= command.size()) return {};
            word += command[++i];
            inWord = true;
        } else {
            word += ch;
            inWord = true;
        }
    }
    if (!quote.isNull()) return {};
    if (inWord) words << word;
    return words;
}

QString BlueprintPreview::settingError(const QJsonObject &node) const {
    const auto code = operationId(node);
    const auto value = node["setting"].toString();
    if (code == "dataset-rows" && node["dataset"].toString().isEmpty() && !parseJsonValue(value).isArray())
        return "Enter a valid JSON array for the dataset rows.";
    if (code == "field" && node.contains("path")) {
        // Live Get field reads a path, such as customer.city, items[0].price or ["First Name"].
        static const QRegularExpression path(R"(^([A-Za-z_][A-Za-z0-9_-]*|\["([^"\\]|\\.)*"\])(\.[A-Za-z_][A-Za-z0-9_-]*|\[\d+\]|\["([^"\\]|\\.)*"\])*$)");
        if (!path.match(node["path"].toString().trimmed()).hasMatch())
            return "Enter a path such as customer.city, items[0].price or [\"First Name\"].";
    } else if (code == "field" && value.trimmed().isEmpty()) {
        return "Enter the name of the field to read.";
    }
    if (code == "constant") {
        const auto parsed = parseJsonValue(value);
        if (parsed.isUndefined()) return "Enter a valid JSON value. Use double quotes around text.";
        const auto error = validate(parsed, node["out"].toArray().first().toObject()["schema"].toObject(), "Value");
        if (!error.isEmpty()) return error;
    }
    if (code == "pi-reply" && value.size() > 16000) return "Use at most 16,000 characters for agent instructions.";
    if (code == "merge") {
        const auto inputs = node["in"].toArray();
        if (inputs.size() < 2 || inputs.size() > 8) return "Merge takes 2 to 8 inputs.";
        for (const auto &port : inputs)
            if (!QStringLiteral("abcdefgh").contains(port.toObject()["id"].toString()) || port.toObject()["id"].toString().size() != 1)
                return "Name Merge inputs a to h.";
    }
    if (code == "for-each") {
        bool number = false;
        const int limit = node["max_items"].toString().trimmed().toInt(&number);
        if (!number || limit < 1 || limit > 1000) return "Enter an item limit from 1 to 1000.";
    }
    if (code == "read-files") {
        bool number = false;
        const int limit = node["max_files"].toString().trimmed().toInt(&number);
        if (!number || limit < 1 || limit > 1000) return "Enter a file limit from 1 to 1000.";
        const auto pattern = node["pattern"].toString().trimmed();
        if (pattern.isEmpty()) return "Enter a file pattern such as * or *.md.";
        if (pattern.size() > 256) return "Use at most 256 characters for the file pattern.";
    }
    if (code == "input" && node["input_type"].toString("json") != "json") {
        const auto out = node["out"].toArray();
        if (!out.isEmpty() && out.first().toObject()["type"] != "text")
            return "File and folder inputs pass a path, so set the output type to Text.";
    }
    if (code == "append-rows") {
        const auto name = node["dataset_name"].toString().trimmed();
        if (name.isEmpty() && node["dataset_id"].toString().isEmpty()) return "Name the Training dataset to save to.";
        if (name.size() > 200) return "Use at most 200 characters for the dataset name.";
    }
    if (code == "train-lora") {
        bool ok = false;
        const int epochs = node["epochs"].toString().trimmed().toInt(&ok);
        if (!ok || epochs < 1 || epochs > 100) return "Enter 1 to 100 epochs.";
        const int rank = node["rank"].toString().trimmed().toInt(&ok);
        if (!ok || rank < 1 || rank > 512) return "Enter a rank from 1 to 512.";
        const double rate = node["learning_rate"].toString().trimmed().toDouble(&ok);
        if (!ok || rate <= 0 || rate > 1) return "Enter a learning rate above 0 and at most 1, such as 0.0002.";
        if (node["adapter_name"].toString().size() > 200) return "Use at most 200 characters for the adapter name.";
    }
    if (code == "run-command") {
        const auto text = node["command"].toString();
        if (text.size() > 4096) return "Use at most 4,096 characters for the command.";
        for (const auto ch : text)
            if (ch.unicode() < 32 || ch.unicode() == 127) return "Write the command on one line.";
        const auto words = commandWords(text);
        if (!words.isEmpty() && words.first().isEmpty()) return "Start the command with the program to run.";
        if (words.isEmpty()) return text.trimmed().isEmpty()
            ? QString("Enter the command to run, such as scripts/notify.sh {path}.")
            : QString("Close each quote in the command, and do not end it with a backslash.");
        if (words.first().contains('{') || words.first().contains('}'))
            return "Keep the program (the first word) fixed; put {fields} in its arguments.";
        if (words.size() - 1 > 32) return "A command takes at most 32 arguments after the program.";
        static const QRegularExpression field(R"(\{\{|\}\}|\{([A-Za-z][A-Za-z0-9_-]{0,63})\})");
        QSet<QString> used;
        for (const auto &word : words.mid(1))
            for (auto it = field.globalMatch(word); it.hasNext();)
                if (const auto name = it.next().captured(1); !name.isEmpty()) used.insert(name);
        // The same list the backend refuses: programs that run their arguments as code.
        static const QRegularExpression interpreter(
            R"(^(sh|bash|zsh|dash|ksh|mksh|fish|csh|tcsh|ash|busybox|cmd|command|powershell|pwsh|)"
            R"(python[0-9.]*w?|py|pypy[0-9.]*|node|nodejs|deno|bun|perl[0-9.]*|ruby[0-9.]*|php[0-9.]*|lua[0-9.]*|)"
            R"(tclsh[0-9.]*|wish[0-9.]*|osascript|wscript|cscript|mshta|rundll32|env|xargs|sudo|doas|su|nohup|)"
            R"(timeout|nice|ionice|time|eval|exec|ssh|awk|gawk|mawk|nawk|sed|find|git)$)",
            QRegularExpression::CaseInsensitiveOption);
        auto program = words.first();
        program.replace('\\', '/');
        program = program.section('/', -1);
        program.remove(QRegularExpression(R"(\.(exe|com|cmd|bat)$)", QRegularExpression::CaseInsensitiveOption));
        if (!used.isEmpty() && interpreter.match(program).hasMatch())
            return QString("%1 runs its arguments as code, so a value could become a command. "
                           "Put the steps in a script file and pass it the {fields}.").arg(program);
        QSet<QString> keys;
        for (const auto &port : node["in"].toArray()) keys.insert(port.toObject()["id"].toString());
        for (const auto &name : used)
            if (!keys.contains(name))
                return QString("Add an input port with the key %1, or remove {%1} from the command.").arg(name);
        for (const auto &key : keys)
            if (!used.contains(key))
                return QString("Use {%1} in the command, or remove the input port %1.").arg(key);
        bool number = false;
        const int limit = node["timeout_s"].toString().trimmed().toInt(&number);
        if (!number || limit < 1 || limit > 600) return "Enter a time limit from 1 to 600 seconds.";
    }
    if (code == "template") {
        if (value.trimmed().isEmpty()) return "Enter the template text.";
        QSet<QString> keys;
        for (const auto &port : node["in"].toArray()) keys.insert(port.toObject()["id"].toString());
        static const QRegularExpression field(R"(\{\{|\}\}|\{([A-Za-z][A-Za-z0-9_-]{0,63})\})");
        for (auto it = field.globalMatch(value); it.hasNext();) {
            const auto name = it.next().captured(1);
            if (!name.isEmpty() && !keys.contains(name))
                return QString("Add an input port with the key %1, or remove {%1} from the template.").arg(name);
        }
    }
    if (code == "filter") {
        // One rule per line; at least one.
        int rules = 0;
        for (const auto &line : value.split('\n')) {
            if (line.trimmed().isEmpty()) continue;
            ++rules;
            if (parseRule(line).isEmpty())
                return QString("Write each rule as field, comparison, value (\"%1\"). Comparisons: = != > >= < <= contains.")
                    .arg(line.trimmed());
        }
        if (!rules) return "Write at least one rule, such as amount >= 100.";
    }
    if (code == "sort" && parseSort(value).isEmpty()) return "Enter a field name, optionally followed by desc.";
    if (code == "search" && !value.trimmed().isEmpty()) {
        bool number = false;
        const int count = value.trimmed().toInt(&number);
        if (!number || count < 1 || count > 50) return "Enter a number of passages from 1 to 50, or leave it blank.";
    }
    if (code == "validate") {
        const auto rules = parseJsonValue(value);
        if (!rules.isObject() || !rules.toObject()["type"].isString())
            return "Enter a JSON object with a \"type\", for example {\"type\": \"object\"}.";
    }
    return {};
}

namespace {
const std::pair<const char *, const char *> kRuleOperators[] = {
    {">=", "greater-or-equal"}, {"<=", "less-or-equal"}, {"!=", "not-equals"}, {"=", "equals"},
    {">", "greater"}, {"<", "less"}, {"contains", "contains"}};
}

QJsonObject BlueprintPreview::parseRule(const QString &text) {
    // The field is a path: names, [0] indexes and ["quoted keys"].
    static const QRegularExpression rule(R"(^\s*((?:[A-Za-z_][A-Za-z0-9_-]*|\["(?:[^"\\]|\\.)*"\])(?:\.[A-Za-z_][A-Za-z0-9_-]*|\[\d+\]|\["(?:[^"\\]|\\.)*"\])*)\s*(>=|<=|!=|=|>|<|\bcontains\b)\s*(.+?)\s*$)");
    const auto match = rule.match(text);
    if (!match.hasMatch()) return {};
    QString op;
    for (const auto &[symbol, name] : kRuleOperators)
        if (match.captured(2) == QLatin1String(symbol)) op = name;
    // A bare word is text; anything that parses as JSON keeps its type.
    auto value = parseJsonValue(match.captured(3));
    if (value.isUndefined()) value = match.captured(3);
    return {{"field", match.captured(1)}, {"operator", op}, {"value", value}};
}

QString BlueprintPreview::ruleText(const QJsonObject &rule) {
    QString symbol = rule["operator"].toString();
    for (const auto &[text, name] : kRuleOperators)
        if (symbol == QLatin1String(name)) symbol = text;
    return rule["field"].toString() + " " + symbol + " " + jsonText(rule["value"]);
}

QJsonObject BlueprintPreview::parseSort(const QString &text) {
    static const QRegularExpression sort(R"(^\s*([A-Za-z_][A-Za-z0-9_.-]*)(?:\s+(asc|ascending|desc|descending))?\s*$)",
                                         QRegularExpression::CaseInsensitiveOption);
    const auto match = sort.match(text);
    if (!match.hasMatch()) return {};
    return {{"field", match.captured(1)}, {"descending", match.captured(2).startsWith("desc", Qt::CaseInsensitive)}};
}

QString BlueprintPreview::nodeKindLabel(const QString &id) const {
    if (id == "agent") return "Retired Pi Agent";
    return findById(m_fixtures["nodeTypes"].toArray(), id)["label"].toString(id);
}

QString BlueprintPreview::portLabel(const QJsonObject &port) const {
    const auto type = QString(port["type"].toString());
    return port["name"].toString(m_fixtures["contracts"].toObject().value(type).toObject()["label"].toString(type));
}

bool BlueprintPreview::usesOrderSample(const QJsonObject &blueprint, const QString &target) const {
    if (target.isEmpty() && blueprint["id"].toString() == "order-intake") return true;
    for (const auto &value : blueprint["nodes"].toArray()) {
        const auto node = value.toObject();
        if (!target.isEmpty() && node["id"].toString() != target) continue;
        const auto code = operationId(node);
        if (code == "selector" || code == "extractor" || code == "lookup" || code == "pricing") return true;
    }
    return false;
}

QJsonObject BlueprintPreview::makeNode(const QString &operationKey, const QString &nodeId, int x, int y) const {
    const auto spec = operation(operationKey);
    if (spec.isEmpty()) return {};
    const auto kind = spec["kind"].toString();
    const auto contracts = m_fixtures["contracts"].toObject();
    QJsonObject node{{"id", nodeId}, {"kind", kind}, {"operation", operationKey},
        // Transform, Knowledge and Files cards cover several operations, so name the node after what it does.
        {"name", kind == "transform" || kind == "knowledge" || kind == "files" || kind == "workflow" || kind == "flow"
                     ? spec["label"].toString() : nodeKindLabel(kind)},
        {"x", x}, {"y", y}};
    if (!live() && kind == "model") node["model"] = "qwen";
    const auto setting = spec["setting"].toObject();
    if (!setting.isEmpty()) node["setting"] = setting["default"].toString();
    for (const auto &value : spec["settings"].toArray())
        node[value.toObject()["key"].toString()] = value.toObject()["default"].toString();
    for (const auto &side : {QString("in"), QString("out")}) {
        QJsonArray ports;
        for (const auto &value : spec[side].toArray()) {
            auto port = value.toObject();
            const auto type = port["type"].toString();
            port.remove("chooseType");
            port["schema"] = contracts.value(type).toObject()["schema"];
            if (live() && kind == "dataset")
                port["schema"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "object"}}}};
            ports.append(port);
        }
        node[side] = ports;
    }
    return node;
}

QJsonObject BlueprintPreview::adapterSource(const QJsonObject &graph, const QJsonObject &node) {
    if (findById(node["in"].toArray(), "adapter")["type"] != "adapter-ref") return {};
    for (const auto &value : graph["edges"].toArray()) {
        const auto edge = value.toObject();
        if (edge["to"] == node["id"] && edge["in"] == "adapter")
            return findById(graph["nodes"].toArray(), edge["from"].toString());
    }
    return {};
}


QString BlueprintPreview::id() { return QUuid::createUuid().toString(QUuid::Id128); }

bool BlueprintPreview::choosesType(const QJsonObject &node, const QString &side, const QString &portId) const {
    return findById(operation(operationId(node))[side].toArray(), portId)["chooseType"].toBool();
}

QJsonObject BlueprintPreview::withPortType(const QJsonObject &node, const QString &side, const QString &portId,
                                           const QString &type) const {
    const QJsonValue schema = m_fixtures["contracts"].toObject().value(type).toObject()["schema"];
    auto result = node;
    auto ports = node[side].toArray();
    for (int i = 0; i < ports.size(); ++i) {
        auto port = ports.at(i).toObject();
        if (port["id"].toString() != portId) continue;
        port["type"] = type;
        port["schema"] = schema;
        ports.replace(i, port);
    }
    result[side] = ports;
    // Ports in one type group (Branch's value and paths, Merge's inputs and output) share the type.
    const auto group = operation(operationId(node))["typeGroup"].toArray();
    if (group.contains(portId)) {
        for (const auto &groupSide : {QString("in"), QString("out")}) {
            auto members = result[groupSide].toArray();
            for (int i = 0; i < members.size(); ++i) {
                auto member = members.at(i).toObject();
                if (!group.contains(member["id"])) continue;
                member["type"] = type;
                member["schema"] = schema;
                members.replace(i, member);
            }
            result[groupSide] = members;
        }
        return result;
    }
    // An operation that returns the type it receives keeps its single input and output in step.
    const auto other = side == "in" ? QString("out") : QString("in");
    auto paired = result[other].toArray();
    if (operation(operationId(node))["sameType"].toBool() && ports.size() == 1 && paired.size() == 1) {
        auto port = paired.first().toObject();
        port["type"] = type;
        port["schema"] = schema;
        paired.replace(0, port);
        result[other] = paired;
    }
    return result;
}

QJsonObject BlueprintPreview::connectGraph(const QJsonObject &blueprint, const QJsonObject &edge, int *droppedEdges,
                                           QString *error) const {
    if (droppedEdges) *droppedEdges = 0;
    if (error) error->clear();
    const auto from = edge["from"].toString(), to = edge["to"].toString();
    const auto out = edge["out"].toString(), in = edge["in"].toString();
    QJsonObject graph = blueprint;
    QJsonArray edges;
    for (const auto &value : blueprint["edges"].toArray()) {
        const auto existing = value.toObject();
        if (existing["to"].toString() == to && existing["in"].toString() == in) continue;  // replaced
        edges.append(existing);
    }
    auto nodes = blueprint["nodes"].toArray();
    const auto indexOf = [&](const QString &id) {
        for (int i = 0; i < nodes.size(); ++i)
            if (nodes.at(i).toObject()["id"].toString() == id) return i;
        return -1;
    };
    const int source = indexOf(from), target = indexOf(to);
    if (source >= 0 && target >= 0) {
        const auto sourceNode = nodes.at(source).toObject(), targetNode = nodes.at(target).toObject();
        const auto sourceType = findById(sourceNode["out"].toArray(), out)["type"].toString();
        const auto targetType = findById(targetNode["in"].toArray(), in)["type"].toString();
        const auto contracts = m_fixtures["contracts"].toObject();
        bool sourceWired = false;
        for (const auto &value : edges)
            sourceWired |= value.toObject()["from"].toString() == from && value.toObject()["out"].toString() == out;
        QString retyped;
        if (sourceType != targetType && !sourceType.isEmpty() && !targetType.isEmpty()) {
            if (choosesType(targetNode, "in", in) && contracts.contains(sourceType)) {
                nodes.replace(target, withPortType(targetNode, "in", in, sourceType));
                retyped = to;
            } else if (choosesType(sourceNode, "out", out) && !sourceWired && contracts.contains(targetType)) {
                // An output that already feeds other inputs keeps its type; only a free one adopts the target's.
                nodes.replace(source, withPortType(sourceNode, "out", out, targetType));
                retyped = from;
            }
        }
        graph["nodes"] = nodes;
        if (!retyped.isEmpty()) {
            for (int i = edges.size() - 1; i >= 0; --i) {
                const auto other = edges.at(i).toObject();
                if (other["from"].toString() != retyped && other["to"].toString() != retyped) continue;
                auto without = edges;
                without.removeAt(i);
                auto probe = graph;
                probe["edges"] = without;
                if (connectionError(probe, other).isEmpty()) continue;
                edges = without;
                if (droppedEdges) ++*droppedEdges;
            }
        }
    }
    graph["edges"] = edges;
    const auto problem = connectionError(graph, edge);
    if (!problem.isEmpty()) {
        if (error) *error = problem;
        return {};
    }
    edges.append(edge);
    graph["edges"] = edges;
    return graph;
}

QString BlueprintPreview::dropError(const QJsonObject &blueprint, const QJsonObject &edge) const {
    QString error;
    connectGraph(blueprint, edge, nullptr, &error);
    return error;
}

QString BlueprintPreview::connectionError(const QJsonObject &blueprint, const QJsonObject &edge) const {
    const auto from = edge["from"].toString();
    const auto to = edge["to"].toString();
    const auto nodes = blueprint["nodes"].toArray();
    const auto outgoing = findById(findById(nodes, from)["out"].toArray(), edge["out"].toString());
    const auto incoming = findById(findById(nodes, to)["in"].toArray(), edge["in"].toString());
    if (outgoing.isEmpty() || incoming.isEmpty()) return "Select an output port and an input port.";
    const auto fromType = outgoing["schema"].toObject()["type"].toString();
    const auto toType = incoming["schema"].toObject()["type"].toString();
    const bool adapterOutput = outgoing["type"] == "adapter-ref";
    const bool adapterInput = incoming["type"] == "adapter-ref";
    if (adapterOutput != adapterInput) return "Connect LoRA adapter outputs to LoRA adapter inputs.";
    if (adapterInput && !findById(nodes, to)["adapter"].toString().isEmpty())
        return "Clear the checkpoint's direct adapter binding before connecting a LoRA adapter.";
    if (fromType != toType && !(live() && fromType == "integer" && toType == "number")) {
        const auto contracts = m_fixtures["contracts"].toObject();
        return QString("%1 cannot connect to %2. Choose an input with the same type.")
            .arg(contracts.value(outgoing["type"].toString()).toObject()["label"].toString(),
                 contracts.value(incoming["type"].toString()).toObject()["label"].toString());
    }
    const auto edges = blueprint["edges"].toArray();
    for (const auto &value : edges) {
        const auto existing = value.toObject();
        if (existing["to"] == edge["to"] && existing["in"] == edge["in"])
            return "This input already has a connection. Remove it before connecting a new output.";
    }
    QStringList pending{to};
    QSet<QString> visited;
    while (!pending.isEmpty()) {
        const auto next = pending.takeLast();
        if (next == from) return "This connection would create a cycle.";
        if (visited.contains(next)) continue;
        visited.insert(next);
        for (const auto &value : edges) {
            const auto existing = value.toObject();
            if (existing["from"].toString() == next) pending.append(existing["to"].toString());
        }
    }
    return {};
}

QStringList BlueprintPreview::issues(const QJsonObject &blueprint) const {
    QStringList result;
    bool hasSource = false;
    const auto nodes = blueprint["nodes"].toArray();
    const auto edges = blueprint["edges"].toArray();
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        const auto name = node["name"].toString();
        const auto kind = operationId(node);
        hasSource |= kind == "input" || kind == "dataset-rows" || kind == "constant";
        const auto invalidSetting = settingError(node);
        if (!invalidSetting.isEmpty()) result << name + " · " + invalidSetting;
        if (live() && (kind == "generate" || kind == "reason") && node["model"].toString().isEmpty())
            result << name + " needs a local checkpoint.";
        if (live() && kind == "train-lora" && node["model"].toString().isEmpty())
            result << name + " needs a base checkpoint to train.";
        if (kind == "lora" && node["adapter"].toString().isEmpty())
            result << name + " needs a trained adapter.";
        if (live() && kind == "search" && node["documents"].isArray()) {
            const auto chosen = node["documents"].toArray();
            const bool gone = m_documentsKnown && std::any_of(chosen.cbegin(), chosen.cend(), [this](const QJsonValue &id) {
                return findById(m_documents, id.toString()).isEmpty();
            });
            if (chosen.isEmpty()) result << name + " needs at least one document to search.";
            else if (gone) result << name + " uses a document that is no longer in Knowledge. Choose its documents again.";
        }
        if ((kind == "run-blueprint" || kind == "for-each") && node["blueprint"].toString().isEmpty())
            result << name + " needs a blueprint to run.";
        if (kind == "selector" || kind == "extractor") {
            const auto model = findById(m_fixtures["models"].toArray(), node["model"].toString());
            const auto adapter = findById(compatibleAdapters(node["model"].toString(), kind), node["adapter"].toString());
            if (!model["supported"].toBool()) result << name + " needs a Torch / PEFT checkpoint.";
            else if (adapter.isEmpty()) result << name + " needs a compatible adapter.";
        }
        for (const auto &portValue : node["in"].toArray()) {
            const auto port = portValue.toObject();
            if (port["type"] == "adapter-ref") continue;
            const bool connected = std::any_of(edges.cbegin(), edges.cend(), [&](const auto &edgeValue) {
                const auto edge = edgeValue.toObject();
                return edge["to"] == node["id"] && edge["in"] == port["id"];
            });
            if (!connected)
                result << QString("%1 needs a connection to %2.").arg(name, portLabel(port));
        }
    }
    if (!hasSource) result.prepend(live() ? "Add an Input, Dataset, or Constant node." : "Add an Input or Dataset node.");
    if (live() && std::none_of(nodes.begin(), nodes.end(), [](const auto &node) {
        return node.toObject()["kind"].toString() == "output";
    })) result << "Add an Output node.";
    for (int i = 0; i < edges.size(); ++i) {
        auto remaining = edges;
        remaining.removeAt(i);
        auto graph = blueprint;
        graph["edges"] = remaining;
        const auto error = connectionError(graph, edges.at(i).toObject());
        if (!error.isEmpty()) result.append(error);
    }
    result.removeDuplicates();
    return result;
}

QList<BlueprintPreview::Warning> BlueprintPreview::warnings(const QJsonObject &blueprint) {
    const auto nodes = blueprint["nodes"].toArray();
    QHash<QString, QString> operations, kinds;
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        operations[node["id"].toString()] = operationId(node);
        kinds[node["id"].toString()] = node["kind"].toString();
    }
    QMultiHash<QString, QJsonObject> into, outOf;
    for (const auto &value : blueprint["edges"].toArray()) {
        const auto edge = value.toObject();
        into.insert(edge["to"].toString(), edge);
        outOf.insert(edge["from"].toString(), edge);
    }
    const auto isModel = [&](const QString &id) { return operations[id] == "generate" || operations[id] == "reason"; };
    // Every node whose value reaches `start`, which is left out; follow(edge) says which wires to go back along.
    const auto upstream = [&](const QString &start, const std::function<bool(const QJsonObject &)> &follow) {
        QSet<QString> seen;
        QStringList next{start};
        while (!next.isEmpty())
            for (const auto &edge : into.values(next.takeLast())) {
                const auto from = edge["from"].toString();
                if (seen.contains(from) || !follow(edge)) continue;
                seen.insert(from);
                next << from;
            }
        return seen;
    };

    QList<Warning> result;
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        const auto id = node["id"].toString();
        const auto type = node["input_type"].toString();
        if (operations[id] == "input" && (type == "file" || type == "folder")) {
            // Follow the location through the steps that only put it into a text or pass it on.
            static const QSet<QString> passes{"template", "merge", "branch", "pass", "format"};
            QSet<QString> seen{id};
            QStringList next{id};
            bool usedAsText = false;
            while (!next.isEmpty() && !usedAsText)
                for (const auto &edge : outOf.values(next.takeLast())) {
                    const auto to = edge["to"].toString();
                    const auto operation = operations[to];
                    usedAsText |= isModel(to) || operation == "output" || (operation == "search" && edge["in"] == "query");
                    if (!passes.contains(operation) || seen.contains(to)) continue;
                    seen.insert(to);
                    next << to;
                }
            if (usedAsText)
                result.append({id, "This passes the file's location, not its contents. To ask about a PDF, choose it in "
                                   "Search documents. To read a folder, use Read files."});
        }
        if (operations[id] == "read-files") {
            for (const auto &edge : into.values(id)) {
                const auto source = findById(nodes, edge["from"].toString());
                if (edge["in"] == "folder" && operationId(source) == "input" && source["input_type"] == "file") {
                    result.append({id, "Read files needs a folder."});
                    break;
                }
            }
        }
        if (isModel(id)) {
            // The passages this model reads: searches that reach it without going through another model or blueprint.
            const auto read = upstream(id, [&](const QJsonObject &edge) {
                const auto to = edge["to"].toString(), from = edge["from"].toString();
                if (to != id && kinds[to] != "transform" && kinds[to] != "flow") return false;
                return operations[from] != "search" || edge["out"] != "failed";
            });
            for (const auto &search : read) {
                if (operations[search] != "search") continue;
                // What was searched for, and whether any of it reaches the model other than as passages.
                auto asked = upstream(search, [&](const QJsonObject &edge) {
                    return edge["to"] != search || edge["in"] == "query";
                });
                asked.removeIf([&](const QString &from) { return operations[from] == "constant" || operations[from] == "now"; });
                const auto known = upstream(id, [&](const QJsonObject &edge) { return edge["from"] != search; });
                if (asked.isEmpty() || known.intersects(asked)) continue;
                result.append({id, "The model sees the passages but not the question. Connect the question too."});
                break;
            }
        }
    }
    return result;
}

QString BlueprintPreview::start(const QJsonObject &blueprint, const QString &input, const QString &target,
                                const QString &scenario, const QString &source, QString *error) {
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QString{};
    };
    const bool orderSample = usesOrderSample(blueprint, target);
    if ((blueprint.isEmpty() || orderSample) && input.trimmed().isEmpty()) return fail("Enter a sample message.");
    const QString runInput = orderSample ? input.trimmed() : input;
    const auto edges = blueprint["edges"].toArray();
    QJsonArray steps;
    if (blueprint.isEmpty()) {
        steps.append(QJsonObject{{"id", "chat-tool"}, {"kind", "chat-tool"}, {"name", "Review tool request"}});
    } else if (!target.isEmpty()) {
        auto node = findById(blueprint["nodes"].toArray(), target);
        if (node.isEmpty()) return fail("Select an existing node to test.");
        steps.append(node);
    } else {
        const auto problems = issues(blueprint);
        if (!problems.isEmpty()) return fail(problems.join('\n'));
        auto remaining = blueprint["nodes"].toArray();
        QSet<QString> ordered;
        bool hasTool = false;
        while (!remaining.isEmpty()) {
            int index = 0;
            for (; index < remaining.size(); ++index) {
                const auto node = remaining.at(index).toObject();
                if (std::none_of(edges.cbegin(), edges.cend(), [&](const auto &value) {
                    const auto edge = value.toObject();
                    return edge["to"] == node["id"] && !ordered.contains(edge["from"].toString());
                })) break;
            }
            if (index == remaining.size()) return fail("This workflow contains a cycle.");
            const auto node = remaining.takeAt(index).toObject();
            ordered.insert(node["id"].toString());
            hasTool |= operationId(node) == "tool" || operationId(node) == "approval";
            steps.append(node);
        }
        if (!hasTool && (scenario == "approval" || scenario == "command"))
            steps.append(QJsonObject{{"id", "preview-tool"}, {"kind", "tool"},
                                     {"name", scenario == "command" ? "Check Python version" : "Open order preview"}});
    }
    for (int i = 0; i < steps.size(); ++i) {
        auto step = steps.at(i).toObject();
        step["status"] = i == 0 ? "running" : "queued";
        steps.replace(i, step);
    }
    const auto runId = id();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto sample = orderSample ? sampleFor(m_fixtures["samples"].toArray(), runInput.trimmed()) : QJsonObject{};
    const QJsonObject run{{"id", runId}, {"blueprintId", blueprint["id"].toString()},
        {"name", blueprint.isEmpty() ? QString("Chat tool request") : blueprint["name"].toString()},
        {"revision", blueprint["revision"].toInt()}, {"input", runInput}, {"target", target}, {"scenario", scenario},
        {"source", source}, {"toolChat", blueprint.isEmpty()},
        {"sampleId", sample["id"]}, {"status", "running"}, {"created", now}, {"cursor", 0},
        {"nextAt", now + stepDelay(operationId(steps.first().toObject()))}, {"steps", steps}, {"edges", edges}};
    m_runs.prepend(run);
    storeRuns();
    emit runChanged(runId);
    return runId;
}

bool BlueprintPreview::advance(QJsonObject &run, qint64 now) const {
    const auto state = run["status"].toString();
    if (state != "running" && state != "waiting") return false;
    auto steps = run["steps"].toArray();
    const int cursor = run["cursor"].toInt(-1);
    if (cursor < 0 || cursor >= steps.size()) return false;
    auto step = steps.at(cursor).toObject();
    if (state == "waiting") {
        auto decision = run["decision"].toObject();
        const auto expires = decision["expires"].toInteger();
        if (now < expires) return false;
        decision["status"] = "expired";
        run["decision"] = decision;
        finishStep(run, steps, step, expires, "expired");
        return true;
    }
    const auto eventAt = run["nextAt"].toInteger();
    if (now < eventAt) return false;

    const auto kind = operationId(step);
    const auto sample = findById(m_fixtures["samples"].toArray(), run["sampleId"].toString());
    const auto rawInput = run["input"].toString();
    const auto ports = step["in"].toArray();
    QJsonObject inputs, namedInputs;
    const bool singleNode = !run["target"].toString().isEmpty();
    const bool orderOperation = kind == "selector" || kind == "extractor" || kind == "lookup" || kind == "pricing";
    for (const auto &value : ports) {
        const auto port = value.toObject();
        const auto inputId = port["id"].toString();
        QJsonValue input = QJsonValue::Undefined;
        if (singleNode) {
            const auto type = port["schema"].toObject()["type"].toString();
            if (!orderOperation && ports.size() == 1 && !rawInput.trimmed().isEmpty())
                input = type == "string" ? QJsonValue(rawInput) : parseJsonValue(rawInput);
            else input = exampleValue(port["type"].toString(), sample);
        } else {
            for (const auto &edgeValue : run["edges"].toArray()) {
                const auto edge = edgeValue.toObject();
                if (edge["to"] == step["id"] && edge["in"] == port["id"])
                    input = findById(steps, edge["from"].toString())["output"];
            }
        }
        inputs.insert(inputId, input);
        namedInputs.insert(portLabel(port), input);
    }
    if (kind == "input") namedInputs["Run input"] = rawInput;
    if (kind == "dataset-rows") namedInputs["Dataset rows"] = parseJsonValue(step["setting"].toString());
    step["inputs"] = namedInputs;

    QString error = settingError(step);
    if (kind == "selector" || kind == "extractor") {
        const auto model = findById(m_fixtures["models"].toArray(), step["model"].toString());
        const auto adapter = findById(compatibleAdapters(step["model"].toString(), kind), step["adapter"].toString());
        if (!model["supported"].toBool() || adapter.isEmpty())
            error = "Choose a compatible Torch / PEFT model and adapter before testing this node.";
    }
    for (const auto &value : ports) {
        if (!error.isEmpty()) break;
        const auto port = value.toObject();
        error = validate(inputs.value(port["id"].toString()), port["schema"].toObject(), "input." + portLabel(port));
    }
    if (error.isEmpty() && (kind == "tool" || kind == "chat-tool" || kind == "approval")) {
        const auto requests = m_fixtures["approvalFixtures"].toObject();
        auto decision = requests[run["scenario"].toString() == "command" ? "command" : "file"].toObject();
        decision["status"] = "waiting";
        decision["stepId"] = step["id"];
        decision["expires"] = eventAt + approvalMs;
        run["decision"] = decision;
        run["status"] = "waiting";
        step["status"] = "waiting";
        steps.replace(run["cursor"].toInt(), step);
        run["steps"] = steps;
        return true;
    }
    if (error.isEmpty()) {
        QJsonValue output;
        const auto outputPorts = step["out"].toArray();
        const auto value = inputs.value("value");
        if (kind == "input") {
            const auto schema = outputPorts.at(0).toObject()["schema"].toObject();
            output = schema["type"].toString() == "string" ? QJsonValue(rawInput) : parseJsonValue(rawInput);
        } else if (kind == "dataset-rows") output = parseJsonValue(step["setting"].toString());
        else if (kind == "pass" || kind == "output") output = value;
        else if (kind == "parse-json") {
            output = parseJsonValue(value.toString());
            if (output.isUndefined()) error = "The input is not valid JSON.";
        } else if (kind == "field") {
            const auto property = step["setting"].toString();
            output = value.toObject().value(property);
            if (output.isUndefined()) error = QString("The object has no field named “%1”.").arg(property);
        } else if (kind == "first") {
            if (value.toArray().isEmpty()) error = "The array has no items.";
            else output = value.toArray().first();
        } else if (kind == "count") output = int(value.toArray().size());
        else if (kind == "format") output = value.isString() ? value : QJsonValue(jsonText(value));
        else if (kind == "selector") output = sample["active"];
        else if (kind == "lookup") {
            static const QRegularExpression clausePattern("[^.!?]+[.!?]*");
            QStringList clauses;
            auto matches = clausePattern.globalMatch(inputs["text"].toString());
            while (matches.hasNext()) clauses.append(matches.next().captured().trimmed());
            const int index = inputs["index"].toInt() - 1;
            if (index < 0 || index >= clauses.size()) error = "The selected clause index is outside the message.";
            else output = clauses.at(index);
        } else if (kind == "extractor") {
            auto fields = sample["fields"].toObject();
            if (run["scenario"].toString() == "failure") fields["quantity"] = "six";
            output = fields;
        } else if (kind == "pricing") output = price(inputs["fields"].toObject());
        else error = "This node has an unsupported operation.";
        if (error.isEmpty()) {
            step["output"] = output;
            for (const auto &value : outputPorts) {
                error = validate(output, value.toObject()["schema"].toObject(), "output");
                if (!error.isEmpty()) break;
            }
        }
    }
    if (!error.isEmpty()) step["error"] = error;
    finishStep(run, steps, step, eventAt, error.isEmpty() ? "passed" : "failed");
    return true;
}

QJsonObject BlueprintPreview::run(const QString &runId) const { return findById(m_runs, runId); }

QJsonArray BlueprintPreview::runs(const QString &blueprintId) const {
    QJsonArray result;
    for (const auto &value : m_runs)
        if (value.toObject()["blueprintId"].toString() == blueprintId) result.append(value);
    return result;
}

QJsonArray BlueprintPreview::chatRuns() const {
    QJsonArray result;
    for (const auto &value : m_runs)
        if (value.toObject()["source"].toString() == "Local chat") result.prepend(value);
    if (live()) while (result.size() > 20) result.removeFirst();
    return result;
}

void BlueprintPreview::tick() {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < m_runs.size(); ++i) {
        auto run = m_runs.at(i).toObject();
        if (!advance(run, now)) continue;
        while (advance(run, now)) {}
        updateRun(i, run);
    }
}

void BlueprintPreview::updateRun(int index, const QJsonObject &run) {
    m_runs.replace(index, run);
    storeRuns();
    emit runChanged(run["id"].toString());
}

void BlueprintPreview::storeRuns() {
    if (m_persist) QSettings().setValue(runsKey, QJsonDocument(m_runs).toJson(QJsonDocument::Compact));
}

void BlueprintPreview::decide(const QString &id, bool approved, const QJsonObject &displayed) {
    if (live()) {
        decideLive(id, approved ? "approve_once" : "deny", displayed);
        return;
    }
    for (int i = 0; i < m_runs.size(); ++i) {
        auto run = m_runs.at(i).toObject();
        if (run["id"].toString() != id || run["status"].toString() != "waiting") continue;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (!advance(run, now)) {
            const auto steps = run["steps"].toArray();
            auto step = steps.at(run["cursor"].toInt()).toObject();
            auto decision = run["decision"].toObject();
            decision["status"] = approved ? "approved" : "denied";
            run["decision"] = decision;
            if (approved) step["output"] = QJsonObject{{"decision", "approved"}, {"simulated", true}};
            finishStep(run, steps, step, now, approved ? "passed" : "denied");
        }
        updateRun(i, run);
        return;
    }
}

void BlueprintPreview::addInstead(const QString &id, const QJsonObject &displayed) {
    if (live()) decideLive(id, "append_instead", displayed);
}

void BlueprintPreview::cancel(const QString &id) {
    if (live()) {
        cancelLive(id);
        return;
    }
    for (int i = 0; i < m_runs.size(); ++i) {
        auto run = m_runs.at(i).toObject();
        const auto status = run["status"].toString();
        if (run["id"].toString() != id || (status != "running" && status != "waiting")) continue;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (status != "waiting" || !advance(run, now)) {
            auto decision = run["decision"].toObject();
            if (status == "waiting") {
                decision["status"] = "cancelled";
                run["decision"] = decision;
            }
            const auto steps = run["steps"].toArray();
            finishStep(run, steps, steps.at(run["cursor"].toInt()).toObject(), now, "cancelled");
        }
        updateRun(i, run);
        return;
    }
}

QString BlueprintPreview::statusLabel(const QString &status) {
    static const QHash<QString, QString> labels{{"running", "Running"}, {"waiting", "Waiting for approval"},
        {"passed", "Completed"}, {"failed", "Failed"}, {"cancelled", "Cancelled"}, {"denied", "Denied"},
        {"expired", "Expired"}, {"queued", "Queued"}, {"skipped", "Skipped"}, {"approved", "Approved once"},
        {"pending", "Pending"}, {"unavailable", "Unavailable"}, {"executing", "Executing"},
        {"completed", "Completed"}, {"interrupted", "Interrupted"}, {"rejected", "Not run"}};
    return labels.value(status, status);
}

QString BlueprintPreview::duration(qint64 ms) {
    if (ms < 0) return QString::fromUtf8("—");
    return ms < 1000 ? QString("%1 ms").arg(ms) : QString("%1 s").arg(ms / 1000.0, 0, 'f', 2);
}

QString BlueprintPreview::jsonText(const QJsonValue &value) {
    if (value.isObject()) return QString::fromUtf8(QJsonDocument(value.toObject()).toJson()).trimmed();
    if (value.isUndefined()) return QString::fromUtf8("—");
    const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(json.mid(1, json.size() - 2));
}

QJsonValue BlueprintPreview::parseJsonValue(const QString &text) {
    const auto document = QJsonDocument::fromJson("[" + text.toUtf8() + "]");
    if (document.isArray() && document.array().size() == 1) return document.array().first();
    return QJsonValue::Undefined;
}

bool BlueprintPreview::supportedSchema(const QJsonObject &schema) {
    const auto type = schema["type"].toString();
    if (type != "string" && type != "integer" && type != "number" && type != "object" &&
            type != "boolean" && type != "array" && type != "null") return false;
    if (schema.contains("minimum") && !schema["minimum"].isDouble()) return false;
    if (schema.contains("minLength") && schema["minLength"].toInt(-1) < 0) return false;
    if (schema.contains("required") && !schema["required"].isArray()) return false;
    for (const auto &key : schema["required"].toArray())
        if (!key.isString()) return false;
    if (schema.contains("items") && !supportedSchema(schema["items"].toObject())) return false;
    if (schema.contains("properties") && !schema["properties"].isObject()) return false;
    const auto props = schema["properties"].toObject();
    for (const auto &value : props)
        if (!supportedSchema(value.toObject())) return false;
    return true;
}

QPair<QJsonArray, QJsonArray> BlueprintPreview::childPorts(const QJsonObject &revision, const QString &operation,
                                                           const QString &itemInput) {
    QJsonArray inputs, outputs;
    for (const auto &value : revision["nodes"].toArray()) {
        const auto node = value.toObject();
        const auto kind = node["kind"].toString();
        if (kind != "input" && kind != "output") continue;
        const auto port = node["out"].toArray().first().toObject();
        const QJsonObject derived{{"id", node["id"]}, {"name", node["name"].toString(node["id"].toString())},
                                  {"type", port["type"]}, {"schema", port["schema"]}};
        (kind == "input" ? inputs : outputs).append(derived);
    }
    if (operation != "for-each") return {inputs, outputs};
    const auto item = std::find_if(inputs.cbegin(), inputs.cend(), [&](const QJsonValue &port) {
        return port.toObject()["id"] == itemInput;
    });
    if (outputs.size() != 1 || item == inputs.cend()) return {};
    QJsonArray each{QJsonObject{{"id", "items"}, {"name", "Items"}, {"type", "array"},
        {"schema", QJsonObject{{"type", "array"}, {"items", item->toObject()["schema"]}}}}};
    for (const auto &port : inputs)
        if (port.toObject()["id"] != itemInput) each.append(port);
    const QJsonArray results{
        QJsonObject{{"id", "results"}, {"name", "Results"}, {"type", "array"},
            {"schema", QJsonObject{{"type", "array"}, {"items", outputs.first().toObject()["schema"]}}}},
        QJsonObject{{"id", "errors"}, {"name", "Errors"}, {"type", "array"},
            {"schema", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "object"}}}}}}};
    return {each, results};
}
