#pragma once

#include <QJsonArray>
#include <QString>

#include <functional>

class BackendClient;
class QWidget;

// What to ask before a GGUF adapter can be used or downloaded: which model, or which of a repository's files.
namespace AdapterDialogs {

// Asks which GGUF model to use an adapter with, then calls `use` with its Library id. A standard adapter runs on
// the model it was trained on, so nothing is asked and `use` gets an empty id. Cancelling calls neither.
// `find` gets the adapter's base model when no model in the Library fits and the user wants to look for one.
void chooseModel(QWidget *parent, BackendClient *client, const QString &adapterId,
                 std::function<void(const QString &modelId)> use, std::function<void(const QString &repo)> find);

// Which GGUF adapter file of a repository to download, or to open when it is already here. Empty when cancelled.
// `files` are the {path, size_bytes, downloaded} entries of GET /adapters/hub.
QString chooseFile(QWidget *parent, const QString &repo, const QJsonArray &files);

}  // namespace AdapterDialogs
