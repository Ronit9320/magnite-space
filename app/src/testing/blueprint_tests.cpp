#include "testing/blueprint_tests.h"
#include "testing/blueprint_test_support.h"

#include "backend_client.h"
#include "appstate.h"
#include "backend_manager.h"
#include "panels/blueprintactivity.h"
#include "panels/blueprintautomation.h"
#include "panels/blueprintconnections.h"
#include "panels/blueprintnodefields.h"
#include "panels/blueprintlauncher.h"
#include "panels/blueprintnewproject.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintui.h"
#include "panels/documentpicker.h"
#include "panels/blueprintpreview.h"
#include "panels/blueprinttopbar.h"
#include "panels/blueprintquickadd.h"
#include "panels/chatpanel.h"
#include "panels/workflowinputs.h"
#include "widgets/attachmenttray.h"
#include "theme.h"
#include "widgets/blueprintscene.h"
#include "widgets/blueprintview.h"
#include "widgets/modelpicker.h"

#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfWriter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QTemporaryDir>
#include <QListWidget>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>

using namespace BlueprintTest;

namespace {

// The quick-add menu if it is open.
BlueprintQuickAdd *openQuickAdd(QWidget &panel) {
    for (auto *menu : panel.findChildren<BlueprintQuickAdd *>())
        if (menu->isVisible()) return menu;
    return nullptr;
}

// Types a search into the open quick-add menu and adds the first match.
bool quickAddFirst(QWidget &panel, const QString &query) {
    auto *menu = openQuickAdd(panel);
    auto *search = menu ? visibleNamed<QLineEdit>(*menu, "Search nodes to add") : nullptr;
    if (!search) return false;
    search->setText(query);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QCoreApplication::sendEvent(search, &enter);
    pump();
    return true;
}

// The In this workflow list, shown or not: the compact rule may have closed the library it sits in.
QListWidget *nodeTree(QWidget &panel) {
    for (auto *list : panel.findChildren<QListWidget *>())
        if (list->accessibleName() == "Workflow nodes") return list;
    return nullptr;
}

QString modelId(QString repo) {
    return "huggingface:" + repo.replace("/", "--");
}


bool runModelBlueprintAcceptance(BlueprintPreview &session, BlueprintPanel &panel,
    const QString &model, const QString &reasoningModel, const QString &captures) {
    const auto check = [](bool passed, const char *step) {
        fprintf(stderr, "[blueprints-model] %s %s\n", passed ? "ok:" : "FAIL:", step);
        return passed;
    };
    const auto publishedRevision = [&](const QString &id) {
        for (const auto &value : session.published()) {
            const auto entry = value.toObject();
            if (entry["id"] == id) return entry["revision"].toInt();
        }
        return 0;
    };
    const auto back = [&] {
        if (auto *button = visibleNamed<QPushButton>(panel, "Back to library")) button->click();
        pump();
    };
    back();
    if (auto *create = visibleButton(panel, "Create new")) create->click();
    pump();
    const QString name = "Local adapter acceptance";
    if (auto *title = visibleNamed<QLineEdit>(panel, "Name")) title->setText(name);
    if (auto *create = visibleButton(panel, "Create blueprint")) create->click();
    pump();
    QJsonObject draft;
    for (const auto &value : session.saved())
        if (value.toObject()["name"] == name) draft = value.toObject();
    if (!check(!draft["id"].toString().isEmpty() && draft["nodes"].toArray().isEmpty(),
               "the desktop creates a blank draft")) return false;
    const auto id = draft["id"].toString();
    auto answer = session.makeNode("generate", "answer", 230, 0);
    answer["prompt"] = "Answer the user with a brief factual answer.";
    answer["response"] = "text";
    answer["maxTokens"] = 24;
    draft["nodes"] = QJsonArray{session.makeNode("input", "question", 0, 0), answer,
                               session.makeNode("output", "result", 460, 0)};
    draft["edges"] = QJsonArray{edge("question", "value", "answer", "value"), edge("answer", "value", "result", "value")};
    if (!session.saveBlueprint(draft)) return false;
    const auto open = [&] {
        if (!openFromLibrary(panel, name)) return false;
        pump();
        return true;
    };
    back();
    if (!check(open(), "the draft reopens from the native library")) return false;
    auto *tree = nodeTree(panel);
    if (!tree || tree->count() != 3)
        return check(false, "the Model node appears in the workflow list");
    tree->setCurrentRow(1);
    pump();

    // Enter the actual modal selector and wait for the checkpoint options request.
    QElapsedTimer dialogTime;
    QTimer driver;
    driver.setInterval(100);
    auto bindingDriver = QObject::connect(&driver, &QTimer::timeout, &panel, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *checkpoints = visibleNamed<QComboBox>(*dialog, "Local checkpoint");
        if (dialogTime.elapsed() > 20000) {
            fprintf(stderr, "[blueprints-model] Checkpoint picker entries: %d\n", checkpoints ? checkpoints->count() : 0);
            for (const auto *error : dialog->findChildren<QLabel *>("blueprintError"))
                if (error->isVisible()) fprintf(stderr, "[blueprints-model] %s\n", qUtf8Printable(error->text()));
            if (!captures.isEmpty()) dialog->grab().save(QDir(captures).filePath("model-checkpoint-picker.png"));
            dialog->reject();
            return;
        }
        if (!checkpoints || checkpoints->findData(modelId(model)) < 0) return;
        checkpoints->setCurrentIndex(checkpoints->findData(modelId(model)));
        if (auto *save = visibleButton(*dialog, "Save changes"); save && save->isEnabled()) save->click();
    });
    dialogTime.start();
    driver.start();
    if (!triggerNodeMenu(panel.findChild<BlueprintView *>(), panel.findChild<BlueprintView *>()->selection(), "Configure node…"))
        fprintf(stderr, "[blueprints-model] Configure node… unavailable after selecting the model\n");
    driver.stop();
    QObject::disconnect(bindingDriver);
    if (!check(session.blueprint(id)["nodes"].toArray().at(1).toObject()["model"] == modelId(model),
               "the Model node binds the local checkpoint in the desktop picker")) return false;
    if (auto *save = visibleButton(panel, "Publish")) save->click();
    if (!check(waitFor([&] { return publishedRevision(id) == 1 && visibleText(panel, "Revision 1"); }),
               "the model graph publishes revision 1")) return false;

    const QString question = "What is the capital of the United Kingdom?";
    const QJsonArray examples{
        QJsonObject{{"inputs", QJsonObject{{"value", question}}}, {"outputs", QJsonObject{{"value", "London."}}}},
        QJsonObject{{"inputs", QJsonObject{{"value", "Name the capital of the United Kingdom."}}},
                    {"outputs", QJsonObject{{"value", "London."}}}}};
    bool submitted = false;
    auto jobDriver = QObject::connect(&driver, &QTimer::timeout, &panel, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        if (dialogTime.elapsed() > 120000) { dialog->reject(); return; }
        if (!submitted) {
            auto *editor = visibleNamed<QPlainTextEdit>(*dialog, "Typed examples (JSON array)");
            auto *queue = visibleButton(*dialog, "Queue training");
            if (editor && queue && queue->isEnabled()) {
                editor->setPlainText(BlueprintPreview::jsonText(examples));
                submitted = true;
                queue->click();
            }
            return;
        }
        auto *jobs = visibleNamed<QComboBox>(*dialog, "Training jobs for this node");
        if (!jobs) return;
        for (int i = 1; i < jobs->count(); ++i) {
            if (jobs->itemText(i).endsWith(" · error")) {
                fprintf(stderr, "[blueprints-model] %s\n", qUtf8Printable(jobs->itemData(i, Qt::ToolTipRole).toString()));
                dialog->reject();
                return;
            }
            if (!jobs->itemData(i, Qt::UserRole + 1).toBool()) continue;
            jobs->setCurrentIndex(i);
            if (auto *bind = visibleButton(*dialog, "Bind completed adapter"); bind && bind->isEnabled()) bind->click();
            return;
        }
    });
    dialogTime.restart();
    driver.start();
    if (auto *training = visibleButton(panel, "Training jobs…")) training->click();
    driver.stop();
    QObject::disconnect(jobDriver);
    const auto trained = session.blueprint(id);
    const auto adapter = trained["nodes"].toArray().at(1).toObject()["adapter"].toString();
    if (!check(submitted && publishedRevision(id) == 2 && !adapter.isEmpty(),
               "the desktop queues real training and binds the completed adapter as revision 2")) return false;

    const auto latest = [&] {
        const auto runs = session.runs(id);
        return runs.isEmpty() ? QJsonObject{} : runs.first().toObject();
    };
    const auto runInEditor = [&](const QString &buttonText) {
        if (auto *input = visibleNamed<QPlainTextEdit>(panel, "Run input")) input->setPlainText(question);
        const auto before = latest()["id"].toString();
        auto *start = visibleButton(panel, buttonText);
        if (!start || !start->isEnabled()) {
            fprintf(stderr, "[blueprints-model] Run action unavailable: %s\n", qUtf8Printable(buttonText));
            return false;
        }
        start->click();
        const bool finished = waitFor([&] {
            const auto run = latest();
            if (run["id"] != before && (run["status"] == "passed" || run["status"] == "failed")) return true;
            for (const auto *error : panel.findChildren<QLabel *>("blueprintError"))
                if (error->isVisible() && !error->text().isEmpty()) return true;
            return false;
        }, 35000);
        if (!finished || latest()["status"] != "passed") {
            for (const auto *error : panel.findChildren<QLabel *>("blueprintError"))
                if (error->isVisible()) fprintf(stderr, "[blueprints-model] %s\n", qUtf8Printable(error->text()));
            fprintf(stderr, "[blueprints-model] Latest run: %s\n", qUtf8Printable(BlueprintPreview::jsonText(latest())));
            return false;
        }
        return true;
    };
    pump(); // The completed-job dialog rebuilds the inspector before it closes.
    auto *test = visibleButton(panel, "Test this node");
    if (!check(test && test->isEnabled(), "the trained node offers a desktop test")) return false;
    test->click();
    pump();
    if (!check(runInEditor("Test node") && latest()["target"] == "answer",
               "the bound Model node passes its isolated desktop test")) return false;
    if (auto *target = visibleNamed<QComboBox>(panel, "Run target")) target->setCurrentIndex(0);
    if (!check(runInEditor("Start run") && latest()["revision"].toInt() == 2,
               "Blueprints runs the complete trained graph on revision 2")) return false;
    const auto editorRun = latest();
    if (!captures.isEmpty()) panel.grab().save(QDir(captures).filePath("trained-blueprint-run.png"));
    back();
    if (!check(open() && visibleText(panel, "Revision 2"), "the trained revision reopens from the native library")) return false;
    // Rewritten (projects, Phase 3): the Run tab replaced the Run a workflow page.
    panel.showRunTab(id);
    if (!check(waitFor([&] { return panel.showingRunTab() && visibleNamed<QPlainTextEdit>(panel, "Run input"); }),
               "the Run tab loads inputs from the saved trained revision")) return false;
    visibleNamed<QPlainTextEdit>(panel, "Run input")->setPlainText(question);
    const auto send = [&] { return visibleButton(panel, "Start run"); };
    if (waitFor([&] { return send() && send()->isEnabled(); })) send()->click();
    const bool tabFinished = waitFor([&] {
        const auto run = latest();
        return run["id"] != editorRun["id"] && (run["status"] == "passed" || run["status"] == "failed");
    }, 35000);
    if (!check(tabFinished && latest()["status"] == "passed" && latest()["revision"].toInt() == 2 &&
               latest()["result"] == editorRun["result"], "the Run tab runs the same saved revision and returns the same result")) return false;
    if (!captures.isEmpty()) panel.grab().save(QDir(captures).filePath("trained-blueprint-run-tab.png"));

    auto linked = trained;
    auto linkedNodes = linked["nodes"].toArray();
    auto linkedModel = linkedNodes.at(1).toObject();
    linkedModel.remove("adapter");
    // An older graph: its Model node still has the LoRA adapter pin the Adapter node links to.
    auto linkedIn = linkedModel["in"].toArray();
    linkedIn.append(QJsonObject{{"id", "adapter"}, {"name", "LoRA adapter"}, {"type", "adapter-ref"},
                                {"schema", QJsonObject{{"type", "string"}}}});
    linkedModel["in"] = linkedIn;
    linkedNodes.replace(1, linkedModel);
    linkedNodes.append(session.makeNode("lora", "lora", 230, 180));
    auto linkedEdges = linked["edges"].toArray();
    linkedEdges.append(edge("lora", "adapter", "answer", "adapter"));
    linked["nodes"] = linkedNodes;
    linked["edges"] = linkedEdges;
    linked["dirty"] = true;
    if (!session.saveBlueprint(linked)) return false;
    back();
    if (!open()) return false;
    tree = nodeTree(panel);
    const auto adapterNode = session.blueprint(id)["nodes"].toArray().at(3).toObject()["id"].toString();
    const auto adapterLinks = session.blueprint(id)["edges"].toArray();
    if (!check(tree && tree->count() == 4 && std::count_if(adapterLinks.cbegin(), adapterLinks.cend(), [&](const auto &e) {
                   return e.toObject()["from"] == adapterNode; }) == 1,
               "the workflow list shows the Adapter node, which has one outgoing link")) return false;
    tree->setCurrentRow(3);
    pump();
    const auto adapterDriver = QObject::connect(&driver, &QTimer::timeout, &panel, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        if (dialogTime.elapsed() > 20000) { dialog->reject(); return; }
        auto *adapters = visibleNamed<QComboBox>(*dialog, "Trained adapter");
        if (!adapters || adapters->findData(adapter) < 0) return;
        adapters->setCurrentIndex(adapters->findData(adapter));
        if (auto *save = visibleButton(*dialog, "Save changes")) save->click();
    });
    dialogTime.restart();
    driver.start();
    triggerNodeMenu(panel.findChild<BlueprintView *>(), panel.findChild<BlueprintView *>()->selection(), "Configure node…");
    driver.stop();
    QObject::disconnect(adapterDriver);
    if (!check(session.blueprint(id)["nodes"].toArray().at(3).toObject()["adapter"] == adapter,
               "the Adapter node can select the real trained weights")) return false;
    if (auto *save = visibleButton(panel, "Publish")) save->click();
    if (!check(waitFor([&] { return publishedRevision(id) == 3 && visibleText(panel, "Revision 3"); }),
               "the LoRA link persists on a new revision")) return false;
    pump();
    if (!captures.isEmpty()) panel.grab().save(QDir(captures).filePath("linked-adapter-graph.png"));
    tree->setCurrentRow(1);
    pump();
    if (auto *testLinked = visibleButton(panel, "Test this node")) testLinked->click();
    if (!check(runInEditor("Test node") && latest()["target"] == "answer",
               "an isolated checkpoint test resolves the linked LoRA adapter")) return false;
    if (auto *target = visibleNamed<QComboBox>(panel, "Run target")) target->setCurrentIndex(0);
    if (!check(runInEditor("Start run") && latest()["revision"].toInt() == 3 &&
               latest()["result"] == editorRun["result"], "local generation uses the linked adapter")) return false;

    // A full run of an edited draft from the canvas offers to save a revision first.
    if (auto *build = visibleButton(panel, "Build")) build->click();
    if (auto *list = nodeTree(panel)) list->setCurrentRow(0);
    pump();
    if (auto *name = visibleNamed<QLineEdit>(panel, "Name (optional)")) {
        name->setText(name->text() + " (edited)");
        name->setModified(true);
        emit name->editingFinished();
        pump();
    }
    bool offered = false;
    QTimer::singleShot(0, &panel, [&] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            offered = visibleText(*dialog, "saved revision");
            if (auto *save = visibleButton(*dialog, "Save and run")) save->click();
            else dialog->reject();
        }
    });
    const auto beforeCanvas = latest()["id"].toString();
    if (auto *run = visibleNamed<QPushButton>(panel, "Run")) run->click();
    if (!check(offered && waitFor([&] {
                   const auto run = latest();
                   return publishedRevision(id) == 4 && run["id"] != beforeCanvas && run["revision"].toInt() == 4
                       && (run["status"] == "passed" || run["status"] == "failed");
               }, 180000),
               "Run on an edited draft offers to save a revision and runs it")) return false;

    if (reasoningModel.isEmpty()) return true;
    const QJsonObject integer{{"type", "integer"}};
    const QJsonObject resultSchema{{"type", "object"}, {"required", QJsonArray{"result"}},
        {"properties", QJsonObject{{"result", integer}}}, {"additionalProperties", false}};
    auto reason = session.makeNode("reason", "reason", 0, 0);
    reason["in"] = QJsonArray{QJsonObject{{"id", "index"}, {"type", "integer"}, {"schema", integer}}};
    reason["out"] = QJsonArray{QJsonObject{{"id", "answer"}, {"type", "object"}, {"schema", resultSchema}}};
    reason["prompt"] = "Multiply 17 by 23 and add the number provided by the user. "
        "After reasoning, output a JSON object with one key named \"result\" and an integer value.";
    reason["maxTokens"] = 1200;
    auto checkReasoning = [&](const QString &repo) {
        reason["model"] = modelId(repo);
        auto response = std::make_shared<QJsonObject>();
        const QJsonObject graph{{"id", BlueprintPreview::id()}, {"name", "Check typed reasoning"}, {"nodes", QJsonArray{reason}}};
        session.runLive(graph, QJsonObject{{"index", 2}}, "reason", {},
            [response](const auto &run, const auto &error) { *response = {{"run", run}, {"error", error}}; });
        waitFor([&] { return !response->isEmpty(); }, 20000);
        return *response;
    };
    if (!check(checkReasoning(model)["error"].toString().contains("explicit thinking"),
               "unsupported thinking reports the required checkpoint capability")) return false;
    const auto reasonRun = checkReasoning(reasoningModel)["run"].toObject()["id"].toString();
    return check(!reasonRun.isEmpty() && waitForState(session, reasonRun, "passed", 45000) &&
                 session.run(reasonRun)["result"].toObject()["reason"].toObject()["answer"].toObject()["result"].toInt() == 393,
                 "the second checkpoint produces the typed Reasoning answer 393");
}
}

// ---- Projects: the client calls against a recording service, and the offline fixture projects ----
namespace {

QJsonObject findSaved(const BlueprintPreview &preview, const QString &id) {
    for (const auto &value : preview.saved()) if (value.toObject()["id"] == id) return value.toObject();
    return {};
}

// Answers the project routes the client calls and records each request's method, target and body.
struct ProjectService : QTcpServer {
    QStringList targets;           // "METHOD /path?query"
    QJsonArray saved;              // GET /blueprints
    QSet<QString> broken;          // paths answered with a 500
    QHash<QString, QJsonObject> bodies;  // last body per "METHOD /path"
    QHash<QString, QJsonArray> nodes;    // a workflow's nodes, by its ID
    QJsonArray runs;                     // GET /blueprints/runs, and /runs/<id>
    QHash<QString, QJsonArray> approvals;  // GET /blueprints/runs/<id>/approvals
    QJsonArray documents;                  // GET /rag/documents
    QJsonArray models;                     // GET /blueprints/checkpoints
    QStringList added;                     // file names sent to POST /rag/documents
    QJsonArray listing{
        QJsonObject{{"id", "home"}, {"name", "My workflows"}, {"builtin", "workflows"}, {"tint", "orange"},
                    {"folder", "/data/tool-workspace"}, {"folder_exists", true}, {"workflow_count", 2}},
        QJsonObject{{"id", "examples"}, {"name", "Examples"}, {"builtin", "examples"}, {"tint", "slate"},
                    {"folder", "/data/tool-workspace/examples"}, {"folder_exists", true}, {"workflow_count", 9}},
        QJsonObject{{"id", "invoices"}, {"name", "Invoice sorter"}, {"builtin", QJsonValue()}, {"tint", "purple"},
                    {"folder", "/home/you/Magnite/projects/invoice-sorter"}, {"folder_exists", true},
                    {"workflow_count", 0}}};
    static QByteArray reply(int status, const QJsonDocument &doc) {
        const auto body = doc.isNull() ? QByteArray() : doc.toJson(QJsonDocument::Compact);
        return "HTTP/1.1 " + QByteArray::number(status) + " Fixture\r\nContent-Type: application/json\r\nContent-Length: "
               + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
    ProjectService() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes] {
                    bytes->append(socket->readAll());
                    const int end = bytes->indexOf("\r\n\r\n");
                    if (end < 0 || socket->property("answered").toBool()) return;
                    int length = 0;
                    for (const auto &line : bytes->left(end).split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                    if (bytes->size() < end + 4 + length) return;
                    socket->setProperty("answered", true);
                    const auto method = QString::fromUtf8(bytes->split(' ').value(0));
                    const auto target = QString::fromUtf8(bytes->split(' ').value(1));
                    const auto path = target.section('?', 0, 0);
                    const auto body = QJsonDocument::fromJson(bytes->mid(end + 4, length)).object();
                    targets << method + ' ' + target;
                    bodies[method + ' ' + path] = body;
                    QByteArray answer = reply(200, QJsonDocument(QJsonArray{}));
                    if (broken.contains(path)) answer = reply(500, QJsonDocument(QJsonObject{{"detail", "database disk image is malformed"}}));
                    else if (method == "GET" && path == "/blueprints") answer = reply(200, QJsonDocument(saved));
                    else if (method == "GET" && path == "/rag/documents") answer = reply(200, QJsonDocument(documents));
                    else if (method == "GET" && path == "/blueprints/checkpoints") answer = reply(200, QJsonDocument(models));
                    else if (method == "GET" && path == "/rag/activity")
                        answer = reply(200, QJsonDocument(QJsonObject{{"active", true}, {"kind", "ingest"}, {"total", 10}, {"done", 4}}));
                    else if (method == "POST" && path == "/rag/documents") {
                        const auto name = body["path"].toString().section('/', -1);
                        added << name;
                        if (name.startsWith("slow")) return;  // never answers: the client has to cancel
                        if (name.startsWith("scan"))
                            answer = reply(400, QJsonDocument(QJsonObject{{"detail", "No text extracted from this PDF. It may be a scan: pages saved as pictures cannot be read."}}));
                        else if (name.startsWith("offline"))
                            answer = reply(503, QJsonDocument(QJsonObject{{"detail", "Embeddings unavailable."}}));
                        else {
                            documents.append(QJsonObject{{"id", "id-" + name}, {"name", name}, {"kind", "pdf"}});
                            answer = reply(201, QJsonDocument(documents.last().toObject()));
                        }
                    }
                    else if (method == "GET" && path == "/blueprints/runs") {
                        QJsonArray listed;
                        for (const auto &value : runs)
                            if (!target.contains("active=true") || !value.toObject().contains("finished_at")) listed.append(value);
                        answer = reply(200, QJsonDocument(listed));
                    }
                    else if (method == "GET" && path.endsWith("/events")) answer = reply(404, QJsonDocument(QJsonObject{}));
                    else if (method == "GET" && path.endsWith("/approvals"))
                        answer = reply(200, QJsonDocument(approvals.value(path.section('/', 3, 3))));
                    else if (method == "GET" && path.startsWith("/blueprints/runs/")) {
                        answer = reply(404, QJsonDocument(QJsonObject{{"detail", "Blueprint run not found"}}));
                        for (const auto &value : runs)
                            if (value.toObject()["id"] == path.section('/', 3, 3)) answer = reply(200, QJsonDocument(value.toObject()));
                    }
                    else if (method == "GET" && path.startsWith("/blueprints/wf-"))
                        answer = reply(200, QJsonDocument(QJsonObject{{"id", path.section('/', 2, 2)}, {"revision", 1},
                            {"blueprint", QJsonObject{{"version", 1}, {"name", path.section('/', 2, 2)},
                                                      {"nodes", nodes.value(path.section('/', 2, 2))}, {"edges", QJsonArray{}}}}}));
                    else if (method == "POST" && path.startsWith("/blueprints/wf-") && path.endsWith("/runs"))
                        answer = reply(202, QJsonDocument(QJsonObject{{"id", "run-1"}, {"blueprint_id", path.section('/', 2, 2)},
                            {"name", "Read"}, {"revision", 1}, {"status", "queued"}, {"surface", "blueprints"},
                            {"created_at", "2026-12-21T10:00:00.000Z"}}));
                    else if (method == "GET" && path == "/blueprints/projects") answer = reply(200, QJsonDocument(listing));
                    else if (method == "GET" && path == "/blueprints/projects/templates")
                        answer = reply(200, QJsonDocument(QJsonArray{QJsonObject{{"id", "ask"}, {"name", "Ask my documents"}, {"workflows", 1},
                                                                                 {"needs", QJsonArray{"documents", "model_id"}}},
                                                                     QJsonObject{{"id", "a"}, {"name", "Summarize one file"}, {"workflows", 1}},
                                                                     QJsonObject{{"id", "b"}, {"name", "Literature table"}, {"workflows", 2}},
                                                                     QJsonObject{{"id", "c"}, {"name", "Support inbox triage"}, {"workflows", 6}}}));
                    else if (method == "POST" && path == "/blueprints/projects/import" && body["path"].toString().contains("broken"))
                        answer = reply(422, QJsonDocument(QJsonObject{{"detail", "That file is not a Magnite project"}}));
                    else if (method == "POST" && path == "/blueprints/projects/import") {
                        listing.append(QJsonObject{{"id", "imported"}, {"name", "Contracts"}, {"folder_exists", true},
                                                   {"folder", "/home/you/Magnite/projects/contracts"}});
                        answer = reply(201, QJsonDocument(listing.last().toObject()));
                    }
                    else if (method == "POST" && path == "/blueprints/projects" && body["name"] == "Taken")
                        answer = reply(409, QJsonDocument(QJsonObject{{"detail", "A project with that name exists"}}));
                    else if (method == "POST" && path == "/blueprints/projects" && body["name"] == "Claimed folder")
                        answer = reply(409, QJsonDocument(QJsonObject{{"detail", "That folder belongs to the project Examples"}}));
                    else if (method == "POST" && path == "/blueprints/projects") {
                        auto created = body;
                        created["id"] = "created";
                        created["workflows"] = body["template"] == "ask"
                            ? QJsonArray{QJsonObject{{"id", "wf-ask"}, {"name", "Ask my documents"}, {"revision", 1}}} : QJsonArray{};
                        if (body["template"] == "ask") {
                            listing.append(created);
                            auto workflow = created["workflows"].toArray().first().toObject();
                            workflow["project_id"] = "created";
                            saved.append(workflow);
                        }
                        answer = reply(201, QJsonDocument(created));
                    }
                    else if (method == "POST" && path == "/blueprints/examples") answer = reply(200, QJsonDocument(QJsonObject{}));
                    else if (method == "PUT" && path.startsWith("/blueprints/") && !path.startsWith("/blueprints/projects")) {
                        answer = reply(200, QJsonDocument(QJsonObject{{"id", path.section('/', 2, 2)}, {"revision", 1},
                            {"blueprint", QJsonObject{{"version", 1}, {"name", body["name"]}, {"nodes", body["nodes"]},
                                                      {"edges", body["edges"]}}}}));
                    }
                    socket->write(answer);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

// Drives the next folder dialog to pick this folder.
void chooseFolder(QWidget *owner, const QString &folder) {
    auto *poll = new QTimer(owner);
    QObject::connect(poll, &QTimer::timeout, poll, [poll, folder] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        poll->stop();
        poll->deleteLater();
        // Open the folder itself and close with done(), not selectFile() and accept(): accept() checks the typed
        // name against the dialog's file list, which fills in on a background thread. When that has not caught
        // up, it opens a "not found" box of its own that nothing closes, and the check hangs. With nothing
        // selected and the name box empty, a folder picker returns the folder it shows. (The box can hold a name:
        // opened at a folder that does not exist yet, the dialog puts that folder's name in it.)
        dialog->setDirectory(folder);
        if (auto *name = dialog->findChild<QLineEdit *>("fileNameEdit")) name->clear();
        static_cast<QDialog *>(dialog)->done(QDialog::Accepted);
    });
    poll->start(20);
}

// The project's Run tab against a service: which revision, inputs and folder a run is started with.
int checkRunTabCalls() {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    const auto waitFor = [](const std::function<bool()> &done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 3000) pump(20);
        return done();
    };
    ProjectService service;
    service.listen(QHostAddress::LocalHost, 0);
    const auto input = [](const QString &id) {
        return QJsonArray{QJsonObject{{"id", id}, {"kind", "input"}, {"name", id}, {"input_type", "json"}, {"inputs", QJsonObject{}},
                                      {"outputs", QJsonObject{{"value", QJsonObject{{"type", "string"}}}}}}};
    };
    service.nodes = {{"wf-a", input("request")}, {"wf-b", input("topic")}};
    const auto entry = [](const QString &id, const QString &name, const QString &project) {
        return QJsonObject{{"id", id}, {"name", name}, {"revision", 1}, {"project_id", project}};
    };
    service.saved = QJsonArray{entry("wf-a", "Read", "invoices"), entry("wf-b", "Sort", "invoices"), entry("wf-c", "Other", "home")};
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview live(client, nullptr);
    live.refreshProjects();
    live.refreshSaved();
    if (!check(waitFor([&] { return live.projects().size() == 3 && live.published().size() == 3; }), "the Run tab check has a project"))
        return failures;
    BlueprintPanel panel(&live);
    panel.resize(1060, 720);
    panel.show();
    panel.openProject("invoices");
    panel.showRunTab();
    pump(60);
    auto *picker = visibleNamed<QComboBox>(panel, "Workflow");
    auto *start = visibleButton(panel, "Start run");
    if (!check(picker && start && !start->isEnabled() && visibleText(panel, "Choose a workflow"),
               "with no workflow open, the Run tab asks for one")) return failures;
    QStringList offered;
    for (int i = 1; i < picker->count(); ++i) offered << picker->itemText(i);
    check(offered == QStringList{"Read · Rev 1", "Sort · Rev 1"},
          qUtf8Printable("it offers this project's workflows only: " + offered.join(", ")));
    picker->setCurrentIndex(picker->findData("wf-a"));
    check(waitFor([&] { return visibleNamed<QPlainTextEdit>(panel, "Run input"); }) && panel.showingRunTab()
              && visibleText(panel, "Enter text for request"),
          "the Run tab shows the selected workflow's inputs");
    check(visibleText(panel, "invoice-sorter"), "it names the project folder the run works in");
    check(!start->isEnabled(), "Start run waits for the inputs");
    const QString target = "POST /blueprints/wf-a/runs";
    const auto runWith = [&](const QString &text) {
        service.bodies.remove(target);
        if (auto *box = visibleNamed<QPlainTextEdit>(panel, "Run input")) box->setPlainText(text);
        waitFor([&] { return start->isEnabled(); });
        start->click();
        waitFor([&] { return service.bodies.contains(target); });
        waitFor([&] { return start->isEnabled(); });
        return service.bodies.value(target);
    };
    const QJsonObject plain{{"revision", 1}, {"mode", "local"}, {"inputs", QJsonObject{{"request", "hello"}}}};
    check(runWith("hello") == plain && service.targets.contains(target),
          "Start run sends the revision and inputs, and leaves the folder to the project");

    QTemporaryDir other;
    auto *change = panel.findChild<QPushButton *>("blueprintRunFolderChange");
    auto *reset = panel.findChild<QPushButton *>("blueprintRunFolderReset");
    if (check(change && change->isVisible() && reset && !reset->isVisible(), "the run's folder can be changed")) {
        chooseFolder(&panel, other.path());
        change->click();
        pump(40);
        check(reset->isVisible() && visibleText(panel, QFileInfo(other.path()).fileName()), "the Run tab names the chosen folder");
        auto elsewhere = plain;
        elsewhere["working_directory"] = QDir(other.path()).absolutePath();
        const QJsonObject sent = runWith("hello");
        check(sent == elsewhere, qUtf8Printable("a chosen folder is sent with the run: "
                                                + sent.value("working_directory").toString() + " (expected "
                                                + elsewhere.value("working_directory").toString() + ")"));
        reset->click();
        pump(40);
        check(!reset->isVisible() && runWith("hello") == plain, "Use project folder goes back to the project's");
    }

    // Unpublished edits stay out of a run started here: it uses the last saved revision, and says so.
    auto draft = live.blueprint("wf-a");
    if (draft.isEmpty()) draft = QJsonObject{{"id", "wf-a"}, {"revision", 1}, {"edges", QJsonArray{}}, {"project_id", "invoices"}};
    draft["name"] = "Read, edited";
    draft["dirty"] = true;
    draft["nodes"] = QJsonArray{live.makeNode("input", "renamed", 0, 0)};
    live.saveBlueprint(draft);
    panel.openBlueprint("wf-b");
    pump(60);
    panel.showRunTab("wf-a");
    check(waitFor([&] { return visibleText(panel, "Runs revision 1") && visibleText(panel, "Enter text for request"); })
              && runWith("hello") == plain,
          "a draft with unpublished edits runs its saved revision and says so");

    service.broken << "/blueprints/wf-a/runs";
    runWith("again");
    check(waitFor([&] { return visibleText(panel, "database disk image is malformed"); }), "a refused run says why");
    service.broken.clear();

    // One workflow in the project: nothing to choose.
    panel.openProject("home");
    panel.showRunTab();
    check(waitFor([&] { return picker->currentData().toString() == "wf-c"; }) && panel.showingRunTab(),
          "a project with one workflow opens it on the Run tab");
    live.deleteBlueprint("wf-a");
    return failures;
}

int checkProjectCalls() {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    const auto waitFor = [](const std::function<bool()> &done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 3000) pump(20);
        return done();
    };
    {
        ProjectService service;
        service.listen(QHostAddress::LocalHost, 0);
        BackendClient client;
        client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
        BlueprintPreview live(client, nullptr);
        int changes = 0;
        QObject::connect(&live, &BlueprintPreview::projectsChanged, [&changes] { ++changes; });
        live.refreshProjects();
        check(waitFor([&] { return live.projects().size() == 3; })
              && live.projects().at(0).toObject()["name"] == "My workflows" && changes > 0,
              "refreshProjects lists the service's projects, My workflows first");
        check(live.projectOf(QJsonObject{{"id", "x"}}) == "home"
              && live.projectOf(QJsonObject{{"id", "x"}, {"project_id", "invoices"}}) == "invoices"
              && live.projectOf(QJsonObject{{"id", "x"}, {"project_id", "gone"}}) == "home",
              "a blueprint without a known project belongs to My workflows");

        {
            // Export… writes the service's archive where asked; Import… opens the project the service makes.
            BlueprintLauncher launcher(&live);
            launcher.show();
            pump();
            QTemporaryDir disk;
            const auto archive = disk.filePath("invoice-sorter.zip");
            QStringList notices;
            // Reads and closes the next message box, whenever it opens.
            const auto dismiss = [&] {
                auto *poll = new QTimer(&launcher);
                QObject::connect(poll, &QTimer::timeout, [&notices, poll] {
                    auto *box = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                    if (!box) return;
                    poll->stop();
                    poll->deleteLater();
                    if (auto *body = box->findChild<QLabel *>("appMessageBody")) notices << body->text();
                    box->accept();
                });
                poll->start(20);
            };
            service.saved = QJsonArray{QJsonObject{{"id", "wf-a"}, {"name", "Read"}, {"revision", 1}, {"project_id", "invoices"}}};
            live.refreshSaved();
            check(waitFor([&] { return !BlueprintUi::findById(live.published(), "wf-a").isEmpty(); }), "the export check has a saved workflow");
            QJsonObject unsaved{{"id", "wf-a"}, {"name", "Read"}, {"revision", 1}, {"dirty", true}, {"project_id", "invoices"},
                                {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}};
            live.saveBlueprint(unsaved);
            dismiss();
            launcher.exportTo("invoices", archive);
            check(waitFor([&] { return !notices.isEmpty(); }) && QFileInfo(archive).size() > 0
                      && service.targets.contains("GET /blueprints/projects/invoices/export"),
                  "Export… saves the project's archive");
            // The message shortens the home folder to ~, and Windows keeps its temporary folder in there.
            const auto home = QDir::homePath();
            const auto shown = archive.startsWith(home + "/") ? "~" + archive.mid(home.size()) : archive;
            check(!notices.isEmpty() && notices.first().contains(shown) && notices.first().contains("1 workflow has unsaved edits"),
                  qUtf8Printable("it says where, and that unsaved edits are not in it: " + notices.join(" / ")));
            notices.clear();
            service.broken << "/blueprints/projects/invoices/export";
            const auto refused = disk.filePath("refused.zip");
            dismiss();
            launcher.exportTo("invoices", refused);
            check(waitFor([&] { return !notices.isEmpty(); }) && notices.first().contains("could not be exported")
                      && !QFileInfo::exists(refused), "a failed export says so and leaves no file");
            service.broken.clear();

            QStringList opened;
            QObject::connect(&launcher, &BlueprintLauncher::openRequested, [&](const QString &id) { opened << id; });
            launcher.importFrom("/data/contracts.zip");
            check(waitFor([&] { return !opened.isEmpty(); }) && opened == QStringList{"imported"}
                      && service.bodies.value("POST /blueprints/projects/import") == QJsonObject{{"path", "/data/contracts.zip"}}
                      && !live.project("imported").isEmpty(),
                  "Import… sends the file and opens the new project");
            notices.clear();
            opened.clear();
            dismiss();
            launcher.importFrom("/data/broken.zip");
            check(waitFor([&] { return !notices.isEmpty(); }) && notices.first().contains("not a Magnite project") && opened.isEmpty(),
                  qUtf8Printable("a refused import says why: " + notices.join(" / ")));

            // A draft the service has never seen moves here only.
            live.saveBlueprint(QJsonObject{{"id", "draft-only"}, {"name", "Sketch"}, {"revision", 0}, {"dirty", true},
                                           {"project_id", "home"}, {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}});
            QString moveError = "no answer";
            live.moveToProject("draft-only", "invoices", [&](const QJsonObject &, const QString &error) { moveError = error; });
            check(waitFor([&] { return moveError != "no answer"; }) && moveError.isEmpty()
                      && live.projectOf(live.blueprint("draft-only")) == "invoices"
                      && !service.targets.contains("PUT /blueprints/draft-only/project"),
                  qUtf8Printable("a never-saved draft moves without asking the service: " + moveError));
            live.deleteBlueprint("draft-only");
            live.deleteBlueprint("wf-a");
            service.listing.removeLast();
            service.saved = {};
            live.refreshSaved();
            pump(60);
            live.refreshProjects();
            waitFor([&] { return live.projects().size() == 3; });
        }

        QJsonObject created;
        live.createProject({{"name", "Ticket triage"}, {"tint", "green"}},
                           [&created](const QJsonObject &reply, const QString &) { created = reply; });
        check(waitFor([&] { return !created.isEmpty(); })
              && service.bodies.value("POST /blueprints/projects") == QJsonObject{{"name", "Ticket triage"}, {"tint", "green"}},
              "createProject posts the new project's fields");
        {
            // The New project dialog posts exactly the ProjectCreate fields, and puts a refusal under its field.
            BlueprintNewProjectDialog dialog(&live, "b");
            dialog.show();
            pump();
            auto *name = dialog.findChild<QLineEdit *>("projectNameField");
            auto *folder = dialog.findChild<QLineEdit *>("projectFolderField");
            auto *description = dialog.findChild<QPlainTextEdit *>("projectDescriptionField");
            auto *submit = dialog.findChild<QPushButton *>("projectCreate");
            auto *nameError = dialog.findChild<QLabel *>("projectNameError");
            auto *folderError = dialog.findChild<QLabel *>("projectFolderError");
            if (name && folder && description && submit && nameError && folderError) {
                name->setText("Taken");
                submit->click();
                check(waitFor([&] { return nameError->isVisible(); }) && nameError->text() == "A project with that name exists"
                          && !folderError->isVisible() && dialog.isVisible(),
                      "the service's 409 for a taken name shows under the name field");
                name->setText("Claimed folder");
                submit->click();
                check(waitFor([&] { return folderError->isVisible(); }) && !nameError->isVisible()
                          && folderError->text() == "That folder belongs to the project Examples",
                      "a refused folder shows under the folder field");
                name->setText("Papers");
                folder->setText("/data/projects/papers");
                emit folder->textEdited(folder->text());
                description->setPlainText("Reading list");
                service.bodies.remove("POST /blueprints/projects");
                submit->click();
                check(waitFor([&] { return !dialog.isVisible(); })
                          && service.bodies.value("POST /blueprints/projects")
                                 == QJsonObject{{"name", "Papers"}, {"description", "Reading list"}, {"tint", "orange"},
                                                {"folder", "/data/projects/papers"}, {"template", "b"}},
                      "the New project dialog posts the ProjectCreate fields and closes");
            } else {
                check(false, "the New project dialog has its fields");
            }
        }

        {
            // Left alone, the folder is only a preview: the service picks a free name such as ticket-triage-2.
            BlueprintNewProjectDialog dialog(&live);
            if (auto *name = dialog.findChild<QLineEdit *>("projectNameField")) name->setText("Ticket triage");
            check(!dialog.body().contains("folder"), "New project leaves an untouched folder for the service to choose");
            auto *description = dialog.findChild<QPlainTextEdit *>("projectDescriptionField");
            if (description) description->setPlainText(QString(600, 'x'));
            check(description && description->toPlainText().size() == 500, "a project description holds at most 500 characters");
        }
        {
            bool known = false;
            live.createProject({{"name", "Known"}}, [&](const QJsonObject &reply, const QString &) {
                known = !live.project(reply["id"].toString()).isEmpty();
            });
            check(waitFor([&] { return known; }), "a new project is listed before it opens");
        }
        {
            BlueprintLauncher launcher(&live);
            launcher.resize(1100, 700);
            launcher.show();
            if (auto *tabs = launcher.findChild<QTabBar *>("projectTabs")) tabs->setCurrentIndex(1);
            const auto shows = [&](const QString &text) {
                for (auto *label : launcher.findChildren<QLabel *>())
                    if (label->isVisible() && label->text().contains(text)) return true;
                return false;
            };
            check(waitFor([&] { return shows("6 workflows"); }) && !shows("0 workflows"),
                  "Templates shows the number of workflows the service reports");
            if (auto *tabs = launcher.findChild<QTabBar *>("projectTabs")) tabs->setCurrentIndex(0);
            service.targets.clear();
            launcher.relocate("invoices", "/home/you/found/invoice-sorter");
            check(waitFor([&] { return service.targets.contains("PUT /blueprints/projects/invoices"); })
                      && service.bodies.value("PUT /blueprints/projects/invoices")
                             == QJsonObject{{"folder", "/home/you/found/invoice-sorter"}}
                      && !service.targets.contains("POST /blueprints/projects/open"),
                  "Locate points that project at the folder, even one without its manifest");
            service.broken.insert("/blueprints/projects");
            live.refreshProjects();
            check(waitFor([&] { return shows("malformed"); }), "the launcher says why the projects could not be listed");
            service.broken.clear();
            live.refreshProjects();
            check(waitFor([&] { return !shows("malformed"); }), "the message goes once they can");
        }
        {
            // Edits on this computer keep their own graph, but the service decides the project and the date.
            service.saved = {QJsonObject{{"id", "wf-moved"}, {"revision", 1}, {"name", "Moved"}, {"project_id", "examples"},
                                         {"updated_at", "2026-12-20T10:00:00Z"}}};
            live.saveBlueprint(QJsonObject{{"id", "wf-moved"}, {"revision", 1}, {"name", "Moved"}, {"dirty", true},
                                           {"project_id", "invoices"}, {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}});
            live.refreshSaved();
            const auto entry = [&]() -> QJsonObject {
                for (const auto &value : live.saved()) if (value.toObject()["id"] == "wf-moved") return value.toObject();
                return {};
            };
            check(waitFor([&] { return live.projectOf(entry()) == "examples"; })
                      && entry()["updated_at"] == "2026-12-20T10:00:00Z" && entry()["dirty"].toBool(),
                  "a draft of a workflow moved elsewhere is listed in its new project with the service's date");
            live.deleteBlueprint("wf-moved");
            QJsonObject reply;
            live.publish(QJsonObject{{"id", "orphan"}, {"name", "Orphan"}, {"revision", 0}, {"project_id", "deleted"},
                                     {"nodes", QJsonArray{}}, {"edges", QJsonArray{}}},
                         [&reply](const QJsonObject &saved, const QString &) { reply = saved; });
            check(waitFor([&] { return !reply.isEmpty(); })
                      && service.targets.contains("PUT /blueprints/orphan?expected_revision=0&project_id=home"),
                  "a draft whose project was deleted is saved into My workflows");
        }
        {
            // A workflow that cannot be opened leaves the tab on the one still shown.
            service.saved = {QJsonObject{{"id", "wf-one"}, {"revision", 1}, {"name", "wf-one"}, {"project_id", "invoices"}},
                             QJsonObject{{"id", "wf-two"}, {"revision", 1}, {"name", "wf-two"}, {"project_id", "invoices"}}};
            live.refreshSaved();
            waitFor([&] { return live.published().size() == 2; });
            BlueprintPanel panel(&live);
            panel.resize(1280, 800);
            panel.show();
            panel.openProject("invoices");
            auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
            panel.openBlueprint("wf-one");
            waitFor([&] { return tabs && tabs->count() == 1; });
            panel.openBlueprint("wf-two");
            waitFor([&] { return tabs && tabs->count() == 2; });
            service.broken.insert("/blueprints/wf-one");
            bool told = false;
            QTimer closer;
            QObject::connect(&closer, &QTimer::timeout, [&] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { told = true; dialog->accept(); }
            });
            closer.start(30);
            if (tabs) tabs->setCurrentIndex(0);
            check(waitFor([&] { return told; }) && waitFor([&] { return tabs->tabText(tabs->currentIndex()) == "wf-two"; }),
                  "a workflow that fails to open leaves the tab on the one shown");
            closer.stop();
            service.broken.clear();
            service.saved = {};
            live.refreshSaved();
            check(waitFor([&] { return live.published().isEmpty() && tabs->count() == 0; }),
                  "workflows deleted elsewhere lose their tabs");
        }

        live.setCurrentProject("invoices");
        const auto graphId = BlueprintPreview::id();
        QJsonObject published;
        live.publish(QJsonObject{{"id", graphId}, {"name", "Sort one invoice"}, {"revision", 0}, {"nodes", QJsonArray{}},
                                 {"edges", QJsonArray{}}},
                     [&published](const QJsonObject &reply, const QString &) { published = reply; });
        const auto put = "PUT /blueprints/" + graphId + "?expected_revision=0&project_id=invoices";
        check(waitFor([&] { return !published.isEmpty(); }) && service.targets.contains(put)
              && !service.bodies.value("PUT /blueprints/" + graphId).contains("project_id"),
              "a new blueprint is saved into the open project, outside the graph body");
        check(live.projectOf(published) == "invoices", "the saved blueprint reports the open project");

        live.updateProject("invoices", {{"tint", "amber"}}, [](const QJsonObject &, const QString &) {});
        live.moveToProject(graphId, "home", [](const QJsonObject &, const QString &) {});
        live.deleteProject("invoices", [](const QJsonObject &, const QString &) {});
        live.openProjectFolder("/home/you/elsewhere", [](const QJsonObject &, const QString &) {});
        check(waitFor([&] {
                  return service.targets.contains("PUT /blueprints/projects/invoices")
                      && service.targets.contains("PUT /blueprints/" + graphId + "/project")
                      && service.targets.contains("DELETE /blueprints/projects/invoices")
                      && service.targets.contains("POST /blueprints/projects/open");
              }) && service.bodies.value("PUT /blueprints/" + graphId + "/project") == QJsonObject{{"project_id", "home"}}
              && service.bodies.value("POST /blueprints/projects/open") == QJsonObject{{"folder", "/home/you/elsewhere"}},
              "update, move, delete and open-folder call their project routes");
        client.abortAll();
        client.setBaseUrl({});
    }
    {
        BlueprintPreview offline(nullptr, false);
        const auto listed = offline.projects();
        bool missing = false;
        for (const auto &value : listed) missing |= !value.toObject()["folder_exists"].toBool();
        check(listed.size() == 4 && listed.at(0).toObject()["name"] == "My workflows"
              && listed.at(2).toObject()["name"] == "Invoice sorter" && missing,
              "offline previews list fixture projects, one with its folder missing");
        QString duplicate, builtin;
        offline.createProject({{"name", "invoice SORTER"}}, [&duplicate](const QJsonObject &, const QString &e) { duplicate = e; });
        offline.deleteProject(listed.at(0).toObject()["id"].toString(),
                              [&builtin](const QJsonObject &, const QString &e) { builtin = e; });
        check(duplicate == "A project with that name exists" && !builtin.isEmpty() && offline.projects().size() == 4,
              "offline previews refuse a duplicate name and deleting a built-in project");
        QJsonObject made;
        offline.createProject({{"name", "Ticket triage!"}}, [&made](const QJsonObject &reply, const QString &) { made = reply; });
        check(made["folder"].toString().endsWith("/Magnite/projects/ticket-triage") && offline.projects().size() == 5,
              "a new offline project gets a folder named from its slug");
    }
    return failures;
}

// A Search documents step limited to chosen documents keeps them, and its minimum score, through a save.
int checkDocumentScope(const QString &captures) {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    const auto waitFor = [](const std::function<bool()> &done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 3000) pump(20);
        return done();
    };
    ProjectService service;
    service.listen(QHostAddress::LocalHost, 0);
    service.documents = QJsonArray{QJsonObject{{"id", "doc-1"}, {"name", "contract"}, {"kind", "pdf"}},
                                   QJsonObject{{"id", "doc-2"}, {"name", "notes"}, {"kind", "md"}}};
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview live(client, nullptr);

    auto search = live.makeNode("search", "find", 0, 0);
    search["name"] = "Find";
    const auto save = [&](const QJsonObject &node) {
        QJsonObject saved;
        service.bodies.remove("PUT /blueprints/scoped");
        live.publish({{"id", "scoped"}, {"name", "Scoped"}, {"revision", 0}, {"dirty", true}, {"nodes", QJsonArray{node}},
                      {"edges", QJsonArray{}}}, [&saved](const QJsonObject &reply, const QString &) { saved = reply; });
        waitFor([&] { return !saved.isEmpty(); });
        return saved["nodes"].toArray().first().toObject();
    };
    const auto sent = [&] {
        return service.bodies.value("PUT /blueprints/scoped")["nodes"].toArray().first().toObject();
    };
    auto reopened = save(search);
    check(!sent().isEmpty() && !sent().contains("documents") && !sent().contains("min_score") && !reopened.contains("documents"),
          "a search of every document sends no document list");
    search["documents"] = QJsonArray{"doc-2"};
    search["min_score"] = 0.4;
    reopened = save(search);
    check(sent()["documents"].toArray() == QJsonArray{"doc-2"} && sent()["min_score"] == 0.4,
          "a limited search sends its documents and minimum score");
    check(reopened["documents"].toArray() == QJsonArray{"doc-2"} && reopened["min_score"] == 0.4,
          "a limited search keeps its documents and minimum score when it is opened again");

    const auto issuesWith = [&](const QJsonValue &documents) {
        auto node = search;
        if (documents.isUndefined()) node.remove("documents");
        else node["documents"] = documents;
        return live.issues({{"id", "scoped"}, {"nodes", QJsonArray{node}}, {"edges", QJsonArray{}}}).join('\n');
    };
    check(waitFor([&] { live.refreshOptions(); return live.documentsKnown(); }) && live.documents().size() == 2,
          "the editor knows the Knowledge documents");
    check(!issuesWith(QJsonValue::Undefined).contains("document") && !issuesWith(QJsonArray{"doc-1"}).contains("Knowledge"),
          "a search of everything, or of documents that exist, has no document issue");
    check(issuesWith(QJsonArray{}).contains("Find needs at least one document to search."),
          "a limited search with nothing chosen is an issue");
    check(issuesWith(QJsonArray{"doc-1", "doc-9"}).contains("Find uses a document that is no longer in Knowledge."),
          "a limited search whose document was deleted asks for the documents again");

    BlueprintNodeFields fields(live, "knowledge", search);
    fields.resize(320, 600);
    fields.show();
    pump();
    auto *scope = fields.findChild<QComboBox *>("Search in");
    if (check(scope && scope->currentData() == "some" && visibleText(fields, "notes"),
              "a limited search shows its documents by name")) {
        int edits = 0;
        QObject::connect(&fields, &BlueprintNodeFields::edited, [&] { ++edits; });
        // Runs what the dialog's user does while exec() waits for it.
        const auto pick = [&](const std::function<void(DocumentPickerDialog *)> &act) {
            QTimer::singleShot(50, &fields, [&act] {
                if (auto *dialog = qobject_cast<DocumentPickerDialog *>(QApplication::activeModalWidget())) act(dialog);
            });
            if (auto *choose = fields.findChild<QPushButton *>("chooseDocuments")) choose->click();
        };
        pick([&](DocumentPickerDialog *dialog) {
            auto *list = dialog->findChild<QListWidget *>();
            auto *filter = dialog->findChild<QLineEdit *>("documentPickerFilter");
            auto *use = dialog->findChild<QPushButton *>("documentPickerAccept");
            check(list && list->count() == 2 && dialog->chosen() == QStringList{"doc-2"}, "the picker starts with what is chosen");
            if (!list || !filter || !use) { dialog->reject(); return; }
            filter->setText("CONTRACT");
            check(!list->item(0)->isHidden() && list->item(1)->isHidden() && dialog->chosen() == QStringList{"doc-2"},
                  "finding a document in the picker keeps the ones already chosen");
            list->clearSelection();
            check(!use->isEnabled(), "the picker needs at least one document");
            list->item(0)->setSelected(true);
            use->click();
        });
        pump();
        check(edits == 1 && fields.node()["documents"].toArray() == QJsonArray{"doc-1"} && visibleText(fields, "contract"),
              "choosing another document changes the step once");
        if (auto *remove = visibleNamed<QPushButton>(fields, "Remove contract")) remove->click();
        pump();
        check(edits == 2 && fields.node()["documents"].isArray() && fields.node()["documents"].toArray().isEmpty(),
              "removing the last document leaves an empty choice, not a search of everything");
        scope->setCurrentIndex(scope->findData("all"));
        check(edits == 3 && !fields.node().contains("documents") && fields.node()["min_score"] == 0.4,
              "All documents takes the limit away and keeps the minimum score");
        scope->setCurrentIndex(scope->findData("some"));
        check(fields.node()["documents"].isArray(), "Only these documents is kept even before one is chosen");
    }
    auto gone = search;
    gone["documents"] = QJsonArray{"doc-9"};
    BlueprintNodeFields stale(live, "knowledge", gone);
    stale.show();
    pump();
    check(visibleText(stale, "No longer in Knowledge") && stale.node()["documents"].toArray() == QJsonArray{"doc-9"},
          "a deleted document is shown as missing and stays until it is replaced");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            auto both = search;
            both["documents"] = QJsonArray{"doc-1", "doc-9"};
            BlueprintNodeFields shown(live, "knowledge", both);
            shown.setHelpShown(false);
            shown.resize(300, 520);
            shown.show();
            DocumentPickerDialog picker(live.documents(), {"doc-1"});
            picker.show();
            pump(60);
            const auto file = [&](const char *name) {
                return QDir(captures).filePath(QString("blueprints-%1-%2.png").arg(name, dark ? "dark" : "light"));
            };
            shown.grab().save(file("search-documents"));
            picker.grab().save(file("document-picker"));
        }
        Theme::setDark(true);
    }
    return failures;
}

// Wiring that runs but does not do what was meant gets a warning; everyday wiring gets none.
int checkWarnings() {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    BackendClient offline;
    BlueprintPreview live(offline, nullptr);
    // nodes: "id operation" or "id input file"; wires: "from.out to.in".
    const auto graph = [&](const QStringList &nodes, const QStringList &wires) {
        QJsonArray made, edges;
        for (const auto &entry : nodes) {
            const auto words = entry.split(' ');
            auto node = live.makeNode(words.at(1), words.at(0), int(made.size()) * 260, 0);
            node["name"] = words.at(0);
            if (words.size() > 2) node["input_type"] = words.at(2);
            made.append(node);
        }
        for (const auto &entry : wires) {
            const auto ends = entry.split(' ');
            const auto from = ends.at(0).split('.'), to = ends.at(1).split('.');
            edges.append(QJsonObject{{"from", from.at(0)}, {"out", from.at(1)}, {"to", to.at(0)}, {"in", to.at(1)}});
        }
        return QJsonObject{{"id", "warned"}, {"name", "Warned"}, {"nodes", made}, {"edges", edges}};
    };
    const auto told = [&](const QStringList &nodes, const QStringList &wires) {
        QStringList lines;
        for (const auto &warning : BlueprintPreview::warnings(graph(nodes, wires)))
            lines << warning.node + ": " + warning.text.section('.', 0, 0);
        return lines.join(" | ");
    };
    const QString location = "pdf: This passes the file's location, not its contents";
    const QString folder = "read: Read files needs a folder";
    const QString question = "reply: The model sees the passages but not the question";

    check(told({"pdf input file", "reply generate"}, {"pdf.value reply.value"}) == location, "a file into a model warns");
    check(told({"pdf input folder", "reply reason"}, {"pdf.value reply.value"}) == location, "a folder into a reasoning model warns");
    check(told({"pdf input file", "find search"}, {"pdf.value find.query"}) == location, "a file as the search query warns");
    check(told({"pdf input file", "shown output"}, {"pdf.value shown.value"}) == location, "a file into an output warns");
    check(told({"pdf input file", "ask template", "reply generate", "shown output"},
               {"pdf.value ask.name", "ask.value reply.value", "ask.value shown.value"}) == location,
          "a file that reaches a model through a text template warns once");
    check(told({"pdf input file", "read read-files"}, {"pdf.value read.folder"}) == folder, "a file into Read files warns");
    check(told({"q input", "find search", "reply generate"}, {"q.value find.query", "find.context reply.value"}) == question,
          "a model with the passages but not the question warns");
    check(told({"q input", "find search", "ask template", "reply generate"},
               {"q.value find.query", "find.context ask.name", "ask.value reply.value"}) == question,
          "passages that arrive through a text template still need the question");

    check(told({"q input", "find search", "reply generate"},
               {"q.value find.query", "find.context reply.value", "q.value reply.question"}).isEmpty(),
          "a model with the passages and the question has no warning");
    check(told({"q input", "find search", "ask template", "reply generate"},
               {"q.value find.query", "find.context ask.name", "q.value ask.question", "ask.value reply.value"}).isEmpty(),
          "the question can arrive through a text template");
    check(told({"topic constant", "find search", "reply generate"}, {"topic.value find.query", "find.context reply.value"}).isEmpty(),
          "a search for fixed text has no question to connect");
    check(told({"q input", "better generate", "find search", "reply generate"},
               {"q.value better.value", "better.value find.query", "find.context reply.value", "q.value reply.question"}).isEmpty(),
          "a question reworded for the search counts when the original is connected");
    check(told({"q input", "find search", "draft generate", "reply generate"},
               {"q.value find.query", "find.context draft.value", "q.value draft.question", "draft.value reply.value"}).isEmpty(),
          "a second model that reads only the first answer has no warning");
    check(told({"q input", "find search", "why field", "reply generate"},
               {"q.value find.query", "find.failed why.value", "why.value reply.value"}).isEmpty(),
          "a search's failure details are not passages");
    check(told({"pdf input folder", "read read-files", "one pick", "reply generate"},
               {"pdf.value read.folder", "read.files one.value", "one.value reply.value"}).isEmpty(),
          "a folder read by Read files has no warning");
    check(told({"q input json", "reply generate", "shown output"}, {"q.value reply.value", "reply.value shown.value"}).isEmpty(),
          "typed text into a model has no warning");
    check(told({"q input", "find search", "ask template", "again template", "reply generate"},
               {"q.value find.query", "find.context ask.name", "ask.value again.name", "again.value ask.more", "again.value reply.value"})
              == question, "a loop in an unfinished graph is followed once");

    // On screen: the bar says it can run, and the node says why it may not do what was meant.
    const auto bad = graph({"pdf input file", "reply generate", "shown output"}, {"pdf.value reply.value", "reply.value shown.value"});
    BlueprintScene scene(live);
    scene.setGraph(bad);
    check(scene.node("pdf") && scene.node("pdf")->warning().contains("location") && !scene.node("shown")->warning().contains("location"),
          "the warning is marked on the file input's node");
    BlueprintTopBar bar;
    bar.resize(1200, 60);
    bar.show();
    auto *validation = bar.findChild<QPushButton *>("blueprintValidation");
    bar.setValidation({}, {"pdf: one"});
    check(validation && validation->accessibleName() == "Ready to run, 1 warning" && validation->toolTip() == "pdf: one",
          "one warning leaves the workflow ready to run");
    bar.setValidation({"reply needs a local checkpoint."}, {"pdf: one", "reply: two"});
    check(validation && validation->accessibleName() == "1 issue" && validation->toolTip().contains("reply: two"),
          "issues come before warnings in the bar");
    bar.setValidation({}, {});
    check(validation && validation->accessibleName() == "Ready to run", "no warnings reads as before");
    return failures;
}

// A run's result reads as the workflow's outputs, not as the JSON that carries them.
int checkRunResult(const QString &captures) {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    const auto step = [](const char *id, const char *name) { return QJsonObject{{"id", id}, {"kind", "output"}, {"name", name}}; };
    // The text of every visible label, top to bottom.
    const auto shown = [&](const QJsonObject &run, const QString &capture = {}) {
        QWidget page;
        page.setObjectName("blueprintRunDetails");
        auto *layout = new QVBoxLayout(&page);
        BlueprintUi::fillResult(layout, run);
        page.resize(560, 320);
        page.show();
        pump(40);
        if (!captures.isEmpty() && !capture.isEmpty())
            for (const bool dark : {true, false}) {
                Theme::setDark(dark);
                pump(60);
                page.grab().save(QDir(captures).filePath(QString("blueprints-%1-%2.png").arg(capture, dark ? "dark" : "light")));
            }
        Theme::setDark(true);
        QStringList lines;
        for (const auto *label : page.findChildren<QLabel *>()) if (label->isVisible()) lines << label->text();
        return lines;
    };
    const QString reply = "The rent is \"1,450\" dollars.\nIt is due on the 5th.";
    check(shown({{"result", QJsonObject{{"answer", reply}}}, {"steps", QJsonArray{step("answer", "Answer")}}}, "run-answer")
              == QStringList{"Answer", reply},
          "one text output is shown as its text, under its name");
    const auto several = shown({{"result", QJsonObject{{"a", QJsonArray{1, 2}}, {"b", "Summary text"}, {"c", 42}, {"d", true}}},
                                {"steps", QJsonArray{step("b", "Summary"), step("a", "Rows"), step("c", "Count"), step("d", "Done")}}},
                               "run-results");
    check(several == QStringList{"Summary", "Summary text", "Rows", BlueprintPreview::jsonText(QJsonArray{1, 2}), "Count", "42", "Done", "true"},
          qUtf8Printable("several outputs are shown one by one, in the workflow's order: " + several.join(" | ")));
    check(shown({{"result", QJsonObject{{"answer", "<b>bold</b> & [link](x)"}}}, {"steps", QJsonArray{step("answer", "Answer")}}}).contains("<b>bold</b> & [link](x)"),
          "text is shown as it is, never as markup");
    bool plain = true;
    {
        QWidget page;
        auto *layout = new QVBoxLayout(&page);
        BlueprintUi::fillResult(layout, {{"result", QJsonObject{{"answer", "<b>x</b>"}}}, {"steps", QJsonArray{step("answer", "<i>A</i>")}}});
        for (const auto *label : page.findChildren<QLabel *>()) plain &= label->textFormat() == Qt::PlainText;
    }
    check(plain, "an output's name and text cannot carry formatting");
    check(shown({{"result", QJsonObject{{"answer", ""}}}, {"steps", QJsonArray{step("answer", "Answer")}}}) == QStringList{"Answer", "Empty text"},
          "an empty answer says so");
    check(shown({{"result", QJsonObject{{"old", "kept"}}}, {"steps", QJsonArray{}}}) == QStringList{"old", "kept"},
          "an output whose step is not known is still shown");
    const QJsonObject ports{{"find", QJsonObject{{"context", "text"}, {"results", QJsonArray{}}}}};
    check(shown({{"target", "find"}, {"result", ports}, {"steps", QJsonArray{step("find", "Find")}}}) == QStringList{"Result", BlueprintPreview::jsonText(ports)},
          "a node test still shows its ports");
    check(shown({{"result", QJsonObject{}}, {"steps", QJsonArray{}}}).value(0) == "Result", "a run that returned nothing still has its result box");
    return failures;
}

// New project from Ask my documents: files are added to Knowledge on Create, one that fails stops the project
// and says why, and the finished project opens where the question is typed.
int checkAskDocuments(const QString &captures) {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    const auto waitFor = [](const std::function<bool()> &done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 3000) pump(20);
        return done();
    };
    ProjectService service;
    service.listen(QHostAddress::LocalHost, 0);
    service.documents = QJsonArray{QJsonObject{{"id", "doc-1"}, {"name", "handbook"}, {"kind", "pdf"}}};
    service.models = QJsonArray{QJsonObject{{"id", "m-big"}, {"name", "Qwen3-0.6B"}, {"generates", true}},
                                QJsonObject{{"id", "m-small"}, {"name", "SmolLM2-135M"}, {"generates", true}},
                                QJsonObject{{"id", "m-search"}, {"name", "MiniLM"}, {"generates", false}}};
    service.nodes = {{"wf-ask", QJsonArray{QJsonObject{{"id", "question"}, {"kind", "input"}, {"name", "Question"},
        {"input_type", "json"}, {"inputs", QJsonObject{}}, {"outputs", QJsonObject{{"value", QJsonObject{{"type", "string"}}}}}}}}};
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview live(client, nullptr);
    live.refreshProjects();
    BlueprintPanel panel(&live);
    panel.resize(1060, 760);
    panel.show();
    pump(60);
    const auto open = [&]() -> BlueprintNewProjectDialog * {
        QMetaObject::invokeMethod(panel.findChild<BlueprintLauncher *>(), "newProjectRequested", Q_ARG(QString, "ask"));
        BlueprintNewProjectDialog *found = nullptr;
        waitFor([&] {
            for (auto *dialog : panel.findChildren<BlueprintNewProjectDialog *>())
                if (dialog->isVisible()) found = dialog;
            auto *model = found ? found->findChild<QComboBox *>("projectModel") : nullptr;
            return model && model->isVisible() && model->isEnabled();
        });
        return found;
    };
    const auto made = [&] { return service.bodies.contains("POST /blueprints/projects"); };

    {
        // Until the chosen template has arrived, Create would make an empty project instead.
        BlueprintNewProjectDialog early(&live, "ask");
        early.show();
        early.findChild<QLineEdit *>("projectNameField")->setText("Early");
        auto *create = early.findChild<QPushButton *>("projectCreate");
        auto *templates = early.findChild<QComboBox *>("projectTemplate");
        check(!create->isEnabled(), "Create waits for the template the project was started from");
        waitFor([&] { return templates->currentData() == "ask"; });
        templates->setCurrentIndex(0);
        check(create->isEnabled(), "once it is there, another choice can be made");
        early.reject();
        service.broken.insert("/blueprints/projects/templates");
        BlueprintNewProjectDialog lost(&live, "ask");
        lost.show();
        lost.findChild<QLineEdit *>("projectNameField")->setText("Lost");
        check(waitFor([&] { return visibleText(lost, "The template could not be loaded."); }),
              "a template that cannot be loaded is not silently left out");
        check(lost.findChild<QPushButton *>("projectCreate")->isEnabled(), "an empty project can still be made after that");
        lost.reject();
        service.broken.clear();
    }

    auto *dialog = open();
    if (!check(dialog != nullptr, "New project from Ask my documents asks for documents and a model")) return failures;
    auto *name = dialog->findChild<QLineEdit *>("projectNameField");
    auto *templates = dialog->findChild<QComboBox *>("projectTemplate");
    auto *model = dialog->findChild<QComboBox *>("projectModel");
    auto *create = dialog->findChild<QPushButton *>("projectCreate");
    auto *error = dialog->findChild<QLabel *>("projectFormError");
    if (!check(name && templates && model && create && error, "the dialog has its document and model fields")) return failures;
    QStringList models;
    for (int i = 0; i < model->count(); ++i) models << model->itemText(i);
    check(models == QStringList{"Choose a model", "Qwen3-0.6B", "SmolLM2-135M"},
          qUtf8Printable("the model is chosen by the person, and search models are left out: " + models.join(", ")));
    name->setText("Contracts");
    dialog->addFiles({"/files/contract.pdf", "/files/scan.pdf", "/files/contract.pdf"});
    pump();
    check(!create->isEnabled() && service.added.isEmpty() && visibleText(*dialog, "contract.pdf"),
          "picking files adds nothing yet, and Create waits for a model");
    model->setCurrentIndex(model->findData("m-big"));
    check(create->isEnabled(), "Create is ready with a name, documents and a model");
    templates->setCurrentIndex(templates->findData("a"));
    pump();
    check(!model->isVisible() && !dialog->body().contains("documents") && !dialog->body().contains("model_id"),
          "another template asks for neither, and sends neither");
    templates->setCurrentIndex(templates->findData("ask"));
    pump();

    create->click();
    check(waitFor([&] { return error->isVisible(); }) && !made() && dialog->isVisible()
              && service.added == QStringList{"contract.pdf", "scan.pdf"} && visibleText(*dialog, "It may be a scan")
              && error->text().startsWith("The project was not created."),
          "a file that cannot be read says why, and no project is made");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures);
        for (const bool dark : {true, false}) {
            Theme::setDark(dark);
            pump(80);
            dialog->grab().save(QDir(captures).filePath(QString("blueprints-ask-documents-%1.png").arg(dark ? "dark" : "light")));
        }
        Theme::setDark(true);
    }
    if (auto *remove = visibleNamed<QPushButton>(*dialog, "Remove scan.pdf")) remove->click();
    pump();
    service.added.clear();
    QPointer<BlueprintNewProjectDialog> first(dialog);
    create->click();
    check(waitFor([&] { return made(); }) && service.added.isEmpty()
              && service.bodies.value("POST /blueprints/projects")["documents"].toArray() == QJsonArray{"id-contract.pdf"}
              && service.bodies.value("POST /blueprints/projects")["model_id"] == "m-big",
          "without that file the project is made, and the file already added is not sent again");
    auto *input = panel.findChild<QPlainTextEdit *>("workflowInput");
    check(waitFor([&] { return input && input->isVisible() && live.currentProject() == "created"; })
              && service.targets.contains("GET /blueprints/wf-ask"),
          "the new project opens where the question is typed");
    waitFor([&] { return !first || !first->isVisible(); });

    service.bodies.clear();
    service.added.clear();
    dialog = open();
    if (!check(dialog != nullptr, "the dialog opens again")) return failures;
    dialog->findChild<QLineEdit *>("projectNameField")->setText("More");
    dialog->findChild<QComboBox *>("projectModel")->setCurrentIndex(1);
    dialog->addFiles({"/files/offline.pdf", "/files/b.pdf"});
    dialog->findChild<QPushButton *>("projectCreate")->click();
    check(waitFor([&] { return visibleText(*dialog, "Embeddings unavailable."); }) && !made()
              && service.added == QStringList{"offline.pdf"} && visibleText(*dialog, "Not added"),
          "without Knowledge support the first file says so and the rest are not tried");
    for (const char *file : {"Remove offline.pdf", "Remove b.pdf"})
        if (auto *remove = visibleNamed<QPushButton>(*dialog, file)) { remove->click(); pump(); }
    dialog->addFiles({"/files/slow.pdf"});
    service.added.clear();
    dialog->findChild<QPushButton *>("projectCreate")->click();
    check(waitFor([&] { return service.added == QStringList{"slow.pdf"} && visibleText(*dialog, "Adding slow.pdf"); })
              && visibleText(*dialog, "stay in Knowledge"),
          "adding a file shows which one, and what cancelling keeps");
    QPointer<BlueprintNewProjectDialog> closing(dialog);
    dialog->reject();
    pump(200);
    check((!closing || !closing->isVisible()) && !made(), "Cancel stops the file being added and makes no project");
    return failures;
}

// What Recents, Home, the status bar and the approval notice are told about projects and their runs.
int checkActivity() {
    int failures = 0;
    auto check = [&failures](bool condition, const QString &message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", qUtf8Printable(message));
        return condition;
    };
    const auto waitFor = [](const std::function<bool()> &done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 4000) pump(20);
        return done();
    };
    const auto run = [](const QString &id, const QString &blueprint, const QString &name, const QString &status, int minute) {
        const QJsonObject tool{{"id", "act"}, {"name", "Act"}, {"kind", "tool"}, {"inputs", QJsonObject{}}, {"outputs", QJsonObject{}}};
        QJsonObject raw{{"id", id}, {"blueprint_id", blueprint}, {"name", name}, {"revision", 1}, {"mode", "local"},
            {"status", status}, {"surface", "blueprints"}, {"steps", QJsonArray{}},
            {"created_at", QString("2026-12-20T10:%1:00.000Z").arg(minute, 2, 10, QChar('0'))},
            {"snapshot", QJsonObject{{"blueprint", QJsonObject{{"name", name}, {"nodes", QJsonArray{tool}}}}}}};
        if (status == "passed") raw["finished_at"] = "2026-12-20T11:00:00.000Z";
        return raw;
    };
    const auto entry = [](const QString &id, const QString &name, const QString &project) {
        return QJsonObject{{"id", id}, {"name", name}, {"revision", 1}, {"project_id", project}};
    };
    ProjectService service;
    service.listen(QHostAddress::LocalHost, 0);
    service.saved = QJsonArray{entry("wf-a", "Read invoices", "invoices"), entry("wf-b", "Tidy notes", "home"), entry("wf-c", "Example A", "examples")};
    auto task = run("task", "tool-chat", "Tool chat", "running", 50);
    task["surface"] = "chat";
    task["tool_chat"] = true;
    service.runs = QJsonArray{task, run("later", "wf-a", "Read invoices", "queued", 40), run("asks", "wf-a", "Read invoices", "running", 30),
                              run("old", "wf-b", "Tidy notes", "passed", 10)};
    const QJsonObject action{{"target", "report.md"}, {"content", "done"}, {"bytes", 4}};
    service.approvals["asks"] = {QJsonObject{{"id", "ok-1"}, {"node_id", "act"}, {"status", "pending"}, {"kind", "file"},
                                             {"fingerprint", "f1"}, {"action", action}}};
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    {
        // A finished run names the model of each step that used one, from what it was bound to.
        const auto node = [](const QString &id, const QString &kind, const QString &operation) {
            return QJsonObject{{"id", id}, {"name", id}, {"kind", kind}, {"operation", operation}, {"inputs", QJsonObject{}}, {"outputs", QJsonObject{}}};
        };
        const auto step = [](const QString &id, const QString &status) {
            return QJsonObject{{"node_id", id}, {"status", status}, {"inputs", QJsonObject{}}, {"outputs", QJsonObject{}}};
        };
        const auto bound = [](const QString &id, const QString &ref) { return QJsonObject{{"models", QJsonObject{{id, QJsonObject{{"id", "m"}, {"ref", ref}}}}}}; };
        auto raw = run("models", "wf-a", "Read invoices", "passed", 5);
        auto bindings = bound("write", "Qwen/Qwen3-0.6B");
        bindings["adapters"] = QJsonObject{{"write", QJsonObject{{"id", "gone"}}}};
        auto inner = step("nested", "passed");
        auto nested = step("child", "passed");
        nested["children"] = QJsonArray{inner};
        raw["snapshot"] = QJsonObject{
            {"blueprint", QJsonObject{{"name", "Read invoices"}, {"nodes", QJsonArray{node("write", "model", "generate"), node("act", "tool", "agent"),
                                                                                      node("join", "transform", "template"), node("child", "workflow", "workflow")}}}},
            {"bindings", bindings}, {"tool_model", QJsonObject{{"engine", "torch"}, {"model", "/m/Qwen3-4B-Q4_K_M.gguf"}}},
            {"children", QJsonObject{{"child", QJsonObject{{"blueprint", QJsonObject{{"nodes", QJsonArray{node("nested", "model", "generate")}}}},
                                                           {"bindings", bound("nested", "org/Smol")}}}}}};
        raw["steps"] = QJsonArray{step("write", "passed"), step("act", "passed"), step("join", "passed"), nested};
        const auto listed = service.runs;
        service.runs = QJsonArray{raw};
        BlueprintPreview preview(client, nullptr);
        preview.loadRun("models");
        QStringList used;
        waitFor([&] { return preview.run("models")["steps"].toArray().size() == 4; });
        for (const auto &value : preview.run("models")["steps"].toArray()) {
            used << value.toObject()["usedModel"].toString();
            for (const auto &child : value.toObject()["children"].toArray()) used << child.toObject()["usedModel"].toString();
        }
        check(used == QStringList{"Qwen3-0.6B + an adapter", "Qwen3-4B-Q4_K_M", "", "", "Smol"}, "a run's steps name the model they used: " + used.join(" | "));
        service.runs = listed;
    }
    BlueprintPreview live(client, nullptr);
    AppState state;
    BlueprintActivity activity(&live, &state);
    QStringList asked;
    QObject::connect(&activity, &BlueprintActivity::approvalNeeded, &live,
                     [&asked](const QString &id, const QString &project) { asked << id + " " + project; });
    const auto item = [&](const QString &id) {
        for (const auto &row : activity.recents()) if (row.id == id) return row;
        return RecentItem{};
    };
    const auto shown = [&] {
        QStringList lines;
        for (const auto &one : state.activities()) lines << one.kind + "|" + one.id + "|" + one.title + "|" + one.detail;
        return lines.join("; ");
    };
    check(waitFor([&] { return item("invoices").live && !item("home").id.isEmpty(); }) && item("invoices").kind == "blueprint"
              && item("invoices").title == "Invoice sorter" && !item("home").live
              && item("home").updated == QDateTime::fromString("2026-12-20T10:10:00.000Z", Qt::ISODateWithMs),
          "Recents lists projects, live while one of their runs is active, dated by their last run");
    check(!activity.recents().isEmpty() && item("examples").id.isEmpty(), "a built-in project no one has run stays out of Recents");
    check(waitFor([&] { return shown() == "blueprint|blueprint:invoices|Invoice sorter|needs approval · 1 more"; }),
          "the status bar gets one item per project, the run that needs approval first: " + shown());
    check(activity.activeRun("blueprint:invoices") == "asks", "that item opens the run waiting for approval");
    pump(300);
    check(asked == QStringList{"asks Invoice sorter"}, "a waiting action asks once, naming its project: " + asked.join(", "));
    const auto runs = activity.runs();
    QStringList ids;
    for (const auto &value : runs) ids << value.toObject()["id"].toString() + ":" + value.toObject()["project"].toString();
    check(ids == QStringList{"later:Invoice sorter", "asks:Invoice sorter", "old:My workflows"},
          "Home gets each run with its project and no Tool mode task: " + ids.join(", "));
    // A schedule starts a run while nothing on screen asks for runs.
    activity.watch(500);
    service.runs.prepend(run("scheduled", "wf-b", "Tidy notes", "running", 55));
    check(waitFor([&] { return shown().contains("My workflows|Tidy notes"); }) && item("home").live,
          "a run started by a schedule is noticed: " + shown());
    service.approvals.clear();
    service.runs = QJsonArray{run("scheduled", "wf-b", "Tidy notes", "passed", 55), run("later", "wf-a", "Read invoices", "passed", 40),
                              run("asks", "wf-a", "Read invoices", "passed", 30), run("old", "wf-b", "Tidy notes", "passed", 10)};
    for (const auto *id : {"scheduled", "later", "asks"}) live.loadRun(id);
    check(waitFor([&] { return state.activities().isEmpty() && !item("invoices").live; }), "finished runs leave the status bar: " + shown());
    service.runs.prepend(run("lost", "wf-a", "Read invoices", "running", 58));
    const bool back = waitFor([&] { return !state.activities().isEmpty(); });
    client.setBaseUrl({});
    check(back && waitFor([&] { return state.activities().isEmpty(); }), "a stopped service leaves no run in the status bar");

    // The panel's own entries for the rest of the app.
    BlueprintPreview offline(nullptr, false);
    BlueprintPanel panel(&offline);
    panel.resize(1120, 720);
    panel.show();
    panel.newProject();
    pump(60);
    auto *dialog = panel.findChild<BlueprintNewProjectDialog *>();
    check(dialog && dialog->isVisible(), "New blueprint project opens the New project dialog");
    if (dialog) dialog->reject();
    const auto sample = offline.recentRuns().first().toObject()["id"].toString();
    check(!panel.showsRun(sample), "a run that is not open is not on screen");
    panel.openRun(sample);
    pump(60);
    const bool there = panel.showsRun(sample);
    panel.showLibrary();
    pump(20);
    check(there && !panel.showsRun(sample), "an open run is on screen until another page replaces it");
    return failures;
}
}  // namespace

int runBlueprintChecks(const QString &captures) {
    int failures = 0;
    failures += checkProjectCalls();
    failures += checkActivity();
    failures += checkDocumentScope(captures);
    failures += checkAskDocuments(captures);
    failures += checkWarnings();
    failures += checkRunResult(captures);
    failures += checkRunTabCalls();
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints] %s %s\n", condition ? "ok:" : "FAIL:", message);
    };
    auto capture = [&](QWidget &widget, const QString &name) {
        if (captures.isEmpty()) return;
        pump(200);  // let deferred layouts (the inspector's scroll area) settle before grabbing
        QDir().mkpath(captures);
        check(widget.grab().save(QDir(captures).filePath(name + ".png")), "saved reference capture");
    };
    const bool original = Theme::isDark();
    Theme::setDark(true);
    BlueprintPreview preview(nullptr, false);
    {
        // A reply without a "detail" field, as from a lost connection, once crashed the app here.
        QString reason;
        preview.runToolTask(QJsonArray{}, [&reason](const QJsonObject &, const QString &error) { reason = error; });
        check(reason == "The local service is disconnected. Refresh status before retrying.",
              "a task sent while disconnected reports why");
    }
    BlueprintPanel panel(&preview);
    panel.resize(1120, 720);
    panel.show();
    pump();

    auto *launcher = panel.findChild<QWidget *>("projectLauncher");
    check(launcher && launcher->isVisible() && !visibleButton(panel, "Create new")
              && !panel.findChild<BlueprintView *>()->isVisible(),
          "Blueprints starts on the project launcher with no open graph");
    openHome(panel, preview);
    auto *create = visibleButton(panel, "Create new");
    check(create && !panel.findChild<BlueprintView *>()->isVisible(),
          "opening My workflows shows its library with Create new and no open graph");
    capture(panel, "blueprints-library-dark");
    if (create) {
        create->click();
        pump();
        auto *name = visibleNamed<QLineEdit>(panel, "Name");
        auto *submit = visibleButton(panel, "Create blueprint");
        check(name && submit && !submit->isEnabled() && !panel.findChild<BlueprintView *>()->isVisible(),
              "Create new opens an in-workspace form and requires a name");
        if (name) name->setText("Blank workflow");
        capture(panel, "blueprints-create-dark");
        if (submit) submit->click();
        pump();
    }
    check(preview.saved().size() == 1 && preview.saved().first().toObject()["nodes"].toArray().isEmpty()
              && visibleText(panel, "Start with a node"),
          "naming a blueprint opens an empty canvas and saves it");
    check(!visibleNamed<QPushButton>(panel, "Fullscreen canvas"),
          "an empty canvas offers no fullscreen button that would do nothing");

    const auto blankId = preview.saved().isEmpty() ? QString{} : preview.saved().first().toObject()["id"].toString();
    auto *canvas = panel.findChild<BlueprintView *>();
    if (auto *add = visibleButton(panel, "Add node")) add->click();
    pump();
    auto *menu = openQuickAdd(panel);
    check(menu && visibleNamed<QLineEdit>(*menu, "Search nodes to add"), "Add node opens the quick-add menu");
    if (menu) {
        capture(*menu, "blueprints-quick-add-dark");
        Theme::setDark(false);
        pump();
        capture(*menu, "blueprints-quick-add-light");
        Theme::setDark(true);
        pump();
    }
    panel.resize(782, 628);
    pump();
    check(panel.width() == 782 && quickAddFirst(panel, "Read run input"),
          "quick-add finds the Input node in the compact workspace");
    // Adding is instant; the port is named and typed in the inspector afterwards.
    if (auto *port = visibleNamed<QLineEdit>(panel, "Output port name")) {
        port->setText("Payload");
        port->setModified(true);
        emit port->editingFinished();
        pump();
    }
    if (auto *type = visibleNamed<QComboBox>(panel, "Output port type")) {
        type->setCurrentIndex(type->findData("object"));
        pump();
    }
    check(canvas->isVisible() && preview.blueprint(blankId)["nodes"].toArray().size() == 1,
          "choosing a quick-add entry inserts and selects a node");
    const auto initialNodes = preview.blueprint(blankId)["nodes"].toArray();
    QString firstNodeId;
    if (canvas->isVisible() && !initialNodes.isEmpty()) {
        const auto node = initialNodes.first().toObject();
        firstNodeId = node["id"].toString();
        const auto port = node["out"].toArray().first().toObject();
        auto *tree = nodeTree(panel);
        check(tree && tree->count() == 1 && tree->currentRow() == 0,
              "the new node appears selected in the workflow list");
        check(node["name"].toString() == "Input" && port["name"].toString() == "Payload"
                  && port["type"].toString() == "object",
              "a generic Input accepts a named and typed output without requiring a node name");
        auto *surface = canvas->viewport();
        const QPoint center = canvas->graphScene()->node(firstNodeId)
            ? canvas->mapFromScene(canvas->graphScene()->node(firstNodeId)->sceneBoundingRect().center())
            : surface->rect().center();
        bool nodeMenu = false;
        QTimer::singleShot(0, &panel, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                QStringList options;
                for (const auto *action : menu->actions()) options << action->text();
                nodeMenu = options.contains("Configure node…") && options.contains("Rename…")
                    && options.contains("Save to node library…") && options.contains("Delete node…");
                menu->close();
            }
        });
        QContextMenuEvent context(QContextMenuEvent::Mouse, center, surface->mapToGlobal(center));
        QCoreApplication::sendEvent(surface, &context);
        check(nodeMenu, "right-clicking a node offers configuration, rename, reuse, and deletion");
        drag(surface, center, QPointF(-120, -120), 80);
        pump();
        const auto moved = preview.blueprint(blankId)["nodes"].toArray().first().toObject();
        check(moved["x"].toInt() < 0 && moved["y"].toInt() < 0,
              "left-dragging a node past the edge saves negative coordinates");
        if (auto *save = visibleNamed<QPushButton>(panel, "Save to node library")) {
            QTimer::singleShot(0, &panel, [] {
                if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                    dialog->setTextValue("Object input");
                    dialog->accept();
                }
            });
            save->click();
            pump();
        }
        check(preview.nodeLibrary().size() == 1, "saving a configured node adds a reusable copy to the library");
        if (auto *remove = visibleNamed<QPushButton>(panel, "Delete node")) {
            confirmDelete(&panel);
            remove->click();
            pump();
        }
        check(preview.blueprint(blankId)["nodes"].toArray().isEmpty(), "deleting the final node returns to the empty canvas");
    }

    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    if (auto *newGraph = visibleButton(panel, "Create new")) newGraph->click();
    pump();
    if (auto *name = visibleNamed<QLineEdit>(panel, "Name")) name->setText("Reuse test");
    if (auto *submit = visibleButton(panel, "Create blueprint")) submit->click();
    pump();
    for (int i = 0; i < 9; ++i)
        preview.saveNodeTemplate(QString("Saved input %1").arg(i + 1), preview.makeNode("input", "input", 0, 0));
    if (auto *add = visibleButton(panel, "Add node")) add->click();
    pump();
    check(quickAddFirst(panel, "Object input"), "saved nodes appear in quick-add search");
    const auto savedGraphs = preview.saved();
    const auto reusedGraph = savedGraphs.isEmpty() ? QJsonObject{} : savedGraphs.first().toObject();
    const auto reusedNodes = reusedGraph["nodes"].toArray();
    if (!reusedNodes.isEmpty()) {
        const auto reused = reusedNodes.first().toObject();
        const auto reusedPort = reused["out"].toArray().first().toObject();
        check(reusedGraph["id"].toString() != blankId && reused["id"].toString() != firstNodeId
                && reusedPort["name"].toString() == "Payload" && reusedPort["type"].toString() == "object",
              "a saved node inserted into another blueprint gets a new instance and keeps its ports");
    } else check(false, "a saved node can be inserted into another blueprint");
    if (reusedGraph["id"].toString() != blankId) preview.deleteBlueprint(reusedGraph["id"].toString());

    auto dataset = preview.makeNode("dataset-rows", "dataset", 0, 0);
    dataset["setting"] = R"([{"product": "A"}, {"product": "B"}, {"product": "C"}])";
    const auto counter = preview.makeNode("count", "counter", 200, 0);
    auto result = preview.makeNode("output", "result", 400, 0);
    const QJsonObject countPort{{"id", "value"}, {"name", "Total products"}, {"type", "integer"},
        {"schema", QJsonObject{{"type", "integer"}}}};
    result["in"] = QJsonArray{countPort};
    result["out"] = QJsonArray{countPort};
    const QJsonObject dataGraph{{"id", "dataset-count"}, {"name", "Count products"}, {"revision", 1},
        {"nodes", QJsonArray{dataset, counter, result}},
        {"edges", QJsonArray{
            QJsonObject{{"from", "dataset"}, {"out", "rows"}, {"to", "counter"}, {"in", "value"}},
            QJsonObject{{"from", "counter"}, {"out", "value"}, {"to", "result"}, {"in", "value"}}}}};
    QString datasetError;
    const auto datasetRun = preview.start(dataGraph, {}, {}, "normal", "Blueprints", &datasetError);
    const bool ranDataset = !datasetRun.isEmpty() && waitForState(preview, datasetRun, "passed");
    const auto dataSteps = preview.run(datasetRun)["steps"].toArray();
    check(ranDataset && !dataSteps.isEmpty() && dataSteps.last().toObject()["output"].toInt() == 3
              && dataSteps.last().toObject()["inputs"].toObject()["Total products"].toInt() == 3,
          "dataset rows flow through a count transform into a named output without an order sample");

    {
        BlueprintPreview writer(nullptr, true);
        const auto savedName = "Node persistence check " + BlueprintPreview::id();
        const bool saved = writer.saveNodeTemplate(savedName, dataset);
        BlueprintPreview reader(nullptr, true);
        const auto entries = reader.nodeLibrary();
        const auto stored = entries.isEmpty() ? QJsonObject{} : entries.first().toObject();
        check(saved && stored["name"].toString() == savedName
                  && stored["node"].toObject()["setting"] == dataset["setting"],
              "the node library reloads saved configuration from local settings");
        if (stored["name"].toString() == savedName) reader.removeNodeTemplate(stored["id"].toString());
    }

    panel.resize(1120, 720);
    preview.saveBlueprint(preview.example());
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    openFromLibrary(panel, "Order intake");
    if (auto *tree = nodeTree(panel))
        tree->setCurrentRow(1);
    pump();
    auto *adapter = visibleNamed<QComboBox>(panel, "Node adapter");
    check(canvas->isVisible() && visibleNamed<QWidget>(panel, "Node inspector") && adapter &&
              adapter->currentText() == "order-selector-v2" && adapter->findData("extractor") < 0,
          "a saved legacy graph opens and shows its model inspector");
    if (auto *scroll = panel.findChild<QScrollArea *>("blueprintInspectorScroll")) {
        pump(320);
        check(scroll->widget() && scroll->widget()->width() <= scroll->viewport()->width(),
              "the model inspector fits its panel without running off the right edge");
    } else check(false, "the model inspector fits its panel without running off the right edge");
    capture(panel, "blueprints-canvas-dark");
    panel.resize(782, 628);
    pump();
    check(panel.width() == 782 && canvas->width() > 350, "canvas and inspector fit the compact desktop workspace");
    capture(panel, "blueprints-canvas-compact-dark");
    panel.resize(1120, 720);
    pump();

    if (auto *full = visibleNamed<QPushButton>(panel, "Fullscreen canvas")) full->click();
    pump();
    check(canvas->window() != &panel && canvas->window()->isFullScreen(), "canvas opens in a native fullscreen window");
    if (canvas->isVisible()) {
        auto *surface = canvas->viewport();
        const QPointF point = surface->rect().center();
        int percent = 0;
        const auto observation = QObject::connect(canvas, &BlueprintView::zoomChanged, &panel, [&](int value) { percent = value; });
        canvas->fit();
        const int fitted = percent;
        QWheelEvent wheel(point, surface->mapToGlobal(point.toPoint()), {}, QPoint(0, 120),
            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(surface, &wheel);
        check(wheel.isAccepted() && percent > fitted, "wheel zooms the fullscreen canvas");
        const auto before = canvas->centerInGraph();
        const auto savedBeforePan = preview.saved();
        const auto nodes = preview.example()["nodes"].toArray();
        std::optional<QPointF> background;
        for (int y = 4; y < surface->height() && !background; y += 12) {
            for (int x = 4; x < surface->width(); x += 12) {
                const QPointF candidate(x, y);
                const auto position = canvas->mapToScene(candidate.toPoint());
                if (std::none_of(nodes.cbegin(), nodes.cend(), [&](const auto &node) {
                    return BlueprintScene::nodeRect(node.toObject()).adjusted(-16, -8, 16, 8).contains(position);
                })) {
                    background = candidate;
                    break;
                }
            }
        }
        if (background) drag(surface, *background, *background + QPointF(63, 29));
        check(background && before != canvas->centerInGraph() && savedBeforePan == preview.saved(),
              "left-dragging the background moves the camera without editing node positions");
        QObject::disconnect(observation);
        if (auto *exit = visibleNamed<QPushButton>(*canvas->window(), "Exit fullscreen")) exit->click();
        pump();
    }
    check(canvas->window() == &panel && canvas->isVisible(), "leaving fullscreen restores the original canvas");

    // With the window already fullscreen (the green button on macOS), a window-modal canvas is a sheet,
    // and AppKit aborted the app in about half of the attempts as that sheet finished going fullscreen.
    panel.showFullScreen();
    pump(1500);
    if (auto *full = visibleNamed<QPushButton>(panel, "Fullscreen canvas")) full->click();
    pump(1500);
    const bool nestedFullscreen = canvas->window() != &panel && canvas->window()->isFullScreen() &&
                                  canvas->window()->windowModality() != Qt::WindowModal;
    if (auto *exit = visibleNamed<QPushButton>(*canvas->window(), "Exit fullscreen")) exit->click();
    pump(300);
    panel.showNormal();
    pump(1500);
    panel.resize(1120, 720);
    pump();
    check(nestedFullscreen && canvas->window() == &panel && canvas->isVisible(),
          "the canvas goes fullscreen and back while the window is already fullscreen");

    const auto graph = preview.example();
    const QJsonObject badEdge{{"from", "input"}, {"out", "text"}, {"to", "lookup"}, {"in", "index"}};
    check(preview.connectionError(graph, badEdge).contains("Text cannot connect to Integer"),
          "editor rejects incompatible typed ports");
    // Run now runs on the canvas; the full run setup lives on the Run tab.
    if (auto *testCases = visibleNamed<QPushButton>(panel, "Run tab")) testCases->click();
    pump();
    auto *start = visibleButton(panel, "Start run");
    auto *scenario = visibleNamed<QComboBox>(panel, "Fixture scenario");
    check(start && scenario && start->mapTo(&panel, QPoint()).x() > panel.width() / 2, "run setup sits to the right of the run trace");
    const auto graphId = graph["id"].toString();
    if (start) {
        start->click();
        const auto runId = preview.runs(graphId).first().toObject()["id"].toString();
        check(waitForState(preview, runId, "passed") &&
              preview.run(runId)["steps"].toArray().last().toObject()["output"].toObject()["total"].toInt() == 84,
              "full run uses the active clause and prices the order at $84");
        if (auto *compare = visibleButton(panel, "Compare baseline")) compare->click();
        pump();
        check(visibleText(panel, "$53.00"), "baseline comparison uses the same sample");
        if (scenario) scenario->setCurrentIndex(scenario->findData("failure"));
        start->click();
        const auto failureId = preview.runs(graphId).first().toObject()["id"].toString();
        check(waitForState(preview, failureId, "failed") && visibleText(panel, "output.quantity must be an integer")
                  && visibleNamed<QPushButton>(panel, "Failed · Extract fields"),
              "failed step shows an inline validation error and accessible status");
        capture(panel, "blueprints-run-dark");
        Theme::setDark(false);
        pump();
        capture(panel, "blueprints-run-light");
        Theme::setDark(true);
        pump();
        if (auto *history = visibleButton(panel, "Run history")) history->click();
        pump();
        check(visibleText(panel, "Full blueprint"), "Run history lists the runs just made");
        capture(panel, "blueprints-history-dark");
        if (auto *cases = visibleNamed<QPushButton>(panel, "Run tab")) cases->click();
        pump();
    }

    ConversationRunPanel chat(&preview);
    chat.resize(900, 650);
    chat.show();
    chat.activate();
    auto *message = visibleNamed<QPlainTextEdit>(chat, "Task message");
    if (message) message->setPlainText("Show the Python version.");
    if (auto *send = visibleButton(chat, "Send ↑")) send->click();
    const auto chats = preview.chatRuns();
    const auto toolId = chats.isEmpty() ? QString{} : chats.last().toObject()["id"].toString();
    check(!toolId.isEmpty() && waitForState(preview, toolId, "waiting") && visibleText(chat, "--version"),
          "tool chat pauses at an exact command fixture");
    check(chat.findChild<QFrame *>("runToolCall"), "Tool mode shows an inline tool activity block");
    capture(chat, "tool-task-approval");
    panel.openRun(toolId);
    pump();
    check(visibleText(panel, "Working directory") && !visibleButton(panel, "Start run"),
          "the exact chat run shares the approval view in Blueprints, with no workflow to set up");
    if (auto *deny = visibleButton(panel, "Deny")) deny->click();
    pump();
    check(preview.run(toolId)["status"].toString() == "denied" && visibleText(chat, "The action was denied"),
          "denial updates the shared run and the chat result");
    {   // A new task starts a branded blank screen.
        const auto logoShown = [](QWidget &host) {
            auto *logo = host.findChild<QWidget *>("conversationLogo");
            return logo && logo->isVisible();
        };
        if (auto *fresh = visibleButton(chat, "New task")) fresh->click();
        pump();
        check(logoShown(chat) && visibleText(chat, "What would you like to do?"), "a new task shows the Magnite logo");
    }
    {   // Rewritten (projects, Phase 3): workflow sessions moved from Chat's Blueprint mode to the Run tab.
        panel.showRunTab();
        pump();
        auto *picker = visibleNamed<QComboBox>(panel, "Workflow");
        check(picker && picker->currentData().toString().isEmpty() && visibleText(panel, "Choose a workflow to see its inputs.")
                  && visibleText(panel, "to see its steps here") && !visibleText(panel, toolId),
              "after a run with no workflow, the Run tab starts empty and asks for one");
        capture(panel, "run-tab-empty");
        if (picker) picker->setCurrentIndex(picker->findData(graphId));
        pump();
        const auto before = preview.runs(graphId).size();
        if (auto *inputs = visibleNamed<QPlainTextEdit>(panel, "Run input")) {
            inputs->setPlainText("Session check");
            key(inputs, Qt::Key_Return, {}, "\n");   // Enter starts the run, as it sends in Chat and Tool mode
        }
        pump(120);
        const auto started = preview.runs(graphId).first().toObject();
        const auto startedId = started["id"].toString();
        check(preview.runs(graphId).size() == before + 1 && started["input"] == "Session check" && visibleText(panel, startedId),
              "Enter runs the chosen workflow and shows its run");
        if (auto *build = visibleButton(panel, "Build")) build->click();
        if (auto *history = visibleButton(panel, "Run history")) history->click();
        pump(120);
        if (auto *inspect = visibleButton(panel, "Inspect")) inspect->click();
        pump(120);
        check(panel.showingRunTab() && visibleText(panel, startedId), "Run history reopens a saved workflow run");
        capture(panel, "run-tab-reopened");
    }
    if (auto *library = visibleNamed<QPushButton>(panel, "Back to library")) library->click();
    pump();
    if (auto *blank = libraryRow(panel, "Blank workflow")) {
        QTimer::singleShot(60, &panel, [&panel] { confirmDelete(&panel); });   // once the menu has asked
        useMenu(&panel, [&] {
            if (auto *more = visibleNamed<QPushButton>(*blank, "Blueprint actions")) more->click();
        }, "Delete blueprint…");
        pump();
    }
    check(preview.blueprint(blankId).isEmpty() && visibleButton(panel, "Create new"),
          "deleting a blueprint removes it from the library");
    Theme::setDark(original);
    fprintf(stderr, "[blueprints] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}

int runLiveBlueprintChecks(const QString &captures) {
    int failures = 0;
    auto check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[blueprints-live] %s %s\n", condition ? "ok:" : "FAIL:", message);
        return condition;
    };
    auto capture = [&](QWidget &widget, const QString &name) {
        if (captures.isEmpty()) return;
        QDir().mkpath(captures);
        check(widget.grab().save(QDir(captures).filePath(name + ".png")), "saved live capture");
    };
    const auto until = [](const auto &condition, int timeout = 6000) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < timeout) pump(30);
        return condition();
    };

    QTemporaryDir home;
    if (!check(home.isValid(), "created a clean local data folder")) return failures;
    qputenv("MAGNITE_HOME", home.path().toUtf8());
    BackendManager manager;
    manager.setAutoRestart(false);
    BackendClient client;
    QObject::connect(&manager, &BackendManager::started, &client, [&] {
        client.setAuthToken(manager.apiToken());
        client.setBaseUrl(manager.baseUrl());
    });
    BlueprintPreview session(client, nullptr);
    BlueprintPanel panel(&session);
    ChatPanel chat;
    auto *tasks = new ConversationRunPanel(&session);
    chat.setRunPanels(tasks);
    // The Run tab's workflow picker, shown or not (it is behind the canvas while a draft is published).
    const auto workflowPicker = [&panel]() -> QComboBox * {
        for (auto *combo : panel.findChildren<QComboBox *>())
            if (combo->accessibleName() == "Workflow") return combo;
        return nullptr;
    };
    Theme::setDark(true);
    panel.resize(1000, 680);
    panel.show();
    manager.start();
    if (!check(until([&] { return client.isReady(); }, 35000),
               "native session is connected to the authenticated backend")) {
        fprintf(stderr, "%s\n", qUtf8Printable(manager.recentLogs()));
        return failures;
    }
    chat.setBackendClient(&client);
    capture(panel, "live-library-dark");
    // Seed an editor draft with a deterministic Tool node. Run admission and
    // decisions still go through the real broker; denial executes no command.
    const auto graphId = BlueprintPreview::id();
    auto input = session.makeNode("input", "request", 0, 0);
    auto port = input["out"].toArray().first().toObject();
    port["schema"] = QJsonObject{{"type", "object"}};
    port["type"] = "object";
    input["out"] = QJsonArray{port};
    const auto tool = session.makeNode("approval", "approve", 231, 0);
    auto output = session.makeNode("output", "result", 462, 0);
    for (const auto &side : {"in", "out"}) {
        auto value = output[side].toArray().first().toObject();
        value["type"] = "object";
        value["schema"] = QJsonObject{{"type", "object"}};
        output[side] = QJsonArray{value};
    }
    const QJsonObject draft{{"id", graphId}, {"name", "Check an action"}, {"dirty", true}, {"revision", 0},
        {"nodes", QJsonArray{input, tool, output}}, {"edges", QJsonArray{
            QJsonObject{{"from", "request"}, {"out", "value"}, {"to", "approve"}, {"in", "value"}},
            QJsonObject{{"from", "approve"}, {"out", "receipt"}, {"to", "result"}, {"in", "value"}}}}};
    check(session.saveBlueprint(draft) && session.published().isEmpty(), "draft is visible only in the editor");
    chat.resize(740, 660);
    chat.show();
    check(visibleNamed<ModelPicker>(chat, "Model") && visibleNamed<QPlainTextEdit>(chat, "Chat message"),
          "Chat opens with the local model controls and model test composer");
    capture(chat, "live-conversation-chat-dark");
    // Rewritten (projects, Phase 3): the Run tab replaced the Run a workflow page. The main window still opens
    // it by the old name.
    panel.showRunTab();
    check(panel.showingRunTab() && until([&] { return visibleText(panel, "Save a revision before starting a full run."); }) &&
          visibleButton(panel, "Start run") && !visibleButton(panel, "Start run")->isEnabled() && !visibleNamed<ModelPicker>(panel, "Model"),
          "the Run tab explains that a draft needs a saved revision");
    panel.showLibrary();

    pump();
    openFromLibrary(panel, {});
    pump();
    check(panel.findChild<BlueprintView *>()->isVisible() && visibleText(panel, "Draft"),
          "canvas distinguishes an unpublished draft");
    {
        // New transform nodes: built by the editor's factory, mapped by apiNode, run by the backend.
        const auto runNode = [&](QJsonObject node, const QJsonObject &inputs, const QString &port = "value") -> QJsonValue {
            auto response = std::make_shared<QJsonObject>();
            const QJsonObject graph{{"id", BlueprintPreview::id()}, {"name", "Check new nodes"},
                                    {"nodes", QJsonArray{node}}};
            session.runLive(graph, inputs, node["id"].toString(), {},
                [response](const auto &run, const auto &error) { *response = {{"run", run}, {"error", error}}; });
            waitFor([&] { return !response->isEmpty(); }, 10000);
            const auto id = (*response)["run"].toObject()["id"].toString();
            if (id.isEmpty() || !waitForState(session, id, "passed", 10000)) return QJsonValue(QJsonValue::Undefined);
            return QJsonValue(session.run(id)["result"].toObject()[node["id"].toString()].toObject()[port]);
        };
        auto templated = session.makeNode("template", "note", 0, 0);
        templated["setting"] = "Hello {name}, {{ok}}";
        auto compare = session.makeNode("compare", "large", 0, 0);
        compare["setting"] = "greater";
        auto choose = session.makeNode("choose", "pick", 0, 0);
        auto validate = session.makeNode("validate", "check", 0, 0);
        check(session.settingError(templated).isEmpty() && runNode(templated, {{"name", "Ada"}}).toString() == "Hello Ada, {ok}",
              "Text template fills named inputs and keeps escaped braces");
        templated["setting"] = "Hello {city}";
        check(session.settingError(templated).contains("city"), "Text template names a missing input port");
        check(runNode(compare, {{"left", 5}, {"right", 3}}) == QJsonValue(true)
              && runNode(compare, {{"left", 1}, {"right", 3}}) == QJsonValue(false),
              "Compare evaluates the saved operator");
        check(runNode(choose, {{"condition", false}, {"if_true", "Review"}, {"if_false", "Approved"}}).toString() == "Approved",
              "Choose a value returns the selected input");
        const QJsonArray rows{QJsonObject{{"id", "a"}, {"amount", 150}}, QJsonObject{{"id", "b"}, {"amount", 20}},
                              QJsonObject{{"id", "c"}, {"amount", 900}}, QJsonObject{{"id", "d"}, {"tag", "x"}}};
        auto filter = session.makeNode("filter", "large", 0, 0);
        auto sort = session.makeNode("sort", "ranked", 0, 0);
        const auto ids = [](const QJsonValue &value) {
            QStringList names;
            for (const auto &row : value.toArray()) names << row.toObject()["id"].toString();
            return names.join(",");
        };
        check(BlueprintPreview::parseRule("status = \"open\"")["value"] == "open"
              && BlueprintPreview::parseRule("count != 3")["operator"] == "not-equals"
              && BlueprintPreview::parseRule("tags contains urgent")["value"] == "urgent"
              && BlueprintPreview::ruleText(BlueprintPreview::parseRule("note = \"say \\\"hi\\\"\"")) == "note = \"say \\\"hi\\\"\""
              && session.settingError(filter).isEmpty()
              && !session.settingError([&] { auto bad = filter; bad["setting"] = "amount about 5"; return bad; }()).isEmpty(),
              "Filter rules parse comparisons, text, numbers, and quoted text and reject unknown comparisons");
        check(ids(runNode(filter, {{"rows", rows}}, "rows")) == "a,c", "Filter rows keeps rows that pass the default rule");
        check(ids(runNode(sort, {{"rows", rows}}, "rows")) == "c,a,b,d", "Sort rows orders by the field, largest first, missing last");
        auto knowledge = session.makeNode("search", "docs", 0, 0);
        knowledge["setting"] = "2";
        check(runNode(knowledge, {{"query", "refund"}}, "context").isUndefined(),
              "Knowledge search fails clearly when no documents are indexed");
        // A clean profile picks its embedder by memory; use the small one the selftests cache.
        auto configured = std::make_shared<int>(0);
        client.post("/rag/config", {{"model", "all-MiniLM-L6-v2"}},
            [configured](int status, const QJsonDocument &) { *configured = status ? status : -1; });
        waitFor([&] { return *configured != 0; }, 10000);
        auto ingested = std::make_shared<int>(0);
        client.post("/rag/documents", {{"name", "policy.md"}, {"kind", "md"},
            {"content", "# Refund policy\n\nRefunds are issued within five business days after the item arrives."
                        "\n\n# Shipping\n\nStandard shipping takes three to seven days."}},
            [ingested](int status, const QJsonDocument &) { *ingested = status ? status : -1; });
        waitFor([&] { return *ingested != 0; }, 90000);
        // The GGUF-only package has no embedding model; there, a clear 503 is the right answer.
        const bool withoutMl = qEnvironmentVariable("MAGNITE_PACKAGE_WITHOUT_ML") == "1";
        if (withoutMl && *ingested == 503) {
            fprintf(stderr, "[blueprints-live] skip: Knowledge indexing needs the ML extras this package omits\n");
        } else if (check(*ingested == 201, "the clean profile indexes a Knowledge document for search")) {
            const auto context = runNode(knowledge, {{"query", "How long do refunds take?"}}, "context").toString();
            check(context.startsWith("[1] policy.md: ") && context.contains("five business days"),
                  "Knowledge search returns cited passages for a Model prompt");
        }
        check(session.settingError(validate).isEmpty(), "Validate data accepts its default rules");
        const auto valid = runNode(validate, {{"value", QJsonObject{{"id", "INV-1"}}}});
        check(valid == QJsonValue(QJsonObject{{"id", "INV-1"}}), "Validate data passes a matching value");
        check(runNode(validate, {{"value", QJsonObject{{"id", ""}}}}).isUndefined(),
              "Validate data fails a value that breaks its rules");
    }

    if (auto *add = visibleButton(panel, "Add node")) add->click();
    pump();
    if (auto *menu = openQuickAdd(panel)) {
        QStringList rows;
        if (auto *list = menu->findChild<QListWidget *>()) for (int i = 0; i < list->count(); ++i) rows << list->item(i)->text();
        check(rows.contains("Knowledge") && std::none_of(rows.cbegin(), rows.cend(), [](const QString &row) {
                  return row.contains("Pi agent", Qt::CaseInsensitive);
              }), "the live quick-add lists the Knowledge family and no Pi agent");
        capture(*menu, "live-quick-add");
        menu->dismiss();
        pump();
    } else check(false, "the live quick-add opens");
    capture(panel, "live-canvas-dark");
    QSettings().setValue("appearance/studio3ReducedMotion", true);
    panel.resize(740, 620);
    Theme::setDark(false);
    pump();
    check(panel.width() == 740 && panel.findChild<BlueprintView *>()->isVisible(),
          "compact light canvas fits with reduced motion enabled");
    capture(panel, "live-canvas-compact-light");

    if (auto *tree = nodeTree(panel); tree && tree->count()) tree->setCurrentRow(0);
    pump();
    if (auto *test = visibleButton(panel, "Test this node")) test->click();
    if (check(until([&] {
        const auto *start = visibleButton(panel, "Test node");
        return start && !start->isEnabled() && visibleNamed<QPlainTextEdit>(panel, "Run input");
    }), "the isolated draft test exposes a typed input editor and waits for it")) {
        auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input");
        message->setPlainText(R"({"value":{"message":"isolated test"}})");
        check(visibleButton(panel, "Test node")->isEnabled(), "typing the input turns Test node on");
        visibleButton(panel, "Test node")->click();
        check(until([&] { return visibleText(panel, "isolated test"); }, 15000),
              "isolated draft node returns the supplied typed input");
    }

    if (auto *save = visibleButton(panel, "Publish")) save->click();
    if (!check(until([&] { return !session.published().isEmpty() && visibleText(panel, "Revision 1"); }),
               "saving publishes a backend revision from the native editor")) return failures;
    check(until([&] {
        auto *picker = workflowPicker();
        return picker && picker->currentData().toString() == graphId && picker->currentText().contains("Rev 1");
    }), "the Run tab's workflow picker updates when the draft is published");
    if (auto *mode = visibleButton(chat, "Tool mode")) mode->click();
    auto *taskSend = visibleButton(chat, "Send ↑");
    if (auto *message = visibleNamed<QPlainTextEdit>(chat, "Task message")) message->setPlainText("Help with a task.");
    check(until([&] { return visibleText(chat, "Load a model first"); }) &&
          visibleNamed<ModelPicker>(chat, "Model") && taskSend && !taskSend->isEnabled(),
          "Tool mode offers a model picker and disables sending without a loaded model");
    capture(chat, "live-conversation-tool-light");
    // Dirty edits in the editor must not change what the Run tab runs.
    const auto unedited = session.blueprint(graphId);
    auto changed = draft;
    changed["revision"] = 1;
    changed["name"] = "Unpublished edits";
    session.saveBlueprint(changed);
    panel.openBlueprint(graphId);
    pump();
    panel.showRunTab();
    auto *send = visibleButton(panel, "Start run");
    check(until([&] { return visibleNamed<QPlainTextEdit>(panel, "Run input") && visibleText(panel, "Runs revision 1"); }) &&
              panel.showingRunTab() && visibleText(panel, "tool-workspace"),
          "the Run tab shows the saved revision's inputs, its folder, and that the edits are left out");
    const auto openRequest = QString::fromUtf8(R"({"request":{"action":"open","target":"https://example.com/blueprint-check"}})");
    if (auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input")) message->setPlainText(openRequest);
    if (until([&] { return send && send->isEnabled(); })) {
        send->setFocus();
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
        QCoreApplication::sendEvent(send, &press);
        QCoreApplication::sendEvent(send, &release);
    }
    if (!check(until([&] { return visibleButton(panel, "Deny") != nullptr; }),
               "a run started from the keyboard uses the saved graph and pauses at the exact approval")) return failures;
    const auto runId = session.runs(graphId).first().toObject()["id"].toString();
    const auto record = session.run(runId);
    check(record["revision"] == 1 && record["blueprintId"] == graphId && record["name"] == "Check an action" &&
          visibleText(panel, "https://example.com/blueprint-check") && !visibleText(panel, "\"messages\": null"),
          "the Run tab shows the persisted revision and exact target");
    capture(panel, "live-run-tab-approval-light");
    session.saveBlueprint(unedited);
    panel.openBlueprint(graphId, BlueprintTopBar::View::Run);
    // The run page loads its record from the backend; a slow runner needs more than one pump.
    check(until([&] { return visibleText(panel, runId) && visibleButton(panel, "Deny"); }),
          "reopening the workflow shows the same pending run");
    client.abortAll();
    client.setBaseUrl({});
    check(until([&] {
        const auto *deny = visibleButton(panel, "Deny");
        return deny && !deny->isEnabled();
    }), "pending decisions are unavailable while disconnected");
    client.setBaseUrl(manager.baseUrl());
    check(until([&] { return visibleButton(panel, "Deny") && visibleButton(panel, "Deny")->isEnabled(); }),
          "the pending decision is restored on reconnect");
    if (auto *deny = visibleButton(panel, "Deny")) deny->click();
    // Rewritten (projects, Phase 3): the run and its inputs share one page, so the denial is checked there.
    check(waitForState(session, runId, "failed") && until([&] { return visibleText(panel, "Tool action ended"); }),
          "denial ends the durable run");
    check(until([&] { return visibleText(panel, "Denied"); }), "the Run tab shows the denial");
    if (auto *details = visibleButton(panel, "Show action details")) details->click();
    check(visibleText(panel, "https://example.com/blueprint-check"),
          "a settled activity block can reopen the action details reviewed in this session");
    Theme::setDark(true);
    pump();
    capture(panel, "live-run-failure-dark");
    check(session.run(runId)["decisions"].toArray().first().toObject()["status"] == "denied",
          "the persisted approval audit records the denial");

    const auto outputShows = [&](const QString &expected) {
        for (const auto *box : panel.findChildren<QPlainTextEdit *>("blueprintCode"))
            if (box->isVisible() && box->isReadOnly() && box->accessibleName() == "Action output"
                && box->toPlainText().contains(expected)) return true;
        return false;
    };

    const auto python = QStandardPaths::findExecutable("python3");
    if (!python.isEmpty()) {
        // The commands the check approves only print Python's version or exit with a code.
        if (auto *target = visibleNamed<QComboBox>(panel, "Run target")) target->setCurrentIndex(0);
        if (auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input"))
            message->setPlainText(BlueprintPreview::jsonText(QJsonObject{{"request",
                QJsonObject{{"action", "command"}, {"executable", python}, {"arguments", QJsonArray{"--version"}}}}}));
        if (auto *start = visibleButton(panel, "Start run")) start->click();
        if (check(until([&] { return visibleButton(panel, "Approve once") && visibleText(panel, "--version"); }) &&
                  visibleText(panel, "Working directory"), "Blueprints shows the executable, argument list, and working directory")) {
            const auto approvedId = session.runs(graphId).first().toObject()["id"].toString();
            capture(panel, "live-run-approval-dark");
            visibleButton(panel, "Approve once")->click();
            check(waitForState(session, approvedId, "passed") &&
                session.run(approvedId)["decisions"].toArray().first().toObject()["status"] == "completed",
                "Approve once completes the exact command through the broker");
            // No "Show action details" click: the result is there to be checked.
            check(until([&] { return outputShows("Python 3") && visibleText(panel, "--version"); }),
                  "a finished command shows what ran and what it printed");
            for (auto *box : panel.findChildren<QPlainTextEdit *>("blueprintCode")) {
                if (!box->isVisible() || box->accessibleName() != "Action output") continue;
                for (auto *parent = box->parentWidget(); parent; parent = parent->parentWidget())
                    if (auto *area = qobject_cast<QScrollArea *>(parent)) { area->ensureWidgetVisible(box); break; }
            }
            pump();
            capture(panel, "live-command-output-dark");
        }

        // Before the canvas check below switches the view away from the run form.
        {
            // File writes and refusals through the same approval node. Nothing leaves the scratch folder.
            QTemporaryDir scratch;
            const auto submit = [&](const QJsonObject &request) {
                if (auto *target = visibleNamed<QComboBox>(panel, "Run target")) target->setCurrentIndex(0);
                if (auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input"))
                    message->setPlainText(BlueprintPreview::jsonText(QJsonObject{{"request", request}}));
                if (auto *start = visibleButton(panel, "Start run")) start->click();
            };
            const auto contents = [](const QString &path) {
                QFile file(path);
                return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
            };
            const auto showsContent = [&](const QString &expected) {
                for (const auto *box : panel.findChildren<QPlainTextEdit *>("blueprintCode"))
                    if (box->isVisible() && box->isReadOnly() && box->toPlainText() == expected) return true;
                return false;
            };
            const auto newestRun = [&] { return session.runs(graphId).first().toObject()["id"].toString(); };
            const auto file = scratch.filePath("approved.txt");

            submit({{"action", "write"}, {"target", file}, {"content", "from magnite space"}});
            const bool creating = until([&] { return visibleButton(panel, "Approve once") && visibleText(panel, "Create file"); });
            check(creating && showsContent("from magnite space") && !QFile::exists(file),
                  "a write shows its content and waits for approval");
            if (creating) {
                const auto id = newestRun();
                capture(panel, "live-write-approval-dark");
                visibleButton(panel, "Approve once")->click();
                check(waitForState(session, id, "passed") && contents(file) == "from magnite space",
                      "an approved write creates the file with exactly that content");
            }

            submit({{"action", "write"}, {"target", file}, {"content", "second"}, {"overwrite", true}});
            const bool replacing = until([&] { return visibleButton(panel, "Deny") && visibleText(panel, "Replace file"); });
            check(replacing && visibleText(panel, "This replaces the current contents"),
                  "replacing a file is declared before approval");
            if (replacing) {
                const auto id = newestRun();
                Theme::setDark(false);
                pump();
                capture(panel, "live-replace-approval-light");
                // The theme switch can leave the card hidden for a few milliseconds.
                if (check(until([&] { return visibleButton(panel, "Deny"); }), "the card is still there after a theme switch"))
                    visibleButton(panel, "Deny")->click();
                check(waitForState(session, id, "failed") && contents(file) == "from magnite space",
                      "a denied replacement leaves the file unchanged");
                Theme::setDark(true);
                pump();
            }

            if (!python.isEmpty()) {
                submit({{"action", "command"}, {"executable", python},
                        {"arguments", QJsonArray{"-c", "raise SystemExit(3)"}}});
                const bool offered = until([&] { return visibleButton(panel, "Approve once") && visibleText(panel, "SystemExit"); });
                check(offered, "a command that will fail waits for approval");
                if (offered) {
                    visibleButton(panel, "Approve once")->click();
                    check(until([&] { return outputShows("(no output)") && visibleText(panel, "Output · exit code 3"); }),
                          "a failed command that printed nothing says so with its exit code");
                    for (auto *box : panel.findChildren<QPlainTextEdit *>("blueprintCode")) {
                        if (!box->isVisible() || box->accessibleName() != "Action output") continue;
                        for (auto *parent = box->parentWidget(); parent; parent = parent->parentWidget())
                            if (auto *area = qobject_cast<QScrollArea *>(parent)) { area->ensureWidgetVisible(box); break; }
                    }
                    pump(600);
                    capture(panel, "live-command-failed-dark");
                }
            }

            submit({{"action", "read"}, {"target", scratch.filePath("missing.txt")}});
            check(until([&] { return visibleText(panel, "Not run") && visibleText(panel, "The file does not exist."); }),
                  "a refused action is shown with its reason");
            pump(600);
            capture(panel, "live-not-run-dark");
        }

        // The canvas check runs the request the run form holds, so put the command back.
        if (auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input"))
            message->setPlainText(BlueprintPreview::jsonText(QJsonObject{{"request",
                QJsonObject{{"action", "command"}, {"executable", python}, {"arguments", QJsonArray{"--version"}}}}}));

        // The same request started with Run on the canvas is approved on the canvas.
        if (auto *build = visibleButton(panel, "Build")) build->click();
        pump();
        auto *bar = panel.findChild<BlueprintTopBar *>();
        if (auto *run = bar ? visibleNamed<QPushButton>(*bar, "Run") : nullptr) run->click();
        const auto canvasApproval = [&]() -> QWidget * {
            for (auto *widget : panel.findChildren<QWidget *>("blueprintCanvasApproval"))
                if (widget->isVisible()) return widget;
            return nullptr;
        };
        if (check(until([&] {
                auto *approval = canvasApproval();
                return approval && visibleText(*approval, "Run command") && visibleButton(*approval, "Approve once");
            }), "canvas run shows approvals on the canvas")) {
            const auto canvasRun = session.runs(graphId).first().toObject()["id"].toString();
            capture(panel, "live-canvas-approval-dark");
            visibleButton(*canvasApproval(), "Approve once")->click();
            check(waitForState(session, canvasRun, "passed") &&
                      until([&] { return !canvasApproval() && visibleText(panel, "Completed"); }),
                  "approving on the canvas completes the run and the toast reports it");
        }
    }

    {
        // Read files → Write a file in the clean profile, with both actions approved.
        const QDir workspace(QDir(home.path()).filePath("tool-workspace"));
        QDir().mkpath(workspace.filePath("inbox"));
        for (const auto &[name, text] : {std::pair{"one.md", "first"}, std::pair{"two.md", "second"}}) {
            QFile file(workspace.filePath(QString("inbox/") + name));
            if (file.open(QIODevice::WriteOnly)) file.write(text);
        }
        const auto typed = [](QJsonObject node, const QString &side, const QString &id, const QString &type,
                              const QJsonObject &schema) {
            auto ports = node[side].toArray();
            for (int i = 0; i < ports.size(); ++i) {
                auto port = ports.at(i).toObject();
                if (port["id"] != id) continue;
                port["type"] = type;
                port["schema"] = schema;
                ports.replace(i, port);
            }
            node[side] = ports;
            return node;
        };
        const QJsonObject text{{"type", "string"}}, array{{"type", "array"}}, object{{"type", "object"}};
        auto name = session.makeNode("constant", "name", 220, 180);
        name["setting"] = "\"report.json\"";
        auto write = typed(session.makeNode("write-file", "write", 440, 0), "in", "value", "array", array);
        write["format"] = "json";
        QJsonObject files{{"id", BlueprintPreview::id()}, {"name", "Folder report check"}, {"revision", 0}, {"dirty", true},
            {"nodes", QJsonArray{typed(session.makeNode("input", "folder", 0, 0), "out", "value", "text", text),
                                 session.makeNode("read-files", "read", 220, 0), name, write,
                                 typed(typed(session.makeNode("output", "result", 660, 0), "in", "value", "receipt", object),
                                       "out", "value", "receipt", object)}},
            {"edges", QJsonArray{edge("folder", "value", "read", "folder"), edge("read", "files", "write", "value"),
                                 edge("name", "value", "write", "path"), edge("write", "receipt", "result", "value")}}};
        QJsonObject published;
        QString publishError;
        bool publishDone = false;
        session.publish(files, [&](const auto &result, const auto &error) {
            published = result;
            publishError = error;
            publishDone = true;
        });
        if (check(until([&] { return publishDone; }, 15000) && !published.isEmpty(),
                  qPrintable("the Files check blueprint publishes " + publishError))) {
            QString filesRun;
            session.runLive(published, QJsonObject{{"folder", "inbox"}}, {}, {},
                            [&](const auto &run, const auto &) { filesRun = run["id"].toString(); });
            // Nothing on screen watches this run, so reload it while waiting.
            QElapsedTimer sinceLoad;
            sinceLoad.start();
            const auto reload = [&] {
                if (sinceLoad.elapsed() < 400) return;
                sinceLoad.restart();
                session.loadRun(filesRun);
            };
            const auto approveNext = [&](const QString &type) {
                QJsonObject waiting;
                const bool found = until([&] {
                    reload();
                    for (const auto &value : session.run(filesRun)["decisions"].toArray())
                        if (value.toObject()["status"] == "waiting" && value.toObject()["type"] == type)
                            waiting = value.toObject();
                    return !waiting.isEmpty();
                }, 15000);
                if (found) session.decide(filesRun, true, waiting);
                return found;
            };
            const bool approved = until([&] { return !filesRun.isEmpty(); }) && approveNext("Read files")
                                  && approveNext("Create file");
            QFile report(workspace.filePath("report.json"));
            const bool written = approved && until([&] {
                                     reload();
                                     return session.run(filesRun)["status"] == "passed";
                                 }, 20000)
                                 && report.open(QIODevice::ReadOnly);
            const auto rows = written ? QJsonDocument::fromJson(report.readAll()).array() : QJsonArray{};
            const bool ok = rows.size() == 2 && rows.at(0).toObject()["name"] == "one.md"
                            && rows.at(1).toObject()["name"] == "two.md";
            if (!ok)
                std::fprintf(stderr, "[blueprints-live] files run %s: approved=%d %s\n", qPrintable(filesRun), approved,
                             QJsonDocument(session.run(filesRun)).toJson(QJsonDocument::Compact).left(3000).constData());
            check(ok, "files node reads a folder and writes a report after approvals");

            // A folder Input with a long name must not widen the Run setup column past its viewport:
            // the column has no horizontal scroll bar, so the whole card was cut off on the right.
            auto pathNodes = published["nodes"].toArray();
            auto pathNode = pathNodes.first().toObject();
            pathNode["name"] = "Folder (try examples/documents)";
            pathNode["input_type"] = "folder";
            pathNodes.replace(0, pathNode);
            auto longName = published;
            longName["nodes"] = pathNodes;
            longName["dirty"] = true;
            // Published, because the Run tab shows the Inputs of the saved revision.
            bool renamed = false;
            session.publish(longName, [&](const auto &, const auto &error) { renamed = error.isEmpty(); });
            check(until([&] { return renamed; }, 15000), "the renamed folder Input publishes");
            panel.showLibrary();
            pump();
            openFromLibrary(panel, "Folder report check");
            if (until([&] { return visibleNamed<QPushButton>(panel, "Run tab"); })) visibleNamed<QPushButton>(panel, "Run tab")->click();
            pump();
            auto *choose = panel.findChild<QPushButton *>("composerAttach");
            auto *form = panel.findChild<WorkflowInputsForm *>();
            QScrollArea *setup = nullptr;
            for (QWidget *up = panel.findChild<QWidget *>("blueprintRunSetup"); up && !setup; up = up->parentWidget())
                setup = qobject_cast<QScrollArea *>(up);
            const auto inside = [&] {
                return form->mapTo(setup->viewport(), QPoint(form->width(), 0)).x() <= setup->viewport()->width();
            };
            const bool shown = until([&] { return choose && choose->isVisible() && choose->isEnabled(); }) && setup && form;
            check(shown && inside(), "a long folder Input name keeps the Run setup card inside its column");
            // The attached folder's chip carries the same name.
            auto *tray = panel.findChild<AttachmentTray *>();
            if (shown && tray) tray->addPaths({workspace.filePath("inbox")});
            check(shown && tray && until([&] { return form->hasPaths(); }) && inside(), "and so does its attached folder");
            capture(panel, "live-run-setup-long-path");
        }
    }

    {
        // W4 and W5: one small child, "Label item" (a row → "<name>"), reused for every dataset row and
        // for every file in a folder.
        const QJsonObject text{{"type", "string"}}, object{{"type", "object"}}, array{{"type", "array"}};
        const auto port = [](const QString &id, const QString &type, const QJsonObject &schema) {
            return QJsonObject{{"id", id}, {"name", id}, {"type", type}, {"schema", schema}};
        };
        const auto with = [](QJsonObject node, const QJsonArray &in, const QJsonArray &out) {
            node["in"] = in;
            node["out"] = out;
            return node;
        };
        const auto publish = [&](QJsonObject graph) {
            QJsonObject published;
            QString error;
            bool done = false;
            session.publish(graph, [&](const auto &result, const auto &message) {
                published = result;
                error = message;
                done = true;
            });
            until([&] { return done; }, 15000);
            if (published.isEmpty()) std::fprintf(stderr, "[blueprints-live] publish failed: %s\n", qPrintable(error));
            return published;
        };
        auto field = with(session.makeNode("field", "name", 200, 0), {port("value", "object", object)},
                          {port("value", "text", text)});
        field["setting"] = "name";
        auto fill = with(session.makeNode("template", "fill", 400, 0), {port("name", "text", text)},
                         {port("value", "text", text)});
        fill["setting"] = "<{name}>";
        const auto child = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Label item"}, {"revision", 0},
            {"dirty", true}, {"nodes", QJsonArray{
                with(session.makeNode("input", "item", 0, 0), {}, {port("value", "object", object)}), field, fill,
                with(session.makeNode("output", "label", 600, 0), {port("value", "text", text)},
                     {port("value", "text", text)})}},
            {"edges", QJsonArray{edge("item", "value", "name", "value"), edge("name", "value", "fill", "name"),
                                 edge("fill", "value", "label", "value")}}});
        if (check(!child.isEmpty(), "the Label item child publishes")) {
            BlueprintNodeFields fields(session, "workflow", session.makeNode("run-blueprint", "run", 0, 0));
            int edits = 0;
            QObject::connect(&fields, &BlueprintNodeFields::edited, [&] { ++edits; });
            if (auto *pick = fields.findChild<QComboBox *>("Blueprint"))
                pick->setCurrentIndex(pick->findData(child["id"].toString()));
            check(until([&] { return edits > 0 && fields.node()["in"].toArray().first().toObject()["id"] == "item"; })
                      && fields.node()["out"].toArray().first().toObject()["id"] == "label" && fields.portsChanged(),
                  "picking a child sets the node's pins from the child once its revision loads");

            const auto [eachIn, eachOut] = BlueprintPreview::childPorts(child, "for-each", "item");
            auto each = with(session.makeNode("for-each", "each", 200, 0), eachIn, eachOut);
            each["blueprint"] = child["id"];
            each["revision"] = child["revision"];
            each["itemInput"] = "item";
            const auto results = with(session.makeNode("output", "result", 400, 0), {port("value", "array", eachOut.first().toObject()["schema"].toObject())},
                                      {port("value", "array", eachOut.first().toObject()["schema"].toObject())});
            auto rows = session.makeNode("dataset-rows", "rows", 0, 0);
            rows["setting"] = R"([{"name": "a"}, {"name": "b"}, {"name": "c"}])";
            const auto w4 = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Label every row"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{rows, each, results}},
                {"edges", QJsonArray{edge("rows", "rows", "each", "items"), edge("each", "results", "result", "value")}}});
            QString w4Run;
            if (!w4.isEmpty())
                session.runLive(w4, QJsonObject{}, {}, {}, [&](const auto &run, const auto &) { w4Run = run["id"].toString(); });
            QElapsedTimer sinceLoad;
            sinceLoad.start();
            const auto settled = [&](const QString &id) {
                return until([&] {
                    if (sinceLoad.elapsed() > 400) {
                        sinceLoad.restart();
                        session.loadRun(id);
                    }
                    const auto status = session.run(id)["status"].toString();
                    return status == "passed" || status == "failed";
                }, 20000);
            };
            const bool w4Done = until([&] { return !w4Run.isEmpty(); }) && settled(w4Run);
            const auto w4Record = session.run(w4Run);
            QJsonObject eachStep;
            for (const auto &value : w4Record["steps"].toArray())
                if (value.toObject()["id"] == "each") eachStep = value.toObject();
            check(w4Done && w4Record["status"] == "passed"
                      && w4Record["result"].toObject()["result"].toArray() == QJsonArray{"<a>", "<b>", "<c>"}
                      && eachStep["items"].toArray().size() == 3
                      && eachStep["progress"].toObject()["done"] == 3,
                  "W4: For each labels every dataset row in order and records each item");
            if (w4Done) {
                panel.openRun(w4Run);
                pump(200);
                for (auto *step : panel.findChildren<QPushButton *>("blueprintStep"))
                    if (step->isVisible() && step->property("blueprintStep") == "each" && !step->isChecked()) step->click();
                pump(100);
                check(visibleText(panel, "Item 3 of 3") && visibleText(panel, "Item 2"),
                      "W4: the run trace shows the item count and every item");
                capture(panel, "live-for-each-trace-dark");
            }

            // W5: the same child over every Markdown file in a folder, then one report file.
            const QDir workspace(QDir(home.path()).filePath("tool-workspace"));
            auto folder = with(session.makeNode("input", "folder", 0, 0), {}, {port("value", "text", text)});
            auto read = session.makeNode("read-files", "read", 200, 0);
            read["pattern"] = "*.md";
            auto eachFile = each;
            eachFile["x"] = 400;
            auto name = session.makeNode("constant", "path", 400, 200);
            name["setting"] = "\"labels.md\"";
            auto write = with(session.makeNode("write-file", "write", 600, 0),
                              {port("value", "array", eachOut.first().toObject()["schema"].toObject()), port("path", "text", text)},
                              {port("receipt", "receipt", object)});
            write["format"] = "markdown";
            const auto receipt = with(session.makeNode("output", "result", 800, 0), {port("value", "receipt", object)},
                                      {port("value", "receipt", object)});
            const auto w5 = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Label every file"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{folder, read, eachFile, name, write, receipt}},
                {"edges", QJsonArray{edge("folder", "value", "read", "folder"), edge("read", "files", "each", "items"),
                                     edge("each", "results", "write", "value"), edge("path", "value", "write", "path"),
                                     edge("write", "receipt", "result", "value")}}});
            QString w5Run;
            if (!w5.isEmpty())
                session.runLive(w5, QJsonObject{{"folder", "inbox"}}, {}, {},
                                [&](const auto &run, const auto &) { w5Run = run["id"].toString(); });
            const auto approve = [&](const QString &type) {
                QJsonObject waiting;
                const bool found = until([&] {
                    if (sinceLoad.elapsed() > 400) {
                        sinceLoad.restart();
                        session.loadRun(w5Run);
                    }
                    for (const auto &value : session.run(w5Run)["decisions"].toArray())
                        if (value.toObject()["status"] == "waiting" && value.toObject()["type"] == type)
                            waiting = value.toObject();
                    return !waiting.isEmpty();
                }, 15000);
                if (found) session.decide(w5Run, true, waiting);
                return found;
            };
            const bool w5Approved = until([&] { return !w5Run.isEmpty(); }) && approve("Read files") && approve("Create file");
            QFile labels(workspace.filePath("labels.md"));
            const bool w5Done = w5Approved && settled(w5Run) && session.run(w5Run)["status"] == "passed"
                                && labels.open(QIODevice::ReadOnly);
            const auto written = w5Done ? QString::fromUtf8(labels.readAll()) : QString();
            if (!w5Done)
                std::fprintf(stderr, "[blueprints-live] W5 run: %s\n",
                             QJsonDocument(session.run(w5Run)).toJson(QJsonDocument::Compact).left(2500).constData());
            check(written.contains("<one.md>") && written.contains("<two.md>"),
                  "W5: For each labels every file in a folder and one approved write saves the report");

#ifdef Q_OS_WIN
            // W6 runs a POSIX shell script; Windows has no /bin/sh to run it with.
            std::fprintf(stderr, "[blueprints-live] skip: W6 runs a shell script, which needs macOS or Linux\n");
#else
            // W6 (Phase 4): Run command passes a hostile path as one argument, after approving the exact command.
            QDir(workspace).mkpath("scripts");
            QFile notify(workspace.filePath("scripts/notify.sh"));
            if (notify.open(QIODevice::WriteOnly)) {
                notify.write("#!/bin/sh\necho \"count=$#\"\necho \"sent $1\"\n");
                notify.close();
                notify.setPermissions(notify.permissions() | QFileDevice::ExeOwner);
            }
            auto csvPath = with(session.makeNode("input", "path", 0, 0), {}, {port("value", "text", text)});
            auto command = with(session.makeNode("run-command", "notify", 200, 0), {port("path", "text", text)},
                                {port("receipt", "receipt", object)});
            command["timeout_s"] = "20";
            const auto commandOut = with(session.makeNode("output", "result", 400, 0), {port("value", "receipt", object)},
                                         {port("value", "receipt", object)});
            const auto w6 = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Notify"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{csvPath, command, commandOut}},
                {"edges", QJsonArray{edge("path", "value", "notify", "path"), edge("notify", "receipt", "result", "value")}}});
            const QString hostile = "triage report; touch pwned.txt.csv";
            QString w6Run;
            if (!w6.isEmpty())
                session.runLive(w6, QJsonObject{{"path", hostile}}, {}, {},
                                [&](const auto &run, const auto &) { w6Run = run["id"].toString(); });
            QJsonObject commandCard;
            const bool w6Asked = until([&] { return !w6Run.isEmpty(); }) && until([&] {
                if (sinceLoad.elapsed() > 400) {
                    sinceLoad.restart();
                    session.loadRun(w6Run);
                }
                for (const auto &value : session.run(w6Run)["decisions"].toArray())
                    if (value.toObject()["status"] == "waiting" && value.toObject()["type"] == "Run command")
                        commandCard = value.toObject();
                return !commandCard.isEmpty();
            }, 15000);
            check(w6Asked && commandCard["args"].toArray() == QJsonArray{hostile} && commandCard["timeout"].toInt() == 20
                      && commandCard["executable"].toString().endsWith("scripts/notify.sh"),
                  "W6: the approval shows the exact program, the path as one argument and the time limit");
            if (w6Asked) session.decide(w6Run, true, commandCard);
            QJsonObject w6Receipt;
            if (w6Asked && settled(w6Run))
                for (const auto &value : session.run(w6Run)["steps"].toArray())
                    if (value.toObject()["id"] == "notify") w6Receipt = value.toObject()["output"].toObject()["receipt"].toObject();
            check(w6Receipt["exit_code"].toInt(-1) == 0 && w6Receipt["output"].toString().contains("count=1")
                      && w6Receipt["output"].toString().contains("sent " + hostile) && !workspace.exists("pwned.txt.csv"),
                  "W6: the command runs once with the path quoted and returns its exit code and output");
            if (w6Receipt.isEmpty())
                std::fprintf(stderr, "[blueprints-live] W6 run: %s\n",
                             QJsonDocument(session.run(w6Run)).toJson(QJsonDocument::Compact).left(2500).constData());

#endif

            // Phase 5: the bundled examples are there on connect, laid out by step depth.
            QHash<QString, QString> examples;
            check(until([&] {
                for (const auto &value : session.saved()) {
                    const auto item = value.toObject();
                    if (item["name"].toString().startsWith("Example ")) examples[item["name"].toString()] = item["id"].toString();
                }
                return examples.size() >= 9;
            }, 15000), "the nine bundled examples (A, B and C) are listed when the app connects");
            QStringList warned;
            int wired = 0, answered = 0;
            for (auto it = examples.cbegin(); it != examples.cend(); ++it)
                session.getBlueprint(it.value(), true, [&, name = it.key()](const auto &graph, const auto &) {
                    ++answered;
                    wired += !graph["edges"].toArray().isEmpty();
                    for (const auto &warning : BlueprintPreview::warnings(graph)) warned << name + ": " + warning.node;
                });
            until([&] { return answered == examples.size(); }, 10000);
            check(wired == examples.size() && warned.isEmpty(),
                  qUtf8Printable("the bundled examples show no warnings " + warned.join(", ")));
            QJsonObject morning;
            bool loaded = false;
            session.getBlueprint(examples.value("Example C · Morning inbox"), true, [&](const auto &graph, const auto &) {
                morning = graph;
                loaded = true;
            });
            until([&] { return loaded; }, 10000);
            QSet<QString> spots;
            QSet<int> columns;
            for (const auto &value : morning["nodes"].toArray()) {
                const auto node = value.toObject();
                spots.insert(QString("%1,%2").arg(node["x"].toInt()).arg(node["y"].toInt()));
                columns.insert(node["x"].toInt());
            }
            check(morning["nodes"].toArray().size() >= 20 && spots.size() == morning["nodes"].toArray().size()
                      && columns.size() >= 5,
                  "an example opens laid out left to right by step depth, with no two steps on top of each other");

            // Example C · Apply rules runs from the canvas without a model and flags a large refund.
            QJsonObject rules;
            loaded = false;
            session.getBlueprint(examples.value("Example C · Apply rules"), true, [&](const auto &graph, const auto &) {
                rules = graph;
                loaded = true;
            });
            until([&] { return loaded; }, 10000);
            const QJsonObject bigRefund{{"queue", "billing"}, {"priority", 2}, {"customer", "Tom"}, {"order_id", "D-900"},
                                        {"refund_amount", 640}, {"summary", "Broken machine."}};
            QString rulesRun;
            if (!rules.isEmpty())
                session.runLive(rules, QJsonObject{{"triage", bigRefund}}, {}, {},
                                [&](const auto &run, const auto &) { rulesRun = run["id"].toString(); });
            QJsonObject decision;
            if (until([&] { return !rulesRun.isEmpty(); }) && settled(rulesRun))
                for (const auto &value : session.run(rulesRun)["steps"].toArray())
                    if (value.toObject()["id"] == "rules_object") decision = value.toObject()["output"].toObject()["value"].toObject();
            check(decision["review"].toBool() && decision["reason"].toString() == "Needs review: Broken machine.",
                  "Example C · Apply rules sends a 640 refund to a person");
            if (!rulesRun.isEmpty()) {
                panel.openRun(rulesRun);
                pump(400);
                capture(panel, "live-example-apply-rules-dark");
            }

            // Save to dataset adds rows to a Training dataset without an approval.
            const QJsonObject rowSchema{{"type", "object"}, {"properties", QJsonObject{{"text", text}}}};
            const QJsonObject rowsSchema{{"type", "array"}, {"items", rowSchema}};
            auto rowNode = session.makeNode("dataset-rows", "rows", 0, 0);
            rowNode["setting"] = R"([{"text": "first"}, {"text": "second"}])";
            rowNode["out"] = QJsonArray{port("rows", "array", rowsSchema)};
            auto saveRows = with(session.makeNode("append-rows", "save", 200, 0), {port("rows", "array", rowsSchema)},
                                 {port("receipt", "receipt", object)});
            saveRows["dataset_name"] = "Live check rows";
            const auto savedOut = with(session.makeNode("output", "result", 400, 0), {port("value", "receipt", object)},
                                       {port("value", "receipt", object)});
            const auto saving = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Save rows"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{rowNode, saveRows, savedOut}},
                {"edges", QJsonArray{edge("rows", "rows", "save", "rows"), edge("save", "receipt", "result", "value")}}});
            QString saveRun;
            if (!saving.isEmpty())
                session.runLive(saving, QJsonObject{}, {}, {}, [&](const auto &run, const auto &error) {
                    saveRun = run["id"].toString();
                    if (!error.isEmpty()) std::fprintf(stderr, "[blueprints-live] save rows start: %s\n", qPrintable(error));
                });
            QJsonObject saveReceipt;
            if (until([&] { return !saveRun.isEmpty(); }) && settled(saveRun))
                for (const auto &value : session.run(saveRun)["steps"].toArray())
                    if (value.toObject()["id"] == "save") saveReceipt = value.toObject()["output"].toObject()["receipt"].toObject();
            check(saveReceipt["rows_added"].toInt() == 2 && saveReceipt["name"] == "Live check rows"
                      && session.run(saveRun)["decisions"].toArray().isEmpty(),
                  "Save to dataset adds two rows to a named Training dataset with no approval");
            if (saveReceipt["rows_added"].toInt() != 2)
                std::fprintf(stderr, "[blueprints-live] save rows: %s\n",
                             QJsonDocument(session.run(saveRun)).toJson(QJsonDocument::Compact).left(2000).constData());

            // A schedule trigger saves beside the blueprint, and its dialog shows it.
            QString triggerError = "pending";
            session.api("PUT", "/blueprints/" + rules["id"].toString() + "/trigger",
                QJsonObject{{"kind", "schedule"}, {"schedule", QJsonObject{{"daily_at", "07:30"}}},
                            {"inputs", QJsonObject{{"triage", bigRefund}}}},
                [&](const auto &, const auto &error) { triggerError = error; });
            until([&] { return triggerError != "pending"; }, 8000);
            check(triggerError.isEmpty(), "a daily trigger saves for Example C · Apply rules");
            QString shownTime;
            QTimer::singleShot(0, &panel, [&] {
                QTimer::singleShot(1200, &panel, [&] {
                    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                    if (!dialog) return;
                    if (auto *time = dialog->findChild<QLineEdit *>("Time (24-hour)")) shownTime = time->text();
                    for (auto *line : dialog->findChildren<QLineEdit *>())
                        if (line->accessibleName() == "Time (24-hour)") shownTime = line->text();
                    capture(*dialog, "live-trigger-dialog-dark");
                    dialog->reject();
                });
            });
            openBlueprintTrigger(session, &panel, rules);
            check(shownTime == "07:30", "Run automatically shows the saved daily time");

            // Evaluate: two labeled cases for Apply rules, one of them expecting the wrong decision.
            QString reportText;
            QTimer::singleShot(0, &panel, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                QPlainTextEdit *cases = nullptr;
                for (auto *edit : dialog->findChildren<QPlainTextEdit *>())
                    if (edit->accessibleName() == "Cases (JSON)") cases = edit;
                QJsonObject small = bigRefund;
                small["refund_amount"] = 20;
                const QJsonArray list{
                    QJsonObject{{"id", "big-refund"}, {"inputs", QJsonObject{{"triage", bigRefund}}},
                                {"expected", QJsonObject{{"rules", QJsonObject{{"review", true}}}}}},
                    QJsonObject{{"id", "small-refund"}, {"inputs", QJsonObject{{"triage", small}}},
                                {"expected", QJsonObject{{"rules", QJsonObject{{"review", true}}}}}}};
                if (cases) cases->setPlainText(QString::fromUtf8(QJsonDocument(list).toJson()));
                for (auto *button : dialog->findChildren<QPushButton *>())
                    if (button->text().startsWith("Evaluate revision")) button->click();
                auto *poll = new QTimer(dialog);
                poll->setInterval(200);
                QObject::connect(poll, &QTimer::timeout, dialog, [&, dialog, poll] {
                    for (auto *label : dialog->findChildren<QLabel *>())
                        if (label->text().contains("cases passed") && !label->text().contains("done…"))
                            reportText = label->text();
                    static int ticks = 0;
                    if (!reportText.isEmpty() || ++ticks > 75) {
                        poll->stop();
                        capture(*dialog, "live-evaluate-dialog-dark");
                        dialog->accept();
                    }
                });
                poll->start();
            });
            openBlueprintEvaluation(session, &panel, rules);
            check(reportText.contains("1 of 2 cases passed (50%)") && reportText.contains("rules.review: 1 of 2")
                      && reportText.contains("small-refund: rules.review is false, expected true"),
                  "Evaluate runs both cases and reports the pass rate, the field score and the failing case");
            if (!reportText.contains("1 of 2")) std::fprintf(stderr, "[blueprints-live] evaluate: %s\n", qPrintable(reportText));

            // Connections: a newer Apply rules makes Process one email's link outdated; the view re-pins it.
            const auto rulesId = examples.value("Example C · Apply rules");
            const auto processId = examples.value("Example C · Process one email");
            QJsonObject rulesRevision;
            QString pending = "pending";
            session.api("GET", "/blueprints/" + rulesId, {}, [&](const auto &doc, const auto &error) {
                rulesRevision = doc;
                pending = error;
            });
            until([&] { return pending != "pending"; }, 8000);
            auto renamed = rulesRevision["blueprint"].toObject();
            renamed["name"] = "Example C · Apply rules (v2)";
            pending = "pending";
            session.api("PUT", QString("/blueprints/%1?expected_revision=%2").arg(rulesId).arg(rulesRevision["revision"].toInt()),
                        renamed, [&](const auto &, const auto &error) { pending = error; });
            until([&] { return pending != "pending"; }, 8000);
            check(pending.isEmpty(), "a second revision of Apply rules saves");
            int cards = 0, lines = 0;
            QString outdatedDetail;
            bool repinned = false;
            QTimer::singleShot(0, &panel, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                auto *view = dialog->findChild<QGraphicsView *>("blueprintConnections");
                auto *poll = new QTimer(dialog);
                poll->setInterval(200);
                int ticks = 0, stage = 0;
                QObject::connect(poll, &QTimer::timeout, dialog, [&, dialog, view, poll, ticks, stage]() mutable {
                    if (++ticks > 120) { poll->stop(); dialog->reject(); return; }
                    QGraphicsItem *target = nullptr;
                    cards = lines = 0;
                    for (auto *item : view->scene()->items()) {
                        const auto key = item->data(0).toString();
                        cards += key.startsWith("card:");
                        lines += key.startsWith("link:");
                        if (key == "link:" + processId + ":rules_step") target = item;
                    }
                    auto *latest = dialog->findChild<QPushButton *>("connectionsLatest");
                    if (stage == 0 && target && cards >= 9) {
                        view->scene()->clearSelection();
                        target->setSelected(true);
                        for (auto *label : dialog->findChildren<QLabel *>())
                            if (label->text().contains("pinned to revision")) outdatedDetail = label->text();
                        capture(*dialog, "live-connections-dark");
                        if (latest && latest->isEnabled()) latest->click();
                        stage = 1;
                    } else if (stage == 1) {
                        // The view reloads after re-pinning and keeps the line selected.
                        for (auto *label : dialog->findChildren<QLabel *>())
                            if (label->text().contains("pinned to revision 2")) repinned = true;
                        if (repinned) { poll->stop(); dialog->reject(); }
                    }
                });
                poll->start();
            });
            openBlueprintConnections(session, &panel);
            check(cards >= 9 && lines >= 5, "Connections shows every example as a card and each call as a line");
            check(outdatedDetail.contains("Revision 2 is the latest"),
                  "a line pinned to an older child revision says a newer one exists");
            QJsonObject map;
            pending = "pending";
            session.api("GET", "/blueprints/connections", {}, [&](const auto &doc, const auto &error) {
                map = doc;
                pending = error;
            });
            until([&] { return pending != "pending"; }, 8000);
            QString status;
            for (const auto &value : map["links"].toArray())
                if (value.toObject()["parent_id"] == processId && value.toObject()["node_id"] == "rules_step")
                    status = value.toObject()["status"].toString() + QString::number(value.toObject()["pinned"].toInt());
            check(repinned && status == "current2", "Use the latest revision re-pins the step from the Connections view");

            // A node pinned to an older child revision can move to the latest one without losing its wires.
            auto revised = child;
            revised["dirty"] = true;
            const auto second = publish(revised);
            if (check(second["revision"].toInteger() == child["revision"].toInteger() + 1, "the child publishes again")) {
                BlueprintNodeFields pinned(session, "workflow", each);
                auto *pick = pinned.findChild<QComboBox *>("Blueprint");
                const auto pinnedText = QString("Label item · Rev %1 (pinned)").arg(child["revision"].toInteger());
                const auto latestText = QString("Label item · Rev %1 (latest)").arg(second["revision"].toInteger());
                check(pick && pick->currentText() == pinnedText && pick->findText(latestText) >= 0,
                      "the picker keeps the pinned revision and offers the latest one");
                int edits = 0;
                QObject::connect(&pinned, &BlueprintNodeFields::edited, [&] { ++edits; });
                if (pick) pick->setCurrentIndex(pick->findText(latestText));
                check(until([&] { return edits > 0; })
                          && pinned.node()["revision"].toInteger() == second["revision"].toInteger(),
                      "choosing the latest revision updates the node's pin");
            }

            // Phase 2: a Branch skips the path not taken, and a failing step can take its failure path.
            const QJsonObject integer{{"type", "integer"}}, boolean{{"type", "boolean"}};
            const auto runAndOpen = [&](const QJsonObject &graph, const QJsonObject &inputs) {
                QString id;
                session.runLive(graph, inputs, {}, {}, [&](const auto &run, const auto &) { id = run["id"].toString(); });
                const bool done = until([&] { return !id.isEmpty(); }) && settled(id);
                if (done) {
                    panel.openRun(id);
                    pump(200);
                }
                return done ? session.run(id) : QJsonObject{};
            };
            auto ten = with(session.makeNode("constant", "ten", 0, 120), {}, {port("value", "integer", integer)});
            ten["setting"] = "10";
            auto over = with(session.makeNode("compare", "over", 150, 0), {port("left", "integer", integer), port("right", "integer", integer)},
                             {port("value", "boolean", boolean)});
            over["setting"] = "greater";
            auto split = with(session.makeNode("branch", "split", 300, 0), {port("condition", "boolean", boolean), port("value", "integer", integer)},
                              {port("true", "integer", integer), port("false", "integer", integer)});
            auto big = with(session.makeNode("template", "big", 450, 0), {port("v", "integer", integer)}, {port("value", "text", text)});
            big["setting"] = "big {v}";
            auto small = with(session.makeNode("template", "small", 450, 150), {port("v", "integer", integer)}, {port("value", "text", text)});
            small["setting"] = "small {v}";
            const auto join = with(session.makeNode("merge", "join", 600, 0), {port("a", "text", text), port("b", "text", text)},
                                   {port("value", "text", text)});
            const auto sized = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Size check"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{with(session.makeNode("input", "n", 0, 0), {}, {port("value", "integer", integer)}),
                    ten, over, split, big, small, join,
                    with(session.makeNode("output", "label", 750, 0), {port("value", "text", text)}, {port("value", "text", text)})}},
                {"edges", QJsonArray{edge("n", "value", "over", "left"), edge("ten", "value", "over", "right"),
                    edge("over", "value", "split", "condition"), edge("n", "value", "split", "value"),
                    edge("split", "true", "big", "v"), edge("split", "false", "small", "v"),
                    edge("big", "value", "join", "a"), edge("small", "value", "join", "b"), edge("join", "value", "label", "value")}}});
            const auto branchRun = sized.isEmpty() ? QJsonObject{} : runAndOpen(sized, QJsonObject{{"n", 3}});
            QString bigStatus;
            for (const auto &value : branchRun["steps"].toArray())
                if (value.toObject()["id"] == "big") bigStatus = value.toObject()["status"].toString();
            check(branchRun["status"] == "passed" && branchRun["result"].toObject()["label"] == "small 3" && bigStatus == "skipped"
                      && visibleText(panel, "Skipped · not on the path taken"),
                  "a Branch runs only the path taken, Merge carries it on, and the trace marks the other path skipped");

            auto strict = with(session.makeNode("validate", "strict", 150, 0), {port("value", "text", text)}, {port("value", "text", text)});
            strict["setting"] = R"({"type": "string", "minLength": 50})";
            strict["onFailure"] = "fallback";
            strict["retries"] = "0";
            auto outs = strict["out"].toArray();
            outs.append(port("failed", "object", object));
            strict["out"] = outs;
            auto why = with(session.makeNode("field", "why", 300, 150), {port("value", "object", object)}, {port("value", "object", object)});
            why["path"] = "error";
            const auto rescue = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Failure path check"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{with(session.makeNode("input", "note", 0, 0), {}, {port("value", "text", text)}),
                    strict, why,
                    with(session.makeNode("output", "ok", 300, 0), {port("value", "text", text)}, {port("value", "text", text)}),
                    with(session.makeNode("output", "rescued", 450, 150), {port("value", "object", object)}, {port("value", "object", object)})}},
                {"edges", QJsonArray{edge("note", "value", "strict", "value"), edge("strict", "value", "ok", "value"),
                    edge("strict", "failed", "why", "value"), edge("why", "value", "rescued", "value")}}});
            const auto rescueRun = rescue.isEmpty() ? QJsonObject{} : runAndOpen(rescue, QJsonObject{{"note", "too short"}});
            check(rescueRun["status"] == "passed" && rescueRun["result"].toObject().contains("rescued")
                      && !rescueRun["result"].toObject().contains("ok") && visibleText(panel, "Took the failure path"),
                  "a failing step takes its failure path instead of stopping the run, and the trace says so");
            capture(panel, "live-failure-path-dark");

            // Phase 3, example B without a model: read every paper, take its title from the first chunk, then
            // sort, save a CSV and list the titles.
            QDir().mkpath(workspace.filePath("papers"));
            for (const auto &[name, body] : {std::pair{"a.md", "# Zebra study\n\nMethods."}, std::pair{"b.md", "# Ant paper\n\nResults."}}) {
                QFile file(workspace.filePath(QString("papers/") + name));
                if (file.open(QIODevice::WriteOnly)) file.write(body);
            }
            auto getText = with(session.makeNode("field", "text", 150, 0), {port("value", "object", object)}, {port("value", "text", text)});
            getText["path"] = "text";
            auto getName = with(session.makeNode("field", "name", 150, 150), {port("value", "object", object)}, {port("value", "text", text)});
            getName["path"] = "name";
            auto chunker = with(session.makeNode("split", "chunks", 300, 0), {port("value", "text", text)}, {port("pieces", "array", array)});
            chunker["mode"] = "chunks";
            chunker["size"] = "2000";
            auto first = with(session.makeNode("pick", "first", 450, 0), {port("value", "array", array)}, {port("value", "text", text)});
            first["position"] = "first";
            auto title = with(session.makeNode("extract", "title", 600, 0), {port("value", "text", text)}, {port("value", "object", object)});
            title["pattern"] = "(?m)^# (?P<title>.+)$";
            title["mode"] = "groups";
            const auto file = with(session.makeNode("build-object", "file", 300, 150), {port("file", "text", text)}, {port("value", "object", object)});
            const auto row = with(session.makeNode("merge-objects", "row", 750, 0), {port("a", "object", object), port("b", "object", object)},
                                  {port("value", "object", object)});
            const auto paper = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Read one paper"}, {"revision", 0},
                {"dirty", true}, {"nodes", QJsonArray{with(session.makeNode("input", "paper", 0, 0), {}, {port("value", "object", object)}),
                    getText, getName, chunker, first, title, file, row,
                    with(session.makeNode("output", "record", 900, 0), {port("value", "object", object)}, {port("value", "object", object)})}},
                {"edges", QJsonArray{edge("paper", "value", "text", "value"), edge("paper", "value", "name", "value"),
                    edge("text", "value", "chunks", "value"), edge("chunks", "pieces", "first", "value"),
                    edge("first", "value", "title", "value"), edge("name", "value", "file", "file"),
                    edge("title", "value", "row", "a"), edge("file", "value", "row", "b"), edge("row", "value", "record", "value")}}});
            if (check(!paper.isEmpty(), "the Read one paper child publishes")) {
                const auto [paperIn, paperOut] = BlueprintPreview::childPorts(paper, "for-each", "paper");
                auto eachPaper = with(session.makeNode("for-each", "each", 300, 0), paperIn, paperOut);
                eachPaper["blueprint"] = paper["id"];
                eachPaper["revision"] = paper["revision"];
                eachPaper["itemInput"] = "paper";
                auto readPapers = session.makeNode("read-files", "read", 150, 0);
                readPapers["pattern"] = "*.md";
                auto sorted = session.makeNode("sort", "sorted", 450, 0);
                sorted["setting"] = "title";
                auto csvName = session.makeNode("constant", "csv", 450, 150);
                csvName["setting"] = "\"papers.csv\"";
                auto saveCsv = with(session.makeNode("write-file", "save", 600, 0), {port("value", "array", array), port("path", "text", text)},
                                    {port("receipt", "receipt", object)});
                saveCsv["format"] = "csv";
                auto titles = with(session.makeNode("pluck", "titles", 450, 300), {port("rows", "array", array)}, {port("values", "array", array)});
                titles["path"] = "title";
                auto listed = with(session.makeNode("join", "listed", 600, 300), {port("items", "array", array)}, {port("value", "text", text)});
                listed["separator"] = ", ";
                const auto table = publish(QJsonObject{{"id", BlueprintPreview::id()}, {"name", "Literature table"}, {"revision", 0},
                    {"dirty", true}, {"nodes", QJsonArray{with(session.makeNode("input", "folder", 0, 0), {}, {port("value", "text", text)}),
                        readPapers, eachPaper, sorted, csvName, saveCsv, titles, listed,
                        with(session.makeNode("output", "saved", 750, 0), {port("value", "receipt", object)}, {port("value", "receipt", object)}),
                        with(session.makeNode("output", "list", 750, 300), {port("value", "text", text)}, {port("value", "text", text)})}},
                    {"edges", QJsonArray{edge("folder", "value", "read", "folder"), edge("read", "files", "each", "items"),
                        edge("each", "results", "sorted", "rows"), edge("sorted", "rows", "save", "value"),
                        edge("csv", "value", "save", "path"), edge("save", "receipt", "saved", "value"),
                        edge("each", "results", "titles", "rows"), edge("titles", "values", "listed", "items"),
                        edge("listed", "value", "list", "value")}}});
                QString tableRun;
                if (!table.isEmpty())
                    session.runLive(table, QJsonObject{{"folder", "papers"}}, {}, {},
                                    [&](const auto &run, const auto &) { tableRun = run["id"].toString(); });
                const auto approveTable = [&](const QString &type) {
                    QJsonObject waiting;
                    const bool found = until([&] {
                        if (sinceLoad.elapsed() > 400) {
                            sinceLoad.restart();
                            session.loadRun(tableRun);
                        }
                        for (const auto &value : session.run(tableRun)["decisions"].toArray())
                            if (value.toObject()["status"] == "waiting" && value.toObject()["type"] == type)
                                waiting = value.toObject();
                        return !waiting.isEmpty();
                    }, 15000);
                    if (found) session.decide(tableRun, true, waiting);
                    return found;
                };
                const bool tableDone = until([&] { return !tableRun.isEmpty(); }) && approveTable("Read files")
                                       && approveTable("Create file") && settled(tableRun);
                QFile csv(workspace.filePath("papers.csv"));
                const auto csvText = tableDone && csv.open(QIODevice::ReadOnly) ? QString::fromUtf8(csv.readAll()) : QString();
                const auto list = session.run(tableRun)["result"].toObject()["list"].toString();
                if (csvText.isEmpty())
                    std::fprintf(stderr, "[blueprints-live] table run: %s\n",
                                 QJsonDocument(session.run(tableRun)).toJson(QJsonDocument::Compact).left(2500).constData());
                check(csvText.indexOf("Ant paper") >= 0 && csvText.indexOf("Ant paper") < csvText.indexOf("Zebra study")
                          && list.contains("Zebra study") && list.contains("Ant paper"),
                      "example B: For each reads every paper's title, Sort orders them, the CSV is written and Join lists them");
            }
        }
    }

    const auto testModel = qEnvironmentVariable("MAGNITE_BLUEPRINTS_LIVE_MODEL");
    const auto adapterModel = qEnvironmentVariable("MAGNITE_BLUEPRINTS_ACCEPTANCE_MODEL");
    if (!adapterModel.isEmpty())
        check(runModelBlueprintAcceptance(session, panel, adapterModel, testModel, captures),
              "clean-profile model and adapter acceptance");
    {
        // GGUF models run in Model and Reasoning nodes; the picker names their format.
        session.refreshOptions();
        until([&] { return !session.fixtures()["models"].toArray().isEmpty(); }, 5000);
        QString gguf;
        for (const auto &value : session.fixtures()["models"].toArray())
            if (value.toObject()["format"] == "gguf") gguf = value.toObject()["name"].toString();
        if (gguf.isEmpty()) {
            std::printf("[blueprints] skip: no GGUF model is registered for the picker check\n");
        } else {
            BlueprintNodeFields fields(session, "model", session.makeNode("generate", "gguf-pick", 0, 0));
            auto *picker = fields.findChild<QComboBox *>();
            bool listed = false;
            for (auto *combo : fields.findChildren<QComboBox *>())
                for (int i = 0; i < combo->count(); ++i) listed |= combo->itemText(i) == gguf + " · GGUF";
            check(picker && listed, "the inspector's checkpoint picker lists GGUF models with their format");
        }
    }
    if (!testModel.isEmpty()) {
        struct CheckpointCheck { QJsonObject info; QString error; bool ready = false; };
        auto checkpoint = std::make_shared<CheckpointCheck>();
        session.checkpoint(modelId(testModel), [checkpoint](const auto &info, const auto &error) {
            *checkpoint = {info, error, true};
        });
        check(until([&] { return checkpoint->ready; }, 15000) && checkpoint->error.isEmpty()
              && checkpoint->info["context_tokens"].toInt() > 0 && checkpoint->info["reasoning"].isBool(),
              "checkpoint options report context and thinking support to the native binding picker");
        auto loadStatus = std::make_shared<int>(0);
        client.post("/inference/load", {{"model", testModel}, {"engine", "torch"}},
            [loadStatus](int status, const QJsonDocument &) { *loadStatus = status ? status : -1; });
        if (check(until([&] { return *loadStatus != 0; }, 30000) && *loadStatus == 200,
                  "loaded an offline local model for the native tool mode check")) {
            chat.refreshEngineStatus();
            if (auto *mode = visibleButton(chat, "Tool mode")) mode->click();
            if (auto *message = visibleNamed<QPlainTextEdit>(chat, "Task message"))
                message->setPlainText("Reply with the word ready. No external actions are needed.");
            if (until([&] { return taskSend && taskSend->isEnabled(); })) taskSend->click();
            check(until([&] {
                const auto runs = session.chatRuns();
                const auto last = runs.last().toObject();
                return last["toolChat"].toBool() && last["status"] == "passed" && last["result"].isString();
            }, 30000), "native Tool mode sends an ad hoc task through Pi and displays its answer");
            check(until([&] { return visibleText(chat, "No actions ran"); }),
                  "an answer without a completed action says so");
            capture(chat, "live-conversation-tool-reply");
            if (auto *message = visibleNamed<QPlainTextEdit>(chat, "Task message"))
                message->setPlainText("Say ready again.");
            if (until([&] { return taskSend && taskSend->isEnabled(); })) taskSend->click();
            check(until([&] {
                const auto runs = session.chatRuns();
                if (runs.isEmpty()) return false;
                const auto last = runs.last().toObject();
                const auto messages = last["messages"].toArray();
                return last["toolChat"].toBool() && last["status"] == "passed" && messages.size() == 3 &&
                    messages.at(1).toObject()["role"] == "assistant" &&
                    messages.at(2).toObject()["content"] == "Say ready again.";
            }, 30000), "a Pi follow-up sends the previous prompt and answer as context");


            if (auto *back = visibleNamed<QPushButton>(panel, "Back to library")) back->click();
            // A text Model node, a constant and an object builder in one draft.
            const auto recordDraft = BlueprintPreview::id();
            {
                auto request = session.makeNode("input", "request", 0, 0);
                auto agent = session.makeNode("generate", "summarize", 245, 0);
                agent["response"] = "text";
                agent["maxTokens"] = 160;
                agent["prompt"] = "Summarize the request in one sentence.";
                agent["model"] = modelId(testModel);
                auto status = session.makeNode("constant", "status", 245, 175);
                status["setting"] = "\"Needs review\"";
                auto record = session.makeNode("build-object", "record", 490, 0);
                const QJsonObject text{{"type", "string"}};
                record["in"] = QJsonArray{
                    QJsonObject{{"id", "summary"}, {"name", "Summary"}, {"type", "text"}, {"schema", text}},
                    QJsonObject{{"id", "status"}, {"name", "Status"}, {"type", "text"}, {"schema", text}}};
                auto output = session.makeNode("output", "result", 735, 0);
                for (const auto &side : {"in", "out"})
                    output[side] = QJsonArray{QJsonObject{{"id", "value"}, {"name", "Record"}, {"type", "object"},
                                                          {"schema", QJsonObject{{"type", "object"}}}}};
                session.saveBlueprint(QJsonObject{{"id", recordDraft}, {"revision", 0}, {"dirty", true},
                    {"name", "Request record"}, {"description", ""},
                    {"nodes", QJsonArray{request, agent, status, record, output}},
                    {"edges", QJsonArray{BlueprintTest::edge("request", "value", "summarize", "value"),
                                         BlueprintTest::edge("summarize", "value", "record", "summary"),
                                         BlueprintTest::edge("status", "value", "record", "status"),
                                         BlueprintTest::edge("record", "value", "result", "value")}}});
            }
            pump(300);
            {
                openFromLibrary(panel, "Request record");
                check(until([&] { return visibleButton(panel, "Publish"); }), "the record draft opens in the editor");
                pump();
                capture(panel, "live-record-graph");
                if (auto *publish = visibleButton(panel, "Publish")) publish->click();
                if (check(until([&] { return visibleText(panel, "Revision 1"); }),
                          "the Model node, constant, and object builder publish together")) {
                    if (auto *tests = visibleNamed<QPushButton>(panel, "Run tab")) tests->click();
                    if (auto *message = visibleNamed<QPlainTextEdit>(panel, "Run input"))
                        message->setPlainText("Please send replacement labels for order 245.");
                    if (auto *start = visibleButton(panel, "Start run")) start->click();
                    check(until([&] {
                        const auto runs = session.runs(recordDraft);
                        const auto run = runs.isEmpty() ? QJsonObject{} : runs.first().toObject();
                        const auto record = run["result"].toObject()["result"].toObject();
                        return run["status"] == "passed" && record["status"] == "Needs review" &&
                               !record["summary"].toString().trimmed().isEmpty() && run["decisions"].toArray().isEmpty();
                    }, 60000), "the Model node returns text and builds the review record");
                    capture(panel, "live-record-result");
                    if (auto *history = visibleButton(panel, "Run history")) history->click();
                    pump(300);
                    capture(panel, "live-run-history");
                    panel.showRunTab();
                    pump(500);
                    capture(panel, "live-run-tab");
                }
            }
        }
    }

    {
        // Dialog tour: open each editor dialog on a representative draft and capture it for review.
        QJsonObject tour{{"id", BlueprintPreview::id()}, {"revision", 0}, {"dirty", true}, {"name", "Dialog tour"},
                         {"description", ""}, {"edges", QJsonArray{}}};
        const QStringList operations{"generate", "reason", "dataset-rows", "search", "filter", "compare", "template"};
        QJsonArray nodes;
        for (int i = 0; i < operations.size(); ++i)
            nodes.append(session.makeNode(operations[i], QString("n%1").arg(i), (i % 3) * 230, (i / 3) * 170));
        tour["nodes"] = nodes;
        session.saveBlueprint(tour);
        if (auto *back = visibleNamed<QPushButton>(panel, "Back to library")) back->click();
        // The library lists the new draft once it has refreshed; open it, then wait for its nodes.
        const bool openTour = until([&] { return libraryRow(panel, "Dialog tour") != nullptr; });
        if (openTour) openFromLibrary(panel, "Dialog tour");
        if (!until([&] { auto *list = nodeTree(panel); return list && list->count() >= operations.size(); }))
            std::fprintf(stderr, "[blueprints-live]   the Dialog tour draft %s\n",
                         openTour ? "opened without its nodes" : "never appeared in the library");
        const auto captureDialog = [&](const QString &name, const std::function<void()> &trigger) {
            bool seen = false;
            QTimer poll;
            poll.setInterval(150);
            QElapsedTimer opened;
            const auto connection = QObject::connect(&poll, &QTimer::timeout, &panel, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                if (!opened.isValid()) opened.start();
                if (opened.elapsed() < 1200) return;  // Let live checkpoint and dataset options arrive.
                capture(*dialog, name);
                seen = true;
                dialog->reject();
            });
            poll.start();
            trigger();
            poll.stop();
            QObject::disconnect(connection);
            return seen;
        };
        // A busy machine can still be applying the node selection when the menu is triggered; give each
        // dialog a second chance before calling it missing, and name the ones that never opened.
        QStringList missing;
        const auto tourDialog = [&](const QString &name, const std::function<void()> &trigger) {
            if (captureDialog(name, trigger)) return 1;
            pump(300);
            if (captureDialog(name, trigger)) return 1;
            missing << name;
            return 0;
        };
        auto *tree = nodeTree(panel);
        int captured = 0;
        for (int i = 0; tree && i < operations.size(); ++i) {
            tree->setCurrentRow(i);
            pump();
            captured += tourDialog("dialog-configure-" + operations[i], [&] {
                triggerNodeMenu(panel.findChild<BlueprintView *>(), panel.findChild<BlueprintView *>()->selection(), "Configure node…");
            });
            if (operations[i] == "generate" || operations[i] == "reason")
                captured += tourDialog("dialog-binding-" + operations[i], [&] {
                    triggerNodeMenu(panel.findChild<BlueprintView *>(), panel.findChild<BlueprintView *>()->selection(), "Change binding…");
                });
            if (operations[i] == "dataset-rows") {
                captured += tourDialog("dialog-dataset", [&] {
                    triggerNodeMenu(panel.findChild<BlueprintView *>(), panel.findChild<BlueprintView *>()->selection(), "Choose dataset…");
                });
                captured += tourDialog("dialog-schema", [&] {
                    for (auto *button : panel.findChildren<QPushButton *>("blueprintPortContract"))
                        if (button->isVisible()) { button->click(); break; }
                });
            }
        }
        capture(panel, "dialog-tour-canvas");
        if (!check(captured == int(operations.size()) + 4, "every editor dialog opens and closes in the dialog tour"))
            std::fprintf(stderr, "[blueprints-live]   never opened: %s\n", qPrintable(missing.join(", ")));
        session.deleteBlueprint(tour["id"].toString());
        if (auto *back = visibleNamed<QPushButton>(panel, "Back to library")) back->click();
        pump();
    }

    {
        // A project made from template A: its workflow runs inside the project, and deleting the project keeps its folder.
        // Outside MAGNITE_HOME: the service refuses project folders inside its own data folder.
        QTemporaryDir projects;
        const auto folder = QDir(projects.path()).filePath("live-project");
        auto created = std::make_shared<QJsonObject>();
        auto createError = std::make_shared<QString>();
        session.createProject({{"name", "Live project"}, {"folder", folder}, {"template", "a"}},
            [created, createError](const QJsonObject &project, const QString &error) {
                *created = project.isEmpty() ? QJsonObject{{"failed", true}} : project;
                *createError = error;
            });
        until([&] { return !created->isEmpty(); }, 20000);
        const auto projectId = (*created)["id"].toString();
        const auto workflows = (*created)["workflows"].toArray();
        if (check(!projectId.isEmpty() && workflows.size() == 1 && QFile::exists(folder + "/examples/documents/report.md"),
                  qUtf8Printable("a project from template A has its workflow and sample files " + *createError))) {
            auto workflow = workflows.first().toObject();
            const auto post = [&](const QString &path, const QJsonObject &body) {
                auto reply = std::make_shared<QJsonObject>();
                session.api("POST", path, body, [reply](const QJsonObject &value, const QString &error) {
                    *reply = value.isEmpty() ? QJsonObject{{"error", error}} : value;
                });
                until([&] { return !reply->isEmpty(); }, 10000);
                return *reply;
            };
            const QJsonObject inputs{{"folder", folder + "/examples/documents"}, {"pattern", "report.md"}};
            auto started = post("/blueprints/" + workflow["id"].toString() + "/runs",
                                {{"revision", workflow["revision"]}, {"mode", "local"}, {"inputs", inputs}});
            if (started["id"].toString().isEmpty()) {
                // Example A cannot start without a model that can write, or without the ML extras. A model-free
                // workflow in the same project still proves that a run belongs to its project.
                fprintf(stderr, "[blueprints-live] note: example A cannot run here (%s); running a model-free workflow\n",
                        qPrintable(started["error"].toString()));
                const QJsonObject text{{"type", "string"}};
                workflow = post("/blueprints?project_id=" + projectId, {{"version", 1}, {"name", "Echo"}, {"nodes", QJsonArray{
                    QJsonObject{{"id", "say"}, {"kind", "input"}, {"operation", "input"}, {"name", "Say"},
                                {"inputs", QJsonObject{}}, {"outputs", QJsonObject{{"value", text}}}},
                    QJsonObject{{"id", "result"}, {"kind", "output"}, {"operation", "output"}, {"name", "Result"},
                                {"inputs", QJsonObject{{"value", text}}}, {"outputs", QJsonObject{{"value", text}}}}}},
                    {"edges", QJsonArray{QJsonObject{{"source", QJsonObject{{"node", "say"}, {"port", "value"}}},
                                                     {"target", QJsonObject{{"node", "result"}, {"port", "value"}}}}}}});
                started = post("/blueprints/" + workflow["id"].toString() + "/runs",
                               {{"revision", workflow["revision"]}, {"mode", "local"}, {"inputs", QJsonObject{{"say", "hello"}}}});
            }
            const auto runId = started["id"].toString();
            check(!runId.isEmpty(), qUtf8Printable("a workflow starts a run in the project " + started["error"].toString()));
            auto listed = std::make_shared<QJsonArray>();
            until([&] {
                auto answered = std::make_shared<bool>(false);
                session.api("GET", "/blueprints/runs?limit=20&project_id=" + projectId, {},
                    [listed, answered](const QJsonObject &reply, const QString &) {
                        *listed = reply["items"].toArray();
                        *answered = true;
                    });
                until([&] { return *answered; }, 3000);
                return !listed->isEmpty();
            }, 10000);
            check(!runId.isEmpty() && !listed->isEmpty() && (*listed)[0].toObject()["id"].toString() == runId,
                  "the run is listed under the project");
            session.refreshProjects();
            session.refreshSaved();
            panel.resize(1280, 800);
            Theme::setDark(true);
            until([&] { return !session.project(projectId).isEmpty(); });
            panel.openProject(projectId);
            pump(60);
            panel.openBlueprint(workflow["id"].toString());
            auto *runs = panel.findChild<QListWidget *>("projectRuns");
            check(until([&] { return runs && runs->isVisible() && runs->count() > 0; }, 10000),
                  "the open project's explorer lists the run");
            capture(panel, "live-open-project-dark");
            const auto echo = [&](const QString &name, const QString &project) {
                const QJsonObject text{{"type", "string"}};
                return post("/blueprints?project_id=" + project, {{"version", 1}, {"name", name}, {"nodes", QJsonArray{
                    QJsonObject{{"id", "say"}, {"kind", "input"}, {"operation", "input"}, {"name", "Say"},
                                {"inputs", QJsonObject{}}, {"outputs", QJsonObject{{"value", text}}}},
                    QJsonObject{{"id", "result"}, {"kind", "output"}, {"operation", "output"}, {"name", "Result"},
                                {"inputs", QJsonObject{{"value", text}}}, {"outputs", QJsonObject{{"value", text}}}}}},
                    {"edges", QJsonArray{QJsonObject{{"source", QJsonObject{{"node", "say"}, {"port", "value"}}},
                                                     {"target", QJsonObject{{"node", "result"}, {"port", "value"}}}}}}});
            };
            auto *tabs = panel.findChild<QTabBar *>("projectWorkflowTabs");
            auto *crumb = panel.findChild<QPushButton *>("projectCrumb");
            const auto tabNames = [&] {
                QStringList names;
                for (int i = 0; tabs && i < tabs->count(); ++i) names << tabs->tabText(i);
                return names;
            };
            const auto second = echo("Second echo", projectId);
            const auto other = echo("Home echo", session.projects().first().toObject()["id"].toString());
            session.refreshSaved();
            until([&] { return !findSaved(session, other["id"].toString()).isEmpty(); });
            const int before = runs ? runs->count() : 0;
            auto secondRun = std::make_shared<QJsonObject>();
            until([&] { return !findSaved(session, second["id"].toString()).isEmpty(); });
            session.api("POST", "/blueprints/" + second["id"].toString() + "/runs",
                        {{"revision", 1}, {"mode", "local"}, {"inputs", QJsonObject{{"say", "again"}}}},
                        [secondRun, &session](const QJsonObject &reply, const QString &) {
                            *secondRun = reply;
                            session.loadRun(reply["id"].toString());
                        });
            check(until([&] { return runs->count() == before + 1; }, 10000), "a run that starts while the project is open joins its Runs");
            panel.openRun((*secondRun)["id"].toString());
            check(until([&] { return tabNames().contains("Second echo"); }, 10000)
                      && tabs->tabText(tabs->currentIndex()) == "Second echo",
                  "opening a run selects its workflow's tab");
            panel.openBlueprint(other["id"].toString());
            check(until([&] { return crumb->text() == "My workflows" && tabNames() == QStringList{"Home echo"}; }, 10000),
                  "opening another project's workflow switches to that project");
            panel.openProject(projectId);
            panel.openBlueprint(second["id"].toString());
            until([&] { return tabNames().contains("Second echo"); }, 10000);
            panel.openBlueprint(workflow["id"].toString());
            until([&] { return tabNames().size() == 2; }, 10000);
            session.removeBlueprint(second["id"].toString(), [](const QJsonObject &, const QString &) {});
            check(until([&] { return tabNames().size() == 1 && !tabNames().contains("Second echo"); }, 10000),
                  "deleting a workflow removes its tab");
            session.removeBlueprint(other["id"].toString(), [](const QJsonObject &, const QString &) {});
            // With a local model, example A is still waiting for approval to read its file, and a project with a run
            // going cannot be deleted. Stop it; the fallback workflow has already ended.
            post("/blueprints/runs/" + runId + "/cancel", {});
            until([&] {
                const auto run = std::make_shared<QJsonObject>();
                session.api("GET", "/blueprints/runs/" + runId, {},
                    [run](const QJsonObject &reply, const QString &error) { *run = error.isEmpty() ? reply : QJsonObject{{"status", "running"}}; });
                until([&] { return !run->isEmpty(); }, 3000);
                const auto status = (*run)["status"].toString();
                return !status.isEmpty() && status != "running" && status != "queued";
            }, 20000);
            auto deleted = std::make_shared<std::optional<QString>>();
            session.deleteProject(projectId, [deleted](const QJsonObject &, const QString &error) { *deleted = error; });
            until([&] { return deleted->has_value(); }, 10000);
            check(deleted->has_value() && (*deleted)->isEmpty() && QFile::exists(folder + "/examples/documents/report.md")
                      && QFile::exists(folder + "/magnite-project.json"),
                  qUtf8Printable("deleting the project keeps its folder and files "
                                 + (deleted->has_value() ? **deleted : QString("(no reply)"))));
            session.refreshProjects();
            check(until([&] { return session.project(projectId).isEmpty(); }), "the deleted project leaves the list");
        }
    }

    client.abortAll();
    client.setBaseUrl({});
    manager.stop();
    fprintf(stderr, "[blueprints-live] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}

// The whole path a person takes, with nothing stood in for: a PDF added in Knowledge, New project from Ask my
// documents (a scan refused, then a lease), questions typed on the Run tab and answers read from it. Needs the
// Knowledge runtime and a downloaded model (MAGNITE_ASK_CHECK_MODEL, Qwen3-0.6B unless set). MAGNITE_ASK_CHECK_FILES
// names a folder with lease.pdf, office-party.pdf and scanned-notice.pdf to use in place of generated ones.
int runAskDocumentsCheck(const QString &captures) {
    int failures = 0;
    auto check = [&failures](bool condition, const QString &message) {
        failures += !condition;
        fprintf(stderr, "[ask-documents] %s %s\n", condition ? "ok:" : "FAIL:", qUtf8Printable(message));
        return condition;
    };
    const auto until = [](const std::function<bool()> &condition, int timeout) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < timeout) pump(50);
        return condition();
    };
    QTemporaryDir home, work;
    if (!check(home.isValid() && work.isValid(), "created a clean data folder")) return failures;
    qputenv("MAGNITE_HOME", home.path().toUtf8());
    const auto capture = [&](QWidget &widget, const QString &name) {
        if (captures.isEmpty()) return;
        QDir().mkpath(captures);
        pump(80);
        widget.grab().save(QDir(captures).filePath(name + ".png"));
    };

    QString folder = qEnvironmentVariable("MAGNITE_ASK_CHECK_FILES");
    if (folder.isEmpty()) {
        folder = work.path();
        const auto write = [](QPdfWriter &pdf, const QString &text) {
            QPainter painter(&pdf);
            painter.setFont(QFont("Helvetica", 12));
            painter.drawText(QRect(0, 0, pdf.width(), pdf.height()), Qt::TextWordWrap, text);
        };
        // The files are complete once the writers go out of scope, at the end of this block.
        QPdfWriter lease(folder + "/lease.pdf"), party(folder + "/office-party.pdf"), scan(folder + "/scanned-notice.pdf");
        write(lease, "Lease agreement.\n\nThe tenant is Maya Rao. The landlord is Peter Lind.\n\nThe monthly rent is 1,450 "
                     "dollars, due on the 5th of each month.\n\nThe lease ends on 31 March 2028.\n\nPets are not allowed.");
        write(party, "Office party plan.\n\nThe party is at the Blue Lantern.\n\nThe budget for the party is 900 dollars.");
        QImage page(600, 800, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter(&page).drawText(60, 80, "The lift will be closed on 9 May.");
        QPainter(&scan).drawImage(QRect(0, 0, scan.width(), scan.height()), page);
    }

    BackendManager manager;
    manager.setAutoRestart(false);
    BackendClient client;
    QObject::connect(&manager, &BackendManager::started, &client, [&] {
        client.setAuthToken(manager.apiToken());
        client.setBaseUrl(manager.baseUrl());
    });
    BlueprintPreview session(client, nullptr);
    BlueprintPanel panel(&session);
    Theme::setDark(true);
    panel.resize(1280, 800);
    panel.show();
    manager.start();
    if (!check(until([&] { return client.isReady() && session.connected(); }, 60000), "the app is connected to its backend")) {
        fprintf(stderr, "%s\n", qUtf8Printable(manager.recentLogs()));
        return failures;
    }

    // Another document is in Knowledge before the project is made.
    QString party, partyError;
    bool added = false;
    session.addDocument(folder + "/office-party.pdf", [&](int, const QJsonObject &document, const QString &error) {
        party = document["id"].toString();
        partyError = error;
        added = true;
    });
    if (!check(until([&] { return added; }, 180000) && !party.isEmpty(), "another PDF is in Knowledge " + partyError)) return failures;

    QMetaObject::invokeMethod(panel.findChild<BlueprintLauncher *>(), "newProjectRequested", Q_ARG(QString, "ask"));
    const auto reference = qEnvironmentVariable("MAGNITE_ASK_CHECK_MODEL", "huggingface:Qwen--Qwen3-0.6B");
    QPointer<BlueprintNewProjectDialog> dialog;   // closes and goes once the project is made
    QComboBox *model = nullptr;
    const bool ready = until([&] {
        for (auto *found : panel.findChildren<BlueprintNewProjectDialog *>()) if (found->isVisible()) dialog = found;
        model = dialog ? dialog->findChild<QComboBox *>("projectModel") : nullptr;
        return model && model->isVisible() && model->findData(reference) >= 0;
    }, 20000);
    if (!check(ready, "New project offers the model " + reference)) return failures;
    auto *name = dialog->findChild<QLineEdit *>("projectNameField");
    auto *where = dialog->findChild<QLineEdit *>("projectFolderField");
    auto *create = dialog->findChild<QPushButton *>("projectCreate");
    auto *refusal = dialog->findChild<QLabel *>("projectFormError");
    if (!check(name && where && create && refusal, "the New project fields are there")) return failures;
    const auto place = work.path() + "/projects/lease";   // never the person's own ~/Magnite
    name->setText("Lease");
    where->setText(place);
    emit where->textEdited(place);
    model->setCurrentIndex(model->findData(reference));
    dialog->addFiles({folder + "/scanned-notice.pdf", folder + "/lease.pdf"});
    create->click();
    until([&] { return !dialog || !dialog->isVisible() || refusal->isVisible(); }, 180000);
    if (!check(dialog && dialog->isVisible() && visibleText(*dialog, "It may be a scan") && !QFileInfo::exists(place),
               "a scanned PDF is refused with the reason, and no project is made")) return failures;
    capture(*dialog, "ask-live-scan-refused");
    if (auto *remove = visibleNamed<QPushButton>(*dialog, "Remove scanned-notice.pdf")) remove->click();
    pump();
    create->click();
    auto *input = panel.findChild<QPlainTextEdit *>("workflowInput");
    auto *start = panel.findChild<QPushButton *>("blueprintStartRun");
    if (!check(until([&] { return QFileInfo::exists(place) && input && start && input->isVisible(); }, 60000),
               "without the scan the project is made and opens where the question is typed")) {
        if (dialog) fprintf(stderr, "%s\n", qUtf8Printable(refusal->text()));
        return failures;
    }

    QString workflow;
    for (const auto &value : session.published())
        if (value.toObject()["name"] == "Ask my documents") workflow = value.toObject()["id"].toString();
    if (!check(!workflow.isEmpty(), "the project's workflow is in the library")) return failures;
    // Loading needs a free stretch of memory; on a small computer a refusal is normal, so it is tried again.
    const auto ask = [&](const QString &question) {
        QJsonObject run;
        for (int attempt = 0; attempt < 15; ++attempt) {
            if (attempt) pump(3000);
            QSet<QString> before;
            for (const auto &known : session.runs(workflow)) before << known.toObject()["id"].toString();
            input->setPlainText(question);
            if (!until([&] { return start->isEnabled(); }, 10000)) break;
            start->click();
            QString id, refused;
            until([&] {
                for (const auto &value : session.runs(workflow))
                    if (!before.contains(value.toObject()["id"].toString())) id = value.toObject()["id"].toString();
                for (const auto *label : panel.findChildren<QLabel *>("blueprintError"))
                    if (label->isVisible() && !label->text().isEmpty()) refused = label->text();
                return !id.isEmpty() || !refused.isEmpty();
            }, 20000);
            if (!id.isEmpty())
                until([&] {  // the result follows the status a moment later
                    const auto now = session.run(id);
                    return now["details"].toBool() && QStringList{"passed", "failed", "cancelled"}.contains(now["status"].toString())
                        && (now["status"] != "passed" || !now["result"].toObject().isEmpty());
                }, 120000);
            run = session.run(id);
            const auto told = refused + QString::fromUtf8(QJsonDocument(run).toJson(QJsonDocument::Compact));
            if (run["status"] == "passed" || !told.contains("is needed to load")) {
                if (run["status"] != "passed") fprintf(stderr, "[ask-documents] %s\n", qUtf8Printable(told.left(1500)));
                break;
            }
            fprintf(stderr, "[ask-documents] not enough free memory yet, trying again\n");
        }
        return run;
    };
    const auto answer = [](const QJsonObject &run) {
        return run["result"].toObject()["answer"].toString();
    };
    struct Asked { const char *question; const char *expected; };
    for (const auto &[question, expected] : {Asked{"When does the lease end?", "31 March 2028"}, Asked{"How much is the rent?", "1,450"}}) {
        const auto run = ask(question);
        const auto said = answer(run);
        check(said.contains(expected), QString("\"%1\" is answered: %2").arg(question, said));
        check(until([&panel, said] {
                  for (const auto *label : panel.findChildren<QLabel *>()) if (label->isVisible() && label->text() == said) return true;
                  return false;
              }, 5000), "the answer is shown on the Run tab as plain text");
    }
    capture(panel, "ask-live-answer");
    const auto other = ask("What is the budget for the office party?");
    const auto all = QString::fromUtf8(QJsonDocument(other).toJson(QJsonDocument::Compact));
    check(other["status"] == "passed" && !answer(other).isEmpty() && !answer(other).contains("900") && !all.contains("Blue Lantern"),
          "a question about the other PDF finds nothing from it: " + answer(other));

    // Opened again from the service, the search still names only the lease.
    QJsonObject reopened;
    session.getBlueprint(workflow, true, [&](const auto &graph, const auto &) { reopened = graph; });
    until([&] { return !reopened.isEmpty(); }, 10000);
    QJsonArray documents;
    for (const auto &node : reopened["nodes"].toArray())
        if (node.toObject()["operation"] == "search") documents = node.toObject()["documents"].toArray();
    check(documents.size() == 1 && documents.first() != party && BlueprintPreview::warnings(reopened).isEmpty(),
          "opened again, the search is still limited to the lease, with no warnings");
    fprintf(stderr, "[ask-documents] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
