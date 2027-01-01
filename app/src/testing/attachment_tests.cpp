#include "testing/attachment_tests.h"

#include "attachments.h"
#include "testing/dragevent.h"
#include "backend_client.h"
#include "panels/chatbubble.h"
#include "panels/chatpanel.h"
#include "panels/chatstore.h"
#include "panels/chattree.h"
#include "panels/messagerow.h"
#include "widgets/attachmenttray.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>

#include <cstdio>
#include <memory>

namespace {

void pump(int ms = 60) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10);
}

bool waitUntil(const std::function<bool()> &done, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) QApplication::processEvents(QEventLoop::AllEvents, 10);
    return done();
}

// A local service with just what the Chat composer needs.
struct AttachService : QTcpServer {
    QStringList usageBodies, chatBodies, extractPaths;
    int limit = 2048;
    bool loaded = true;

    static QByteArray json(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

    QByteArray extract(const QByteArray &request, int *status) {
        const QJsonObject body = QJsonDocument::fromJson(request).object();
        const QString path = body.value("path").toString();
        extractPaths << path;
        const QFileInfo info(path);
        const QString name = info.fileName();
        if (name.endsWith(".png")) {
            *status = 422;
            return json({{"detail", QJsonObject{{"code", "image"},
                {"message", "Images aren't supported yet: the models here can only read text."}}}});
        }
        if (name.startsWith("huge")) {
            *status = 422;
            return json({{"detail", QJsonObject{{"code", "too_long_for_model"},
                {"message", name + " is about 41,000 tokens; the loaded model holds 2,048 (with 256 kept for the reply)."}}}});
        }
        QFile file(path);
        (void)file.open(QIODevice::ReadOnly);   // a missing file reads as empty and fails the check
        const QString text = QString::fromUtf8(file.readAll());
        const int tokens = name.startsWith("big") ? 1200 : int(text.size()) / 4 + 10;
        return json({{"name", name}, {"path", info.absoluteFilePath()}, {"kind", name.endsWith(".md") ? "md" : "text"},
                     {"bytes", double(info.size())}, {"chars", int(text.size())}, {"tokens", tokens}, {"exact", true},
                     {"context_limit", limit}, {"text", text}});
    }

    AttachService() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = nextPendingConnection()) {
                auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes] {
                    bytes->append(socket->readAll());
                    const int headerEnd = int(bytes->indexOf("\r\n\r\n"));
                    if (headerEnd < 0 || socket->property("answered").toBool()) return;
                    int length = 0;
                    for (const auto &line : bytes->left(headerEnd).split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                    if (bytes->size() < headerEnd + 4 + length) return;
                    socket->setProperty("answered", true);
                    const QString path = QString::fromUtf8(bytes->split(' ').value(1)).section('?', 0, 0);
                    const QByteArray request = bytes->mid(headerEnd + 4);
                    QByteArray body = "{}", type = "application/json";
                    int status = 200;
                    if (path == "/inference/status") {
                        body = loaded ? R"({"engine":{"name":"torch","description":"Local · torch"},"loaded_model":"studio/sample-model","active_adapter_id":"a1","active_adapter":"my-tone"})"
                                      : R"({"engine":null,"loaded_model":null})";
                    } else if (path == "/inference/unload") {
                        loaded = false;
                        body = R"({"status":"unloaded"})";
                    } else if (path == "/inference/context-usage") {
                        usageBodies << QString::fromUtf8(request);
                        body = json({{"used", 100}, {"reserved", 256}, {"limit", limit}, {"fill", 356.0 / limit}, {"exact", true}});
                    } else if (path == "/inference/chat") {
                        chatBodies << QString::fromUtf8(request);
                        type = "text/event-stream";
                        body = "data: {\"delta\":\"The codeword is ok.\"}\n\ndata: {\"done\":true}\n\n";
                    } else if (path == "/attachments/extract") {
                        body = extract(request, &status);
                    } else if (path == "/models") {
                        body = "[]";
                    }
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " Fixture\r\nContent-Type: " + type +
                                  "\r\nContent-Length: " + QByteArray::number(body.size()) +
                                  "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &data) {
    const QString path = dir.filePath(name);
    QFile file(path);
    (void)file.open(QIODevice::WriteOnly);   // the checks that read it back fail if this did not open
    file.write(data);
    return path;
}

QList<QWidget *> visibleChips(QWidget *root) {
    QList<QWidget *> out;
    for (auto *chip : root->findChildren<QWidget *>("attachmentChip"))
        if (chip->isVisibleTo(root) && !chip->parentWidget()->objectName().startsWith("message")) out << chip;
    return out;
}

QString chipName(QWidget *chip) {
    auto *label = chip->findChild<QLabel *>("attachmentChipName");
    return label ? label->accessibleName() : QString();
}

void drop(QWidget *target, const QStringList &paths) {
    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const auto &path : paths) urls << QUrl::fromLocalFile(path);
    mime->setUrls(urls);
    const QPointF at(target->width() / 2.0, target->height() / 2.0);
    const auto enter = dragEnterEvent(at, Qt::CopyAction, mime);
    QApplication::sendEvent(target, enter.get());
    QDropEvent dropEvent(at, Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &dropEvent);
    delete mime;
}

// MAGNITE_ATTACH_CAPTURE=<dir> saves screenshots for review.
void capture(QWidget *widget, const QString &name) {
    const QString folder = qEnvironmentVariable("MAGNITE_ATTACH_CAPTURE");
    if (folder.isEmpty()) return;
    QDir().mkpath(folder);
    pump(120);
    widget->grab().save(QDir(folder).filePath(name + ".png"));
}

}  // namespace

int runAttachmentChecks() {
    int failures = 0;
    auto check = [&failures](bool pass, const QString &message) {
        if (!pass) ++failures;
        std::printf("[attachments] %s: %s\n", pass ? "PASS" : "FAIL", qPrintable(message));
    };

    AttachService service;
    if (!service.listen(QHostAddress::LocalHost, 0)) { check(false, "attachment fixture listens"); return 1; }
    QTemporaryDir files, chats;
    const QString notes = writeFile(files, "notes.txt", "The codeword is MAGNOLIA-4417.\n");
    const QString readme = writeFile(files, "readme.md", "# Readme\nhello\n");
    const QString image = writeFile(files, "cat.png", "\x89PNG");
    const QString huge = writeFile(files, "huge.txt", "x");
    const QString bigA = writeFile(files, "big-a.txt", "a");
    const QString bigB = writeFile(files, "big-b.txt", "b");

    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(service.serverPort()));
    ChatStore store(chats.path() + "/chats");
    QSettings().remove("chat/autoCompactPercent");
    auto chat = std::make_unique<ChatPanel>();
    chat->resize(1104, 700);
    chat->setBackendClient(&client);
    chat->setChatStore(&store);
    chat->show();
    chat->refreshEngineStatus();
    pump(300);

    auto *attach = chat->findChild<QPushButton *>("composerAttach");
    auto *knowledge = chat->findChild<QPushButton *>("composerKnowledgeToggle");
    auto *input = chat->findChild<QPlainTextEdit *>("chatInput");
    auto *send = chat->findChild<QPushButton *>("primaryBtn");
    auto *status = chat->findChild<QLabel *>("statusLabel");
    auto *tray = chat->findChild<AttachmentTray *>();
    check(attach && knowledge && input && send && status && tray, "Chat composer has the attach button and tray");
    if (!(attach && knowledge && input && send && status && tray)) return failures;

    check(attach->isVisible() && attach->mapTo(chat.get(), QPoint()).x() < knowledge->mapTo(chat.get(), QPoint()).x(),
          "Chat composer: + sits at the left, before the Knowledge icon");
    check(attach->property("conversationIcon").toBool() && attach->property("themeIconTone").isNull(),
          "the + is a neutral conversation icon (no accent tone)");
    auto *chips = chat->findChild<QWidget *>("attachmentChips");
    check(chips && !chips->isVisible(), "no chips row while nothing is attached");

    tray->addPaths({notes});
    check(waitUntil([&] { return visibleChips(chat.get()).size() == 1 && !tray->busy(); }), "attaching a file shows one chip");
    check(!visibleChips(chat.get()).isEmpty() && chipName(visibleChips(chat.get()).first()) == "notes.txt", "the chip names the file");
    check(chips->isVisible() && chips->mapTo(chat.get(), QPoint()).y() < input->mapTo(chat.get(), QPoint()).y(),
          "chips sit above the text box");
    check(send->isEnabled(), "a message with only an attachment can be sent");

    service.usageBodies.clear();
    chat->refreshContextUsage();
    check(waitUntil([&] { return !service.usageBodies.isEmpty(); }) &&
          QJsonDocument::fromJson(service.usageBodies.last().toUtf8()).object()["messages"].toArray().last()
              .toObject()["content"].toString().startsWith("<attached_file name=\"notes.txt\""),
          "the context meter counts the attached file as part of the draft");

    tray->addPaths({notes});
    check(waitUntil([&] { return status->text().contains("already attached"); }) && visibleChips(chat.get()).size() == 1,
          "attaching the same file twice warns and keeps one chip");

    tray->addPaths({readme});
    waitUntil([&] { return !tray->busy(); });
    capture(chat.get(), "chat-composer-chips");
    tray->remove(1);
    auto *remove = visibleChips(chat.get()).value(0) ? visibleChips(chat.get()).first()->findChild<QPushButton *>("attachmentChipRemove") : nullptr;
    check(remove && remove->accessibleName() == "Remove notes.txt", "the chip has a labelled remove button");
    if (remove) remove->click();
    check(waitUntil([&] { return visibleChips(chat.get()).isEmpty() && !chips->isVisible(); }), "× removes the chip");
    check(!send->isEnabled(), "with nothing typed or attached, Send is off again");

    tray->addPaths({image});
    check(waitUntil([&] { return status->text().contains("Images aren't supported yet"); }) && visibleChips(chat.get()).isEmpty(),
          "an image warns and is not attached");
    capture(chat.get(), "chat-unsupported-warning");
    tray->addPaths({huge});
    check(waitUntil([&] { return status->text().contains("41,000 tokens"); }) && visibleChips(chat.get()).isEmpty(),
          "a file too long for the model warns and is not attached");
    tray->addPaths({notes, image});
    check(waitUntil([&] { return !tray->busy() && status->text().contains("Images"); }) && visibleChips(chat.get()).size() == 1,
          "in one pick, good files attach and the refused one is named");
    tray->clear();
    tray->addPaths({bigA, bigB});
    check(waitUntil([&] { return !tray->busy() && status->text().contains("doesn't fit with the other attachments"); }) &&
          visibleChips(chat.get()).size() == 1 && chipName(visibleChips(chat.get()).first()) == "big-a.txt",
          "files that fit alone but not together: the newer one is refused");
    tray->clear();
    pump(50);

    drop(input->viewport(), {readme});
    check(waitUntil([&] { return visibleChips(chat.get()).size() == 1 && !tray->busy(); }) && input->toPlainText().isEmpty(),
          "dropping a file on the text box attaches it instead of pasting its path");

    tray->addPaths({notes});
    waitUntil([&] { return !tray->busy(); });
    input->setPlainText("What is the codeword?");
    service.chatBodies.clear();
    send->click();
    check(waitUntil([&] { return !service.chatBodies.isEmpty(); }), "send reaches the chat route");
    const QJsonArray sent = QJsonDocument::fromJson(service.chatBodies.value(0).toUtf8()).object()["messages"].toArray();
    const QString content = sent.isEmpty() ? QString() : sent.last().toObject()["content"].toString();
    check(content.startsWith("<attached_file name=\"readme.md\"") && content.contains("MAGNOLIA-4417") &&
          content.endsWith("\n\nWhat is the codeword?"),
          "the user message carries both files' envelopes, then the typed text");
    check(waitUntil([&] { return visibleChips(chat.get()).isEmpty() && !chips->isVisible(); }), "sending clears the chips");
    waitUntil([&] { return chat->findChildren<ChatBubble *>().size() >= 2; });
    bool bubbleClean = true;
    for (auto *bubble : chat->findChildren<ChatBubble *>())
        if (bubble->text().contains("MAGNOLIA") || bubble->text().contains("<attached_file")) bubbleClean = false;
    auto rowChips = [&](QWidget *root) {
        int count = 0;
        for (auto *row : root->findChildren<QWidget *>("messageAttachments")) count += int(row->findChildren<QWidget *>("attachmentChip").size());
        return count;
    };
    check(bubbleClean && rowChips(chat.get()) == 2, "the sent message shows two chips, not the file text");
    capture(chat.get(), "chat-sent-with-files");

    // Saved chat round trip, once the reply is finished.
    check(waitUntil([&] { auto *meta = chat->findChild<QLabel *>("replyMeta"); return meta && meta->isVisibleTo(chat.get()); }),
          "the finished reply names its model");
    chat->flushSave();
    const QString id = chat->currentChatId();
    auto reopened = std::make_unique<ChatPanel>();
    reopened->setBackendClient(&client);
    reopened->setChatStore(&store);
    reopened->resize(1104, 700);
    reopened->show();
    check(!id.isEmpty() && reopened->openChat(id), "the chat with attachments is saved and reopens");
    pump(100);
    check(rowChips(reopened.get()) == 2, "a reopened chat still shows the attachment chips");

    // Each reply keeps the name of what wrote it. Chats saved before that show none, also when opened right after one that has it.
    const auto metas = [](QWidget *root) {
        QStringList shown;
        for (auto *label : root->findChildren<QLabel *>("replyMeta")) if (label->isVisibleTo(root)) shown << label->text();
        return shown;
    };
    check(metas(reopened.get()).size() == 1 && metas(reopened.get()).first().startsWith("sample-model + my-tone"),
          "a reopened chat names the model and adapter of its reply: " + metas(reopened.get()).join(" | "));
    capture(reopened.get(), "chat-reopened-model");
    if (const auto saved = store.load(id)) {
        const auto author = saved->author(saved->lastOnPath());
        check(author.model == "sample-model" && author.adapter == "my-tone" && !QJsonDocument(saved->messages().last()).toJson().contains("my-tone"),
              "the chat file holds the names, and they are not sent to the model");
    }
    ChatTree before;
    before.addChild(before.addChild(ChatTree::kRoot, "user", "old question"), "assistant", "old answer");
    const QString oldId = store.create();
    check(!before.toJson()["nodes"].toArray().last().toObject().contains("author") && store.save(oldId, before) && reopened->openChat(oldId), "a chat without model names opens");
    pump(100);
    check(metas(reopened.get()).isEmpty(), "and shows no model on its replies: " + metas(reopened.get()).join(" | "));

    // ChatTree: old files without the field open; a malformed field is rejected.
    ChatTree tree;
    const auto user = tree.addChild(ChatTree::kRoot, "user", "hi");
    Attachment item;
    item.name = "a.txt"; item.path = "/x/a.txt"; item.kind = "text"; item.text = "alpha";
    tree.setAttachments(user, Attachments::toJsonArray({item}));
    QJsonObject json = tree.toJson();
    check(ChatTree::fromJson(json).has_value() && ChatTree::fromJson(json)->messages().first()["content"].toString()
              == Attachments::compose(QList<Attachment>{item}, "hi"),
          "the tree keeps attachments and sends them ahead of the text");
    QJsonArray nodes = json["nodes"].toArray();
    QJsonObject node = nodes[0].toObject();
    node.remove("attachments");
    nodes[0] = node;
    json["nodes"] = nodes;
    check(ChatTree::fromJson(json).has_value(), "a saved chat from before attachments still opens");
    node["attachments"] = QJsonArray{QJsonObject{{"name", 3}}};
    nodes[0] = node;
    json["nodes"] = nodes;
    check(!ChatTree::fromJson(json).has_value(), "a malformed attachment list is rejected");

    // Helpers: envelope escaping survives a round trip through split().
    Attachment quoted;
    quoted.name = "a\"<&b.txt"; quoted.path = "/x/a\"<&b.txt"; quoted.text = "body";
    QList<Attachment> back;
    const QString rest = Attachments::split(Attachments::compose(QList<Attachment>{quoted}, "tail"), &back);
    check(rest == "tail" && back.size() == 1 && back.first().name == quoted.name && back.first().text == "body",
          "a quoted file name round-trips through the envelope");
    back.clear();
    check(Attachments::split(Attachments::compose(QList<Attachment>{quoted}, QString()), &back).isEmpty() && back.size() == 1,
          "an attachment-only message splits back to no text");

    // Unloading the model turns Send off even with an attachment.
    tray->addPaths({bigA});
    waitUntil([&] { return !tray->busy(); });
    service.loaded = false;
    chat->refreshEngineStatus();
    check(waitUntil([&] { return !send->isEnabled(); }), "after the model is unloaded, an attachment alone cannot be sent");

    client.abortAll();
    pump();
    std::fprintf(stderr, "[attachments] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
