#pragma once

#include "panels/blueprintpanel.h"
#include "panels/blueprintpreview.h"
#include "widgets/blueprintview.h"
#include "widgets/replyview.h"

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFrame>
#include <QJsonObject>
#include <QKeyEvent>
#include <QContextMenuEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <functional>

// Shared helpers for the Blueprint check suites (blueprint_tests.cpp, blueprint_editor_tests.cpp).
namespace BlueprintTest {

inline void pump(int ms = 15) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// The panel starts on the project launcher; checks that work in a workflow open My workflows first.
inline void openHome(BlueprintPanel &panel, BlueprintPreview &preview) {
    panel.openProject(preview.projectOf({}));
    pump();
}

template<class Widget>
inline Widget *visibleNamed(QWidget &parent, const QString &name) {
    for (auto *widget : parent.findChildren<Widget *>())
        if (widget->isVisible() && widget->accessibleName() == name) return widget;
    return nullptr;
}

inline QPushButton *visibleButton(QWidget &parent, const QString &text) {
    for (auto *button : parent.findChildren<QPushButton *>())
        if (button->isVisible() && (button->text() == text || (button->text().isEmpty() && button->accessibleName() == text)))
            return button;
    return nullptr;
}

inline bool visibleText(QWidget &parent, const QString &fragment) {
    for (const auto *label : parent.findChildren<QLabel *>())
        if (label->isVisible() && label->text().contains(fragment)) return true;
    for (const auto *reply : parent.findChildren<ReplyView *>())
        if (reply->isVisible() && reply->toPlainText().contains(fragment)) return true;
    return false;
}

// A visible row of the open project's list whose name contains the text.
inline QFrame *libraryRow(QWidget &panel, const QString &name) {
    for (auto *row : panel.findChildren<QFrame *>("blueprintListRow"))
        if (row->isVisible() && row->accessibleName().contains(name)) return row;
    return nullptr;
}

inline void drag(QWidget *widget, const QPointF &from, const QPointF &to, int holdMs = 0) {
    // Build each event just before it is sent. Mouse events made without a device share one pointer
    // state, so a move built up front rewrites the press's scene position and the press misses its item.
    QMouseEvent press(QEvent::MouseButtonPress, from, widget->mapToGlobal(from.toPoint()),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &press);
    QMouseEvent move(QEvent::MouseMove, to, widget->mapToGlobal(to.toPoint()),
        Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &move);
    if (holdMs) pump(holdMs);
    QMouseEvent release(QEvent::MouseButtonRelease, to, widget->mapToGlobal(to.toPoint()),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &release);
}

inline void confirmDelete(QWidget *host) {
    QTimer::singleShot(0, host, [] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            if (auto *submit = visibleButton(*dialog, "Delete")) submit->click();
            else dialog->reject();
        }
    });
}

inline bool waitForState(BlueprintPreview &preview, const QString &id, const QString &status, int timeout = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeout) {
        if (preview.run(id)["status"].toString() == status) {
            pump();  // Let widgets added by runChanged finish entering the layout.
            return true;
        }
        pump(35);
    }
    return false;
}

inline bool waitFor(const std::function<bool()> &condition, int timeout = 6000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeout) pump(30);
    return condition();
}

inline QJsonObject edge(const QString &from, const QString &out, const QString &to, const QString &in) {
    return {{"from", from}, {"out", out}, {"to", to}, {"in", in}};
}

inline void click(QWidget *w, QPointF at, Qt::KeyboardModifiers modifiers = {}) {
    const QPoint global = w->mapToGlobal(at.toPoint());
    QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, modifiers);
    QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, modifiers);
    QCoreApplication::sendEvent(w, &press);
    QCoreApplication::sendEvent(w, &release);
}

// Opens a blueprint as a person does: a click on its row.
inline bool openFromLibrary(QWidget &panel, const QString &name) {
    auto *row = libraryRow(panel, name);
    if (row) click(row, QPointF(40, row->height() / 2.0));
    return row;
}

// Opens a menu with open(), records its actions ("- " marks a disabled one, "›" a submenu's) and chooses one.
inline QStringList useMenu(QWidget *host, const std::function<void()> &open, const QString &choose = {}) {
    QStringList texts;
    QPointer<QMenu> shown;
    QAction *chosen = nullptr;
    QTimer::singleShot(0, host, [&] {
        shown = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!shown) return;
        for (auto *action : shown->actions()) {
            if (action->isSeparator()) continue;
            texts << (action->isEnabled() ? "" : "- ") + action->text();
            if (action->text() == choose) chosen = action;
            if (!action->menu()) continue;
            for (auto *inner : action->menu()->actions()) {
                texts << "› " + inner->text();
                if (inner->text() == choose) chosen = inner;
            }
        }
        shown->close();
        if (chosen) chosen->trigger();   // before the menu, often on the stack, is gone
    });
    open();
    pump(80);
    return texts;
}

inline void key(QWidget *w, int key, Qt::KeyboardModifiers modifiers = {}, const QString &text = {}) {
    QKeyEvent press(QEvent::KeyPress, key, modifiers, text);
    QKeyEvent release(QEvent::KeyRelease, key, modifiers, text);
    QCoreApplication::sendEvent(w, &press);
    QCoreApplication::sendEvent(w, &release);
}

inline QPointF viewPoint(BlueprintView &view, QPointF scenePoint) {
    return QPointF(view.mapFromScene(scenePoint));
}


// Opens the right-click menu of a node on the canvas and chooses one of its actions.
inline bool triggerNodeMenu(BlueprintView *view, const QString &nodeId, const QString &text) {
    auto *item = view ? view->graphScene()->node(nodeId) : nullptr;
    if (!item) return false;
    const QPoint at = view->mapFromScene(item->sceneBoundingRect().center());
    bool found = false;
    QTimer::singleShot(0, view, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        for (auto *action : menu->actions()) {
            if (action->text() != text || !action->isEnabled()) continue;
            found = true;
            menu->setActiveAction(action);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QCoreApplication::sendEvent(menu, &enter);
            return;
        }
        menu->close();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, at, view->viewport()->mapToGlobal(at));
    QCoreApplication::sendEvent(view->viewport(), &event);
    return found;
}

}  // namespace BlueprintTest
