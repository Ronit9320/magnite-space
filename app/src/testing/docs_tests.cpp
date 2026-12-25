#include "build_features.h"
#include "testing/docs_tests.h"
#include "panels/docspanel.h"
#include "theme.h"
#include "testing/textfit.h"
#include "widgets/button.h"
#include "widgets/docscontentview.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <functional>
namespace {
void pump(int ms = 90) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QApplication::processEvents();
        QThread::msleep(2);
    }
}
// Wait for a condition instead of a fixed time: CI machines (macOS runners above all) can be slow.
bool until(const std::function<bool()> &predicate, int ms = 4000) {
    QElapsedTimer t;
    t.start();
    while (!predicate() && t.elapsed() < ms) pump(20);
    return predicate();
}
void key(QWidget *target, int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent e(QEvent::KeyPress, code, modifiers);
    QApplication::sendEvent(target, &e);
}
QPushButton *button(QWidget *parent, const QString &name) { return parent->findChild<QPushButton *>(name); }
} // namespace
int runDocsChecks(const QString &captures) {
    int failures = 0;
    auto check = [&](bool ok, const char *message) {
        if (!ok)
            ++failures;
        fprintf(stderr, "[docs-check] %s %s\n", ok ? "ok:" : "FAIL:", message);
        return ok;
    };
    QSettings settings;
    QMap<QString, QVariant> prior;
    for (const auto &name : settings.allKeys())
        prior[name] = settings.value(name);
    const bool dark = Theme::isDark();
    settings.remove("docs");
    QTemporaryDir output;
    {
        DocsPanel docs;
        docs.resize(1240, 900);
        docs.show();
        pump(220);
        {
            // A fresh panel lists subjects only: every one starts collapsed.
            int articleLinks = 0, subjects = 0;
            until([&] {
                articleLinks = subjects = 0;
                for (auto *b : docs.findChildren<QPushButton *>("docsArticleNav"))
                    articleLinks += b->isVisible();
                for (auto *b : docs.findChildren<QPushButton *>("docsSubject"))
                    subjects += b->isVisible();
                return subjects == 7 && articleLinks == 0;
            });
            if (!check(subjects == 7 && articleLinks == 0, "every topic subject starts collapsed"))
                fprintf(stderr, "[docs-check]   subjects=%d (want 7) article links=%d (want 0)\n", subjects, articleLinks);
        }
        // Builds without Blueprints and Tool mode omit their seven articles.
        const int expectedArticles = Features::blueprintsAndTools ? 33 : 26;
        check(docs.library().error().isEmpty() && docs.library().articles().size() == expectedArticles &&
                  docs.library().groups().size() == 7,
              "every complete offline article for this build in seven subjects");
        check(docs.library().groups().value(0) == "Getting started" &&
                  docs.library().groups().value(1) == "Using Magnite Space" &&
                  docs.library().groups().last() == "Help & reference",
              "app guides come first and help comes last");
        for (const char *id : {"welcome", "first-model", "conversations", "knowledge", "training-studio", "settings-data"})
            check(docs.library().article(id) != nullptr, QString("app guide %1 exists").arg(id).toUtf8().constData());
        for (const char *id : {"tool-mode", "blueprints", "blueprint-nodes"})
            check((docs.library().article(id) != nullptr) == Features::blueprintsAndTools,
                  QString("app guide %1 follows the build profile").arg(id).toUtf8().constData());
        if (!Features::blueprintsAndTools) {
            QStringList mentions;
            for (const auto &article : docs.library().articles()) {
                for (const auto &text : {article.title, article.shortTitle, article.description})
                    if (text.contains("Blueprint") || text.contains("Tool mode"))
                        mentions << article.id;
                for (const auto &section : article.sections)
                    if (section.text.contains("Blueprint") || section.text.contains("Tool mode"))
                        mentions << article.id + "/" + section.id;
            }
            const QString title = docs.library().article("conversations")->title;
            check(mentions == QStringList{"conversations/modes"} && !title.contains("Blueprint"),
                  "switched-off builds describe only the features they ship");
        }
        if (Features::blueprintsAndTools) {
            // Workflows live in projects and run from their Run tab; no page may send readers to the old places.
            const QStringList gone{"Test cases", "Open in Conversation", "Blueprint mode", "Blueprints library"};
            QStringList stale;
            const auto look = [&](const QString &where, const QString &text) {
                for (const auto &name : gone) if (text.contains(name)) stale << where + ": " + name;
            };
            QString projects;
            for (const auto &article : docs.library().articles())
                for (const auto &section : article.sections) {
                    look(article.id + "/" + section.id, section.text);
                    if (article.id == "blueprints" && section.id == "projects") projects = section.text;
                }
            for (const auto *name : {"BLUEPRINTS.md", "WORKFLOWS.md"}) {
                QFile file(QStringLiteral(":/docs/reference/") + name);
                check(file.open(QIODevice::ReadOnly), "the bundled reference opens");
                const auto text = QString::fromUtf8(file.readAll()).simplified().remove("**");
                look(name, text);
                check(text.contains("Magnite/projects"), "the bundled reference says where project folders are");
            }
            check(stale.isEmpty(), ("the docs name only screens the app has: " + stale.join("; ")).toUtf8().constData());
            bool complete = !projects.isEmpty();
            for (const auto *word : {"Open folder…", "Locate…", "Export…", "Import…", "Templates", "stay on your disk"})
                complete &= projects.contains(QString::fromUtf8(word));
            check(complete, "the Blueprints guide explains projects, their folders, export and import");
        }
        {
            QString previousGroup;
            QStringList closed;
            bool contiguous = true;
            for (const auto &a : docs.library().articles()) {
                if (a.group != previousGroup) {
                    if (closed.contains(a.group))
                        contiguous = false;
                    closed << previousGroup;
                    previousGroup = a.group;
                }
                if (docs.library().groupDescription(a.group).isEmpty())
                    contiguous = false;
            }
            check(contiguous, "each subject is contiguous in reading order and described");
        }
        {
            // Topic titles in the left menu must stay fully visible at every interface size.
            const QVariant storedSize = settings.value("appearance/interfaceSize");
            for (int size : {1, 0, 2}) {
                settings.setValue("appearance/interfaceSize", size);
                Theme::applyPreferences();
                pump(120);
                auto *navigation = docs.findChild<QWidget *>("docsNavigation");
                auto *topicScroll = navigation ? navigation->findChild<QScrollArea *>() : nullptr;
                bool visible = topicScroll != nullptr;
                QString detail;
                if (topicScroll) {
                    for (const char *name : {"docsArticleNav", "docsSubject"})
                        for (auto *topic : docs.findChildren<QPushButton *>(name)) {
                            if (!topic->isVisible()) continue;
                            auto *styled = qobject_cast<Button *>(topic);
                            // The painted text area (inside the button's padding) must be inside the visible list.
                            const int right = topic->mapTo(topicScroll->viewport(), QPoint(styled ? styled->labelRect().right() : topic->width() - 1, 0)).x();
                            const bool tallEnough = !styled || topic->height() >= styled->heightForWidth(topic->width());
                            if (right >= topicScroll->viewport()->width() || !tallEnough || (styled && !styled->textFits())) {
                                visible = false;
                                detail += " \"" + topic->text().left(28) + "\"";
                            }
                        }
                }
                const char *label = size == 0 ? "Compact" : size == 2 ? "Large" : "Default";
                check(visible, qPrintable(QString("topic titles stay fully visible at %1 interface size%2").arg(label, detail)));
                const auto overall = TextFit::clippedText(&docs);
                check(overall.isEmpty(), qPrintable(TextFit::describe(label, "docs page", overall)));
            }
            if (storedSize.isValid()) settings.setValue("appearance/interfaceSize", storedSize);
            else settings.remove("appearance/interfaceSize");
            Theme::applyPreferences();
            pump(120);
        }
        {
            docs.openArticle("data-quality");
            pump();
            QPushButton *link = nullptr;
            for (auto *b : docs.findChildren<QPushButton *>("docsArticleNav"))
                if (b->isVisible() && b->property("articleId") == "data-quality")
                    link = b;
            QWidget *subject = nullptr;
            for (auto *b : docs.findChildren<QPushButton *>("docsSubject"))
                if (b->isVisible() && b->text() == "Understanding data")
                    subject = b;
            check(link && link->isChecked() && subject && link->mapTo(&docs, QPoint()).x() >= subject->mapTo(&docs, QPoint()).x() + 14,
                  "opening an article expands its subject and indents its topics beneath it");
            bool caretless = true;
            for (auto *view : docs.findChildren<DocsTextView *>())
                caretless &= view->cursorWidth() == 0;
            check(caretless, "article text is selectable without an editing caret");
            auto *reading = docs.findChild<QScrollArea *>("docsScroll");
            auto *top = button(&docs, "docsBackToTop");
            check(top && !top->isVisible(), "back-to-top waits until the reader scrolls");
            reading->verticalScrollBar()->setValue(reading->verticalScrollBar()->maximum());
            const auto arrowShown = [&] {
                return top && top->isVisible() && reading->viewport()->rect().contains(
                    reading->viewport()->mapFrom(&docs, top->mapTo(&docs, top->rect().center())));
            };
            check(until(arrowShown), "the end of a long article offers a floating back-to-top arrow");
            if (top)
                top->click();
            check(until([&] { return reading->verticalScrollBar()->value() == 0 && top && !top->isVisible(); }),
                  "back-to-top returns to the start");
            {
                int links = 0;
                for (const auto &a : docs.library().articles())
                    for (const auto &section : a.sections)
                        links += section.html.count("magnite-docs://article/");
                check(links >= 100, "articles link to each other throughout their text");
                docs.openArticle("lora");
                pump();
                QList<QPushButton *> incoming;
                for (auto *card : docs.findChildren<DocsCard *>())
                    if (card->property("docsRole") == "backlink" && card->isVisible())
                        incoming << card;
                check(incoming.size() >= 3 && incoming.size() == docs.library().backlinks("lora").size(),
                      "an article lists the articles that link to it");
                if (!incoming.isEmpty()) {
                    const QString from = incoming.first()->property("articleId").toString();
                    const QString section = incoming.first()->property("sectionId").toString();
                    incoming.first()->click();
                    until([&] { return docs.currentArticleId() == from && docs.activeSection() == section; });
                    check(docs.currentArticleId() == from && docs.activeSection() == section,
                          "a backlink opens the linking article at the section that links");
                }
                docs.openArticle("training-studio");
                pump();
                QString requested;
                auto connection = QObject::connect(&docs, &DocsPanel::workspaceRequested,
                                                   [&](const QString &workspace) { requested = workspace; });
                if (auto *go = button(&docs, "docsOpenWorkspace"))
                    go->click();
                QObject::disconnect(connection);
                check(requested == "training", "an app guide opens its workspace");
                docs.showLibrary();
                QPushButton *resume = nullptr;
                until([&] {
                    resume = button(&docs, "docsRecent");
                    return resume && resume->isVisible()
                        && resume->text().contains(docs.library().article("training-studio")->title);
                });
                if (!check(resume && resume->text().contains(docs.library().article("training-studio")->title),
                           "All articles offers to continue the last article"))
                    fprintf(stderr, "[docs-check]   continue button: %s\n", resume ? qPrintable(resume->text()) : "(none)");
            }
            if (Features::blueprintsAndTools) {
                docs.openArticle("blueprints", "create");
                QList<DocsFigure *> figures;
                bool drawn = false;
                until([&] {
                    figures.clear();
                    for (auto *figure : docs.findChildren<DocsFigure *>())
                        if (figure->isVisible())
                            figures << figure;
                    drawn = !figures.isEmpty();
                    for (auto *figure : figures)
                        drawn &= figure->isValid() && figure->height() >= figure->heightForWidth(figure->width()) - 2 &&
                                 !figure->accessibleName().isEmpty();
                    return drawn;
                });
                if (!check(drawn, "Blueprint articles show captioned screenshots at the column width")) {
                    fprintf(stderr, "[docs-check]   visible figures=%d\n", int(figures.size()));
                    for (auto *figure : figures)
                        fprintf(stderr, "[docs-check]   figure valid=%d width=%d height=%d wanted=%d name=%s\n",
                                figure->isValid(), figure->width(), figure->height(),
                                figure->heightForWidth(figure->width()), qPrintable(figure->accessibleName()));
                }
                bool opened = false;
                if (!figures.isEmpty()) {
                    QTimer::singleShot(60, qApp, [&] {
                        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                            auto *full = dialog->findChild<QLabel *>("docsFigureFull");
                            opened = full && !full->pixmap().isNull();
                            dialog->accept();
                        }
                    });
                    key(figures.first(), Qt::Key_Return);
                }
                check(opened, "Enter on a screenshot shows it full size");
                for (bool shade : {false, true})
                    check(QFile::exists(DocsFigure::resourceFor("blueprints-editor", shade)) &&
                              DocsFigure::resourceFor("blueprints-editor", shade).endsWith(shade ? "dark.png" : "light.png"),
                          "screenshots follow the light or dark theme");
            }
            docs.openArticle("welcome");
            pump();
            QPushButton *next = nullptr, *previous = nullptr;
            for (auto *card : docs.findChildren<DocsCard *>()) {
                if (card->property("docsRole") == "next") next = card;
                if (card->property("docsRole") == "previous") previous = card;
            }
            check(next && !previous && next->property("articleId") == "first-model",
                  "the first article offers only Next, to the following article");
            if (next) next->click();
            pump();
            check(docs.currentArticleId() == "first-model", "Next opens the following article");
            bool flow = false;
            for (auto *diagram : docs.findChildren<QWidget *>("docsConceptDiagram"))
                if (diagram->isVisible() && diagram->accessibleDescription() == "Model hub → Download → Load model → Send")
                    flow = true;
            check(flow, "concept flows draw the article's own steps");
            docs.openArticle("glossary");
            pump();
            bool hasNext = false;
            for (auto *card : docs.findChildren<DocsCard *>())
                if (card->property("docsRole") == "next") hasNext = true;
            check(!hasNext, "the last article has no Next");
            docs.showLibrary();
            pump();
            check(!button(&docs, "docsNavOverview") && docs.findChild<QComboBox *>("docsTopicFilter"),
                  "Docs opens on All articles; there is no separate overview page");
        }
        for (const auto &article : docs.library().articles()) {
            check(docs.openArticle(article.id), qPrintable("open article " + article.id));
            pump();
            check(docs.findChildren<DocsTextView *>().size() >= article.sections.size(),
                  "all article sections render as native text");
            for (auto *view : docs.findChildren<DocsTextView *>())
                check(view->verticalScrollBar()->maximum() == 0, "article text fits without hidden vertical overflow");
            for (auto *callout : docs.findChildren<QFrame *>("docsCallout")) {
                auto *view = callout->findChild<DocsTextView *>();
                check(view && view->toPlainText().contains('\n'), "callout heading is separated from its explanation");
            }
            for (const auto &section : article.sections) {
                check(docs.openLink(DocsLibrary::articleLink(article.id, section.id)),
                      "section links open known sections");
            }
        }
        check(!docs.openArticle("unknown") && !docs.openArticle("memory", "unknown") &&
                  !docs.openLink(QUrl("file:///etc/passwd")) &&
                  !docs.openLink(QUrl("magnite-docs://article/../memory")),
              "invalid articles, sections and protocols are rejected");
        check(!docs.library().search("JSONL").isEmpty() &&
                  docs.library().search("JSONL").first().articleId == "dataset-format",
              "search ranks dataset formats for JSONL");
        check(!docs.library().search("OOM").isEmpty() && docs.library().search("zzzzzz absent").isEmpty(),
              "memory aliases and missing search terms behave correctly");
        check(!DocsLibrary::highlight("<script>& test", {"test"}).contains("<script>"),
              "search snippets escape markup");
        docs.openArticle("dataset-format");
        pump();
        auto *code = docs.findChild<QPlainTextEdit *>("docsExampleCode");
        auto *copy = button(&docs, "docsCopyExample");
        check(code && copy, "dataset examples offer native text and actions");
        if (code && copy) {
            for (const auto &format : QStringList{"jsonl", "messages", "csv"}) {
                QPushButton *tab = nullptr;
                for (auto *b : docs.findChildren<QPushButton *>("docsExampleTab"))
                    if (b->property("format").toString() == format)
                        tab = b;
                if (tab)
                    tab->click();
                check(tab && code->toPlainText() == docs.library().example(format)->content,
                      "format tab displays the exact approved sample");
                copy->click();
                check(QApplication::clipboard()->text() == code->toPlainText(), "copy preserves UTF-8 dataset content");
            }
            QString savedPath;
            docs.chooseExampleDestination = [&](const QString &filename) {
                savedPath = output.path() + "/" + filename;
                return savedPath;
            };
            button(&docs, "docsDownloadExample")->click();
            QFile saved(savedPath);
            check(saved.open(QIODevice::ReadOnly) && QString::fromUtf8(saved.readAll()) == code->toPlainText(),
                  "download writes the selected example atomically");
            button(&docs, "docsWrapExample")->click();
            check(code->lineWrapMode() == QPlainTextEdit::NoWrap, "long lines can scroll without clipping");
        }
        docs.openArticle("model-learning", "objective");
        if (!check(until([&] { return docs.activeSection() == "objective"; }),
                   "deep section navigation highlights the active section"))
            std::fprintf(stderr, "[docs-check]   active section: %s\n", qPrintable(docs.activeSection()));
        auto *save = button(&docs, "docsSaveArticle");
        save->click();
        check(settings.value("docs/savedArticles").toStringList().contains("model-learning"),
              "saved article persists locally");
        auto *scroll = docs.findChild<QScrollArea *>("docsScroll");
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum() / 2);
        // The position is written after a short quiet period, which a busy runner can stretch.
        const auto savedOffset = [&] {
            return settings.value("docs/positions/model-learning").toMap().value("offset").toInt();
        };
        // An earlier position may already be saved (opening a section scrolls); wait for this one.
        const int scrolledTo = scroll->verticalScrollBar()->value();
        if (!check(until([&] { return scrolledTo > 0 && qAbs(savedOffset() - scrolledTo) < 8; }),
                   "reading position is saved quietly"))
            std::fprintf(stderr, "[docs-check]   scroll %d of %d, saved offset %d\n",
                         scroll->verticalScrollBar()->value(), scroll->verticalScrollBar()->maximum(), savedOffset());
        const auto position = settings.value("docs/positions/model-learning").toMap();
        docs.showLibrary();
        pump();
        docs.openArticle("model-learning");
        until([&] { return qAbs(scroll->verticalScrollBar()->value() - position.value("offset").toInt()) < 8; });
        if (!check(qAbs(scroll->verticalScrollBar()->value() - position.value("offset").toInt()) < 8,
                   "returning to an article restores its place"))
            fprintf(stderr, "[docs-check]   scroll=%d saved offset=%d maximum=%d\n", scroll->verticalScrollBar()->value(),
                    position.value("offset").toInt(), scroll->verticalScrollBar()->maximum());
        docs.setFocusMode(true);
        pump();
        check(docs.focusMode() && !docs.findChild<QWidget *>("docsNavigation")->isVisible(),
              "focus mode hides subject navigation");
        key(button(&docs, "docsFocus"), Qt::Key_Escape);
        pump();
        check(!docs.focusMode(), "Escape restores navigation from focus mode");
        check(!button(&docs, "docsTextSize"), "reader has no Aa text-size control");
        {
            // On a wide window the list spans the page like Library instead of sitting in a centred column.
            docs.resize(1800, 900);
            docs.showLibrary();
            pump(220);
            auto *reading = docs.findChild<QScrollArea *>("docsScroll");
            QWidget *widest = nullptr;
            for (auto *surface : docs.findChildren<QFrame *>("docsListSurface"))
                if (surface->isVisible() && (!widest || surface->width() > widest->width()))
                    widest = surface;
            check(widest && widest->width() >= reading->viewport()->width() - 2 * 32 - 2,
                  "All articles spans the page width on wide windows");
            docs.resize(1240, 900);
            pump(180);
        }
        docs.showLibrary();
        pump();
        auto *subject = docs.findChild<QComboBox *>("docsTopicFilter");
        const int dataSubject = subject->findData("Understanding data");
        subject->setCurrentIndex(dataSubject);
        QMetaObject::invokeMethod(subject, "activated", Q_ARG(int, dataSubject));
        pump();
        check(docs.findChild<QScrollArea *>("docsScroll")->widget()->findChildren<DocsCard *>().size() == 3,
              "subject filter narrows the library to its three data references");
        {
            QPushButton *mark = nullptr;
            for (auto *b : docs.findChildren<QPushButton *>("docsBookmark"))
                if (b->property("articleId") == "data-distribution")
                    mark = b;
            if (mark)
                mark->click();
            check(mark && mark->isChecked() &&
                      settings.value("docs/savedArticles").toStringList().contains("data-distribution"),
                  "the bookmark beside a listed article saves it");
            if (mark)
                mark->click();
            check(mark && !settings.value("docs/savedArticles").toStringList().contains("data-distribution"),
                  "selecting the bookmark again removes it");
        }
        docs.openArticle("data-quality");
        pump();
        button(&docs, "docsHistoryBack")->click();
        pump();
        check(docs.findChild<QComboBox *>("docsTopicFilter")->currentData().toString() == "Understanding data",
              "history restores the subject filter");
        docs.showLibrary(true);
        pump();
        check(docs.findChildren<DocsCard *>().size() >= 1, "saved shelf contains saved references");
        docs.showSearch("validation");
        pump();
        check(!docs.currentArticleId().size() && docs.findChildren<DocsCard *>().size() > 0,
              "search renders local matching references");
        int externalCalls = 0;
        docs.openExternalUrl = [&](const QUrl &url) {
            ++externalCalls;
            return url.scheme() == "https";
        };
        docs.openArticle("lora");
        pump();
        for (auto *b : docs.findChildren<QPushButton *>("docsSourceLink")) {
            auto *source = docs.library().source(b->property("sourceId").toString());
            if (source && !source->local) {
                b->click();
                break;
            }
        }
        check(externalCalls == 1, "external references open only on explicit activation");
        docs.openArticle("first-run");
        pump();
        bool localOpened = false;
        for (auto *b : docs.findChildren<QPushButton *>("docsSourceLink")) {
            const auto *source = docs.library().source(b->property("sourceId").toString());
            if (source && source->local) {
                QTimer::singleShot(40, qApp, [&] {
                    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                        auto *reference = dialog->findChild<DocsTextView *>();
                        localOpened = reference && !reference->toPlainText().isEmpty() &&
                                      dialog->windowFlags().testFlag(Qt::FramelessWindowHint);
                        dialog->accept();
                    }
                });
                b->click();
                break;
            }
        }
        check(localOpened && externalCalls == 1, "bundled Markdown opens offline in an opaque app-owned dialog");
        docs.resize(640, 760);
        docs.showLibrary();
        pump(180);
        check(button(&docs, "docsMenu")->isVisible(), "compact windows expose the topic drawer");
        button(&docs, "docsMenu")->click();
        pump();
        check(docs.findChild<QWidget *>("docsNavigation")->isVisible() && !scroll->isEnabled(),
              "topic drawer blocks the underlying content");
        key(button(&docs, "docsCloseNavigation"), Qt::Key_Escape);
        pump();
        check(!docs.findChild<QWidget *>("docsNavigation")->isVisible() && scroll->isEnabled(),
              "Escape closes the topic drawer");
        for (bool shade : {false, true}) {
            Theme::setDark(shade);
            docs.openArticle("data-quality", "sequence-training");
            pump(180);
            for (int width : {640, 1240}) {
                docs.resize(width, 760);
                pump(180);
                auto *callout = docs.findChild<QFrame *>("docsCallout");
                auto *view = callout->findChild<DocsTextView *>();
                check(view && view->verticalScrollBar()->maximum() == 0,
                      "callout fits at compact and wide widths in both themes");
                if (!captures.isEmpty()) {
                    QDir().mkpath(captures);
                    callout->grab().save(captures +
                                         QString("/docs-callout-%1-%2.png").arg(width).arg(shade ? "dark" : "light"));
                }
            }
        }
        if (!captures.isEmpty()) {
            QDir().mkpath(captures);
            for (bool shade : {false, true}) {
                Theme::setDark(shade);
                pump(180);
                const QString suffix = shade ? "dark" : "light";
                docs.resize(1240, 900);
                docs.showLibrary();
                pump(220);
                docs.grab().save(captures + "/docs-library-" + suffix + ".png");
                docs.resize(1800, 900);
                pump(220);
                docs.grab().save(captures + "/docs-library-wide-" + suffix + ".png");
                docs.resize(1240, 900);
                pump(180);
                docs.resize(640, 760);
                pump(180);
                docs.grab().save(captures + "/docs-library-compact-" + suffix + ".png");
                docs.resize(1240, 900);
                pump(180);
                if (Features::blueprintsAndTools) {
                    docs.openArticle("blueprints", "create");
                    pump(220);
                    docs.grab().save(captures + "/docs-blueprints-figure-" + suffix + ".png");
                }
                docs.openArticle("lora");
                pump(220);
                scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                pump(150);
                docs.grab().save(captures + "/docs-lora-end-" + suffix + ".png");
                for (const auto &id :
                     QStringList{"model-learning", "data-distribution", "dataset-format", "generalization", "first-model",
                                 Features::blueprintsAndTools ? "blueprints" : "conversations"}) {
                    docs.openArticle(id, docs.library().article(id)->sections.first().id);
                    pump(180);
                    scroll->verticalScrollBar()->setValue(0);
                    docs.grab().save(captures + "/docs-" + id + "-" + suffix + ".png");
                    if (id == "first-model") {   // the step flow and the previous/next cards
                        docs.openArticle(id, "chat");
                        pump(180);
                        docs.grab().save(captures + "/docs-" + id + "-flow-" + suffix + ".png");
                        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                        pump(120);
                        docs.grab().save(captures + "/docs-" + id + "-end-" + suffix + ".png");
                    }
                }
                docs.resize(640, 760);
                docs.showLibrary();
                pump(180);
                docs.grab().save(captures + "/docs-compact-" + suffix + ".png");
            }
        }
        docs.flushPosition();
        docs.hide();
    }
    {
        check(settings.value("docs/savedArticles").toStringList().contains("model-learning"),
              "saved preferences remain after theme and capture changes");
        DocsPanel reopened;
        check(reopened.library().error().isEmpty(), "reference library can be reopened without a backend");
        reopened.openArticle("model-learning");
        reopened.show();
        pump();
        auto *restored = button(&reopened, "docsSaveArticle");
        check(restored && restored->isChecked(), "saved article survives panel recreation");
    }
    settings.clear();
    for (auto it = prior.begin(); it != prior.end(); ++it)
        settings.setValue(it.key(), it.value());
    Theme::setDark(dark);
    settings.sync();
    fprintf(stderr, "[docs-check] %d failure(s)\n", failures);
    return failures;
}
