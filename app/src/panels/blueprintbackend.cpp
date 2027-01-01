#include "panels/blueprintpreview.h"

#include "backend_client.h"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardItemModel>
#include <QTimer>
#include <QUrl>

namespace {
// A replacement the user approved as an addition is shown as what it became.
void showAsAppend(QJsonObject &decision) {
    decision["type"] = "Add to file";
    if (decision.contains("content")) {
        decision["append"] = true;
        decision.remove("replaces");
    }
    for (const auto *field : {"removedLines", "totalLines", "removed", "canAppend"}) decision.remove(field);
}

using Result = BlueprintPreview::Result;

QJsonObject findById(const QJsonArray &entries, const QString &id) {
    for (const auto &value : entries) {
        const auto entry = value.toObject();
        if (entry["id"].toString() == id) return entry;
    }
    return {};
}

void upsert(QJsonArray &entries, const QJsonObject &entry) {
    for (int i = 0; i < entries.size(); ++i) {
        if (entries.at(i).toObject()["id"] != entry["id"]) continue;
        entries.replace(i, entry);
        return;
    }
    entries.prepend(entry);
}

QString segment(const QString &id) { return QString::fromLatin1(QUrl::toPercentEncoding(id)); }
QString blueprintPath(const QString &id) { return "/blueprints/" + segment(id); }
QString runPath(const QString &id) { return blueprintPath("runs") + "/" + segment(id); }

// ``names`` maps node IDs to display names; a node mapped to "" is omitted (its step already says it).
QString issuesText(const QJsonArray &issues, const QHash<QString, QString> &names = {}) {
    QStringList messages;
    for (const auto &value : issues) {
        const auto issue = value.toObject();
        const auto node = issue["node_id"].toString();
        QString location = names.value(node, node);
        const auto path = issue["path"].toString();
        if (!path.isEmpty()) location += (location.isEmpty() ? QString{} : QString(" · ")) + path;
        if (location.isEmpty()) {
            QStringList fields;
            for (const auto &field : issue["loc"].toArray())
                fields << (field.isDouble() ? QString::number(field.toInt()) : field.toString());
            location = fields.join('.');
        }
        const auto text = issue["message"].toString(issue["msg"].toString());
        if (!text.isEmpty()) messages << (location.isEmpty() ? text : location + ": " + text);
    }
    return messages.join('\n');
}

QString errorText(int status, const QJsonDocument &doc) {
    // Keep the object: a value read from a temporary doc.object() would dangle.
    const auto object = doc.object();
    const QJsonValue detail = object["detail"];
    auto message = detail.isArray() ? issuesText(detail.toArray()) : detail.toString();
    if (message.isEmpty()) message = object["error"].toString();
    if (!message.isEmpty()) return message;
    if (!status) return "The local service is disconnected. Refresh status before retrying.";
    return QString("The local service returned HTTP %1.").arg(status);
}

QString titleCase(const QString &id) {
    auto title = id;
    title.replace('_', ' ').replace('-', ' ');
    if (!title.isEmpty()) title[0] = title[0].toUpper();
    return title;
}

QJsonObject adapterPort() {
    return {{"id", "adapter"}, {"name", "LoRA adapter"}, {"type", "adapter-ref"},
            {"schema", QJsonObject{{"type", "string"}}}};
}

void addAdapterInput(QJsonObject &node) {
    auto ports = node["in"].toArray();
    if (findById(ports, "adapter").isEmpty()) ports.append(adapterPort());
    node["in"] = ports;
}

// Data helper settings (editor text) ↔ parameters (typed JSON). Separators show \n and \t as escapes.
QString unescape(QString text) { return text.replace("\\n", "\n").replace("\\t", "\t"); }
QString escape(QString text) { return text.replace("\n", "\\n").replace("\t", "\\t"); }

// "count; sum amount as total; average priority" ↔ [{"op", "field", "as"}].
QJsonArray parseMeasures(const QString &text) {
    QJsonArray measures;
    for (const auto &part : text.split(';', Qt::SkipEmptyParts)) {
        const auto words = part.simplified().split(' ');
        if (words.isEmpty() || words.first().isEmpty()) continue;
        QJsonObject measure{{"op", words.first()}};
        int at = 1;
        if (words.first() != "count" && at < words.size()) measure["field"] = words.at(at++);
        if (at + 1 < words.size() && words.at(at) == "as") measure["as"] = words.at(at + 1);
        else measure["as"] = measure.contains("field")
            ? words.first() + "_" + measure["field"].toString().section('.', -1).section('[', 0, 0) : words.first();
        measures.append(measure);
    }
    return measures;
}

QString measuresText(const QJsonArray &measures) {
    QStringList parts;
    for (const auto &value : measures) {
        const auto measure = value.toObject();
        auto part = measure["op"].toString();
        if (measure.contains("field")) part += " " + measure["field"].toString();
        part += " as " + measure["as"].toString();
        parts << part;
    }
    return parts.join("; ");
}

QJsonObject helperParameters(const QString &op, const QJsonObject &node) {
    const auto text = [&](const char *key) { return node[key].toString(); };
    const auto number = [&](const char *key, int fallback) {
        bool ok = false;
        const int value = text(key).trimmed().toInt(&ok);
        return ok ? value : fallback;
    };
    if (op == "pick") {
        QJsonObject p{{"position", text("position")}};
        if (text("position") == "index") p["index"] = number("index", 0);
        return p;
    }
    if (op == "summarize") {
        QJsonObject p{{"measures", parseMeasures(text("measures"))}};
        if (!text("group_by").trimmed().isEmpty()) p["group_by"] = text("group_by").trimmed();
        return p;
    }
    if (op == "pluck") return {{"path", text("path")}, {"skip_missing", text("skip_missing") == "yes"}};
    if (op == "split") {
        QJsonObject p{{"mode", text("mode")}};
        if (text("mode") == "chunks") { p["size"] = number("size", 2000); p["overlap"] = number("overlap", 0); }
        if (text("mode") == "separator") p["separator"] = unescape(text("separator"));
        return p;
    }
    if (op == "join") {
        QJsonObject p{{"separator", unescape(text("separator"))}};
        if (!text("item_template").isEmpty()) p["item_template"] = text("item_template");
        return p;
    }
    if (op == "extract") return {{"pattern", text("pattern")}, {"mode", text("mode")}, {"ignore_case", text("ignore_case") == "yes"}};
    if (op == "calculate") return {{"expression", node["setting"].toString()}};
    if (op == "now") return {{"format", text("format")}, {"zone", text("zone")}};
    return {};
}

void helperSettings(const QString &op, const QJsonObject &p, QJsonObject &result) {
    const auto set = [&](const char *key, const QJsonValue &value) {
        result[key] = value.isDouble() ? QString::number(value.toInt()) : value.isBool() ? (value.toBool() ? "yes" : "no")
                                                                                       : value.toString();
    };
    if (op == "summarize") {
        result["measures"] = measuresText(p["measures"].toArray());
        result["group_by"] = p["group_by"].toString();
    } else if (op == "calculate") {
        result["setting"] = p["expression"];
    } else {
        for (auto it = p.begin(); it != p.end(); ++it) set(it.key().toUtf8().constData(), it.value());
        if (p.contains("separator")) result["separator"] = escape(p["separator"].toString());
    }
}

QJsonObject apiNode(const QJsonObject &node) {
    const auto kind = node["kind"].toString();
    const auto op = BlueprintPreview::operationId(node);
    QJsonObject body{{"id", node["id"]}, {"kind", kind}, {"operation", op}, {"name", node["name"]}};
    for (const auto &side : {QString("in"), QString("out")}) {
        QJsonObject ports;
        for (const auto &value : node[side].toArray()) {
            const auto port = value.toObject();
            if (side == "in" && port["type"] == "adapter-ref") continue;
            if (side == "out" && port["id"] == "failed" && node["onFailure"] == "fallback") continue;
            ports[port["id"].toString()] = port["schema"];
        }
        body[side == "in" ? "inputs" : "outputs"] = ports;
    }
    const auto retries = node["retries"].toString("0").toInt();
    if (node["onFailure"] == "fallback" || retries > 0)
        body["on_failure"] = QJsonObject{{"retries", retries}, {"then", node["onFailure"].toString("stop")}};
    if (kind == "model" || kind == "reasoning") {
        QJsonObject binding{{"model_id", node["model"].toString()}};
        if (!node["adapter"].toString().isEmpty()) binding["adapter_id"] = node["adapter"];
        body["binding"] = binding;
        body["max_tokens"] = node["maxTokens"].toInt(kind == "reasoning" ? 1024 : 256);
        body["response"] = node["response"].toString("json");
        body["system_prompt"] = node["prompt"].toString("Return only the requested JSON value.");
    } else if (kind == "adapter") {
        body["adapter_id"] = node["adapter"];
    } else if (kind == "agent") {
        body["instructions"] = node["setting"].toString();
    } else if (kind == "workflow") {
        body["blueprint_id"] = node["blueprint"];
        body["revision"] = node["revision"].toInteger();
        if (op == "for-each") {
            body["item_input"] = node["itemInput"];
            body["on_error"] = node["on_error"].toString("stop");
            body["max_items"] = node["max_items"].toString("200").trimmed().toInt();
        }
    } else if (kind == "files") {
        if (op == "read-files") {
            body["pattern"] = node["pattern"].toString("*");
            body["max_files"] = node["max_files"].toString("200").trimmed().toInt();
        } else {
            body["format"] = node["format"].toString("text");
            body["overwrite"] = node["overwrite"] == "yes";
            body["keep_both"] = node["overwrite"] == "both";
        }
    } else if (kind == "training") {
        body["binding"] = QJsonObject{{"model_id", node["model"].toString()}};
        body["epochs"] = node["epochs"].toString("3").trimmed().toInt();
        body["rank"] = node["rank"].toString("8").trimmed().toInt();
        body["learning_rate"] = node["learning_rate"].toString("0.0002").trimmed().toDouble();
        body["adapter_name"] = node["adapter_name"].toString().trimmed();
    } else if (kind == "dataset" && op == "append-rows") {
        // A step saved by id (through the API) keeps its id until a name is typed.
        const auto name = node["dataset_name"].toString().trimmed();
        if (name.isEmpty() && !node["dataset_id"].toString().isEmpty()) body["dataset_id"] = node["dataset_id"];
        else body["dataset_name"] = name;
    } else if (kind == "input" && node["input_type"].toString("json") != "json") {
        body["input_type"] = node["input_type"];
    } else if (kind == "tool" && op == "run-command") {
        body["command"] = node["command"].toString();
        body["timeout_s"] = node["timeout_s"].toString("60").trimmed().toInt();
        body["allow_failure"] = node["allow_failure"] == "yes";
    } else if (kind == "dataset") {
        if (node["dataset"].toString().isEmpty()) {
            const auto rows = QJsonDocument::fromJson(node["setting"].toString().toUtf8());
            body["binding"] = QJsonObject{{"source", "inline"}, {"rows", rows.isArray() ? QJsonValue(rows.array()) : QJsonValue()}};
        } else {
            body["binding"] = QJsonObject{{"source", "local"}, {"dataset_id", node["dataset"]}};
        }
    } else if (op == "pick" || op == "summarize" || op == "pluck" || op == "split" || op == "join" || op == "extract"
               || op == "calculate" || op == "now" || op == "merge-objects") {
        body["parameters"] = helperParameters(op, node);
    } else if (op == "field" && node.contains("path")) {
        QJsonObject parameters{{"path", node["path"].toString()}};
        const auto fallback = node["default"].toString();
        if (!fallback.isEmpty()) {
            const auto parsed = BlueprintPreview::parseJsonValue(fallback);
            parameters["default"] = parsed.isUndefined() ? QJsonValue(fallback) : parsed;
        }
        body["parameters"] = parameters;
    } else if (op == "field") {
        body["parameters"] = QJsonObject{{"field", node["setting"].toString()}};
    } else if (op == "constant") {
        body["parameters"] = QJsonObject{{"value", BlueprintPreview::parseJsonValue(node["setting"].toString())}};
    } else if (op == "filter" && node.contains("match")) {
        QJsonArray conditions;
        for (const auto &line : node["setting"].toString().split('\n', Qt::SkipEmptyParts)) {
            if (line.trimmed().isEmpty()) continue;
            const auto rule = BlueprintPreview::parseRule(line.trimmed());
            conditions.append(QJsonObject{{"path", rule["field"]}, {"operator", rule["operator"]}, {"value", rule["value"]}});
        }
        body["parameters"] = QJsonObject{{"conditions", conditions}, {"match", node["match"].toString("all")}};
    } else if (op == "filter") {
        body["parameters"] = BlueprintPreview::parseRule(node["setting"].toString());
    } else if (op == "sort") {
        body["parameters"] = BlueprintPreview::parseSort(node["setting"].toString());
    } else if (kind == "knowledge") {
        bool number = false;
        const int count = node["setting"].toString().trimmed().toInt(&number);
        if (number) body["top_k"] = count;
        if (node["min_score"].isDouble()) body["min_score"] = node["min_score"];
        // An empty list is sent as it is: the service refuses it, where leaving it out would search everything.
        if (node["documents"].isArray()) body["documents"] = node["documents"];
    } else if (op == "template") {
        body["parameters"] = QJsonObject{{"template", node["setting"].toString()}};
    } else if (op == "compare") {
        body["parameters"] = QJsonObject{{"operator", node["setting"].toString("equals")}};
    } else if (op == "validate") {
        body["parameters"] = QJsonObject{{"schema", BlueprintPreview::parseJsonValue(node["setting"].toString())}};
    }
    return body;
}

QJsonObject apiGraph(const QJsonObject &graph) {
    QJsonArray nodes, edges;
    for (const auto &value : graph["nodes"].toArray()) nodes.append(apiNode(value.toObject()));
    for (const auto &value : graph["edges"].toArray()) {
        const auto edge = value.toObject();
        edges.append(QJsonObject{{"source", QJsonObject{{"node", edge["from"]}, {"port", edge["out"]}}},
                                 {"target", QJsonObject{{"node", edge["to"]}, {"port", edge["in"]}}}});
    }
    return {{"version", 1}, {"name", graph["name"]}, {"nodes", nodes}, {"edges", edges}};
}

QJsonObject editorNode(const QJsonObject &node, const QJsonObject &layout, int index) {
    const auto id = node["id"].toString();
    const auto binding = node["binding"].toObject();
    QJsonObject result{{"id", id}, {"name", node["name"].toString(titleCase(id))},
        {"kind", node["kind"]}, {"operation", node["operation"]},
        {"x", layout["x"].toInt((index % 4) * 222)}, {"y", layout["y"].toInt((index / 4) * 178)}};
    for (const auto &side : {QString("in"), QString("out")}) {
        const auto ports = node[side == "in" ? "inputs" : "outputs"].toObject();
        QJsonArray entries;
        // Keep the desktop port order when the revision came from this editor.
        QStringList keys;
        const auto local = layout[side].toArray();
        for (const auto &entry : local) {
            const auto key = entry.toObject()["id"].toString();
            if (ports.contains(key) && !keys.contains(key)) keys << key;
        }
        for (const auto &key : ports.keys())
            if (!keys.contains(key)) keys << key;
        for (const auto &key : keys) {
            const auto schema = ports[key].toObject();
            const auto type = schema["type"].toString();
            const auto entry = findById(local, key);
            entries.append(QJsonObject{{"id", key}, {"name", entry["name"].toString(titleCase(key))},
                {"schema", schema}, {"type", type == "string" ? QString("text") : type}});
        }
        result[side] = entries;
    }
    if (binding.contains("model_id")) {
        result["model"] = binding["model_id"];
        result["adapter"] = binding["adapter_id"].toString();
        result["maxTokens"] = node["max_tokens"];
        result["response"] = node["response"];
        result["prompt"] = node["system_prompt"];
    } else if (binding["source"] == "local") {
        result["dataset"] = binding["dataset_id"];
        result["setting"] = "[]";
    } else if (binding["source"] == "inline") {
        result["setting"] = BlueprintPreview::jsonText(binding["rows"]);
    }
    const auto parameters = node["parameters"].toObject();
    const auto op = node["operation"].toString();
    if (op == "field" && parameters.contains("path")) {
        result["path"] = parameters["path"];
        result["default"] = parameters.contains("default")
            ? (parameters["default"].isString() ? parameters["default"].toString() : BlueprintPreview::jsonText(parameters["default"]))
            : QString();
    } else if (op == "field") {
        // A graph saved before paths: its field name is a one-part path.
        result["setting"] = parameters["field"];
        result["path"] = parameters["field"];
    }
    if (op == "pick" || op == "summarize" || op == "pluck" || op == "split" || op == "join" || op == "extract"
        || op == "calculate" || op == "now")
        helperSettings(op, parameters, result);
    if (node["operation"] == "template") result["setting"] = node["parameters"].toObject()["template"];
    if (op == "filter" && parameters.contains("conditions")) {
        QStringList lines;
        for (const auto &value : parameters["conditions"].toArray()) {
            const auto condition = value.toObject();
            lines << BlueprintPreview::ruleText({{"field", condition["path"]}, {"operator", condition["operator"]},
                                                 {"value", condition["value"]}});
        }
        result["setting"] = lines.join('\n');
        result["match"] = parameters["match"].toString("all");
    } else if (op == "filter") {
        result["setting"] = BlueprintPreview::ruleText(parameters);
        result["match"] = "all";
    }
    if (node["operation"] == "sort") {
        const auto sort = node["parameters"].toObject();
        result["setting"] = sort["field"].toString() + (sort["descending"].toBool() ? " desc" : "");
    }
    if (node["kind"] == "knowledge") {
        result["setting"] = node["top_k"].isDouble() ? QString::number(node["top_k"].toInt()) : QString{};
        if (node["min_score"].isDouble()) result["min_score"] = node["min_score"];
        if (node["documents"].isArray()) result["documents"] = node["documents"];
    }
    if (node["operation"] == "compare") result["setting"] = node["parameters"].toObject()["operator"];
    if (node["operation"] == "validate")
        result["setting"] = BlueprintPreview::jsonText(node["parameters"].toObject()["schema"]);
    if (node["operation"] == "constant")
        result["setting"] = BlueprintPreview::jsonText(node["parameters"].toObject()["value"]);
    if (node["kind"] == "agent") result["setting"] = node["instructions"].toString();
    if (node["on_failure"].isObject()) {
        const auto policy = node["on_failure"].toObject();
        result["onFailure"] = policy["then"].toString("stop");
        result["retries"] = QString::number(policy["retries"].toInt());
        if (result["onFailure"] == "fallback") {
            auto outputs = result["out"].toArray();
            outputs.append(QJsonObject{{"id", "failed"}, {"name", "Failed"}, {"type", "object"},
                                       {"schema", QJsonObject{{"type", "object"}}}});
            result["out"] = outputs;
        }
    }
    if (node["kind"] == "workflow") {
        result["blueprint"] = node["blueprint_id"];
        result["revision"] = node["revision"];
        if (node["operation"] == "for-each") {
            result["itemInput"] = node["item_input"];
            result["on_error"] = node["on_error"].toString("stop");
            result["max_items"] = QString::number(node["max_items"].toInt(200));
        }
    }
    if (node["kind"] == "files") {
        if (node["operation"] == "read-files") {
            result["pattern"] = node["pattern"].toString("*");
            result["max_files"] = QString::number(node["max_files"].toInt(200));
        } else {
            result["format"] = node["format"].toString("text");
            result["overwrite"] = node["overwrite"].toBool() ? "yes" : node["keep_both"].toBool() ? "both" : "no";
        }
    }
    if (node["kind"] == "training") {
        result["epochs"] = QString::number(node["epochs"].toInt(3));
        result["rank"] = QString::number(node["rank"].toInt(8));
        result["learning_rate"] = QString::number(node["learning_rate"].toDouble(2e-4));
        result["adapter_name"] = node["adapter_name"].toString();
    }
    if (node["kind"] == "dataset" && node["operation"] == "append-rows") {
        result["dataset_name"] = node["dataset_name"].toString();
        if (node["dataset_id"].isString()) result["dataset_id"] = node["dataset_id"];
    }
    if (node["kind"] == "input") result["input_type"] = node["input_type"].toString("json");
    if (node["kind"] == "tool" && node["operation"] == "run-command") {
        result["command"] = node["command"].toString();
        result["timeout_s"] = QString::number(node["timeout_s"].toInt(60));
        result["allow_failure"] = node["allow_failure"].toBool() ? "yes" : "no";
    }
    if (node["kind"] == "adapter") {
        result["adapter"] = node["adapter_id"];
        result["out"] = QJsonArray{adapterPort()};
    }
    return result;
}

// A graph with no saved desktop layout (an example, an import, another client's graph): one column per
// step depth, left to right, so wires read in the order the steps run.
void layered(QJsonArray &nodes, const QJsonArray &edges) {
    QHash<QString, int> depth;
    for (const auto &value : nodes) depth[value.toObject()["id"].toString()] = 0;
    for (int pass = 0; pass < nodes.size(); ++pass) {
        bool changed = false;
        for (const auto &value : edges) {
            const auto edge = value.toObject();
            const auto from = edge["from"].toString(), to = edge["to"].toString();
            if (depth.contains(from) && depth.contains(to) && depth[to] < depth[from] + 1) {
                depth[to] = depth[from] + 1;
                changed = true;
            }
        }
        if (!changed) break;
    }
    QHash<int, int> rows;
    for (int i = 0; i < nodes.size(); ++i) {
        auto node = nodes[i].toObject();
        const int column = depth.value(node["id"].toString());
        node["x"] = column * 260;
        node["y"] = rows[column]++ * 150;
        nodes[i] = node;
    }
}

QJsonObject editorGraph(const QJsonObject &revision, const QJsonObject &layout = {}) {
    const auto doc = revision["blueprint"].toObject();
    const auto previous = layout["nodes"].toArray();
    QJsonArray nodes, edges;
    for (const auto &value : doc["nodes"].toArray()) {
        const auto node = value.toObject();
        nodes.append(editorNode(node, findById(previous, node["id"].toString()), nodes.size()));
    }
    for (const auto &value : doc["edges"].toArray()) {
        const auto edge = value.toObject();
        const auto from = edge["source"].toObject();
        const auto to = edge["target"].toObject();
        edges.append(QJsonObject{{"from", from["node"]}, {"out", from["port"]}, {"to", to["node"]}, {"in", to["port"]}});
        // Older graphs link an Adapter node to a model node's LoRA adapter pin; keep that pin.
        if (to["port"] == "adapter")
            for (int i = 0; i < nodes.size(); ++i)
                if (nodes[i].toObject()["id"] == to["node"]) {
                    auto target = nodes[i].toObject();
                    addAdapterInput(target);
                    nodes[i] = target;
                }
    }
    if (previous.isEmpty()) layered(nodes, edges);
    return {{"id", revision["id"]}, {"revision", revision["revision"]}, {"name", doc["name"]},
        {"description", layout["description"].toString()}, {"nodes", nodes}, {"edges", edges}, {"dirty", false}};
}

QString approvalType(const QString &kind, const QJsonObject &action) {
    if (kind == "command") return "Run command";
    if (kind == "train") return "Start training";
    if (kind == "read") return "Read file or folder";
    if (kind == "read-files") return "Read files";
    if (kind == "open") return "Open target";
    if (kind != "write") return "Tool request";
    // A settled or refused write no longer says whether it created or replaced the file.
    if (!action.contains("bytes")) return "Write file";
    if (action["append"].toBool()) return "Add to file";
    return action["replaces"].isObject() ? "Replace file" : "Create file";
}

qint64 timestamp(const QJsonValue &date) {
    return QDateTime::fromString(date.toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
}

// A finished run can be reported before its actions are settled, while storage is failing.
bool unsettled(const QJsonObject &record) {
    for (const auto &value : record["decisions"].toArray()) {
        const auto status = value.toObject()["status"].toString();
        if (status == "executing" || status == "approved" || status == "unavailable") return true;
    }
    return false;
}

bool active(const QJsonObject &record) {
    const auto status = record["status"].toString();
    return status == "queued" || status == "running" || status == "waiting";
}

QJsonObject runSummary(const QJsonObject &raw) {
    QJsonObject record{{"id", raw["id"]}, {"blueprintId", raw["blueprint_id"]}, {"name", raw["name"]},
        {"revision", raw["revision"]}, {"target", raw["test_node"].toString()}, {"status", raw["status"]},
        {"source", raw["surface"] == "chat" ? "Local chat" : "Blueprints"},
        {"created", timestamp(raw["created_at"])}};
    if (raw["finished_at"].isString()) record["ended"] = timestamp(raw["finished_at"]);
    if (raw["error"].isObject()) record["error"] = issuesText(QJsonArray{raw["error"]});
    if (raw["tool_chat"].isBool()) record["toolChat"] = raw["tool_chat"];
    return record;
}

// "Qwen3-0.6B + my-adapter": what a step's text was written by, from what the run (or the child workflow)
// was bound to when it was queued; empty for steps that use no model.
QString stepModel(const QJsonObject &snapshot, const QJsonObject &node, const QJsonArray &adapters) {
    const auto id = node["id"].toString();
    const auto bindings = snapshot["bindings"].toObject();
    auto reference = bindings["models"].toObject()[id].toObject()["ref"].toString();
    if (reference.isEmpty() && node["operation"] == "agent")   // these use the model loaded in Chat
        reference = snapshot["tool_model"].toObject()["model"].toString();
    if (reference.isEmpty()) return {};
    const auto adapter = bindings["adapters"].toObject()[id].toObject()["id"].toString();
    const auto model = BlueprintPreview::modelLabel(reference);
    // An adapter deleted since has no name left.
    return adapter.isEmpty() ? model : model + " + " + findById(adapters, adapter)["name"].toString("an adapter");
}

// A Workflow step's child steps for the trace: name, model, status, duration and error, with their own children.
QJsonArray childSteps(const QJsonArray &raw, const QJsonObject &child, const QJsonArray &adapters) {
    const auto nodes = child["blueprint"].toObject()["nodes"].toArray();
    const auto grandchildren = child["children"].toObject();
    QJsonArray result;
    for (const auto &value : raw) {
        const auto step = value.toObject();
        const auto id = step["node_id"].toString();
        const auto node = findById(nodes, id);
        QJsonObject entry{{"id", id}, {"name", node["name"].toString(titleCase(id))}, {"kind", node["kind"]},
                          {"operation", node["operation"]}, {"status", step["status"]},
                          {"inputs", step["inputs"]}, {"output", step["outputs"]},
                          {"usedModel", stepModel(child, node, adapters)}};
        if (step["duration_ms"].isDouble()) entry["duration"] = qRound64(step["duration_ms"].toDouble());
        if (step["error"].isObject()) entry["error"] = step["error"].toObject()["message"];
        if (step["diverted"].isObject()) entry["diverted"] = step["diverted"].toObject()["message"];
        if (step["attempts"].isArray()) entry["attempts"] = step["attempts"].toArray().size();
        if (step["children"].isArray())
            entry["children"] = childSteps(step["children"].toArray(), grandchildren[id].toObject(), adapters);
        result.append(entry);
    }
    return result;
}

QJsonObject displayRun(const QJsonObject &raw, const QJsonArray &approvals, const QJsonArray &adapters) {
    auto record = runSummary(raw);
    const auto snapshot = raw["snapshot"].toObject();
    const auto graph = snapshot["blueprint"].toObject();
    const auto request = snapshot["request"].toObject();
    const auto legacyToolChat = raw["surface"] == "chat" && graph["name"] == "Tool chat" &&
        !snapshot["tool_model"].toObject().isEmpty() && !findById(graph["nodes"].toArray(), "assistant").isEmpty() &&
        request["inputs"].toObject()["messages"].isArray();
    const bool toolChat = raw["tool_chat"].toBool(legacyToolChat);
    QHash<QString, QString> names;
    for (const auto &value : graph["nodes"].toArray()) {
        const auto node = value.toObject();
        names.insert(node["id"].toString(), node["name"].toString(node["id"].toString()));
    }
    if (raw["error"].isObject()) record["error"] = issuesText(QJsonArray{raw["error"]}, names);
    record["details"] = true;
    record["result"] = toolChat ? raw["results"].toObject()["reply"].toObject()["text"] : raw["results"];
    record["toolChat"] = toolChat;
    auto supplied = request["inputs"].toObject();
    if (record["target"].isString() && !record["target"].toString().isEmpty() && supplied.isEmpty())
        supplied = snapshot["test_inputs"].toObject();
    record["supplied"] = supplied;
    const auto prompt = supplied.value("messages").toArray();
    if (toolChat && !prompt.isEmpty()) {
        record["input"] = prompt.last().toObject()["content"].toString();
        record["messages"] = prompt;
        record["model"] = BlueprintPreview::modelLabel(snapshot["tool_model"].toObject()["model"].toString());
    } else {
        const auto single = supplied.size() == 1 ? supplied.begin().value() : QJsonValue();
        if (single.isString()) record["input"] = single.toString();
        else if (!supplied.isEmpty()) record["input"] = BlueprintPreview::jsonText(supplied);
    }
    QJsonArray decisions, steps;
    QSet<QString> paused;
    for (const auto &value : approvals) {
        const auto item = value.toObject();
        const auto action = item["action"].toObject();
        const bool pending = item["status"] == "pending" && !action.isEmpty() && active(record);
        const auto status = item["status"].toString();
        QJsonObject decision{{"id", item["id"]}, {"fingerprint", item["fingerprint"]}, {"stepId", item["node_id"]},
            {"type", approvalType(item["kind"].toString(), action)},
            {"status", pending ? QString("waiting") : status == "pending" ? QString("unavailable") : status},
            {"expires", timestamp(item["expires_at"])}, {"outcome", item["outcome"]}};
        if (action.contains("executable")) {
            decision["executable"] = action["executable"];
            decision["args"] = action["arguments"];
            if (action.contains("working_directory")) decision["cwd"] = action["working_directory"];
            if (action.contains("timeout_s")) decision["timeout"] = action["timeout_s"];
        } else if (item["kind"] == "train") {
            for (const auto *field : {"dataset", "rows", "base_model", "epochs", "rank", "learning_rate", "name"})
                if (action.contains(field)) decision[field] = action[field];
        } else if (action.contains("target")) {
            decision["target"] = action["target"];
            for (const auto *field : {"pattern", "files", "sample", "bytes", "overwrite", "preview", "replaces",
                                      "renamed_from"})
                if (action.contains(field)) decision[field] = action[field];
        }
        if (action.contains("content")) {
            decision["content"] = action["content"];
            if (action.contains("existing_bytes")) decision["existingBytes"] = action["existing_bytes"];
            if (action.contains("append")) decision["append"] = action["append"];
            if (action.contains("can_append")) decision["canAppend"] = action["can_append"];
            if (action.contains("newline_first")) decision["newlineFirst"] = action["newline_first"];
            if (action.contains("removed_lines")) {
                decision["removedLines"] = action["removed_lines"];
                decision["totalLines"] = action["total_lines"];
                decision["removed"] = action["removed"];
            }
        }
        if (item.contains("output")) {
            decision["output"] = item["output"];
            if (item.contains("exit_code")) decision["exitCode"] = item["exit_code"];
        }
        if (item["appended"].toBool()) {
            decision["appended"] = true;
            showAsAppend(decision);
        }
        if (pending) paused.insert(item["node_id"].toString());
        decisions.append(decision);
    }
    if (!paused.isEmpty()) record["status"] = "waiting";
    int cursor = -1;
    const auto nodes = graph["nodes"].toArray();
    for (const auto &value : raw["steps"].toArray()) {
        const auto step = value.toObject();
        const auto id = step["node_id"].toString();
        const auto node = findById(nodes, id);
        auto entry = editorNode(node, {}, 0);
        entry["usedModel"] = stepModel(snapshot, node, adapters);
        const auto status = paused.contains(id) ? QString("waiting") : step["status"].toString();
        if (status == "running" || status == "waiting" || status == "failed") cursor = steps.size();
        entry["status"] = status;
        entry["inputs"] = step["inputs"];
        entry["output"] = step["outputs"];
        if (step["duration_ms"].isDouble()) entry["duration"] = qRound64(step["duration_ms"].toDouble());
        if (step["error"].isObject()) entry["error"] = issuesText(QJsonArray{step["error"]}, {{id, QString{}}});
        if (step["children"].isArray())
            entry["children"] = childSteps(step["children"].toArray(),
                                           snapshot["children"].toObject()[id].toObject(), adapters);
        if (step["items"].isArray()) entry["items"] = step["items"];
        if (step["attempts"].isArray()) entry["attempts"] = step["attempts"].toArray().size();
        if (step["diverted"].isObject()) entry["diverted"] = step["diverted"].toObject()["message"];
        if (step["progress"].isObject()) entry["progress"] = step["progress"];
        steps.append(entry);
    }
    record["steps"] = steps;
    record["cursor"] = cursor;
    record["decisions"] = decisions;
    return record;
}
}

bool BlueprintPreview::connected() const { return m_backend && m_backend->isReady(); }

void BlueprintPreview::request(const QString &method, const QString &path, const QJsonObject &body, Response done) {
    if (!connected()) {
        done(0, {});
        return;
    }
    const auto accept = [self = QPointer(this), epoch = m_session, done = std::move(done)]
        (int status, const QJsonDocument &doc) {
        if (!self) return;
        if (self->m_session == epoch) done(status, doc);
        else done(0, {});
    };
    if (method == "GET") m_backend->get(path, accept);
    else if (method == "POST") m_backend->post(path, body, accept);
    else if (method == "PUT") m_backend->put(path, body, accept);
    else if (method == "DELETE") m_backend->remove(path, accept);
}

QJsonArray BlueprintPreview::saved() const {
    if (!live()) return m_saved;
    auto result = m_published;
    for (const auto &value : m_saved) {
        auto editor = value.toObject();
        const auto server = findById(m_published, editor["id"].toString());
        // The service decides which project a saved blueprint is in and when it last changed.
        for (const auto *field : {"project_id", "updated_at"})
            if (server.contains(field)) editor[field] = server[field];
        // A clean local copy keeps the layout; only the server can list it as saved.
        if (editor["dirty"].toBool() || (!server.isEmpty() && server["revision"] == editor["revision"]))
            upsert(result, editor);
    }
    return result;
}

void BlueprintPreview::api(const QString &method, const QString &path, const QJsonObject &body, Result done) {
    request(method, path, body, [done](int status, const QJsonDocument &doc) {
        if (status < 200 || status >= 300) {
            done({}, status == 0 ? QString("The local service is not connected.") : errorText(status, doc));
            return;
        }
        done(doc.isArray() ? QJsonObject{{"items", doc.array()}} : doc.object(), {});
    });
}

void BlueprintPreview::refreshSaved() {
    if (connected()) fetchSaved(0, {}, ++m_savedRequest);
}

void BlueprintPreview::fetchSaved(int offset, QJsonArray entries, quint64 generation) {
    request("GET", QString("/blueprints?limit=100&offset=%1").arg(offset), {},
        [this, offset, generation, entries = std::move(entries)](int status, const QJsonDocument &doc) mutable {
        if (generation != m_savedRequest) return;
        if (status != 200) {
            m_serviceError = errorText(status, doc);
            emit serviceChanged();
            return;
        }
        const auto page = doc.array();
        for (const auto &value : page) entries.append(value);
        if (page.size() == 100) { fetchSaved(offset + 100, std::move(entries), generation); return; }
        m_serviceError.clear();
        m_published = entries;
        emit savedChanged();
        emit serviceChanged();
    });
}

void BlueprintPreview::getBlueprint(const QString &id, bool publishedOnly, Result done, qint64 revision) {
    const auto draft = blueprint(id);
    if (!publishedOnly && !draft.isEmpty()) {
        const auto published = findById(m_published, id);
        if (!live() || draft["dirty"].toBool() || draft["revision"] == published["revision"]) {
            done(draft, {});
            return;
        }
    }
    auto path = blueprintPath(id);
    if (revision > 0) path += QString("?revision=%1").arg(revision);
    request("GET", path, {}, [done, draft](int status, const QJsonDocument &doc) {
        if (status != 200) { done({}, errorText(status, doc)); return; }
        done(editorGraph(doc.object(), draft), {});
    });
}

void BlueprintPreview::reviseLocal(const QJsonObject &revision, QJsonObject editor, Result done) {
    auto updated = editorGraph(revision, editor);
    const auto id = revision["id"].toString();
    QJsonObject summary{{"id", id}, {"revision", revision["revision"]}, {"name", updated["name"]}};
    if (revision.contains("updated_at")) summary["updated_at"] = revision["updated_at"];
    const auto previous = findById(m_published, id);
    const auto projectId = previous["project_id"].toString(editor["project_id"].toString(m_currentProject));
    if (!projectId.isEmpty()) {
        summary["project_id"] = projectId;
        updated["project_id"] = projectId;
    }
    upsert(m_published, summary);
    if (!saveBlueprint(updated)) {
        emit savedChanged();
        done(updated, "The revision was saved, but the editor layout could not be stored.");
    } else {
        done(updated, {});
    }
    refreshSaved();
    refreshProjects();
}

void BlueprintPreview::publish(const QJsonObject &graph, Result done) {
    const auto revision = graph["revision"].toInteger();
    auto path = blueprintPath(graph["id"].toString()) + QString("?expected_revision=%1").arg(revision);
    // A new blueprint joins its own project, else the open one; the server ignores this on later saves.
    // A draft whose project was deleted goes to My workflows.
    const auto projectId = graph.contains("project_id") ? projectOf(graph) : m_currentProject;
    if (revision == 0 && !projectId.isEmpty()) path += "&project_id=" + segment(projectId);
    request("PUT", path, apiGraph(graph), [this, graph, done](int status, const QJsonDocument &doc) {
        if (status != 200) {
            if (status == 409 || status == 404) refreshSaved();
            done({}, errorText(status, doc));
            return;
        }
        reviseLocal(doc.object(), graph, done);
    });
}

void BlueprintPreview::removeBlueprint(const QString &id, Result done) {
    const auto published = findById(m_published, id);
    const auto removeLocal = [this, done, id] {
        if (!blueprint(id).isEmpty() && !deleteBlueprint(id)) {
            done({}, "The local draft could not be removed.");
            return;
        }
        done({}, {});
    };
    if (published.isEmpty()) {
        // Offline cache entries may point to a revision that still exists.
        if (blueprint(id)["revision"].toInteger() > 0 && !connected()) {
            done({}, "Reconnect to the local service to delete this blueprint.");
            return;
        }
        removeLocal();
        return;
    }
    const auto rev = published["revision"].toInteger();
    request("DELETE", blueprintPath(id) + QString("?expected_revision=%1").arg(rev), {},
        [this, id, done, removeLocal](int status, const QJsonDocument &doc) {
        if (status != 204 && status != 404) {
            done({}, errorText(status, doc));
            return;
        }
        for (int i = 0; i < m_published.size(); ++i) {
            if (m_published.at(i).toObject()["id"] != id) continue;
            m_published.removeAt(i);
            break;
        }
        emit savedChanged();
        removeLocal();
        refreshSaved();
    });
}

void BlueprintPreview::validateLive(const QJsonObject &graph, Result done) {
    request("POST", "/blueprints/capabilities", apiGraph(graph), [done](int status, const QJsonDocument &doc) {
        done(doc.object(), status == 200 ? QString{} : errorText(status, doc));
    });
}

QJsonObject BlueprintPreview::inputContracts(const QJsonObject &graph, const QString &target) {
    QJsonObject ports;
    for (const auto &value : graph["nodes"].toArray()) {
        const auto node = value.toObject();
        const auto id = node["id"].toString();
        const bool input = node["kind"] == "input";
        if (!target.isEmpty() && target != id) continue;
        if (target.isEmpty() && !input) continue;
        for (const auto &value : node[input ? "out" : "in"].toArray()) {
            const auto port = value.toObject();
            if (port["type"] == "adapter-ref") continue;
            ports[target.isEmpty() ? id : port["id"].toString()] = port["schema"];
        }
    }
    return ports;
}

void BlueprintPreview::runLive(const QJsonObject &graph, const QJsonValue &input, const QString &target,
    const QString &folder, Result done) {
    const auto id = graph["id"].toString();
    QString path;
    QJsonObject body;
    if (!target.isEmpty()) {
        auto node = findById(graph["nodes"].toArray(), target);
        if (node.isEmpty()) { done({}, "Choose a node to test."); return; }
        if (findById(node["in"].toArray(), "adapter")["type"] == "adapter-ref") {
            for (const auto &value : graph["edges"].toArray()) {
                const auto edge = value.toObject();
                if (edge["to"] != target || edge["in"] != "adapter") continue;
                const auto adapter = findById(graph["nodes"].toArray(), edge["from"].toString())["adapter"].toString();
                if (adapter.isEmpty()) { done({}, "Select a trained adapter on the connected Adapter node."); return; }
                node["adapter"] = adapter;
                break;
            }
        }
        path = blueprintPath(id) + "/node-tests";
        body = {{"name", graph["name"]}, {"node", apiNode(node)}, {"inputs", input}};
    } else {
        const auto revision = graph["revision"].toInteger();
        if (!revision || graph["dirty"].toBool()) {
            done({}, "Save a revision before running the full blueprint.");
            return;
        }
        path = blueprintPath(id) + "/runs";
        body = {{"revision", revision}, {"mode", "local"}, {"inputs", input}};
        if (!folder.isEmpty()) body["working_directory"] = folder;
    }
    submitRun(path, body, std::move(done));
}

void BlueprintPreview::runToolTask(const QJsonArray &messages, Result done) {
    submitRun("/inference/tool-runs", {{"messages", messages}}, std::move(done));
}

void BlueprintPreview::extractAttachment(const QString &path, int reserve,
                                         std::function<void(int, const QJsonObject &)> done) {
    if (!live()) {
        done(422, QJsonObject{{"detail", QJsonObject{{"code", "unsupported"},
                                                     {"message", "Attachments need the local service."}}}});
        return;
    }
    request("POST", "/attachments/extract", QJsonObject{{"path", path}, {"max_tokens", reserve}},
            [done = std::move(done)](int status, const QJsonDocument &doc) { done(status, doc.object()); });
}

void BlueprintPreview::submitRun(const QString &path, const QJsonObject &body, Result done) {
    request("POST", path, body, [this, done = std::move(done)](int status, const QJsonDocument &doc) {
        if (status != 202) { done({}, errorText(status, doc)); return; }
        auto record = runSummary(doc.object());
        rememberRun(record);
        loadRun(record["id"].toString());
        done(record, {});
    });
}

QJsonArray BlueprintPreview::recentRuns() const {
    QJsonArray result;
    for (const auto &value : m_runs) {
        result.append(value);
        if (result.size() >= 50) break;
    }
    return result;
}

void BlueprintPreview::refreshHistory(const QString &id) {
    if (live() && connected()) refreshRuns(id.isEmpty() ? "?limit=50" : "?blueprint_id=" + segment(id));
}

void BlueprintPreview::refreshActiveRuns() {
    if (live() && connected()) refreshRuns("?active=true");
}

void BlueprintPreview::refreshRuns(const QString &query, bool openChat) {
    request("GET", "/blueprints/runs" + query, {}, [this, openChat](int status, const QJsonDocument &doc) {
        if (status != 200) return;
        for (const auto &value : doc.array()) {
            const auto summary = runSummary(value.toObject());
            const auto id = summary["id"].toString();
            const auto existing = run(id);
            if (existing.isEmpty()) rememberRun(summary);
            if ((openChat && !existing["details"].toBool()) || active(summary) || active(existing)) loadRun(id);
        }
    });
}

void BlueprintPreview::rememberRun(const QJsonObject &record) {
    const auto id = record["id"].toString();
    if (record == run(id)) return;
    for (int i = 0; i < m_runs.size(); ++i) {
        if (m_runs.at(i).toObject()["id"] != id) continue;
        m_runs.removeAt(i);
        break;
    }
    int index = 0;
    while (index < m_runs.size() && m_runs.at(index).toObject()["created"].toInteger() > record["created"].toInteger())
        ++index;
    m_runs.insert(index, record);
    emit runChanged(id);
}

void BlueprintPreview::loadRun(const QString &id, Result done) {
    if (id.isEmpty()) return;
    if (!connected()) {
        if (done) done(run(id), "The local service is disconnected.");
        return;
    }
    if (m_refreshingRuns.contains(id)) {
        if (done) m_refreshingRuns[id].append(done);
        else m_dirtyRuns.insert(id);
        return;
    }
    m_refreshingRuns.insert(id, done ? QList<Result>{done} : QList<Result>{});
    const auto epoch = m_session;
    const auto finish = [this, id, epoch](QJsonObject record, const QString &error) {
        if (epoch != m_session) return;
        if (error.isEmpty()) m_staleRuns.remove(id);
        else m_staleRuns.insert(id);
        if (record.isEmpty() && !error.isEmpty()) record = run(id);
        if (!record.isEmpty()) {
            // The broker redacts settled actions. Keep details already reviewed in this desktop session.
            const auto previous = run(id)["decisions"].toArray();
            auto decisions = record["decisions"].toArray();
            for (int index = 0; index < decisions.size(); ++index) {
                auto decision = decisions.at(index).toObject();
                if (decision["status"] == "waiting" || decision["status"] == "unavailable") continue;
                const auto old = findById(previous, decision["id"].toString());
                for (const auto *field : {"executable", "args", "cwd", "timeout", "target", "pattern", "files", "sample",
                                          "bytes", "overwrite", "preview", "replaces", "renamed_from", "dataset",
                                          "rows", "base_model", "epochs", "rank", "learning_rate", "name", "content",
                                          "existingBytes", "append", "newlineFirst", "removedLines", "totalLines",
                                          "removed"})
                    if (old.contains(field)) decision[field] = old[field];
                // A settled write no longer says whether it created or replaced the file.
                if (old.contains("bytes")) decision["type"] = old["type"];
                if (decision["appended"].toBool()) showAsAppend(decision);
                decisions.replace(index, decision);
            }
            if (!decisions.isEmpty()) record["decisions"] = decisions;
            const auto message = m_actionErrors.value(id, error);
            if (message.isEmpty()) record.remove("actionError");
            else record["actionError"] = message;
        }
        if (!record.isEmpty()) rememberRun(record);
        if (!active(record) && unsettled(record)) m_unsettledRuns.insert(id);
        else m_unsettledRuns.remove(id);
        const auto waiters = m_refreshingRuns.take(id);
        for (const auto &waiter : waiters) waiter(record, error);
        if (m_dirtyRuns.remove(id)) loadRun(id);
        if (active(run(id))) connectRun(id);
        else m_cursors.remove(id);
    };
    request("GET", runPath(id), {}, [this, id, finish](int status, const QJsonDocument &doc) {
        if (status != 200) { finish({}, errorText(status, doc)); return; }
        const auto raw = doc.object();
        const auto nodes = raw["snapshot"].toObject()["blueprint"].toObject()["nodes"].toArray();
        for (const auto &value : nodes) {
            // Tool, Files and Train steps ask for approvals; a Workflow step's children can too.
            static const QStringList asking{"tool", "files", "training", "workflow"};
            if (!asking.contains(value.toObject()["kind"].toString()) || raw["mode"] != "local") continue;
            request("GET", runPath(id) + "/approvals", {}, [this, raw, finish](int status, const QJsonDocument &doc) {
                if (status != 200) {
                    finish({}, errorText(status, doc));
                    return;
                }
                finish(displayRun(raw, doc.array(), m_fixtures["adapters"].toArray()), {});
            });
            return;
        }
        finish(displayRun(raw, {}, m_fixtures["adapters"].toArray()), {});
    });
}

void BlueprintPreview::connectRun(const QString &id) {
    // Leave network slots available for decisions and for ordinary chat.
    if (!connected() || m_streams.contains(id) || m_streams.size() >= 2) return;
    m_streams.insert(id);
    const auto epoch = m_session;
    m_backend->streamGet(runPath(id) + "/events", m_cursors.value(id),
        [self = QPointer(this), id, epoch](qint64 cursor) {
            if (!self || epoch != self->m_session || cursor <= self->m_cursors.value(id)) return;
            self->m_cursors[id] = cursor;
            self->loadRun(id);
        }, [self = QPointer(this), id, epoch](int status) {
            if (!self || epoch != self->m_session) return;
            QTimer::singleShot(status == 200 ? 0 : 1800, self, [self, id, epoch] {
                if (epoch != self->m_session) return;
                self->m_streams.remove(id);
                self->loadRun(id);
            });
        });
}

void BlueprintPreview::decideLive(const QString &id, const QString &choice, const QJsonObject &displayed) {
    const auto approval = displayed["id"].toString();
    const auto fingerprint = displayed["fingerprint"].toString();
    if (!connected() || approval.isEmpty() || fingerprint.isEmpty() || displayed["status"] != "waiting" || m_actions.contains(id))
        return;
    m_actions.insert(id);
    request("POST", runPath(id) + "/approvals/" + segment(approval) + "/decision",
        {{"decision", choice}, {"fingerprint", fingerprint}},
        [this, id](int status, const QJsonDocument &doc) {
            m_actions.remove(id);
            m_actionErrors.remove(id);
            if (status != 200) m_actionErrors.insert(id, errorText(status, doc));
            loadRun(id);
        });
}

void BlueprintPreview::cancelLive(const QString &id) {
    if (m_actions.contains(id)) return;
    m_actions.insert(id);
    request("POST", runPath(id) + "/cancel", {}, [this, id](int status, const QJsonDocument &doc) {
        m_actions.remove(id);
        m_actionErrors.remove(id);
        if (status != 200) m_actionErrors.insert(id, errorText(status, doc));
        loadRun(id);
    });
}

void BlueprintPreview::refreshOptions() {
    request("GET", "/blueprints/checkpoints", {}, [this](int status, const QJsonDocument &doc) {
        if (status != 200) return;
        if (m_fixtures.value("models").toArray() == doc.array()) return;
        m_fixtures["models"] = doc.array();
        emit optionsChanged();
    });
    request("GET", "/datasets", {}, [this](int status, const QJsonDocument &doc) {
        if (status != 200) return;
        if (m_datasets == doc.array()) return;
        m_datasets = doc.array();
        emit optionsChanged();
    });
    request("GET", "/rag/documents", {}, [this](int status, const QJsonDocument &doc) {
        if (status != 200 || !doc.isArray()) return;
        if (m_documentsKnown && m_documents == doc.array()) return;
        m_documentsKnown = true;
        m_documents = doc.array();
        emit optionsChanged();
    });
    request("GET", "/adapters", {}, [this](int status, const QJsonDocument &doc) {
        if (status != 200) return;
        QJsonArray ready;
        for (const auto &value : doc.array()) {
            const auto adapter = value.toObject();
            const bool gguf = adapter["meta"].toObject()["format"] == "gguf";   // those work in Chat only
            if (adapter["status"] == "ready" && !gguf)
                ready.append(QJsonObject{{"id", adapter["id"]}, {"name", adapter["name"]},
                                         {"base_model", adapter["base_model"]}});
        }
        if (m_fixtures["adapters"].toArray() == ready) return;
        m_fixtures["adapters"] = ready;
        emit optionsChanged();
    });
}

QNetworkReply *BlueprintPreview::addDocument(
    const QString &path, std::function<void(int status, const QJsonObject &document, const QString &error)> done) {
    if (!connected()) { done(0, {}, "The local service is not connected."); return nullptr; }
    return m_backend->post("/rag/documents", {{"path", path}, {"reuse_existing", true}},
        [self = QPointer(this), done = std::move(done)](int status, const QJsonDocument &doc) {
            if (!self) return;
            const bool added = status == 200 || status == 201;
            if (added) self->refreshOptions();
            done(status, added ? doc.object() : QJsonObject{}, added ? QString{} : errorText(status, doc));
        });
}

void BlueprintPreview::knowledgeActivity(Result done) { api("GET", "/rag/activity", {}, std::move(done)); }

void BlueprintPreview::checkpoint(const QString &model, Result done) {
    request("GET", "/blueprints/checkpoints/" + segment(model), {}, [done](int status, const QJsonDocument &doc) {
        done(doc.object(), status == 200 ? QString{} : errorText(status, doc));
    });
}

void BlueprintPreview::disableItem(QComboBox *combo, int index) {
    if (auto *model = qobject_cast<QStandardItemModel *>(combo->model())) {
        if (auto *item = model->item(index)) item->setEnabled(false);
    }
}

QString BlueprintPreview::modelLabel(const QString &reference) {
    // Mirrors the backend's label: a Hugging Face cache snapshot, GGUF file, or repo ID.
    static const QRegularExpression cached(R"(models--[^/\\]*?--([^/\\]+)[/\\]snapshots)");
    if (const auto match = cached.match(reference); match.hasMatch()) return match.captured(1);
    const auto name = reference.section(QRegularExpression(R"([/\\])"), -1);
    return name.endsWith(".gguf", Qt::CaseInsensitive) ? name.chopped(5) : name.isEmpty() ? reference : name;
}

void BlueprintPreview::toolCapability(Result done) {
    request("GET", "/inference/tool-runs/capabilities", {}, [done](int status, const QJsonDocument &doc) {
        const auto result = doc.object();
        done(result, status != 200 || !result["available"].toBool() ? errorText(status, doc) : QString{});
    });
}

void BlueprintPreview::train(const QJsonObject &graph, const QString &node, const QJsonArray &examples,
    const QJsonObject &settings, Result done) {
    request("POST", blueprintPath(graph["id"].toString()) + "/nodes/" + segment(node) + "/training",
        {{"revision", graph["revision"]}, {"examples", examples}, {"settings", settings}},
        [done](int status, const QJsonDocument &doc) {
            done(doc.object(), status == 202 ? QString{} : errorText(status, doc));
        });
}

void BlueprintPreview::jobs(const QString &blueprint, const QString &node, Result done) {
    request("GET", "/training/jobs", {}, [blueprint, node, done](int status, const QJsonDocument &doc) {
        QJsonArray options;
        for (const auto &value : doc.array()) {
            const auto job = value.toObject();
            const auto origin = job["config"].toObject()["blueprint_node"].toObject();
            if (origin["blueprint_id"] == blueprint && origin["node_id"] == node)
                options.append(job);
        }
        done(QJsonObject{{"jobs", options}}, status == 200 ? QString{} : errorText(status, doc));
    });
}

void BlueprintPreview::bindTraining(const QJsonObject &graph, const QString &node, const QString &job, Result done) {
    request("PUT", blueprintPath(graph["id"].toString()) + "/nodes/" + segment(node) + "/adapter",
        {{"revision", graph["revision"]}, {"training_job_id", job}},
        [this, graph, done](int status, const QJsonDocument &doc) {
            if (status != 200) { done({}, errorText(status, doc)); return; }
            reviseLocal(doc.object(), graph, done);
        });
}

// ---- Projects ----

QString BlueprintPreview::projectSlug(const QString &name) {
    static const QRegularExpression outside("[^a-z0-9]+");
    auto slug = name.toLower().replace(outside, "-");
    while (slug.startsWith('-')) slug.remove(0, 1);
    while (slug.endsWith('-')) slug.chop(1);
    slug = slug.left(60);
    while (slug.endsWith('-')) slug.chop(1);
    return slug.isEmpty() ? QString("project") : slug;
}

namespace {

QString projectPath(const QString &id) { return "/blueprints/projects/" + segment(id); }

}  // namespace

void BlueprintPreview::seedFixtureProjects() {
    const auto home = QDir::homePath();
    const auto stamp = [](qint64 hoursAgo) {
        return QDateTime::currentDateTimeUtc().addSecs(-hoursAgo * 3600).toString(Qt::ISODate);
    };
    m_projects = QJsonArray{
        QJsonObject{{"id", "fixture-workflows"}, {"name", "My workflows"}, {"description", ""}, {"tint", "orange"},
                    {"folder", home + "/.magnite/tool-workspace"}, {"folder_exists", true}, {"builtin", "workflows"},
                    {"updated_at", stamp(2)}},
        QJsonObject{{"id", "fixture-examples"}, {"name", "Examples"}, {"description", "The bundled examples A, B and C."},
                    {"tint", "slate"}, {"folder", home + "/.magnite/tool-workspace/examples"}, {"folder_exists", true},
                    {"builtin", "examples"}, {"updated_at", stamp(72)}},
        QJsonObject{{"id", "fixture-invoices"}, {"name", "Invoice sorter"},
                    {"description", "Sorts supplier invoices into folders and flags the ones that need a second look."},
                    {"tint", "purple"}, {"folder", home + "/Magnite/projects/invoice-sorter"}, {"folder_exists", true},
                    {"builtin", QJsonValue()}, {"updated_at", stamp(5)}},
        QJsonObject{{"id", "fixture-reports"}, {"name", "Quarterly reports"}, {"description", ""}, {"tint", "blue"},
                    {"folder", home + "/Documents/Reports/quarterly"}, {"folder_exists", false},
                    {"builtin", QJsonValue()}, {"updated_at", stamp(24 * 40)}},
    };
}

QJsonArray BlueprintPreview::projects() const {
    if (live()) return m_projects;
    // Offline projects count the workflows and runs this preview really holds.
    QHash<QString, int> counts;
    QHash<QString, QJsonObject> newest;
    const auto created = [](const QJsonObject &run) { return run["created"].toInteger(); };
    for (const auto &value : m_saved) {
        const auto id = projectOf(value.toObject());
        ++counts[id];
        for (const auto &run : runs(value.toObject()["id"].toString()))
            if (created(run.toObject()) > created(newest.value(id))) newest[id] = run.toObject();
    }
    auto result = m_projects;
    for (int i = 0; i < result.size(); ++i) {
        auto entry = result.at(i).toObject();
        const auto id = entry["id"].toString();
        entry["workflow_count"] = counts.value(id);
        entry["last_run"] = QJsonValue();
        if (const auto run = newest.value(id); !run.isEmpty())
            entry["last_run"] = QJsonObject{{"id", run["id"]}, {"name", run["name"]}, {"status", run["status"]},
                {"created_at", QDateTime::fromMSecsSinceEpoch(created(run)).toUTC().toString(Qt::ISODate)}};
        result.replace(i, entry);
    }
    return result;
}

QJsonObject BlueprintPreview::project(const QString &id) const { return findById(projects(), id); }

QString BlueprintPreview::projectOf(const QJsonObject &entry) const {
    const auto id = entry["project_id"].toString();
    if (!id.isEmpty() && !findById(m_projects, id).isEmpty()) return id;
    for (const auto &value : m_projects)
        if (value.toObject()["builtin"] == "workflows") return value.toObject()["id"].toString();
    return id;
}

void BlueprintPreview::setCurrentProject(const QString &id) {
    if (m_currentProject == id) return;
    m_currentProject = id;
    emit projectsChanged();
}

void BlueprintPreview::refreshProjects() {
    if (!live()) { emit projectsChanged(); return; }
    request("GET", "/blueprints/projects", {}, [this, generation = ++m_projectsRequest](int status, const QJsonDocument &doc) {
        if (generation != m_projectsRequest) return;
        // A lost connection has its own message (serviceError); this one is a refusal.
        m_projectsError = status == 200 || status == 0 ? QString() : "The projects could not be listed: " + errorText(status, doc);
        if (status == 200) m_projects = doc.array();
        emit projectsChanged();
    });
}

void BlueprintPreview::projectCall(const QString &method, const QString &path, const QJsonObject &body, Result done) {
    api(method, path, body, [this, done](const QJsonObject &reply, const QString &error) {
        if (error.isEmpty()) {
            // The reply is the project: list it now, so it can be opened before the reload lands.
            const auto id = reply["id"].toString();
            int at = 0;
            while (at < m_projects.size() && m_projects.at(at).toObject()["id"] != id) ++at;
            if (!id.isEmpty() && at < m_projects.size()) m_projects.replace(at, reply);
            else if (!id.isEmpty()) m_projects.append(reply);
            // Its workflows too, so one opened now is known to be in this project.
            for (const auto &value : reply["workflows"].toArray()) {
                auto workflow = value.toObject();
                workflow["project_id"] = id;
                if (findById(m_published, workflow["id"].toString()).isEmpty()) upsert(m_published, workflow);
            }
            refreshProjects();
            refreshSaved();
        }
        done(reply, error);
    });
}

void BlueprintPreview::createProject(const QJsonObject &body, Result done) {
    if (live()) { projectCall("POST", "/blueprints/projects", body, done); return; }
    const auto name = body["name"].toString().trimmed();
    if (name.isEmpty()) { done({}, "Enter a name for the project."); return; }
    for (const auto &value : m_projects)
        if (value.toObject()["name"].toString().compare(name, Qt::CaseInsensitive) == 0) {
            done({}, "A project with that name exists");
            return;
        }
    const auto stamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const auto folder = body["folder"].toString();
    QJsonObject created{{"id", "fixture-" + id()}, {"name", name}, {"description", body["description"].toString()},
        {"tint", body["tint"].toString("orange")},
        {"folder", folder.isEmpty() ? QDir::homePath() + "/Magnite/projects/" + projectSlug(name) : folder},
        {"folder_exists", true}, {"builtin", QJsonValue()}, {"updated_at", stamp}, {"workflows", QJsonArray{}}};
    m_projects.append(created);
    emit projectsChanged();
    done(created, {});
}

void BlueprintPreview::updateProject(const QString &id, const QJsonObject &patch, Result done) {
    if (live()) { projectCall("PUT", projectPath(id), patch, done); return; }
    for (int i = 0; i < m_projects.size(); ++i) {
        auto entry = m_projects.at(i).toObject();
        if (entry["id"] != id) continue;
        for (const auto &value : std::as_const(m_projects))
            if (value.toObject()["id"] != id
                && value.toObject()["name"].toString().compare(patch["name"].toString(), Qt::CaseInsensitive) == 0) {
                done({}, "A project with that name exists");
                return;
            }
        for (auto it = patch.begin(); it != patch.end(); ++it) entry[it.key()] = it.value();
        if (patch.contains("folder")) entry["folder_exists"] = true;
        m_projects.replace(i, entry);
        emit projectsChanged();
        done(entry, {});
        return;
    }
    done({}, "That project no longer exists.");
}

void BlueprintPreview::deleteProject(const QString &id, Result done) {
    if (live()) {
        api("DELETE", projectPath(id), {}, [this, id, done](const QJsonObject &reply, const QString &error) {
            if (error.isEmpty() && m_currentProject == id) m_currentProject.clear();
            if (error.isEmpty()) { refreshProjects(); refreshSaved(); }
            done(reply, error);
        });
        return;
    }
    for (int i = 0; i < m_projects.size(); ++i) {
        if (m_projects.at(i).toObject()["id"] != id) continue;
        if (!m_projects.at(i).toObject()["builtin"].isNull()) { done({}, "Built-in projects cannot be deleted"); return; }
        m_projects.removeAt(i);
        if (m_currentProject == id) m_currentProject.clear();
        emit projectsChanged();
        done({}, {});
        return;
    }
    done({}, "That project no longer exists.");
}

void BlueprintPreview::openProjectFolder(const QString &folder, Result done) {
    if (live()) { projectCall("POST", "/blueprints/projects/open", {{"folder", folder}}, done); return; }
    for (int i = 0; i < m_projects.size(); ++i) {
        auto entry = m_projects.at(i).toObject();
        if (QDir::cleanPath(entry["folder"].toString()) != QDir::cleanPath(folder)) continue;
        entry["folder_exists"] = true;
        m_projects.replace(i, entry);
        emit projectsChanged();
        done(entry, {});
        return;
    }
    createProject({{"name", QFileInfo(QDir::cleanPath(folder)).fileName()}, {"folder", folder}}, done);
}

void BlueprintPreview::loadProject(const QString &id, Result done) {
    if (live()) { api("GET", projectPath(id), {}, done); return; }
    auto entry = project(id);
    if (entry.isEmpty()) { done({}, "That project no longer exists."); return; }
    QJsonArray workflows;
    for (const auto &value : saved())
        if (projectOf(value.toObject()) == id) workflows.append(value);
    entry["workflows"] = workflows;
    done(entry, {});
}

void BlueprintPreview::moveToProject(const QString &blueprintId, const QString &projectId, Result done) {
    // A draft the service has never saved is only here, so it moves here; its first save takes the project along.
    if (live() && (blueprint(blueprintId)["revision"].toInt() || !findById(m_published, blueprintId).isEmpty())) {
        request("PUT", blueprintPath(blueprintId) + "/project", {{"project_id", projectId}},
            [this, blueprintId, projectId, done](int status, const QJsonDocument &doc) {
            if (status != 200) { done({}, status == 0 ? QString("The local service is not connected.") : errorText(status, doc)); return; }
            auto entry = findById(m_published, blueprintId);
            if (!entry.isEmpty()) { entry["project_id"] = projectId; upsert(m_published, entry); }
            auto draft = blueprint(blueprintId);
            if (!draft.isEmpty()) { draft["project_id"] = projectId; saveBlueprint(draft); }
            emit savedChanged();
            refreshProjects();
            done(doc.object(), {});
        });
        return;
    }
    auto draft = blueprint(blueprintId);
    if (draft.isEmpty() || project(projectId).isEmpty()) { done({}, "That blueprint or project no longer exists."); return; }
    draft["project_id"] = projectId;
    saveBlueprint(draft);
    emit savedChanged();
    emit projectsChanged();
    done(draft, {});
}

void BlueprintPreview::exportProject(const QString &id, const QString &zipPath, Result done) {
    if (!connected()) { done({}, "Exporting a project needs the local service."); return; }
    m_backend->download(projectPath(id) + "/export", zipPath, [done, zipPath](const QString &error) {
        done(error.isEmpty() ? QJsonObject{{"path", zipPath}} : QJsonObject{},
             error.isEmpty() ? QString{} : "The project could not be exported: " + error);
    });
}

void BlueprintPreview::importProject(const QString &zipPath, Result done) {
    if (!live()) { done({}, "Importing a project needs the local service."); return; }
    projectCall("POST", "/blueprints/projects/import", {{"path", zipPath}}, done);
}

void BlueprintPreview::templates(Result done) {
    if (live()) { api("GET", "/blueprints/projects/templates", {}, done); return; }
    done({{"items", QJsonArray{QJsonObject{{"id", "ask"}, {"name", "Ask my documents"}, {"workflows", 1},
                                           {"needs", QJsonArray{"documents", "model_id"}}},
                               QJsonObject{{"id", "a"}, {"name", "Summarize one file"}, {"workflows", 1}},
                               QJsonObject{{"id", "b"}, {"name", "Literature table"}, {"workflows", 2}},
                               QJsonObject{{"id", "c"}, {"name", "Support inbox triage"}, {"workflows", 6}}}}}, {});
}
