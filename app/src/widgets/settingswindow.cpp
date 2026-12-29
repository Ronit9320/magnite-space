#include "widgets/button.h"
#include "widgets/settingswindow.h"
#include "panels/settingspanel.h"
#include "theme.h"
#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QKeyEvent>
#include <QScrollArea>
#include <QLayout>
#include <algorithm>
#include <QTimer>
#include <QVBoxLayout>

namespace {
void paintSurface(QWidget* widget) {
    QPainter painter(widget);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(widget->rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(QColor(Theme::surfaceFill()));
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRectF(widget->rect()).adjusted(.5, .5, -.5, -.5), 14, 14);
}
class Scrim : public QWidget {
  public:
    explicit Scrim(QWidget* parent) : QWidget(parent) { setAttribute(Qt::WA_NoSystemBackground); }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        QColor color(Theme::brandInk());
        color.setAlpha(82);
        painter.fillRect(rect(), color);
    }
};
} // namespace
Button *Ui::dialogCloseButton(QDialog *dialog, QWidget *parent) {
    auto *close = new Button(parent ? parent : dialog);
    close->setObjectName("hubDialogClose");
    close->setFlat(true);
    close->setProperty("quietFocus", true);   // the dialog gives it focus on open; that is not a highlight
    close->setFixedSize(30, 30);
    close->setIconSize(QSize(16, 16));
    close->setIcon(Theme::coloredIcon("window-close", QColor(Theme::textSecondary()), 16));
    close->setAccessibleName(QObject::tr("Close dialog"));
    close->setToolTip(QObject::tr("Close"));
    close->setAutoDefault(false);
    QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::reject);
    return close;
}

SettingsDetailDialog::SettingsDetailDialog(QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
    setObjectName("settingsDetailDialog");
    setAttribute(Qt::WA_TranslucentBackground);
}
void SettingsDetailDialog::paintEvent(QPaintEvent*) {
    paintSurface(this);
}
void SettingsDetailDialog::fitToContent(QScrollArea* scroll, int width, int maxHeight) {
    QWidget* body = scroll ? scroll->widget() : nullptr;
    if (!body || !layout() || !body->layout()) return;
    ensurePolished();
    for (auto* child : findChildren<QWidget*>()) child->ensurePolished();
    scroll->setMinimumHeight(0);
    layout()->activate();
    body->layout()->activate();
    // The body's width: the dialog minus every layout margin between the dialog and the scroll area.
    int inner = width;
    for (QWidget* w = scroll; w && w != this; w = w->parentWidget())
        if (w->parentWidget() && w->parentWidget()->layout()) {
            const QMargins m = w->parentWidget()->layout()->contentsMargins();
            inner -= m.left() + m.right();
        }
    const int content = body->hasHeightForWidth() ? body->heightForWidth(inner) : body->sizeHint().height();
    const int total = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width) : layout()->totalSizeHint().height();
    const int chrome = total - scroll->sizeHint().height();
    const int shown = std::clamp(content, std::min(120, content), std::max(120, maxHeight - chrome));
    scroll->setMinimumHeight(shown);
    resize(width, std::min(maxHeight, chrome + shown));
}

SettingsWindow::SettingsWindow(SettingsPanel* panel, QWidget* parent)
    : QDialog(parent), m_scrim(new Scrim(parent)) {
    setObjectName("settingsWindow");
    setWindowTitle("Settings — Magnite Space");
    m_preferred = QSize(1180, 820);   // long lists (Files on this device) need the room
    setUp(panel);
    connect(panel, &SettingsPanel::closeRequested, this, &QDialog::reject);
}

SettingsWindow::SettingsWindow(QWidget* panel, const QString& title, const QString& name, QWidget* parent)
    : QDialog(parent), m_scrim(new Scrim(parent)) {
    setObjectName(name);
    setWindowTitle(title + " — Magnite Space");
    setUp(panel);
    if (panel->metaObject()->indexOfSignal("closeRequested()") >= 0)
        connect(panel, SIGNAL(closeRequested()), this, SLOT(reject()));
}

void SettingsWindow::setUp(QWidget* panel) {
    setWindowFlags(Qt::Widget);   // QDialog's constructor always makes a window
    setProperty("inWindowDialog", true);
    m_scrim->setProperty("inWindowDialog", true);
    // Clicks and scrolling stop here instead of reaching the workspace.
    setAttribute(Qt::WA_NoMousePropagation);
    m_scrim->setAttribute(Qt::WA_NoMousePropagation);
    setMinimumSize(760, 560);
    resize(m_preferred);
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(1, 1, 1, 1);
    body->addWidget(panel);
    hide();
    m_scrim->hide();
    parentWidget()->installEventFilter(this);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) { keepFocus(now); });
}
void SettingsWindow::paintEvent(QPaintEvent*) {
    // Only the rounded surface: the scrim shows through outside the corners.
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(QColor(Theme::surfaceFill()));
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 14, 14);
}
void SettingsWindow::positionWindow() {
    const auto* parent = parentWidget();
    resize(m_preferred.boundedTo(parent->size() - QSize(40, 40)).expandedTo(minimumSize()));
    move(parent->rect().center() - rect().center());
}
void SettingsWindow::openSettings() {
    if (isVisible()) {
        raise();
        focusInside();
        return;
    }
    m_returnFocus = window()->focusWidget();
    // Two enabled shortcuts on one key cancel each other out, so the workspace's are held, not filtered.
    for (auto* shortcut : window()->findChildren<QShortcut*>()) {
        auto* owner = qobject_cast<QWidget*>(shortcut->parent());
        if (!shortcut->isEnabled() || !owner || owner == this || isAncestorOf(owner) || owner->window() != window()) continue;
        shortcut->setEnabled(false);
        m_heldShortcuts << shortcut;
    }
    positionWindow();
    m_scrim->setGeometry(parentWidget()->rect());
    m_scrim->show();
    m_scrim->raise();
    setResult(0);
    show();
    raise();
    window()->activateWindow();
    focusInside();
}
void SettingsWindow::focusInside() {
    if (m_lastFocus && isAncestorOf(m_lastFocus) && m_lastFocus->isVisible() && m_lastFocus->isEnabled())
        m_lastFocus->setFocus(Qt::ActiveWindowFocusReason);
    else if (!focusNextPrevChild(true))
        setFocus(Qt::ActiveWindowFocusReason);
}
void SettingsWindow::keepFocus(QWidget* now) {
    if (!now || !isVisible()) return;
    if (now == this || isAncestorOf(now)) {
        m_lastFocus = now;
        return;
    }
    // Dialogs opened from here take focus as usual, and so does a click on a notice shown above. Anything else
    // in the workspace (a composer that is ready again, say) must not pull typing away from this dialog.
    if (now->window() != window() || QApplication::mouseButtons() != Qt::NoButton) return;
    QTimer::singleShot(0, this, [this] {
        auto* current = window()->focusWidget();
        if (isVisible() && current != this && !isAncestorOf(current)) focusInside();
    });
}
bool SettingsWindow::focusNextPrevChild(bool next) {
    if (!isVisible()) return QDialog::focusNextPrevChild(next);
    // Tab goes round inside the dialog, as it does inside a window.
    QWidget* start = window()->focusWidget();
    if (!start || !isAncestorOf(start)) start = this;
    for (QWidget* widget = start;;) {
        widget = next ? widget->nextInFocusChain() : widget->previousInFocusChain();
        if (!widget || widget == start) return false;
        if (isAncestorOf(widget) && (widget->focusPolicy() & Qt::TabFocus) == Qt::TabFocus && !widget->focusProxy() &&
            widget->isVisible() && widget->isEnabled()) {
            widget->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
            return true;
        }
    }
}
void SettingsWindow::keyPressEvent(QKeyEvent* event) {
    QDialog::keyPressEvent(event);
    event->accept();   // a key nobody here uses does not go on to the workspace
}
void SettingsWindow::hideEvent(QHideEvent* event) {
    QDialog::hideEvent(event);
    if (!isHidden()) return;   // the whole window was hidden or minimized; this is still open in it
    m_scrim->hide();
    for (const auto& shortcut : std::as_const(m_heldShortcuts))
        if (shortcut) shortcut->setEnabled(true);
    m_heldShortcuts.clear();
    if (m_returnFocus && m_returnFocus->isVisible()) m_returnFocus->setFocus(Qt::ActiveWindowFocusReason);
    m_returnFocus.clear();
}
bool SettingsWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && isVisible() && event->type() == QEvent::Resize) {
        m_scrim->setGeometry(parentWidget()->rect());
        positionWindow();
    }
    return QDialog::eventFilter(watched, event);
}
