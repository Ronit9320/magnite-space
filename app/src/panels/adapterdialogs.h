#pragma once

#include <QJsonArray>
#include <QString>

#include <functional>

class BackendClient;
class QWidget;

// What to ask before an adapter can be used or downloaded: which model, or which of a repository's files.
namespace AdapterDialogs {

// The model Chat is using now.
struct Loaded {
    QString id;          // its Library id; empty when nothing is loaded
    QString repo;        // its repository
    bool gguf = false;   // running as a GGUF model
};

// Asks which model to use an adapter with, then calls `use` with its Library id, or "original" for the model a
// standard adapter was trained on. Nothing is asked when only the original can run. Cancelling calls neither.
// `find` gets the adapter's base model when no model in the Library fits and the user wants to look for one.
// With a `loaded` model the adapter was made for, that one is used without asking; one it only fits is chosen first.
void chooseModel(QWidget *parent, BackendClient *client, const QString &adapterId,
                 std::function<void(const QString &modelId)> use, std::function<void(const QString &repo)> find,
                 const Loaded &loaded = {});

// Which GGUF adapter file of a repository to download, or to open when it is already here. Empty when cancelled.
// `files` are the {path, size_bytes, downloaded} entries of GET /adapters/hub.
QString chooseFile(QWidget *parent, const QString &repo, const QJsonArray &files);

}  // namespace AdapterDialogs
