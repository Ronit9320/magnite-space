#include "widgets/panelresizer.h"

#include "theme.h"
#include "widgets/motion.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>

namespace {
// The handle covers the divider line and a few pixels to its right: scroll bars sit on a line's left.
constexpr int kBefore = 2, kAfter = 5;
}

PanelResizer::PanelResizer(QWidget *panel, Qt::Edge edge, const QString &key, const Limits &limits)
    : QWidget(panel->parentWidget()), m_panel(panel), m_edge(edge), m_key(key), m_limits(limits),
      m_wasLeast(panel->minimumWidth()), m_wasMost(panel->maximumWidth()),
      m_glow(new MotionValue(this, [this](qreal) { update(); })) {
    setObjectName(QStringLiteral("panelResizer"));
    setProperty("panelKey", key);
    setCursor(Qt::SplitHCursor);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName(QStringLiteral("Resize panel"));
    setToolTip(QStringLiteral("Drag to resize. Double-click for the normal width."));
    const int stored = QSettings().value(settingsKey()).toInt();   // 0 when it was never dragged or is unreadable
    if (stored > 0) m_chosen = qBound(m_limits.least, stored, m_limits.most);
    panel->installEventFilter(this);
    connect(panel, &QObject::destroyed, this, &QObject::deleteLater);
    adopt();
    apply();
}

void PanelResizer::adopt() {
    if (!m_panel) return;
    if (QWidget *parent = m_panel->parentWidget(); parent != parentWidget()) {
        if (parentWidget()) parentWidget()->removeEventFilter(this);
        setParent(parent);
    }
    if (parentWidget()) parentWidget()->installEventFilter(this);
    place();
}

void PanelResizer::place() {
    if (!m_panel || !parentWidget()) return;
    const QRect box = m_panel->geometry();
    const int line = m_edge == Qt::RightEdge ? box.right() + 1 - m_inset : box.left() + m_inset;
    setGeometry(line - kBefore, box.top() + m_inset, kBefore + kAfter, box.height() - 2 * m_inset);
    setVisible(m_active && !m_panel->isHidden());
    raise();
}

int PanelResizer::room() const {
    const QWidget *parent = parentWidget();
    if (!parent) return m_limits.most;
    int taken = m_limits.rest;
    for (QObject *child : parent->children()) {   // the other side panels, which keep their width
        const auto *other = qobject_cast<QWidget *>(child);
        if (!other || other == m_panel || other == this || other->isHidden() || other->isWindow()) continue;
        if (other->objectName() == objectName() || other->minimumWidth() != other->maximumWidth()) continue;
        if (other->height() * 2 < parent->height()) continue;   // a button, not a panel
        taken += other->width();
    }
    return parent->width() - taken;
}

int PanelResizer::panelWidth() const {
    if (!chosen()) return m_limits.normal > 0 ? m_limits.normal : m_panel ? m_panel->width() : 0;
    return qBound(m_limits.least, qMin(m_chosen, room()), qMax(m_limits.least, m_limits.most));
}

void PanelResizer::apply() {
    if (!m_panel || !m_active) return;
    if (!chosen() && m_limits.normal <= 0) return;
    const int width = qMax(panelWidth(), m_limits.least);
    if (m_panel->minimumWidth() == width && m_panel->maximumWidth() == width) return;
    m_panel->setFixedWidth(width);
    if (m_changed) m_changed(width);
}

void PanelResizer::setNormal(int width) {
    m_limits.normal = width;
    apply();
}

void PanelResizer::setLeast(int width) {
    m_limits.least = width;
    m_limits.most = qMax(m_limits.most, width);
    apply();
}

void PanelResizer::setActive(bool active) {
    m_active = active;
    place();
    apply();
}

void PanelResizer::reset() {
    m_chosen = 0;
    QSettings().remove(settingsKey());
    if (m_panel && m_limits.normal <= 0) {
        m_panel->setMinimumWidth(m_wasLeast);
        m_panel->setMaximumWidth(m_wasMost);
        if (m_changed) m_changed(m_panel->width());
    }
    apply();
}

bool PanelResizer::eventFilter(QObject *watched, QEvent *event) {
    if (m_panel && watched == m_panel) {
        switch (event->type()) {
        case QEvent::ParentChange: adopt(); break;
        case QEvent::Move: case QEvent::Resize: case QEvent::ZOrderChange: place(); break;
        case QEvent::ShowToParent: place(); apply(); break;
        case QEvent::HideToParent: hide(); break;
        default: break;
        }
    } else if (watched == parentWidget() && event->type() == QEvent::Resize && chosen() && !m_dragging) {
        apply();   // a smaller window takes the width back; a larger one returns it
    }
    return QWidget::eventFilter(watched, event);
}

void PanelResizer::paintEvent(QPaintEvent *) {
    if (m_glow->value() <= 0) return;
    QPainter painter(this);
    painter.setOpacity(m_glow->value());
    painter.fillRect(QRect(kBefore - 1, 0, 2, height()), QColor(Theme::accentPrimary()));
}

void PanelResizer::enterEvent(QEnterEvent *event) {
    m_glow->to(1, true, Theme::motionStandardMs());
    QWidget::enterEvent(event);
}

void PanelResizer::leaveEvent(QEvent *event) {
    if (!m_dragging) m_glow->to(0);
    QWidget::leaveEvent(event);
}

void PanelResizer::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || !m_panel) return;
    event->accept();
    m_dragging = true;
    m_grabX = qRound(event->globalPosition().x());
    m_grabWidth = m_panel->width();
}

void PanelResizer::mouseMoveEvent(QMouseEvent *event) {
    if (!m_dragging || !m_panel) return;
    event->accept();
    const int moved = qRound(event->globalPosition().x()) - m_grabX;
    const int width = m_grabWidth + (m_edge == Qt::RightEdge ? moved : -moved);
    if (!chosen() && qAbs(moved) < 3) return;   // a click or the first half of a double click
    m_chosen = qBound(m_limits.least, qMin(width, room()), m_limits.most);
    m_chosen = qMax(m_chosen, 1);
    apply();
}

void PanelResizer::mouseReleaseEvent(QMouseEvent *event) {
    if (!m_dragging) return;
    event->accept();
    m_dragging = false;
    if (chosen()) QSettings().setValue(settingsKey(), m_chosen);
    if (!rect().contains(event->position().toPoint())) m_glow->to(0);
}

void PanelResizer::mouseDoubleClickEvent(QMouseEvent *event) {
    event->accept();
    m_dragging = false;
    reset();
}
