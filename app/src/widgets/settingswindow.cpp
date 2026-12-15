#include "widgets/button.h"
#include "widgets/settingswindow.h"
#include "panels/settingspanel.h"
#include "theme.h"
#include "widgets/motion.h"
#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScreen>
#include <QScrollArea>
#include <QLayout>
#include <algorithm>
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
void SettingsWindow::paintEvent(QPaintEvent*) {
    paintSurface(this);
}

SettingsWindow::SettingsWindow(SettingsPanel* panel, QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint), m_scrim(new Scrim(parent)),
      m_fade(new QPropertyAnimation(this, "windowOpacity", this)) {
    setObjectName("settingsWindow");
    setWindowTitle("Settings — Magnite Space");
    setUp(panel);
    connect(panel, &SettingsPanel::closeRequested, this, &QDialog::reject);
    connect(panel, &SettingsPanel::settingsChanged, this, [this] {
        if (MotionValue::reduced()) {
            m_fade->stop();
            setWindowOpacity(1);
            if (m_finishing)
                QDialog::done(m_finishResult);
        }
    });
}

SettingsWindow::SettingsWindow(QWidget* panel, const QString& title, const QString& name, QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint), m_scrim(new Scrim(parent)),
      m_fade(new QPropertyAnimation(this, "windowOpacity", this)) {
    setObjectName(name);
    setWindowTitle(title + " — Magnite Space");
    setUp(panel);
    if (panel->metaObject()->indexOfSignal("closeRequested()") >= 0)
        connect(panel, SIGNAL(closeRequested()), this, SLOT(reject()));
}

void SettingsWindow::setUp(QWidget* panel) {
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowModality(Qt::WindowModal);
    setMinimumSize(760, 560);
    resize(960, 662);
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(1, 1, 1, 1);
    body->addWidget(panel);
    m_scrim->hide();
    parentWidget()->installEventFilter(this);
    m_fade->setDuration(Theme::motionFastMs());
    m_fade->setEasingCurve(QEasingCurve::OutCubic);
    connect(this, &QDialog::finished, this, [this] {
        m_scrim->hide();
        setWindowOpacity(1);
        m_finishing = false;
    });
}
void SettingsWindow::positionWindow() {
    const auto parent = parentWidget();
    const auto available = parent->screen()->availableGeometry();
    // Settings gets a roomier window (sidebar plus a readable column); other utility windows stay compact.
    const bool settings = objectName() == "settingsWindow";
    const QSize wanted(qMin(settings ? 1180 : 960, qMin(parent->width() - 40, available.width() - 32)),
                       qMin(settings ? 820 : 720, qMin(parent->height() - 40, available.height() - 32)));
    resize(wanted.expandedTo(minimumSize()).boundedTo(available.size()));
    move(parent->frameGeometry().center() - rect().center());
}
void SettingsWindow::openSettings() {
    if (isVisible()) {
        raise();
        activateWindow();
        return;
    }
    m_finishing = false;
    positionWindow();
    m_scrim->setGeometry(parentWidget()->rect());
    m_scrim->show();
    m_scrim->raise();
    open();
    raise();
    activateWindow();
    animate(false);
}
bool SettingsWindow::motionRunning() const {
    return m_fade->state() == QAbstractAnimation::Running;
}
void SettingsWindow::animate(bool closing, int result) {
    m_fade->stop();
    disconnect(m_fade, &QPropertyAnimation::finished, this, nullptr);
    if (MotionValue::reduced() || QApplication::platformName() == "offscreen") {
        setWindowOpacity(1);
        if (closing)
            QDialog::done(result);
        return;
    }
    m_fade->setStartValue(closing ? windowOpacity() : .9);
    m_fade->setEndValue(closing ? .9 : 1.);
    connect(m_fade, &QPropertyAnimation::finished, this, [this, closing, result] {
        if (closing)
            QDialog::done(result);
    });
    m_fade->start();
}
void SettingsWindow::done(int result) {
    if (m_finishing)
        return;
    m_finishing = true;
    m_finishResult = result;
    animate(true, result);
}
bool SettingsWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && isVisible() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Move)) {
        m_scrim->setGeometry(parentWidget()->rect());
        positionWindow();
    }
    return QDialog::eventFilter(watched, event);
}
