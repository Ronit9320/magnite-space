#pragma once
// Labels for items the device scan linked into a library: "Linked · ~/Downloads" while the file is
// there, "Missing · ~/Downloads" once it is gone. Shared by the models, adapters and datasets views.
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>
#include <QUrl>

namespace Linked {

// Home shortened to "~", separators shown the platform's way.
inline QString shortPath(const QString &path, const QString &home = QDir::homePath()) {
    QString shown = QDir::cleanPath(path);
    const QString root = QDir::cleanPath(home);
    if (!root.isEmpty() && (shown == root || shown.startsWith(root + "/")))
        shown = "~" + shown.mid(root.size());
    return QDir::toNativeSeparators(shown);
}

// The original path of a linked dataset (`source` is "linked:<path>[?split=…&mapping=…]"), or "".
inline QString datasetPath(const QJsonObject &record) {
    const QString source = record.value("source").toString();
    if (!source.startsWith("linked:")) return {};
    QString rest = source.mid(7);
    const int query = rest.lastIndexOf('?');
    if (query > 0 && (rest.mid(query + 1).startsWith("split=") || rest.mid(query + 1).startsWith("mapping=")))
        rest = rest.left(query);
    return rest;
}

inline bool isLinked(const QJsonObject &record) {
    return record.value("meta").toObject().value("linked").toBool() || !datasetPath(record).isEmpty();
}

// The folder a linked item lives in: a file's folder, or the folder itself for model/adapter
// folders and Hugging Face dataset splits.
inline QString folderOf(const QJsonObject &record) {
    QString path = datasetPath(record);
    const bool dataset = !path.isEmpty();
    if (!dataset) path = record.value("path").toString();
    if (path.isEmpty()) return {};
    // Folder names may contain dots (Qwen2.5-1.5B), so only known file kinds count as files.
    const bool file = dataset ? record.value("format").toString() != "arrow"
                              : path.endsWith(".gguf", Qt::CaseInsensitive);
    return file ? QFileInfo(path).path() : path;
}

inline QString label(const QJsonObject &record, const QString &home = QDir::homePath()) {
    if (!isLinked(record)) return {};
    return QString(record.value("missing").toBool() ? "Missing · " : "Linked · ") + shortPath(folderOf(record), home);
}

}  // namespace Linked
