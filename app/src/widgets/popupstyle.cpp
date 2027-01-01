#include "widgets/popupstyle.h"

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QMenu>
#include <QPointer>
#include <QWindow>

namespace {
bool isDropdown(const QWidget *widget) {
    return widget->isWindow() && qobject_cast<const QComboBox *>(widget->parentWidget()) && widget->inherits("QComboBoxPrivateContainer");
}

// The open menu whose row opened this one, if any.
const QMenu *parentMenu(const QMenu *menu) {
    for (const QObject *owner : menu->menuAction()->associatedObjects())
        if (const auto *parent = qobject_cast<const QMenu *>(owner); parent && parent->isVisible()) return parent;
    return nullptr;
}

class PopupShaper : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        // Polish comes before the native window exists, which is when its transparency is decided.
        if (event->type() == QEvent::Polish && watched->isWidgetType()) {
            auto *widget = static_cast<QWidget *>(watched);
            const bool menu = qobject_cast<QMenu *>(widget);
            if ((menu || isDropdown(widget) || widget->inherits("QTipLabel")) && !widget->testAttribute(Qt::WA_WState_Created)) {
                if (menu) widget->setWindowFlags(widget->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
                widget->setAttribute(Qt::WA_TranslucentBackground);
            }
        } else if (event->type() == QEvent::Show) {
            if (auto *menu = qobject_cast<QMenu *>(watched)) alignSubmenu(menu);
        }
        return QObject::eventFilter(watched, event);
    }

private:
    // Elsewhere Qt places submenus itself (with PM_SubMenuOverlap). On Wayland the compositor does: it puts
    // the submenu's corner on the row's corner, too low and over the parent, unless it is given this offset.
    static void alignSubmenu(QMenu *menu) {
        QWindow *window = menu->windowHandle();
        if (!window) return;
        const bool nested = parentMenu(menu) && !menu->actions().isEmpty();
        window->setProperty("_q_waylandPopupOffset",
                            nested ? QVariant(QPoint(PopupStyle::kSubmenuShift, -menu->actionGeometry(menu->actions().first()).top())) : QVariant());
    }
};
}

void PopupStyle::install() {
    static QPointer<PopupShaper> shaper;
    if (shaper || !qApp) return;
    shaper = new PopupShaper(qApp);
    qApp->installEventFilter(shaper);
}
