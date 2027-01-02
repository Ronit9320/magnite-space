#include "widgets/workflowtabs.h"

#include "theme.h"

#include <QEvent>
#include <QPainter>

WorkflowTabs::WorkflowTabs(QWidget *parent) : QTabBar(parent) {
    setExpanding(false);
    setDrawBase(false);
    setUsesScrollButtons(true);
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QFont WorkflowTabs::face() const {
    QFont font(this->font());
    font.setPixelSize(13);
    return font;
}

QSize WorkflowTabs::tabSizeHint(int index) const {
    const int text = qMin(kMostText, QFontMetrics(face()).horizontalAdvance(tabText(index)) + 2);
    return {kPad + text + kBeside + kCloseSize + kBeside + kGap, kHeight};
}

void WorkflowTabs::setCloseButton(int index, QWidget *button) {
    button->installEventFilter(this);
    setTabButton(index, RightSide, button);
    placeButtons();
}

// Qt puts the button at the far edge of the tab, over its margin, whenever it lays one out.
void WorkflowTabs::placeButtons() {
    for (int i = 0; i < count(); ++i)
        if (auto *button = tabButton(i, RightSide)) {
            const QRect box = card(i);
            const QPoint at(box.right() + 1 - kBeside - button->width(), box.top() + (box.height() - button->height()) / 2);
            if (button->pos() != at) button->move(at);
        }
}

bool WorkflowTabs::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::Move && watched->parent() == this) placeButtons();
    return QTabBar::eventFilter(watched, event);
}

void WorkflowTabs::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(face());
    const QPoint pointer = underMouse() ? mapFromGlobal(QCursor::pos()) : QPoint(-1, -1);
    for (int i = 0; i < count(); ++i) {
        const QRect box = card(i);
        if (!box.intersects(rect())) continue;
        const bool open = i == currentIndex(), hover = box.contains(pointer);
        if (open || hover) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(open ? Theme::listSelectedFill() : Theme::surfaceFillHover()));
            painter.drawRoundedRect(QRectF(box), 8, 8);
        }
        painter.setPen(QColor(open ? Theme::textPrimary() : Theme::textSecondary()));
        const QRect words = box.adjusted(kPad, 0, -(kBeside + kCloseSize + kBeside), 0);
        painter.drawText(words, Qt::AlignVCenter | Qt::AlignLeft, painter.fontMetrics().elidedText(tabText(i), Qt::ElideRight, words.width() + 1));
    }
}
