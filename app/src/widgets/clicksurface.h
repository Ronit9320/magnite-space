#pragma once

#include <QEvent>
#include <QMouseEvent>
#include <QObject>
#include <QWidget>

#include <functional>

// Makes a whole card or row clickable: it shows a hover state (QSS :hover, so give the surface
// a hover rule) and a pointing cursor, and a left click anywhere on it that no button inside
// took runs the action. Buttons and fields inside keep their own clicks.
class ClickSurface : public QObject {
public:
    static ClickSurface *install(QWidget *surface, std::function<void()> action) {
        return new ClickSurface(surface, std::move(action));
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched != m_surface) return false;
        if (event->type() == QEvent::MouseButtonPress) {
            // A press a child ignored (a label, the card itself) reaches here; a button's press never does.
            m_pressed = static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
            return m_pressed;
        }
        if (event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            const bool click = m_pressed && mouse->button() == Qt::LeftButton
                               && m_surface->rect().contains(m_surface->mapFromGlobal(mouse->globalPosition().toPoint()));
            m_pressed = false;
            if (click && m_action) m_action();
            return click;
        }
        return false;
    }

private:
    ClickSurface(QWidget *surface, std::function<void()> action)
        : QObject(surface), m_surface(surface), m_action(std::move(action)) {
        surface->setAttribute(Qt::WA_Hover);
        surface->setCursor(Qt::PointingHandCursor);
        surface->installEventFilter(this);
    }

    QWidget *m_surface;
    std::function<void()> m_action;
    bool m_pressed = false;
};
