#include "searchitems.h"
#include "textformat.h"
#include "trainingformat.h"

#include <QHash>
#include <QJsonObject>

namespace {

QString shortModel(const QString &ref) { return ref.section('/', -1); }

QString sizeOf(double megabytes) {
    return megabytes > 0 ? formatBytes(qint64(megabytes * 1000 * 1000)) : QString();
}

QString joined(const QStringList &parts) {
    QStringList kept;
    for (const auto &part : parts) if (!part.isEmpty()) kept << part;
    return kept.join(QStringLiteral(" · "));
}

}  // namespace

namespace SearchItems {

QList<SearchItem> models(const QJsonArray &records) {
    QList<SearchItem> items;
    for (const auto &value : records) {
        const auto model = value.toObject();
        const QString id = model.value("id").toString();
        if (id.isEmpty() || model.value("adapter_only").toBool()) continue;   // an adapter cannot be loaded as a model
        const QString source = model.value("source").toString();
        const QString from = source == "huggingface" ? QStringLiteral("Hugging Face")
                           : source == "ollama"      ? QStringLiteral("Ollama")
                           : source == "local"       ? QStringLiteral("Imported") : source;
        items.append({"model", id, model.value("name").toString(id),
                      joined({sizeOf(model.value("size_mb").toDouble()), from}),
                      joined({model.value("ref").toString(), model.value("architecture").toString()})});
    }
    return items;
}

QList<SearchItem> adapters(const QJsonArray &records) {
    QList<SearchItem> items;
    for (const auto &value : records) {
        const auto adapter = value.toObject();
        const QString id = adapter.value("id").toString();
        if (id.isEmpty()) continue;
        items.append({"adapter", id, adapter.value("name").toString(id),
                      joined({shortModel(adapter.value("base_model").toString()), sizeOf(adapter.value("size_mb").toDouble())}),
                      adapter.value("base_model").toString()});
    }
    return items;
}

QList<SearchItem> datasets(const QJsonArray &records) {
    QList<SearchItem> items;
    for (const auto &value : records) {
        const auto dataset = value.toObject();
        const QString id = dataset.value("id").toString();
        if (id.isEmpty()) continue;
        const int rows = dataset.value("rows").toInt();
        items.append({"dataset", id, dataset.value("name").toString(id),
                      rows > 0 ? countOf(rows, "row") : QString(), dataset.value("source").toString()});
    }
    return items;
}

QList<SearchItem> knowledge(const QJsonArray &records) {
    QList<SearchItem> items;
    for (const auto &value : records) {
        const auto document = value.toObject();
        const QString id = document.value("id").toString();
        if (id.isEmpty()) continue;
        const int chunks = document.value("chunks").toInt();
        items.append({"knowledge", id, document.value("name").toString(id),
                      joined({document.value("kind").toString().toUpper(), chunks > 0 ? countOf(chunks, "passage") : QString()}),
                      document.value("path").toString()});
    }
    return items;
}

QList<SearchItem> runs(const QJsonArray &jobs) {
    QList<SearchItem> items;
    for (const auto &value : jobs) {
        const auto job = value.toObject();
        const QString id = job.value("id").toString();
        if (id.isEmpty()) continue;
        const QString status = job.value("status").toString();
        QString state;
        if (status == "running") {
            state = QString("Training %1%").arg(TrainingFormat::progressPercent(job.value("current_step").toInt(),
                    job.value("total_steps").toInt(), job.value("progress").toDouble(), status));
        } else if (status == "queued") state = QStringLiteral("Waiting");
        else if (status == "done") state = QStringLiteral("Finished");
        else if (status == "error") state = QStringLiteral("Failed");
        else if (status == "cancelled") state = QStringLiteral("Stopped");
        items.append({"run", id, job.value("name").toString(id),
                      joined({state, shortModel(job.value("base_model").toString())}),
                      job.value("base_model").toString()});
    }
    return items;
}

QList<SearchItem> blueprints(const QJsonArray &revisions, const QJsonArray &projects) {
    QList<SearchItem> items;
    QHash<QString, QString> names;
    QString home;   // My workflows, which holds every workflow without a project
    for (const auto &value : projects) {
        const auto project = value.toObject();
        const QString id = project.value("id").toString();
        if (id.isEmpty()) continue;
        const QString name = project.value("name").toString(id);
        names.insert(id, name);
        if (project.value("builtin").toString() == "workflows") home = name;
        items.append({"blueprint", "project:" + id, name,
                      joined({"Project", countOf(project.value("workflow_count").toInt(), "workflow")}),
                      project.value("description").toString()});
    }
    for (const auto &value : revisions) {
        const auto revision = value.toObject();
        const auto blueprint = revision.value("blueprint").toObject();
        const QString id = revision.value("id").toString();
        if (id.isEmpty()) continue;
        const QString project = names.value(revision.value("project_id").toString(), home);
        QStringList nodes;
        for (const auto &node : blueprint.value("nodes").toArray()) {
            const QString name = node.toObject().value("name").toString();
            if (!name.isEmpty()) nodes << name;
        }
        items.append({"blueprint", id, blueprint.value("name").toString(revision.value("name").toString(id)),
                      project.isEmpty() ? QString() : "Workflow in " + project, nodes.join('\n')});
    }
    return items;
}

QList<SearchItem> commands() {
    return {
        {"command", "new-chat", "New chat", "Ctrl N", {}},
        {"command", "new-run", "New training run", {}, "train fine-tune lora"},
        {"command", "load-model", "Load model…", {}, "choose pick"},
        {"command", "unload-model", "Unload model", {}, "free memory vram"},
        {"command", "find-model", "Find a model", {}, "discover hugging face download"},
        {"command", "import-model", "Import model…", {}, "gguf file folder"},
        {"command", "open-settings", "Open settings", "Ctrl ,", "preferences"},
        {"command", "toggle-theme", "Toggle theme", {}, "dark light appearance"},
        {"command", "open-help", "Open help", "F1", "docs documentation"},
        {"command", "run-workflow", "Run workflow…", "Blueprints", "blueprint saved run conversation"},
    };
}

QString adapterCommandId(const QString &adapterId) { return QStringLiteral("activate-adapter:") + adapterId; }

QList<SearchItem> adapterCommands(const QJsonArray &records) {
    QList<SearchItem> items;
    for (const auto &value : records) {
        const auto adapter = value.toObject();
        const QString id = adapter.value("id").toString();
        if (id.isEmpty()) continue;
        items.append({"command", adapterCommandId(id), "Activate adapter " + adapter.value("name").toString(id),
                      shortModel(adapter.value("base_model").toString()), "load use adapter lora"});
    }
    return items;
}

QString snippet(const QString &body, const QString &needle, int width) {
    const int at = body.indexOf(needle, 0, Qt::CaseInsensitive);
    if (at < 0) return {};
    const int side = qMax(0, (width - int(needle.size())) / 2);
    const int from = qMax(0, at - side);
    const int to = qMin(int(body.size()), at + int(needle.size()) + side);
    QString text = body.mid(from, to - from).simplified();
    if (from > 0) text.prepend(QChar(0x2026));
    if (to < body.size()) text.append(QChar(0x2026));
    return QChar(0x201C) + text + QChar(0x201D);
}

}  // namespace SearchItems
