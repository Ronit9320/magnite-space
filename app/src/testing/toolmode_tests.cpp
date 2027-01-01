#include "widgets/modelpicker.h"
#include "testing/toolmode_tests.h"
#include "testing/blueprint_test_support.h"

#include "backend_client.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintpreview.h"
#include "panels/chatbubble.h"
#include "panels/chatpanel.h"
#include "panels/workflowinputs.h"
#include "widgets/attachmenttray.h"

#include <QClipboard>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QComboBox>
#include <QDir>
#include <QMenu>
#include <QTimer>
#include <QApplication>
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
    // The messages of the last task started; the run reports them back as its request.
    QJsonArray messages{QJsonObject{{"role", "user"}, {"content", "list the files"}}};
    QList<QJsonArray> posted;  // every task's messages, in order

    // POST /attachments/extract: reads the file; .png is refused; "long*" returns 130,000 characters.
    QByteArray extract(const QByteArray &request) {
        const QString path = QJsonDocument::fromJson(request).object()["path"].toString();
        const QFileInfo info(path);
        if (info.suffix() == "png")
            return reply(422, json(QJsonObject{{"detail", QJsonObject{{"code", "image"},
                {"message", "Images aren't supported yet: the models here can only read text."}}}}));
        QFile file(path);
        (void)file.open(QIODevice::ReadOnly);   // a missing file reads as empty and fails the check
        const QString text = info.fileName().startsWith("long") ? QString(130000, 'x') : QString::fromUtf8(file.readAll());
        return reply(200, json(QJsonObject{{"name", info.fileName()}, {"path", info.absoluteFilePath()}, {"kind", "text"},
            {"bytes", double(info.size())}, {"chars", int(text.size())}, {"tokens", 50}, {"exact", true},
            {"context_limit", 32768}, {"text", text}}));
    }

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
                messages}}}}},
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
                    if (path == "/inference/tool-runs") {
                        messages = QJsonDocument::fromJson(bytes->mid(end + 4, length)).object()["messages"].toArray();
                        posted << messages;
                        answer = reply(202, json(summary("queued")));
                    }
                    else if (path == "/attachments/extract") answer = extract(bytes->mid(end + 4, length));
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
    ConversationRunPanel panel(&preview);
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
    ConversationRunPanel panel(&preview);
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
    ConversationRunPanel panel(&preview);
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
        ConversationRunPanel panel(&preview);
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
        auto *author = panel.findChild<QLabel *>("replyMeta");
        int replyEnds = -1;
        for (auto *bubble : panel.findChildren<ChatBubble *>())
            if (bubble->role() == ChatBubble::Assistant) replyEnds = bubble->mapTo(&panel, QPoint(0, bubble->height())).y();
        check(author && author->isVisible() && author->text() == "fixture" && replyEnds > 0 && author->mapTo(&panel, QPoint()).y() >= replyEnds,
              "the model is named below the reply");
        if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !ran && !folder.isEmpty())
            panel.grab().save(folder + "/no-actions.png");
    }
}

// Files attached to a task: "+", chips, warnings, the 128,000-character limit, and the transcript.
void filesCanBeAttachedToATask(const Check &check) {
    ToolService service;
    service.runStatus = "passed";
    service.answer = "Done.";
    service.silent = true;
    service.status = "completed";
    service.outcome = "completed";
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "fixture service listens"); return; }
    QTemporaryDir dir;
    auto write = [&dir](const QString &name, const QByteArray &data) {
        QFile file(dir.filePath(name));
        (void)file.open(QIODevice::WriteOnly);   // the checks that read it back fail if this did not open
        file.write(data);
        return dir.filePath(name);
    };
    const QString notes = write("notes.txt", "The codeword is MAGNOLIA-4417.");
    const QString image = write("cat.png", "\x89PNG");
    const QString longFile = write("long.txt", "x");
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    BlueprintPreview preview(client, nullptr);
    ConversationRunPanel panel(&preview);
    panel.resize(900, 700);
    panel.show();
    pump(300);
    auto *attach = panel.findChild<QPushButton *>("composerAttach");
    auto *tray = panel.findChild<AttachmentTray *>();
    auto *input = panel.findChild<QPlainTextEdit *>("toolTaskInput");
    auto *send = visibleButton(panel, "Send ↑");
    auto *error = panel.findChild<QLabel *>("blueprintError");
    check(attach && tray && input && send && error, "the Tool mode composer has an attach button");
    if (!(attach && tray && input && send && error)) return;
    check(attach->isVisible() && attach->mapTo(&panel, QPoint()).x() < send->mapTo(&panel, QPoint()).x() &&
          attach->mapTo(&panel, QPoint()).x() <= input->mapTo(&panel, QPoint()).x() + 8,
          "the + sits at the left of the Tool mode composer");
    pumpUntil([&] { return send->isEnabled() || input->toPlainText().isEmpty(); }, 3000);
    auto chips = [&panel] {
        int count = 0;
        for (auto *chip : panel.findChildren<QWidget *>("attachmentChip"))
            count += chip->isVisibleTo(&panel) && chip->parentWidget()->objectName() == "attachmentChips";
        return count;
    };
    tray->addPaths({notes});
    check(pumpUntil([&] { return chips() == 1 && !tray->busy(); }, 4000), "attaching shows a chip");
    check(pumpUntil([&] { return send->isEnabled(); }, 4000), "a task with only an attachment can be sent");
    if (auto *remove = panel.findChild<QPushButton *>("attachmentChipRemove")) remove->click();
    check(pumpUntil([&] { return chips() == 0; }, 2000), "× removes the chip");
    tray->addPaths({image});
    check(pumpUntil([&] { return error->isVisible() && error->text().contains("Images aren't supported yet"); }, 4000) &&
          chips() == 0, "an image warns in Tool mode and is not attached");
    tray->addPaths({longFile});
    pumpUntil([&] { return !tray->busy(); }, 4000);
    input->setPlainText("summarize it");
    pumpUntil([&] { return send->isEnabled(); }, 3000);
    send->click();
    check(pumpUntil([&] { return error->isVisible() && error->text().contains("128,000"); }, 3000) && service.posted.isEmpty(),
          "attachments count toward the 128,000-character task limit");
    tray->clear();

    tray->addPaths({notes});
    pumpUntil([&] { return !tray->busy(); }, 4000);
    input->setPlainText("What is the codeword?");
    pumpUntil([&] { return send->isEnabled(); }, 3000);
    send->click();
    check(pumpUntil([&] { return !service.posted.isEmpty(); }, 4000), "the task is sent");
    const QString content = service.posted.value(0).last().toObject()["content"].toString();
    check(content.startsWith("<attached_file name=\"notes.txt\"") && content.contains("MAGNOLIA-4417") &&
          content.endsWith("\n\nWhat is the codeword?"), "the task message carries the file, then the typed text");
    check(pumpUntil([&] { return chips() == 0 && input->toPlainText().isEmpty(); }, 3000), "sending clears the chips and the text");
    auto transcriptChips = [&panel] {
        int count = 0;
        for (auto *row : panel.findChildren<QWidget *>("messageAttachments"))
            count += row->isVisibleTo(&panel) ? int(row->findChildren<QWidget *>("attachmentChip").size()) : 0;
        return count;
    };
    auto transcriptShowsFileText = [&panel] {
        for (auto *bubble : panel.findChildren<ChatBubble *>())
            if (bubble->isVisibleTo(&panel) && (bubble->text().contains("MAGNOLIA") || bubble->text().contains("<attached_file")))
                return true;
        return false;
    };
    check(pumpUntil([&] { return transcriptChips() == 1 && visibleText(panel, "Done."); }, 6000) && !transcriptShowsFileText(),
          "the transcript shows a chip, not the file text");
    if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !folder.isEmpty())
        panel.grab().save(folder + "/task-with-file.png");

    input->setPlainText("Thanks, and now?");
    pumpUntil([&] { return send->isEnabled(); }, 3000);
    send->click();
    check(pumpUntil([&] { return service.posted.size() == 2; }, 4000), "a follow-up is sent");
    check(pumpUntil([&] { return transcriptChips() == 1 && visibleText(panel, "Thanks, and now?"); }, 6000) &&
          !transcriptShowsFileText(), "after a follow-up the first message still shows its chip");
}

// The Run tab in Blueprints: "+" fills the chosen workflow's file or folder Input with a path. Rewritten
// (projects, Phase 3): the inputs form moved there from Chat's Blueprint mode.
void filesFillAWorkflowInput(const Check &check) {
    BlueprintPreview preview(nullptr, false);
    auto input = [&preview](const QString &id, const QString &name, const QString &type) {
        auto node = preview.makeNode("input", id, 0, 0);
        node["name"] = name;
        node["input_type"] = type;
        return node;
    };
    const QJsonObject both{{"id", "files-flow"}, {"name", "File flow"}, {"revision", 1},
        {"nodes", QJsonArray{input("report", "Report", "file"), input("inbox", "Inbox", "folder")}}, {"edges", QJsonArray{}}};
    const QJsonObject fileOnly{{"id", "file-flow"}, {"name", "Single file"}, {"revision", 1},
        {"nodes", QJsonArray{input("report", "Report", "file")}}, {"edges", QJsonArray{}}};
    const QJsonObject textOnly{{"id", "text-flow"}, {"name", "Text only"}, {"revision", 1},
        {"nodes", QJsonArray{input("message", "Message", "json")}}, {"edges", QJsonArray{}}};
    preview.saveBlueprint(textOnly);
    preview.saveBlueprint(fileOnly);
    preview.saveBlueprint(both);
    QTemporaryDir dir;
    QFile report(dir.filePath("report.txt"));
    (void)report.open(QIODevice::WriteOnly);   // best-effort report; the checks themselves decide pass/fail
    report.write("q3");
    report.close();
    QDir(dir.path()).mkdir("inbox");
    const QString reportPath = QFileInfo(dir.filePath("report.txt")).absoluteFilePath();
    const QString inboxPath = QFileInfo(dir.filePath("inbox")).absoluteFilePath();

    BlueprintPanel panel(&preview);
    panel.resize(1060, 720);
    panel.show();
    openHome(panel, preview);
    panel.showRunTab();
    pump(200);
    check(panel.showingRunTab(), "the Run tab opens without a workflow");
    auto *picker = visibleNamed<QComboBox>(panel, "Workflow");
    auto *form = panel.findChild<WorkflowInputsForm *>();
    auto *attach = panel.findChild<QPushButton *>("composerAttach");
    auto *tray = panel.findChild<AttachmentTray *>();
    auto *text = panel.findChild<QPlainTextEdit *>("workflowInput");
    auto *run = visibleButton(panel, "Start run");
    auto *error = form ? form->findChild<QLabel *>("blueprintError") : nullptr;
    check(picker && form && attach && tray && text && run && error, "the Run tab has a workflow picker and an attach button");
    if (!(picker && form && attach && tray && text && run && error)) return;
    check(!run->isEnabled() && !form->isVisible(), "it runs nothing until a workflow is chosen");
    auto choose = [&](const QString &id) {
        picker->setCurrentIndex(picker->findData(id));
        pump(100);
    };
    auto chips = [&panel] {
        QStringList names;
        for (auto *chip : panel.findChildren<QWidget *>("attachmentChip"))
            if (chip->isVisibleTo(&panel) && chip->parentWidget()->objectName() == "attachmentChips")
                if (auto *label = chip->findChild<QLabel *>("attachmentChipName")) names << label->accessibleName();
        return names;
    };

    choose("text-flow");
    check(panel.showingRunTab() && !attach->isEnabled() && attach->toolTip() == "This workflow doesn't take files.",
          "a workflow without a file Input turns + off and says why");
    choose("file-flow");
    check(attach->isEnabled() && text->isVisible(), "a workflow with a file Input turns + on and still lets you type a path");
    tray->addPaths({reportPath});
    pump(100);
    check(chips() == QStringList{"Report: report.txt"}, "attaching fills the file Input and names it on the chip");
    check(!text->isVisible() && run->isEnabled(), "with its only Input filled, the text box hides and Start run is on");
    // From the chip's bottom edge to the attach button: nothing is left where the text box was.
    const auto gap = [&] {
        const auto *chips = form->findChild<QWidget *>("attachmentChips");
        const auto *chip = chips ? chips->findChild<QWidget *>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
        return chip ? attach->mapTo(form, QPoint()).y() - chip->mapTo(form, QPoint(0, chip->height())).y() : 999;
    };
    check(pumpUntil([&] { return gap() <= 24; }, 1500),
          qPrintable(QString("the form closes up around the attached path (%1 px between them)").arg(gap())));
    if (const auto folder = qEnvironmentVariable("MAGNITE_TOOLMODE_CAPTURE"); !folder.isEmpty())
        panel.grab().save(folder + "/run-tab-file.png");
    tray->addPaths({inboxPath});
    pump(100);
    check(error->isVisible() && error->text() == "This workflow doesn't take folders." && chips().size() == 1,
          "a folder dropped on a file-only workflow warns");
    if (auto *remove = panel.findChild<QPushButton *>("attachmentChipRemove")) remove->click();
    pump(100);
    check(chips().isEmpty() && text->isVisible() && !run->isEnabled(), "× clears the Input and brings the text box back");

    choose("files-flow");
    check(attach->isEnabled(), "a workflow with file and folder Inputs turns + on");
    QStringList offered;
    QTimer::singleShot(150, &panel, [&offered] {
        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            for (auto *action : menu->actions()) offered << action->text();
            menu->close();
        }
    });
    attach->click();
    pump(300);
    check(offered == QStringList{"Report (file)", "Inbox (folder)"}, "with several path Inputs, + asks which one to fill");
    tray->addPaths({inboxPath, reportPath});
    pump(100);
    check(chips() == QStringList{"Inbox: inbox", "Report: report.txt"}, "a dropped folder and file each fill the matching Input");
    check(!text->isVisible() && run->isEnabled(), "with every Input filled by a chip, Start run needs no typing");
    check(form->values() == QJsonObject{{"report", reportPath}, {"inbox", inboxPath}}, "the form's values are the two paths");

    // How chips and typed text become the run's inputs.
    Attachment file;
    file.name = "Report: report.txt"; file.path = reportPath; file.kind = "file"; file.input = "report";
    QString problem;
    const QJsonObject contracts{{"report", QJsonObject{{"type", "string"}}}, {"note", QJsonObject{{"type", "string"}}}};
    const auto merged = WorkflowInputsForm::merge(contracts, {file}, "hello", &problem);
    check(problem.isEmpty() && merged == QJsonObject{{"report", reportPath}, {"note", "hello"}},
          "a chip fills its Input and the typed text fills the remaining one");
    const auto typedOnly = WorkflowInputsForm::merge(QJsonObject{{"report", QJsonObject{{"type", "string"}}}}, {},
                                                     reportPath, &problem);
    check(problem.isEmpty() && typedOnly == QJsonObject{{"report", reportPath}}, "without a chip, a typed path still works");

    choose("text-flow");
    check(chips().isEmpty(), "choosing another workflow drops chips that belonged to the previous one");

    choose("file-flow");
    text->setPlainText(QString(WorkflowInputsForm::kTextLimit + 1, 'x'));
    pump(100);
    check(!run->isEnabled() && !form->isComplete() && form->values().isEmpty() && error->isVisible()
              && error->text().contains("128,000 characters"),
          "text past 128,000 characters is refused with a message");
    text->setPlainText("notes.txt");
    pump(100);
    check(run->isEnabled() && form->isComplete() && !error->isVisible() && form->values() == QJsonObject{{"report", "notes.txt"}},
          "shorter text clears the message and can run");
}

// Chat and Tool mode switch from a row under the composer of whichever mode is shown. Rewritten (Phase 4):
// the Blueprint mode moved to the Blueprints workspace, so Chat shows two modes, never a Blueprint button.
void modeButtonsSitUnderTheComposer(const Check &check) {
    BackendClient client;
    BlueprintPreview preview(client, nullptr);
    ChatPanel chat;
    auto *tool = new ConversationRunPanel(&preview);
    chat.setRunPanels(tool);
    chat.resize(1100, 760);
    chat.show();
    pump(200);
    const struct { const char *button; const char *composer; const char *what; } modes[] = {
        {"Tool mode", "toolTaskComposer", "Tool mode's buttons sit right under its composer"},
        {"Chat", "chatComposer", "Chat's buttons sit in its composer's bottom row"},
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
            if (QString(mode.composer) == "chatComposer") {
                // C2: Chat's switch sits inside its composer's bottom row.
                below = composer->isAncestorOf(chatButton) && box.contains(pill);
            } else {
                // Below the composer (the context bar may sit between), within its width, and close to it.
                below = pill.top() >= box.bottom() && pill.top() - box.bottom() < 60 &&
                        pill.left() >= box.left() - 1 && pill.right() <= box.right() + 1;
            }
        }
        QStringList shown;
        for (auto *button : chat.findChildren<QPushButton *>("conversationMode")) if (button->isVisible()) shown << button->text();
        check(below && shown == QStringList{"Chat", "Tool mode"}, (QString(mode.what) + ": " + shown.join(", ")).toUtf8().constData());
        // The model picker follows the composer too: in it, left of Send.
        auto *picker = chat.findChild<ModelPicker *>("conversationModelPicker");
        bool placed = false;
        if (picker && composer) {
            QPushButton *send = nullptr;
            for (auto *button : composer->findChildren<QPushButton *>())
                if (button->isVisible() && (button->text().startsWith("Send") || button->accessibleName() == "Send")) send = button;
            placed = picker->isVisible() && composer->isAncestorOf(picker) && send
                     && picker->mapTo(&chat, QPoint()).x() < send->mapTo(&chat, QPoint()).x();
        }
        check(placed, (QString(mode.button) + ": the model picker sits in the composer, left of Send").toUtf8().constData());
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
    if (only.isEmpty() || only == "attach") filesCanBeAttachedToATask(check);
    if (only.isEmpty() || only == "workflowfiles") filesFillAWorkflowInput(check);
    fprintf(stderr, "[toolmode] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
