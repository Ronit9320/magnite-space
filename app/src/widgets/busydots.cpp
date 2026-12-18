#include "widgets/busydots.h"
#include "theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSettings>

namespace {
bool reducedMotion() { return QSettings().value("appearance/studio3ReducedMotion", false).toBool(); }
}

BusyDots::BusyDots(int diameter, QWidget *parent) : QWidget(parent) {
    setObjectName("busyDots");
    setFixedSize(diameter, diameter);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAccessibleName(tr("Working"));
    connect(&m_timer, &QTimer::timeout, this, [this] { update(); });
}

void BusyDots::setRunning(bool running) {
    m_running = running;
    setVisible(running);
    updateTimer();
}

void BusyDots::updateTimer() {
    if (m_running && isVisible() && !reducedMotion()) {
        if (!m_timer.isActive()) {
            m_elapsed.start();
            m_timer.start(33);
        }
    } else {
        m_timer.stop();
    }
    update();
}

void BusyDots::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    updateTimer();
}

void BusyDots::hideEvent(QHideEvent *event) {
    m_timer.stop();
    QWidget::hideEvent(event);
}

void BusyDots::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal size = qMin(width(), height());
    painter.translate(width() / 2.0, height() / 2.0);
    if (m_timer.isActive()) painter.rotate(360.0 * (m_elapsed.elapsed() % 1200) / 1200.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(Theme::accentPrimary()));
    // Proportions of the original 20 px mark: orbit 6, dot radius 2.2.
    const qreal orbit = size * 0.3, radius = size * 0.11;
    for (qreal opacity : {1.0, 0.75, 0.5}) {
        painter.setOpacity(opacity);
        painter.drawEllipse(QPointF(0, -orbit), radius, radius);
        painter.rotate(120);
    }
}

BusyMessage::BusyMessage(QWidget *parent)
    : QWidget(parent), m_dots(new BusyDots(16, this)), m_text(new QLabel(this)) {
    setObjectName("busyMessage");
    m_text->setObjectName("busyMessageText");
    m_text->setTextFormat(Qt::PlainText);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    row->addWidget(m_dots, 0, Qt::AlignVCenter);
    row->addWidget(m_text, 1, Qt::AlignVCenter);
    QWidget::hide();
}

void BusyMessage::start(const QString &text) {
    m_text->setText(text);
    setAccessibleName(text);
    m_dots->setRunning(true);
    show();
}

void BusyMessage::stop() {
    hide();
    m_dots->setRunning(false);
}

QString BusyMessage::text() const { return m_text->text(); }
