#pragma once

#include <QHash>
#include <algorithm>
#include <QJsonArray>
#include <QStringList>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QVector>

// Names for local models in pickers: readable, unique, one entry per file on disk.
namespace ModelLabels {

struct Entry {
    QString label;
    QJsonObject model;
};

inline QString displayName(const QJsonObject &model) {
    const QString name = model.value("name").toString().trimmed();
    if (!name.isEmpty()) return name;
    // "huggingface:Qwen--Qwen3-0.6B" -> "Qwen3-0.6B"
    return model.value("id").toString().section(':', -1).section(QStringLiteral("--"), -1).section('/', -1);
}

// A readable name for a model reference that is not in a list: a registry id
// ("huggingface:Qwen--Qwen3-0.6B"), a Hub cache path (".../models--org--repo/snapshots/<hash>")
// or a file path ("/models/smol.Q4_K_M.gguf").
inline QString nameFromRef(const QString &ref) {
    const QStringList parts = ref.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts);
    for (const auto &part : parts)
        if (part.startsWith(QStringLiteral("models--"))) return part.section(QStringLiteral("--"), -1);
    if (parts.size() > 1) {
        QString file = parts.last();
        if (file.endsWith(QStringLiteral(".gguf"), Qt::CaseInsensitive)) file.chop(5);
        return file;
    }
    return ref.section(':', -1).section(QStringLiteral("--"), -1);
}

// Who the entry comes from: the Hub publisher, or where a non-Hub model lives.
inline QString origin(const QJsonObject &model) {
    const QString source = model.value("source").toString();
    if (source == "huggingface") {
        const QString ref = model.value("ref").toString();
        if (ref.contains('/')) return ref.section('/', 0, 0);
    }
    if (source == "local") return QStringLiteral("local file");
    if (source == "ollama") return QStringLiteral("Ollama");
    return source;
}

// One entry per model file (a GGUF registered both from the Hub cache and as an
// imported file is listed once, first registration wins). Repeated names get
// their publisher ("Smol-GGUF · bartowski"); entries keep their backend order.
inline QVector<Entry> entries(const QJsonArray &models) {
    QVector<QJsonObject> unique;
    QStringList seenIds, seenPaths;
    for (const auto &value : models) {
        const auto model = value.toObject();
        const QString id = model.value("id").toString(), path = model.value("path").toString();
        const bool samePath = std::any_of(seenPaths.cbegin(), seenPaths.cend(), [&path](const QString &seen) {
            return !path.isEmpty() && (seen == path || path.startsWith(seen + '/') || seen.startsWith(path + '/'));
        });
        if (id.isEmpty() || seenIds.contains(id) || samePath) continue;
        seenIds << id;
        if (!path.isEmpty()) seenPaths << path;
        unique << model;
    }
    QHash<QString, int> names, withOrigin;
    for (const auto &model : unique) {
        ++names[displayName(model)];
        ++withOrigin[displayName(model) + QStringLiteral(" · ") + origin(model)];
    }
    QVector<Entry> result;
    for (const auto &model : unique) {
        QString label = displayName(model);
        if (names.value(label) > 1) {
            label += QStringLiteral(" · ") + origin(model);
            if (withOrigin.value(label) > 1) label += QStringLiteral(" · ") + model.value("id").toString().section(':', 0, 0);
        }
        result.append({label, model});
    }
    return result;
}

}  // namespace ModelLabels
