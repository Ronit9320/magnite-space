#pragma once

#include "widgets/clicksurface.h"

#include <QFrame>
#include <QKeyEvent>
#include <QScrollArea>

#include <algorithm>
#include <functional>

// A row of a full-width list under column heads (Discover's models, a project's blueprints): a click
// anywhere or Enter opens it, the arrows move between rows with the same object name.
class ListRow : public QFrame {
public:
    ListRow(const QString &objectName, std::function<void()> open, QWidget *parent)
        : QFrame(parent), m_open(std::move(open)) {
        setObjectName(objectName);
        setFocusPolicy(Qt::StrongFocus);
        ClickSurface::install(this, m_open);
    }

protected:
    void keyPressEvent(QKeyEvent *event) override {
        // Enter on a button inside the row is that button's, not the row's.
        if (hasFocus() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) { m_open(); return; }
        if (event->key() == Qt::Key_Down || event->key() == Qt::Key_Up) {
            const auto rows = parentWidget()->findChildren<QFrame *>(objectName(), Qt::FindDirectChildrenOnly);
            QList<QFrame *> shown;
            for (auto *row : rows) if (!row->isHidden()) shown << row;
            std::sort(shown.begin(), shown.end(), [](QWidget *a, QWidget *b) { return a->y() < b->y(); });
            const int at = shown.indexOf(this) + (event->key() == Qt::Key_Down ? 1 : -1);
            if (at >= 0 && at < shown.size()) shown[at]->setFocus(Qt::TabFocusReason);
            return;
        }
        QFrame::keyPressEvent(event);
    }
    void focusInEvent(QFocusEvent *event) override {
        QFrame::focusInEvent(event);
        // Keep the focused row in view as the arrows walk the list.
        for (auto *widget = parentWidget(); widget; widget = widget->parentWidget())
            if (auto *area = qobject_cast<QScrollArea *>(widget)) { area->ensureWidgetVisible(this, 0, 24); break; }
    }

private:
    std::function<void()> m_open;
};
