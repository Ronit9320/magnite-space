#include "widgets/modelpicker.h"
#include "widgets/systemdialog.h"
#include "testing/behaviour_tests.h"
#include "testing/textfit.h"
#include "theme.h"

#include "backend_client.h"
#include "download_manager.h"
#include "modellabels.h"
#include "trainingformat.h"
#include "textformat.h"
#include "modelfacts.h"
#include "panels/adapterstab.h"
#include "panels/downloadspanel.h"
#include "panels/librarypanel.h"
#include "panels/modelcard.h"
#include "panels/modelspanel.h"
#include "searchitems.h"
#include "panels/modelhubpanel.h"
#include "panels/hubfilterdialog.h"
#include "panels/trainingpanel.h"
#include "panels/blueprintautomation.h"
#include "panels/blueprintpreview.h"
#include "panels/chatpanel.h"
#include "panels/datasetimportdialog.h"
#include "panels/datasethubview.h"
#include "dataset_downloads.h"
#include "widgets/docscontentview.h"
#include <QImage>
#include <QTemporaryDir>
#include <QToolTip>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QPointer>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTextBrowser>
#include <QScrollBar>
#include <QScrollArea>
#include <QFile>
#include <QDir>

#include <QComboBox>
#include <QAbstractItemView>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QAbstractButton>
#include <QUrlQuery>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QTabBar>
#include <QDateTime>
#include <QRegularExpression>
#include <QDialog>
#include <QSettings>
#include <QLineEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QTableWidget>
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
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <functional>
#include <memory>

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
    QHash<QString, int> delays;   // milliseconds before answering a path, to fix response order
    QStringList requests;
    QStringList targets;   // path and query of each request
    QHash<QString, QByteArray> bodies;   // the last request body sent to each path
    QHash<QString, int> codes;           // status per path when not 200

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
                    static const QRegularExpression lengthHeader("\r\ncontent-length:\\s*(\\d+)", QRegularExpression::CaseInsensitiveOption);
                    const int length = lengthHeader.match(QString::fromLatin1(buffer.left(headerEnd))).captured(1).toInt();
                    if (buffer.size() < headerEnd + 4 + length) return;   // wait for the whole body
                    const auto firstLine = buffer.left(buffer.indexOf("\r\n"));
                    const QString path = QUrl("http://fixture" + QString::fromUtf8(firstLine.split(' ').value(1))).path();
                    bodies[path] = buffer.mid(headerEnd + 4, length);
                    requests << QString::fromUtf8(firstLine.split(' ').value(0)) + ' ' + path;
                    targets << QString::fromUtf8(firstLine.split(' ').value(1));
                    socket->setProperty("responded", true);
                    const bool known = routes.contains(path);
                    const QByteArray body = known ? routes.value(path) : QByteArray("{}");
                    const QByteArray code = known ? QByteArray::number(codes.value(path, 200)) : QByteArray("404");
                    auto respond = [socket, code, body] {
                        socket->write("HTTP/1.1 " + code +
                                      " Fixture\r\nContent-Type: application/json\r\nContent-Length: " +
                                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    };
                    if (delays.contains(path)) QTimer::singleShot(delays.value(path), socket, respond);
                    else respond();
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

// The page's New run: the header button, or the empty state's when there are no runs yet (Task 6.1).
void clickNewRun(QWidget &training) {
    auto *header = training.findChild<QPushButton *>("trainingNewRunButton");
    auto *empty = training.findChild<QPushButton *>("trainingEmptyNewRun");
    if (header && header->isVisibleTo(&training)) header->click();
    else if (empty) empty->click();
}
// The run ids in the Training list, top to bottom (headings carry no id).
QStringList runRowIds(QListWidget *runs) {
    QStringList ids;
    for (int i = 0; runs && i < runs->count(); ++i)
        if (!runs->item(i)->data(Qt::UserRole).toString().isEmpty()) ids << runs->item(i)->data(Qt::UserRole).toString();
    return ids;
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
    auto *picker = chat.findChild<ModelPicker *>("conversationModelPicker");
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
void trainingFormatChecks() {
    using namespace TrainingFormat;
    const QJsonArray history{QJsonObject{{"step", 1}, {"loss", 2.0}}, QJsonObject{{"step", 2}, {"eval_loss", 1.0}},
                             QJsonObject{{"step", 3}, {"loss", 1.5}}};
    check(latestLoss(history) == 1.5, "latest loss is the last logged training loss, not validation loss");
    check(!latestLoss(QJsonArray{QJsonObject{{"step", 1}, {"eval_loss", 1.0}}}).has_value(), "no training loss yet is unknown");
    check(lossLabel("running") == "Training loss" && lossLabel("queued") == "Training loss", "a live run shows its training loss");
    check(lossLabel("done") == "Final loss" && lossLabel("cancelled") == "Final loss", "a finished run shows its final loss");
    check(progressPercent(1, 300, 5, "cancelled") == 0, "step 1 of 300 is 0%, whatever the backend's progress field says");
    check(progressPercent(150, 300, 0, "running") == 50, "progress follows steps");
    check(progressPercent(0, 0, 0, "queued") == 0, "a run with no planned steps shows 0%");
    check(progressPercent(300, 300, 99, "done") == 100, "a completed run is 100%");
    check(progressPercent(10, 0, 42.4, "running") == 42, "without a step plan the backend's progress is used");
    check(epochText(0.016667, 5) == "Epoch 0.0 of 5", "epochs are rounded: " + epochText(0.016667, 5));
    check(epochText(2.5, 3) == "Epoch 2.5 of 3", "a fractional epoch keeps one decimal: " + epochText(2.5, 3));
    check(epochText(1, 1) == "Epoch 1.0 of 1", "a single-epoch run: " + epochText(1, 1));
    check(epochText(std::nan(""), 1) == "1 epoch planned", "unknown epoch shows the plan in the singular: " + epochText(std::nan(""), 1));
    check(epochText(std::nan(""), 5) == "5 epochs planned", "unknown epoch shows the plan: " + epochText(std::nan(""), 5));
}

// A stopped run: one logged step out of 300, the backend's progress field says 5%,
// and its "loss" field holds a different number than the last logged step.
void trainingRunNumbersChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const QJsonObject job{{"id", "run1"}, {"name", "test2"}, {"status", "cancelled"}, {"base_model", "huggingface:org--tiny"},
                          {"dataset_id", "d1"}, {"progress", 5}, {"current_step", 1}, {"total_steps", 300}, {"loss", 2.1},
                          {"config", QJsonObject{{"epochs", 5}}}, {"created_at", "2026-12-04T10:00:00Z"},
                          {"history", QJsonArray{QJsonObject{{"step", 1}, {"loss", 2.5}, {"epoch", 0.016667}, {"elapsed_seconds", 3.0}}}}};
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{job});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.setBackendClient(&client);
    auto role = [&training](const char *name) -> QWidget * {
        for (auto *widget : training.findChildren<QWidget *>())
            if (widget->property("trainingRole").toString() == QLatin1String(name)) return widget;
        return nullptr;
    };
    auto *reading = qobject_cast<QLabel *>(role("lossReading"));
    auto *title = qobject_cast<QLabel *>(role("lossTitle"));
    auto *epoch = qobject_cast<QLabel *>(role("epoch"));
    auto *progress = qobject_cast<QProgressBar *>(role("progress"));
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    check(reading && title && epoch && progress && runs, "run readings are findable");
    if (!reading || !title || !epoch || !progress || !runs) return;
    check(waitFor([runs] { return runRowIds(runs) == QStringList{"run1"}; }), "the run is listed");
    pump(80);
    QString rowTip;
    for (int i = 0; i < runs->count(); ++i) if (runs->item(i)->data(Qt::UserRole) == "run1") rowTip = runs->item(i)->toolTip();
    check(reading->text() == "2.500", "headline shows the last logged loss: " + reading->text());
    check(title->text() == "Final loss", "a stopped run labels it Final loss: " + title->text());
    check(rowTip.contains("Final loss 2.500"), "the run's row gives the same loss in its tooltip: " + rowTip);
    check(progress->value() == 0, QString("step 1 of 300 shows 0%, not the backend's 5% (%1)").arg(progress->value()));
    check(epoch->text().contains("Epoch 0.0 of 5") && !epoch->text().contains("0.016667"), "epoch is rounded: " + epoch->text());
}
// TR12: a failed run reads "Failed" beside a red dot; runs that share a name get their start date on the line under it.
void trainingRunListChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    auto run = [](const QString &id, const QString &status, const QString &started) {
        return QJsonObject{{"id", id}, {"name", "support-tone"}, {"status", status}, {"base_model", "huggingface:org--tiny"},
                           {"dataset_id", "d1"}, {"current_step", 4}, {"total_steps", 10}, {"started_at", started}, {"created_at", started},
                           {"config", QJsonObject{{"epochs", 1}}}, {"history", QJsonArray{}}};
    };
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{run("ok1", "done", "2026-12-04T10:00:00Z"), run("bad1", "error", "2026-12-05T11:00:00Z")});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.setBackendClient(&client);
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    check(runs && waitFor([runs] { return runRowIds(runs).size() == 2; }), "both runs are listed");
    if (!runs) return;
    QHash<QString, QListWidgetItem *> rows;
    for (int i = 0; i < runs->count(); ++i) rows[runs->item(i)->data(Qt::UserRole).toString()] = runs->item(i);
    auto *failed = rows.value("bad1"), *done = rows.value("ok1");
    check(failed && failed->data(Qt::UserRole + 2).toString() == "Failed" && failed->data(Qt::UserRole + 3).toString() == "error",
          "a failed run shows Failed in the error tone");
    const QString failedLine = failed ? failed->data(Qt::UserRole + 4).toString() : QString(), doneLine = done ? done->data(Qt::UserRole + 4).toString() : QString();
    check(failed && done && failedLine != doneLine && failedLine.contains("2026") && doneLine.contains("2026"),
          "runs with the same name are told apart by their start date: " + failedLine + " | " + doneLine);
}

// Item 5: Training and the hub read the same bytes the same way (decimal GB, as the Hub does).
void memoryUnitChecks() {
    TrainingPanel training;
    training.applyTelemetry(QJsonDocument::fromJson(
        R"({"accelerator":"SYSTEM","kind":"unified memory","used_bytes":6000000000,"total_bytes":8589934592})").object());
    check(training.computeText("memory") == "6.0 GB of 8.6 GB", "training memory uses decimal GB: " + training.computeText("memory"));
    check(training.computeText("capacity").startsWith(formatBytes(8589934592LL)), "training capacity matches the shared formatter: " + training.computeText("capacity"));
    check(formatBytes(8589934592LL) == "8.6 GB" && formatBytes(412000000) == "412.0 MB", "the shared formatter is decimal");
}
void modelFactChecks() {
    using ModelFacts::quantLabel;
    const QList<QPair<QString, QString>> cases{
        {"Qwen3-0.6B-IQ4_NL.gguf", "IQ4_NL"}, {"Qwen3-0.6B-IQ4_XS.gguf", "IQ4_XS"},
        {"Qwen3-0.6B-UD-Q4_K_XL.gguf", "UD-Q4_K_XL"}, {"Qwen3-0.6B-UD-IQ1_S.gguf", "UD-IQ1_S"},
        {"Qwen3-0.6B-Q4_K_M.gguf", "Q4_K_M"}, {"model.Q8_0.gguf", "Q8_0"}, {"Qwen3-0.6B-BF16.gguf", "BF16"},
        {"smollm2-135m-instruct-q4_k_m.gguf", "Q4_K_M"}, {"sub/dir/Llama-3.2-1B-F16.gguf", "F16"}, {"weights.gguf", ""}};
    for (const auto &[path, expected] : cases)
        check(quantLabel(path) == expected, QString("quant label of %1 is '%2', got '%3'").arg(path, expected, quantLabel(path)));
    const QJsonObject gguf{{"formats", QJsonArray{"gguf"}}, {"parameters", 6e8}};
    auto fact = ModelFacts::weightFact(gguf);
    check(fact.label == "Smallest GGUF" && fact.value.isEmpty(), "a GGUF-only repo has no FP16 figure before its files are known: " + fact.label);
    QJsonObject withFiles = gguf;
    withFiles["files"] = QJsonArray{QJsonObject{{"path", "a-BF16.gguf"}, {"size_bytes", 1.2e9}}, QJsonObject{{"path", "mmproj-a.gguf"}, {"size_bytes", 1e8}},
                                    QJsonObject{{"path", "a-Q4_K_M.gguf"}, {"size_bytes", 3.5e8}}};
    fact = ModelFacts::weightFact(withFiles);
    check(fact.label == "Smallest GGUF" && fact.value == formatBytes(350000000), "a GGUF repo shows its smallest model file: " + fact.value);
    fact = ModelFacts::weightFact(QJsonObject{{"formats", QJsonArray{"safetensors"}}, {"parameters", 6e8}});
    check(fact.label == "FP16 weights" && fact.value == formatBytes(1200000000), "original weights keep the FP16 estimate: " + fact.value);
}

void memoryFitChecks() {
    using ModelFacts::Fit;
    using ModelFacts::memoryFit;
    check(memoryFit(2e9, 4e9) == Fit::Fits, "half of free memory fits");
    check(memoryFit(3e9, 4e9) == Fit::Fits, "75% of free memory still fits");
    check(memoryFit(3.5e9, 4e9) == Fit::Tight, "between 75% and 100% is tight");
    check(memoryFit(4e9, 4e9) == Fit::Tight, "exactly all free memory is tight");
    check(memoryFit(4.1e9, 4e9) == Fit::TooLarge, "more than free memory is too large");
    check(memoryFit(1e9, 0) == Fit::Unknown && memoryFit(0, 4e9) == Fit::Unknown, "missing numbers give no verdict");
    check(ModelFacts::fitText(Fit::Fits, false) == "Fits in available memory", "fit wording: " + ModelFacts::fitText(Fit::Fits, false));
    check(ModelFacts::fitText(Fit::TooLarge, true) == "Too large for available GPU memory", "GPU wording: " + ModelFacts::fitText(Fit::TooLarge, true));
}

// The texts of a model's row in Discover (empty when it has none).
QStringList cardTexts(ModelHubPanel &hub, const QString &repo) {
    QStringList texts;
    for (auto *frame : hub.findChildren<QWidget *>("hubModelRow"))
        if (frame->property("repo").toString() == repo)
            for (auto *label : frame->findChildren<QLabel *>()) texts << label->text();
    return texts;
}

QStringList variantRows(ModelHubPanel &hub) {
    QStringList rows;
    for (auto *table : hub.findChildren<QTableWidget *>("hubVariantTable")) {
        if (!table->isVisibleTo(&hub)) continue;
        for (int row = 0; row < table->rowCount(); ++row) {
            QStringList cells;
            for (int column = 0; column < table->columnCount(); ++column) cells << (table->item(row, column) ? table->item(row, column)->text() : QString());
            rows << cells.join(" | ");
        }
    }
    return rows;
}

void hubCardChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models/discover"] = json(QJsonArray{
        QJsonObject{{"repo_id", "org/Chat-GGUF"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}}, {"parameters", 6e8}},
        QJsonObject{{"repo_id", "org/Chat"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"safetensors"}}, {"parameters", 6e8}}});
    fixture.routes["/models/sizes"] = json(QJsonObject{{"org/Chat-GGUF", 2e9}, {"org/Chat", 1.2e9}});
    fixture.routes["/training/telemetry"] = json(QJsonObject{{"accelerator", "SYSTEM"}, {"kind", "unified memory"}, {"total_bytes", 8e9}, {"used_bytes", 5e9}});
    fixture.routes["/models/hub-detail"] = json(QJsonObject{
        {"repo_id", "org/Chat-GGUF"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}}, {"parameters", 6e8},
        {"context_length", 40960}, {"total_bytes", 2e9}, {"layers", 28}, {"attention_heads", 16}, {"kv_heads", 8}, {"head_dim", 128},
        {"files", QJsonArray{QJsonObject{{"path", "Chat-BF16.gguf"}, {"size_bytes", 1.2e9}}, QJsonObject{{"path", "Chat-IQ4_NL.gguf"}, {"size_bytes", 3.5e8}},
                             QJsonObject{{"path", "Chat-UD-Q4_K_XL.gguf"}, {"size_bytes", 4e8}}, QJsonObject{{"path", "Chat-Q4_K_M.gguf"}, {"size_bytes", 4.2e8}}}}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    check(waitFor([&hub] { return cardTexts(hub, "org/Chat").contains("Safetensors"); }), "hub rows load");
    const auto ggufCard = cardTexts(hub, "org/Chat-GGUF");
    check(ggufCard.contains("GGUF") && ggufCard.contains("600M"), "a GGUF row names its format and size: " + ggufCard.join(" | "));
    check(ggufCard.contains("—") && !ggufCard.contains("Not reported"), "an unknown context is a dash, not a guess: " + ggufCard.join(" | "));
    hub.revealRepository("org/Chat-GGUF");
    auto *weight = hub.findChild<QComboBox *>("hubEstimateWeight");
    check(waitFor([&hub] { auto *w = hub.findChild<QComboBox *>("hubEstimateWeight"); return w && w->count() > 3; }), "details list the weight variants");
    weight = hub.findChild<QComboBox *>("hubEstimateWeight");
    {   // Overview's variant table: one row a GGUF file, none claiming FP16 weights the repository does not have.
        const auto rows = variantRows(hub);
        check(rows.size() == 4 && rows.filter("FP16").isEmpty() && rows.filter(QRegularExpression("^IQ4_NL \\| " + QRegularExpression::escape(formatBytes(350000000)))).size() == 1,
              "a GGUF model lists its variants with their sizes and no FP16 estimate: " + rows.join(" / "));
    }
    QStringList variants;
    for (int i = 0; weight && i < weight->count(); ++i) variants << weight->itemText(i).section(" · ", 0, 0);
    check(variants.contains("IQ4_NL") && variants.contains("UD-Q4_K_XL") && variants.contains("Q4_K_M") && variants.contains("BF16"),
          "variants keep their full quant names: " + variants.join(", "));
    check(weight && weight->currentText().startsWith("Q4_K_M · "), "the estimate starts from Q4_K_M, not the largest file: " + (weight ? weight->currentText() : QString()));
    using ModelFacts::preferredVariant;
    check(preferredVariant({{"m-BF16.gguf", 1.2e9}, {"m-Q8_0.gguf", 6e8}, {"m-Q4_K_M.gguf", 4e8}}) == 2, "Q4_K_M is preferred when offered");
    check(preferredVariant({{"m-BF16.gguf", 1.2e9}, {"m-Q3_K_S.gguf", 3e8}, {"m-Q8_0.gguf", 6e8}}) == 1, "otherwise the smallest variant");
    check(preferredVariant({{"m-BF16.gguf", 1.2e9}, {"m-UD-Q4_K_M.gguf", 4.1e8}}) == 1, "a UD build of Q4_K_M counts as Q4_K_M");
    check(preferredVariant({}) == -1 && preferredVariant({{"m.gguf", -1}}) == 0, "no variants, or no sizes, still give an answer");
    {
        using ModelFacts::familyQuery;
        const QList<QPair<QString, QString>> families{
            {"HuggingFaceTB/SmolLM2-135M-Instruct-GGUF", "SmolLM2"}, {"Qwen/Qwen3-0.6B", "Qwen3"},
            {"meta-llama/Llama-3.2-1B-Instruct", "Llama-3.2"}, {"meta-llama/Meta-Llama-3.1-8B-Instruct", "Meta-Llama-3.1"},
            {"google/gemma-2-2b-it", "gemma-2"}, {"microsoft/Phi-3.5-mini-instruct", "Phi-3.5"},
            {"mistralai/Mistral-7B-Instruct-v0.3", "Mistral"}, {"Qwen/Qwen2.5-0.5B-Instruct-GGUF", "Qwen2.5"},
            {"sshleifer/tiny-gpt2", "tiny-gpt2"}, {"sentence-transformers/all_MiniLM_L6_v2", "all_MiniLM"},
            {"mistralai/Mixtral-8x7B-v0.1", "Mixtral"}, {"org/7B", ""}};
        for (const auto &[repo, family] : families)
            check(familyQuery(repo) == family, "family of " + repo + " is “" + family + "”, got “" + familyQuery(repo) + "”");
    }
    // Apple Silicon / CPU (no CUDA): 3 GB of 8 GB free. BF16 1.2 GB + ~0.47 GB KV cache at 8K fits.
    auto *verdict = hub.findChild<QLabel *>("hubEstimateStatus");
    check(verdict && verdict->text() == "Fits in available memory", "unified/system memory gets a fit verdict: " + (verdict ? verdict->text() : QString()));
    bool advisory = false;
    for (auto *label : hub.findChildren<QLabel *>()) advisory |= label->text().contains("not a guarantee");
    check(advisory, "the verdict says it is an estimate, not a guarantee");
    if (auto *back = hub.findChild<QAbstractButton *>("hubBack")) back->click();
    check(waitFor([&hub] { return cardTexts(hub, "org/Chat-GGUF").contains("40K"); }),
          "after opening, the row shows the same context as the details: " + cardTexts(hub, "org/Chat-GGUF").join(" | "));
}

// Item 9: a running run can be stopped from beside its badge and from the run menu,
// and from the Observatory while another run is on screen.
QJsonObject trainingJob(const QString &id, const QString &name, const QString &status, const QString &created) {
    return {{"id", id}, {"name", name}, {"status", status}, {"base_model", "huggingface:org--tiny"}, {"dataset_id", "d1"},
            {"current_step", 2}, {"total_steps", 10}, {"config", QJsonObject{{"epochs", 1}}}, {"created_at", created},
            {"history", QJsonArray{QJsonObject{{"step", 2}, {"loss", 1.5}, {"epoch", 0.2}, {"elapsed_seconds", 4.0}}}}};
}

QStringList menuTexts(QMenu *menu) {
    QStringList texts;
    for (auto *action : menu->actions()) if (!action->isSeparator()) texts << action->text() + (action->isEnabled() ? "" : " (off)");
    return texts;
}

// A finished run can be deleted from its ⋯ menu after a confirmation; a live one cannot.
void answerConfirmation(bool accept, QString *message = nullptr) {
    QTimer::singleShot(0, [accept, message] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (auto *dialog = qobject_cast<QDialog *>(widget); dialog && dialog->objectName() == "appMessageDialog" && dialog->isVisible()) {
                if (message) if (auto *body = dialog->findChild<QLabel *>("appMessageBody")) *message = body->text();
                accept ? dialog->accept() : dialog->reject();
            }
    });
}

QAction *runMenuAction(QWidget &training, const QString &text) {
    auto *menu = training.findChild<QMenu *>("trainingRunMenu");
    if (!menu) return nullptr;
    emit menu->aboutToShow();
    for (auto *action : menu->actions()) if (action->text() == text) return action;
    return nullptr;
}

void runDeleteChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    auto withAdapter = trainingJob("run1", "tone-v1", "done", "2026-12-04T10:00:00Z");
    withAdapter["adapter_id"] = "adapter-1";
    const auto second = trainingJob("run2", "tone-v2", "done", "2026-12-05T10:00:00Z");
    fixture.routes["/training/jobs"] = json(QJsonArray{second, withAdapter});
    fixture.routes["/training/jobs/run1"] = "";
    fixture.codes["/training/jobs/run1"] = 204;
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    check(waitFor([runs] { return runRowIds(runs).size() == 2; }), "both runs are listed");
    for (int i = 0; i < runs->count(); ++i) if (runs->item(i)->data(Qt::UserRole) == "run1") runs->setCurrentRow(i);
    pump(60);
    auto *remove = runMenuAction(training, "Delete run…");
    check(remove && remove->isEnabled(), "a finished run's menu offers Delete run…");
    if (!remove) return;
    answerConfirmation(false);
    remove->trigger();
    pump(100);
    check(!fixture.requests.contains("DELETE /training/jobs/run1") && runRowIds(runs).contains("run1"), "cancelling the confirmation keeps the run");
    QString message;
    fixture.routes["/training/jobs"] = json(QJsonArray{second});
    answerConfirmation(true, &message);
    runMenuAction(training, "Delete run…")->trigger();
    check(message.contains("tone-v1") && message.contains("adapter it saved stays in Library"), "the confirmation names the run and keeps its adapter: " + message);
    check(waitFor([&fixture] { return fixture.requests.contains("DELETE /training/jobs/run1"); }), "confirming sends DELETE /training/jobs/{id}");
    check(waitFor([runs] { return runRowIds(runs) == QStringList{"run2"}; }), "the deleted run leaves the list: " + runRowIds(runs).join(","));
    auto *title = training.findChild<QLabel *>("trainingRunTitle");
    check(title && title->text() == "tone-v2", "the next run is shown: " + (title ? title->text() : QString()));
    // The backend refuses (a run that started meanwhile): the reason is shown and the run stays.
    fixture.routes["/training/jobs/run2"] = R"({"detail":"Stop this run before deleting it."})";
    fixture.codes["/training/jobs/run2"] = 409;
    answerConfirmation(true);
    runMenuAction(training, "Delete run…")->trigger();
    auto *status = training.findChild<QLabel *>("statusLabel");
    check(waitFor([status] { return status->text().contains("Stop this run before deleting it"); }), "a refused delete says why: " + status->text());
    check(runRowIds(runs) == QStringList{"run2"}, "a refused delete keeps the run");
}

void liveRunDeleteChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{trainingJob("live", "tone-live", "running", "2026-12-05T10:00:00Z")});
    fixture.routes["/training/status/live"] = json(trainingJob("live", "tone-live", "running", "2026-12-05T10:00:00Z"));
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    check(waitFor([runs] { return runRowIds(runs).size() == 1; }), "the live run is listed");
    pump(100);
    auto *remove = runMenuAction(training, "Delete run…");
    check(remove && !remove->isEnabled(), "a live run cannot be deleted from its menu");
}

void trainingStopChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const auto live = trainingJob("run2", "live", "running", "2026-12-04T11:00:00Z");
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{live, trainingJob("run1", "old", "done", "2026-12-04T10:00:00Z")});
    fixture.routes["/training/status/run2"] = json(live);
    fixture.routes["/training/cancel/run2"] = "{}";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *stop = training.findChild<QPushButton *>("trainingStopRun");
    auto *badge = training.findChild<QLabel *>("trainingBadge");
    auto *menu = training.findChild<QMenu *>("trainingRunMenu");
    check(stop && badge && menu, "stop button, badge and run menu are findable");
    if (!stop || !badge || !menu) return;
    check(waitFor([stop] { return stop->isVisible() && stop->isEnabled(); }), "a running run shows Stop");
    pump(100);
    const int stopY = stop->mapTo(&training, stop->rect().center()).y(), badgeY = badge->mapTo(&training, badge->rect().center()).y();
    check(qAbs(stopY - badgeY) < 12, QString("Stop sits on the badge's row (%1 vs %2)").arg(stopY).arg(badgeY));
    emit menu->aboutToShow();
    check(menuTexts(menu).contains("Stop run"), "the run menu offers Stop run: " + menuTexts(menu).join(", "));

    // Looking at the finished run while run2 trains.
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    for (int i = 0; runs && i < runs->count(); ++i)
        if (runs->item(i)->data(Qt::UserRole).toString() == "run1") runs->setCurrentRow(i);
    check(waitFor([badge] { return badge->text().contains("Completed"); }), "the finished run is on screen: " + badge->text());
    emit menu->aboutToShow();
    QAction *stopActive = nullptr;
    for (auto *action : menu->actions()) if (action->text() == "Stop active run") stopActive = action;
    check(stopActive && stopActive->isEnabled(), "a finished run's menu offers Stop active run: " + menuTexts(menu).join(", "));
    if (!stopActive) return;
    stopActive->trigger();
    check(waitFor([&fixture] { return fixture.requests.contains("POST /training/cancel/run2"); }), "Stop active run cancels run2");
    check(badge->text().contains("Completed"), "the finished run on screen keeps its own badge: " + badge->text());
}

// Item 10: the baseline is the user's choice, labelled so two runs with one name differ, and remembered per run.
void baselineChooserChecks() {
    const QJsonObject labelled{{"id", "aaaaaa11"}, {"name", "test2"}, {"created_at", "2026-12-04T10:00:00Z"}};
    const QString when = QDateTime::fromString("2026-12-04T10:00:00Z", Qt::ISODate).toLocalTime().toString("d MMM HH:mm");
    check(TrainingFormat::runLabel(labelled) == "test2 · " + when + " · #aaaaaa", "run label has date and short id: " + TrainingFormat::runLabel(labelled));
    check(TrainingFormat::runLabel({{"id", "x1"}}).startsWith("Untitled run"), "a nameless run still has a label");

    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{trainingJob("aaaaaa11", "test2", "done", "2026-12-04T10:00:00Z"),
                                                       trainingJob("bbbbbb22", "test2", "done", "2026-12-03T09:00:00Z"),
                                                       trainingJob("cccccc33", "other", "done", "2026-12-02T08:00:00Z")});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *runA = training.findChild<QComboBox *>("compareRunA");
    auto *runB = training.findChild<QComboBox *>("compareRunB");
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    auto *summary = training.findChild<QLabel *>("trainingComparisonSummary");
    check(runA && runB && runs && summary, "comparison controls are findable");
    if (!runA || !runB || !runs || !summary) return;
    check(waitFor([runs] { return runRowIds(runs).size() == 3; }), "three runs are listed");
    auto selectRun = [runs](const QString &id) {
        for (int i = 0; i < runs->count(); ++i) if (runs->item(i)->data(Qt::UserRole).toString() == id) runs->setCurrentRow(i);
        pump(60);
    };
    selectRun("aaaaaa11");
    training.findChild<QPushButton *>("trainingCompareAction")->click();
    pump(100);
    check(runA->currentData().toString() == "aaaaaa11", "comparison starts from the run on screen: " + runA->currentText());
    check(runB->currentData().toString().isEmpty() && runB->currentText() == "Choose a baseline", "no baseline is picked for the user: " + runB->currentText());
    QStringList labels;
    for (int i = 1; i < runB->count(); ++i) labels << runB->itemText(i);
    check(labels.filter("test2").size() == 2 && labels.filter("#aaaaaa").size() == 1 && labels.filter("#bbbbbb").size() == 1,
          "same-named runs are told apart: " + labels.join(" | "));
    runB->setCurrentIndex(runB->findData("bbbbbb22"));
    pump(60);
    check(summary->text().contains("#bbbbbb"), "the summary names the baseline unambiguously: " + summary->text());
    selectRun("cccccc33");
    check(runA->currentData().toString() == "cccccc33" && runB->currentData().toString().isEmpty(), "another run starts without a baseline: " + runB->currentText());
    selectRun("aaaaaa11");
    check(runB->currentData().toString() == "bbbbbb22", "a run's baseline is remembered: " + runB->currentText());
}

// Item 11: a new run gets a name no other run has, and a typed duplicate is flagged.
void runNameChecks() {
    using TrainingFormat::uniqueRunName;
    check(uniqueRunName("test2", {"test2"}) == "test2 2", "a taken name gets a number: " + uniqueRunName("test2", {"test2"}));
    check(uniqueRunName("test2", {"test2", "test2 2"}) == "test2 3", "the number skips taken ones: " + uniqueRunName("test2", {"test2", "test2 2"}));
    check(uniqueRunName("my run 2", {"my run 2"}) == "my run 3", "a numbered name counts on: " + uniqueRunName("my run 2", {"my run 2"}));
    check(uniqueRunName("fresh", {"test2"}) == "fresh", "a free name is kept");
    check(uniqueRunName("", {"test2"}).isEmpty(), "an empty name stays empty (the backend names it)");

    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{trainingJob("aaaaaa11", "test2", "done", "2026-12-04T10:00:00Z")});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&training] { return runRowIds(training.findChild<QListWidget *>("trainingRuns")).size() == 1; }), "the earlier run is listed");
    training.applySettingsJson(R"({"adapterName":"test2"})");
    clickNewRun(training);
    pump(150);
    auto *dialog = training.findChild<QDialog *>("trainingNewRun");
    auto *name = dialog ? dialog->findChild<QLineEdit *>("trainingDraft_adapterName") : nullptr;
    auto *note = dialog ? dialog->findChild<QLabel *>("trainingDraftNameNote") : nullptr;
    check(name && note, "the dialog's name field and its note are findable");
    if (!name || !note) return;
    check(name->text() == "test2 2", "the dialog proposes an unused name: " + name->text());
    check(!note->isVisibleTo(dialog), "an unused name shows no warning");
    name->setText("test2");
    check(note->isVisibleTo(dialog) && note->text().contains("test2"), "a duplicate name is flagged: " + note->text());
    name->setText("test2 final");
    check(!note->isVisibleTo(dialog), "the warning clears for a new name");
    dialog->reject();
}

// Item 12: a dataset that is no longer imported is cleared with a note when the dialog opens.
void staleDatasetChecks() {
    for (const bool imported : {false, true}) {
        RouteFixture fixture;
        if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
        fixture.routes["/models"] = "[]";
        fixture.routes["/datasets"] = imported ? json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "training"}, {"rows", 60}}}) : QByteArray("[]");
        fixture.routes["/training/jobs"] = "[]";
        BackendClient client;
        client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
        TrainingPanel training;
        training.resize(1300, 900);
        training.setBackendClient(&client);
        training.show();
        check(waitFor([&fixture] { return fixture.requests.contains("GET /datasets"); }), "datasets are requested");
        pump(150);
        training.applySettingsJson(R"({"dataset":"training"})");
        clickNewRun(training);
        pump(150);
        auto *dialog = training.findChild<QDialog *>("trainingNewRun");
        auto *dataset = dialog ? dialog->findChild<QComboBox *>("trainingDraft_dataset") : nullptr;
        auto *status = dialog ? dialog->findChild<QLabel *>("trainingDialogStatus") : nullptr;
        check(dataset && status, "the dialog's dataset field is findable");
        if (!dataset || !status) return;
        if (imported) {
            check(dataset->currentText() == "training" && !status->text().contains("no longer"), "an imported dataset is kept: " + dataset->currentText() + " / " + status->text());
        } else {
            check(dataset->currentText().isEmpty(), "a dataset that is gone is cleared when the dialog opens: " + dataset->currentText());
            check(status->text().contains("“training”") && status->property("state") == "warn", "and the dialog says why: " + status->text());
        }
        dialog->reject();
    }
}

// Item 13: memory advice names only settings that can still go down.
void memoryAdviceChecks() {
    using TrainingFormat::memoryAdvice;
    const auto minimal = memoryAdvice(1, 128, 4, false, false);
    check(!minimal.contains("batch") && !minimal.contains("sequence") && !minimal.contains("rank") && minimal.contains("smaller base model"),
          "settings already at their floor are not suggested: " + minimal);
    const auto roomy = memoryAdvice(8, 2048, 64, true, false);
    check(roomy.contains("smaller batch size") && roomy.contains("shorter max sequence length") && roomy.contains("lower LoRA rank") && roomy.contains("4-bit"),
          "settings with room are suggested: " + roomy);
    check(!memoryAdvice(8, 2048, 64, true, true).contains("4-bit"), "4-bit is not suggested when it is already on");
    check(!memoryAdvice(8, 2048, 64, false, false).contains("4-bit"), "4-bit is not suggested where it is unavailable");
    check(minimal.startsWith("May exceed available memory. Try "), "the advice reads as one sentence: " + minimal);
    check(TrainingFormat::memoryRange(7.80e9, 7.84e9) == "~7.8 GB" && TrainingFormat::memoryRange(7.0e9, 7.8e9) == "~7.0 GB–7.8 GB",
          "memory ranges collapse only when both ends read the same: " + TrainingFormat::memoryRange(7.80e9, 7.84e9));

    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = json(QJsonArray{model("huggingface:org--tiny", "tiny", "huggingface", "org/tiny", "/m/tiny")});
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}}});
    fixture.routes["/training/jobs"] = "[]";
    fixture.routes["/training/estimate"] = json(QJsonObject{{"memory_low_bytes", 7.80e9}, {"memory_high_bytes", 7.84e9},
                                                            {"memory", QJsonObject{{"available_bytes", 5.0e9}, {"kind", "unified memory"}}}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&fixture] { return fixture.requests.contains("GET /datasets") && fixture.requests.contains("GET /models"); }), "inputs are requested");
    pump(150);
    training.applySettingsJson(R"({"baseModel":"tiny","dataset":"notes","batchSize":1,"maxLength":512,"rank":8})");
    clickNewRun(training);
    auto *dialog = training.findChild<QDialog *>("trainingNewRun");
    // The estimate block (Task 6.2): memory needed against what is available, a bar, advice, and time.
    auto *block = dialog ? dialog->findChild<QFrame *>("trainingDialogEstimate") : nullptr;
    auto estimateText = [block] {
        QStringList texts;
        for (auto *label : block->findChildren<QLabel *>()) if (!label->isHidden()) texts << label->text();
        return texts.join("\n");
    };
    check(block && waitFor([&estimateText] { return estimateText().contains("May exceed"); }), "the dialog warns about memory: " + (block ? estimateText() : QString()));
    if (!block) return;
    const QString estimate = estimateText();
    check(!estimate.contains("batch"), "batch 1 is not told to use a smaller batch: " + estimate);
    check(estimate.contains("shorter max sequence length"), "a 512-token run is told to shorten it: " + estimate);
    check(estimate.contains("7.8 GB of 5.0 GB") && !estimate.contains("7.8 GB–7.8 GB") && block->findChild<QLabel *>("trainingEstimateValue")->toolTip().contains("unified memory available"),
          "memory needed reads against what is available (kind in the tooltip): " + estimate);
    auto *bar = dialog->findChild<QProgressBar *>("trainingEstimateMemory");
    check(bar && bar->isVisibleTo(dialog) && bar->value() == 100, "the memory bar is full when the estimate exceeds what is available");
    check(bar && bar->property("tone") == "error", "a bar past what is available is red");
    check(estimate.contains("Measured after a matching run"), "with no matching earlier run the time is not invented: " + estimate);
    dialog->reject();
}

// Item 14: one name per setting on every setup and comparison screen, and no external-link arrow.
void trainingLabelChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    auto withConfig = [](QJsonObject job) {
        job["config"] = QJsonObject{{"epochs", 1}, {"max_length", 512}, {"validation_split", 0.1}};
        return job;
    };
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = json(QJsonArray{withConfig(trainingJob("aaaaaa11", "a", "done", "2026-12-04T10:00:00Z")),
                                                       withConfig(trainingJob("bbbbbb22", "b", "done", "2026-12-03T10:00:00Z"))});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *runA = training.findChild<QComboBox *>("compareRunA");
    auto *runB = training.findChild<QComboBox *>("compareRunB");
    check(waitFor([runB] { return runB->count() == 3; }), "both runs can be compared");
    runA->setCurrentIndex(1);
    runB->setCurrentIndex(2);
    pump(60);
    clickNewRun(training);
    pump(150);
    QStringList texts;
    for (auto *label : training.findChildren<QLabel *>()) texts << label->text();
    for (auto *button : training.findChildren<QAbstractButton *>()) texts << button->text();
    if (auto *dialog = training.findChild<QDialog *>("trainingNewRun")) {
        for (auto *label : dialog->findChildren<QLabel *>()) texts << label->text();
        for (auto *button : dialog->findChildren<QAbstractButton *>()) texts << button->text();
        dialog->reject();
    }
    QHash<QString, QString> comparison;
    auto *table = training.findChild<QTableWidget *>("trainingComparison");
    for (int row = 0; table && row < table->rowCount(); ++row) {
        texts << table->item(row, 0)->text();
        comparison[table->item(row, 0)->text()] = table->item(row, 1)->text();
    }
    const QStringList retired{"Held-out validation", "Max length", "Maximum sequence", "Maximum length", "Max sequence", "Sequence",
                              "Import file...", "Import file…", "Validation fraction", "Configure & start ↗", "Start local training ↗",
                              "Max sequence length", "Validation holdout (%)", "Validation holdout", "LoRA rank", "LoRA alpha"};
    for (const auto &old : retired) check(!texts.contains(old), "retired label is gone: " + old);
    // NR5/TR13: the mockup's names, the same on every screen.
    for (const auto &wanted : {"Sequence length", "Validation", "Rank", "Alpha"})
        check(texts.contains(wanted), QString("unified label is used: ") + wanted);
    check(comparison.value("Validation") == "10%", "comparison shows the holdout as a percentage: " + comparison.value("Validation"));
    check(comparison.value("Sequence length") == "512", "comparison names the sequence length the same way: " + comparison.value("Sequence length"));
}

// Items 15 and 21, rewritten for Task 6.1: before any run Training is one "Train your first adapter" state
// (no badge, no placeholder readings, no run menu); a run replaces it, and unreported device rows stay hidden.
void emptyStudioChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&fixture] { return fixture.requests.contains("GET /training/jobs"); }), "runs are requested");
    pump(150);
    training.applyTelemetry(QJsonDocument::fromJson(R"({"accelerator":"SYSTEM","kind":"unified memory","used_bytes":6000000000,"total_bytes":8000000000})").object());
    pump(60);
    auto visibleTexts = [&training] {
        QStringList texts;
        for (auto *label : training.findChildren<QLabel *>()) if (label->isVisibleTo(&training)) texts << label->text();
        return texts;
    };
    auto *badge = training.findChild<QLabel *>("trainingBadge");
    auto *empty = training.findChild<QWidget *>("trainingEmptyState");
    check(badge && empty, "badge and empty state are findable");
    if (!badge || !empty) return;
    check(empty->isVisibleTo(&training) && visibleTexts().contains("Train your first adapter"), "no runs shows Train your first adapter");
    check(!badge->isVisibleTo(&training), "no badge before any run: " + badge->text());
    check(!training.findChild<QPushButton *>("trainingRunActions")->isVisibleTo(&training), "no run menu before there is a run");
    check(visibleTexts().filter("Waiting for").isEmpty(), "no placeholder readings: " + visibleTexts().filter("Waiting for").join(" | "));
    // A model list that arrives after the (empty) run list must not turn the page into a nameless run.
    fixture.delays["/models"] = 250;
    const int modelRequests = fixture.requests.count("GET /models");
    training.refreshOptions();
    check(waitFor([&fixture, modelRequests] { return fixture.requests.count("GET /models") > modelRequests; }), "models are requested again");
    pump(450);
    fixture.delays.clear();
    check(!badge->isVisibleTo(&training) && empty->isVisibleTo(&training), "an empty page stays empty after a refresh: " + badge->text());

    fixture.routes["/training/jobs"] = json(QJsonArray{trainingJob("aaaaaa11", "first", "done", "2026-12-04T10:00:00Z")});
    training.refreshOptions();
    check(waitFor([badge] { return badge->isVisibleTo(badge->window()) && badge->text().contains("Completed"); }), "a run brings its badge back");
    check(!empty->isVisibleTo(&training), "and replaces the empty state with the run");
    check(visibleTexts().filter(QRegularExpression("^(Temperature|Power)")).isEmpty(), "unreported temperature and power are hidden");
    training.applyTelemetry(QJsonDocument::fromJson(R"({"accelerator":"CUDA","temperature_c":61,"power_w":90,"used_bytes":1,"total_bytes":2})").object());
    check(!visibleTexts().filter(QRegularExpression("^Temperature")).isEmpty(), "a reported temperature is shown");
}

// Item 16: where 4-bit training is unavailable the QLoRA row says so in its own text, like Full fine-tuning.
void qloraAvailabilityChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const QString reason = "4-bit/8-bit QLoRA is not supported on macOS. Choose quantization 'None' (LoRA trains on the Apple GPU).";
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = "[]";
    fixture.routes["/training/capabilities"] = json(QJsonObject{{"quantization", false}, {"quantization_detail", reason}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.setBackendClient(&client);
    auto *method = training.findChild<QComboBox *>("trainingMethod");
    auto *items = method ? qobject_cast<QStandardItemModel *>(method->model()) : nullptr;
    check(items != nullptr, "training method list is findable");
    if (!items) return;
    check(waitFor([items] { return !(items->item(1)->flags() & Qt::ItemIsEnabled); }), "QLoRA is disabled where 4-bit is unavailable");
    check(items->item(1)->text().startsWith("QLoRA · not available"), "the QLoRA row says why without hovering: " + items->item(1)->text());
    check(items->item(1)->toolTip() == reason, "its tooltip carries the backend's reason: " + items->item(1)->toolTip());
    check(!(items->item(2)->flags() & Qt::ItemIsEnabled) && items->item(2)->text().contains("not available"), "Full fine-tuning stays visibly unavailable");
    training.applySettingsJson(R"j({"qlora":true,"quantization":"4-bit (NF4)"})j");
    check(method->currentIndex() == 0, "a saved 4-bit recipe falls back to LoRA: " + method->currentText());
}

// Item 17: a finished run states its throughput with a unit, styles a loss change as better or worse,
// and offers its adapter in Conversation.
void runResultChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    auto job = trainingJob("aaaaaa11", "first", "done", "2026-12-04T10:00:00Z");
    job["adapter_id"] = "ad1";
    job["history"] = QJsonArray{QJsonObject{{"step", 1}, {"loss", 2.0}, {"elapsed_seconds", 2.0}},
                                QJsonObject{{"step", 11}, {"loss", 1.0}, {"elapsed_seconds", 22.0}}};
    auto worse = trainingJob("bbbbbb22", "second", "cancelled", "2026-12-03T10:00:00Z");
    worse["history"] = QJsonArray{QJsonObject{{"step", 1}, {"loss", 1.0}, {"elapsed_seconds", 2.0}},
                                  QJsonObject{{"step", 2}, {"loss", 1.5}, {"elapsed_seconds", 4.0}}};
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/jobs"] = "[]";   // a first-ever run: the page starts empty
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&fixture] { return fixture.requests.contains("GET /training/jobs"); }), "runs are requested");
    pump(100);
    fixture.routes["/training/jobs"] = json(QJsonArray{job, worse});
    training.refreshOptions();
    QStringList tried;
    QObject::connect(&training, &TrainingPanel::adapterTryRequested, &training,
                     [&tried](const QString &id, const QString &name) { tried << id + "|" + name; });
    auto *badge = training.findChild<QLabel *>("trainingBadge");
    check(waitFor([badge] { return badge->text().contains("Completed"); }), "the finished run is on screen");
    const auto notes = training.findChildren<QLabel *>("trainingStatNote");
    check(notes.size() == 4, "four stat notes");
    if (notes.size() != 4) return;
    check(notes[2]->text().contains("steps / s"), "a finished run's throughput has its unit: " + notes[2]->text());
    check(notes[0]->property("trend").toString() == "good", "a falling loss is styled as an improvement: " + notes[0]->text());
    // TR2: Try in Chat is an entry of the run's ⋯ menu, not a third header button.
    auto *tryButton = training.findChild<QPushButton *>("trainingTryAdapter");
    auto *runMenu = training.findChild<QMenu *>("trainingRunMenu");
    QAction *tryAction = nullptr;
    if (runMenu) { emit runMenu->aboutToShow(); tryAction = runMenu->findChild<QAction *>("trainingTryAdapterAction"); }
    check(tryButton && !tryButton->isVisibleTo(&training) && tryAction, "a run with a saved adapter offers Try in Chat in its ⋯ menu");
    if (tryAction) tryAction->trigger();
    check(tried == QStringList{"ad1|first"}, "Try in Conversation asks for that adapter: " + tried.join(","));

    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    for (int i = 0; runs && i < runs->count(); ++i)
        if (runs->item(i)->data(Qt::UserRole).toString() == "bbbbbb22") runs->setCurrentRow(i);
    check(waitFor([badge] { return badge->text() == "Stopped"; }), "the stopped run is on screen");
    check(notes[0]->property("trend").toString() == "bad", "a rising loss is styled as a regression: " + notes[0]->text());
    check(tryButton && !tryButton->isVisibleTo(&training), "a run without an adapter offers no Try button");
    check(!notes[2]->text().contains("Waiting"), "a finished run never waits for samples: " + notes[2]->text());

    fixture.routes["/inference/adapter"] = json(QJsonObject{{"loaded", true}, {"active_adapter_id", "ad1"}, {"active_adapter", "first"}});
    ChatPanel chat;
    chat.setBackendClient(&client);
    QStringList loaded;
    QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&loaded](const QString &name) { loaded << name; });
    chat.tryAdapter("ad1", "first");
    check(waitFor([&fixture] { return fixture.requests.contains("POST /inference/adapter"); }), "Conversation activates the adapter");
    check(waitFor([&loaded] { return !loaded.isEmpty(); }) && loaded.first().contains("first"), "and confirms it by name: " + loaded.join(","));
}

// Item 18: runs name their model and dataset; the internal id stays in tooltips.
void runModelNameChecks() {
    const QJsonArray models{model("huggingface:HuggingFaceTB--SmolLM2-135M-Instruct", "SmolLM2 135M Instruct", "huggingface",
                                  "HuggingFaceTB/SmolLM2-135M-Instruct", "/m/smol")};
    check(ModelLabels::nameFor(models, "huggingface:HuggingFaceTB--SmolLM2-135M-Instruct") == "SmolLM2 135M Instruct", "a known id gets its registry name");
    check(ModelLabels::nameFor(models, "HuggingFaceTB/SmolLM2-135M-Instruct") == "SmolLM2 135M Instruct", "a Hub repo id gets the same name");
    check(ModelLabels::nameFor(models, "huggingface:org--gone") == "gone", "an unknown id still reads as a name: " + ModelLabels::nameFor(models, "huggingface:org--gone"));

    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    auto known = trainingJob("aaaaaa11", "first", "done", "2026-12-04T10:00:00Z");
    known["base_model"] = "huggingface:HuggingFaceTB--SmolLM2-135M-Instruct";
    auto gone = trainingJob("bbbbbb22", "second", "done", "2026-12-03T10:00:00Z");
    gone["base_model"] = "huggingface:org--gone";
    fixture.routes["/models"] = json(models);
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}}});
    fixture.routes["/training/jobs"] = json(QJsonArray{known, gone});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *runs = training.findChild<QListWidget *>("trainingRuns");
    auto rowFor = [runs](const QString &id) -> QListWidgetItem * {
        for (int i = 0; runs && i < runs->count(); ++i) if (runs->item(i)->data(Qt::UserRole) == id) return runs->item(i);
        return nullptr;
    };
    check(waitFor([&] { return rowFor("aaaaaa11") && rowFor("aaaaaa11")->data(Qt::AccessibleTextRole).toString().contains("SmolLM2 135M Instruct"); }),
          "the run list names the model: " + (rowFor("aaaaaa11") ? rowFor("aaaaaa11")->data(Qt::AccessibleTextRole).toString() : QString()));
    check(rowFor("aaaaaa11") && rowFor("aaaaaa11")->toolTip().contains("huggingface:HuggingFaceTB--SmolLM2-135M-Instruct"), "the id stays in the tooltip");
    check(rowFor("bbbbbb22") && rowFor("bbbbbb22")->data(Qt::AccessibleTextRole).toString().contains("gone"), "a removed model still reads as a name");
    auto *runA = training.findChild<QComboBox *>("compareRunA");
    auto *runB = training.findChild<QComboBox *>("compareRunB");
    runA->setCurrentIndex(1);
    runB->setCurrentIndex(2);
    pump(60);
    QStringList texts;
    for (auto *label : training.findChildren<QLabel *>()) texts << label->text();
    auto *comparison = training.findChild<QTableWidget *>("trainingComparison");
    for (int row = 0; comparison && row < comparison->rowCount(); ++row)
        for (int col = 0; col < 3; ++col) if (comparison->item(row, col)) texts << comparison->item(row, col)->text();
    check(texts.filter("huggingface:").isEmpty(), "no internal model id is shown: " + texts.filter("huggingface:").join(" | "));
    check(!texts.filter("SmolLM2 135M Instruct").isEmpty() && !texts.filter("notes").isEmpty(), "the run card names the model and dataset");
    check(texts.filter(QRegularExpression("^d1$")).isEmpty() && texts.filter("Dataset: d1").isEmpty(), "no dataset id is shown");

    // The run's line under its name names them (TR13: the inspector's Configuration no longer repeats them).
    auto *runMeta = training.findChild<QLabel *>("trainingRunMeta");
    runs->setCurrentItem(rowFor("aaaaaa11"));
    check(runMeta && waitFor([&] { return runMeta->text().contains("SmolLM2 135M Instruct") && runMeta->text().contains("notes"); }),
          "the run's line names the model and dataset: " + (runMeta ? runMeta->text() : QString()));
    QStringList inspectorTexts;
    if (auto *inspector = training.findChild<QWidget *>("trainingInspector"))
        for (auto *label : inspector->findChildren<QLabel *>()) inspectorTexts << label->text();
    check(!inspectorTexts.isEmpty() && inspectorTexts.filter("huggingface:").isEmpty() && !runMeta->text().contains("huggingface:"),
          "neither the inspector nor the run's line shows an internal model id");
}

// Item 19: the run dialog shows what the chosen dataset holds, not just its row count.
void datasetPreviewChecks() {
    const QJsonObject chat{{"kind", "chat"}, {"total", 60}, {"rows", QJsonArray{
        QJsonObject{{"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", "What is 2+2?"}},
                                            QJsonObject{{"role", "assistant"}, {"content", "4"}}}}},
        QJsonObject{{"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", "Capital of France?"}},
                                            QJsonObject{{"role", "assistant"}, {"content", "Paris"}}}}}}}};
    const auto chatText = TrainingFormat::datasetPreviewText(chat);
    check(chatText.startsWith("Chat conversations · 60 rows"), "chat datasets say what they are: " + chatText);
    check(chatText.contains("“What is 2+2?” → “4”") && chatText.contains("“Capital of France?” → “Paris”"), "chat samples read prompt → reply: " + chatText);
    const auto plain = TrainingFormat::datasetPreviewText({{"kind", "text"}, {"total", 1}, {"rows", QJsonArray{QJsonObject{{"text", "Hello"}}}}});
    check(plain == "Plain text · 1 row\n“Hello”", "plain text datasets show their lines: " + plain);
    check(TrainingFormat::datasetPreviewText({{"kind", "mixed"}, {"total", 2}, {"rows", QJsonArray{}}}).startsWith("Chat and plain text · 2 rows"), "mixed datasets say so");

    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}}});
    fixture.routes["/datasets/d1/preview"] = json(chat);
    fixture.routes["/training/jobs"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&fixture] { return fixture.requests.contains("GET /datasets"); }), "datasets are requested");
    pump(150);
    training.applySettingsJson(R"({"dataset":"notes"})");
    clickNewRun(training);
    auto *dialog = training.findChild<QDialog *>("trainingNewRun");
    auto *preview = dialog ? dialog->findChild<QLabel *>("trainingDatasetPreview") : nullptr;
    check(preview && waitFor([preview, dialog] { return preview->isVisibleTo(dialog) && preview->text().contains("Paris"); }),
          "the dialog previews the chosen dataset: " + (preview ? preview->text() : QString()));
    auto *dataset = dialog ? dialog->findChild<QComboBox *>("trainingDraft_dataset") : nullptr;
    if (dataset) dataset->setCurrentIndex(-1);
    check(preview && waitFor([preview, dialog] { return !preview->isVisibleTo(dialog); }), "no preview without a dataset");
    if (dialog) dialog->reject();
}

// Item 14 follow-up: the inspector's "Sequence length" fits the run configuration card at Large text.
void largeTextLabelChecks() {
    const int storedSize = QSettings().value("appearance/interfaceSize", 1).toInt();
    QSettings().setValue("appearance/interfaceSize", 2);
    Theme::applyPreferences();
    {
        TrainingPanel training;
        training.resize(1104, 760);
        training.show();
        pump(150);
        const auto clipped = TextFit::clippedText(&training).filter("Sequence length");
        check(clipped.isEmpty(), "Sequence length fits at Large size: " + clipped.join(" | "));
    }
    QSettings().setValue("appearance/interfaceSize", storedSize);
    Theme::applyPreferences();
}
// Item 20: a click anywhere on the model or dataset box opens its list; a model folder still works.
bool clickOpensPopup(QComboBox *combo) {
    const QPoint at(combo->width() / 4, combo->height() / 2);   // the text area, away from the arrow
    QWidget *target = combo->childAt(at) ? combo->childAt(at) : combo;
    const QPoint local = target->mapFrom(combo, at), global = target->mapToGlobal(local);
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
    pump(80);
    const bool open = combo->view()->isVisible();
    combo->hidePopup();
    pump(40);
    return open;
}

void comboOpenChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = json(QJsonArray{model("huggingface:org--tiny", "tiny", "huggingface", "org/tiny", "/m/tiny")});
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}}});
    fixture.routes["/training/jobs"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    auto *modelBox = training.findChild<QComboBox *>("trainingBaseModel");
    auto *datasetBox = training.findChild<QComboBox *>("trainingDataset");
    check(modelBox && datasetBox, "the model and dataset boxes are findable");
    if (!modelBox || !datasetBox) return;
    check(waitFor([datasetBox, modelBox] { return datasetBox->count() == 1 && modelBox->count() == 1; }), "models and datasets are listed");
    // The page's own boxes went with the recipe card (Task 6.1); they keep the saved recipe, and the dialog's boxes are clicked below.

    training.applySettingsJson(R"({"baseModel":"/Users/me/models/my-llama","dataset":"gone"})");
    pump(50);
    check(modelBox->currentText() == "/Users/me/models/my-llama" && modelBox->currentData().toString() == "/Users/me/models/my-llama",
          "a model folder stays selectable as its own entry: " + modelBox->currentText());
    check(datasetBox->currentText().isEmpty(), "a saved dataset that is not imported is not shown as chosen: " + datasetBox->currentText());
    training.applySettingsJson(R"({"baseModel":"tiny","dataset":"notes"})");
    pump(50);
    check(modelBox->currentData().toString() == "huggingface:org--tiny" && datasetBox->currentText() == "notes", "listed values are selected: " + modelBox->currentText());

    clickNewRun(training);
    pump(150);
    auto *dialog = training.findChild<QDialog *>("trainingNewRun");
    auto *draftModel = dialog ? dialog->findChild<QComboBox *>("trainingDraft_baseModel") : nullptr;
    auto *draftDataset = dialog ? dialog->findChild<QComboBox *>("trainingDraft_dataset") : nullptr;
    check(draftModel && draftDataset, "the dialog's model and dataset boxes are findable");
    if (!draftModel || !draftDataset) return;
    check(clickOpensPopup(draftModel) && clickOpensPopup(draftDataset), "the dialog's boxes open from a click anywhere too");
    check(draftDataset->currentText() == "notes", "the dialog starts from the chosen dataset: " + draftDataset->currentText());
    dialog->reject();
    // Library's "New run with this" (Task 6.2 keeps it): the sheet opens with that dataset chosen.
    training.applySettingsJson(R"({"dataset":""})");
    training.openNewRunWith("d1");
    pump(150);
    auto *chosen = dialog->findChild<QComboBox *>("trainingDraft_dataset");   // the sheet rebuilds its fields on open
    check(dialog->isVisible() && chosen && chosen->currentData().toString() == "d1", "New run with this opens the sheet with that dataset: " + (chosen ? chosen->currentText() : QString()));
    dialog->reject();
}
// Items 22-24: the hub opens on chat models, filtered by the Hub; the choice is remembered and the count
// says what is shown, in plain words.
QLabel *hubResultCount(ModelHubPanel &hub) {
    for (auto *label : hub.findChildren<QLabel *>()) if (label->accessibleName() == "Result count") return label;
    return nullptr;
}

void hubTaskChecks() {
    QSettings().remove("hub/task");
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const QJsonArray two{QJsonObject{{"repo_id", "org/Chat-A"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}}},
                         QJsonObject{{"repo_id", "other/Chat-B"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"safetensors"}}}};
    fixture.routes["/models/discover"] = json(two);
    fixture.routes["/models/sizes"] = "{}";
    fixture.routes["/training/telemetry"] = "{}";
    auto lastDiscover = [&fixture] {
        for (int i = fixture.targets.size() - 1; i >= 0; --i) if (fixture.targets[i].startsWith("/models/discover")) return fixture.targets[i];
        return QString();
    };
    auto discoverCount = [&fixture] { return fixture.targets.filter(QRegularExpression("^/models/discover")).size(); };
    // Opens Filters, lets choose() click in the dialog, then presses Show.
    auto filterWith = [](ModelHubPanel &hub, const std::function<void(HubFilterDialog *)> &choose) {
        QString show;
        QTimer::singleShot(80, &hub, [&] {
            auto *dialog = qobject_cast<HubFilterDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            choose(dialog);
            if (auto *button = dialog->findChild<QPushButton *>("hubFilterShow")) { show = button->text(); button->click(); }
        });
        if (auto *filters = hub.findChild<QPushButton *>("hubFilters")) filters->click();
        return show;
    };
    auto chip = [](HubFilterDialog *dialog, const QString &text) {
        for (auto *button : dialog->findChildren<QPushButton *>("hubFilterChip")) if (button->text() == text) button->click();
    };
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    {
        ModelHubPanel hub;
        hub.resize(1180, 850);
        hub.setBackendClient(&client);
        hub.show();
        auto *count = hubResultCount(hub);
        auto *active = hub.findChild<QLabel *>("hubActiveFilters");
        check(count && active, "the result count and the active filters line are findable");
        if (!count || !active) return;
        check(waitFor([&] { return count->text().startsWith("2 "); }), "results arrive: " + count->text());
        check(lastDiscover().contains("task=text-generation"), "the hub asks the Hub for chat models by default: " + lastDiscover());
        check(active->text() == "Text generation", "the list says it shows Text generation: " + active->text());
        check(count->text() == "2 models", "the count says what is shown: " + count->text());
        QStringList visible;
        for (auto *label : hub.findChildren<QLabel *>()) if (label->isVisibleTo(&hub) && !label->text().isEmpty()) visible << label->text();
        check(visible.filter("loaded", Qt::CaseInsensitive).isEmpty(), "no text calls search results “loaded”: " + visible.filter("loaded", Qt::CaseInsensitive).join(" | "));
        check(visible.filter(QRegularExpression("^2 models")).size() == 1, "the count is not repeated in the footer: " + visible.filter("2 models").join(" | "));
        QStringList tasks;
        QTimer::singleShot(80, &hub, [&tasks] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            for (auto *button : dialog->findChildren<QPushButton *>("hubFilterChip"))
                if (button->property("filterGroup").toString() == "Task") tasks << button->text() + (button->isChecked() ? "*" : "");
            dialog->close();
        });
        hub.findChild<QPushButton *>("hubFilters")->click();
        check(tasks.value(0) == "Text generation*" && tasks.filter("-").isEmpty(), "task choices read as words, Text generation chosen: " + tasks.join(", "));
        const QString kept = filterWith(hub, [&](HubFilterDialog *dialog) { chip(dialog, "GGUF"); });
        pump(50);
        check(kept == "Show 1 model", "the dialog counts what its choices keep: " + kept);
        check(count->text() == "1 of 2 shown" && active->text() == "Text generation · GGUF", "a local filter says how many are shown: " + count->text() + " / " + active->text());
        auto *badge = hub.findChild<QLabel *>("hubFiltersBadge");
        check(badge && badge->isVisible() && badge->text() == "1", "the Filters badge counts it");
        filterWith(hub, [&](HubFilterDialog *dialog) { chip(dialog, "GGUF"); });
        pump(50);
        fixture.routes["/models/discover"] = json(QJsonArray{two[0]});
        const int before = discoverCount();
        const QString all = filterWith(hub, [&](HubFilterDialog *dialog) { chip(dialog, "Text generation"); });
        check(all == "Show models", "another task cannot be counted before it is searched: " + all);
        check(waitFor([&] { return discoverCount() > before && count->text().startsWith("1 "); }), "changing the task searches again: " + count->text());
        check(!lastDiscover().contains("task="), "every task asks without a task: " + lastDiscover());
        check(count->text() == "1 model" && active->text().isEmpty(), "one result is singular, and nothing narrows the list: " + count->text());
    }
    {
        ModelHubPanel again;
        again.setBackendClient(&client);
        again.show();
        check(waitFor([&] { return !lastDiscover().contains("task="); }) && !lastDiscover().contains("task="), "the task choice is remembered: " + lastDiscover());
    }
    QSettings().remove("hub/task");
}
// Item 26: no time estimate until it is steady: 10 s of rate samples and two estimates within 25%.
void downloadEtaChecks() {
    DownloadManager::Item item;
    item.state = DownloadManager::State::Running;
    item.bytesTotal = 105'000'000;
    item.bytesDone = 1'000'000;
    item.bytesPerSecond = 710;   // the first, misleading sample: about 40 h
    DownloadManager::noteEstimate(item, 1000);
    check(DownloadManager::formatEta(item).isEmpty(), "the first sample shows no estimate: " + DownloadManager::formatEta(item));
    item.bytesPerSecond = 2'000'000; item.bytesDone = 20'000'000;
    DownloadManager::noteEstimate(item, 4000);
    check(DownloadManager::formatEta(item).isEmpty(), "a few seconds in, still none: " + DownloadManager::formatEta(item));
    item.bytesDone = 40'000'000; item.bytesPerSecond = 4'000'000;
    DownloadManager::noteEstimate(item, 11000);
    check(DownloadManager::formatEta(item).isEmpty(), "after 10 s, but with a jumpy estimate, none: " + DownloadManager::formatEta(item));
    item.bytesDone = 42'000'000;
    DownloadManager::noteEstimate(item, 12000);
    check(DownloadManager::formatEta(item) == "15 s left", "two close estimates after 10 s show one: " + DownloadManager::formatEta(item));
    item.bytesPerSecond = 0;
    DownloadManager::noteEstimate(item, 20000);
    check(DownloadManager::formatEta(item).isEmpty(), "a stalled download drops its estimate");
}
// Per-file download: the details page offers the chosen GGUF variant on its own.
void variantDownloadChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models/discover"] = json(QJsonArray{QJsonObject{{"repo_id", "org/Chat-GGUF"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}}}});
    fixture.routes["/models/sizes"] = "{}";
    fixture.routes["/training/telemetry"] = json(QJsonObject{{"accelerator", "SYSTEM"}, {"kind", "unified memory"}, {"total_bytes", 8e9}, {"used_bytes", 5e9}});
    fixture.routes["/models/hub-detail"] = json(QJsonObject{
        {"repo_id", "org/Chat-GGUF"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}}, {"parameters", 6e8}, {"total_bytes", 1.6e9},
        {"files", QJsonArray{QJsonObject{{"path", "Chat-BF16.gguf"}, {"size_bytes", 1.2e9}}, QJsonObject{{"path", "Chat-Q4_K_M.gguf"}, {"size_bytes", 4.2e8}}}}});
    fixture.routes["/models/pull"] = json(QJsonObject{{"id", "job1"}});
    fixture.codes["/models/pull"] = 202;
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "running"}, {"progress", 10}, {"bytes_done", 4.2e7}, {"bytes_total", 4.2e8}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    hub.revealRepository("org/Chat-GGUF");
    check(waitFor([&hub] { auto *w = hub.findChild<QComboBox *>("hubEstimateWeight"); return w && w->count() == 3; }), "details list the weight variants");
    auto *weight = hub.findChild<QComboBox *>("hubEstimateWeight");
    auto *variant = hub.findChild<QPushButton *>("hubDownloadVariant");
    check(variant && variant->isVisibleTo(&hub), "a GGUF variant can be downloaded on its own");
    if (!weight || !variant) return;
    weight->setCurrentIndex(0);
    check(!variant->isVisibleTo(&hub), "the FP16 estimate is not a file to download");
    weight->setCurrentIndex(weight->findText("Q4_K_M", Qt::MatchStartsWith));
    check(variant->isVisibleTo(&hub) && variant->isEnabled(), "choosing a variant offers it again");
    QString confirmText;
    QTimer::singleShot(80, [&confirmText] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        for (auto *label : dialog->findChildren<QLabel *>()) confirmText += label->text() + "\n";
        for (auto *button : dialog->findChildren<QPushButton *>()) if (button->text() == "Download variant") button->click();
    });
    variant->click();
    check(confirmText.contains("Chat-Q4_K_M.gguf") && confirmText.contains("replaces"), "the confirmation names the file and says it replaces another variant: " + confirmText);
    check(waitFor([&fixture] { return fixture.requests.contains("POST /models/pull"); }), "the download starts");
    const auto body = QJsonDocument::fromJson(fixture.bodies.value("/models/pull")).object();
    check(body.value("ref").toString() == "org/Chat-GGUF" && body.value("file").toString() == "Chat-Q4_K_M.gguf",
          "only the chosen file is requested: " + QString::fromUtf8(fixture.bodies.value("/models/pull")));
    check(waitFor([&hub] {   // the details page may have been rebuilt: look at every live copy
              for (auto *button : hub.findChildren<QPushButton *>("hubDownloadVariant")) if (button->isVisibleTo(&hub) && button->isEnabled()) return false;
              return true; }), "a downloading model offers no second download");
    if (auto *cancel = hub.findChild<QPushButton *>("hubDetailCancelDownload")) cancel->click();
    pump(100);
}
void capture(QWidget *widget, const QString &name);
// Adapters are never offered as models: the tab that lists them, their downloads, Library and the pickers.
QJsonObject hubFile(const QString &path, double size) { return {{"path", path}, {"size_bytes", size}}; }

void adapterNameChecks() {
    for (const QString name : {"v2/lora/Qwen4-Heretic-v2-LoRA.gguf", "adapter.gguf", "x-lora-f16.gguf", "x-LoRA-unmerged-f16.gguf", "adapters/x.gguf"})
        check(ModelFacts::isAdapterFile(name) && !ModelFacts::isVariantFile(name), "an adapter is not a weight variant: " + name);
    for (const QString name : {"m-Q4_K_M.gguf", "foo-lora-Q4_K_M.gguf", "foo-lora-IQ3_S.gguf", "foo-lora-merged-f16.gguf", "Explorah-f16.gguf", "Qwen4-35B-BF16.gguf"})
        check(!ModelFacts::isAdapterFile(name) && ModelFacts::isVariantFile(name), "a model stays a weight variant: " + name);
}

void adapterVariantChecks() {
    check(ModelFacts::preferredVariant({{"x-lora-Q8_0.gguf", 2e8}, {"m-Q8_0.gguf", 4e9}, {"m-Q5_K_M.gguf", 3e9}}) == 2, "a small file that mentions a LoRA is never the default");
    check(ModelFacts::preferredVariant({{"x-lora-Q8_0.gguf", 2e8}, {"x-lora-Q5_K_M.gguf", 1e8}}) == 1, "when every file mentions one, the smallest is");
}

void adapterDownloadChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/adapters/pull"] = json(QJsonObject{{"id", "job1"}});
    fixture.codes["/adapters/pull"] = 202;
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "error"}, {"error", "Connection lost"}});
    fixture.routes["/models/partials"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    const auto failed = [](DownloadManager &manager) {
        return waitFor([&manager] { const auto *item = manager.find("a/b"); return item && item->state == DownloadManager::State::Failed; });
    };
    {
        DownloadManager manager;
        manager.clearHistory();
        manager.setBackendClient(&client);
        manager.enqueueAdapter("a/b", "org/base");
        check(failed(manager), "an adapter download reports its failure");
        const auto body = QJsonDocument::fromJson(fixture.bodies.value("/adapters/pull")).object();
        check(body == QJsonObject{{"repo", "a/b"}, {"base_model", "org/base"}}, "the adapter and its model are requested");
        DownloadsPanel panel(&manager);
        panel.show();
        pump();
        bool named = false;
        for (auto *label : panel.findChildren<QLabel *>()) named |= label->text().startsWith("Adapter for base") || label->accessibleName().startsWith("Adapter for base");
        check(named, "Downloads says it is an adapter, and for which model");
    }
    DownloadManager restarted;   // reads the saved history
    restarted.setBackendClient(&client);
    fixture.requests.clear();
    restarted.retry("a/b");
    check(failed(restarted) && fixture.requests.contains("POST /adapters/pull") && !fixture.requests.contains("POST /models/pull"),
          "after a restart, Retry still downloads it as an adapter: " + fixture.requests.join(", "));
    restarted.clearHistory();
    QSettings().setValue("downloads/history", R"([{"repo":"org/old","state":"done"}])");
    DownloadManager old;
    check(old.find("org/old") && old.find("org/old")->adapterBase.isEmpty(), "history from before adapters loads as models");
    old.clearHistory();
}

void adapterTabChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models/discover"] = json(QJsonArray{
        QJsonObject{{"repo_id", "org/Base"}, {"pipeline_tag", "text-generation"}},
        QJsonObject{{"repo_id", "a/Tuned"}, {"pipeline_tag", "text-generation"}, {"adapter_for", "org/Base"}, {"adapter_kind", "peft"}}});
    fixture.routes["/models/sizes"] = "{}";
    fixture.routes["/training/telemetry"] = "{}";
    fixture.routes["/models/partials"] = "[]";
    fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", "org/Base"}, {"pipeline_tag", "text-generation"}, {"total_bytes", 1e9}, {"file_count", 2},
        {"files", QJsonArray{hubFile("lora/x-lora.gguf", 2e8), hubFile("m-00001-of-00002.gguf", 9e9)}}});
    const auto gguf = [](const QString &path, double size) { return QJsonObject{{"path", path}, {"size_bytes", size}, {"downloaded", false}, {"adapter_id", ""}}; };
    const auto row = [](const QString &repo, const QString &kind, const QJsonValue &size, bool downloaded = false, const QJsonArray &files = {}) {
        return QJsonObject{{"repo_id", repo}, {"kind", kind}, {"size_bytes", size}, {"downloads", 3578}, {"likes", 1}, {"gated", false},
                           {"downloaded", downloaded}, {"adapter_id", downloaded ? "hub-1" : ""}, {"files", files}};
    };
    const auto page = [&](const QJsonArray &rows, const QJsonValue &next, bool baseLocal) {
        return json(QJsonObject{{"base", "org/Base"}, {"base_downloaded", baseLocal}, {"base_bytes", baseLocal ? QJsonValue() : QJsonValue(1.5e9)},
                                {"in_repo", QJsonArray{QJsonObject{{"path", "lora/x-lora.gguf"}, {"size_bytes", 2e8}, {"kind", "gguf"}, {"downloaded", false}, {"adapter_id", ""}}}},
                                {"adapters", rows}, {"next_offset", next}});
    };
    fixture.routes["/adapters/hub"] = page({row("a/Safe", "peft", 1.8e7), row("a/Mine", "peft", 5e6, true), row("a/Gguf", "gguf", {}, false, {gguf("g-lora-f16.gguf", 3e8)}), row("a/Pickle", "pickle", {}),
                                            row("a/Both", "peft", 1e7, false, {gguf("both-lora-f16.gguf", 4e8)}),
                                            row("a/Many", "gguf", {}, false, {gguf("one/x-lora.gguf", 1e8), gguf("two/x-lora.gguf", 2e8)})}, 12, false);
    fixture.routes["/adapters/pull"] = json(QJsonObject{{"id", "job1"}});
    fixture.codes["/adapters/pull"] = 202;
    fixture.routes["/models/pull"] = json(QJsonObject{{"id", "job1"}});
    fixture.codes["/models/pull"] = 202;
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "running"}, {"progress", 30}, {"bytes_done", 3e6}, {"bytes_total", 1e7}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.downloads()->clearHistory();
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    const auto badge = [&hub](const QString &repo) { return cardTexts(hub, repo).join(" | "); };
    check(waitFor([&] { return badge("a/Tuned").contains("Adapter for Base"); }), "a search result that is an adapter says for which model: " + badge("a/Tuned"));
    check(!badge("org/Base").contains("Adapter"), "a model's row has no adapter badge");

    hub.revealRepository("org/Base");
    const auto tabs = [&hub] { return hub.findChild<QTabWidget *>("hubDetailTabs"); };
    pump(300);   // the fresh reply rebuilds the page
    auto *weight = hub.findChild<QComboBox *>("hubEstimateWeight");
    check(weight && weight->count() == 1, "a repository whose only single file is a LoRA offers no weight variant");
    QStringList names;
    for (int i = 0; tabs() && i < tabs()->count(); ++i) names << tabs()->tabText(i);
    check(names == QStringList{"Overview", "Files and variants", "Specifications", "Evaluations", "Adapters", "Similar models"}, "the page has an Adapters tab: " + names.join(", "));
    check(!fixture.requests.contains("GET /adapters/hub"), "adapters are looked up only when the tab is opened");
    if (!tabs()) return;
    tabs()->setCurrentIndex(names.indexOf("Adapters"));
    auto *tab = hub.findChild<AdaptersTab *>();
    const auto rows = [&hub] {
        QHash<QString, QFrame *> found;
        for (auto *frame : hub.findChildren<QFrame *>("hubAdapterRow")) if (frame->isVisibleTo(&hub)) found.insert(frame->property("repo").toString(), frame);
        return found;
    };
    const auto texts = [&rows](const QString &repo) {
        QStringList out;
        if (auto *frame = rows().value(repo)) for (auto *label : frame->findChildren<QLabel *>()) if (!label->isHidden()) out << (label->accessibleName().isEmpty() ? label->text() : label->accessibleName());
        return out.join(" | ");
    };
    const auto action = [&rows](const QString &repo) { auto *frame = rows().value(repo); return frame ? frame->findChild<QPushButton *>("hubAdapterAction") : nullptr; };
    const auto ggufAction = [&rows](const QString &repo) { auto *frame = rows().value(repo); return frame ? frame->findChild<QPushButton *>("hubGgufAction") : nullptr; };
    const auto wording = [](QPushButton *button) { return button ? button->text() : QString("no button"); };
    check(tab && waitFor([&] { return rows().size() == 7; }), "the tab lists the repository's own adapter and the Hub's");
    if (!tab || rows().size() != 7) return;
    const auto heading = tab->findChild<QLabel *>("hubAdaptersTitle");
    const auto intro = tab->findChild<QLabel *>("hubAdaptersIntro");
    check(heading && heading->text() == "Adapters for Base" && intro && intro->text() == "Small add-ons that change this model. They need it to run.", "the tab says what adapters are");
    check(texts("a/Safe").contains("Adapter") && texts("a/Safe").contains("3.6k downloads") && texts("a/Safe").contains("18"), "a row has its badge, size and downloads: " + texts("a/Safe"));
    check(action("a/Safe") && action("a/Safe")->text() == "Download" && action("a/Safe")->isEnabled(), "a standard adapter can be downloaded");
    check(action("a/Mine") && action("a/Mine")->text() == "Downloaded", "a downloaded adapter says so");
    check(!action("a/Gguf") && wording(ggufAction("a/Gguf")) == "Download" && texts("a/Gguf").contains("GGUF") && texts("a/Gguf").contains(ModelCard::formatBytes(3e8)),
          "a GGUF adapter can be downloaded: " + wording(ggufAction("a/Gguf")) + " | " + texts("a/Gguf"));
    check(wording(action("a/Both")) == "Download" && wording(ggufAction("a/Both")) == "Download GGUF" && texts("a/Both").contains("Safetensors, GGUF"),
          "a repository with both formats offers both: " + wording(ggufAction("a/Both")) + " | " + texts("a/Both"));
    check(wording(ggufAction("a/Many")) == "Choose file…" && texts("a/Many").contains("2 GGUF files"), "several files are a choice: " + texts("a/Many"));
    check(!action("a/Pickle") && texts("a/Pickle").contains("Only safetensors adapters are supported"), "a pickle adapter is refused: " + texts("a/Pickle"));
    check(wording(ggufAction("lora/x-lora.gguf")) == "Download" && rows().value("lora/x-lora.gguf")->y() < rows().value("a/Safe")->y(),
          "the repository's own adapter comes first");
    QStringList opened;
    QObject::connect(&hub, &ModelHubPanel::adapterInLibraryRequested, &hub, [&opened](const QString &id) { opened << id; });
    action("a/Mine")->click();
    check(opened == QStringList{"hub-1"}, "Downloaded opens the adapter in Library");
    capture(&hub, "adapters-tab");

    const auto more = [&hub, tab]() -> QPushButton * {   // the list is rebuilt: only the live button counts
        for (auto *button : tab->findChildren<QPushButton *>("hubAdaptersMore")) if (button->isVisibleTo(&hub)) return button;
        return nullptr;
    };
    check(more(), "Show more is offered while the Hub has more");
    fixture.routes["/adapters/hub"] = page({row("a/Safe", "peft", 1.8e7), row("a/Next", "peft", 1e6)}, QJsonValue(), false);
    if (more()) more()->click();
    check(waitFor([&] { return rows().size() == 8 && !more(); }) && fixture.targets.last().contains("offset=12"), "Show more adds the next page once, without duplicates");

    const auto answer = [](const QString &button, QString *text) {
        QTimer::singleShot(80, [button, text] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            for (auto *label : dialog->findChildren<QLabel *>()) *text += label->text() + "\n";
            for (auto *candidate : dialog->findChildren<QPushButton *>()) if (candidate->text() == button) { candidate->click(); return; }
            dialog->reject();
        });
    };
    QString said;
    answer("Cancel", &said);
    action("a/Safe")->click();
    check(hub.downloads()->pendingCount() == 0 && said.contains("org/Base") && said.contains("1.5"), "a missing model is named with its size, and Cancel downloads nothing: " + said);
    answer("Adapter only", &said);
    action("a/Safe")->click();
    check(hub.downloads()->pendingCount() == 1 && hub.downloads()->isPending("a/Safe"), "Adapter only leaves the model out");
    check(waitFor([&] { return action("a/Safe") && !action("a/Safe")->isEnabled() && action("a/Safe")->text().contains("30%"); }), "a downloading adapter shows its progress and cannot start twice");
    said.clear();
    answer("Download both", &said);
    action("a/Next")->click();
    QStringList order;
    for (const auto &item : hub.downloads()->pending()) order << item.repo + ":" + item.adapterBase;
    check(order == QStringList{"a/Safe:org/Base", "org/Base:", "a/Next:org/Base"}, "Download both queues the model before the adapter: " + order.join(", "));
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "done"}, {"progress", 100}});
    QStringList models;
    QObject::connect(&hub, &ModelHubPanel::modelsChanged, &hub, [&models] { models << "changed"; });
    check(waitFor([&] { return action("a/Safe") && action("a/Safe")->text() == "Downloaded"; }), "a finished adapter turns into Downloaded");
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }) && models.size() == 1, "only the finished model changes the model list");

    // GGUF files: each is an adapter of its own, and never asks for the original weights.
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "running"}, {"progress", 40}});
    said.clear();
    answer("Download adapter", &said);
    ggufAction("a/Both")->click();
    check(said.contains("both-lora-f16.gguf") && said.contains("It works with GGUF versions of org/Base. You do not have one yet") && !said.contains("original weights"),
          "a GGUF download says what it works with: " + said);
    check(waitFor([&] { return wording(ggufAction("a/Both")).contains("40%"); }) && wording(action("a/Both")) == "Download" && !action("a/Both")->isEnabled(),
          "progress shows on the right button: " + wording(ggufAction("a/Both")) + " / " + wording(action("a/Both")));
    const auto sent = QJsonDocument::fromJson(fixture.bodies.value("/adapters/pull")).object();
    check(sent == QJsonObject{{"repo", "a/Both"}, {"base_model", "org/Base"}, {"file", "both-lora-f16.gguf"}}, "that file is asked for");
    fixture.routes["/adapters"] = json(QJsonArray{QJsonObject{{"id", "hub-both"}, {"meta", QJsonObject{{"format", "gguf"},
        {"hub", QJsonObject{{"repo", "a/both"}, {"file", "both-lora-f16.gguf"}}}}}}});
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "done"}, {"progress", 100}});
    check(waitFor([&] { return wording(ggufAction("a/Both")) == "GGUF downloaded"; }) && wording(action("a/Both")) == "Download",
          "the finished file is marked, the standard adapter is not: " + wording(ggufAction("a/Both")));
    opened.clear();
    ggufAction("a/Both")->click();
    check(opened == QStringList{"hub-both"}, "it opens that adapter in Library: " + opened.join(", "));
    QStringList choices;
    QTimer::singleShot(80, [&choices] {   // the file choice, then the confirmation
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *list = dialog ? dialog->findChild<QListWidget *>("choiceList") : nullptr;
        if (!list) { if (dialog) dialog->reject(); return; }
        for (int i = 0; i < list->count(); ++i) choices << list->item(i)->text();
        list->setCurrentRow(1);
        QTimer::singleShot(80, [] {
            auto *confirm = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!confirm) return;
            for (auto *candidate : confirm->findChildren<QPushButton *>()) if (candidate->text() == "Download adapter") { candidate->click(); return; }
            confirm->reject();
        });
        dialog->accept();
    });
    ggufAction("a/Many")->click();
    check(choices.size() == 2 && choices.value(1).contains("two/x-lora.gguf") && choices.value(1).contains(ModelCard::formatBytes(2e8)), "the choice lists each file with its size: " + choices.join(", "));
    check(waitFor([&] { return QJsonDocument::fromJson(fixture.bodies.value("/adapters/pull")).object().value("file") == "two/x-lora.gguf"; }), "the chosen file is downloaded");
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }), "it finishes");
    // Library changed meanwhile: the tab catches up when it is shown again, and knows each adapter's id.
    const auto installed = [&fixture](const QStringList &repos) {
        QJsonArray list;
        for (const auto &repo : repos) list << QJsonObject{{"id", "hub-" + repo.section('/', -1)}, {"meta", QJsonObject{{"hub", QJsonObject{{"repo", repo}}}}}};
        fixture.routes["/adapters"] = json(list);
    };
    installed({"a/Safe"});
    hub.hide();
    hub.show();
    check(waitFor([&] { return wording(action("a/Mine")) == "Download" && wording(action("a/Safe")) == "Downloaded"; }), "an adapter deleted in Library can be downloaded again");
    opened.clear();
    if (action("a/Safe")) action("a/Safe")->click();
    check(opened == QStringList{"hub-Safe"}, "a new adapter opens by its id: " + opened.join(", "));
    // One GGUF file of the model does not make it ready for adapters.
    fixture.routes["/adapters/hub"] = page({row("a/Late", "peft", 1e6)}, QJsonValue(), false);
    tab->load("org/Base");
    check(waitFor([&] { return action("a/Late") != nullptr; }), "the list reloads");
    hub.downloads()->enqueue("org/Base", "m-Q4_K_M.gguf");
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }), "one file of the model finishes");
    said.clear();
    answer("Cancel", &said);
    if (action("a/Late")) action("a/Late")->click();
    check(said.contains("original weights of org/Base"), "the original weights are still asked for: " + said);
    check(said.contains("A GGUF version also works for Llama, Mistral, Qwen 2 and 3, Gemma 2 and 3, and Phi-3 models."), "and says when a GGUF version would do: " + said);
    // With a GGUF version it can be converted for, nothing else is needed.
    auto converts = QJsonDocument::fromJson(page({row("a/Late", "peft", 1e6)}, QJsonValue(), false)).object();
    converts["base_gguf"] = converts["base_gguf_converts"] = true;
    const auto before = fixture.routes["/adapters/hub"];
    fixture.routes["/adapters/hub"] = json(converts);
    hub.downloads()->enqueue("org/Base", "m-Q4_K_M.gguf");   // the open list has to notice it
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }), "a GGUF version finishes");
    pump(200);
    said.clear();
    answer("Download both", &said);
    if (action("a/Late")) action("a/Late")->click();
    pump(200);
    check(said.contains("It should run on your GGUF version of org/Base. A few adapters need the original weights instead.") && hub.downloads()->pendingCount() == 0,
          "with a GGUF version the adapter is enough: " + said);
    fixture.routes["/adapters/hub"] = before;
    tab->load("org/Base");
    check(waitFor([&] { return action("a/Late") != nullptr; }), "the list reloads again");
    // While that file is still downloading the whole repository cannot be queued, so it is not offered.
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "running"}, {"progress", 30}});
    hub.downloads()->enqueue("org/Base", "m-Q4_K_M.gguf");
    said.clear();
    answer("Download both", &said);
    if (action("a/Late")) action("a/Late")->click();
    check(said.contains("once it has finished") && hub.downloads()->pendingCount() == 1, "Download both is not offered while a file of the model downloads: " + said);
    answer("Adapter only", &said);
    if (action("a/Late")) action("a/Late")->click();
    check(hub.downloads()->isPending("a/Late"), "the adapter alone can still be queued");
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "done"}, {"progress", 100}});
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }), "both finish");

    // An adapter's own page: what it is for, and its download goes to the adapter store.
    fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", "a/Tuned"}, {"pipeline_tag", "text-generation"}, {"adapter_for", "org/Base"}, {"adapter_kind", "peft"},
        {"files", QJsonArray{hubFile("adapter_model.safetensors", 1.8e7), hubFile("merged-Q4_K_M.gguf", 4e8)}}, {"file_count", 2}});
    fixture.routes["/adapters/hub"] = page({}, QJsonValue(), true);
    hub.revealRepository("a/Tuned");
    pump(300);
    auto *link = hub.findChild<QPushButton *>("hubAdapterFor");
    auto *download = hub.findChild<QPushButton *>("hubDownloadModel");
    weight = hub.findChild<QComboBox *>("hubEstimateWeight");
    check(link && link->isVisibleTo(&hub) && link->text() == "Adapter for Base", "an adapter's page names its model");
    check(weight && weight->count() == 2 && weight->currentIndex() == 0 && weight->currentText() == "Adapter", "its download starts from the adapter, not from a merged model in the repository");
    check(download && download->isVisibleTo(&hub) && download->text() == "Download adapter", "its action downloads the adapter: " + (download ? download->text() : QString()));
    names.clear();
    for (int i = 0; tabs() && i < tabs()->count(); ++i) names << tabs()->tabText(i);
    check(!names.contains("Adapters"), "an adapter's page has no Adapters tab of its own");
    fixture.requests.clear();
    said.clear();
    const auto accept = [&] { answer("Download adapter", &said); };
    QTimer waiter;   // the page asks whether the model is here before it opens the dialog
    waiter.setInterval(30);
    QObject::connect(&waiter, &QTimer::timeout, &waiter, [&] { if (QApplication::activeModalWidget()) { waiter.stop(); accept(); } });
    waiter.start();
    installed({"a/Tuned"});   // what the store holds once the download is done
    if (download) download->click();
    check(waitFor([&] { return fixture.requests.contains("POST /adapters/pull"); }) && !fixture.requests.contains("POST /models/pull"), "the page downloads it as an adapter");
    check(waitFor([&] { return download->text() == "Open in Library"; }), "once downloaded the page opens it in Library: " + download->text());
    pump(200);
    opened.clear();
    download->click();
    check(opened == QStringList{"hub-Tuned"}, "by its id: " + opened.join(", "));
    installed({});
    hub.hide();
    hub.show();
    check(waitFor([&] { return download->text() == "Download adapter"; }), "deleted in Library, its page offers it again: " + download->text());
    if (link) link->click();
    pump(60);
    check(fixture.targets.last().contains("org") || fixture.targets.filter("hub-detail").last().contains("org"), "the badge opens the model");

    // The page of a repository with GGUF adapters: beside the standard one, or alone.
    const auto ggufPage = [&](const QString &repo, const QString &kind, const QJsonArray &files) {
        fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", repo}, {"adapter_for", "org/Base"}, {"adapter_kind", kind}, {"adapter_files", files},
            {"files", QJsonArray{hubFile("both-lora-f16.gguf", 4e8)}}, {"file_count", 1}});
        hub.revealRepository(repo);
        pump(300);
        QStringList shown;
        for (const char *name : {"hubDownloadModel", "hubDownloadGguf"})
            if (auto *button = hub.findChild<QPushButton *>(name); button && button->isVisibleTo(&hub)) shown << button->text();
        return shown.join(" | ");
    };
    installed({});
    QString buttons = ggufPage("a/Both", "peft", {gguf("both-lora-f16.gguf", 4e8)});
    check(buttons == "Download adapter | Download GGUF", "its page offers both formats: " + buttons);
    buttons = ggufPage("a/Gguf", "gguf", {gguf("both-lora-f16.gguf", 4e8)});
    check(buttons == "Download adapter", "a GGUF-only page has one download: " + buttons);
    buttons = ggufPage("a/Many", "gguf", {gguf("a-lora.gguf", 4e8), gguf("b-lora.gguf", 4e8)});
    check(buttons == "Choose GGUF file…", "several files are a choice there too: " + buttons);

    // An adapter inside a model's own repository is not the model.
    fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", "org/Fresh"}, {"files", QJsonArray{hubFile("lora/x-lora.gguf", 2e8)}}, {"total_bytes", 1e9}, {"file_count", 1}});
    fixture.routes["/adapters/hub"] = page({}, QJsonValue(), false);
    hub.revealRepository("org/Fresh");
    pump(300);
    if (!tabs()) return;
    tabs()->setCurrentIndex(4);
    check(waitFor([&] { return ggufAction("lora/x-lora.gguf") != nullptr; }), "a model's page lists the adapter in its repository");
    answer("Download adapter", &said);
    if (auto *own = ggufAction("lora/x-lora.gguf")) own->click();
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }) && QJsonDocument::fromJson(fixture.bodies.value("/adapters/pull")).object().value("repo") == "org/Fresh",
          "it can be downloaded");
    pump(200);
    auto *modelAction = hub.findChild<QPushButton *>("hubDownloadModel");
    check(modelAction && modelAction->text() == "Download repository", "which does not make the model downloaded: " + wording(modelAction));

    // Nor does it make a model that is here look incomplete, also when the panel is shown again meanwhile.
    fixture.routes["/models"] = json(QJsonArray{model("huggingface:org--Fresh", "Fresh", "huggingface", "org/Fresh", "/cache/fresh")});
    hub.hide();
    hub.show();
    check(waitFor([&] { return wording(modelAction) == "Load in Conversation"; }), "the model is here: " + wording(modelAction));
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "running"}, {"progress", 40}});
    hub.downloads()->enqueueAdapter("org/Fresh", "org/Base", "lora/x-lora.gguf");
    fixture.requests.clear();
    hub.hide();
    hub.show();
    check(waitFor([&] { return fixture.requests.contains("GET /models"); }), "the panel reads the Library again");
    pump(200);
    check(wording(modelAction) == "Load in Conversation", "an adapter downloading from its repository leaves the model usable: " + wording(modelAction));
    fixture.routes["/models/pull/job1"] = json(QJsonObject{{"status", "done"}, {"progress", 100}});
    check(waitFor([&] { return hub.downloads()->pendingCount() == 0; }), "that adapter finishes");
    // Deleting the original weights does not stop GGUF adapters: they run on any GGUF model they fit.
    fixture.routes["/adapters"] = json(QJsonArray{QJsonObject{{"id", "a"}, {"base_model", "org/Fresh"}, {"meta", QJsonObject{{"format", "gguf"}}}}});
    said.clear();
    answer("Cancel", &said);
    for (auto *button : hub.findChildren<QPushButton *>("destructiveBtn")) if (button->text() == "Delete from this computer") button->click();
    waitFor([&] { return !said.isEmpty(); });
    check(said.contains("org/Fresh") && !said.contains("will stop working"), "deleting the model does not count its GGUF adapters: " + said);
    fixture.routes["/models"] = "[]";
    fixture.routes["/adapters"] = "[]";

    // Nothing found, and a failure that can be retried.
    fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", "org/Lonely"}, {"files", QJsonArray{}}});
    fixture.routes["/adapters/hub"] = json(QJsonObject{{"base", "org/Lonely"}, {"base_downloaded", true}, {"in_repo", QJsonArray{}}, {"adapters", QJsonArray{}}, {"next_offset", QJsonValue()}});
    hub.revealRepository("org/Lonely");
    pump(300);
    if (!tabs()) return;
    tabs()->setCurrentIndex(4);
    const auto note = [&hub] { for (auto *label : hub.findChildren<QLabel *>("hubAdaptersNote")) if (label->isVisibleTo(&hub)) return label->text(); return QString(); };
    check(waitFor([&] { return note() == "No adapters for this model were found on the Hub."; }), "a model without adapters says so: " + note());
    fixture.routes["/adapters/hub"] = json(QJsonObject{{"detail", "Could not reach the Hugging Face Hub"}});
    fixture.codes["/adapters/hub"] = 502;
    hub.revealRepository("org/Offline");
    pump(300);
    tabs()->setCurrentIndex(4);
    auto retry = [&hub] { return hub.findChild<QPushButton *>("hubAdaptersRetry"); };
    check(waitFor([&] { return retry() && retry()->isVisibleTo(&hub) && note().contains("Could not reach"); }), "a failure explains itself and offers Retry: " + note());
    fixture.codes.remove("/adapters/hub");
    fixture.routes["/adapters/hub"] = page({row("a/Safe", "peft", 1.8e7)}, QJsonValue(), true);
    if (retry()) retry()->click();
    check(waitFor([&] { return rows().contains("a/Safe"); }), "Retry loads the list");
    hub.downloads()->clearHistory();
}

void adapterLibraryChecks() {
    const auto broken = [] {
        auto entry = model("huggingface:q--lora", "Qwen4-LoRA", "huggingface", "q/lora", "/cache/models--q--lora/snapshots/1", false, "GGUF");
        entry["adapter_only"] = true;
        return entry;
    }();
    const QJsonArray models{broken, model("huggingface:a--Smol", "Smol", "huggingface", "a/Smol", "/cache/models--a--Smol/snapshots/1")};
    const auto entries = ModelLabels::entries(models);
    check(entries.size() == 1 && entries.first().label == "Smol", "the pickers leave out an adapter registered as a model");
    const auto found = SearchItems::models(models);
    check(found.size() == 1 && found.first().title == "Smol", "so does the title-bar search");
    LibraryPanel library(new ModelsPanel);
    library.resize(1100, 720);
    library.show();
    library.setSectionData("models", models);
    library.showSection("models", "huggingface:q--lora");
    pump();
    auto *detail = library.findChild<QWidget *>("libraryDetail");
    const auto texts = [&library] {
        QStringList out;
        for (auto *label : library.findChildren<QLabel *>()) if (label->isVisibleTo(&library)) out << QString(label->text()).remove(QChar(0x200b)) << label->accessibleName();
        return out.join(" | ");
    };
    const auto button = [&detail](const QString &text) -> QPushButton * {
        for (auto *candidate : detail->findChildren<QPushButton *>()) if (candidate->text() == text && !candidate->isHidden()) return candidate;
        return nullptr;
    };
    if (!detail) { check(false, "Library has a detail pane"); return; }
    QString status;
    if (auto *list = library.findChild<QTreeWidget *>())
        for (auto *item : list->findItems("Qwen4-LoRA", Qt::MatchExactly)) status = item->text(1) + " / " + item->text(4);
    check(status == "Adapter / Can't load" && texts().contains("Adapter, not a model"), "Library says it is an adapter: " + status + " | " + texts());
    check(!texts().contains("Transformers |"), "an adapter names no engine");
    capture(&library, "library-adapter-only");
    check(!button("Load") && !button("New chat"), "it cannot be loaded or chatted with");
    auto *remove = detail->findChild<QAction *>("libraryDelete");
    check(remove && remove->isVisible(), "it can still be deleted");
    library.setSectionData("adapters", QJsonArray{QJsonObject{{"id", "hub-1"}, {"name", "Tuned"}, {"base_model", "org/Base"}, {"path", "/x"}, {"rank", 8},
        {"meta", QJsonObject{{"hub", QJsonObject{{"repo", "a/Tuned"}, {"config_base", "unsloth/base-4bit"}}}, {"base_available", false}}}}});
    library.showSection("adapters", "hub-1");
    pump();
    check(texts().contains("From Hugging Face · a/Tuned"), "a Hub adapter says where it came from: " + texts());
    check(texts().contains("Works with GGUF models of Base. Its original weights are not on this computer.") && button("Activate") && button("Activate")->isEnabled(),
          "without its original weights it can still be used with a GGUF model: " + texts());
    if (auto *list = library.findChild<QTreeWidget *>())
        for (auto *item : list->findItems("Tuned", Qt::MatchExactly)) status = item->text(4);
    check(status == "Ready", "so it is Ready: " + status);
    check(texts().contains("Made with") && texts().contains("unsloth/base-4bit"), "a different base in its own file is shown");
    auto *findBase = detail->findChild<QAction *>("libraryFindBase");
    check(findBase && findBase->isVisible(), "it offers Find base model");
    library.setSectionData("adapters", QJsonArray{QJsonObject{{"id", "hub-2"}, {"name", "Dora"}, {"base_model", "org/Base"}, {"path", "/x"}, {"rank", 8},
        {"meta", QJsonObject{{"hub", QJsonObject{{"repo", "a/Dora"}}}, {"base_available", false}, {"convertible", false}}}}});
    library.showSection("adapters", "hub-2");
    pump();
    if (auto *list = library.findChild<QTreeWidget *>())
        for (auto *item : list->findItems("Dora", Qt::MatchExactly)) status = item->text(4);
    check(status == "Needs base" && texts().contains("Needs the original weights of org/Base, which are not on this computer."),
          "one that cannot be converted needs its base: " + status + " | " + texts());
    capture(&library, "library-hub-adapter");
}

// A GGUF adapter asks which model to use it with, in Library and in Conversation.
// Chat chooses the engine before a model is loaded, and an engine picked for one model does not follow to the next.
void chatEngineChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = json(QJsonArray{model("local:tiny", "Tiny Q4", "local", "tiny.gguf", "/m/tiny.gguf"),
                                                model("huggingface:org--Base", "Base", "huggingface", "org/Base", "/m/base")});
    const auto loadedAs = [&fixture](const QString &engine, const QString &path) {
        fixture.routes["/inference/load"] = json(QJsonObject{{"engine", QJsonObject{{"name", engine}}}, {"loaded_model", path}});
    };
    fixture.routes["/inference/status"] = json(QJsonObject{{"engine", QJsonValue()}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ChatPanel chat;
    chat.resize(1100, 760);
    chat.setBackendClient(&client);
    chat.show();
    auto *picker = chat.findChild<ModelPicker *>("conversationModelPicker");
    if (!picker) { check(false, "Chat has a model picker"); return; }
    check(waitFor([picker] { return picker->count() == 2 && picker->isEnabled(); }), "the models are listed");
    int loads = 0;
    QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&loads] { ++loads; });
    const auto posted = [&fixture] { return QJsonDocument::fromJson(fixture.bodies.value("/inference/load")).object(); };

    picker->showPopup();
    pump(60);
    auto *row = picker->popup()->findChild<QPushButton *>("modelPickerEngine");
    check(row && row->isVisible() && row->text() == "Engine: Automatic", "with no model loaded the list offers the engine: " + (row ? row->text() : QString()));
    capture(picker->popup(), "chat-model-picker-engine");
    if (row) row->click();
    pump(40);
    auto *menu = row ? row->findChild<QMenu *>("modelPickerEngines") : nullptr;
    QStringList names;
    if (menu) for (auto *action : menu->actions()) names << action->text();
    check(names == QStringList{"Automatic", "vLLM", "llama.cpp", "PyTorch", "Ollama"}, "every engine is there: " + names.join(", "));
    if (menu) { menu->actions().value(2)->trigger(); menu->close(); }
    check(chat.currentEngineName() == "llamacpp" && picker->engine() == "llamacpp" && row->text() == "Engine: llama.cpp", "the choice is kept");
    picker->hidePopup();

    loadedAs("llamacpp", "/m/tiny.gguf");
    emit picker->chosen("local:tiny");
    check(waitFor([&loads] { return loads == 1; }) && posted() == QJsonObject{{"model", "local:tiny"}, {"engine", "llamacpp"}}, "the next load uses it");
    const QString saved = chat.settingsJson();
    loadedAs("torch", "/m/base");
    emit picker->chosen("huggingface:org--Base");
    check(waitFor([&loads] { return loads == 2; }) && posted() == QJsonObject{{"model", "huggingface:org--Base"}} && chat.currentEngineName().isEmpty(),
          "another model goes back to automatic instead of staying on llama.cpp");
    emit picker->chosen("huggingface:org--Base");
    pump(60);
    check(loads == 2, "choosing the loaded model again does nothing");
    chat.setEngineName("vllm");
    loadedAs("vllm", "/m/base");
    emit picker->chosen("huggingface:org--Base");
    check(waitFor([&loads] { return loads == 3; }) && posted().value("engine") == "vllm", "unless another engine was chosen for it");

    // The saved engine belongs to the model it was used for, also after a restart.
    ChatPanel next;
    static_cast<BasePanel &>(next).applySettingsJson(saved);
    next.setBackendClient(&client);
    auto *nextPicker = next.findChild<ModelPicker *>("conversationModelPicker");
    check(waitFor([nextPicker] { return nextPicker->count() == 2 && nextPicker->isEnabled(); }) && next.currentEngineName() == "llamacpp", "the engine is restored");
    int nextLoads = 0;
    QObject::connect(&next, &ChatPanel::modelLoaded, &next, [&nextLoads] { ++nextLoads; });
    loadedAs("torch", "/m/base");
    emit nextPicker->chosen("huggingface:org--Base");
    check(waitFor([&nextLoads] { return nextLoads == 1; }) && !posted().contains("engine"), "and does not block a different model in the next session");
}

// Adapters are switched on and off in Chat itself.
void chatAdapterMenuChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = json(QJsonArray{model("huggingface:org--Base", "Base", "huggingface", "org/Base", "/m/base"),
                                                model("local:base-q4", "Base Q4", "local", "Base-Q4_K_M.gguf", "/m/base-q4.gguf")});
    const auto adapter = [](const QString &id, const QString &name, const QString &status, bool missing) {
        return QJsonObject{{"id", id}, {"name", name}, {"base_model", "org/Base"}, {"status", status}, {"missing", missing}};
    };
    fixture.routes["/adapters"] = json(QJsonArray{adapter("a1", "support-tone", "ready", false), adapter("a2", "gone", "ready", true)});
    fixture.routes["/adapters/a1/models"] = json(QJsonObject{{"base", "org/Base"}, {"original", "ready"}, {"selected", ""}, {"others", 0}, {"reason", ""},
        {"models", QJsonArray{QJsonObject{{"id", "local:base-q4"}, {"name", "Base Q4"}, {"size_mb", 400}, {"same_base", true}}}}});
    const auto status = [](const QString &engine, const QString &path, const QString &active) {
        return json(QJsonObject{{"engine", QJsonObject{{"name", engine}}}, {"loaded_model", path},
                                {"active_adapter", active.isEmpty() ? QJsonValue() : QJsonValue("support-tone")},
                                {"active_adapter_id", active.isEmpty() ? QJsonValue() : QJsonValue(active)}});
    };
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    for (const bool gguf : {false, true}) {
        const QString engine = gguf ? "llamacpp" : "torch", path = gguf ? "/m/base-q4.gguf" : "/m/base", tag = gguf ? " (GGUF)" : " (PyTorch)";
        fixture.routes["/inference/status"] = status(engine, path, {});
        fixture.routes["/inference/adapter"] = status(engine, path, "a1");
        fixture.routes["/inference/load"] = status(engine, path, {});
        ChatPanel chat;
        chat.resize(1100, 760);
        int library = 0, changes = 0;
        QObject::connect(&chat, &ChatPanel::adaptersRequested, &chat, [&library] { ++library; });
        QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&changes] { ++changes; });
        chat.setBackendClient(&client);
        chat.show();
        auto *chip = chat.findChild<QPushButton *>("chatAdapterChip");
        auto *picker = chat.findChild<ModelPicker *>("conversationModelPicker");
        check(waitFor([picker] { return !picker->loadedId().isEmpty() && picker->count() == 2; }), "a model is loaded" + tag);
        const auto open = [&]() -> QMenu * {
            chip->click();
            QMenu *menu = nullptr;
            waitFor([&] { menu = chat.findChild<QMenu *>("chatAdapterMenu"); return menu && menu->isVisible(); });
            return menu;
        };
        auto *menu = open();
        QStringList entries;
        if (menu) for (auto *action : menu->actions()) if (!action->isSeparator()) entries << action->text() + (action->isChecked() ? " ✓" : "");
        check(entries == QStringList{"No adapter ✓", "support-tone · Base", "Manage adapters…"}, "the chip lists the usable adapters" + tag + ": " + entries.join(" | "));
        if (!menu) return;
        if (!gguf) capture(menu, "chat-adapter-menu");
        for (auto *action : menu->actions()) if (action->data().toString() == "a1") action->trigger();
        menu->close();
        check(waitFor([&] { return changes == 1; }) && QJsonDocument::fromJson(fixture.bodies.value("/inference/adapter")).object() ==
              QJsonObject{{"adapter_id", "a1"}, {"model", gguf ? "local:base-q4" : "original"}}, "it goes on the loaded model without a question" + tag);
        check(chip->text() == "support-tone" && library == 0, "the chip names it and Chat stays open" + tag);
        pump(20);
        menu = open();
        QAction *none = menu ? menu->actions().value(0) : nullptr;
        check(none && !none->isChecked(), "the active adapter is the checked one" + tag);
        if (none) none->trigger();
        if (menu) menu->close();
        check(waitFor([&] { return changes == 2; }) && QJsonDocument::fromJson(fixture.bodies.value("/inference/load")).object() ==
              QJsonObject{{"model", path}, {"engine", engine}} && chip->text() == "No adapter" && !picker->loadedId().isEmpty(),
              "No adapter keeps the model loaded, on the same engine" + tag);
        check(chat.currentEngineName().isEmpty(), "and leaves the engine choice alone" + tag);
    }
}

// Models › Downloads lists dataset downloads: running, finished and failed, also after a restart.
void datasetDownloadsPageChecks() {
    QSettings().remove("downloads/datasets");
    QSettings().remove("downloads/history");
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const auto job = [](const QString &id, const QString &repo, const QString &state) {
        QJsonObject value{{"id", id}, {"repo", repo}, {"config", "default"}, {"split", "train"}, {"state", state}, {"bytes_done", 40}, {"bytes_total", 100}};
        if (state == "done") value["dataset"] = QJsonObject{{"id", "d9"}, {"name", "qa"}, {"rows", 1200}};
        if (state == "failed") value["error"] = "Not enough disk space.";
        return json(value);
    };
    fixture.routes["/models/partials"] = "[]";
    fixture.routes["/datasets"] = json(QJsonArray{
        QJsonObject{{"id", "old"}, {"name", "old"}, {"rows", 60}, {"source", "hf:org/earlier/default/train"}, {"created_at", "2026-12-01T10:00:00Z"}},
        QJsonObject{{"id", "mine"}, {"name", "mine"}, {"rows", 5}, {"source", "/home/me/mine.csv"}}});
    fixture.routes["/datasets/hub/pull"] = job("j1", "org/qa", "running");
    fixture.codes["/datasets/hub/pull"] = 202;
    fixture.routes["/datasets/hub/pull/j1"] = job("j1", "org/qa", "running");
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    DownloadManager models;
    models.setBackendClient(&client);
    DatasetDownloads datasets;
    datasets.setBackendClient(&client);
    DownloadsPanel panel(&models);
    panel.setDatasetDownloads(&datasets);
    panel.resize(1000, 700);
    panel.show();
    const auto rows = [](DownloadsPanel &page, const QString &group) {
        QStringList titles;
        for (auto *card : page.findChildren<QFrame *>("hubSurface"))
            if (card->property("downloadGroup").toString() == group && card->isVisibleTo(&page))
                for (auto *row : card->findChildren<QFrame *>("downloadRow"))
                    if (row->isVisibleTo(&page)) titles << row->findChild<QLabel *>("hubValue")->text() + " | " + row->findChild<QLabel *>("hubSmallMeta")->text();
        return titles;
    };
    const auto button = [&panel](const QString &name) -> QPushButton * {
        for (auto *candidate : panel.findChildren<QPushButton *>()) if ((candidate->accessibleName() == name || candidate->text() == name) && candidate->isVisibleTo(&panel)) return candidate;
        return nullptr;
    };
    check(waitFor([&] { return rows(panel, "history") == QStringList{"earlier · train | Dataset · org · 60 rows"}; }),
          "datasets downloaded before are listed, imported files are not: " + rows(panel, "history").join("; "));
    datasets.start(QJsonObject{{"repo", "org/qa"}, {"config", "default"}, {"split", "train"}});
    check(waitFor([&] { return rows(panel, "progress").value(0).startsWith("qa · train | Dataset · org · 40"); }) && datasets.activeCount() == 1,
          "a running dataset download shows its progress: " + rows(panel, "progress").join("; "));
    capture(&panel, "downloads-dataset-running");
    fixture.routes["/datasets/hub/pull/j1"] = job("j1", "org/qa", "failed");
    check(waitFor([&] { return rows(panel, "history").value(0) == "qa · train | Dataset · org · Not enough disk space."; }) && rows(panel, "progress").isEmpty(),
          "a failed one says why: " + rows(panel, "history").join("; "));
    fixture.routes["/datasets/hub/pull"] = job("j2", "org/qa", "running");
    fixture.routes["/datasets/hub/pull/j2"] = job("j2", "org/qa", "done");
    fixture.bodies["/datasets/hub/pull"] = {};
    auto *retry = button("Retry dataset download org/qa");
    if (retry) retry->click();
    check(retry && waitFor([&] { return rows(panel, "history").value(0) == "qa · train | Dataset · org · 1,200 rows"; }) && rows(panel, "history").size() == 2,
          "Retry downloads it again and replaces the row: " + rows(panel, "history").join("; "));
    check(QJsonDocument::fromJson(fixture.bodies.value("/datasets/hub/pull")).object().value("repo") == "org/qa", "with the same choices");
    capture(&panel, "downloads-dataset-history");
    QString opened;
    QObject::connect(&panel, &DownloadsPanel::openDataset, &panel, [&opened](const QString &id) { opened = id; });
    if (auto *open = button("Open dataset org/qa")) open->click();
    check(opened == "d9", "Open leads to the dataset: " + opened);
    DatasetDownloads later;
    check(later.history().size() == 2 && later.jobs().isEmpty(), "the history is there after a restart");
    if (auto *remove = button("Remove dataset org/earlier from history")) remove->click();
    pump(40);
    check(rows(panel, "history").size() == 1 && button("Clear history"), "a row can be removed, and Clear history shows for datasets alone");
    datasets.clearHistory();
    pump(40);
    check(panel.findChild<QWidget *>("downloadsEmpty")->isVisibleTo(&panel), "with nothing left the page says so");
    QSettings().remove("downloads/datasets");
}

// The sidebar's hardware card opens this computer's details.
void systemDialogChecks() {
    SystemDialog dialog;
    dialog.setTelemetry(QJsonObject{{"device", "NVIDIA GeForce RTX 3060"}, {"accelerator", "CUDA"}, {"kind", "VRAM"}, {"used_bytes", 7.3e9}, {"total_bytes", 12e9},
        {"utilization_percent", 94}, {"temperature_c", 68}, {"power_w", 142.5}, {"cpu_percent", 12}, {"cpu_count", 16}, {"ram_used_bytes", 9e9}, {"ram_total_bytes", 32e9}});
    dialog.setCapabilities(QJsonObject{{"cpu", QJsonObject{{"name", "AMD Ryzen 7 5800H"}, {"logicalCores", 16}}},
        {"memory", QJsonObject{{"totalBytes", 32e9}, {"availableBytes", 1e9}}}, {"disk", QJsonObject{{"appHomeFreeBytes", 80e9}, {"appHomeTotalBytes", 245e9}}},
        {"gpus", QJsonArray{QJsonObject{{"name", "NVIDIA GeForce RTX 3060"}, {"vramBytes", 12e9}}}},
        {"platform", QJsonObject{{"system", "Linux"}, {"machine", "x86_64"}, {"python", "3.12.4"}}},
        {"engines", QJsonObject{{"llamacpp", QJsonObject{{"version", "0.3.35"}, {"backend", "vulkan"}}}, {"torch", QJsonObject{{"version", "2.9.0"}, {"build", "cuda"}}},
                                {"vllm", QJsonObject{{"version", QJsonValue()}}}}}});
    dialog.show();
    pump(80);
    check(dialog.value("gpu") == "94%" && dialog.value("vram") == "7.3 GB of 12.0 GB" && dialog.value("thermal").startsWith("68°C · 14"), "the card's load, memory, temperature and power show: " + dialog.value("thermal"));
    check(dialog.value("cpu") == "12%" && dialog.value("ram") == "9.0 GB of 32.0 GB" && dialog.value("disk") == "80.0 GB free of 245.0 GB", "so do the processor, live memory and free disk space: " + dialog.value("ram"));
    check(dialog.value("system") == "Linux x86_64" && dialog.value("llamacpp") == "0.3.35 · VULKAN" && dialog.value("torch") == "2.9.0 · CUDA" && dialog.value("vllm") == "Not installed", "and the engines: " + dialog.value("llamacpp"));
    auto *scroll = dialog.findChild<QScrollArea *>();
    check(scroll && scroll->verticalScrollBar()->maximum() == 0 && scroll->widget()->width() <= scroll->viewport()->width(), "everything fits without scrolling");
    capture(&dialog, "system-dialog");
    int settings = 0;
    QObject::connect(&dialog, &SystemDialog::graphicsSettingsRequested, &dialog, [&settings] { ++settings; });
    if (auto *button = dialog.findChild<QPushButton *>("systemGraphicsSettings")) button->click();
    check(settings == 1 && !dialog.isVisible(), "it leads to the graphics card settings");

    SystemDialog plain;   // a computer without a graphics card
    plain.setTelemetry(QJsonObject{{"device", "Intel Core i7"}, {"accelerator", "SYSTEM"}, {"kind", "System RAM"}, {"used_bytes", 5e9}, {"total_bytes", 16e9},
        {"cpu_percent", 30}, {"ram_used_bytes", 5e9}, {"ram_total_bytes", 16e9}});
    plain.setCapabilities(QJsonObject{{"cpu", QJsonObject{{"name", "Intel Core i7"}, {"logicalCores", 8}}}, {"gpus", QJsonArray{}}});
    plain.show();
    pump(40);
    QStringList texts;
    for (auto *label : plain.findChildren<QLabel *>("hubValue")) if (label->isVisibleTo(&plain)) texts << label->text();
    check(texts == QStringList{"No supported graphics card detected", "Intel Core i7 · 8 threads"} && plain.value("vram").isEmpty() && plain.value("gpu").isEmpty() && plain.value("cpu") == "30%",
          "without a card it says so and never shows system memory as VRAM: " + texts.join(" | "));
}

void sendMouse(QWidget *widget, QEvent::Type type, const QPoint &at) {
    const bool move = type == QEvent::MouseMove;
    QMouseEvent event(type, at, widget->mapToGlobal(at), move ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}
void clickAt(QWidget *widget, const QPoint &at) {
    sendMouse(widget, QEvent::MouseButtonPress, at);
    sendMouse(widget, QEvent::MouseButtonRelease, at);
}

// A name in the Library opens the item's page: a model's or dataset's in Discover, an adapter's training run.
void libraryLinkChecks() {
    LibraryPanel library(new ModelsPanel);
    library.resize(1100, 720);
    library.show();
    library.setSectionData("models", QJsonArray{model("huggingface:a--Smol", "Smol", "huggingface", "a/Smol", "/cache/models--a--Smol/snapshots/1"),
                                                model("local:mine", "Mine", "local", "mine.gguf", "/m/mine.gguf")});
    library.setSectionData("adapters", QJsonArray{
        QJsonObject{{"id", "trained"}, {"name", "Trained"}, {"base_model", "a/Smol"}, {"path", "/x"}, {"training_job_id", "run-7"}},
        QJsonObject{{"id", "hub-1"}, {"name", "FromHub"}, {"base_model", "a/Smol"}, {"path", "/y"}, {"meta", QJsonObject{{"hub", QJsonObject{{"repo", "a/FromHub"}}}}}},
        QJsonObject{{"id", "zip"}, {"name", "Archive"}, {"base_model", "a/Smol"}, {"path", "/z"}}});
    library.setSectionData("datasets", QJsonArray{
        QJsonObject{{"id", "d1"}, {"name", "qa"}, {"rows", 10}, {"format", "parquet"}, {"source", "hf:org/qa/default/train"}},
        QJsonObject{{"id", "d2"}, {"name", "films"}, {"rows", 10}, {"format", "parquet"}, {"source", "hf:imdb/plain_text/train"}},
        QJsonObject{{"id", "d3"}, {"name", "notes"}, {"rows", 5}, {"format", "csv"}, {"source", "/home/me/notes.csv"}}});
    QStringList opened;
    QObject::connect(&library, &LibraryPanel::openModelRequested, &library, [&opened](const QString &repo) { opened << "model " + repo; });
    QObject::connect(&library, &LibraryPanel::openDatasetRequested, &library, [&opened](const QString &repo) { opened << "dataset " + repo; });
    QObject::connect(&library, &LibraryPanel::runDetailsRequested, &library, [&opened](const QString &run) { opened << "run " + run; });
    auto *list = library.findChild<QTreeWidget *>("libraryList");
    auto *title = library.findChild<QLabel *>("libraryDetailTitle");
    if (!list || !title) { check(false, "Library has a list and a detail title"); return; }
    // The names sit in the upper half of a row, 18px in; `dx` is measured from there.
    const auto at = [list](const QString &name, int dx) {
        const auto found = list->findItems(name, Qt::MatchExactly);
        const QRect row = found.isEmpty() ? QRect() : list->visualItemRect(found.first());
        return QPoint(row.left() + 18 + dx, row.center().y() - list->fontMetrics().height() / 2);
    };
    const auto click = [&](const QString &name, int dx) {
        opened.clear();
        clickAt(list->viewport(), at(name, dx));
        pump(30);
        return opened.join(", ");
    };
    library.showSection("models");
    pump(60);
    check(click("Smol", 6) == "model a/Smol", "a model's name opens its Discover page: " + opened.join(", "));
    check(click("Smol", 200).isEmpty() && library.selectedId() == "huggingface:a--Smol", "a click beside the name only selects the model");
    check(click("Mine", 6).isEmpty() && library.selectedId() == "local:mine", "an imported model has no page, so its name only selects it");
    sendMouse(list->viewport(), QEvent::MouseMove, at("Smol", 6));
    pump(30);
    const bool hand = list->viewport()->cursor().shape() == Qt::PointingHandCursor;
    capture(&library, "library-name-link");
    sendMouse(list->viewport(), QEvent::MouseMove, at("Mine", 6));
    pump(30);
    check(hand && list->viewport()->cursor().shape() == Qt::ArrowCursor, "the pointer is a hand only over a name that opens something");
    library.showSection("adapters");
    pump(60);
    check(click("Trained", 6) == "run run-7", "a trained adapter's name opens its run: " + opened.join(", "));
    check(click("FromHub", 6) == "model a/FromHub", "a downloaded adapter's name opens its Discover page: " + opened.join(", "));
    check(click("Archive", 6).isEmpty(), "an imported adapter has neither");
    library.showSection("datasets");
    pump(60);
    check(click("qa", 4) == "dataset org/qa", "a dataset's name opens its Discover page: " + opened.join(", "));
    check(click("films", 4) == "dataset imdb", "also one without an owner in its repository name: " + opened.join(", "));
    opened.clear();
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(list, &enter);
    pump(30);
    check(opened == QStringList{"dataset imdb"}, "Enter opens the selected item's page: " + opened.join(", "));
    opened.clear();
    clickAt(title, QPoint(4, 8));
    pump(30);
    check(opened == QStringList{"dataset imdb"} && title->cursor().shape() == Qt::PointingHandCursor, "so does the name in the detail pane: " + opened.join(", "));
    check(click("notes", 4).isEmpty() && title->cursor().shape() == Qt::ArrowCursor, "an imported dataset has no page");
}

void adapterModelChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const auto choice = [](const QString &id, const QString &name, bool same) {
        return QJsonObject{{"id", id}, {"name", name}, {"size_mb", 2500}, {"same_base", same}};
    };
    const auto reply = [](const QJsonArray &models, const QString &selected, int others, const QString &reason) {
        return json(QJsonObject{{"base", "org/Base"}, {"models", models}, {"selected", selected}, {"others", others}, {"reason", reason}});
    };
    const QString path = "/adapters/hub-g/models";
    const QJsonArray models{choice("local:base", "Base Q4", true), choice("local:tuned", "Tuned Q4", false)};
    fixture.routes[path] = reply(models, {}, 1, "no");
    const QJsonObject status{{"engine", QJsonObject{{"name", "llamacpp"}}}, {"loaded_model", "/m/base.gguf"}, {"active_adapter", "Pirate"}, {"active_adapter_id", "hub-g"}};
    fixture.routes["/inference/adapter"] = json(status);
    const QJsonObject adapter{{"id", "hub-g"}, {"name", "Pirate"}, {"base_model", "org/Base"}, {"path", "/x"}, {"rank", 8}, {"status", "ready"},
        {"meta", QJsonObject{{"format", "gguf"}, {"file", "p.gguf"}, {"hub", QJsonObject{{"repo", "a/Pirate"}, {"file", "p.gguf"}}}}}};
    fixture.routes["/adapters"] = json(QJsonArray{adapter});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));

    // What the dialog shows, then presses `button` after choosing `row` (-1: leave the choice as it is).
    struct Seen { QStringList items; QString current, text; int notes = 0; };
    const auto answer = [](Seen *seen, const QString &button, int row = -1) {
        auto *timer = new QTimer(qApp);
        timer->setInterval(30);
        QObject::connect(timer, &QTimer::timeout, timer, [=] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            timer->deleteLater();
            timer->stop();
            if (auto *list = dialog->findChild<QListWidget *>("choiceList")) {
                for (int i = 0; i < list->count(); ++i) seen->items << list->item(i)->text();
                if (row >= 0) list->setCurrentRow(row);
                seen->current = list->currentItem() ? list->currentItem()->text() : QString();
                capture(dialog, row >= 0 ? "adapter-model-dialog-other" : "adapter-model-dialog");
            }
            for (auto *label : dialog->findChildren<QLabel *>()) if (label->isVisibleTo(dialog)) seen->text += label->text() + "\n";
            for (auto *candidate : dialog->findChildren<QPushButton *>()) if (candidate->text() == button) { candidate->click(); return; }
            seen->text += "NO BUTTON " + button;
            dialog->reject();
        });
        timer->start();
    };
    const auto posted = [&fixture] { return QJsonDocument::fromJson(fixture.bodies.value("/inference/adapter")).object(); };

    ChatPanel chat;
    chat.setBackendClient(&client);
    QStringList loaded, wanted;
    QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&loaded](const QString &name) { loaded << name; });
    QObject::connect(&chat, &ChatPanel::findModelRequested, &chat, [&wanted](const QString &repo) { wanted << repo; });
    Seen seen;
    answer(&seen, "Cancel");
    chat.tryAdapter("hub-g", "Pirate");
    check(waitFor([&] { return !seen.text.isEmpty(); }), "Conversation asks which model to use");
    pump(100);
    check(!fixture.requests.contains("POST /inference/adapter") && loaded.isEmpty(), "Cancel changes nothing");
    check(seen.text.contains("Use this adapter with") && seen.items.value(0) == "Made for Base" && seen.items.value(1).startsWith("Base Q4") &&
          seen.items.value(2) == "Same type of model" && seen.items.value(3).startsWith("Tuned Q4"), "the models it was made for come first: " + seen.items.join(" | "));
    check(seen.current.startsWith("Base Q4") && !seen.text.contains("replies may be poor"), "the best one is chosen, without a warning: " + seen.current);
    seen = {};
    answer(&seen, "Use adapter", 3);
    chat.tryAdapter("hub-g", "Pirate");
    check(waitFor([&] { return loaded.size() == 1; }) && posted() == QJsonObject{{"adapter_id", "hub-g"}, {"model", "local:tuned"}}, "the chosen model is used");
    check(seen.text.contains("It was made for org/Base, so replies may be poor with this model."), "another model of the same type comes with a warning: " + seen.text);
    fixture.routes[path] = reply(models, "local:tuned", 0, {});
    seen = {};
    answer(&seen, "Cancel");
    chat.tryAdapter("hub-g", "Pirate");
    check(waitFor([&] { return !seen.text.isEmpty(); }) && seen.current.startsWith("Tuned Q4"), "the last choice is remembered: " + seen.current);
    fixture.routes[path] = reply({}, {}, 2, "This adapter is for qwen3 models. Tiny is a llama model.");
    seen = {};
    answer(&seen, "Find Base");
    chat.tryAdapter("hub-g", "Pirate");
    check(waitFor([&] { return wanted == QStringList{"org/Base"}; }) && seen.text.contains("None of your GGUF models fit this adapter. This adapter is for qwen3 models."),
          "when none fits it says why and offers to find one: " + seen.text);
    // A standard adapter also runs on the model it was trained on.
    const auto standard = [&](const QJsonArray &fitting, const QString &original, const QString &selected = {}, const QString &reason = {}, bool convertible = true) {
        fixture.routes["/adapters/peft/models"] = json(QJsonObject{{"base", "org/Base"}, {"models", fitting}, {"original", original}, {"selected", selected},
            {"others", 0}, {"reason", reason}, {"convertible", convertible}});
        seen = {};
        loaded.clear();
        wanted.clear();
        fixture.bodies["/inference/adapter"] = {};
    };
    standard(models, "ready");
    answer(&seen, "Use adapter");
    chat.tryAdapter("peft", "Standard");
    check(waitFor([&] { return loaded.size() == 1; }) && posted() == QJsonObject{{"adapter_id", "peft"}, {"model", "original"}}, "the original model is chosen unless another was used before");
    check(seen.items.value(0) == "Made for Base" && seen.items.value(1) == "Base  ·  Original model" && seen.items.value(2).startsWith("Base Q4") &&
          seen.items.value(3) == "Same type of model" && !seen.text.contains("replies may be poor"), "it comes first: " + seen.items.join(" | "));
    standard({choice("local:tuned", "Tuned Q4", false)}, "ready", "local:tuned");
    answer(&seen, "Use adapter");
    chat.tryAdapter("peft", "Standard");
    check(waitFor([&] { return loaded.size() == 1; }) && posted().value("model") == "local:tuned" && seen.current.startsWith("Tuned Q4"), "a GGUF model used before stays chosen: " + seen.current);
    for (const QString original : {"no_weights", "no_pytorch"}) {
        standard(models, original);
        answer(&seen, "Use adapter");
        chat.tryAdapter("peft", "Standard");
        check(waitFor([&] { return loaded.size() == 1; }) && posted().value("model") == "local:base" && !seen.items.join("|").contains("Original"), "an original that cannot run is not offered: " + seen.items.join(" | "));
    }
    for (const QString original : {"ready", "no_pytorch"}) {   // without PyTorch the service answers with how to get it
        standard({}, original);
        chat.tryAdapter("peft", "Standard");
        check(waitFor([&] { return loaded.size() == 1; }) && posted() == QJsonObject{{"adapter_id", "peft"}, {"model", "original"}}, "with only the original nothing is asked");
    }
    standard({}, "no_weights");
    answer(&seen, "Find Base");
    chat.tryAdapter("peft", "Standard");
    check(waitFor([&] { return wanted == QStringList{"org/Base"}; }) && seen.text.contains("It was made for org/Base. Download that model, or a GGUF version of it, to use the adapter."), "with neither it offers to find one: " + seen.text);
    standard({}, "no_weights", {}, "This adapter cannot be used with GGUF models: it uses DoRA.", false);
    answer(&seen, "Find Base");
    chat.tryAdapter("peft", "Standard");
    check(waitFor([&] { return wanted == QStringList{"org/Base"}; }) && seen.text.contains("it uses DoRA.") && seen.text.contains("It needs the original weights of org/Base") && !seen.text.contains("GGUF version"),
          "an adapter that cannot be converted does not send anyone to a GGUF model: " + seen.text);

    LibraryPanel library(new ModelsPanel);
    library.setBackendClient(&client);
    library.resize(1100, 720);
    library.show();
    library.showSection("adapters", "hub-g");
    library.setSectionData("adapters", QJsonArray{adapter});
    pump(200);
    auto *detail = library.findChild<QWidget *>("libraryDetail");
    QStringList texts;
    for (auto *label : library.findChildren<QLabel *>()) if (label->isVisibleTo(&library)) texts << QString(label->text()).remove(QChar(0x200b));
    check(texts.contains("GGUF") && texts.contains("Works with GGUF models of Base."), "Library says it is GGUF and what it works with: " + texts.join(" | "));
    QPushButton *activate = nullptr;
    QAction *exporting = nullptr;
    if (detail) {
        for (auto *button : detail->findChildren<QPushButton *>()) if (button->text() == "Activate" && !button->isHidden()) activate = button;
        for (auto *entry : detail->findChildren<QAction *>()) if (entry->text().startsWith("Export")) exporting = entry;
    }
    check(exporting && !exporting->isVisible(), "a GGUF adapter has no Export");
    check(activate && activate->isEnabled(), "it can be activated");
    capture(&library, "library-gguf-adapter");
    if (!activate) return;
    fixture.routes[path] = reply(models, {}, 0, {});
    fixture.codes["/inference/adapter"] = 400;
    fixture.routes["/inference/adapter"] = json(QJsonObject{{"detail", "This adapter file is damaged or incomplete."}});
    seen = {};
    answer(&seen, "Use adapter");
    activate->click();
    const auto shows = [&library](const QString &text) {
        for (auto *label : library.findChildren<QLabel *>()) if (label->isVisibleTo(&library) && label->text().contains(text)) return true;
        return false;
    };
    check(waitFor([&] { return shows("This adapter file is damaged or incomplete."); }) && posted().value("model") == "local:base", "Library uses the chosen model and reports a failure");
}

// Item 27: cards show real facts or nothing, not filler.
void cardFillerChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models/discover"] = json(QJsonArray{
        QJsonObject{{"repo_id", "org/Untagged"}, {"formats", QJsonArray{"safetensors"}}, {"parameters", 6e8}},
        QJsonObject{{"repo_id", "org/Chat"}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"safetensors"}}, {"parameters", 6e8}}});
    fixture.routes["/models/sizes"] = "{}";
    fixture.routes["/training/telemetry"] = "{}";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    check(waitFor([&hub] { return !cardTexts(hub, "org/Untagged").isEmpty(); }), "rows load");
    const auto untagged = cardTexts(hub, "org/Untagged");
    check(untagged.contains("org") && !untagged.join(" | ").contains("General model") && !untagged.join(" | ").contains("Explore the model"),
          "an untagged model's row names only its publisher, no filler: " + untagged.join(" | "));
    check(cardTexts(hub, "org/Chat").contains("org · Text generation"), "a tagged model keeps its task: " + cardTexts(hub, "org/Chat").join(" | "));
}
// Item 28: the device reads in plain words: the chip's name, memory in a sentence, no unreported rows.
void deviceWordingChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models/discover"] = "[]";
    fixture.routes["/training/telemetry"] = json(QJsonObject{{"device", "Apple M1"}, {"accelerator", "SYSTEM"}, {"kind", "unified memory"},
                                                            {"total_bytes", 8e9}, {"used_bytes", 5e9}, {"cpu_count", 8}, {"cpu_percent", 12},
                                                            {"utilization_percent", QJsonValue()}, {"temperature_c", QJsonValue()}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    auto visible = [&hub] {
        QStringList texts;
        for (auto *label : hub.findChildren<QLabel *>()) if (label->isVisibleTo(&hub)) texts << label->text();
        return texts;
    };
    // The hardware line lives in the Filters dialog now (D3): it names the chip and reads size and free memory.
    QString hardware;
    bool stripShown = true;
    check(waitFor([&] { return hub.findChild<QProgressBar *>("hubDeviceUsage")->toolTip() == "5.0 GB of 8.0 GB unified memory in use"; }),
          "the readings arrive (the meter explains itself as a sentence)");
    stripShown = hub.findChild<QWidget *>("hubDeviceStrip")->isVisibleTo(&hub);
    QTimer::singleShot(120, [&hardware] {
        auto *dialog = QApplication::activeModalWidget();
        if (!dialog) return;
        if (auto *line = dialog->findChild<QPushButton *>("hubFilterDevice")) hardware = line->text();
        static_cast<QDialog *>(dialog)->reject();
    });
    hub.findChild<QPushButton *>("hubFilters")->click();
    check(!stripShown, "Discover's summary line has no device strip (D3)");
    check(hardware.contains("Apple M1"), "the Filters dialog's hardware line names the chip: " + hardware);
    check(!hardware.contains("SYSTEM") && !hardware.contains("Local system"), "no runtime jargon: " + hardware);
    check(hardware.contains("8.0 GB unified") && hardware.contains("3.0 GB free"), "the hardware line reads size and free memory, unified in a word: " + hardware);
    check(!hub.findChild<QFrame *>("hubDeviceCard") && !hub.findChild<QLabel *>("hubPageTitle"), "the device card and the page title are gone");
    QStringList dialogTexts;
    QTimer::singleShot(150, [&dialogTexts] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        for (auto *label : dialog->findChildren<QLabel *>()) if (label->isVisibleTo(dialog)) dialogTexts << label->text();
        dialog->reject();
    });
    {   // The hardware line in the Filters dialog opens the details.
        QTimer::singleShot(120, [] {
            auto *filters = QApplication::activeModalWidget();
            if (auto *line = filters ? filters->findChild<QPushButton *>("hubFilterDevice") : nullptr) line->click();
            if (filters) static_cast<QDialog *>(filters)->reject();
        });
        hub.findChild<QPushButton *>("hubFilters")->click();
    }
    check(dialogTexts.contains("Chip") && dialogTexts.contains("Apple M1"), "the details name the chip: " + dialogTexts.join(" | "));
    check(dialogTexts.filter("Not reported").isEmpty(), "unreported readings are left out: " + dialogTexts.join(" | "));
    check(!dialogTexts.contains("Runtime") && dialogTexts.filter("SYSTEM").isEmpty(), "no SYSTEM runtime row: " + dialogTexts.join(" | "));
}
// Each Hub card says whether it runs here: estimated from the parameter count against free memory.
void cardFitChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    auto model = [](const QString &repo, const QString &format, double parameters) {
        QJsonObject object{{"repo_id", repo}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{format}}};
        if (parameters > 0) object["parameters"] = parameters;
        return object;
    };
    fixture.routes["/models/discover"] = json(QJsonArray{
        model("org/Small", "safetensors", 6e8), model("org/Mid", "safetensors", 1e9), model("org/Big", "safetensors", 1.7e9),
        model("org/Huge-GGUF", "gguf", 8e9), model("org/Mystery", "safetensors", 0)});
    fixture.routes["/models/sizes"] = "{}";
    const auto telemetry = [](double used) {
        return json(QJsonObject{{"device", "Apple M1"}, {"kind", "Unified/system RAM"}, {"total_bytes", 8e9}, {"used_bytes", used}});
    };
    fixture.routes["/training/telemetry"] = telemetry(5e9);   // 3.0 GB free
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    // A row's On this PC verdict, its tooltip up to the estimate note, and its tone.
    auto fit = [&hub](const QString &repo) {
        for (auto *frame : hub.findChildren<QWidget *>("hubModelRow"))
            if (frame->property("repo").toString() == repo) {
                QLabel *badge = nullptr;
                for (auto *label : frame->findChildren<QLabel *>()) if (label->property("hubFit").toBool()) badge = label;
                if (!badge) return QString("missing");
                return badge->text() + " | " + badge->toolTip().section(". Estimated", 0, 0) + " | " + badge->property("tone").toString();
            }
        return QString("no row");
    };
    check(waitFor([&] { return fit("org/Small").startsWith("Fits"); }), "a small model fits: " + fit("org/Small"));
    check(fit("org/Small") == "Fits | Needs about " + formatBytes(1440000000) + " · 3.0 GB free | ok", "its tooltip says what it needs and what is free: " + fit("org/Small"));
    check(fit("org/Mid") == "Tight | Needs about " + formatBytes(2400000000) + " · close other apps first | warn", "close to the limit is tight: " + fit("org/Mid"));
    check(fit("org/Big").startsWith("Too big") && fit("org/Big").contains("a 4-bit GGUF would fit") && fit("org/Big").endsWith("| error"),
          "too large in FP16 points at a 4-bit GGUF: " + fit("org/Big"));
    check(fit("org/Huge-GGUF").startsWith("Too big | Needs about " + formatBytes(5760000000) + " at 4-bit"), "a GGUF repository is estimated at 4-bit: " + fit("org/Huge-GGUF"));
    check(fit("org/Mystery").startsWith("— | Not enough is known"), "no parameter count, no verdict: " + fit("org/Mystery"));
    {   // The backend's memory names read as one plain word (in the Filters dialog's hardware line).
        QString line;
        QTimer::singleShot(120, [&line] {
            auto *dialog = QApplication::activeModalWidget();
            if (auto *device = dialog ? dialog->findChild<QPushButton *>("hubFilterDevice") : nullptr) line = device->text();
            if (dialog) static_cast<QDialog *>(dialog)->reject();
        });
        hub.findChild<QPushButton *>("hubFilters")->click();
        check(line.contains("8.0 GB unified"), "Apple's Unified/system RAM reads as unified: " + line);
    }
    // New readings update the cards in place.
    fixture.routes["/training/telemetry"] = telemetry(1e9);   // 7.0 GB free
    hub.refresh();
    check(waitFor([&] { return fit("org/Big").startsWith("Fits"); }), "more free memory turns a verdict around: " + fit("org/Big"));
    fixture.routes["/training/telemetry"] = "{}";
    hub.refresh();
    check(waitFor([&] { return fit("org/Small").startsWith("—"); }), "without readings the rows say nothing: " + fit("org/Small"));
}
// Item 29: Compare says up front when it is full, clears its message, and its dialog can view or download each model.
void compareChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    QJsonArray models;
    for (int i = 0; i < 4; ++i)
        models.append(QJsonObject{{"repo_id", QString("org/m%1").arg(i)}, {"pipeline_tag", "text-generation"}, {"formats", QJsonArray{"gguf"}},
                                  {"downloads", 100 - i}, {"downloaded", i == 1}});
    fixture.routes["/models/discover"] = json(models);
    fixture.routes["/models/sizes"] = "{}";
    fixture.routes["/training/telemetry"] = "{}";
    fixture.routes["/models/hub-detail"] = json(QJsonObject{{"repo_id", "org/m2"}, {"pipeline_tag", "text-generation"}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    // Compare lives on a model's page (D4): open the page, use its Compare, come back.
    const auto pageCompare = [&hub](const QString &repo) -> QPushButton * {
        hub.revealRepository(repo);
        waitFor([&hub] { auto *c = hub.findChild<QPushButton *>("hubDetailCompare"); return c && c->isVisibleTo(&hub); });
        pump(80);
        return hub.findChild<QPushButton *>("hubDetailCompare");
    };
    const auto backToList = [&hub] { if (auto *back = hub.findChild<QAbstractButton *>("hubBack")) back->click(); pump(60); };
    const auto rowShown = [&hub](const QString &repo) {
        for (auto *row : hub.findChildren<QWidget *>("hubModelRow")) if (row->property("repo").toString() == repo && row->isVisibleTo(&hub)) return true;
        return false;
    };
    check(waitFor([&] { return rowShown("org/m3"); }), "four rows load");
    for (int i = 0; i < 3; ++i) { if (auto *button = pageCompare(QString("org/m%1").arg(i))) button->click(); backToList(); }
    auto *fourth = pageCompare("org/m3");
    check(fourth && !fourth->isEnabled() && fourth->toolTip().contains("three"), "the fourth Compare is disabled with the reason: " + (fourth ? fourth->toolTip() : QString()));
    if (fourth) fourth->click();
    pump(30);
    backToList();
    QStringList shown;
    QTimer::singleShot(150, [&shown, &hub] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        for (auto *button : dialog->findChildren<QPushButton *>()) if (button->isVisibleTo(dialog)) shown << button->objectName() + ":" + button->text() + ":" + (button->isEnabled() ? "on" : "off");
        for (auto *button : dialog->findChildren<QPushButton *>("hubCompareView"))
            if (button->property("hubRepo").toString() == "org/m2") { button->click(); return; }
        dialog->reject();
        Q_UNUSED(hub);
    });
    hub.findChild<QPushButton *>("hubCompareModels")->click();
    check(shown.filter(QRegularExpression("^hubCompareView:View:on")).size() == 3, "each model can be viewed from the comparison: " + shown.join(" | "));
    check(shown.filter(QRegularExpression("^hubCompareDownload:Download:on")).size() == 2 && shown.contains("hubCompareDownload:Downloaded:off"),
          "each model can be downloaded, and a downloaded one says so: " + shown.join(" | "));
    check(waitFor([&hub] { auto *c = hub.findChild<QPushButton *>("hubDetailCompare"); return c && c->isVisibleTo(&hub); }), "View opens that model's page");
    if (auto *back = hub.findChild<QAbstractButton *>("hubBack")) back->click();
    pump(50);
    for (auto *button : hub.findChildren<QPushButton *>()) if (button->text() == "Clear comparison") { button->click(); break; }
    pump(30);
    QStringList visible;
    for (auto *label : hub.findChildren<QLabel *>()) if (label->isVisibleTo(&hub)) visible << label->text();
    check(visible.filter("Compare up to three").isEmpty(), "clearing the comparison clears its message: " + visible.filter("Compare up").join(" | "));
    auto *again = pageCompare("org/m3");
    check(again && again->isEnabled(), "after clearing, every model can be compared again");
    backToList();
}
}  // namespace

namespace {
// Dataset import: a file whose columns need mapping, a Hugging Face download with a row cap,
// the run popup's dataset card and the Model Hub's Datasets view.
// MAGNITE_DATASET_CAPTURES=<dir> saves what these checks show, for a look at the layout.
// One wheel step down at the middle of target, delivered as Qt delivers a real wheel: to the
// widget under the pointer, then to each parent until one takes it. (A wheel event sent from code
// is not passed on to parents.) Says whether the page's scroll bar moved.
bool wheelScrollsPage(QWidget *target, QScrollBar *bar) {
    if (!target || !bar || bar->maximum() <= 0) return false;
    bar->setValue(0);
    pump(20);
    QPointF at = QRectF(target->rect()).center();
    const QPointF global = target->mapToGlobal(at);
    for (auto *widget = target; widget; widget = widget->parentWidget()) {
        QWheelEvent wheel(at, global, QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        const bool handled = QApplication::sendEvent(widget, &wheel);
        if ((handled && wheel.isAccepted()) || widget->isWindow()) break;
        at += widget->pos();
    }
    return waitFor([bar] { return bar->value() > 0; });   // the wheel glides: the bar moves over a few frames
}

void capture(QWidget *widget, const QString &name) {
    const auto dir = qEnvironmentVariable("MAGNITE_DATASET_CAPTURES");
    if (dir.isEmpty() || !widget) return;
    pump(120);
    widget->grab().save(dir + "/" + name + ".png");
}

QJsonObject chatSample(const QString &prompt, const QString &reply) {
    return {{"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", prompt}},
                                    QJsonObject{{"role", "assistant"}, {"content", reply}}}}};
}

void datasetImportFileChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/datasets/inspect"] = json(QJsonObject{
        {"format", "csv"}, {"columns", QJsonArray{"q", "a"}}, {"detected", QJsonValue()}, {"needs_mapping", true},
        {"suggested", QJsonObject{{"kind", "prompt_response"}, {"prompt", "q"}, {"response", "a"}, {"system", ""}, {"text", ""}, {"messages", ""}}},
        {"rows", QJsonArray{QJsonObject{{"q", "Capital of France?"}, {"a", "Paris"}}}},
        {"samples", QJsonArray{chatSample("Capital of France?", "Paris")}}, {"skipped", 1}, {"error", ""}});
    fixture.routes["/datasets/ingest"] = json(QJsonObject{{"id", "new1"}, {"name", "qa"}, {"rows", 2}});
    fixture.codes["/datasets/ingest"] = 201;
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    auto *dialog = new DatasetImportDialog(&client, nullptr);
    QString importedId;
    QObject::connect(dialog, &DatasetImportDialog::imported, [&importedId](const QString &id, const QString &) { importedId = id; });
    QPointer<DatasetImportDialog> guard(dialog);
    dialog->openFile("/data/qa.csv");
    check(waitFor([&fixture] { return fixture.requests.count("POST /datasets/inspect") >= 2; }),
          "an unrecognised file is inspected again with the suggested columns");
    auto *kind = dialog->findChild<QComboBox *>("datasetMappingKind");
    auto *prompt = dialog->findChild<QComboBox *>("datasetMappingPrompt");
    auto *preview = dialog->findChild<QLabel *>("datasetImportPreview");
    auto *name = dialog->findChild<QLineEdit *>("datasetImportName");
    auto *action = dialog->findChild<QPushButton *>("datasetImportAction");
    check(kind && kind->currentData().toString() == "prompt_response", "the suggested format is chosen: " + (kind ? kind->currentText() : QString()));
    check(prompt && prompt->currentText() == "q" && prompt->isVisible(), "the suggested prompt column is shown");
    check(preview && waitFor([preview] { return preview->text().contains("Paris") && preview->text().contains("left out"); }),
          "the preview shows the mapped sample and the skipped rows: " + (preview ? preview->text() : QString()));
    check(name && name->text() == "qa", "the file name becomes the dataset name: " + (name ? name->text() : QString()));
    check(action && waitFor([action] { return action->isEnabled(); }), "Import is enabled once the preview has samples");
    capture(dialog, "import-file-mapping");
    const QJsonObject sent = QJsonDocument::fromJson(fixture.bodies.value("/datasets/inspect")).object();
    check(sent["mapping"].toObject()["response"].toString() == "a", "the second inspect sends the mapping");
    if (action) action->click();
    check(waitFor([&importedId] { return importedId == "new1"; }), "a successful import reports the new dataset");
    const QJsonObject ingest = QJsonDocument::fromJson(fixture.bodies.value("/datasets/ingest")).object();
    check(ingest["path"].toString() == "/data/qa.csv" && ingest["mapping"].toObject()["prompt"].toString() == "q"
          && !ingest.contains("max_rows"), "the import sends the path and mapping without a row cap: " + QString::fromUtf8(fixture.bodies.value("/datasets/ingest")));
    check(waitFor([guard] { return guard.isNull(); }), "the dialog closes after importing");
}

void datasetImportHubChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/datasets/hub/search"] = json(QJsonArray{QJsonObject{{"repo", "org/qa"}, {"downloads", 1200}, {"likes", 4},
        {"gated", false}, {"license", "mit"}, {"size_category", "10K<n<100K"}}});
    fixture.routes["/datasets/hub/info"] = json(QJsonObject{{"repo", "org/qa"}, {"splits", QJsonArray{
        QJsonObject{{"config", "default"}, {"split", "test"}, {"rows", 500}, {"bytes", 1000}},
        QJsonObject{{"config", "default"}, {"split", "train"}, {"rows", 50000}, {"bytes", 100000}}}}});
    fixture.routes["/datasets/hub/preview"] = json(QJsonObject{
        {"format", "parquet"}, {"columns", QJsonArray{"instruction", "output"}}, {"needs_mapping", false},
        {"detected", QJsonObject{{"kind", "auto"}}}, {"suggested", QJsonObject{{"kind", "auto"}}},
        {"rows", QJsonArray{}}, {"samples", QJsonArray{chatSample("Name a colour", "Blue")}}, {"skipped", 0}, {"error", ""}});
    fixture.routes["/datasets/hub/pull"] = json(QJsonObject{{"id", "j1"}, {"repo", "org/qa"}, {"config", "default"},
        {"split", "train"}, {"state", "running"}, {"bytes_done", 0}, {"bytes_total", 100}});
    fixture.codes["/datasets/hub/pull"] = 202;
    fixture.routes["/datasets/hub/pull/j1"] = json(QJsonObject{{"id", "j1"}, {"repo", "org/qa"}, {"state", "done"},
        {"bytes_done", 100}, {"bytes_total", 100}, {"dataset", QJsonObject{{"id", "d9"}, {"name", "qa"}, {"rows", 10000}}}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    DatasetDownloads downloads;
    downloads.setBackendClient(&client);
    QString finishedId;
    QObject::connect(&downloads, &DatasetDownloads::finished, [&finishedId](const QJsonObject &dataset) { finishedId = dataset["id"].toString(); });
    auto *dialog = new DatasetImportDialog(&client, &downloads);
    QString importedId;
    QObject::connect(dialog, &DatasetImportDialog::imported, [&importedId](const QString &id, const QString &) { importedId = id; });
    dialog->openHub("org/qa");
    check(waitFor([&fixture] { return fixture.requests.contains("GET /datasets/hub/preview"); }), "choosing a repository previews its train split");
    const auto target = fixture.targets.filter("/datasets/hub/preview").value(0);
    check(target.contains("split=train") && target.contains("repo=org/qa"), "the train split is chosen first: " + target);
    auto *limit = dialog->findChild<QCheckBox *>("datasetLimitRows");
    auto *maxRows = dialog->findChild<QSpinBox *>("datasetMaxRows");
    auto *action = dialog->findChild<QPushButton *>("datasetImportAction");
    auto *results = dialog->findChild<QListWidget *>("datasetHubResults");
    check(limit && limit->isChecked() && maxRows && maxRows->value() == 10000, "a large split is capped at 10,000 rows by default");
    check(results && waitFor([results] { return results->count() == 1; }), "Hub search results are listed");
    check(action && action->text() == "Download" && waitFor([action] { return action->isEnabled(); }), "Download is enabled after the preview");
    capture(dialog, "import-hub");
    if (action) action->click();
    check(waitFor([&importedId] { return importedId == "d9"; }), "the dialog reports the downloaded dataset");
    check(finishedId == "d9", "the shared download list announces the finished dataset");
    const QJsonObject pull = QJsonDocument::fromJson(fixture.bodies.value("/datasets/hub/pull")).object();
    check(pull["repo"].toString() == "org/qa" && pull["split"].toString() == "train" && pull["max_rows"].toInt() == 10000
          && pull["name"].toString() == "qa" && !pull.contains("mapping"),
          "the download sends repository, split, cap and name: " + QString::fromUtf8(fixture.bodies.value("/datasets/hub/pull")));
}

void datasetCardChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}, {"size_kb", 12},
                                                              {"source", "hf:org/qa/default/train"}}});
    fixture.routes["/datasets/d1/preview"] = json(QJsonObject{{"kind", "chat"}, {"total", 60},
        {"rows", QJsonArray{chatSample("Capital of France?", "Paris")}}, {"warnings", QJsonArray{"3 duplicate rows."}}});
    fixture.routes["/training/jobs"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    TrainingPanel training;
    training.resize(1300, 900);
    training.setBackendClient(&client);
    training.show();
    check(waitFor([&fixture] { return fixture.requests.contains("GET /datasets"); }), "datasets are requested");
    pump(150);
    clickNewRun(training);
    auto *dialog = training.findChild<QDialog *>("trainingNewRun");
    auto *dataset = dialog ? dialog->findChild<QComboBox *>("trainingDraft_dataset") : nullptr;
    if (dataset) dataset->setCurrentIndex(-1);
    auto *empty = dialog ? dialog->findChild<QLabel *>("trainingDatasetEmpty") : nullptr;
    check(empty && waitFor([empty, dialog] { return empty->isVisibleTo(dialog); }), "the card says when no dataset is chosen");
    QStringList sources;
    // Import… beside the dataset opens the shared import on each of its sources (Task 6.2).
    for (const auto *name : {"trainingDraftImport", "trainingDraftHub", "trainingDraftPaste"})
        if (auto *action = dialog ? dialog->findChild<QAction *>(name) : nullptr) sources << action->text();
    check(dialog && dialog->findChild<QPushButton *>("trainingDraftImportMenu") && sources == QStringList{"From file…", "From Hugging Face…", "Paste text…"},
          "Import… offers every source: " + sources.join(" | "));
    if (dataset) dataset->setCurrentIndex(dataset->findText("notes"));
    auto *preview = dialog ? dialog->findChild<QLabel *>("trainingDatasetPreview") : nullptr;
    auto *warnings = dialog ? dialog->findChild<QLabel *>("trainingDatasetWarnings") : nullptr;
    check(preview && waitFor([preview] { return preview->text().contains("Hugging Face org/qa"); }),
          "the card names the dataset's source: " + (preview ? preview->text() : QString()));
    check(warnings && waitFor([warnings, dialog] { return warnings->isVisibleTo(dialog) && warnings->text().contains("duplicate"); }),
          "the card shows the dataset's warnings");
    check(empty && !empty->isVisibleTo(dialog), "the empty note hides once a dataset is chosen");
    capture(dialog, "run-popup-dataset-card");
    if (auto *hub = dialog ? dialog->findChild<QAction *>("trainingDraftHub") : nullptr) hub->trigger();
    auto *importer = dialog ? dialog->findChild<DatasetImportDialog *>() : nullptr;
    check(importer && importer->source() == DatasetImportDialog::Source::Hub, "From Hugging Face opens the import on the Hub tab");
    if (importer) importer->reject();
    if (dialog) dialog->reject();
}

// Discover shows a page of datasets at a time; Load more asks for the next and adds its cards.
void datasetLoadMoreChecks() {
    auto page = [](int first, int count) {
        QJsonArray items;
        for (int i = first; i < first + count; ++i) items.append(QJsonObject{{"repo", QString("org/set-%1").arg(i)}, {"author", "org"}});
        return json(items);
    };
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/datasets/hub/search"] = page(0, 24);
    fixture.routes["/datasets"] = "[]";
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1200, 860);
    hub.setBackendClient(&client);
    hub.show();
    for (auto *button : hub.findChildren<QPushButton *>("hubViewTab")) if (button->text() == "Datasets") button->click();
    auto *view = hub.datasetView();
    check(waitFor([&hub] { return hub.findChildren<QFrame *>("datasetHubRow").size() == 24; }), "the first page shows 24 datasets");
    auto *more = view->findChild<QPushButton *>("hubLoadMore");
    check(more && waitFor([more] { return more->isVisible(); }), "a full page offers Load more");
    if (!more) return;
    QPointer<QFrame> firstCard = hub.findChildren<QFrame *>("datasetHubRow").value(0);
    fixture.routes["/datasets/hub/search"] = page(24, 10);
    more->click();
    check(waitFor([&hub] { return hub.findChildren<QFrame *>("datasetHubRow").size() == 34; }), "Load more adds the next page's rows");
    check(!fixture.targets.filter("/datasets/hub/search?").filter("offset=24").isEmpty(), "Load more asks for the results after the shown ones");
    check(firstCard && firstCard->isVisible(), "the rows already shown stay where they are");
    check(waitFor([more] { return !more->isVisible(); }), "a short page is the last: Load more goes away");
}

void datasetHubViewChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/datasets/hub/search"] = json(QJsonArray{QJsonObject{{"repo", "org/qa"}, {"author", "org"}, {"downloads", 1200}, {"likes", 4},
        {"gated", true}, {"license", "mit"}, {"size_category", "10K<n<100K"}, {"pretty_name", "QA pairs"},
        {"summary", "Short questions with answers, written by hand."}, {"tasks", QJsonArray{"question-answering"}},
        {"languages", QJsonArray{"en"}}, {"last_modified", "2024-05-01T00:00:00"}},
        QJsonObject{{"repo", "HuggingFaceH4/ultrachat_200k"}, {"author", "HuggingFaceH4"}, {"downloads", 48200}, {"likes", 612},
        {"license", "mit"}, {"size_category", "100K<n<1M"}, {"pretty_name", "UltraChat 200k"},
        {"summary", "This is a heavily filtered version of the UltraChat dataset and was used to train Zephyr-7B-β, a state of the art 7b chat model. The original datasets consists of 1.4M dialogues generated by ChatGPT."},
        {"tasks", QJsonArray{"text-generation"}}, {"languages", QJsonArray{"en"}}, {"last_modified", "2024-10-16T11:52:27"},
        {"row_count", 207865}, {"row_count_split", "train"}, {"download_bytes", 732028119}, {"format", "chat"}},
        QJsonObject{{"repo", "someone/a-very-long-multilingual-instruction-dataset-name-v2"}, {"author", "someone"}, {"downloads", 12},
        {"likes", 0}, {"license", "cc-by-nc-4.0"}, {"languages", QJsonArray{"en", "fr", "de", "es", "it"}}}});
    fixture.routes["/datasets"] = json(QJsonArray{QJsonObject{{"id", "d1"}, {"name", "notes"}, {"rows", 60}, {"size_kb", 12}, {"source", "upload"}},
                                                  QJsonObject{{"id", "d2"}, {"name", "qa"}, {"rows", 10}, {"source", "hf:org/qa/default/train"}}});
    fixture.routes["/datasets/hub/detail"] = json(QJsonObject{{"repo", "org/qa"}, {"author", "org"}, {"pretty_name", "QA pairs"},
        {"summary", "Short questions with answers, written by hand."}, {"license", "mit"}, {"downloads", 1200}, {"likes", 4},
        {"readme", "# QA pairs\n\nHand-written **questions**.\n\n" + QString("A long paragraph about how the questions were written and checked. ").repeated(12).append("\n\n").repeated(30)},
        {"about", QJsonArray{"Short questions with answers, written by hand for a quiz night."}},
        {"sections", QJsonArray{QJsonObject{{"topic", "creation"}, {"paragraphs", QJsonArray{"Two volunteers wrote and checked every pair."}}},
                                QJsonObject{{"topic", "limitations"}, {"paragraphs", QJsonArray{"• Trivia only\n• English only"}}}}},
        {"links", QJsonArray{QJsonObject{{"label", "Homepage"}, {"url", "https://example.org/qa"}}}}, {"papers", QJsonArray{"2110.14168"}},
        {"format", "instruction"}, {"row_count", 900}, {"row_count_split", "train"}, {"download_bytes", 2048}, {"subsets", 1},
        {"annotations", QJsonArray{"expert-generated"}}, {"original", true}, {"languages", QJsonArray{"en"}},
        // One row: QJsonValue keeps the outer braces a list of one row. Clang and MSVC read a bare
        // QJsonArray{QJsonArray{...}} as a copy of the inner array, so each field became a row.
        {"examples", QJsonArray{QJsonValue(QJsonArray{QJsonObject{{"name", "question"}, {"kind", "text"}, {"text", "Capital of France?"}},
                                           QJsonObject{{"name", "answer"}, {"kind", "text"}, {"text", "Paris"}},
                                           QJsonObject{{"name", "chat"}, {"kind", "chat"}, {"more", 2}, {"turns", QJsonArray{
                                               QJsonObject{{"role", "user"}, {"content", "And of Italy?"}},
                                               QJsonObject{{"role", "assistant"}, {"content", "Rome"}}}}}})}},
        {"file_count", 3}, {"storage_bytes", 4096},
        {"splits", QJsonArray{QJsonObject{{"config", "default"}, {"split", "train"}, {"rows", 900}, {"bytes", 2048}},
                              QJsonObject{{"config", "default"}, {"split", "test"}, {"rows", 100}, {"bytes", 512}}}},
        {"columns", QJsonArray{QJsonObject{{"name", "question"}, {"type", "string"}}, QJsonObject{{"name", "answer"}, {"type", "string"}}}},
        {"rows", QJsonArray{QJsonObject{{"question", "Capital of France?"}, {"answer", "Paris"}}}},
        {"preview_split", QJsonObject{{"config", "default"}, {"split", "train"}}}, {"needs_mapping", true},
        {"suggested", QJsonObject{{"kind", "prompt_response"}, {"prompt", "question"}, {"response", "answer"}}},
        {"samples", QJsonArray{chatSample("Capital of France?", "Paris")}}, {"viewer_error", ""}});
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1200, 860);
    hub.setBackendClient(&client);
    hub.show();
    QPushButton *datasetsTab = nullptr;
    for (auto *button : hub.findChildren<QPushButton *>("hubViewTab")) if (button->text() == "Datasets") datasetsTab = button;
    check(datasetsTab != nullptr, "the Model Hub has a Datasets view");
    if (datasetsTab) datasetsTab->click();
    auto *view = hub.datasetView();
    check(waitFor([&hub] { return hub.findChildren<QFrame *>("datasetHubRow").size() == 3; }), "popular datasets are shown as rows");
    auto rowTexts = [&hub](const QString &repo) {
        QStringList texts;
        for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow"))
            if (frame->property("repo").toString() == repo)
                for (auto *label : frame->findChildren<QLabel *>()) texts << label->text();
        return texts;
    };
    auto license = [&hub](const QString &repo) {
        for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow"))
            if (frame->property("repo").toString() == repo)
                if (auto *label = frame->findChild<QLabel *>("hubLicense")) return label->text() + " | " + label->property("state").toString();
        return QString("no license");
    };
    // The imported list loads after the search: wait for it to mark the downloaded row.
    check(waitFor([&] { return rowTexts("org/qa").contains("In library"); }), "a downloaded dataset's row says In library: " + rowTexts("org/qa").join(" | "));
    check(waitFor([&hub] {
        for (auto *label : hub.findChildren<QLabel *>("hubPill"))
            if (label->text() == "Needs access" && label->isVisible()) return true;
        return false; }), "a gated dataset says it needs access");
    const auto qa = rowTexts("org/qa");
    for (const auto &wanted : {"QA pairs", "org · Question answering", "10K–100K", "1.2k"})
        check(qa.contains(wanted), QString("the row shows ") + wanted + ": " + qa.join(" | "));
    const auto chat = rowTexts("HuggingFaceH4/ultrachat_200k");
    for (const auto &wanted : {"Chat conversations", "207,865", "Ready to train", "HuggingFaceH4 · Text generation"})
        check(chat.contains(wanted), QString("a row with exact counts shows ") + wanted + ": " + chat.join(" | "));
    check(chat.filter(QRegularExpression("^69[89]")).size() == 1, "a row gives the download size: " + chat.join(" | "));
    check(license("org/qa") == "MIT | ok" && license("someone/a-very-long-multilingual-instruction-dataset-name-v2") == "CC BY-NC 4.0 | warn",
          "the license column marks commercial use in the success tone and non-commercial in the warning tone: "
              + license("org/qa") + " / " + license("someone/a-very-long-multilingual-instruction-dataset-name-v2"));
    {   // Review Focus 3 for datasets: a long name elides and keeps the whole name in its tooltip.
        QLabel *name = nullptr;
        for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow"))
            if (frame->property("repo").toString().startsWith("someone/")) name = frame->findChild<QLabel *>("hubModelName");
        hub.resize(860, 860);
        pump(120);
        check(name && name->text().endsWith(QChar(0x2026)) && name->toolTip().contains("a-very-long-multilingual"),
              "a long dataset name elides with its whole name in the tooltip: " + (name ? name->text() : QString()));
        hub.resize(1200, 860);
        pump(120);
    }
    check(view->findChildren<QPushButton *>("datasetSourceTab").isEmpty() && !view->findChild<QFrame *>("datasetLocalRow"),
          "imported datasets are managed in Library › Datasets, not in a second Discover tab");
    QStringList allRowText;
    for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow"))
        for (auto *label : frame->findChildren<QLabel *>()) allRowText << label->text();
    check(!allRowText.join("").contains(QChar(0x2713)), "rows use words, not check marks");
    capture(&hub, "hub-datasets");
    {   // E11 (DS1, DS2): divided rows, Needs access right after the name, status as badges at the right, count at the right.
        bool divided = true; QStringList badges; bool rightAligned = true;
        for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow")) {
            divided &= frame->property("rowDivider").toBool();
            for (auto *badge : frame->findChildren<QLabel *>("statusBadge"))
                if (badge->property("datasetStatus").toBool()) {
                    badges << badge->text() + ":" + badge->property("tone").toString();
                    rightAligned &= badge->parentWidget() && badge->geometry().right() >= badge->parentWidget()->width() - 2;
                }
        }
        check(divided && rightAligned && badges.contains("In library:ok") && badges.contains("Ready to train:muted"),
              "dataset rows are divided and their status is a badge at the right (DS1): " + badges.join(", "));
        QLabel *gated = nullptr, *qaName = nullptr;
        for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow"))
            if (frame->property("repo").toString() == "org/qa") {
                qaName = frame->findChild<QLabel *>("hubModelName");
                for (auto *label : frame->findChildren<QLabel *>("hubPill")) if (label->text() == "Needs access") gated = label;
            }
        check(gated && qaName && gated->mapTo(qaName->parentWidget(), QPoint()).x() - qaName->geometry().right() <= 12,
              "Needs access sits right after the dataset's name");
        auto *count = view->findChild<QLabel *>("datasetResultCount");
        auto *note = view->findChild<QLabel *>("datasetResultNote");
        check(count && note && count->text() == "3 datasets" && count->mapTo(view, QPoint(count->width(), 0)).x() >= view->width() - 30 &&
              note->mapTo(view, QPoint()).x() <= 30 && view->findChild<QLineEdit *>("datasetSearch")->placeholderText() == "Search datasets: alpaca, ultrachat, support…",
              "the summary line has what the list holds on the left and the count on the right (DS2): " + (count ? count->text() : QString()));
    }
    QFrame *qaRow = nullptr;
    for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow")) if (frame->property("repo").toString() == "org/qa") qaRow = frame;
    check(qaRow != nullptr, "the row names the dataset by its card title");
    fixture.delays["/datasets/hub/detail"] = 400;
    if (qaRow) {   // Enter on the focused row opens it, as a click does
        qaRow->setFocus(Qt::TabFocusReason);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(qaRow, &enter);
    }
    auto *loading = view->findChild<QLabel *>("datasetDetailNote");
    check(loading && loading->text() == "Loading…" && !view->findChild<QLabel *>("hubDetailTitle"),
          "while the page loads it shows only Loading…");
    capture(&hub, "hub-dataset-loading");
    check(waitFor([&fixture] { return fixture.targets.filter("/datasets/hub/detail?repo=org/qa").size() == 1; }), "opening a card loads the dataset's page");
    auto *tabs = view->findChild<QTabWidget *>("hubDetailTabs");
    check(waitFor([view] { return view->findChild<QTabWidget *>("hubDetailTabs") != nullptr; }), "the dataset page has tabs");
    tabs = view->findChild<QTabWidget *>("hubDetailTabs");
    QStringList tabNames;
    for (int i = 0; tabs && i < tabs->count(); ++i) tabNames << tabs->tabText(i);
    check(tabNames == QStringList{"Overview", "Splits and columns", "First rows", "Dataset card"}, "the page's tabs: " + tabNames.join(" | "));
    auto *titleLabel = view->findChild<QLabel *>("hubDetailTitle");
    check(titleLabel && titleLabel->text() == "QA pairs", "the page is titled by the card's name");
    QStringList pageTexts;
    for (auto *label : view->findChildren<QLabel *>()) pageTexts << label->text();
    check(pageTexts.contains("900") && pageTexts.contains("Rows in train") && pageTexts.contains("In library"),
          "the page gives the train split's exact rows and marks a downloaded dataset: " + pageTexts.join(" | "));
    for (const auto &wanted : {"Instruction pairs", "A prompt and a reply in each row", "MIT", "Commercial use allowed", "About this dataset",
                               "Short questions with answers, written by hand for a quiz night.", "How it was made",
                               "Two volunteers wrote and checked every pair.", "Limitations and risks", "English",
                               "Expert generated", "Original data", "With the suggested columns, the first rows become"})
        check(pageTexts.contains(wanted), QString("the page shows ") + wanted + ": " + pageTexts.join(" | "));
    auto *linkRow = view->findChild<QLabel *>("datasetLinks");
    auto *heading = view->findChild<QLabel *>("hubDetailTitle");
    check(linkRow && heading && linkRow->parentWidget() == heading->parentWidget() && linkRow->height() <= 30
          && linkRow->text().contains("href=\"https://example.org/qa\"") && linkRow->text().contains(">Homepage<")
          && linkRow->text().contains(">Paper, arXiv 2110.14168<"),
          "the card's links are one small line under the page's title: " + (linkRow ? linkRow->text() : QString()));
    check(pageTexts.contains("Choose columns when downloading") && pageTexts.join("\n").contains("“question” as the prompt"),
          "the page says which columns training would use: " + pageTexts.join(" | "));
    auto *splits = view->findChild<QTableWidget *>("datasetSplitTable");
    auto *columns = view->findChild<QTableWidget *>("datasetColumnTable");
    check(splits && splits->rowCount() == 2 && columns && columns->rowCount() == 2 && columns->item(0, 2)->text() == "Capital of France?",
          "splits and columns are tabulated, each column with its first value");
    check(!view->findChild<QTableWidget *>("datasetRowTable"), "first rows are records, not a table");
    QStringList recordTexts;
    for (auto *frame : view->findChildren<QFrame *>())
        if (frame->property("datasetExample").isValid())
            for (auto *label : frame->findChildren<QLabel *>()) recordTexts << label->text();
    for (const auto &wanted : {"Row 1", "question", "Capital of France?", "Paris", "chat", "User", "And of Italy?", "Assistant", "Rome", "and 2 more turns"})
        check(recordTexts.contains(wanted), QString("a first row shows ") + wanted + ": " + recordTexts.join(" | "));
    capture(&hub, "hub-dataset-page");
    {   // E11 (DS3): the page's tabs, header actions and back link.
        auto *tabs = view->findChild<QTabWidget *>("hubDetailTabs");
        QStringList names;
        for (int i = 0; tabs && i < tabs->count(); ++i) names << tabs->tabText(i);
        // A late reply can rebuild the page; its new buttons show once events run, so wait for them (slow CI runners).
        auto visibleBack = [view] {
            QPushButton *found = nullptr;
            for (auto *button : view->findChildren<QPushButton *>("hubBack")) if (button->isVisible()) found = button;
            return found;
        };
        waitFor([&] { auto *d = view->findChild<QPushButton *>("datasetDetailDownload"); return visibleBack() && d && d->isVisible(); });
        QPushButton *download = nullptr;
        for (auto *button : view->findChildren<QPushButton *>("datasetDetailDownload")) if (button->isVisible()) download = button;
        QPushButton *back = visibleBack();
        check(names == QStringList{"Overview", "Splits and columns", "First rows", "Dataset card"} && download && download->text() == "Download for training" &&
              download->property("primary").toBool() && back && back->text() == "Results" && !hub.findChild<QWidget *>("hubToolbar")->isVisibleTo(&hub),
              "a dataset page has Overview, Splits and columns, First rows, Dataset card, Download for training and ‹ Results (DS3): " + names.join(", "));
    }
    auto *readme = view->findChild<QTextBrowser *>("datasetReadme");
    check(readme && readme->toPlainText().startsWith("Hand-written questions."),
          "the dataset card is a text view that paints only what is on screen, not one large label");
    QScrollArea *pageScroll = nullptr;
    for (auto *area : hub.findChildren<QScrollArea *>()) if (area->widget() == view) pageScroll = area;
    if (tabs && pageScroll) {
        // The card's text view takes its height only after its text is laid out, which can take
        // several rounds of layout on a slow machine: read the range once it has stopped changing.
        auto *bar = pageScroll->verticalScrollBar();
        auto settled = [bar] {
            int last = -1;
            waitFor([bar, &last] { const int now = bar->maximum(); const bool same = now == last; last = now; return same; });
            return last;
        };
        const int cardTab = tabs->count() - 1;
        tabs->setCurrentIndex(cardTab);
        waitFor([bar] { return bar->maximum() > 0; });
        const int longPage = settled();
        tabs->setCurrentIndex(1);
        waitFor([bar, longPage] { return bar->maximum() < longPage / 2; });
        const int shortPage = settled();
        check(longPage > 0 && shortPage < longPage / 2, QString("a short tab does not keep the long tab's height (scroll range %1 on Splits and columns, %2 on Dataset card)").arg(shortPage).arg(longPage));
        tabs->setCurrentIndex(cardTab);
        check(waitFor([bar, longPage] { return bar->maximum() == longPage; }), "returning to the dataset card restores its height");
        // The wheel over any tab's content scrolls the page: no box inside it takes the wheel.
        // A short window, so every tab is taller than the page and the wheel has somewhere to go.
        hub.resize(1200, 420);
        pump(150);
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            settled();
            QWidget *target = tabs->currentWidget();
            if (auto *table = tabs->currentWidget()->findChild<QTableWidget *>()) target = table->viewport();
            else if (auto *text = tabs->currentWidget()->findChild<QTextBrowser *>()) target = text->viewport();
            else if (auto *label = tabs->currentWidget()->findChild<QLabel *>("datasetProse")) target = label;
            check(wheelScrollsPage(target, bar), "the wheel over the " + tabs->tabText(index) + " tab scrolls the page");
        }
        hub.resize(1200, 860);
        pump(150);
    }
    if (tabs) { tabs->setCurrentIndex(1); capture(&hub, "hub-dataset-structure"); tabs->setCurrentIndex(2); capture(&hub, "hub-dataset-rows"); }
    QPushButton *back = nullptr;
    waitFor([&] {
        back = nullptr;
        for (auto *button : view->findChildren<QPushButton *>("hubBack")) if (button->isVisible()) back = button;
        return back != nullptr;
    });
    if (back) back->click();
    check(back && !view->showingDetails() && waitFor([&hub] { return hub.findChildren<QFrame *>("datasetHubRow").size() == 3; }),
          "Back returns to the dataset list");
    qaRow = nullptr;
    for (auto *frame : hub.findChildren<QFrame *>("datasetHubRow")) if (frame->property("repo").toString() == "org/qa") qaRow = frame;
    check(qaRow && qaRow->property("selected").toBool(), "Back marks the dataset that was open");
    view->openDetails("org/qa");
    check(!view->findChild<QLabel *>("datasetDetailNote") && view->findChild<QLabel *>("hubDetailTitle"),
          "a page opened before shows at once, without Loading…");
    view->backToList();
    QPushButton *modelsTab = nullptr;
    for (auto *button : hub.findChildren<QPushButton *>("hubViewTab")) if (button->text() == "Models") modelsTab = button;
    if (modelsTab) modelsTab->click();
    check(!hub.datasetView()->isVisible(), "Models returns to the model list");
}
// MAGNITE_DATASET_LIVE=<url of a standalone backend>: the Datasets view and the pages of
// MAGNITE_DATASET_LIVE_REPOS (comma-separated) with real Hub data, saved to MAGNITE_DATASET_CAPTURES,
// and the wheel checked on every tab. For a look at real cards; not part of the regular checks.
void datasetLiveChecks() {
    const auto url = qEnvironmentVariable("MAGNITE_DATASET_LIVE");
    if (url.isEmpty()) return;
    auto waitLong = [](const std::function<bool()> &ready) { for (int i = 0; i < 30 && !ready(); ++i) waitFor(ready); return ready(); };
    BackendClient client;
    client.setBaseUrl(url);
    ModelHubPanel hub;
    hub.resize(1280, 900);
    hub.setBackendClient(&client);
    hub.show();
    for (auto *button : hub.findChildren<QPushButton *>("hubViewTab")) if (button->text() == "Datasets") button->click();
    check(waitLong([&hub] { return !hub.findChildren<QFrame *>("datasetHubRow").isEmpty(); }), "live: the Hub's datasets are listed");
    capture(&hub, "live-cards");
    auto *view = hub.datasetView();
    QScrollArea *pageScroll = nullptr;
    for (auto *area : hub.findChildren<QScrollArea *>()) if (area->widget() == view) pageScroll = area;
    for (const auto &repo : qEnvironmentVariable("MAGNITE_DATASET_LIVE_REPOS").split(',', Qt::SkipEmptyParts)) {
        // The last page's widgets are deleted on the next turn of the event loop: wait for them to go.
        waitFor([view] { return view->findChildren<QTabWidget *>("hubDetailTabs").isEmpty(); });
        view->openDetails(repo);
        const bool loaded = waitLong([view] { return view->findChild<QTabWidget *>("hubDetailTabs") != nullptr; });
        auto *tabs = view->findChild<QTabWidget *>("hubDetailTabs");
        check(loaded && tabs, "live: " + repo + " opens");
        for (int index = 0; tabs && index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            pump(300);
            capture(&hub, "live-" + QString(repo).replace('/', '_') + "-" + QString::number(index));
            QWidget *target = tabs->currentWidget();
            if (auto *table = target->findChild<QTableWidget *>()) target = table->viewport();
            else if (auto *text = target->findChild<QTextBrowser *>()) target = text->viewport();
            else if (auto *label = target->findChild<QLabel *>("datasetProse")) target = label;
            if (pageScroll) check(wheelScrollsPage(target, pageScroll->verticalScrollBar()), "live: the wheel scrolls " + repo + "'s " + tabs->tabText(index) + " tab");
        }
        view->backToList();
    }
}

// Closing Training while its requests are unanswered must not touch the panel that is gone. A stale reply
// crashes only when the freed memory was reused, so run this with MallocScribble=1 to make a mistake certain.
void trainingClosedChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    fixture.routes["/models"] = "[]";
    fixture.routes["/datasets"] = "[]";
    fixture.routes["/training/capabilities"] = R"({"quantization":true})";
    fixture.routes["/training/telemetry"] = R"({"accelerator":"SYSTEM","used_bytes":1,"total_bytes":2})";
    const auto running = trainingJob("run1", "tone-v1", "running", "2026-12-04T10:00:00Z");
    const auto done = trainingJob("run2", "tone-v2", "done", "2026-12-05T10:00:00Z");
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    // Opens the page, sends one more request, closes the page with it unanswered, then lets the reply arrive.
    const auto close = [&](const QJsonObject &job, const QStringList &paths, const std::function<void(TrainingPanel &)> &act) {
        fixture.requests.clear();
        fixture.delays.clear();
        fixture.routes["/training/jobs"] = json(QJsonArray{job});
        fixture.routes["/training/status/run1"] = json(job);
        if (!act) for (const auto &path : paths) fixture.delays[path.section(' ', 1)] = 400;
        auto training = std::make_unique<TrainingPanel>();
        training->resize(1300, 900);
        training->setBackendClient(&client);
        training->show();
        if (act) {
            auto *runs = training->findChild<QListWidget *>("trainingRuns");
            check(waitFor([runs] { return runRowIds(runs).size() == 1; }), "the run is listed");
            pump(60);
            for (const auto &path : paths) fixture.delays[path.section(' ', 1)] = 400;
            fixture.requests.clear();   // only a request sent from here on is still unanswered below
            act(*training);
        }
        const auto sent = [&] { return std::all_of(paths.begin(), paths.end(), [&](const QString &path) { return fixture.requests.contains(path); }); };
        check(waitFor(sent), "Training asks for " + paths.join(", ") + ": " + fixture.requests.join(", "));
        training.reset();
        pump(700);
        check(true, "closing Training ignores the late reply to " + paths.join(", "));
    };
    close(running, {"GET /models", "GET /datasets", "GET /training/capabilities", "GET /training/telemetry", "GET /training/jobs"}, {});
    close(running, {"GET /training/status/run1"}, [](TrainingPanel &) {});
    fixture.routes["/training/cancel/run1"] = "{}";
    close(running, {"POST /training/cancel/run1"}, [](TrainingPanel &training) {
        if (auto *stop = runMenuAction(training, "Stop run")) stop->trigger();
    });
    fixture.routes["/training/jobs/run2"] = "";
    fixture.codes["/training/jobs/run2"] = 204;
    close(done, {"DELETE /training/jobs/run2"}, [](TrainingPanel &training) {
        answerConfirmation(true);
        if (auto *remove = runMenuAction(training, "Delete run…")) remove->trigger();
    });
}
}

// Evaluate: an evaluation still running when the dialog opens is followed, and can be cancelled.
void evaluationCancelChecks() {
    RouteFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens"); return; }
    const auto report = [](const QString &status) {
        return QJsonObject{{"id", "e1"}, {"revision", 2}, {"status", status}, {"total", 5}, {"done", 1}, {"passed", 1},
                           {"cases", QJsonArray{}}, {"fields", QJsonObject{}}};
    };
    fixture.routes["/blueprints/b1/evaluation-cases"] = json(QJsonObject{{"cases", QJsonArray{}}});
    fixture.routes["/blueprints/b1/evaluations"] = json(QJsonArray{report("running")});
    fixture.routes["/blueprints/evaluations/e1"] = json(report("running"));
    fixture.routes["/blueprints/evaluations/e1/cancel"] = json(QJsonObject{{"detail", "not now"}});
    fixture.codes["/blueprints/evaluations/e1/cancel"] = 409;
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    BlueprintPreview preview(client, nullptr);
    QWidget parent;
    bool ran = false;
    QTimer::singleShot(0, &parent, [&] {
        QPointer<QDialog> dialog(qobject_cast<QDialog *>(QApplication::activeModalWidget()));
        if (!dialog) return;
        const auto named = [&](const QString &start) -> QPushButton * {
            for (auto *button : dialog->findChildren<QPushButton *>())
                if (button->text().startsWith(start)) return button;
            return nullptr;
        };
        const auto shows = [&](const QString &text) {
            for (auto *label : dialog->findChildren<QLabel *>())
                if (label->isVisible() && label->text().contains(text)) return true;
            return false;
        };
        auto *run = named("Evaluate revision"), *cancel = named("Cancel evaluation");
        check(run && cancel, "Evaluate has a run and a cancel button");
        if (run && cancel) {
            check(waitFor([&] { return cancel->isVisible() && !run->isEnabled(); }), "a running evaluation is followed and can be cancelled");
            cancel->click();
            check(!cancel->isEnabled(), "Cancel is sent once");
            check(waitFor([&] { return cancel->isEnabled() && shows("not now"); }), "a refused cancel says why and can be tried again");
            fixture.codes["/blueprints/evaluations/e1/cancel"] = 204;
            fixture.routes["/blueprints/evaluations/e1/cancel"] = {};
            cancel->click();
            check(waitFor([&] { return fixture.requests.count("POST /blueprints/evaluations/e1/cancel") == 2; }), "Cancel asks the backend to stop");
            fixture.routes["/blueprints/evaluations/e1"] = json(report("cancelled"));
            check(waitFor([&] { return !cancel->isVisible() && run->isEnabled() && shows("cancelled"); }), "a cancelled evaluation says so and another can start");
            ran = true;
        }
        dialog->accept();
    });
    openBlueprintEvaluation(preview, &parent, QJsonObject{{"id", "b1"}, {"revision", 2}, {"nodes", QJsonArray{}}});
    check(ran, "the Evaluate dialog was checked");
}

// Names, licences, sample rows and dataset cards come from other people: an image written in them is never
// opened, in a label, a tooltip or the card reader. On Windows `//host/share` would contact that computer.
void outsideTextChecks() {
    QTemporaryDir folder;
    const QString file = folder.filePath("red.png");
    QImage picture(40, 40, QImage::Format_RGB32);
    picture.fill(Qt::red);
    check(folder.isValid() && picture.save(file), "a picture to look for is saved");
    const auto drawn = [](QWidget *widget) {
        const QImage image = widget->grab().toImage();
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (const QColor c = image.pixelColor(x, y); c.red() > 240 && c.green() < 20 && c.blue() < 20) return true;
        return false;
    };
    const auto tip = []() -> QLabel * {
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->inherits("QTipLabel") && widget->isVisible()) return qobject_cast<QLabel *>(widget);
        return nullptr;
    };
    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    auto *asked = new QLabel(&window);
    asked->setTextFormat(Qt::RichText);
    auto *wrapped = new QLabel(&window);
    wrapped->setWordWrap(true);
    auto *selectable = new QLabel(&window);
    selectable->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *later = new QLabel("plain", &window);
    auto *reader = new DocsTextView(&window);
    for (QWidget *widget : std::initializer_list<QWidget *>{asked, wrapped, selectable, later, reader}) layout->addWidget(widget);
    const QString image = "A name <img src=\"" + file + "\"> here";
    asked->setText(image);
    wrapped->setText(image);
    selectable->setText(image);
    reader->setReferenceMarkdown("Card ![a](" + file + ")\n\n" + image);
    window.resize(500, 600);
    window.show();
    pump();
    later->setText(image);
    pump();
    check(drawn(asked), "a label that asks for HTML draws its picture (so the checks below can fail)");
    check(!drawn(wrapped) && !drawn(selectable) && !drawn(later), "a label shows an image tag as text, whenever it is set");
    check(wrapped->text() == image, "the label keeps the text it was given");
    check(!drawn(reader), "a dataset card draws no picture");
    for (const QString &text : {image, QString("<b>x</b>" + image)}) {   // a new tooltip, then the same one with new text
        QToolTip::showText(window.mapToGlobal(QPoint(10, 10)), text, &window, QRect(), 10000);
        auto *label = tip();
        check(label && label->text() == text && !drawn(label), "a tooltip shows an image tag as text");
    }
    QToolTip::hideText();
}

int runBehaviourChecks(const QString &only) {
    failures = 0;
    adapterNameChecks();
    adapterVariantChecks();
    adapterDownloadChecks();
    adapterTabChecks();
    adapterLibraryChecks();
    adapterModelChecks();
    libraryLinkChecks();
    chatEngineChecks();
    chatAdapterMenuChecks();
    datasetDownloadsPageChecks();
    systemDialogChecks();
    if (only == "adapters") {
        fprintf(stderr, "[behaviour] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
        return failures;
    }
    outsideTextChecks();
    evaluationCancelChecks();
    modelLabelChecks();
    trainingModelListChecks();
    chatPickerChecks();
    trainingFormatChecks();
    trainingRunNumbersChecks();
    trainingRunListChecks();
    memoryUnitChecks();
    modelFactChecks();
    memoryFitChecks();
    hubCardChecks();
    trainingStopChecks();
    runDeleteChecks();
    liveRunDeleteChecks();
    trainingClosedChecks();
    baselineChooserChecks();
    runNameChecks();
    staleDatasetChecks();
    memoryAdviceChecks();
    trainingLabelChecks();
    emptyStudioChecks();
    qloraAvailabilityChecks();
    runResultChecks();
    runModelNameChecks();
    datasetPreviewChecks();
    largeTextLabelChecks();
    comboOpenChecks();
    hubTaskChecks();
    downloadEtaChecks();
    variantDownloadChecks();
    cardFillerChecks();
    deviceWordingChecks();
    cardFitChecks();
    compareChecks();
    datasetImportFileChecks();
    datasetImportHubChecks();
    datasetCardChecks();
    datasetHubViewChecks();
    datasetLoadMoreChecks();
    datasetLiveChecks();
    fprintf(stderr, "[behaviour] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
