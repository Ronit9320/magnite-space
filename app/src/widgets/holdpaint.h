#pragma once

#include <QTimer>
#include <QWidget>

namespace Ui {
// Call before showing, hiding or resizing contents from a click. Buttons repaint as soon as the click ends, while
// nested layouts and scroll areas settle over several posted events, so that paint would show a half-finished layout.
// The timer fires once those events are handled, well within a frame.
inline void holdPaint(QWidget *widget) {
    if (!widget->updatesEnabled()) return;
    widget->setUpdatesEnabled(false);
    QTimer::singleShot(1, widget, [widget] { widget->setUpdatesEnabled(true); });
}
}
