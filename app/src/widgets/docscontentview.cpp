#include "widgets/docscontentview.h"
#include "theme.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainterPath>
#include <QLayout>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSettings>
#include <QTextDocument>
#include <QTextOption>
#include <QWheelEvent>
#include <cmath>

DocsCard::DocsCard(QWidget *parent) : Button(parent) {
    setObjectName("docsCard");
    setText("");
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto policy = sizePolicy();
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}
QSize DocsCard::sizeHint() const { return layout() ? layout()->sizeHint() : Button::sizeHint(); }
QSize DocsCard::minimumSizeHint() const { return QSize(0, layout() ? layout()->minimumSize().height() : 40); }
int DocsCard::heightForWidth(int width) const {
    if (!layout())
        return Button::heightForWidth(width);
    return layout()->hasHeightForWidth() ? layout()->heightForWidth(width) : layout()->sizeHint().height();
}
DocsTextView::DocsTextView(QWidget *parent, bool expand) : QTextBrowser(parent), m_expand(expand) {
    setObjectName("docsRichText");
    setFrameShape(QFrame::NoFrame);
    setOpenLinks(false);
    setOpenExternalLinks(false);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(expand ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Expanding, expand ? QSizePolicy::Fixed : QSizePolicy::Expanding);
    setMinimumWidth(0);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard | Qt::LinksAccessibleByMouse |
                            Qt::LinksAccessibleByKeyboard);
    // Reading text is selectable but never shows an editing caret.
    setCursorWidth(0);
    document()->setDocumentMargin(0);
    auto option = document()->defaultTextOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    document()->setDefaultTextOption(option);
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this] { reflow(); });
    // A reader that grows to its text never scrolls itself. The text edit sets its bar's range when
    // the text changes, before reflow() makes the view tall enough, and a range left over from that
    // would let the wheel scroll the text inside its box instead of the page around it.
    if (expand)
        connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maximum) {
            if (maximum > 0) verticalScrollBar()->setRange(0, 0);
        });
}
void DocsTextView::applyTextTheme() {
    const int size = qBound(0, QSettings().value("appearance/interfaceSize", 1).toInt(), 2);
    const qreal scale = size == 0 ? .92 : size == 2 ? 1.14 : 1.;
    QFont font(Theme::bodyFont());
    font.setPixelSize(qRound(14 * scale));
    document()->setDefaultFont(font);
    document()->setDefaultStyleSheet(
        QString("body { color:%1; font-family:'%2'; } "
                "p { margin-top:0px; margin-bottom:14px; line-height:175%; } "
                "ul, ol { margin-top:2px; margin-bottom:14px; } "
                "li { margin-bottom:7px; line-height:170%; } "
                "strong,b { color:%3; font-weight:600; } em,i { color:%3; } "
                "a { color:%4; text-decoration:underline; } "
                "table { border-collapse:collapse; margin-top:4px; margin-bottom:16px; } "
                "th { color:%3; font-weight:600; background-color:%7; text-align:left; "
                "border-bottom:1px solid %5; padding:9px 10px; } "
                "td { border-bottom:1px solid %5; padding:9px 10px; vertical-align:top; line-height:150%; } "
                "code { font-family:'%6'; background-color:%8; color:%3; } "
                "pre { font-family:'%6'; background-color:%8; color:%3; padding:10px; } "
                "h3 { color:%3; font-weight:600; margin-top:12px; margin-bottom:8px; } "
                ".article-callout { background-color:%7; margin:16px 0; padding:14px; }")
            .arg(Theme::textSecondary(), Theme::bodyFont(), Theme::textPrimary(), Theme::accentLabel(),
                 Theme::surfaceBorder(), Theme::monoFont(), Theme::surfaceFill(), Theme::insetBackground()));
    QPalette colors = palette();
    colors.setColor(QPalette::Base, Qt::transparent);
    colors.setColor(QPalette::Text, QColor(Theme::textSecondary()));
    setPalette(colors);
}
void DocsTextView::setContent(const QString &source) {
    applyTextTheme();
    QString html = source;
    html.replace("<table>", "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"7\">");
    setHtml(html);
    reflow();
}
void DocsTextView::setReferenceMarkdown(const QString &markdown) {
    applyTextTheme();
    setMarkdown(markdown);
    reflow();
}
void DocsTextView::reflow() {
    if (!m_expand || m_reflowing || viewport()->width() < 1)
        return;
    m_reflowing = true;
    document()->setTextWidth(viewport()->width());
    // Stylesheet padding and frame insets reduce the actual text viewport.
    // Include them so an expanding reader never hides its final lines.
    const int insets = qMax(0, this->height() - viewport()->height());
    const int height = qMax(1, int(std::ceil(document()->documentLayout()->documentSize().height())) + insets + 3);
    if (height != this->height())
        setFixedHeight(height);
    m_reflowing = false;
}
void DocsTextView::resizeEvent(QResizeEvent *event) {
    QTextBrowser::resizeEvent(event);
    reflow();
}
void DocsTextView::wheelEvent(QWheelEvent *event) {
    if (m_expand)
        event->ignore();
    else
        QTextBrowser::wheelEvent(event);
}
QVariant DocsTextView::loadResource(int, const QUrl &) { return {}; }

DocsDiagram::DocsDiagram(Kind kind, QWidget *parent) : QWidget(parent), m_kind(kind) {
    setObjectName("docsConceptDiagram");
    auto policy = QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setMinimumWidth(0);
    setAccessibleName(kind == Distribution ? "Illustrative dataset distribution" : "Concept illustration");
    if (kind == Learning)
        setAccessibleDescription("Context tokens lead to a model prediction over possible next tokens.");
    if (kind == Tokens)
        setAccessibleDescription("Original text is represented by a tokenizer and "
                                 "vocabulary as token IDs.");
    if (kind == LoRA)
        setAccessibleDescription("Frozen base weights plus a trainable LoRA "
                                 "adapter form the adapted model.");
    if (kind == Data)
        setAccessibleDescription("Your examples become model inputs and contribute "
                                 "to the learning signal.");
    if (kind == Distribution)
        setAccessibleDescription("Illustrative data, not your files: 800 refund requests, 180 setup "
                                 "questions, and 20 other situations.");
}
DocsDiagram::DocsDiagram(const QStringList &steps, QWidget *parent) : DocsDiagram(Steps, parent) {
    m_steps = steps.mid(0, 5);
    setAccessibleDescription(m_steps.join(" → "));
}
bool DocsDiagram::vertical(int width) const {
    const int count = m_kind == Steps ? qMax(1, int(m_steps.size())) : 3;
    return width < count * 130;
}
QSize DocsDiagram::sizeHint() const { return QSize(430, m_kind == Distribution ? 160 : 90); }
int DocsDiagram::heightForWidth(int width) const {
    if (m_kind == Distribution)
        return 160;
    const int count = m_kind == Steps ? qMax(1, int(m_steps.size())) : 3;
    return vertical(width) ? count * 56 + (count - 1) * 19 + 2 : 90;
}
void DocsDiagram::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QFont body(Theme::bodyFont());
    body.setPixelSize(11);
    p.setFont(body);
    if (m_kind == Distribution) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(Theme::surfaceFill()));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
        p.setPen(QColor(Theme::textMuted()));
        p.drawText(QRect(15, 12, width() - 30, 28), Qt::AlignLeft | Qt::AlignVCenter,
                   "Illustrative dataset · 1,000 support examples");
        const QStringList names = {"Refund requests", "Setup questions", "Other situations"};
        const int values[] = {800, 180, 20};
        const int labelWidth = qMin(140, qMax(100, width() / 3)), chartLeft = 15 + labelWidth,
                  chartWidth = qMax(1, width() - chartLeft - 58);
        for (int i = 0; i < 3; ++i) {
            const int y = 51 + i * 32;
            p.setPen(QColor(Theme::textSecondary()));
            p.drawText(QRect(15, y, labelWidth - 5, 23), Qt::AlignVCenter, names[i]);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(Theme::accentPrimary()));
            p.drawRoundedRect(QRectF(chartLeft, y + 8, qMax(3., chartWidth * values[i] / 1000.), 6), 3, 3);
            p.setPen(QColor(Theme::textMuted()));
            p.drawText(QRect(width() - 48, y, 32, 23), Qt::AlignRight | Qt::AlignVCenter, QString::number(values[i]));
        }
        return;
    }
    QStringList titles, subtitles;
    switch (m_kind) {
    case Learning:
        titles = {"Context tokens", "Model prediction", "Possible next tokens"};
        break;
    case Tokens:
        titles = {"Original text", "Tokenizer + vocabulary", "Token IDs"};
        break;
    case LoRA:
        titles = {"Base weights", "LoRA adapter", "Adapted model"};
        subtitles = {"Frozen", "Trainable", "Base + adapter"};
        break;
    case Data:
        titles = {"Your examples", "Model inputs", "Learning signal"};
        subtitles = {"Content · coverage · consistency", "Tokens · formatting · length", "What the objective rewards"};
        break;
    case Steps:
        titles = m_steps;
        break;
    default:
        break;
    }
    const int count = qMax(1, int(titles.size()));
    const bool vertical = this->vertical(width());
    const qreal gap = vertical ? 19 : 25;
    const qreal boxWidth = vertical ? width() - 2 : (width() - 2 - (count - 1) * gap) / count;
    const qreal boxHeight = vertical ? (height() - 2 - (count - 1) * gap) / count : height() - 14;
    for (int i = 0; i < count; ++i) {
        const QRectF box(vertical ? 1 : 1 + i * (boxWidth + gap), vertical ? 1 + i * (boxHeight + gap) : 7, boxWidth,
                         boxHeight);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(m_kind == Data && i < 2 ? Theme::canvasBackground() : Theme::surfaceFill()));
        p.drawRoundedRect(box, 7, 7);
        p.setPen(QColor(Theme::textPrimary()));
        QRectF text = box.adjusted(8, 8, -8, -8);
        if (!subtitles.isEmpty())
            text.setBottom(text.bottom() - (m_kind == Data ? 27 : 16));
        if (m_kind == Data) {
            const QStringList icons{"database", "file-text", "layers"};
            Theme::coloredIcon(icons[i], QColor(i == 2 ? Theme::accentLabel() : Theme::textSecondary()), 14)
                .paint(&p, QRect(qRound(box.left() + 10), qRound(box.top() + 15), 14, 14));
            text.setLeft(text.left() + 25);
        }
        p.drawText(text, Qt::AlignCenter | Qt::TextWordWrap, titles.value(i));
        if (!subtitles.isEmpty()) {
            p.setPen(QColor(Theme::textMuted()));
            QFont small = body;
            small.setPixelSize(11);
            p.setFont(small);
            p.drawText(QRectF(box.left() + 5, box.bottom() - (m_kind == Data ? 34 : 25), box.width() - 10,
                              m_kind == Data ? 28 : 17),
                       Qt::AlignCenter | Qt::TextWordWrap, subtitles.value(i));
            p.setFont(body);
        }
        if (i < count - 1) {
            p.setPen(QColor(Theme::accentLabel()));
            const QRectF arrow =
                vertical ? QRectF(0, box.bottom(), width(), gap) : QRectF(box.right(), 0, gap, height());
            p.drawText(arrow, Qt::AlignCenter, m_kind == LoRA && i == 0 ? "+" : vertical ? "↓" : "→");
        }
    }
}

QString DocsFigure::resourceFor(const QString &image, bool dark) {
    const QString themed = QStringLiteral(":/docs/images/%1-%2.png").arg(image, dark ? "dark" : "light");
    return QFile::exists(themed) ? themed : QStringLiteral(":/docs/images/%1.png").arg(image);
}
DocsFigure::DocsFigure(const QString &image, const QString &caption, QWidget *parent) : QWidget(parent) {
    setObjectName("docsFigure");
    m_pixmap = QPixmap(resourceFor(image, Theme::isDark()));
    auto policy = QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setMinimumWidth(0);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAccessibleName(caption.isEmpty() ? QStringLiteral("Screenshot") : caption);
    setAccessibleDescription("Screenshot of Magnite Space. Press Enter to view it full size.");
    setToolTip("View full size");
}
QSize DocsFigure::sizeHint() const {
    const int width = m_pixmap.isNull() ? 400 : int(m_pixmap.width() / m_pixmap.devicePixelRatio());
    return {width, heightForWidth(width)};
}
int DocsFigure::heightForWidth(int width) const {
    if (m_pixmap.isNull() || m_pixmap.width() == 0)
        return 60;
    return qRound(double(width) * m_pixmap.height() / m_pixmap.width()) + 2;
}
void DocsFigure::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal radius = Theme::cornerRadiusSmall() + 2;
    QPainterPath clip;
    clip.addRoundedRect(frame, radius, radius);
    painter.save();
    painter.setClipPath(clip);
    if (m_pixmap.isNull())
        painter.fillRect(rect(), QColor(Theme::surfaceFill()));
    else
        painter.drawPixmap(rect(), m_pixmap);
    painter.restore();
    QColor edge(hasFocus() || m_hover ? Theme::accentLabel() : Theme::divider());
    painter.setPen(QPen(edge, hasFocus() ? 2 : 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame, radius, radius);
}
void DocsFigure::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
        emit activated();
}
void DocsFigure::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        emit activated();
        return;
    }
    QWidget::keyPressEvent(event);
}
void DocsFigure::enterEvent(QEnterEvent *event) {
    m_hover = true;
    update();
    QWidget::enterEvent(event);
}
void DocsFigure::leaveEvent(QEvent *event) {
    m_hover = false;
    update();
    QWidget::leaveEvent(event);
}
