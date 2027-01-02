#include "testing/chatui_tests.h"

#include "codecolors.h"
#include "markdown_text.h"
#include "panels/archivedchats.h"
#include "panels/chatbubble.h"
#include "panels/chathistorycontroller.h"
#include "panels/chatpanel.h"
#include "panels/chatstore.h"
#include "panels/settingspanel.h"
#include "theme.h"
#include "widgets/chathistorylist.h"
#include "widgets/combobox.h"
#include "widgets/contextmeter.h"
#include "widgets/livereply.h"
#include "widgets/modelpicker.h"
#include "widgets/motion.h"
#include "widgets/panelresizer.h"
#include "widgets/popupstyle.h"
#include "widgets/replyview.h"
#include "widgets/sidebar.h"

#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QVBoxLayout>
#include <QWindow>

#include <cstdio>
#include <memory>

namespace {
int failures = 0;
QString captureDir;

void check(bool ok, const QString &name) {
    std::fprintf(stderr, "[ui-check] %s: %s\n", ok ? "ok" : "FAIL", qPrintable(name));
    if (!ok) ++failures;
}

void pump(int ms = 40) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10);
}

bool waitUntil(const std::function<bool()> &done, int timeoutMs = 3000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) QApplication::processEvents(QEventLoop::AllEvents, 10);
    return done();
}

void capture(QWidget *widget, const QString &name) {
    if (captureDir.isEmpty()) return;
    QDir().mkpath(captureDir);
    widget->grab().save(QDir(captureDir).filePath(name + ".png"));
}

const char *kReply =
    "## Reading a file in Python\n\nUse a **context manager**, so the file is closed even if something fails. `open()` takes a path and a "
    "mode, and the default is `\"r\"`.\n\n```python\nfrom pathlib import Path\n\ndef read_lines(path: str) -> list[str]:\n"
    "    \"\"\"Return every line, without its newline.\"\"\"\n    with open(path, encoding=\"utf-8\") as handle:\n"
    "        return [line.rstrip() for line in handle]  # 1 pass\n```\n\n### Which one to pick\n\n"
    "- **Small files**: read them whole with `Path.read_text()`.\n- **Large files**: go line by line.\n  - Keep memory flat.\n"
    "- **Binary files**: open them with `\"rb\"`.\n\n1. Check that the path exists.\n2. Read it.\n\n> Always name the encoding: the default differs between systems.\n\n"
    "| Method | Memory | Use it for |\n|---|---|---|\n| `read_text` | Whole file | Small files |\n| iteration | One line | Logs |\n\n- [x] Read the file\n- [ ] Close it\n\n"
    "---\n\nMore in the [Python docs](https://docs.python.org/3/library/pathlib.html).";

void replyChecks() {
    QWidget host;
    host.resize(860, 1100);
    for (const bool dark : {true, false}) {
        Theme::setDark(dark);
        pump();
        ChatBubble bubble(ChatBubble::Assistant, kReply, &host);
        host.show();
        bubble.show();
        pump(80);
        host.resize(860, bubble.height() + 10);
        capture(&host, dark ? "chat-reply-dark" : "chat-reply-light");
        if (!dark) host.hide();
    }
    ChatBubble bubble(ChatBubble::Assistant, kReply, &host);
    host.show();
    pump();
    auto *reply = bubble.findChild<ReplyView *>("chatBubbleText");
    check(reply && reply->accessibleName() == "Model response" && reply->isReadOnly(), "a reply is shown by the reply view");
    if (!reply) return;
    check(reply->height() >= int(reply->document()->documentLayout()->documentSize().height()) && reply->verticalScrollBar()->maximum() == 0,
          "the reply is as tall as its text and never scrolls inside itself");
    const auto blockWith = [reply](const QString &text) {
        for (QTextBlock block = reply->document()->begin(); block.isValid(); block = block.next())
            if (block.text().contains(text)) return block;
        return QTextBlock();
    };
    const auto sizeOf = [](const QTextBlock &block) { return block.begin().fragment().charFormat().font().pixelSize(); };
    const QTextBlock heading = blockWith("Reading a file"), smaller = blockWith("Which one"), body = blockWith("context manager");
    check(sizeOf(heading) > sizeOf(smaller) && sizeOf(smaller) > reply->font().pixelSize(), QString("headings step down in size: %1, %2, text %3").arg(sizeOf(heading)).arg(sizeOf(smaller)).arg(reply->font().pixelSize()));
    check(reply->font().pixelSize() == 16, "replies are set at the 16px reading size");
    check(body.blockFormat().bottomMargin() >= 10 && body.blockFormat().lineHeight() > 100, "paragraphs have space between them and open lines");
    bool smeared = false;
    for (QTextBlock block = reply->document()->begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it)
            smeared |= it.fragment().charFormat().fontWeight() > QFont::Medium && block.blockFormat().headingLevel() == 0;
    check(!smeared, "bold text uses the bundled Medium, not a made-up bold");

    // Bullets, numbers and task boxes are drawn in the margin left of each item.
    const QImage page = reply->grab().toImage().scaled(reply->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    for (const char *item : {"Small files", "Keep memory flat", "Check that the path", "Read the file"}) {
        const QTextBlock block = blockWith(item);
        const QRectF box = reply->document()->documentLayout()->blockBoundingRect(block);
        const int text = int(box.left() + block.layout()->lineAt(0).x());
        bool drawn = false;
        for (int y = int(box.top()); y < int(box.bottom()); ++y)
            for (int x = text - 24; x < text - 4; ++x) drawn |= QColor(page.pixel(x, y)).lightness() < QColor(Theme::canvasBackground()).lightness() - 60;
        check(drawn, QString("a list item has its marker: %1").arg(item));
    }

    const QStringList codes = reply->codeTexts();
    check(codes.size() == 1 && codes.first().startsWith("from pathlib import Path\n\ndef read_lines") && codes.first().endsWith("# 1 pass"), "the code card holds the code as written: " + codes.value(0));
    auto *copy = reply->findChild<QPushButton *>("codeCopy");
    check(copy && copy->isVisible() && copy->geometry().right() < reply->width(), "a code card has its own Copy button");
    if (copy) {
        copy->click();
        check(QApplication::clipboard()->text() == codes.value(0) && copy->text() == "Copied", "Copy puts just the code on the clipboard and says so");
    }
    const auto formats = blockWith("def read_lines").layout()->formats();
    check(!formats.isEmpty() && formats.first().format.foreground().color() == QColor(Theme::syntaxKeyword()), "code is coloured: def is a keyword");

    // A plain line break keeps the lines together; a blank line starts a paragraph.
    ChatBubble address(ChatBubble::Assistant, "**To:**\n12 Mill Lane\nLeeds\n\n- first\n  goes on\n- second\n\n| a | b |\n|---|---|\n| 1 | 2 |", &host);
    QStringList parts;
    for (QTextBlock block = address.findChild<ReplyView *>()->document()->begin(); block.isValid(); block = block.next())
        if (!block.text().isEmpty()) parts << block.text();
    const QString newline = QChar(QChar::LineSeparator);
    check(parts == QStringList({"To:" + newline + "12 Mill Lane" + newline + "Leeds", "first" + newline + "goes on", "second", "a", "b", "1", "2"}),
          "single line breaks stay inside their paragraph or list item: " + parts.join(" / "));

    // Two code blocks that touch stay two cards, and so does one still being written.
    ChatBubble pair(ChatBubble::Assistant, "```bash\nls\n```\n\n```bash\npwd\n```", &host);
    check(pair.findChild<ReplyView *>()->codeTexts() == QStringList({"ls", "pwd"}), "two code blocks in a row are two cards");
    {   // A reply that opens with code has room for the card's header.
        ReplyView first(&host);
        first.setReply("```py\na\n```");
        const int height = first.layoutFor(700);
        const QRectF code = first.document()->documentLayout()->blockBoundingRect(first.document()->begin());
        check(code.top() >= 36 + 14 && height >= int(code.bottom()) + 14,
              QString("a reply that starts with code shows the whole card (code at %1 to %2 of %3)").arg(code.top()).arg(code.bottom()).arg(height));
    }
    ChatBubble growing(ChatBubble::Assistant, "", &host);
    growing.hide();
    growing.setStreaming(true);
    int last = 0;
    bool grows = true;
    const QString whole = QString::fromUtf8(kReply);
    for (int at = 40; at < whole.size(); at += 60) {
        growing.setText(whole.left(at));
        pump(4);   // out of sight, all of it is laid out on the next frame
        grows &= growing.height() >= last - 60;   // closing a fence or a table may give a little back
        last = growing.height();
    }
    growing.setText(whole);
    growing.setStreaming(false);
    check(waitUntil([&] { return growing.settled(); }), "a finished reply settles");
    check(grows && growing.height() == bubble.height(), "a streamed reply ends the same as one opened from a file");

    // A long unbroken line of code wraps inside its card.
    ChatBubble wide(ChatBubble::Assistant, "```\n" + QString(400, 'x') + "\n```", &host);
    const QTextBlock line = wide.findChild<ReplyView *>()->document()->begin();
    check(line.layout()->lineCount() > 1, "a long line of code wraps instead of running out of its card");

    ChatBubble mine(ChatBubble::User, "**as typed**", &host);
    auto *typed = mine.findChild<QLabel *>("chatBubbleText");
    check(typed && typed->text() == "**as typed**" && typed->textFormat() == Qt::PlainText, "the user's own message is shown as typed");
    host.hide();

    CodeColors::State state;
    const auto open = CodeColors::line("x = 1 /* starts", "cpp", state);
    check(!open.isEmpty() && open.last().color == Theme::syntaxComment() && state.closes == "*/", "a block comment stays open at the end of a line");
    const auto closed = CodeColors::line("ends */ return 2;", "cpp", state);
    check(closed.size() == 3 && closed.at(1).color == Theme::syntaxKeyword() && state.closes.isEmpty(), "and closes on the next one");
    check(CodeColors::line("if x then", "no-such-language", state).isEmpty(), "an unknown language is left uncoloured");
}

// The corner pixels of a popup: nothing may be painted outside its rounded outline.
bool roundCorners(QWidget *popup) {
    if (!popup->testAttribute(Qt::WA_TranslucentBackground)) return false;
    QImage image(popup->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    popup->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
    const int r = image.width() - 1, b = image.height() - 1;
    for (const QPoint &corner : {QPoint(0, 0), QPoint(r, 0), QPoint(0, b), QPoint(r, b)})
        if (qAlpha(image.pixel(corner)) > 40) return false;
    return qAlpha(image.pixel(r / 2, b / 2)) == 255;
}

bool outlined(QWidget *popup) {
    QImage image(popup->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    popup->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
    return QColor(image.pixel(image.width() / 2, 0)) == QColor(Theme::popupBorder());
}

void popupChecks() {
    QWidget window;
    window.resize(900, 600);
    window.show();
    QMenu menu(&window);
    menu.addAction("Switch model…");
    menu.addAction("Adapter…");
    QMenu *nested = menu.addMenu("Engine");
    for (const char *name : {"Automatic", "vLLM", "llama.cpp"}) nested->addAction(name);
    menu.popup(window.mapToGlobal(QPoint(100, 60)));
    pump();
    menu.setActiveAction(nested->menuAction());
    check(waitUntil([&] { return nested->isVisible(); }), "the submenu opens");
    check(roundCorners(&menu) && outlined(&menu) && roundCorners(nested) && outlined(nested), "menus and submenus have round corners and an outline");
    const int row = menu.mapToGlobal(menu.actionGeometry(nested->menuAction()).topLeft()).y();
    const int first = nested->mapToGlobal(nested->actionGeometry(nested->actions().first()).topLeft()).y();
    check(row == first, QString("the submenu's first entry is level with its row: %1 and %2").arg(first).arg(row));
    const int gap = nested->x() - (menu.x() + menu.width());
    check(gap == 0, QString("the submenu touches its menu without covering it: %1px").arg(gap));
    const QPoint offset = nested->windowHandle()->property("_q_waylandPopupOffset").toPoint();
    check(offset == QPoint(PopupStyle::kSubmenuShift, -nested->actionGeometry(nested->actions().first()).top()), "and is placed the same way where the compositor does it");
    menu.close();

    ComboBox box(&window);
    box.addItems({"Enter to send", "Ctrl+Enter to send", "Never"});
    box.move(40, 40);
    box.show();
    box.showPopup();
    pump();
    check(roundCorners(box.view()->window()) && outlined(box.view()->window()), "a dropdown list has round corners and an outline");
    capture(box.view()->window(), "popup-dropdown");
    box.hidePopup();

    // The engines open beside the model list, level with their row, or up from its bottom edge near the window's end.
    auto *picker = new ModelPicker(&window);
    picker->setModels({{"Llama-3.2-1B-Instruct", "a"}, {"Qwen3-4B-GGUF", "b"}, {"tiny-random-Llama", "c"}});
    picker->resize(picker->sizeHint());
    const bool roomy = window.screen()->availableGeometry().height() >= window.height();   // at 2x the test screen is smaller than the window
    for (const bool low : {false, true}) {
        if (!roomy) break;
        picker->move(360, low ? 560 : 330);
        picker->show();
        picker->showPopup();
        pump();
        auto *engine = picker->popup()->findChild<QPushButton *>("modelPickerEngine");
        engine->click();
        pump();
        auto *engines = engine->findChild<QMenu *>("modelPickerEngines");
        const QRect list = picker->popup()->geometry();
        const QRect side = engines ? engines->geometry() : QRect();
        const QString where = QString("list %1,%2 %3x%4, engines %5,%6 %7x%8").arg(list.x()).arg(list.y()).arg(list.width()).arg(list.height()).arg(side.x()).arg(side.y()).arg(side.width()).arg(side.height());
        check(engines && !side.intersects(list) && (side.left() == list.right() + 1 || side.right() == list.left() - 1), "the engines touch the model list without covering it: " + where);
        if (engines && low) check(side.bottom() == list.bottom(), "near the window's end both share a bottom edge: " + where);
        if (engines && !low) {
            const int level = engines->mapToGlobal(engines->actionGeometry(engines->actions().first()).center()).y();
            check(qAbs(level - engine->mapToGlobal(engine->rect().center()).y()) <= 1, "the first engine is level with the row that opened it");
        }
        if (engines) {
            check(roundCorners(engines) && roundCorners(picker->popup()) && outlined(picker->popup()), "the model list and the engines are rounded and outlined");
            capture(engines, "popup-engines");
            capture(picker->popup(), "popup-models");
            engines->close();
        }
        picker->hidePopup();
        pump();
        for (auto *old : engine->findChildren<QMenu *>()) delete old;
    }
    window.hide();
}

void archiveChecks() {
    QTemporaryDir folder;
    const QString path = folder.path() + "/chats";
    auto store = std::make_unique<ChatStore>(path);
    QStringList ids;
    for (const char *title : {"Trip ideas", "Budget", "Poem"}) {
        ChatTree tree;
        const auto asked = tree.addChild(ChatTree::kRoot, "user", title);
        tree.addChild(asked, "assistant", "Sure.");
        ids << store->create();
        store->save(ids.last(), tree);
    }
    const auto titles = [](const QList<ChatSummary> &rows) { QStringList out; for (const auto &row : rows) out << row.title; return out; };
    store->setPinned(ids.at(1), true);
    check(store->setArchived(ids.at(1), true) && titles(store->list()) == QStringList({"Poem", "Trip ideas"}) && titles(store->archived()) == QStringList{"Budget"} && store->count() == 3,
          "an archived chat leaves the list and is kept apart");
    check(!store->archived().first().pinned, "archiving unpins");
    check(store->searchItems().size() == 2, "search leaves archived chats out");
    QJsonObject exported;
    QString error;
    check(store->exportAll(&exported, &error) && exported.value("chats").toArray().size() == 3, "an export still holds every chat");
    for (int launch = 0; launch < 2; ++launch) {   // read from the files first, then from the launch index
        store = std::make_unique<ChatStore>(path);
        check(titles(store->archived()) == QStringList{"Budget"}, QString("it is still archived after a restart (%1)").arg(launch ? "index" : "files"));
    }
    ChatTree more = *store->load(ids.at(1));
    store->save(ids.at(1), more);
    check(store->archived().size() == 1, "saving an archived chat leaves it archived");
    check(store->setArchived(ids.at(1), false) && store->list().size() == 3 && store->archived().isEmpty(), "restoring brings it back");

    // From the menus: Recents, and the open chat's own title menu.
    QWidget window;
    ChatPanel panel(&window);
    panel.setChatStore(store.get());
    ChatHistoryList recents(&window);
    recents.useConversationWorkspace();
    ChatHistoryController controller(store.get(), &panel, &recents, &window);
    const auto choose = [](QMenu *menu, const QString &name) {
        for (auto *action : menu->actions()) if (action->text() == name) { action->trigger(); return true; }
        return false;
    };
    {
        std::unique_ptr<QMenu> menu(recents.contextMenuFor(ids.at(0)));
        check(choose(menu.get(), "Archive") && titles(store->archived()) == QStringList{"Trip ideas"}, "Recents' menu archives a chat");
    }
    check(panel.openChat(ids.at(2)) && panel.currentChatId() == ids.at(2), "a chat is open");
    auto *title = panel.findChild<QPushButton *>("chatTitleMenu");
    check(title && title->menu() && choose(title->menu(), "Archive") && panel.currentChatId().isEmpty() && store->archived().size() == 2,
          "archiving the open chat from its title leaves an empty conversation");
    auto *search = recents.findChild<QPushButton *>("conversationSearchToggle");
    check(search && search->toolTip() == "Search recents" && search->accessibleName() == "Search recents", "Recents is searched, not filtered");
    capture(&recents, "recents-search");

    // Settings → Chat → Archived chats.
    SettingsPanel settings;
    settings.setChatContext(store.get(), &panel);
    auto *open = settings.findChild<QPushButton *>("archivedChatsOpen");
    bool counted = false;
    if (open) for (auto *label : open->parentWidget()->findChildren<QLabel *>("settingsValue")) counted |= label->text() == "2";
    check(open && counted, "Settings has an Archived chats row with the number of them");
    ArchivedChatsDialog dialog(store.get(), &panel, nullptr);
    dialog.show();
    pump();
    capture(&dialog, "archived-chats");
    const auto rows = [&dialog] { return dialog.findChildren<QFrame *>("archivedChatRow"); };
    check(rows().size() == 2, "the window lists them");
    const QString restored = store->archived().first().title;
    rows().first()->findChild<QPushButton *>("archivedRestore")->click();
    check(waitUntil([&] { return rows().size() == 1; }) && store->list().size() == 2 && titles(store->list()).contains(restored), "Restore puts a chat back in the list");
    int asked = 0;
    bool answer = false;
    dialog.confirmDelete = [&](const QString &) { ++asked; return answer; };
    const QVariant before = QSettings().value("chat/confirmDelete");
    QSettings().setValue("chat/confirmDelete", true);
    rows().first()->findChild<QPushButton *>("destructiveBtn")->click();
    pump();
    check(asked == 1 && store->archived().size() == 1, "Delete asks first, and Cancel keeps the chat");
    answer = true;
    rows().first()->findChild<QPushButton *>("destructiveBtn")->click();
    check(waitUntil([&] { return dialog.findChild<QLabel *>("archivedChatsEmpty") != nullptr; }) && store->archived().isEmpty() && store->count() == 2, "deleting the last one leaves a note on how to archive");
    if (before.isValid()) QSettings().setValue("chat/confirmDelete", before);
    else QSettings().remove("chat/confirmDelete");
    capture(&dialog, "archived-chats-empty");
}

void contextChecks() {
    for (const bool dark : {true, false}) {
        Theme::setDark(dark);
        QWidget window;
        window.resize(700, 320);
        auto *column = new QVBoxLayout(&window);
        ContextMeter meter;
        column->addWidget(meter.ring(), 0, Qt::AlignTop | Qt::AlignRight);
        column->addStretch(1);
        window.show();
        meter.setUsage(2400, 1024, 8192, true);
        pump();
        check(!meter.detailsCard() && meter.ring()->toolTip().isEmpty(), "the context ring is a small chip until it is hovered");
        const QPointF middle = meter.ring()->rect().center();
        const auto enter = [&] { QEnterEvent event(middle, middle, meter.ring()->mapToGlobal(middle)); QApplication::sendEvent(meter.ring(), &event); };
        const auto leave = [&] { QEvent event(QEvent::Leave); QApplication::sendEvent(meter.ring(), &event); };
        enter();
        leave();
        pump(200);
        check(!meter.detailsCard(), "passing over it quickly opens nothing");
        enter();
        check(waitUntil([&] { return meter.detailsCard() && meter.detailsCard()->isVisible(); }), "hovering opens its card");
        QWidget *card = meter.detailsCard();
        const int start = card->width();
        check(waitUntil([&] { return card->width() == 292; }), "the card grows to its full size");
        check(MotionValue::reduced() || start < 292, "starting from the chip");
        const QPoint chipCorner = meter.ring()->mapTo(&window, QPoint(meter.ring()->width(), 0));
        check(card->geometry().topRight() + QPoint(1, 0) == chipCorner && window.rect().contains(card->geometry()), "the card opens from the chip and stays inside the window");
        check(card->parentWidget() == &window && card->focusPolicy() == Qt::NoFocus, "it is part of the window and takes no focus");
        {   // The card covers the chip, so the pointer goes from one to the other, and may then wander over the card.
            const QPointF inside = card->rect().center();
            QEnterEvent onCard(inside, inside, card->mapToGlobal(inside));
            leave();
            QApplication::sendEvent(card, &onCard);
            pump(700);
            check(card->isVisible() && card->width() == 292, "the card stays open while the pointer is on it");
            QEvent offCard(QEvent::Leave);
            QApplication::sendEvent(card, &offCard);
            check(waitUntil([&] { return !card->isVisible(); }), "leaving the card closes it");
            enter();
            check(waitUntil([&] { return card->isVisible() && card->width() == 292; }), "and the chip opens it again");
        }
        check(meter.details().mid(0, 5) == QStringList({"42% used", "4,768 tokens left", "of 8,192", "This chat: 2,400", "Kept for the reply: 1,024"}) &&
              meter.ring()->accessibleDescription().startsWith("42% used, 4,768 tokens left"), "it says what is used, kept and left: " + meter.details().join(" | "));
        pump(200);
        capture(&window, dark ? "context-card-dark" : "context-card-light");
        meter.setUsage(7900, 256, 8192, false);
        pump();
        check(meter.details().value(1) == "~36 tokens left", "the card follows the count, marked ~ while it is an estimate: " + meter.details().value(1));
        leave();
        check(waitUntil([&] { return !card->isVisible(); }), "leaving the chip closes it");
        window.activateWindow();
        meter.ring()->clearFocus();
        meter.ring()->setFocus(Qt::TabFocusReason);
        check(waitUntil([&] { return card->isVisible(); }), "Tab to the chip opens it too");
        meter.clearUsage();
        check(!card->isVisible(), "no count, no card");
    }
}

QString shownText(ChatBubble &bubble) {
    QString text;
    if (auto *live = bubble.findChild<LiveReply *>(); live && !bubble.settled())
        for (auto *view : live->views()) text += view->document()->toPlainText() + "\n";
    else text = bubble.findChild<ReplyView *>("chatBubbleText", Qt::FindDirectChildrenOnly)->document()->toPlainText();
    return text.trimmed();
}

void streamChecks() {
    {   // The pace: bursts come out evenly, nothing is lost, and the end comes soon after the last text.
        ReplyPace pace;
        int waiting = 0, shown = 0, most = 0, still = 0;
        for (int frame = 0; frame < 240; ++frame) {
            if (frame % 12 == 0) waiting += 36;   // 36 characters every 200 ms
            const int step = pace.next(16.7, waiting, false);
            waiting -= step;
            shown += step;
            if (frame > 60) { most = qMax(most, step); still += step == 0; }
        }
        check(most <= 8 && still == 0, QString("text that arrives in bursts is shown evenly (at most %1 characters a frame, %2 empty frames)").arg(most).arg(still));
        int frames = 0;
        while (waiting > 0 && frames < 200) { const int step = pace.next(16.7, waiting, true); waiting -= step; shown += step; ++frames; }
        check(shown == 20 * 36 && frames < 40, QString("the rest is on screen soon after the last of it arrived (%1 frames)").arg(frames));
    }
    {   // Cut off anywhere, a reply shows no half-written Markdown.
        const QList<QPair<QString, QString>> cases{
            {"Use **bold te", "Use **bold te**"}, {"Use **", "Use "}, {"Run `pip inst", "Run `pip inst`"}, {"Run `", "Run "},
            {"See [the docs](https://ex", "See the docs"}, {"See [the do", "See the do"}, {"x[1", "x[1"}, {"One\n-", "One\n"}, {"One\n2.", "One\n"},
            {"One\n\n##", "One\n\n"}, {"One\n```py", "One\n"}, {"```py\na = 1\n``", "```py\na = 1\n"}, {"```py\na = `b", "```py\na = `b"},
            {"2 * 3 * 4", "2 * 3 * 4"}, {"**Done.** Next", "**Done.** Next"}, {"One\n\n---\n", "One\n\n---\n"}};
        QStringList wrong;
        for (const auto &[text, expected] : cases)
            if (const QString got = MarkdownText::whileWriting(text); got != expected) wrong << text + " -> " + got;
        check(wrong.isEmpty(), "half-written Markdown is closed or held back: " + wrong.join(" | "));
    }
    check(LiveReply::settledUpTo("One\n\nTwo") == 5 && LiveReply::settledUpTo("One\n\n- a\n\n- b") == 0 && LiveReply::settledUpTo("- a\n\nTwo") == 5 &&
          LiveReply::settledUpTo("```\na\n\nb") == 0 && LiveReply::settledUpTo("One\n\n1") == 0 && LiveReply::settledUpTo("a | b\n\nTwo") == 0,
          "a paragraph is finished only when nothing that follows can join it");

    QWidget host;
    host.resize(860, 1400);
    host.show();
    pump();
    const QString whole = QString::fromUtf8(kReply);
    {   // Written in parts, a reply is laid out exactly as it is in one piece, wherever it is cut.
        QStringList jumps;
        for (const QString &text : QStringList{whole, "One\n\n```py\na\n```\n\n```py\nb\n```\n\nTwo", "# A\n\n```py\na\n```\n\n## B\n\nText\n\n---\n\n## C\n\nEnd",
                                               "- a\n- b\n\nAfter\n\n> quote\n\nEnd\n\n1. one\n2. two\n\n### Last\n\nx"}) {
            LiveReply live(&host);
            for (int at = 7; at < text.size() + 7; at += 7) {
                live.setReply(text.left(at), false);
                live.layoutFor(700);
            }
            ReplyView once(&host);
            once.setReply(text);
            const int parted = live.layoutFor(700), joined = once.layoutFor(700);
            if (qAbs(parted - joined) > 1 || live.parts() < 2) jumps << QString("%1 vs %2 in %3 parts: %4").arg(parted).arg(joined).arg(live.parts()).arg(text.left(24));
        }
        check(jumps.isEmpty(), "a reply does not move when it is finished: " + jumps.join(" | "));
    }
    const bool still = MotionValue::reduced();
    QSettings().setValue("appearance/studio3ReducedMotion", false);
    {
        ChatBubble bubble(ChatBubble::Assistant, "", &host);
        bubble.show();
        bubble.setStreaming(true);
        pump();
        auto *dot = bubble.findChild<QWidget *>("replyPulse");
        check(dot && dot->isVisible(), "a dot marks the place of a reply that has no words yet");
        capture(&host, "chat-stream-waiting");
        bubble.setText(whole.left(420));
        check(bubble.text() == whole.left(420) && shownText(bubble).size() < 200, "a burst is known at once but not thrown on screen at once");
        int frames = 0, previous = 0, leap = 0;
        QObject::connect(&bubble, &ChatBubble::grew, &host, [&] {
            const int size = int(shownText(bubble).size());
            leap = qMax(leap, size - previous);
            previous = size;
            ++frames;
        });
        check(waitUntil([&] { return shownText(bubble).size() > 40; }) && !dot->isVisible(), "the first words take the dot's place");
        capture(&host, "chat-stream-writing");
        pump(700);
        check(frames >= 8 && leap < 100, QString("the words come in over many small frames (%1 frames, at most %2 characters)").arg(frames).arg(leap));
        bubble.setText(whole);
        bubble.setStreaming(false);
        check(bubble.text() == whole && !bubble.settled(), "the end of the reply still comes in");
        const int room = [&] { waitUntil([&] { return bubble.settled(); }); return bubble.height(); }();
        ChatBubble opened(ChatBubble::Assistant, whole, &host);
        check(bubble.settled() && room == opened.height() && shownText(bubble) == shownText(opened), "and ends as the finished reply");

        ChatBubble stopped(ChatBubble::Assistant, "", &host);
        stopped.show();
        stopped.setStreaming(true);
        stopped.setText(whole);
        stopped.setStreaming(false);
        stopped.showAll();
        check(stopped.settled() && shownText(stopped) == shownText(opened), "Stop shows what was received at once");
    }
    {   // A long reply costs no more per frame than a short one.
        ChatBubble bubble(ChatBubble::Assistant, "", &host);
        QString text;
        while (text.size() < 24000) text += whole + "\n\n";
        LiveReply live(&host);
        live.setReply(text, false);
        live.layoutFor(700);
        QElapsedTimer clock;
        clock.start();
        for (int i = 1; i <= 20; ++i) { live.setReply(text + QString("word ").repeated(i), true); live.layoutFor(700); }
        const double each = clock.nsecsElapsed() / 20e6;
        check(each < 12, QString("a frame of a %1-character reply takes %2 ms").arg(text.size()).arg(each, 0, 'f', 1));
    }
    QSettings().setValue("appearance/studio3ReducedMotion", true);
    {
        ChatBubble bubble(ChatBubble::Assistant, "", &host);
        bubble.show();
        bubble.setStreaming(true);
        bubble.setText("All of it");
        check(shownText(bubble) == "All of it", "with reduced motion text is shown as it arrives");
        bubble.setStreaming(false);
        check(bubble.settled(), "and the reply is done at once");
    }
    QSettings().setValue("appearance/studio3ReducedMotion", still);

    {   // Settings › Chat › Chat width
        ChatPanel chat;
        chat.resize(1500, 800);
        chat.show();
        pump(60);
        auto *composer = chat.findChild<QWidget *>("chatComposer");
        const int centred = composer->width();
        QFrame *rule = nullptr;
        for (auto *line : chat.findChildren<QFrame *>("hairline")) if (line->property("chatHeaderRule").toBool()) rule = line;
        check(rule && rule->mapTo(&chat, QPoint()).x() == 0 && rule->width() == chat.width(), "the divider under the chat header runs edge to edge");
        SettingsPanel settings;
        auto *width = settings.findChild<QComboBox *>("chatWidthCombo");
        check(width && width->currentData() == "centered" && centred < 860, "chats are a centred column unless told otherwise");
        if (width) width->setCurrentIndex(1);
        chat.reloadContextSettings();
        pump(60);
        check(QSettings().value("chat/width") == "full" && composer->width() > 1380, QString("full width uses the whole window (%1 wide)").arg(composer->width()));
        QWidget wide;
        wide.resize(1400, 400);
        wide.setProperty("fullWidth", true);
        ChatBubble reply(ChatBubble::Assistant, whole, &wide);
        check(reply.width() > 1300, "and so do the replies");
        capture(&chat, "chat-full-width");
        if (width) width->setCurrentIndex(0);
        chat.reloadContextSettings();
        pump(60);
        check(composer->width() == centred, "Centered brings the column back");
        QSettings().remove("chat/width");
        auto *stop = chat.findChild<QPushButton *>("chatStop"), *send = chat.findChild<QPushButton *>("primaryBtn");
        check(stop && send && stop->isHidden() && !send->isHidden(), "Send is in place while there is nothing to stop");
        if (stop && send) {
            stop->setEnabled(true);
            check(!stop->isHidden() && send->isHidden() && stop->accessibleName() == "Stop", "Stop takes its place while there is");
            stop->setEnabled(false);
        }
    }
    host.hide();
}

void resizerChecks() {
    QSettings().remove("panels/test");
    const auto make = [](QWidget &window, QWidget *&panel, QWidget *&rest) {
        window.resize(1000, 400);
        auto *row = new QHBoxLayout(&window);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        rest = new QWidget;
        panel = new QWidget;
        row->addWidget(rest, 1);
        row->addWidget(panel);
        auto *resizer = new PanelResizer(panel, Qt::LeftEdge, "test", {260, 200, 600, 420});
        window.show();
        pump();
        return resizer;
    };
    const auto drag = [](QWidget *handle, int by) {
        const QPointF at(3, 50), from = handle->mapToGlobal(at);
        QMouseEvent press(QEvent::MouseButtonPress, at, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &press);
        QMouseEvent move(QEvent::MouseMove, at, from + QPointF(by, 0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, at, from + QPointF(by, 0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &release);
        pump();
    };
    QWidget *panel = nullptr, *rest = nullptr;
    {
        QWidget window;
        PanelResizer *handle = make(window, panel, rest);
        check(panel->width() == 260 && handle->isVisible() && handle->cursor().shape() == Qt::SplitHCursor && qAbs(handle->geometry().center().x() - panel->x()) < 5,
              "a side panel opens at its designed width with a handle on its edge");
        drag(handle, -100);
        check(panel->width() == 360 && rest->width() == 640 && qAbs(handle->geometry().center().x() - panel->x()) < 5, "dragging the edge widens it and the handle goes along");
        drag(handle, 400);
        check(panel->width() == 200, "it never gets narrower than it can be");
        drag(handle, -900);
        check(panel->width() == 580 && rest->width() == 420, "nor so wide that the page beside it is squeezed");
        window.resize(800, 400);
        pump();
        check(panel->width() == 380, "a smaller window takes the room back");
        window.resize(1000, 400);
        pump();
        check(panel->width() == 580, "and a larger one returns it");
        panel->hide();
        pump();
        check(handle->isHidden(), "a hidden panel has no handle");
    }
    {
        QWidget window;
        PanelResizer *handle = make(window, panel, rest);
        check(panel->width() == 580, "the width is remembered");
        const QPointF at(3, 50);
        QMouseEvent twice(QEvent::MouseButtonDblClick, at, handle->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &twice);
        pump();
        check(panel->width() == 260 && !QSettings().contains("panels/test"), "a double click goes back to the designed width");
    }
}

void recentsChecks() {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    ChatHistoryList list;
    list.useConversationWorkspace();
    list.resize(220, 400);
    list.setChats({{"a", "Alpha", false, now, now, false}, {"b", "Beta", false, now.addSecs(-60), now.addSecs(-60), false}}, "a");
    list.setExtraItems({{"r", "run", "Run", {}, false, now.addSecs(-120)}, {"p", "blueprint", "Project", {}, false, now.addSecs(-180)}});
    list.show();
    pump();
    auto *rows = list.findChild<QListWidget *>("historyList");
    const auto shown = [rows] {
        QStringList names;
        for (int i = 0; i < rows->count(); ++i) if (rows->item(i)->data(ChatHistoryList::kShownRole).toBool()) names << rows->item(i)->text();
        return names.join(",");
    };
    check(shown() == "Alpha", "Recents marks the open chat while Chat is on screen: " + shown());
    list.setShown({});
    check(shown().isEmpty() && rows->currentRow() == -1, "and no chat while another workspace is");
    list.setShown("run", "r");
    check(shown() == "Run", "Training marks its run: " + shown());
    list.setShown("blueprint", "p");
    check(shown() == "Project", "Blueprints marks its project: " + shown());
    list.setChats({{"a", "Alpha", false, now, now, false}}, "a");
    check(shown() == "Project", "a list that changes keeps the mark: " + shown());
    const QPointF on = rows->visualItemRect(rows->item(0)).center(), away(10, 390);
    QMouseEvent press(QEvent::MouseButtonPress, on, rows->viewport()->mapToGlobal(on), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(rows->viewport(), &press);
    check(shown() == "Project", "pressing another row does not mark it");
    QMouseEvent release(QEvent::MouseButtonRelease, away, rows->viewport()->mapToGlobal(away), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(rows->viewport(), &release);
    pump();
    check(rows->currentItem() && rows->currentItem()->text() == "Project", "and letting go elsewhere leaves nothing behind");

    Sidebar bar({{"Home", "house", 0}, {"Chat", "message-circle", 1}}, 1);
    bar.setCurrentPanel(0);
    for (auto *button : bar.findChildren<QPushButton *>("navBtn")) button->click();   // nobody switches the workspace
    bool right = true;
    for (auto *button : bar.findChildren<QPushButton *>("navBtn")) right &= button->isChecked() == (button->property("panel").toInt() == 0);
    check(right, "a menu button lights up only when its workspace is on screen");
}
}

int runChatUiChecks(const QString &captures) {
    failures = 0;
    captureDir = captures;
    const bool dark = Theme::isDark();
    replyChecks();
    popupChecks();
    archiveChecks();
    contextChecks();
    streamChecks();
    resizerChecks();
    recentsChecks();
    Theme::setDark(dark);
    std::fprintf(stderr, "[ui-check] chat ui: %d failure(s)\n", failures);
    return failures;
}
