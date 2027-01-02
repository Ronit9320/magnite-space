#include "widgets/contextmeter.h"

#include "theme.h"
#include "widgets/motion.h"

#include <QEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include "widgets/button.h"
#include <QtGlobal>

namespace ContextMeterLogic {

Level levelFor(double fill) {
    if (fill < 0.70) return Level::Ok;
    if (fill <= 0.90) return Level::Warn;
    return Level::Critical;
}

bool shouldCompact(double fill, int autoCompactPercent) {
    if (autoCompactPercent < 70 || autoCompactPercent > 90 || autoCompactPercent % 5 != 0) return false;
    return fill >= autoCompactPercent / 100.0;
}

Style parseStyle(const QString &key) {
    if (key == "bar") return Style::Bar;
    if (key == "ringBanner") return Style::RingBanner;
    if (key == "off") return Style::Off;
    return Style::Ring;
}

QString styleKey(Style style) {
    switch (style) {
    case Style::Bar: return "bar";
    case Style::RingBanner: return "ringBanner";
    case Style::Off: return "off";
    case Style::Ring: break;
    }
    return "ring";
}

int parseAutoCompact(const QVariant &stored) {
    bool ok = false;
    const int value = stored.toInt(&ok);
    if (ok && (value == 0 || (value >= 70 && value <= 90 && value % 5 == 0))) return value;
    return 85;
}

static QString grouped(int value) { return QLocale(QLocale::English).toString(value); }

QString usageText(int used, int reserved, int limit, bool exact) {
    Q_UNUSED(reserved);
    return QString("%1%2 / %3 tokens").arg(exact ? "" : "~", grouped(used), grouped(limit));
}

QString compactTokens(int tokens) {
    if (tokens < 1000) return QString::number(qMax(0, tokens));
    if (tokens >= 10000) return QString::number(qRound(tokens / 1000.0)) + "k";
    QString value = QString::number(tokens / 1000.0, 'f', 1);
    if (value.endsWith(".0")) value.chop(2);
    return value + "k";
}

}  // namespace ContextMeterLogic

namespace {

using ContextMeterLogic::Level;

QColor levelColor(Level level) {
    switch (level) {
    case Level::Warn: return QColor(Theme::statusWarning());
    case Level::Critical: return QColor(Theme::statusError());
    case Level::Ok: break;
    }
    return QColor(Theme::statusSuccess());
}

// Fill indicator shared by ring and bar: paints from the current theme every time.
class FillWidget : public QWidget {
public:
    FillWidget(bool ring, QWidget *parent = nullptr) : QWidget(parent), m_ring(ring) {
        if (ring) setFixedSize(22, 22);
        else setFixedHeight(4);
    }
    void setFill(double fill, Level level) { m_fill = qBound(0.0, fill, 1.0); m_level = level; update(); }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor track(Theme::meterTrack());
        const QColor color = levelColor(m_level);
        if (m_ring) {
            const QRectF box = QRectF(rect()).adjusted(2, 2, -2, -2);
            QPen pen(track, 3);
            pen.setCapStyle(Qt::FlatCap);
            p.setPen(pen);
            p.drawEllipse(box);
            pen.setColor(color);
            p.setPen(pen);
            p.drawArc(box, 90 * 16, -qRound(m_fill * 360 * 16));
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(track);
            p.drawRoundedRect(rect(), 2, 2);
            p.setBrush(color);
            p.drawRoundedRect(QRectF(0, 0, width() * m_fill, height()), 2, 2);
        }
    }

private:
    bool m_ring;
    double m_fill = 0.0;
    Level m_level = Level::Ok;
};

// The ring, opened up: on hover the chip grows into a card with a large dial and what fills the context.
// It is drawn inside the window rather than as a popup, so it takes no focus and cannot be misplaced. It stays
// open while the pointer is on the chip or anywhere on the card.
class ContextCard : public QWidget {
public:
    struct Row { QString name, value; QColor mark; };
    struct Content {
        double used = 0, reserved = 0;   // of the whole context, 0..1
        QColor color;
        QString percent, left, limit, note;
        QList<Row> rows;
    };

    explicit ContextCard(QWidget *ring) : QWidget(ring->window()), m_ring(ring), m_growth(this, [this](qreal) { place(); }) {
        setObjectName("contextCard");
        setFocusPolicy(Qt::NoFocus);
        hide();
    }
    void setContent(const Content &content) { m_content = content; if (isVisible()) place(); }
    const Content &content() const { return m_content; }
    void open() {
        if (parentWidget() != m_ring->window()) setParent(m_ring->window());
        m_closing = false;
        if (!isVisible()) m_growth.snap(0);
        show();
        raise();
        m_growth.to(1, true, Theme::motionStandardMs());
    }
    void close() {
        m_closing = true;
        m_growth.to(0, isVisible(), Theme::motionFastMs());
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal t = m_growth.value();
        p.setPen(QColor(Theme::popupBorder()));
        p.setBrush(QColor(Theme::surfaceFill()));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);   // the chip's own corners

        // The dial grows from the chip's small ring to the large one.
        const auto mix = [t](qreal from, qreal to) { return from + (to - from) * t; };
        const QRectF dial(mix(10, kPad), mix((m_chip.height() - 18) / 2.0, kPad), mix(18, kDial), mix(18, kDial));
        const qreal stroke = mix(3, 7);
        const QRectF arc = dial.adjusted(stroke / 2, stroke / 2, -stroke / 2, -stroke / 2);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(Theme::meterTrack()), stroke, Qt::SolidLine, Qt::FlatCap));
        p.drawEllipse(arc);
        const int used = qRound(qBound(0.0, m_content.used, 1.0) * 360 * 16);
        const int reserved = qRound(qBound(0.0, m_content.reserved, 1.0 - qBound(0.0, m_content.used, 1.0)) * 360 * 16);
        p.setPen(QPen(reserveColor(m_content.color), stroke, Qt::SolidLine, Qt::FlatCap));
        p.drawArc(arc, 90 * 16 - used, -reserved);
        p.setPen(QPen(m_content.color, stroke, Qt::SolidLine, Qt::FlatCap));
        p.drawArc(arc, 90 * 16, -used);

        // The words come in once there is room for them.
        p.setOpacity(qBound(0.0, (t - 0.45) / 0.55, 1.0));
        if (t <= 0.45) return;
        const auto text = [&p, this](const QRectF &box, const QString &words, const QColor &ink, int px, int weight, Qt::Alignment align) {
            QFont face(font());
            face.setPixelSize(px);
            face.setWeight(QFont::Weight(weight));
            p.setFont(face);
            p.setPen(ink);
            p.drawText(box, int(align | Qt::AlignVCenter), words);
        };
        const QColor strong(Theme::textPrimary()), quiet(Theme::textMuted()), body(Theme::textSecondary());
        text(dial, m_content.percent, strong, 16, QFont::Medium, Qt::AlignHCenter);
        const qreal beside = kPad + kDial + 16, right = kWidth - kPad;
        text({beside, kPad + 14.0, right - beside, 24}, m_content.left, strong, 16, QFont::Medium, Qt::AlignLeft);
        text({beside, kPad + 38.0, right - beside, 20}, m_content.limit, quiet, 12, QFont::Normal, Qt::AlignLeft);
        qreal y = kPad + kDial + 14;
        for (const Row &row : m_content.rows) {
            p.setPen(Qt::NoPen);
            p.setBrush(row.mark);
            p.drawRoundedRect(QRectF(kPad, y + kRow / 2.0 - 4, 8, 8), 2, 2);
            text({kPad + 16.0, y, right - kPad - 16.0, qreal(kRow)}, row.name, body, 13, QFont::Normal, Qt::AlignLeft);
            text({qreal(kPad), y, right - kPad, qreal(kRow)}, row.value, strong, 13, QFont::Medium, Qt::AlignRight);
            y += kRow;
        }
        if (m_content.note.isEmpty()) return;
        p.setPen(QColor(Theme::divider()));
        p.drawLine(QPointF(kPad, y + 8.5), QPointF(right, y + 8.5));
        text({qreal(kPad), y + 14, right - kPad, 20}, m_content.note, quiet, 12, QFont::Normal, Qt::AlignLeft);
    }

private:
    static constexpr int kWidth = 292, kPad = 16, kDial = 76, kRow = 24;

public:
    static QColor reserveColor(QColor color) { color.setAlphaF(0.4f); return color; }

private:
    // Between the chip's own box and the full card, its top right corner staying on the chip's.
    void place() {
        if (m_closing && m_growth.value() <= 0.001) { hide(); return; }
        if (!m_ring) return;
        m_chip = QRect(m_ring->mapTo(m_ring->window(), QPoint(0, 0)), m_ring->size());
        const int height = kPad + kDial + 14 + kRow * int(m_content.rows.size()) + (m_content.note.isEmpty() ? 12 : 44);
        int x = qMin(m_chip.right() + 1, parentWidget()->width() - 8) - kWidth;
        const QRect full(qMax(8, x), m_chip.top(), kWidth, height);
        const qreal t = m_growth.value();
        const auto mix = [t](int from, int to) { return qRound(from + (to - from) * t); };
        setGeometry(mix(m_chip.x(), full.x()), full.y(), mix(m_chip.width(), full.width()), mix(m_chip.height(), full.height()));
        update();
    }

    QPointer<QWidget> m_ring;
    QRect m_chip;
    Content m_content;
    bool m_closing = false;
    MotionValue m_growth;
};

class BannerFrame : public QFrame {
public:
    using QFrame::QFrame;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor fill(Theme::statusError());
        fill.setAlpha(36);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), Theme::cornerRadiusSmall(), Theme::cornerRadiusSmall());
    }
};

}  // namespace

ContextMeter::ContextMeter(QObject *parent) : QObject(parent) {
    // The ring is a small chip: the dial, then the use as "3.1k / 8k" (C1).
    auto *ring = new QFrame;
    ring->setObjectName("contextRing");
    auto *ringLayout = new QHBoxLayout(ring);
    ringLayout->setContentsMargins(8, 2, 10, 2);
    ringLayout->setSpacing(6);
    m_dial = new FillWidget(true, ring);
    m_dial->setObjectName("contextRingDial");
    ringLayout->addWidget(m_dial);
    m_ringText = new QLabel(ring);
    m_ringText->setObjectName("contextRingText");
    ringLayout->addWidget(m_ringText);
    m_ring = ring;
    ring->setFocusPolicy(Qt::TabFocus);   // the details are there for the keyboard too
    ring->setAccessibleName(tr("Context used"));
    ring->installEventFilter(this);
    m_hover = new QTimer(this);   // passing over the chip on the way elsewhere does not open it
    m_hover->setSingleShot(true);
    m_hover->setInterval(120);
    connect(m_hover, &QTimer::timeout, this, &ContextMeter::openDetails);
    // The card opens over the chip, so the pointer changes hands between them; only when it is on neither for
    // a moment does the card close.
    m_leave = new QTimer(this);
    m_leave->setSingleShot(true);
    m_leave->setInterval(180);
    connect(m_leave, &QTimer::timeout, this, [this] {
        if (!m_card || (m_ring && m_ring->underMouse()) || m_card->underMouse()) return;
        static_cast<ContextCard *>(m_card.data())->close();
    });

    m_bar = new QWidget;
    m_bar->setObjectName("contextBar");
    auto *barLayout = new QHBoxLayout(m_bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(Theme::spacingBase() * 2);
    auto *track = new FillWidget(false, m_bar);
    track->setObjectName("contextBarTrack");
    barLayout->addWidget(track, 1, Qt::AlignVCenter);
    m_barText = new QLabel(m_bar);
    m_barText->setObjectName("contextBarText");
    barLayout->addWidget(m_barText);

    auto *banner = new BannerFrame;
    banner->setObjectName("contextBanner");
    auto *bannerLayout = new QHBoxLayout(banner);
    bannerLayout->setContentsMargins(12, 8, 12, 8);
    m_bannerText = new QLabel(banner);
    m_bannerText->setObjectName("contextBannerText");
    m_bannerText->setWordWrap(true);
    bannerLayout->addWidget(m_bannerText, 1);
    auto *newChat = new Button("Start new chat", banner);
    newChat->setObjectName("contextBannerNewChat");
    connect(newChat, &QPushButton::clicked, this, &ContextMeter::newChatRequested);
    bannerLayout->addWidget(newChat);
    m_banner = banner;

    refresh();
}

ContextMeter::~ContextMeter() {
    // Pieces placed in a layout belong to their parent now; delete only the ones never placed.
    for (const QPointer<QWidget> &widget : {m_ring, m_bar, m_banner})
        if (widget && !widget->parentWidget()) delete widget;
}

bool ContextMeter::eventFilter(QObject *watched, QEvent *event) {
    if (m_card && watched == m_card) {
        if (event->type() == QEvent::Enter) {
            m_leave->stop();
            openDetails();   // it may have been on its way out
        } else if (event->type() == QEvent::Leave) {
            m_leave->start();
        }
    } else if (watched == m_ring) {
        switch (event->type()) {
        case QEvent::Enter: m_leave->stop(); m_hover->start(); break;
        case QEvent::FocusIn: {   // reached with Tab; a window that merely opens with it focused shows nothing
            const auto reason = static_cast<QFocusEvent *>(event)->reason();
            if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason) openDetails();
            break;
        }
        case QEvent::Leave:
        case QEvent::FocusOut:
            m_hover->stop();
            m_leave->start();
            break;
        case QEvent::Hide:
            m_hover->stop();
            if (m_card) static_cast<ContextCard *>(m_card.data())->close();
            break;
        default: break;
        }
    }
    return QObject::eventFilter(watched, event);
}

void ContextMeter::openDetails() {
    if (!m_ring || !m_hasUsage || !m_ring->isVisible()) return;
    if (!m_card) {
        m_card = new ContextCard(m_ring);
        m_card->installEventFilter(this);
    }
    refreshCard();
    static_cast<ContextCard *>(m_card.data())->open();
}

QStringList ContextMeter::details() const {
    if (!m_hasUsage) return {};
    const QLocale english(QLocale::English);
    const QString about = m_exact ? QString() : QStringLiteral("~");
    return {about + QString::number(qMin(999, qRound(fill() * 100))) + "% used", about + english.toString(remaining()) + " tokens left",
            "of " + english.toString(m_limit), "This chat: " + about + english.toString(m_used),
            "Kept for the reply: " + english.toString(m_reserved), note()};
}

QString ContextMeter::note() const {
    if (const QString warning = m_reserved >= m_limit ? warningText() : QString(); !warning.isEmpty()) return warning + ".";
    if (m_autoCompact > 0) return tr("Older messages are summarized at %1%.").arg(m_autoCompact);
    return m_exact ? QString() : tr("Estimated until the model counts it.");
}

void ContextMeter::refreshCard() {
    if (!m_card || !m_hasUsage) return;
    const QLocale english(QLocale::English);
    const QString about = m_exact ? QString() : QStringLiteral("~");
    ContextCard::Content content;
    content.used = double(m_used) / m_limit;
    content.reserved = double(m_reserved) / m_limit;
    content.color = levelColor(level());
    const QStringList lines = details();
    content.percent = lines.at(0).section(QLatin1Char(' '), 0, 0);
    content.left = lines.at(1);
    content.limit = lines.at(2);
    content.rows = {{tr("This chat"), about + english.toString(m_used), content.color},
                    {tr("Kept for the reply"), english.toString(m_reserved), ContextCard::reserveColor(content.color)},
                    {tr("Free"), about + english.toString(remaining()), QColor(Theme::meterTrack())}};
    content.note = note();
    static_cast<ContextCard *>(m_card.data())->setContent(content);
}

QWidget *ContextMeter::ring() const { return m_ring; }
QWidget *ContextMeter::bar() const { return m_bar; }
QWidget *ContextMeter::banner() const { return m_banner; }

void ContextMeter::setStyle(Style style) {
    m_style = style;
    refresh();
}

void ContextMeter::setAutoCompact(int percent) {
    m_autoCompact = percent;
    refresh();
}

void ContextMeter::setUsage(int used, int reserved, int limit, bool exact) {
    if (limit <= 0) {
        clearUsage();
        return;
    }
    m_used = used;
    m_reserved = reserved;
    m_limit = limit;
    m_exact = exact;
    m_hasUsage = true;
    refresh();
}

void ContextMeter::clearUsage() {
    m_hasUsage = false;
    m_used = m_reserved = m_limit = 0;
    refresh();
}

double ContextMeter::fill() const {
    return m_hasUsage && m_limit > 0 ? double(m_used + m_reserved) / m_limit : 0.0;
}

int ContextMeter::remaining() const {
    return m_hasUsage ? qMax(0, m_limit - m_used - m_reserved) : 0;
}

ContextMeter::Level ContextMeter::level() const { return ContextMeterLogic::levelFor(fill()); }

QString ContextMeter::warningText() const {
    if (!m_hasUsage) return QString();
    if (m_reserved >= m_limit) return "Reduce Response tokens";
    switch (level()) {
    case Level::Ok: return QString();
    case Level::Warn: return "Context is getting full.";
    case Level::Critical:
        return m_autoCompact > 0 ? "Context is almost full. Older messages will be compacted when you send."
                                 : "Context is almost full. The next message may fail.";
    }
    return QString();
}

void ContextMeter::refresh() {
    const bool ringShown = m_hasUsage && (m_style == Style::Ring || m_style == Style::RingBanner);
    const bool barShown = m_hasUsage && m_style == Style::Bar;
    const bool bannerShown = m_hasUsage && m_style == Style::RingBanner && level() == Level::Critical;

    if (m_hasUsage) {
        const double f = fill();
        const Level lv = level();
        static_cast<FillWidget *>(m_dial)->setFill(f, lv);
        m_ringText->setText((m_exact ? QString() : QStringLiteral("~")) + ContextMeterLogic::compactTokens(m_used) + " / " +
                            ContextMeterLogic::compactTokens(m_limit));
        if (auto *track = m_bar->findChild<QWidget *>("contextBarTrack")) static_cast<FillWidget *>(track)->setFill(f, lv);
        m_ring->setAccessibleDescription(details().join(", "));
        refreshCard();
        m_barText->setText(ContextMeterLogic::usageText(m_used, m_reserved, m_limit, m_exact) +
                           QString(" · %1 reserved for reply").arg(QLocale(QLocale::English).toString(m_reserved)));
        m_bannerText->setText(warningText());
    } else {
        m_ring->setAccessibleDescription(QString());
        if (m_card) m_card->hide();
        m_ringText->clear();
        m_barText->clear();
        m_bannerText->clear();
    }
    m_ring->setVisible(ringShown);
    m_bar->setVisible(barShown);
    m_banner->setVisible(bannerShown);
}
