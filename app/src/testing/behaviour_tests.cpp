#include "testing/behaviour_tests.h"

#include "backend_client.h"
#include "modellabels.h"
#include "panels/trainingpanel.h"
#include "panels/chatpanel.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardItemModel>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <functional>

namespace {
int failures = 0;

void check(bool pass, const QString &message) {
    if (!pass) {
        ++failures;
        fprintf(stderr, "[behaviour] FAIL: %s\n", qPrintable(message));
    }
}

void pump(int milliseconds = 60) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()> &predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 3000) pump(20);
    return predicate();
}

// Answers GET/POST by path with canned JSON; unknown paths get 404.
class RouteFixture : public QTcpServer {
public:
    QHash<QString, QByteArray> routes;
    QStringList requests;

    RouteFixture() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto *socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    const auto buffer = socket->property("buffer").toByteArray() + socket->readAll();
                    socket->setProperty("buffer", buffer);
                    const int headerEnd = buffer.indexOf("\r\n\r\n");
                    if (headerEnd < 0 || socket->property("responded").toBool()) return;
                    const auto firstLine = buffer.left(buffer.indexOf("\r\n"));
                    const QString path = QUrl("http://fixture" + QString::fromUtf8(firstLine.split(' ').value(1))).path();
                    requests << QString::fromUtf8(firstLine.split(' ').value(0)) + ' ' + path;
                    socket->setProperty("responded", true);
                    const bool known = routes.contains(path);
                    const QByteArray body = known ? routes.value(path) : QByteArray("{}");
                    socket->write("HTTP/1.1 " + QByteArray(known ? "200" : "404") +
                                  " Fixture\r\nContent-Type: application/json\r\nContent-Length: " +
                                  QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

QByteArray json(const QJsonValue &value) {
    return value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
                           : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
}

QJsonObject model(const QString &id, const QString &name, const QString &source, const QString &ref,
                  const QString &path, bool trainable = true, const QString &reason = {}) {
    return {{"id", id}, {"name", name}, {"source", source}, {"ref", ref}, {"path", path},
            {"trainable", trainable}, {"trainable_reason", reason}};
}

void modelLabelChecks() {
    const QJsonArray models{
        model("huggingface:a--Smol-GGUF", "Smol-GGUF", "huggingface", "a/Smol-GGUF", "/c/a"),
        model("huggingface:b--Smol-GGUF", "Smol-GGUF", "huggingface", "b/Smol-GGUF", "/c/b"),
        model("huggingface:Qwen--Qwen3-0.6B", "Qwen3-0.6B", "huggingface", "Qwen/Qwen3-0.6B", "/c/q"),
        model("local:abc", "Smol-GGUF", "local", "Smol.gguf", "/c/b"),   // same file as b: a duplicate
    };
    const auto entries = ModelLabels::entries(models);
    QStringList labels;
    for (const auto &entry : entries) labels << entry.label;
    check(entries.size() == 3, "a model registered twice for the same file is listed once: " + labels.join(" | "));
    check(labels.contains("Smol-GGUF · a") && labels.contains("Smol-GGUF · b"),
          "two repos with the same name show their publishers: " + labels.join(" | "));
    check(labels.contains("Qwen3-0.6B"), "a unique name is shown without a suffix");
    check(ModelLabels::displayName(QJsonObject{{"id", "huggingface:Org--Some-Model"}}) == "Some-Model",
          "a model without a name falls back to its repository name");
}

void trainingModelListChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const QString gguf = "GGUF files are for chat only.";
    const QString embed = "Embedding models can't be fine-tuned.";
    fixture.routes["/models"] = json(QJsonArray{
        model("huggingface:BAAI--bge-m3", "bge-m3", "huggingface", "BAAI/bge-m3", "/c/bge", false, embed),
        model("huggingface:a--Smol-GGUF", "Smol-GGUF", "huggingface", "a/Smol-GGUF", "/c/a", false, gguf),
        model("local:abc", "Smol-GGUF", "local", "Smol.gguf", "/c/a", false, gguf),
        model("huggingface:sshleifer--tiny-gpt2", "tiny-gpt2", "huggingface", "sshleifer/tiny-gpt2", "/c/t"),
    });
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.setBackendClient(&client);
    auto *combo = training.findChild<QComboBox *>("trainingBaseModel");
    check(combo, "training has a base model picker named trainingBaseModel");
    if (!combo) return;
    check(waitFor([combo] { return combo->count() >= 3; }), "training lists the backend's models");
    auto *items = qobject_cast<QStandardItemModel *>(combo->model());
    int bge = -1, ggufRows = 0;
    for (int row = 0; row < combo->count(); ++row) {
        if (combo->itemData(row).toString() == "huggingface:BAAI--bge-m3") bge = row;
        if (combo->itemText(row).startsWith("Smol-GGUF")) ++ggufRows;
    }
    check(combo->count() == 3, QString("the same GGUF file is listed once (%1 entries)").arg(combo->count()));
    check(ggufRows == 1, "one entry for the duplicated GGUF file");
    check(combo->itemData(0).toString() == "huggingface:sshleifer--tiny-gpt2", "trainable models are listed first");
    check(bge >= 0 && items && !items->item(bge)->isEnabled(), "an embedding model cannot be picked for training");
    check(bge >= 0 && combo->itemData(bge, Qt::ToolTipRole).toString() == embed, "the disabled entry explains why");
    check(bge >= 0 && combo->itemText(bge).endsWith("not trainable"), "the entry says it is not trainable");
}
void chatPickerChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const QString snapshotB = "/cache/models--b--Smol-GGUF/snapshots/0123456789abcdef0123456789abcdef01234567";
    QJsonArray models{
        model("huggingface:a--Smol-GGUF", "Smol-GGUF", "huggingface", "a/Smol-GGUF", "/cache/models--a--Smol-GGUF/snapshots/fedcba"),
        model("huggingface:b--Smol-GGUF", "Smol-GGUF", "huggingface", "b/Smol-GGUF", snapshotB),
    };
    fixture.routes["/models"] = json(models);
    // The backend reports the loaded model as its resolved cache path, not its registry id.
    const QJsonObject loaded{{"engine", QJsonObject{{"name", "llamacpp"}, {"description", "llama.cpp"}}}, {"loaded_model", snapshotB}};
    fixture.routes["/inference/load"] = json(loaded);
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ChatPanel chat;
    chat.setBackendClient(&client);
    auto *picker = chat.findChild<QComboBox *>("conversationModelPicker");
    check(waitFor([picker] { return picker && picker->count() == 2; }), "chat lists the local models");
    if (!picker || picker->count() != 2) return;
    check(picker->itemText(0) != picker->itemText(1), "two repos with the same file name are told apart in the chat picker");
    QStringList toast;
    QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&toast](const QString &name) { toast << name; });
    chat.loadModel("huggingface:b--Smol-GGUF");
    check(waitFor([&toast] { return toast.count() == 1; }), "loading a model announces it");
    check(picker->currentText() == "Smol-GGUF · b", "after loading, the picker shows the model name, not its cache path: " + picker->currentText());
    check(!toast.isEmpty() && toast.first() == "Smol-GGUF · b",
          "the loaded toast uses the picker's name: " + toast.join(" | "));
    // A model downloaded after the chat list was read: the picker refreshes and shows its name.
    models.append(model("huggingface:c--Fresh", "Fresh", "huggingface", "c/Fresh", "/cache/models--c--Fresh/snapshots/1111"));
    fixture.routes["/models"] = json(models);
    fixture.routes["/inference/load"] = json(QJsonObject{{"engine", loaded["engine"]}, {"loaded_model", "/cache/models--c--Fresh/snapshots/1111"}});
    chat.loadModel("huggingface:c--Fresh");
    check(waitFor([&toast] { return toast.count() == 2; }), "loading a newly downloaded model announces it");
    check(waitFor([picker] { return picker->currentText() == "Fresh"; }),
          "a newly downloaded model shows its name after loading: " + picker->currentText());
    check(toast.count() == 2 && toast.last() == "Fresh", "the toast names the new model");
}
}  // namespace

int runBehaviourChecks() {
    failures = 0;
    modelLabelChecks();
    trainingModelListChecks();
    chatPickerChecks();
    fprintf(stderr, "[behaviour] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
