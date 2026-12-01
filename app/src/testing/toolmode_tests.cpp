#include "testing/toolmode_tests.h"
#include "testing/blueprint_test_support.h"

#include "backend_client.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintpreview.h"
#include "panels/chatbubble.h"
#include "panels/chatpanel.h"

#include <QClipboard>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <cstdio>

using namespace BlueprintTest;

namespace {

using Check = std::function<void(bool, const char *)>;

// A local service with one Tool mode task that is waiting for an approval.
struct ToolService : QTcpServer {
    bool outage = false;     // Run and approval lookups fail.
    QJsonObject action{{"action", "command"}, {"executable", "/bin/ls"}, {"arguments", QJsonArray{}},
                       {"working_directory", "/tmp"}};
    QString kind = "command";
    QString status = "pending", outcome;
    bool appended = false;    // The user chose to add instead of replacing.
    QByteArray decision;      // The body of the last decision sent.
    QString runStatus = "running";
    QString answer;           // The model's finished reply.
    bool silent = false;      // The task proposed nothing.

    static QByteArray reply(int status, const QByteArray &body, const char *type = "application/json") {
        return "HTTP/1.1 " + QByteArray::number(status) + " Fixture\r\nContent-Type: " + type +
               "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
    static QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
    static QByteArray json(const QJsonArray &array) { return QJsonDocument(array).toJson(QJsonDocument::Compact); }

    QJsonObject summary(const QString &status) const {
        return {{"id", "task"}, {"blueprint_id", "chat"}, {"revision", 1}, {"name", "Tool chat"}, {"status", status},
                {"surface", "chat"}, {"mode", "local"}, {"tool_chat", true},
                {"created_at", "2026-11-27T10:00:00+00:00"}};
    }
    QJsonObject run() const {
        auto record = summary(runStatus);
        const QJsonObject node{{"id", "assistant"}, {"kind", "tool"}, {"operation", "agent"},
            {"inputs", QJsonObject{{"value", QJsonObject{{"type", "array"}}}}},
            {"outputs", QJsonObject{{"receipt", QJsonObject{{"type", "object"}}}}}};
        record["snapshot"] = QJsonObject{
            {"blueprint", QJsonObject{{"name", "Tool chat"}, {"nodes", QJsonArray{node}}}},
            {"request", QJsonObject{{"inputs", QJsonObject{{"messages",
                QJsonArray{QJsonObject{{"role", "user"}, {"content", "list the files"}}}}}}}},
            {"tool_model", QJsonObject{{"engine", "torch"}, {"model", "fixture"}}}};
        record["steps"] = QJsonArray{QJsonObject{{"node_id", "assistant"}, {"status", "running"}}};
        record["results"] = answer.isEmpty() ? QJsonObject{}
                                             : QJsonObject{{"reply", QJsonObject{{"text", answer}}}};
        return record;
    }
    QJsonArray approvals() const {
        const auto soon = QDateTime::currentDateTimeUtc().addSecs(80).toString(Qt::ISODateWithMs);
        QJsonObject item{{"id", "approval"}, {"run_id", "task"}, {"node_id", "assistant"}, {"kind", kind},
            {"fingerprint", QString(64, 'a')}, {"status", status}, {"outcome", outcome}, {"created_at", soon},
            {"expires_at", soon}, {"action", action}};
        if (appended) item["appended"] = true;
        return silent ? QJsonArray{} : QJsonArray{item};
    }

    ToolService() {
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
                    const auto path = QString::fromUtf8(bytes->split(' ').value(1)).section('?', 0, 0);
                    if (path == "/blueprints/runs/task/events") {
                        // An open stream with no further events, as while a run waits for approval.
                        socket->write("HTTP/1.1 200 Fixture\r\nContent-Type: text/event-stream\r\n\r\n: keep-alive\n\n");
                        return;
                    }
                    if (path.endsWith("/decision")) decision = bytes->mid(end + 4, length);
                    QByteArray answer = reply(200, "[]");
                    if (path == "/inference/tool-runs") answer = reply(202, json(summary("queued")));
                    else if (path == "/inference/tool-runs/capabilities")
                        answer = reply(200, json(QJsonObject{{"available", true}, {"label", "fixture"}, {"model", "fixture"}}));
                    else if (path.startsWith("/blueprints/runs/task") && outage)
                        answer = reply(500, json(QJsonObject{{"detail", "Injected failure"}}));
                    else if (path == "/blueprints/runs/task") answer = reply(200, json(run()));
                    else if (path == "/blueprints/runs/task/approvals") answer = reply(200, json(approvals()));
                    socket->write(answer);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

bool pumpUntil(const std::function<bool()> &done, int milliseconds) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > milliseconds) return false;
        pump(40);
    }
    return true;
}

QJsonArray task() { return {QJsonObject{{"role", "user"}, {"content", "list the files"}}}; }

// Loading fails while the approval is created. No later event arrives for a waiting run,
// so the app has to ask again by itself.
void cardAppearsAfterAnOutage(const Check &check) {
    ToolService service;
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview preview(client, nullptr);
    pump(200);
    service.outage = true;
    preview.runToolTask(task(), [](const QJsonObject &, const QString &) {});
    pump(800);
    check(preview.run("task")["decisions"].toArray().isEmpty(), "no card while the service is failing");
    service.outage = false;
    const bool shown = pumpUntil([&] {
        return preview.run("task")["decisions"].toArray().first().toObject()["status"] == "waiting";
    }, 8000);
    check(shown, "the approval card appears once the service answers again");
    check(!preview.run("task").contains("actionError"), "the earlier error is cleared");
}

// The transcript is rebuilt whenever a Tool mode run changes, which deletes every bubble,
// including one whose context menu is open.
void bubbleMenuSurvivesRebuild(const Check &check) {
    QWidget host;
    host.resize(500, 300);
    QPointer<ChatBubble> bubble = new ChatBubble(ChatBubble::User, "keep me", &host);
    host.show();
    pump();
    auto *text = bubble->findChild<QLabel *>("chatBubbleText");
    check(text != nullptr, "the bubble has a text label");
    if (!text) return;
    QTimer::singleShot(100, &host, [bubble] { if (bubble) bubble->deleteLater(); });
    QTimer::singleShot(300, &host, [] {
        if (auto *menu = QApplication::activePopupWidget()) menu->close();
    });
    emit text->customContextMenuRequested(QPoint(2, 2));
    pump(500);
    check(!bubble, "a bubble can be replaced while its copy menu is open");

    // Offscreen has its own clipboard; on a real screen this would overwrite the user's.
    if (QGuiApplication::platformName() != "offscreen") return;
    ChatBubble kept(ChatBubble::User, "copy this", &host);
    kept.show();
    pump();
    auto *label = kept.findChild<QLabel *>("chatBubbleText");
    emit label->customContextMenuRequested(QPoint(2, 2));
    pump();
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    QApplication::clipboard()->clear();
    if (menu && !menu->actions().isEmpty()) menu->actions().first()->trigger();
    check(QApplication::clipboard()->text() == "copy this", "Copy message copies the bubble's text");
    if (menu) menu->close();
}

// The card for one write approval, as the Tool mode tab draws it.
void withWriteCard(ToolService &service, const std::function<void(QWidget &)> &inspect, const Check &check,
                   const QString &ready = "Approve once") {
    service.kind = "write";
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview preview(client, nullptr);
    ConversationRunPanel panel(&preview, ConversationRunPanel::Mode::Tool);
    panel.resize(900, 700);
    panel.show();
    pump(200);
    preview.runToolTask(task(), [](const QJsonObject &, const QString &) {});
    check(pumpUntil([&] { return visibleButton(panel, ready) != nullptr || visibleText(panel, ready); }, 8000),
          "a write card is shown");
    // MAGNITE_TOOLMODE_CAPTURE=<dir> saves each card for review.
    if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !folder.isEmpty()) {
        static int index = 0;
        pump(200);
        panel.grab().save(folder + QString("/write-card-%1.png").arg(++index));
    }
    inspect(panel);
}

void showWriteCard(const QJsonObject &action, const std::function<void(QWidget &)> &inspect, const Check &check) {
    ToolService service;
    service.action = action;
    withWriteCard(service, inspect, check);
}

QString boxText(QWidget &panel, const QString &name) {
    auto *box = visibleNamed<QPlainTextEdit>(panel, name);
    return box ? box->toPlainText() : QString("<no box>");
}

void writeCardsSayWhatWillBeLost(const Check &check) {
    const QJsonObject replace{{"action", "write"}, {"target", "/tmp/todo.txt"}, {"content", "buy eggs"},
        {"bytes", 8}, {"preview", "buy eggs"}, {"overwrite", true},
        {"replaces", QJsonObject{{"bytes", 28}, {"modified", "2026-11-30T00:00:00+00:00"}}}, {"existing_bytes", 28}, {"removed_lines", 2}, {"total_lines", 2},
        {"removed", "1. ship the app\n2. buy milk"}};
    showWriteCard(replace, [&check](QWidget &panel) {
        check(visibleText(panel, "Replace file"), "a replacement is titled Replace file");
        check(visibleText(panel, "2 of the file's 2 lines will be removed"), "it counts the lines that will be lost");
        check(boxText(panel, "Lines that will be removed").contains("1. ship the app"), "it shows the lost lines");
    }, check);

    auto erase = replace;
    erase["content"] = "";
    showWriteCard(erase, [&check](QWidget &panel) {
        check(visibleText(panel, "This erases everything in the file"), "an empty replacement says it erases the file");
    }, check);

    auto keeps = replace;
    keeps["removed_lines"] = 0;
    keeps["removed"] = "";
    showWriteCard(keeps, [&check](QWidget &panel) {
        check(visibleText(panel, "Every existing line is kept"), "a replacement that keeps every line says so");
        check(boxText(panel, "Lines that will be removed") == "<no box>", "and shows no removed lines");
    }, check);

    const QJsonObject append{{"action", "write"}, {"target", "/tmp/todo.txt"}, {"content", "buy eggs"},
        {"bytes", 8}, {"preview", "buy eggs"}, {"overwrite", false}, {"append", true}, {"existing_bytes", 28},
        {"newline_first", true}};
    showWriteCard(append, [&check](QWidget &panel) {
        check(visibleText(panel, "Add to file"), "an append is titled Add to file");
        check(visibleText(panel, "Nothing in it is removed"), "it says nothing is removed");
        check(visibleText(panel, "A line break is added first"), "it mentions the added line break");
        check(boxText(panel, "Added text") == "buy eggs", "it shows only the added text");
    }, check);

    const QJsonObject unknown{{"action", "write"}, {"target", "/tmp/big.bin"}, {"content", "new"},
        {"bytes", 3}, {"preview", "new"}, {"overwrite", true},
        {"replaces", QJsonObject{{"bytes", 900000}, {"modified", "2026-11-30T00:00:00+00:00"}}},
        {"existing_bytes", 900000}};
    showWriteCard(unknown, [&check](QWidget &panel) {
        check(visibleText(panel, "Magnite did not compare the old and new contents"),
              "a replacement that could not be compared says so");
    }, check);
}

// A small model often calls "replace" when asked to add a line. The person can correct that on the card.
void aReplacementCanBeAddedInstead(const Check &check) {
    const QJsonObject replace{{"action", "write"}, {"target", "/tmp/todo.txt"}, {"content", "buy eggs"},
        {"bytes", 8}, {"preview", "buy eggs"}, {"overwrite", true},
        {"replaces", QJsonObject{{"bytes", 28}, {"modified", "2026-11-30T00:00:00+00:00"}}}, {"existing_bytes", 28}, {"removed_lines", 2}, {"total_lines", 2},
        {"removed", "1. ship the app\n2. buy milk"}, {"can_append", true}};
    ToolService service;
    service.action = replace;
    withWriteCard(service, [&](QWidget &panel) {
        auto *add = visibleButton(panel, "Add to end instead");
        check(add != nullptr, "a replacement that loses every line offers to add instead");
        check(visibleText(panel, "keeps the file and adds"), "the card says what that does");
        if (!add) return;
        service.status = "completed";
        service.appended = true;
        service.action = {};
        add->click();
        check(pumpUntil([&] { return !service.decision.isEmpty(); }, 4000), "the choice is sent");
        check(QJsonDocument::fromJson(service.decision).object()["decision"] == "append_instead",
              "it is sent as an addition");
        check(pumpUntil([&] { return visibleText(panel, "Add to file"); }, 8000),
              "the finished card is titled Add to file");
        if (auto *details = visibleButton(panel, "Show action details")) details->click();
        pump(200);
        check(visibleText(panel, "Nothing in it is removed") && !visibleText(panel, "will be removed"),
              "and no longer says lines will be removed");
    }, check);

    auto plain = replace;
    plain.remove("can_append");
    showWriteCard(plain, [&check](QWidget &panel) {
        check(!visibleButton(panel, "Add to end instead"), "a card that cannot be added to has no such button");
    }, check);

    // Opened again later, the card has only what was stored.
    ToolService history;
    history.status = "completed";
    history.appended = true;
    history.action = {};
    withWriteCard(history, [&check](QWidget &panel) {
        check(visibleText(panel, "Add to file"), "an addition is still titled Add to file later");
    }, check, "Add to file");
}

// The disk filled while an approved action ran, so its result was never recorded.
void anUnrecordedActionIsNotCalledCancelled(const Check &check) {
    ToolService service;
    service.status = "interrupted";
    service.outcome = "result_not_saved";
    service.action = {};
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview preview(client, nullptr);
    ConversationRunPanel panel(&preview, ConversationRunPanel::Mode::Tool);
    panel.resize(900, 700);
    panel.show();
    pump(200);
    preview.runToolTask(task(), [](const QJsonObject &, const QString &) {});
    check(pumpUntil([&] { return visibleText(panel, "It may have run"); }, 8000),
          "an action whose result was not saved says it may have run");
}

// While the disk is full the task is reported as failed before its actions are settled. No event says
// when they are, so the app has to look again.
void anUnsettledCardIsCheckedAgain(const Check &check) {
    ToolService service;
    service.runStatus = "failed";
    service.status = "executing";
    service.action = {};
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview preview(client, nullptr);
    ConversationRunPanel panel(&preview, ConversationRunPanel::Mode::Tool);
    panel.resize(900, 700);
    panel.show();
    pump(200);
    preview.runToolTask(task(), [](const QJsonObject &, const QString &) {});
    check(pumpUntil([&] { return visibleText(panel, "Executing"); }, 8000), "the action shows as executing");
    service.status = "interrupted";
    service.outcome = "result_not_saved";
    check(pumpUntil([&] { return visibleText(panel, "It may have run"); }, 8000),
          "the card catches up once the result is saved");
}

// A small model says it did things it never did. When nothing ran, that has to be hard to miss.
void aReplyWithoutActionsIsFlagged(const Check &check) {
    for (const bool ran : {false, true}) {
        ToolService service;
        service.runStatus = "passed";
        service.answer = "The folder has been created.";
        service.silent = !ran;
        service.status = "completed";
        service.outcome = "completed";
        service.action = {};
        if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
        BackendClient client;
        client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
        BlueprintPreview preview(client, nullptr);
        ConversationRunPanel panel(&preview, ConversationRunPanel::Mode::Tool);
        panel.resize(900, 700);
        panel.show();
        pump(200);
        preview.runToolTask(task(), [](const QJsonObject &, const QString &) {});
        check(pumpUntil([&] { return visibleText(panel, "has been created"); }, 8000), "the reply is shown");
        pump(300);
        bool warned = false;
        for (auto *label : panel.findChildren<QLabel *>())
            warned |= label->isVisible() && label->objectName() == "blueprintWarning" &&
                      label->text().startsWith("No actions ran");
        check(warned != ran, ran ? "a reply after an action carries no warning"
                                 : "a reply without any action carries a warning");
        if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !ran && !folder.isEmpty())
            panel.grab().save(folder + "/no-actions.png");
    }
}

// Chat, Tool mode and Blueprint switch from a row under the composer of whichever mode is shown.
void modeButtonsSitUnderTheComposer(const Check &check) {
    BackendClient client;
    BlueprintPreview preview(client, nullptr);
    ChatPanel chat;
    auto *tool = new ConversationRunPanel(&preview, ConversationRunPanel::Mode::Tool);
    auto *blueprint = new ConversationRunPanel(&preview, ConversationRunPanel::Mode::Blueprint);
    chat.setRunPanels(tool, blueprint);
    chat.resize(1100, 760);
    chat.show();
    pump(200);
    const struct { const char *button; const char *composer; const char *what; } modes[] = {
        {"Tool mode", "toolTaskComposer", "Tool mode's buttons sit right under its composer"},
        {"Blueprint", "workflowComposer", "Blueprint's buttons sit right under its composer"},
        {"Chat", "chatComposer", "Chat's buttons sit right under its composer"},
    };
    for (const auto &mode : modes) {
        if (auto *button = visibleButton(chat, mode.button)) button->click();
        pump(150);
        QWidget *composer = nullptr;
        for (auto *frame : chat.findChildren<QWidget *>(mode.composer))
            if (frame->isVisible()) composer = frame;
        QPushButton *chatButton = visibleButton(chat, "Chat");
        bool below = false;
        if (composer && chatButton) {
            const QRect box(composer->mapTo(&chat, QPoint()), composer->size());
            const QRect pill(chatButton->mapTo(&chat, QPoint()), chatButton->size());
            // Below the composer (the context bar may sit between), within its width, and close to it.
            below = pill.top() >= box.bottom() && pill.top() - box.bottom() < 60 &&
                    pill.left() >= box.left() - 1 && pill.right() <= box.right() + 1;
        }
        int rows = 0;
        for (const char *name : {"Chat", "Tool mode", "Blueprint"}) rows += visibleButton(chat, name) != nullptr;
        check(below && rows == 3, mode.what);
        if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !folder.isEmpty())
            chat.grab().save(folder + "/modes-" + QString(mode.composer) + ".png");
    }
}

} // namespace

int runToolModeChecks(const QString &only) {
    int failures = 0;
    const Check check = [&failures](bool condition, const char *message) {
        failures += !condition;
        fprintf(stderr, "[toolmode] %s %s\n", condition ? "ok:" : "FAIL:", message);
        fflush(stderr);
    };
    if (only.isEmpty() || only == "menu") bubbleMenuSurvivesRebuild(check);
    if (only.isEmpty() || only == "card") cardAppearsAfterAnOutage(check);
    if (only.isEmpty() || only == "warning") writeCardsSayWhatWillBeLost(check);
    if (only.isEmpty() || only == "instead") aReplacementCanBeAddedInstead(check);
    if (only.isEmpty() || only == "unrecorded") anUnrecordedActionIsNotCalledCancelled(check);
    if (only.isEmpty() || only == "unsettled") anUnsettledCardIsCheckedAgain(check);
    if (only.isEmpty() || only == "silent") aReplyWithoutActionsIsFlagged(check);
    if (only.isEmpty() || only == "modes") modeButtonsSitUnderTheComposer(check);
    fprintf(stderr, "[toolmode] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
