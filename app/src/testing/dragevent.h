#pragma once

#include <QDragEnterEvent>
#include <QPointF>

#include <memory>
#include <type_traits>

// A drag-enter event at a fractional position. Older Qt (6.4 in CI, 6.8) only has the QPoint
// constructor; newer Qt deprecates it for one taking QPointF. Pick whichever exists so neither
// build warns.
template <class Event = QDragEnterEvent>
std::unique_ptr<Event> dragEnterEvent(QPointF at, Qt::DropActions actions, const QMimeData *mime,
                                      Qt::MouseButtons buttons = Qt::LeftButton,
                                      Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    if constexpr (std::is_constructible_v<Event, QPointF, Qt::DropActions, const QMimeData *,
                                          Qt::MouseButtons, Qt::KeyboardModifiers>)
        return std::make_unique<Event>(at, actions, mime, buttons, modifiers);
    else
        return std::make_unique<Event>(at.toPoint(), actions, mime, buttons, modifiers);
}
