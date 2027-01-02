// MainWindow's --selftest flows: real backend, real tiny models, end to end (see src/testing/AGENTS.md).
// Split from mainwindow.cpp, which keeps the window, panel wiring and notifications.
#include "mainwindow.h"
#include "appstate.h"
#include "panels/librarypanel.h"
#include "panels/homepanel.h"
#include <QLabel>
#include <QDialog>
#include <QPlainTextEdit>
#include "widgets/clickfeedback.h"
#include "widgets/brandmark.h"
#include "backend_manager.h"
#include "backend_client.h"
#include "update_manager.h"
#include "update_config.h"
#include "build_features.h"
#include "panels/basepanel.h"
#include "panels/modelspanel.h"
#include "panels/modelhubpanel.h"
#include "panels/datasethubview.h"
#include "panels/downloadspanel.h"
#include "download_manager.h"
#include "widgets/floatingpanel.h"
#include "widgets/button.h"
#include "panels/trainingpanel.h"
#include "panels/ragpanel.h"
#include "testing/ragparams_tests.h"
#include "panels/chatpanel.h"
#include "widgets/replyview.h"
#include "panels/chatbubble.h"
#include "widgets/attachmenttray.h"
#include "panels/blueprintpanel.h"
#include "panels/blueprintactivity.h"
#include "panels/blueprintnewproject.h"
#include "panels/blueprintpreview.h"
#include "panels/chathistorycontroller.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "widgets/chathistorylist.h"
#include "widgets/sidebar.h"
#include "widgets/sidebarstate.h"
#include "widgets/namedialog.h"
#include "panels/settingspanel.h"
#include "panels/docspanel.h"
#include <QMenu>
#include <QLineEdit>
#include <QElapsedTimer>
#include "widgets/searchpalette.h"
#include "widgets/appstatusbar.h"
#include "widgets/searchfield.h"
#include "widgets/settingswindow.h"
#include "widgets/windowchrome.h"
#include "widgets/shortcuts.h"
#include "widgets/brandmark.h"
#include "theme.h"
#include "widgets/studiocanvas.h"
#include <QApplication>
#include <QDir>
#include <QPainter>
#include <QPdfWriter>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QDoubleSpinBox>
#include <QRandomGenerator>
#include "panels/chatbubble.h"
#include "widgets/overviewtile.h"
#include "widgets/confirmation.h"
#include <QPushButton>
#include <QSettings>
#include "widgets/profilemenu.h"
#include "widgets/sidebar.h"
#include <QShortcut>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <memory>
#include <algorithm>

void MainWindow::runSelfTest() {
    auto failCount = std::make_shared<int>(0);

    // A QTimer-gated sequence so async backend checks can complete before exit.
    QTimer::singleShot(0, this, [this, failCount]() {
        const auto finish = [this, failCount]() {
            fprintf(stderr, "[selftest] %s (%d failures)\n",
                    *failCount == 0 ? "PASS" : "FAIL", *failCount);
            fflush(stderr);
            QCoreApplication::exit(*failCount == 0 ? 0 : 1);
        };

        auto checkC = [failCount](bool ok, const char *name) {
            if (!ok) ++(*failCount);
            fprintf(stderr, "[selftest] %s %s\n", ok ? "ok:" : "FAIL:", name);
        };

#ifdef Q_OS_MACOS
        checkC(!windowFlags().testFlag(Qt::FramelessWindowHint) &&
               !findChild<QPushButton *>("windowClose") && !findChild<QPushButton *>("windowMinimize") &&
               !findChild<QPushButton *>("windowMaximize"), "main window keeps native macOS window controls");
#else
        checkC(windowFlags().testFlag(Qt::FramelessWindowHint) &&
               findChild<QPushButton *>("windowClose") && findChild<QPushButton *>("windowMinimize") &&
               findChild<QPushButton *>("windowMaximize"), "main window uses app-owned window controls");
#endif
        // Title bar: no theme toggle (theme lives in Settings › Appearance and the profile menu), no tagline.
        checkC(!findChild<QWidget *>("themeToggle"), "the title bar has no theme toggle");
        {
            // Startup lands on Home; Home's actions and Enter in its prompt open the right places.
            auto *home = qobject_cast<HomePanel *>(m_stack->widget(PanelHome));
            checkC(home && m_stack->currentIndex() == PanelHome && m_workspacePages->currentWidget() == m_stack,
                   "the app starts on Home");
            if (home) {
                emit home->findModelRequested();
                checkC(m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Discover,
                       "Home's Find a model opens Models › Discover");
                emit home->openDownloadsRequested();
                checkC(m_downloadsWindow->isVisible() && m_downloadsPanel->isVisible() && m_stack->currentIndex() == PanelModels,
                       "Home's download card opens the Downloads window over the workspace");
                emit home->storageSettingsRequested();
                checkC(m_settingsWindow->isVisible() && !m_downloadsWindow->isVisible(), "Home's storage meter opens Settings in place of Downloads");
                emit home->newRunRequested();
                auto *runDialog = m_trainingPanel->findChild<QDialog *>("trainingNewRun");
                checkC(m_stack->currentIndex() == PanelTraining && runDialog && runDialog->isVisible(),
                       "Home's New training run opens Training with the new run dialog");
                if (runDialog) runDialog->reject();
                emit m_libraryPanel->newRunRequested(QStringLiteral("selftest-dataset"));
                checkC(m_stack->currentIndex() == PanelTraining && runDialog && runDialog->isVisible(),
                       "Library's New run with this opens Training with the New run sheet");
                if (runDialog) runDialog->reject();
                emit home->newBlueprintProjectRequested();
                auto *projectDialog = m_blueprintPanel ? m_blueprintPanel->findChild<BlueprintNewProjectDialog *>() : nullptr;
                checkC(m_stack->currentIndex() == PanelBlueprints && projectDialog && projectDialog->isVisible(),
                       "Home's New blueprint project opens Blueprints with the New project dialog");
                if (projectDialog) projectDialog->reject();
                switchPanel(PanelHome);
                emit home->promptSubmitted("Hello from Home", false);
                auto *input = m_chatPanel->findChild<QPlainTextEdit *>("chatInput");
                checkC(m_stack->currentIndex() == PanelChat && m_chatPanel->currentChatId().isEmpty() && input &&
                       input->toPlainText() == "Hello from Home",
                       "Enter in Home's prompt opens a new chat with that text (sent once a model is loaded)");
                if (input) input->clear();
                switchPanel(PanelHome);
                emit home->promptSubmitted("List the files in my inbox", true);
                auto *task = m_chatPanel->findChild<QPlainTextEdit *>("toolTaskInput");
                checkC(m_stack->currentIndex() == PanelChat && task && task->isVisible() && task->toPlainText() == "List the files in my inbox",
                       "Tool mode in Home's prompt opens Chat's Tool mode with the task written in");
                if (task) task->clear();
                QMetaObject::invokeMethod(m_chatPanel, "onClearChat", Qt::DirectConnection);   // back to ordinary Chat
            }
        }
        {
            // Search: Ctrl K opens the palette over the title bar; what is chosen opens in its place; Esc gives focus back.
            auto pumpFor = [](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10); };
            switchPanel(PanelHome);
            activateWindow(); pumpFor(50);
            QWidget *before = m_searchField; before->setFocus(); pumpFor(20);
            QShortcut *ctrlK = nullptr;
            for (auto *shortcut : findChildren<QShortcut *>()) if (shortcut->parent() == this && shortcut->key() == QKeySequence("Ctrl+K")) ctrlK = shortcut;
            if (ctrlK) emit ctrlK->activated();
            pumpFor(400);   // the backend's lists arrive
            int ctrlKs = 0;
            for (auto *shortcut : findChildren<QShortcut *>()) if (shortcut->key() == QKeySequence("Ctrl+K")) ++ctrlKs;
            checkC(ctrlKs == 1, "Ctrl K has one meaning in the whole window (two would cancel each other out in Docs)");
            auto *palette = findChild<SearchPalette *>("searchPalette");
            auto *input = palette ? palette->findChild<QLineEdit *>("searchPaletteInput") : nullptr;
            checkC(palette && palette->isVisible() && input && input->hasFocus(), "Ctrl K opens the search with the caret in it");
            if (palette && input) {
                m_searchIndex.setItems("adapter", {{"adapter", "search-check-adapter", "search-check-adapter", "Qwen3-0.6B", {}}});
                input->setText("search-check"); pumpFor(30);
                int row = -1;
                for (int i = 0; i < palette->shownHits().size(); ++i) if (palette->shownHits()[i].item.id == "search-check-adapter") row = i;
                for (int i = 0; i < row; ++i) { QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier); QCoreApplication::sendEvent(input, &down); }
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QCoreApplication::sendEvent(input, &enter);
                pumpFor(50);
                checkC(row >= 0 && !palette->isVisible() && m_stack->currentIndex() == PanelModels &&
                       m_modelsWorkspace->currentTab() == ModelsTab::Library && m_libraryPanel->isVisible() &&
                       m_libraryPanel->currentSection() == "adapters" && m_libraryPanel->revealedId() == "search-check-adapter",
                       "Enter on an adapter found by search opens Models › Library at that adapter");
                switchPanel(PanelHome); before->setFocus(); pumpFor(20);
                openSearch(); pumpFor(30);
                QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QCoreApplication::sendEvent(input, &escape);
                pumpFor(30);
                checkC(!palette->isVisible() && before->hasFocus(), "Esc closes the search and focus goes back to where it was");
            }
            // Library sections (Task 5.1): datasets and knowledge open at the item, not their old lists.
            openSearchItem({"dataset", "search-check-dataset", "search-check-dataset", {}, {}});
            checkC(m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Library &&
                   m_libraryPanel->currentSection() == "datasets" && m_libraryPanel->revealedId() == "search-check-dataset",
                   "a dataset found by search opens Models › Library › Datasets at that dataset");
            openSearchItem({"knowledge", "search-check-doc", "search-check-doc", {}, {}});
            checkC(m_stack->currentIndex() == PanelModels && m_libraryPanel->currentSection() == "knowledge" &&
                   m_libraryPanel->revealedId() == "search-check-doc",
                   "a knowledge source found by search opens Models › Library › Knowledge at that source");
            switchPanel(PanelHome);
            openModels(ModelsTab::Library, "adapters");
            checkC(m_libraryPanel->currentSection() == "adapters", "Models › Library › Adapters opens the Adapters section");
            switchPanel(PanelChat);
            m_chatPanel->showKnowledge();
            auto *manage = m_chatPanel->findChild<QPushButton *>("knowledgeManageLink");
            if (manage) manage->click();
            checkC(manage && m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Library &&
                   m_libraryPanel->currentSection() == "knowledge",
                   "Chat's Knowledge pane links to Models › Library › Knowledge");
            switchPanel(PanelHome);
            openSearchItem({"setting", "page:1", "Appearance", {}, {}});
            checkC(m_settingsWindow->isVisible(), "a setting found by search opens Settings");
            const auto articles = m_docsPanel->library().articles();
            if (!articles.isEmpty()) openSearchItem({"help", articles.first().id, articles.first().title, {}, {}});
            checkC(!articles.isEmpty() && m_stack->currentIndex() == PanelDocs, "a help article found by search opens Docs");
            openSearchItem({"command", "find-model", "Find a model", {}, {}});
            checkC(m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Discover,
                   "the Find a model command opens Models › Discover");
            m_searchIndex.setItems("adapter", {});
            switchPanel(PanelHome);
        }
        {
            // Chat header: the title's Rename and Delete use the same questions as Recents.
            ChatTree tree; tree.addChild(ChatTree::kRoot, "user", "Header menu check");
            const QString id = m_chatStore->create(); m_chatStore->save(id, tree);
            const auto askTitle = m_historyController->askTitle; const auto confirmDelete = m_historyController->confirmDelete;
            QString asked;
            m_historyController->askTitle = [&asked](const QString &current) { asked = current; return QStringLiteral("Renamed from the header"); };
            m_historyController->confirmDelete = [](const QString &) { return true; };
            switchPanel(PanelChat);
            m_chatPanel->openChat(id);
            auto *title = m_chatPanel->findChild<QPushButton *>("chatTitleMenu");
            auto trigger = [title](const QString &text) { if (title && title->menu()) for (auto *a : title->menu()->actions()) if (a->text() == text) { a->trigger(); return; } };
            trigger("Rename…");
            QString now; for (const auto &row : m_chatStore->list()) if (row.id == id) now = row.title;
            checkC(asked == "Header menu check" && now == "Renamed from the header" && title && title->toolTip() == now,
                   "the chat header's Rename asks for a name and renames the chat");
            trigger("Delete…");
            bool gone = true; for (const auto &row : m_chatStore->list()) gone = gone && row.id != id;
            checkC(gone && m_chatPanel->currentChatId().isEmpty(), "the chat header's Delete deletes the chat and leaves a blank one");
            m_historyController->askTitle = askTitle; m_historyController->confirmDelete = confirmDelete;
            if (m_blueprintPanel) {
                openSearchItem({"command", "run-workflow", "Run workflow…", {}, {}});
                checkC(m_stack->currentIndex() == PanelBlueprints && m_blueprintPanel->showingRunTab(),
                       "the Run workflow… command opens the Run tab in Blueprints");
                QStringList modes; for (auto *b : m_chatPanel->findChildren<QPushButton *>("conversationMode")) modes << b->text();
                checkC(modes == QStringList{"Chat", "Tool mode"}, "Chat offers Chat and Tool mode; workflows run from Blueprints");
                // A project opens from Recents and from search; a waiting run offers Review until it is on screen.
                // The list comes from the backend, which can still be starting: allow it as long as waitForBackend does.
                QString home;
                QElapsedTimer listing;
                for (listing.start(); home.isEmpty() && listing.elapsed() < 30000 && (!m_backend || m_backend->isRunning()); QCoreApplication::processEvents(QEventLoop::AllEvents, 20))
                    for (const auto &value : m_blueprintPreview->projects())
                        if (value.toObject()["builtin"] == "workflows") home = value.toObject()["id"].toString();
                switchPanel(PanelHome);
                emit m_history->itemOpenRequested("blueprint", home);
                checkC(!home.isEmpty() && m_stack->currentIndex() == PanelBlueprints && m_blueprintPreview->currentProject() == home,
                       "a project in Recents opens in Blueprints");
                switchPanel(PanelHome);
                m_blueprintPreview->setCurrentProject({});
                openSearchItem({"blueprint", "project:" + home, "My workflows", {}, {}});
                checkC(!home.isEmpty() && m_stack->currentIndex() == PanelBlueprints && m_blueprintPreview->currentProject() == home,
                       "a project found by search opens in Blueprints");
                switchPanel(PanelHome);
                emit m_blueprintActivity->approvalNeeded("selftest-run", "Invoice sorter");
                checkC(m_toast && m_toast->isVisible() && m_toastText->text() == "Invoice sorter needs approval to continue."
                       && m_toastAction->isVisible() && m_toastAction->text() == "Review",
                       "a run waiting for approval shows a notice with Review");
                openBlueprintRun("selftest-run");
                checkC(m_toast && !m_toast->isVisible(), "opening that run closes its notice");
                m_blueprintPanel->showLibrary();   // drops the made-up run before the service answers "not found"
                openDownloads();
                activateWindow();
                for (listing.restart(); !isActiveWindow() && listing.elapsed() < 3000;) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                emit m_blueprintActivity->approvalNeeded("selftest-run", "Invoice sorter");
                checkC(isActiveWindow() && m_toast && m_toast->isVisible(), "the notice also shows over Downloads");
                if (m_toast) m_toast->hide();
                m_downloadsWindow->reject();
                m_blueprintPanel->showLibrary();
            }
        }
        {
            // Help and docs (profile menu) and F1 open Docs; the sidebar has no Docs or Settings item.
            switchPanel(PanelChat);
            emit m_sidebar->profile()->helpRequested();
            const bool viaMenu = m_stack->currentIndex() == PanelDocs;
            switchPanel(PanelChat);
            QShortcut *f1 = nullptr;
            for (auto *shortcut : findChildren<QShortcut *>()) if (shortcut->key() == QKeySequence(Qt::Key_F1)) f1 = shortcut;
            if (f1) emit f1->activated();
            QStringList nav; for (auto *b : m_sidebar->findChildren<QPushButton *>("navBtn")) nav << b->property("label").toString();
            checkC(viaMenu && f1 && m_stack->currentIndex() == PanelDocs && !nav.contains("Docs") && !nav.contains("Settings"),
                   "Help and docs and F1 open Docs; the sidebar lists no Docs or Settings item");
        }
        checkC(findChild<QWidget *>("appStatusBar") && findChild<QWidget *>("appStatusBar")->isVisible() &&
               !findChild<QWidget *>("statusPill") && !findChild<QWidget *>("connectionStatus"),
               "the status bar replaces the connection pill");
        {
            QStringList titleText;
            auto *titleBar = findChild<QWidget *>("workspaceBar");
            for (auto *label : titleBar ? titleBar->findChildren<QLabel *>() : QList<QLabel *>()) titleText << label->text();
            checkC(!titleText.join(" ").contains("Intelligence, on your terms") && !titleText.join(" ").contains("LOCAL WORKSPACE") && titleBar,
                   "the title bar shows no tagline");
        }
        {
            // Back and forward walk the panels visited; both are off at the ends.
            auto *backButton = findChild<QPushButton *>("navBack");
            auto *forwardButton = findChild<QPushButton *>("navForward");
            switchPanel(PanelChat);
            switchPanel(PanelTraining);
            goBack();
            const bool backed = m_stack->currentIndex() == PanelChat && forwardButton && forwardButton->isEnabled();
            goForward();
            checkC(backButton && forwardButton && backed && m_stack->currentIndex() == PanelTraining && !forwardButton->isEnabled() &&
                   backButton->isEnabled(), "back and forward walk the panel history");
        }
        {
            // Tab from the search field reaches the model chip, then the window controls.
            auto *titleBar = findChild<QWidget *>("workspaceBar");
            auto *search = findChild<QWidget *>("globalSearch");
            auto *chip = findChild<QWidget *>("modelChip");
            QStringList order;
            for (QWidget *w = search; w && order.size() < 12; w = w->nextInFocusChain()) {
                if (w->focusPolicy() & Qt::TabFocus && !w->objectName().isEmpty() && titleBar && titleBar->isAncestorOf(w)) order << w->objectName();
                if (w->objectName() == "windowClose" || w->objectName() == "windowMaximize") break;
            }
            const int searchAt = order.indexOf("globalSearch"), chipAt = order.indexOf("modelChip");
            const int controlsAt = std::max(order.indexOf("windowMinimize"), order.indexOf("windowClose"));
#ifdef Q_OS_MACOS
            const bool controlsOk = true;
#else
            const bool controlsOk = controlsAt > chipAt;
#endif
            checkC(search && chip && searchAt == 0 && chipAt > searchAt && controlsOk,
                   qUtf8Printable("title bar is reachable by keyboard: " + order.join(" > ")));
        }

        {
            // SP3 in the real window: the open palette's card hangs just below the title-bar field, centred on it,
            // and the field's outline turns orange; Esc puts it back.
            auto *field = qobject_cast<SearchField *>(findChild<QWidget *>("globalSearch"));
            if (field) emit field->activated();
            QCoreApplication::processEvents();
            auto *card = m_searchPalette ? m_searchPalette->findChild<QFrame *>("searchPaletteCard") : nullptr;
            const QPoint fieldAt = field ? field->mapTo(this, QPoint(0, 0)) : QPoint(), cardAt = card ? card->mapTo(this, QPoint(0, 0)) : QPoint(-1, -1);
            const int gap = field ? cardAt.y() - (fieldAt.y() + field->height()) : -1;
            checkC(field && card && card->isVisible() && field->isOpen() && qAbs(2 * cardAt.x() + card->width() - 2 * fieldAt.x() - field->width()) <= 2 && gap >= 0 && gap <= 4,
                   qUtf8Printable(QString("SP3: in the window the search card drops below the field, centred on it (card %1,%2; field %3,%4)")
                                      .arg(cardAt.x()).arg(cardAt.y()).arg(fieldAt.x()).arg(fieldAt.y())));
            if (m_searchPalette) m_searchPalette->close();
            checkC(field && !field->isOpen(), "SP3: closing the search clears the field's focus outline");
        }
        {
            // T1, B1: the title bar and the status bar span the window; the sidebar sits between them.
            auto *titleBar = findChild<QWidget *>("workspaceBar");
            auto *status = findChild<QWidget *>("appStatusBar");
            auto *root = centralWidget();
            auto at = [this](QWidget *w) { return QRect(w->mapTo(this, QPoint(0, 0)), w->size()); };
            checkC(titleBar && status && at(titleBar).x() == 0 && titleBar->width() == root->width() &&
                   at(status).x() == 0 && status->width() == root->width() &&
                   at(m_sidebar).top() >= at(titleBar).bottom() && at(m_sidebar).bottom() < at(status).top(),
                   "T1/B1: title bar and status bar span the window; the sidebar sits between them");
            // T2: logo, wordmark, sidebar toggle, back, forward from the left.
            QList<QWidget *> cluster;
            for (const char *name : {"titleLogo", "titleWordmark", "sidebarToggle", "navBack", "navForward"})
                cluster << (titleBar ? titleBar->findChild<QWidget *>(name) : nullptr);
            bool ordered = !cluster.contains(nullptr);
            for (int i = 0; ordered && i + 1 < cluster.size(); ++i) ordered = at(cluster[i]).right() < at(cluster[i + 1]).left();
            auto *wordmark = titleBar ? titleBar->findChild<QLabel *>("titleWordmark") : nullptr;
            checkC(ordered && wordmark && wordmark->text() == "Magnite Space" && wordmark->width() >= wordmark->sizeHint().width() && cluster[0]->width() <= 24 &&
                   at(cluster[2]).right() <= at(m_sidebar).right() + 8,
                   "T2: logo, the whole Magnite Space name, sidebar toggle, back and forward lead the title bar; the toggle ends over the sidebar");
#ifndef Q_OS_MACOS
            // T6: a short vertical divider between the model chip and the window controls.
            QWidget *divider = nullptr;
            for (auto *w : findChildren<QWidget *>("hairline")) if (w->property("titleControlsDivider").toBool()) divider = w;
            auto *chip = findChild<QWidget *>("modelChip");
            auto *minimize = findChild<QWidget *>("windowMinimize");
            bool inked = false;
            if (divider && titleBar) {
                const QImage bar = titleBar->grab().toImage();
                const qreal dpr = bar.devicePixelRatio();
                const QPoint mid = divider->mapTo(titleBar, QPoint(0, divider->height() / 2));
                const QColor line = bar.pixelColor(qRound(mid.x() * dpr), qRound(mid.y() * dpr));
                const QColor back = bar.pixelColor(qRound((mid.x() + 4) * dpr), qRound(mid.y() * dpr));
                const QColor want(Theme::divider());
                inked = qAbs(line.red() - want.red()) + qAbs(line.green() - want.green()) + qAbs(line.blue() - want.blue()) <= 24 && line != back;
            }
            checkC(divider && chip && minimize && divider->width() == 1 && at(divider).left() > at(chip).right() &&
                   at(divider).right() < at(minimize).left() && inked, "T6: a visible divider sits between the model chip and the window controls");
#endif
        }
        // Overview shortcuts are native buttons: keyboard activation must navigate.
        const auto tiles = m_modelsPanel->findChildren<OverviewTile *>();
        checkC(tiles.size() == 4, "four accessible overview shortcuts");
        for (auto *tile : tiles) {
            switchPanel(PanelModels);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
            QApplication::sendEvent(tile, &press);
            QApplication::sendEvent(tile, &release);
            // Tiles: 1 Training, 2 Knowledge (Chat's drawer), 3 Adapters (Models › Library), 4 Chat.
            const int expected = tile->panel() == 1 ? PanelTraining : tile->panel() == 3 ? PanelModels : PanelChat;
            checkC(m_stack->currentIndex() == expected, "Space activates overview shortcut");
        }
        switchPanel(PanelChat);
        QMetaObject::invokeMethod(m_chatPanel, "onClearChat", Qt::DirectConnection);
        auto *emptyChat = m_chatPanel->findChild<QLabel *>("emptyConversation");
        checkC(emptyChat && emptyChat->isVisibleTo(m_chatPanel), "clearing chat restores empty guidance");

        auto *composer = m_chatPanel->findChild<QPlainTextEdit *>("chatInput");
        composer->setPlainText("First line");
        auto cursor = composer->textCursor();
        cursor.movePosition(QTextCursor::End);
        composer->setTextCursor(cursor);
        QKeyEvent newline(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier, "\n");
        QApplication::sendEvent(composer, &newline);
        checkC(composer->toPlainText() == "First line\n", "Shift+Enter inserts composer newline");
        composer->clear();
        QKeyEvent send(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\n");
        QApplication::sendEvent(composer, &send);
        checkC(composer->toPlainText().isEmpty(), "Enter does not insert composer newline");
        auto *chatSettings = m_chatPanel->findChild<QWidget *>("chatSettings");
        auto *settingsToggle = m_chatPanel->findChild<QPushButton *>("chatSettingsButton");
        checkC(chatSettings->isHidden(), "chat model settings collapsed by default");
        settingsToggle->click();
        checkC(!chatSettings->isHidden(), "chat model settings expand");
        settingsToggle->click();
        QWidget bubbleHost;
        bubbleHost.resize(700, 400);
        ChatBubble oneLine(ChatBubble::Assistant, "First line", &bubbleHost);
        ChatBubble twoLines(ChatBubble::Assistant, "First line\nSecond line", &bubbleHost);
        checkC(twoLines.height() > oneLine.height(), "chat bubbles respect explicit newlines");

        // Exercise every panel by switching to it; Settings (last) opens as a window over Docs.
        for (int i = 0; i < PanelCount; ++i) {
            switchPanel(i);
        }
        checkC(m_settingsWindow->isVisible() && m_stack->currentIndex()==PanelDocs, "settings opens as a window above the current workspace");
        checkC((m_blueprintPanel != nullptr) == Features::blueprintsAndTools, "Blueprints exist only when the build profile enables them");
        checkC(m_stack->count() == PanelCount-1, "six workspace slots (Home, Chat, Models, Training, Blueprints, Docs) plus the Settings window");
        {
            // Models hosts Library and Discover; Downloads is a window that any move to a workspace closes.
            emit m_modelsWorkspace->downloadsRequested();
            const bool downloadsOpen = m_downloadsWindow->isVisible();
            auto *focused = qobject_cast<QPushButton *>(focusWidget());
            checkC(m_downloadsWindow->isAncestorOf(focusWidget()) && !(focused && focused->text() == "Clear history"),
                   "Downloads takes the focus when it opens, but not on Clear history");
            switchPanel(PanelChat);
            checkC(downloadsOpen && !m_downloadsWindow->isVisible(), "Models' Downloads button opens the Downloads window, and moving on closes it");
            // A Library name opens the dataset's page in Discover, and Back returns to the Library.
            emit m_libraryPanel->openDatasetRequested("selftest/dataset");
            const bool datasetPage = m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Discover &&
                                     m_modelHubPanel->datasetView()->showingDetails();
            m_modelHubPanel->datasetView()->backToList();
            checkC(datasetPage && m_modelsWorkspace->currentTab() == ModelsTab::Library, "a Library dataset opens in Discover, and Back returns to the Library");
            m_modelHubPanel->showModels();
            switchPanel(PanelChat);
            emit m_downloads->finished("selftest/finished-model", true, QString());
            if (m_toastCallback) m_toastCallback();
            checkC(m_stack->currentIndex() == PanelModels && m_modelsWorkspace->currentTab() == ModelsTab::Discover,
                   "a finished download's Open goes to Models › Discover");
            QStringList nav; for (auto *b : m_sidebar->findChildren<QPushButton *>("navBtn")) nav << b->property("label").toString();
            const QStringList expected = Features::blueprintsAndTools ? QStringList{"Home", "Chat", "Models", "Training", "Blueprints"}
                                                                      : QStringList{"Home", "Chat", "Models", "Training"};
            checkC(nav == expected, qUtf8Printable("the sidebar lists Home, Chat, Models, Training, Blueprints: " + nav.join(", ")));
        }
        switchPanel(PanelDocs);
        checkC(m_docsPanel->openArticle("model-learning"), "Docs opens a bundled reference in the real workspace");
        const bool sidebarCollapsed=m_sidebar->isCollapsed();
        m_docsPanel->setFocusMode(true);
        checkC(m_sidebar->isHidden(), "Docs focus mode hides the app sidebar");
        switchPanel(PanelModels);
        checkC(!m_sidebar->isHidden() && m_sidebar->isCollapsed()==sidebarCollapsed, "leaving Docs restores the sidebar preference");
        switchPanel(PanelDocs);
        m_docsPanel->setFocusMode(false);
        checkC(!m_sidebar->isHidden(), "leaving focus mode restores the app sidebar");


        // Task 6.1: every link to a run opens Training with that run selected (no separate run page).
        {
            const auto opensRun = [this](const QString &id) {
                return m_stack->currentIndex() == PanelTraining && m_workspacePages->currentWidget() == m_stack &&
                       m_trainingPanel->requestedRunId() == id;
            };
            switchPanel(PanelHome);
            openTrainingRun("selftest-run-a");
            checkC(opensRun("selftest-run-a"), "a run link opens Training on that run");
            switchPanel(PanelHome);
            if (auto *home = qobject_cast<HomePanel *>(m_stack->widget(PanelHome))) emit home->openRunRequested("selftest-run-b");
            checkC(opensRun("selftest-run-b"), "Home's Continue card opens its run in Training");
            openModels(ModelsTab::Library, "adapters");
            emit m_libraryPanel->runDetailsRequested("selftest-run-c");
            checkC(opensRun("selftest-run-c"), "an adapter's View run selects its run in Training");
            switchPanel(PanelHome);
            emit m_statusBar->itemActivated("training", "training:selftest-run-d");
            checkC(opensRun("selftest-run-d"), "the status bar's training item opens that run");
            switchPanel(PanelHome);
            openSearchItem({"run", "selftest-run-e", "selftest-run-e", {}, {}});
            checkC(opensRun("selftest-run-e"), "a search result for a run opens that run");
            switchPanel(PanelHome);
            emit m_history->itemOpenRequested("run", "selftest-run-f");
            checkC(opensRun("selftest-run-f"), "a run in Recents opens that run");
            // Recents marks only what the open workspace shows.
            checkC(m_history->shownKind() == "run", "on Training, Recents marks the run, not a chat");
            switchPanel(PanelChat);
            checkC(m_history->shownKind() == "chat", "on Chat, Recents marks the open chat");
            switchPanel(PanelModels);
            checkC(m_history->shownKind().isEmpty(), "on Models, Recents marks nothing");
            if (m_blueprintPanel) {
                switchPanel(PanelBlueprints);
                checkC(m_history->shownKind() == "blueprint", "on Blueprints, Recents marks the project, not a chat");
            }
            switchPanel(PanelTraining);
            switchPanel(PanelSettings);
            checkC(m_settingsWindow->isVisible() && m_stack->currentIndex() == PanelTraining, "Settings opens over the run without leaving Training");
        }

        // The collapsed sidebar keeps the new conversation action available.
        {
            const SidebarState storedSidebar = SidebarState::load();
            m_sidebar->setAnimationsEnabled(false);
            m_sidebar->setCollapsed(false);   // start from expanded whatever was stored
            auto *toggle = findChild<QPushButton *>("sidebarToggle");
            auto *plus = m_sidebar->findChild<QPushButton *>("sidebarNewChat");
            auto *listNew = m_history->findChild<QPushButton *>("historyNew");
            checkC(toggle && plus && listNew && m_sidebar->width() == SidebarState::kExpandedWidth, "sidebar: the real window has the toggle, the + and the New chat row");
            if (toggle && plus && listNew) {
                toggle->click();
                checkC(m_sidebar->isCollapsed() && m_sidebar->width() == 52, "sidebar: the toggle collapses the real menu to 52px");
                switchPanel(PanelChat);
                checkC(plus->isVisibleTo(m_sidebar) && !m_history->isVisibleTo(m_sidebar), "sidebar: collapsed shows the + and hides the conversation list");
                emit m_chatPanel->busyChanged(true);
                checkC(!plus->isEnabled() && !listNew->isEnabled(), "sidebar: a busy chat turns off the + and the New chat row");
                emit m_chatPanel->busyChanged(false);
                checkC(plus->isEnabled() && listNew->isEnabled(), "sidebar: an idle chat turns them back on");
                int asked = 0;
                const auto spy = connect(m_history, &ChatHistoryList::newChatRequested, this, [&asked]() { ++asked; });
                plus->click();
                disconnect(spy);
                checkC(asked == 1, "sidebar: the + sends the same new-chat request as the list's New chat row");
                checkC(m_chatPanel->currentChatId().isEmpty(), "sidebar: the + leaves a blank new chat");
                toggle->click();
                checkC(!m_sidebar->isCollapsed() && m_sidebar->width() == SidebarState::kExpandedWidth && m_history->isVisibleTo(m_sidebar), "sidebar: the toggle brings the real menu back");
            }
            storedSidebar.save();   // leave the user's stored choice as it was
            switchPanel(PanelSettings);
        }

        ragParamsChecks(checkC);
        openKnowledge();
        auto *drawer = m_chatPanel->findChild<QWidget *>("conversationKnowledge");
        auto *knowledgeToggle = m_chatPanel->findChild<QPushButton *>("conversationKnowledgeToggle");
        checkC(m_stack->currentIndex() == PanelChat && drawer && drawer->isVisibleTo(m_chatPanel),
               "Knowledge opens inside Conversation");
        settingsToggle->click();
        checkC(chatSettings->isVisibleTo(m_chatPanel) && drawer && !drawer->isVisibleTo(m_chatPanel),
               "Model settings replaces the Knowledge drawer");
        if (knowledgeToggle) knowledgeToggle->click();
        checkC(drawer && drawer->isVisibleTo(m_chatPanel) && !chatSettings->isVisibleTo(m_chatPanel),
               "Knowledge replaces the Model settings drawer");
        if (knowledgeToggle) knowledgeToggle->click();
        checkC(drawer && !drawer->isVisibleTo(m_chatPanel), "Knowledge can be closed while keeping Conversation open");
        // Rewritten (Phase 4): Home carries the welcome; an empty chat keeps its greeting, without the logo.
        auto *logo = m_chatPanel->findChild<QWidget *>("conversationLogo");
        checkC(!(logo && logo->isVisibleTo(m_chatPanel)) && emptyChat && emptyChat->isVisibleTo(m_chatPanel),
               "a new chat shows its greeting without the logo");
        switchPanel(PanelSettings);

        // Settings round-trips.
        const QList<BasePanel*> panels = {
            m_modelsPanel, m_trainingPanel, m_ragPanel, m_chatPanel};
        for (BasePanel *p : panels) {
            if (!p) continue;
            const QString before = p->settingsJson();
            p->applySettingsJson(before);
            checkC(p->settingsJson() == before,
                   QString("settings round-trip (%1)").arg(p->title()).toUtf8().constData());
        }

        // Persist and reload: values must survive savePanelSettings -> QSettings.
        {
            QSettings s;
            savePanelSettings();
            s.sync();
            bool allPersist = true;
            for (const auto *panel : panels)
                allPersist = allPersist && s.contains("panels/" + panel->title());
            checkC(allPersist, "settings persisted to QSettings");
        }

        // Backend IPC check: GET /models should return 200 once connected.
        // Phase selftests (training/adapter/pull/inference) depend on the
        // backend being up, so they wait for readiness first.
        auto beginIpcStage = [this, failCount, finish]() {
            m_backendClient->get("/models", [this, failCount, finish](int status, const QJsonDocument &doc) {
                fprintf(stderr, "[selftest] %s GET /models status=%d, count=%d\n",
                        status == 200 ? "ok:" : "FAIL:",
                        status, static_cast<int>(doc.array().size()));
                if (status != 200) ++(*failCount);

                // Inference status check
                m_backendClient->get("/inference/status", [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    fprintf(stderr, "[selftest] %s GET /inference/status status=%d, engine=%s\n",
                            s2 == 200 ? "ok:" : "FAIL:",
                            s2, qUtf8Printable(d2.object().value("engine").toObject().value("name").toString()));
                    if (s2 != 200) ++(*failCount);

                    if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_TRAINING")) {
                        trainingSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_ADAPTER")) {
                        adapterSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_PULL")) {
                        pullModelSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_INFERENCE")) {
                        inferenceSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_RAG")) {
                        ragSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_TOOLMODE")) {
                        toolModeSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_RESTART")) {
                        restartSelfTest(failCount, finish);
                    } else if (qEnvironmentVariableIsSet("MAGNITE_SELFTEST_ATTACH")) {
                        attachmentSelfTest(failCount, finish);
                    } else {
                        chatErrorSelfTest(failCount, finish);
                    }
                });
            });
        };

        waitForBackend(failCount, finish, beginIpcStage);
    });
}

void MainWindow::chatErrorSelfTest(std::shared_ptr<int> failures,
                                  std::function<void()> finish, int scenario) {
    if (scenario == 4) { finish(); return; }
    auto *probe = new ChatPanel(this);
    probe->hide();
    auto *server = new QTcpServer(probe);
    if (!server->listen(QHostAddress::LocalHost, 0)) {
        ++*failures;
        probe->deleteLater();
        finish();
        return;
    }
    connect(server, &QTcpServer::newConnection, probe, [server, scenario, probe]() {
        while (auto *socket = server->nextPendingConnection()) {
            auto data = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, probe, [socket, data, scenario]() {
                data->append(socket->readAll());
                if (!data->contains("\r\n\r\n") || socket->property("answered").toBool()) return;
                socket->setProperty("answered", true);
                const bool chat = data->startsWith("POST /inference/chat ");
                if (chat && scenario == 2) { socket->abort(); return; }
                QByteArray body = data->startsWith("GET /models ") ? "[]" : "{}";
                if (data->startsWith("GET /inference/status "))
                    body = R"({"engine":{"description":"Fixture"},"loaded_model":"fixture"})";
                QByteArray status = "200 OK";
                QByteArray type = "application/json";
                if (chat) {
                    if (scenario == 1) { status = "400 Bad Request"; body = "{\"detail\":\"audit HTTP failure\"}"; }
                    else {
                        type = "text/event-stream";
                        body = scenario == 0 ? "data: {\"error\":\"audit SSE failure\"}\n\n"
                                             : "data: {\"delta\":\"partial\"}\n\n";
                    }
                }
                socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type +
                              "\r\nContent-Length: " + QByteArray::number(body.size()) +
                              "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
    auto *client = new BackendClient(probe);
    client->setBaseUrl(QString("http://127.0.0.1:%1").arg(server->serverPort()));
    probe->setBackendClient(client);
    QTimer::singleShot(150, probe, [this, probe, failures, finish, scenario]() {
        probe->findChild<QPlainTextEdit *>("chatInput")->setPlainText("audit question");
        QMetaObject::invokeMethod(probe, "onSend");
        auto *timer = new QTimer(probe);
        auto attempts = std::make_shared<int>(0);
        connect(timer, &QTimer::timeout, probe, [this, probe, timer, attempts, failures, finish, scenario]() {
            const QString status = probe->findChild<QLabel *>("statusLabel")->text();
            auto *send = probe->findChild<QPushButton *>("primaryBtn");
            const bool ready = probe->findChild<QWidget *>("chatActivity")->isHidden() && status.startsWith("Generation ") && status != "Generating…";
            if (!ready && ++*attempts < 100) return;
            timer->stop();
            const bool visible = scenario == 0 ? status.contains("audit SSE failure") :
                                 scenario == 1 ? status.contains("audit HTTP failure") :
                                 scenario == 3 ? status.contains("unexpectedly") : status.contains("error");
            const bool activityStopped = probe->findChild<QWidget *>("chatActivity")->isHidden()
                && send->accessibleName() == QStringLiteral("Send");
            probe->findChild<QPlainTextEdit *>("chatInput")->setPlainText("Retry message");
            const bool ok = ready && visible && activityStopped && send->isEnabled();
            if (!ok) ++*failures;
            fprintf(stderr, "[selftest] %s chat error recovery scenario %d: %s\n",
                    ok ? "ok:" : "FAIL:", scenario, qUtf8Printable(status));
            probe->deleteLater();
            chatErrorSelfTest(failures, finish, scenario + 1);
        });
        timer->start(25);
    });
}

void MainWindow::waitForBackend(std::shared_ptr<int> failCount,
                                std::function<void()> finish,
                                std::function<void()> proceed, int attempt) {
    if (m_backendClient && m_backendClient->isReady()) {
        proceed();
        return;
    }
    if (m_backend && !m_backend->isRunning()) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: backend process died during startup\n");
        finish();
        return;
    }
    if (attempt > 60) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: backend never became ready (timeout)\n");
        proceed();
        return;
    }
    QTimer::singleShot(500, this,
        [this, failCount, finish, proceed, attempt]() {
            waitForBackend(failCount, finish, proceed, attempt + 1);
        });
}

void MainWindow::pullModelSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    QJsonObject body;
    body["ref"] = "sshleifer/tiny-gpt2";
    body["source"] = "huggingface";
    m_backendClient->post("/models/pull", body,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 202 || !doc.object().contains("id")) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull start (status=%d)\n", status);
                finish();
                return;
            }
            const QString jobId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: pull started job=%s\n",
                    qUtf8Printable(jobId));
            pollPullSelfTest(jobId, 0, failCount, finish);
        });
}

void MainWindow::pollPullSelfTest(const QString &jobId, int attempts,
                                  std::shared_ptr<int> failCount,
                                  std::function<void()> finish) {
    m_backendClient->get("/models/pull/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] pull %s: %s\n",
                    qUtf8Printable(jobStatus), qUtf8Printable(job["message"].toString()));
            if (jobStatus == "done") {
                m_backendClient->get("/models", [failCount, finish](int s, const QJsonDocument &d) {
                    const bool ok = (s == 200 && !d.array().isEmpty());
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s pull e2e: models now registered=%d\n",
                            ok ? "ok:" : "FAIL:", static_cast<int>(d.array().size()));
                    finish();
                });
            } else if (jobStatus == "error") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull job error: %s\n",
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (attempts > 120) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: pull timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollPullSelfTest(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::restartSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    // "Restart now" for runtime changes: the same app, a new backend process with a new access key.
    auto check = [failCount](bool ok, const char *name) {
        if (!ok) ++(*failCount);
        fprintf(stderr, "[selftest] %s %s\n", ok ? "ok:" : "FAIL:", name);
    };
    const QString token = m_backend->apiToken();
    auto crashes = std::make_shared<int>(0);
    auto *watch = new QObject(this);
    connect(m_backend, &BackendManager::restarting, watch, [crashes](int, int) { ++*crashes; });
    connect(m_backend, &BackendManager::errorOccurred, watch, [crashes](QProcess::ProcessError) { ++*crashes; });
    auto *deadline = new QTimer(watch);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, watch, [watch, check, finish] {
        watch->deleteLater();
        check(false, "the local service came back within 90 seconds");
        finish();
    });
    deadline->start(90000);
    connect(m_backend, &BackendManager::started, watch, [this, watch, check, finish, token, crashes] {
        watch->deleteLater();
        check(m_backend->apiToken() != token, "Restart now starts a new backend process");
        check(*crashes == 0, "a requested restart is not treated as a crash");
        QTimer::singleShot(0, this, [this, check, finish] {
            check(m_backendClient->isReady() && m_appState->backend() == AppState::Backend::Ready,
                  "the app reconnects after the restart");
            m_backendClient->get("/system/capabilities", [check, finish](int status, const QJsonDocument &) {
                check(status == 200, "requests work with the new access key");
                finish();
            });
        });
    });
    restartBackendForRuntime();
}

void MainWindow::inferenceSelfTest(std::shared_ptr<int> failCount,
                                   std::function<void()> finish) {
    // Load a tiny GGUF repo through the real /inference/load path, then
    // stream a chat through BackendClient::streamPost and count the deltas.
    const QString ref = qEnvironmentVariable("MAGNITE_SELFTEST_INFERENCE_MODEL",
        "aladar/tiny-random-LlamaForCausalLM-GGUF");
    QJsonObject body;
    body["model"] = ref;
    body["engine"] = "llamacpp";

    m_backendClient->post("/inference/load", body,
        [this, failCount, finish](int loadStatus, const QJsonDocument &doc) {
            if (loadStatus != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: inference load (status=%d, %s)\n",
                        loadStatus, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            fprintf(stderr, "[selftest] ok: inference load engine=%s\n",
                    qUtf8Printable(doc.object()["engine"].toObject()["name"].toString()));

            QJsonObject chatBody;
            chatBody["messages"] = QJsonArray{
                QJsonObject{{"role", "user"}, {"content", "Hello"}}};
            chatBody["max_tokens"] = 8;
            chatBody["temperature"] = 0.7;

            int *deltaCount = new int(0);
            m_backendClient->streamPost("/inference/chat", chatBody,
                [deltaCount](const QJsonObject &event) {
                    if (event.contains("delta")) ++(*deltaCount);
                },
                [this, failCount, finish, deltaCount](int streamStatus) {
                    const int dc = *deltaCount;
                    delete deltaCount;
                    const bool ok = (streamStatus == 200 && dc > 0);
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s inference e2e: status=%d, deltas=%d\n",
                            ok ? "ok:" : "FAIL:", streamStatus, dc);
                    m_backendClient->post("/inference/unload", QJsonObject(),
                        [this, failCount, finish](int s, const QJsonDocument &) {
                            if (s != 200) ++(*failCount);
                            fprintf(stderr, "[selftest] %s inference unload\n",
                                    s == 200 ? "ok:" : "FAIL:");
                            finish();
                        });
                });
        });
}

void MainWindow::attachmentSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    const QString model = qEnvironmentVariable("MAGNITE_SELFTEST_ATTACH_MODEL", "HuggingFaceTB/SmolLM2-135M-Instruct");
    const QString engine = qEnvironmentVariable("MAGNITE_SELFTEST_ATTACH_ENGINE", "torch");
    const QString digits = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
    const QString codeword = "MAGNOLIA-" + digits;
    // Two files, as a person would attach them: Markdown notes, and a PDF that holds the codeword.
    const QString notesPath = QDir::temp().filePath(QString("magnite-selftest-agenda-%1.md").arg(digits));
    const QString path = QDir::temp().filePath(QString("magnite-selftest-minutes-%1.pdf").arg(digits));
    QFile notes(notesPath);
    if (!notes.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write attachment files\n");
        finish();
        return;
    }
    notes.write("# Agenda\n\n- Budget review\n- Hiring plan\n");
    notes.close();
    {
        QPdfWriter pdf(path);
        QPainter painter(&pdf);
        painter.setFont(QFont("Helvetica", 12));
        painter.drawText(QRect(0, 0, pdf.width(), pdf.height() / 4), Qt::TextWordWrap,
                         QString("Meeting minutes, 2 December. The secret codeword is %1. Nothing else was decided.").arg(codeword));
    }
    // Ends the test: unloads the model, removes the file and the probe panel.
    auto done = [this, failCount, finish, path, notesPath](ChatPanel *probe) {
        QFile::remove(path);
        QFile::remove(notesPath);
        if (probe) probe->deleteLater();
        m_backendClient->post("/inference/unload", QJsonObject(), [failCount, finish](int s, const QJsonDocument &) {
            if (s != 200) ++(*failCount);
            fprintf(stderr, "[selftest] %s attachment unload\n", s == 200 ? "ok:" : "FAIL:");
            finish();
        });
    };
    // Calls `next(true)` once `ready` holds, or `next(false)` after `timeoutMs`.
    auto poll = std::make_shared<std::function<void(std::function<bool()>, int, std::function<void(bool)>)>>();
    *poll = [this, poll](std::function<bool()> ready, int timeoutMs, std::function<void(bool)> next) {
        if (ready()) { next(true); return; }
        if (timeoutMs <= 0) { next(false); return; }
        QTimer::singleShot(200, this, [poll, ready, timeoutMs, next] { (*poll)(ready, timeoutMs - 200, next); });
    };

    m_backendClient->post("/inference/load", QJsonObject{{"model", model}, {"engine", engine}},
        [this, failCount, model, codeword, digits, path, notesPath, done, poll](int loadStatus, const QJsonDocument &doc) {
            if (loadStatus != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: attachment model load %s (status=%d, %s)\n", qUtf8Printable(model),
                        loadStatus, qUtf8Printable(doc.object()["detail"].toString()));
                done(nullptr);
                return;
            }
            fprintf(stderr, "[selftest] ok: attachment model loaded %s\n", qUtf8Printable(model));
            auto *probe = new ChatPanel(this);
            probe->setAttribute(Qt::WA_DontShowOnScreen);
            probe->resize(1000, 700);
            probe->setBackendClient(m_backendClient);
            probe->show();
            probe->refreshEngineStatus();
            if (auto *temperature = probe->findChild<QDoubleSpinBox *>()) temperature->setValue(0.0);
            auto *tray = probe->findChild<AttachmentTray *>();
            auto *input = probe->findChild<QPlainTextEdit *>("chatInput");
            auto *send = probe->findChild<QPushButton *>("primaryBtn");
            if (!tray || !input || !send) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: chat composer pieces missing\n");
                done(probe);
                return;
            }
            tray->addPaths({notesPath, path});
            (*poll)([tray] { return !tray->busy(); }, 30000, [=](bool read) {
                const auto files = tray->attachments();
                const bool attached = read && files.size() == 2 && files.last().kind == "pdf" && files.last().text.contains(codeword)
                                      && files.first().kind == "md";
                if (!attached) ++(*failCount);
                fprintf(stderr, "[selftest] %s attachment extracted (%d file(s), %d tokens)\n", attached ? "ok:" : "FAIL:",
                        int(files.size()), files.isEmpty() ? 0 : files.last().tokens);
                if (!attached) { done(probe); return; }
                input->setPlainText("What is the secret codeword in the meeting minutes? Reply with the codeword only.");
                (*poll)([send] { return send->isEnabled(); }, 15000, [=](bool enabled) {
                    if (!enabled) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: Send never enabled\n");
                        done(probe);
                        return;
                    }
                    send->click();
                    auto reply = [probe] {
                        QString text;
                        for (auto *bubble : probe->findChildren<ChatBubble *>())
                            if (bubble->role() == ChatBubble::Assistant) text = bubble->answerText();
                        return text;
                    };
                    (*poll)([probe, reply] { return !probe->isBusy() && !reply().isEmpty(); }, 180000, [=](bool finished) {
                        const QString answer = reply();
                        const bool ok = finished && answer.contains(digits);
                        if (!ok) ++(*failCount);
                        fprintf(stderr, "[selftest] %s attachment reached the model: reply=\"%s\" (codeword %s)\n",
                                ok ? "ok:" : "FAIL:", qUtf8Printable(answer.left(200).simplified()), qUtf8Printable(codeword));
                        done(probe);
                    });
                });
            });
        });
}

void MainWindow::trainingSelfTest(std::shared_ptr<int> failCount,
                                  std::function<void()> finish) {
    // Write a tiny JSONL dataset, ingest it, then run a 3-step QLoRA job and
    // confirm the adapter gets registered via GET /adapters.
    const QString path = QDir::temp().filePath("magnite-selftest-train.jsonl");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write training dataset\n");
        finish();
        return;
    }
    const char *const lines[] = {
        R"({"text":"The quick brown fox jumps over the lazy dog."})",
        R"({"text":"Magnite Space trains local language models efficiently."})",
        R"({"text":"LoRA adapters are small and composable."})",
        R"({"text":"Quantum entanglement links distant particles."})",
        R"({"text":"The train station is north of the river."})",
        R"({"text":"Fine-tuning improves model behavior on new data."})",
    };
    for (const char *line : lines) {
        f.write(line);
        f.write("\n", 1);
    }
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/datasets/ingest", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: ingest dataset (status=%d)\n", status);
                finish();
                return;
            }
            const QString datasetId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: ingested dataset %s\n",
                    qUtf8Printable(datasetId));

            QJsonObject body;
            body["base_model"] = "sshleifer/tiny-gpt2";
            body["dataset_id"] = datasetId;
            body["name"] = "selftest-adapter";
            body["rank"] = 4;
            body["alpha"] = 8;
            body["target_modules"] = "all-linear";
            body["epochs"] = 3;
            body["max_steps"] = 3;
            body["learning_rate"] = 2e-4;
            body["batch_size"] = 1;
            body["warmup_ratio"] = 0.03;
            body["max_length"] = 64;

            withSelfTestQuantization(body, [this, failCount, finish](const QJsonObject &request) {
            m_backendClient->post("/training/start", request,
                [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    if (s2 != 202) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: training start (status=%d)\n", s2);
                        finish();
                        return;
                    }
                    const QString jobId = d2.object()["id"].toString();
                    fprintf(stderr, "[selftest] ok: training started job=%s\n",
                            qUtf8Printable(jobId));
                    pollTrainingSelfTest(jobId, 0, failCount, finish);
                });
            });
        });
}

// QLoRA where the backend can run it (bitsandbytes on Linux), plain LoRA elsewhere.
void MainWindow::withSelfTestQuantization(QJsonObject body,
                                          std::function<void(const QJsonObject &)> next) {
    m_backendClient->get("/training/capabilities",
        [body, next](int status, const QJsonDocument &caps) mutable {
            const bool qlora = status != 200 || caps.object()["quantization"].toBool(true);
            body["quantization"] = qlora ? "4bit" : "none";
            fprintf(stderr, "[selftest] ok: training quantization=%s\n",
                    qUtf8Printable(body["quantization"].toString()));
            next(body);
        });
}

void MainWindow::pollTrainingSelfTest(const QString &jobId, int attempts,
                                      std::shared_ptr<int> failCount,
                                      std::function<void()> finish) {
    m_backendClient->get("/training/status/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] train %s: %s (step %lld/%lld)\n",
                    qUtf8Printable(jobStatus),
                    qUtf8Printable(job["message"].toString()),
                    job["current_step"].toVariant().toLongLong(),
                    job["total_steps"].toVariant().toLongLong());
            if (jobStatus == "done") {
                m_backendClient->get("/adapters",
                    [this, jobId, failCount, finish](int s, const QJsonDocument &d) {
                        bool found = false;
                        if (s == 200) {
                            for (const auto &v : d.array()) {
                                if (v.toObject()["training_job_id"].toString() == jobId)
                                    found = true;
                            }
                        }
                        if (!found) ++(*failCount);
                        fprintf(stderr, "[selftest] %s training e2e: adapter registered for job\n",
                                found ? "ok:" : "FAIL:");
                        finish();
                    });
            } else if (jobStatus == "error") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training job error: %s\n",
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (jobStatus == "cancelled") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training job cancelled unexpectedly\n");
                finish();
            } else if (attempts > 240) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: training timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollTrainingSelfTest(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::adapterSelfTest(std::shared_ptr<int> failCount,
                                 std::function<void()> finish) {
    // End-to-end Phase 5: train a tiny QLoRA adapter, activate it for
    // inference (torch/PEFT engine), stream a chat through it, then clear it.
    const QString path = QDir::temp().filePath("magnite-selftest-adapter.jsonl");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write adapter dataset\n");
        finish();
        return;
    }
    const char *const lines[] = {
        R"({"instruction":"Introduce Magnite Space","output":"Magnite Space is a local LLM workstation."})",
        R"({"instruction":"What is QLoRA?","output":"A memory-efficient way to fine-tune large models."})",
        R"({"instruction":"Define an adapter","output":"A small trainable module layered on a frozen base."})",
        R"({"instruction":"Name a reptile","output":"A crocodile basks beside the river."})",
        R"({"instruction":"Pick a color","output":"Teal feels calm and precise."})",
        R"({"instruction":"Sum one and two","output":"One plus two equals three."})",
    };
    for (const char *line : lines) {
        f.write(line);
        f.write("\n", 1);
    }
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/datasets/ingest", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: ingest adapter dataset (status=%d)\n", status);
                finish();
                return;
            }
            const QString datasetId = doc.object()["id"].toString();
            fprintf(stderr, "[selftest] ok: ingested adapter dataset %s\n",
                    qUtf8Printable(datasetId));

            QJsonObject body;
            body["base_model"] = "sshleifer/tiny-gpt2";
            body["dataset_id"] = datasetId;
            body["name"] = "selftest-activate";
            body["rank"] = 4;
            body["alpha"] = 8;
            body["target_modules"] = "all-linear";
            body["epochs"] = 3;
            body["max_steps"] = 3;
            body["learning_rate"] = 2e-4;
            body["batch_size"] = 1;
            body["warmup_ratio"] = 0.03;
            body["max_length"] = 64;

            withSelfTestQuantization(body, [this, failCount, finish](const QJsonObject &request) {
            m_backendClient->post("/training/start", request,
                [this, failCount, finish](int s2, const QJsonDocument &d2) {
                    if (s2 != 202) {
                        ++(*failCount);
                        fprintf(stderr, "[selftest] FAIL: adapter training start (status=%d)\n", s2);
                        finish();
                        return;
                    }
                    const QString jobId = d2.object()["id"].toString();
                    fprintf(stderr, "[selftest] ok: adapter training started job=%s\n",
                            qUtf8Printable(jobId));
                    pollTrainingForAdapter(jobId, 0, failCount, finish);
                });
            });
        });
}

void MainWindow::pollTrainingForAdapter(const QString &jobId, int attempts,
                                        std::shared_ptr<int> failCount,
                                        std::function<void()> finish) {
    m_backendClient->get("/training/status/" + jobId,
        [this, jobId, attempts, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training poll (status=%d)\n", status);
                finish();
                return;
            }
            const QJsonObject job = doc.object();
            const QString jobStatus = job["status"].toString();
            fprintf(stderr, "[selftest] train %s: %s (step %lld/%lld)\n",
                    qUtf8Printable(jobStatus),
                    qUtf8Printable(job["message"].toString()),
                    job["current_step"].toVariant().toLongLong(),
                    job["total_steps"].toVariant().toLongLong());
            if (jobStatus == "done") {
                m_backendClient->get("/adapters",
                    [this, jobId, failCount, finish](int s, const QJsonDocument &d) {
                        QString adapterId;
                        if (s == 200) {
                            for (const auto &v : d.array()) {
                                if (v.toObject()["training_job_id"].toString() == jobId)
                                    adapterId = v.toObject()["id"].toString();
                            }
                        }
                        if (adapterId.isEmpty()) {
                            ++(*failCount);
                            fprintf(stderr, "[selftest] FAIL: no adapter for training job\n");
                            finish();
                            return;
                        }
                        fprintf(stderr, "[selftest] ok: adapter registered %s\n",
                                qUtf8Printable(adapterId));
                        activateAdapterSelfTest(adapterId, failCount, finish);
                    });
            } else if (jobStatus == "error" || jobStatus == "cancelled") {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training %s: %s\n",
                        qUtf8Printable(jobStatus),
                        qUtf8Printable(job["error"].toString()));
                finish();
            } else if (attempts > 240) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter training timed out\n");
                finish();
            } else {
                QTimer::singleShot(1000, this, [this, jobId, attempts, failCount, finish]() {
                    pollTrainingForAdapter(jobId, attempts + 1, failCount, finish);
                });
            }
        });
}

void MainWindow::activateAdapterSelfTest(const QString &adapterId,
                                         std::shared_ptr<int> failCount,
                                         std::function<void()> finish) {
    // Activate via the real /inference/adapter path; the engine should be
    // "torch" and the status should report the active adapter.
    QJsonObject activateBody;
    activateBody["adapter_id"] = adapterId;
    m_backendClient->post("/inference/adapter", activateBody,
        [this, adapterId, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 200) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: adapter activate (status=%d, %s)\n",
                        status, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            const QJsonObject obj = doc.object();
            const QString engineName = obj["engine"].toObject()["name"].toString();
            const bool ok = (obj["active_adapter_id"].toString() == adapterId &&
                             engineName == "torch");
            if (!ok) ++(*failCount);
            fprintf(stderr, "[selftest] %s adapter activate: engine=%s active=%s\n",
                    ok ? "ok:" : "FAIL:", qUtf8Printable(engineName),
                    qUtf8Printable(obj["active_adapter"].toString()));

            // Stream a chat through the adapter and count token deltas.
            QJsonObject chatBody;
            chatBody["messages"] = QJsonArray{
                QJsonObject{{"role", "user"}, {"content", "Hello from the adapter"}}};
            chatBody["max_tokens"] = 8;
            chatBody["temperature"] = 0.7;

            int *deltaCount = new int(0);
            m_backendClient->streamPost("/inference/chat", chatBody,
                [deltaCount](const QJsonObject &event) {
                    if (event.contains("delta")) ++(*deltaCount);
                },
                [this, adapterId, failCount, finish, deltaCount](int streamStatus) {
                    const int dc = *deltaCount;
                    delete deltaCount;
                    const bool ok = (streamStatus == 200 && dc > 0);
                    if (!ok) ++(*failCount);
                    fprintf(stderr, "[selftest] %s adapter e2e: status=%d, deltas=%d\n",
                            ok ? "ok:" : "FAIL:", streamStatus, dc);

                    // Clear the adapter to leave a clean state.
                    QJsonObject clearBody;
                    clearBody["adapter_id"] = "";
                    m_backendClient->post("/inference/adapter", clearBody,
                        [this, failCount, finish](int s, const QJsonDocument &d) {
                            const bool cleared =
                                (s == 200 && d.object()["active_adapter_id"].toString().isEmpty());
                            if (!cleared) ++(*failCount);
                            fprintf(stderr, "[selftest] %s adapter cleared\n",
                                    cleared ? "ok:" : "FAIL:");
                            finish();
                        });
                });
        });
}

void MainWindow::ragSelfTest(std::shared_ptr<int> failCount,
                             std::function<void()> finish) {
    // Phase 6 e2e: ingest a small document, retrieve it back through the
    // vector store, then delete it and confirm cleanup. (Chat-context
    // injection shares the same store/embedding code paths.)
    const QString path = QDir::temp().filePath("magnite-selftest-rag.txt");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write rag document\n");
        finish();
        return;
    }
    f.write("Magnite Space RAG knowledge base.\n");
    f.write("The Eiffel Tower is a wrought-iron lattice tower in Paris.\n");
    f.write("Retrieval-augmented generation injects matching passages into chat context.\n");
    f.close();

    QJsonObject ingest;
    ingest["path"] = path;
    m_backendClient->post("/rag/documents", ingest,
        [this, failCount, finish](int status, const QJsonDocument &doc) {
            if (status != 201) {
                ++(*failCount);
                fprintf(stderr, "[selftest] FAIL: rag ingest (status=%d, %s)\n",
                        status, qUtf8Printable(doc.object()["detail"].toString()));
                finish();
                return;
            }
            const QString docId = doc.object()["id"].toString();
            const int chunks = doc.object()["chunks"].toInt();
            if (chunks < 1) ++(*failCount);
            fprintf(stderr, "[selftest] %s rag ingest: id=%s chunks=%d\n",
                    chunks >= 1 ? "ok:" : "FAIL:", qUtf8Printable(docId), chunks);

            QJsonObject query;
            query["query"] = "What is the Eiffel Tower made of?";
            query["top_k"] = 3;
            m_backendClient->post("/rag/query", query,
                [this, failCount, finish, docId](int s, const QJsonDocument &d) {
                    bool found = false;
                    double score = 0.0;
                    if (s == 200) {
                        const QJsonArray results = d.object()["results"].toArray();
                        for (const auto &v : results) {
                            if (v.toObject()["document_id"].toString() == docId) {
                                found = true;
                                score = v.toObject()["score"].toDouble();
                                break;
                            }
                        }
                    }
                    if (!found) ++(*failCount);
                    fprintf(stderr, "[selftest] %s rag query: status=%d score=%.3f\n",
                            found ? "ok:" : "FAIL:", s, score);

                    m_backendClient->remove("/rag/documents/" + docId,
                        [this, failCount, finish, docId](int del, const QJsonDocument &) {
                            const bool deleted = (del == 204);
                            if (!deleted) ++(*failCount);
                            fprintf(stderr, "[selftest] %s rag delete\n",
                                    deleted ? "ok:" : "FAIL:");
                            m_backendClient->get("/rag/documents",
                                [this, failCount, finish, docId](int list,
                                                                const QJsonDocument &ld) {
                                    bool gone = (list == 200);
                                    if (list == 200) {
                                        for (const auto &v : ld.array()) {
                                            if (v.toObject()["id"].toString() == docId)
                                                gone = false;
                                        }
                                    }
                                    if (!gone) ++(*failCount);
                                    fprintf(stderr, "[selftest] %s rag cleanup\n",
                                            gone ? "ok:" : "FAIL:");
                                    finish();
                                });
                        });
                });
        });
}


namespace {

ConversationRunPanel *visibleRunPanel(QWidget *root) {
    for (auto *panel : root->findChildren<ConversationRunPanel *>())
        if (panel->isVisible()) return panel;
    return nullptr;
}

QAbstractButton *visibleButton(QWidget *root, const QString &text) {
    for (auto *button : root->findChildren<QAbstractButton *>())
        if (button->text() == text && button->isVisible()) return button;
    return nullptr;
}

QString visibleText(QWidget *root) {
    QStringList lines;
    for (auto *label : root->findChildren<QLabel *>())
        if (label->isVisible()) lines << label->text();
    for (auto *reply : root->findChildren<ReplyView *>())
        if (reply->isVisible()) lines << reply->toPlainText();
    return lines.join("\n");
}

// Calls `done` every 250 ms until it returns true or the budget runs out, then `then(succeeded)`.
void pollUntil(QObject *context, int budgetMs, std::function<bool()> done,
               std::function<void(bool)> then, int waited = 0) {
    if (done()) { then(true); return; }
    if (waited >= budgetMs) { then(false); return; }
    QTimer::singleShot(250, context, [=] { pollUntil(context, budgetMs, done, then, waited + 250); });
}

}  // namespace

void MainWindow::toolModeSelfTest(std::shared_ptr<int> failCount, std::function<void()> finish) {
    // Drives the real Tool mode tab: load a model, open the tab, type a task, press Send, decide
    // the approval card the way a user would, then read what the transcript shows.
    const QString model = qEnvironmentVariable("MAGNITE_SELFTEST_TOOLMODE_MODEL", "Qwen/Qwen3-0.6B");
    const QString engine = qEnvironmentVariable("MAGNITE_SELFTEST_TOOLMODE_ENGINE", "torch");
    const QString path = QDir::temp().filePath("magnite-selftest-toolmode.txt");
    QFile note(path);
    if (!note.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++(*failCount);
        fprintf(stderr, "[selftest] FAIL: write tool mode file\n");
        finish();
        return;
    }
    note.write("The secret word is purple-walrus-42.\n");
    note.close();

    auto report = [failCount](bool ok, const QString &what) {
        if (!ok) ++(*failCount);
        fprintf(stderr, "[selftest] %s tool mode: %s\n", ok ? "ok:" : "FAIL:", qUtf8Printable(what));
        return ok;
    };

    // One task: type it, send it, press `decision` on the approval card, wait for the run to settle.
    auto runTask = [this, report](const QString &task, const QString &decision,
                                  std::function<void(const QString &)> check, std::function<void()> next) {
        auto *panel = visibleRunPanel(m_chatPanel);
        if (!report(panel != nullptr, "Tool mode panel is showing")) { next(); return; }
        // By name: a cleared card's file content box can still exist and would be found first.
        auto *input = panel->findChild<QPlainTextEdit *>("toolTaskInput");
        if (!report(input != nullptr, "composer found")) { next(); return; }
        input->setPlainText(task);
        pollUntil(this, 60000, [panel] {
            auto *send = visibleButton(panel, "Send ↑");
            return send && send->isEnabled();
        }, [=, this](bool ready) {
            if (!report(ready, "Send enabled for a loaded model")) { next(); return; }
            visibleButton(panel, "Send ↑")->click();
            pollUntil(this, 180000, [panel, decision] {
                auto *button = visibleButton(panel, decision);
                return button && button->isEnabled();
            }, [=, this](bool shown) {
                if (!report(shown, QString("approval card shows '%1'").arg(decision))) { next(); return; }
                visibleButton(panel, decision)->click();
                pollUntil(this, 180000, [panel] { return !panel->hasActiveTask(); }, [=](bool settled) {
                    report(settled, "task finished after the decision");
                    const auto text = visibleText(panel);
                    fprintf(stderr, "[selftest] transcript after '%s':\n%s\n", qUtf8Printable(decision),
                            qUtf8Printable(text.right(1200)));
                    check(text);
                    next();
                });
            });
        });
    };

    // Starts a fresh task, then runs `then`; ends the test when that is not possible.
    auto newTask = [this, report, finish](std::function<void()> then) {
        auto *panel = visibleRunPanel(m_chatPanel);
        auto *fresh = panel ? visibleButton(panel, "New task") : nullptr;
        if (!report(fresh && fresh->isEnabled(), "New task available")) { finish(); return; }
        fresh->click();
        then();
    };

    const QString written = QDir::temp().filePath("magnite-selftest-write.txt");
    QFile::remove(written);
    const QString writeTask = QString("Create a file at %1 containing: purple walrus").arg(written);

    auto unload = [this, report, finish] {
        m_backendClient->post("/inference/unload", QJsonObject(), [=](int unloaded, const QJsonDocument &) {
            report(unloaded == 200, "unload");
            finish();
        });
    };

    // A write that is denied leaves no file; an approved one creates it.
    auto writeTasks = [=] {
        newTask([=] {
            runTask(writeTask, "Deny",
                [=](const QString &) { report(!QFile::exists(written), "a denied write creates no file"); },
                [=] {
                    newTask([=] {
                        runTask(writeTask, "Approve once",
                            [=](const QString &) {
                                QFile file(written);
                                report(file.open(QIODevice::ReadOnly) && file.readAll().contains("purple walrus"),
                                       "an approved write created the file with its content");
                            },
                            unload);
                    });
                });
        });
    };

    QJsonObject body;
    body["model"] = model;
    body["engine"] = engine;
    m_backendClient->post("/inference/load", body,
        [=, this](int status, const QJsonDocument &doc) {
            if (!report(status == 200, QString("load %1 (status=%2, %3)").arg(model).arg(status)
                                           .arg(doc.object()["detail"].toString()))) {
                finish();
                return;
            }
            switchPanel(PanelChat);
            auto *modeButton = visibleButton(m_chatPanel, "Tool mode");
            if (!report(modeButton != nullptr, "Tool mode tab exists")) { finish(); return; }
            modeButton->click();
            runTask(QString("Read the file %1 and tell me the secret word.").arg(path), "Approve once",
                [=](const QString &text) {
                    report(text.contains("purple-walrus-42"), "approved read reached the model and its answer");
                },
                [=, this] {
                    auto *panel = visibleRunPanel(m_chatPanel);
                    auto *fresh = panel ? visibleButton(panel, "New task") : nullptr;
                    if (!report(fresh && fresh->isEnabled(), "New task available")) { finish(); return; }
                    fresh->click();
                    runTask("Run the command python3 --version and tell me the output.", "Deny",
                        [=](const QString &text) {
                            report(!text.contains("Python 3.1"), "a denied command shows no command output");
                        },
                        [=, this] {
                            auto *panel = visibleRunPanel(m_chatPanel);
                            auto *again = panel ? visibleButton(panel, "New task") : nullptr;
                            if (!report(again && again->isEnabled(), "New task available")) { finish(); return; }
                            again->click();
                            runTask("Run the command python3 --version and tell me the output.", "Approve once",
                                [=](const QString &text) {
                                    report(text.contains("Python 3."), "an approved command ran and its output reached the model");
                                },
                                writeTasks);
                        });
                });
        });
}
