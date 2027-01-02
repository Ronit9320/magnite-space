#include "widgets/replyview.h"

#include "codecolors.h"
#include "markdown_text.h"
#include "theme.h"
#include "widgets/button.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QEvent>
#include <QFontInfo>
#include <QPainter>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>
#include <QTimer>
#include <QWheelEvent>
#include <cmath>

namespace {
// Spacing in pixels, tuned for the 16px reading size.
constexpr int kParagraphGap = 14;
constexpr int kItemGap = 6;
constexpr int kRuleGap = 22;
constexpr int kHeadingAbove = 24;
constexpr int kHeadingBelow = 8;
constexpr int kListIndent = 28;
constexpr int kQuoteIndent = 16;
constexpr int kCodePadX = 16;
constexpr int kCodePadY = 14;
constexpr int kCodeHeader = 36;
constexpr int kCodeGap = 18;      // under a code card
constexpr int kCardRadius = 10;
constexpr int kTextLine = 122;    // percent of the font's own line height
constexpr int kCodeLine = 116;

bool isCode(const QTextBlock &block) { return block.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage); }
bool isQuote(const QTextBlock &block) { return block.blockFormat().intProperty(QTextFormat::BlockQuoteLevel) > 0; }
bool isRule(const QTextBlock &block) { return block.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth); }
// Lines that hold nothing: the one MarkdownText::prepare() puts between two code blocks that touch, and
// those Qt adds in a table's first cell and after a table.
bool isSpacer(const QTextBlock &block) {
    return !isCode(block) && !isRule(block) && !block.textList() && (block.text().isEmpty() || block.text() == QString(QChar(QChar::Nbsp)));
}

QString languageLabel(const QString &language) {
    static const QHash<QString, QString> names{{"py", "Python"}, {"python", "Python"}, {"js", "JavaScript"}, {"javascript", "JavaScript"},
        {"ts", "TypeScript"}, {"typescript", "TypeScript"}, {"cpp", "C++"}, {"c++", "C++"}, {"c", "C"}, {"cs", "C#"}, {"csharp", "C#"},
        {"sh", "Shell"}, {"shell", "Shell"}, {"bash", "Bash"}, {"json", "JSON"}, {"yaml", "YAML"}, {"yml", "YAML"}, {"html", "HTML"},
        {"css", "CSS"}, {"sql", "SQL"}, {"xml", "XML"}, {"go", "Go"}, {"rust", "Rust"}, {"rs", "Rust"}, {"java", "Java"},
        {"md", "Markdown"}, {"markdown", "Markdown"}, {"php", "PHP"}, {"toml", "TOML"}};
    if (language.isEmpty()) return QStringLiteral("Code");
    const QString known = names.value(language.toLower());
    return known.isEmpty() ? language.left(24) : known;
}
}

ReplyView::ReplyView(QWidget *parent) : QTextBrowser(parent) {
    setObjectName(QStringLiteral("chatBubbleText"));
    setAccessibleName(QStringLiteral("Model response"));
    auto *closed = new MarkdownText::detail::ClosedDocument;
    closed->setParent(this);
    setDocument(closed);
    document()->setUndoRedoEnabled(false);
    document()->setDocumentMargin(0);
    document()->setIndentWidth(kListIndent);
    setFrameShape(QFrame::NoFrame);
    setOpenLinks(false);
    setTabChangesFocus(true);
    setCursorWidth(0);   // selectable, never edited
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    viewport()->setAutoFillBackground(false);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard | Qt::LinksAccessibleByMouse |
                            Qt::LinksAccessibleByKeyboard);
    // The owner makes the view as tall as its text, so a range left from before that must not scroll it.
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maximum) {
        if (maximum > 0) verticalScrollBar()->setRange(0, 0);
    });
    connect(this, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        const QString scheme = url.scheme().toLower();
        if (scheme == "https" || scheme == "http") QDesktopServices::openUrl(url);
    });
    // The text of a link may say anything: its address shows on hover.
    connect(this, &QTextBrowser::highlighted, this, [this](const QUrl &url) {
        setToolTip(url.isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(url.toDisplayString().left(300).toHtmlEscaped()));
    });
}

QVariant ReplyView::loadResource(int, const QUrl &) { return QByteArray(); }

void ReplyView::setReply(const QString &text) {
    if (text == m_reply && !document()->isEmpty()) return;
    m_reply = text;
    m_faded = false;
    build();
}

void ReplyView::fadeEnd(const QList<Faded> &spans) {
    if (spans.isEmpty() && !m_faded) return;
    m_faded = !spans.isEmpty();
    int end = document()->characterCount() - 1, first = end;
    for (const Faded &span : spans) first -= span.length;
    QTextBlock block = document()->findBlock(qMax(0, first));
    if (block.previous().isValid()) block = block.previous();   // the block the fade has just left is put back
    for (; block.isValid(); block = block.next()) {
        if (isCode(block)) continue;   // it has its own colours, and its card is there already
        QList<QTextLayout::FormatRange> ranges;
        int to = end;
        for (const Faded &span : spans) {
            const int from = to - span.length;
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment part = it.fragment();
                const int start = qMax(from, part.position()), stop = qMin(to, part.position() + part.length());
                if (start >= stop) continue;
                QTextLayout::FormatRange range;
                range.start = start - block.position();
                range.length = stop - start;
                QColor ink = part.charFormat().hasProperty(QTextFormat::ForegroundBrush) ? part.charFormat().foreground().color()
                                                                                         : QColor(Theme::textPrimary());
                ink.setAlphaF(float(qBound(0.0, span.shown, 1.0)));
                range.format.setForeground(ink);
                ranges.append(range);
            }
            to = from;
        }
        if (!ranges.isEmpty() || !block.layout()->formats().isEmpty()) block.layout()->setFormats(ranges);
    }
    viewport()->update();
}

qreal ReplyView::flowHeight() const {
    return document()->documentLayout()->documentSize().height() + (isCode(document()->lastBlock()) ? kCodePadY : 0);
}

int ReplyView::gap(const ReplyView &above, const ReplyView &below) {
    const QTextBlock last = above.document()->lastBlock(), first = below.document()->firstBlock();
    if (isCode(first)) return isCode(last) ? kCodeGap + kParagraphGap : above.m_rules.contains(last.blockNumber()) ? kRuleGap : kParagraphGap;
    if (isCode(last)) return kCodeGap;
    const int under = last.blockFormat().headingLevel() > 0 ? kHeadingBelow : above.m_rules.contains(last.blockNumber()) ? kRuleGap : kParagraphGap;
    const int over = first.blockFormat().headingLevel() > 0 ? kHeadingAbove : below.m_rules.contains(first.blockNumber()) ? kRuleGap : 0;
    return qMax(under, over);
}

void ReplyView::build() {
    QScopedValueRollback<bool> building(m_building, true);
    ensurePolished();
    document()->setDefaultFont(font());
    document()->setMarkdown(MarkdownText::prepare(m_reply));
    QPalette colors = palette();
    colors.setColor(QPalette::Text, QColor(Theme::textPrimary()));
    colors.setColor(QPalette::Link, QColor(Theme::accentLabel()));
    colors.setColor(QPalette::Base, Qt::transparent);
    if (colors != palette()) setPalette(colors);
    QTextCursor batch(document());
    batch.beginEditBlock();   // laid out once, at the end, rather than after every change
    joinLines();
    takeListMarkers();
    styleBlocks();
    styleTables();
    batch.endEditBlock();
    for (int i = 0; i < m_cards.size(); ++i) {
        if (i == m_copyButtons.size()) {
            auto *button = new Button(QStringLiteral("Copy"), viewport());
            button->setObjectName(QStringLiteral("codeCopy"));
            button->setFlat(true);
            button->setFocusPolicy(Qt::TabFocus);
            button->setCursor(Qt::PointingHandCursor);
            button->setAccessibleName(QStringLiteral("Copy code"));
            button->setProperty("themeIcon", "copy");
            button->setIconSize(QSize(14, 14));
            button->setIcon(Theme::coloredIcon(QStringLiteral("copy"), QColor(Theme::textMuted()), 14));
            connect(button, &QPushButton::clicked, this, [this, i, button] {
                if (i >= m_cards.size()) return;
                QApplication::clipboard()->setText(m_cards.at(i).text);
                button->setText(QStringLiteral("Copied"));
                placeCards();
                QTimer::singleShot(1500, button, [this, button] { button->setText(QStringLiteral("Copy")); placeCards(); });
            });
            m_copyButtons.append(button);
        }
        m_cards[i].copy = m_copyButtons.at(i);
        highlight(m_cards.at(i));
    }
    for (int i = 0; i < m_copyButtons.size(); ++i) m_copyButtons.at(i)->setVisible(i < m_cards.size());
    if (m_width > 0) layoutFor(m_width);
}

// Lines parted only by a line break belong to one paragraph (or one list item).
void ReplyView::joinLines() {
    for (QTextBlock block = document()->begin(); block.isValid();) {
        if (!block.next().isValid() || isCode(block) || !block.text().endsWith(MarkdownText::kLineBreak)) {
            block = block.next();
            continue;
        }
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::EndOfBlock);
        cursor.movePosition(QTextCursor::Left);
        cursor.setPosition(block.next().position(), QTextCursor::KeepAnchor);
        cursor.insertText(QString(QChar(QChar::LineSeparator)));
        block = document()->findBlock(cursor.position());   // the joined paragraph may go on further
    }
}

// Remembers each list item's number, bullet or task box, and takes Qt's own away.
void ReplyView::takeListMarkers() {
    m_markers.clear();
    QList<QTextList *> lists;
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        QTextList *list = block.textList();
        if (!list) continue;
        if (!lists.contains(list)) lists.append(list);
        const bool numbered = list->format().style() <= QTextListFormat::ListDecimal;
        const int task = int(block.blockFormat().marker());
        m_markers.append({block.blockNumber(), numbered && !task ? QString::number(qMax(0, list->format().start()) + list->itemNumber(block)) + QLatin1Char('.') : QString(), task, {}});
    }
    for (QTextList *list : lists) {
        QTextListFormat format = list->format();
        format.setStyle(QTextListFormat::ListStyleUndefined);
        list->setFormat(format);
    }
}

void ReplyView::styleBlocks() {
    m_cards.clear();
    m_rules.clear();
    const QFont base = font();
    const int size = QFontInfo(base).pixelSize();
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        const QTextBlock next = block.next(), previous = block.previous();
        QTextBlockFormat format = block.blockFormat();
        QTextCharFormat ink;   // merged over the whole block
        format.setTopMargin(0);
        format.setBottomMargin(next.isValid() ? kParagraphGap : 0);
        format.setLineHeight(kTextLine, QTextBlockFormat::ProportionalHeight);
        cursor.setPosition(block.position());
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);

        if (isCode(block)) {
            const bool opens = !previous.isValid() || !isCode(previous);
            const bool closes = !next.isValid() || !isCode(next);
            if (opens) m_cards.append({block.blockNumber(), block.blockNumber(), format.stringProperty(QTextFormat::BlockCodeLanguage), {}, {}, nullptr});
            CodeCard &card = m_cards.last();
            card.last = block.blockNumber();
            card.text += (opens ? QString() : QStringLiteral("\n")) + block.text();
            format.setNonBreakableLines(false);   // a long line wraps: the card never scrolls sideways
            format.setLineHeight(kCodeLine, QTextBlockFormat::ProportionalHeight);
            format.setLeftMargin(kCodePadX);
            format.setRightMargin(kCodePadX);
            format.setTopMargin(opens ? kCodeHeader + kCodePadY + (previous.isValid() ? kParagraphGap : 0) : 0);
            format.setBottomMargin(closes ? kCodePadY + (next.isValid() ? kCodeGap : 0) : 0);
            QFont mono(Theme::monoFont());
            mono.setPixelSize(qRound(size * 0.82));
            ink.setFont(mono, QTextCharFormat::FontPropertiesSpecifiedOnly);
            ink.setForeground(QColor(Theme::textPrimary()));
            cursor.setBlockFormat(format);
            cursor.mergeCharFormat(ink);
            cursor.mergeBlockCharFormat(ink);   // an empty line keeps the code's height
            continue;
        }
        if (isSpacer(block)) {
            format.setLineHeight(0, QTextBlockFormat::FixedHeight);
            format.setBottomMargin(0);
            cursor.setBlockFormat(format);
            continue;
        }
        if (const int level = format.headingLevel(); level > 0) {
            static constexpr qreal kScale[] = {1.5, 1.28, 1.14, 1.0, 1.0, 1.0};
            QFont heading(Theme::headingFont());
            heading.setPixelSize(qRound(size * kScale[qBound(1, level, 6) - 1]));
            heading.setWeight(QFont::DemiBold);
            ink.setFont(heading, QTextCharFormat::FontPropertiesSpecifiedOnly);
            format.setTopMargin(previous.isValid() ? kHeadingAbove : 0);
            format.setBottomMargin(next.isValid() ? kHeadingBelow : 0);
            format.setLineHeight(106, QTextBlockFormat::ProportionalHeight);
            QTextCharFormat plain = block.begin().atEnd() ? QTextCharFormat() : block.begin().fragment().charFormat();
            plain.clearProperty(QTextFormat::FontSizeAdjustment);   // Qt's own heading size, which would win
            plain.merge(ink);
            cursor.setCharFormat(plain);
        } else if (block.textList()) {
            format.setMarker(QTextBlockFormat::MarkerType::NoMarker);
            // Items sit together; a different list at the same level is a new block of its own.
            if (next.textList() && (next.textList() == block.textList() || next.textList()->format().indent() != block.textList()->format().indent()))
                format.setBottomMargin(kItemGap);
        } else if (isQuote(block)) {
            format.setLeftMargin(kQuoteIndent * format.intProperty(QTextFormat::BlockQuoteLevel));
            format.setRightMargin(0);
            ink.setForeground(QColor(Theme::textSecondary()));
            cursor.mergeCharFormat(ink);
        } else if (isRule(block)) {
            m_rules.append(block.blockNumber());
            format.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
            format.setLineHeight(1, QTextBlockFormat::FixedHeight);
            format.setTopMargin(kRuleGap);
            format.setBottomMargin(next.isValid() ? kRuleGap : 0);
        }
        if (cursor.currentTable()) format.setBottomMargin(0);   // the cell's own padding spaces it
        cursor.setBlockFormat(format);

        // Bold is the body font's Medium (nothing heavier is bundled, and a made-up bold looks smeared); inline
        // code is the mono font on a tint (painted behind it); links take the accent.
        struct Span { int from, length; QTextCharFormat format; };
        QList<Span> spans;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            const QTextCharFormat was = part.charFormat();
            QTextCharFormat now;
            if (was.fontFixedPitch()) {
                now.setFontFamilies({Theme::monoFont()});
                now.setProperty(QTextFormat::FontPixelSize, qRound(size * 0.84));
            } else if (was.fontWeight() > QFont::Medium && format.headingLevel() == 0) {
                now.setFontWeight(QFont::Medium);
            }
            if (was.isAnchor()) {
                now.setForeground(QColor(Theme::accentLabel()));
                now.setFontUnderline(true);
            }
            if (!now.isEmpty()) spans.append({part.position(), part.length(), now});
        }
        for (const Span &span : spans) {
            cursor.setPosition(span.from);
            cursor.setPosition(span.from + span.length, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(span.format);
        }
    }
    cursor.endEditBlock();
    // Qt leaves out the first block's top margin; a code card that opens the reply needs it for its header.
    QTextFrameFormat page = document()->rootFrame()->frameFormat();
    page.setTopMargin(isCode(document()->begin()) ? kCodeHeader + kCodePadY : 0);
    document()->rootFrame()->setFrameFormat(page);
}

void ReplyView::styleTables() {
    QList<QTextTable *> tables;
    for (QTextFrame *frame : document()->rootFrame()->childFrames())
        if (auto *table = qobject_cast<QTextTable *>(frame)) tables.append(table);
    for (QTextTable *table : tables) {
        QTextTableFormat format = table->format();
        format.setBorder(0);
        format.setCellSpacing(0);
        format.setCellPadding(0);
        format.setBorderCollapse(true);   // the cells' own bottom lines need it
        format.setMargin(0);
        format.setTopMargin(kItemGap);
        format.setBottomMargin(kParagraphGap);
        table->setFormat(format);
        for (int row = 0; row < table->rows(); ++row)
            for (int column = 0; column < table->columns(); ++column) {
                QTextTableCell cell = table->cellAt(row, column);
                QTextTableCellFormat look = cell.format().toTableCellFormat();
                look.setTopPadding(8);
                look.setBottomPadding(8);
                look.setLeftPadding(column == 0 ? 2 : 12);
                look.setRightPadding(12);
                look.setBottomBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                look.setBottomBorder(1);
                look.setBottomBorderBrush(QColor(Theme::divider()));
                cell.setFormat(look);
                if (row > 0) continue;
                QTextCharFormat heading;   // Qt makes every header cell bold but the first
                heading.setFontWeight(QFont::Medium);
                QTextCursor text = cell.firstCursorPosition();
                text.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
                text.mergeCharFormat(heading);
            }
    }
}

void ReplyView::highlight(const CodeCard &card) {
    CodeColors::State state;
    for (QTextBlock block = document()->findBlockByNumber(card.first); block.isValid() && block.blockNumber() <= card.last; block = block.next()) {
        QList<QTextLayout::FormatRange> ranges;
        for (const CodeColors::Span &span : CodeColors::line(block.text(), card.language, state)) {
            QTextLayout::FormatRange range;
            range.start = span.from;
            range.length = span.length;
            range.format.setForeground(QColor(span.color));
            ranges.append(range);
        }
        block.layout()->setFormats(ranges);   // colours only: the document and its layout stay as they are
    }
}

int ReplyView::layoutFor(int width) {
    m_width = width;
    document()->setTextWidth(width);
    qreal height = document()->documentLayout()->documentSize().height();
    placeCards();
    if (!m_cards.isEmpty()) height = qMax(height, m_cards.last().rect.bottom());
    return int(std::ceil(height));
}

void ReplyView::placeCards() {
    auto *layout = document()->documentLayout();
    for (CodeCard &card : m_cards) {
        const QTextBlock first = document()->findBlockByNumber(card.first), last = document()->findBlockByNumber(card.last);
        if (!first.isValid() || !last.isValid()) continue;
        const qreal left = first.blockFormat().indent() * document()->indentWidth();
        const qreal top = layout->blockBoundingRect(first).top() - kCodePadY - kCodeHeader;   // a margin above it stays clear
        card.rect = QRectF(left, top, m_width - left, layout->blockBoundingRect(last).bottom() + kCodePadY - top);
        if (!card.copy) continue;
        card.copy->adjustSize();
        card.copy->move(int(card.rect.right()) - card.copy->width() - 6, int(card.rect.top()) + (kCodeHeader - card.copy->height()) / 2);
    }
    for (Marker &marker : m_markers) {
        const QTextBlock block = document()->findBlockByNumber(marker.block);
        if (!block.isValid() || block.layout()->lineCount() == 0) continue;
        const QTextLine line = block.layout()->lineAt(0);
        marker.at = layout->blockBoundingRect(block).topLeft() + QPointF(line.x(), line.y() + line.ascent() - QFontMetricsF(font()).xHeight() / 2);
    }
    m_inlineCode.clear();
    m_quotes.clear();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        if (isCode(block)) continue;
        const QRectF box = layout->blockBoundingRect(block);
        if (isQuote(block)) {
            if (block.previous().isValid() && isQuote(block.previous()) && !m_quotes.isEmpty()) m_quotes.last().setBottom(box.bottom());
            else m_quotes.append(QRectF(0, box.top(), 3, box.height()));
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            if (!part.charFormat().fontFixedPitch()) continue;
            const int from = part.position() - block.position(), to = from + part.length();
            for (int i = 0; i < block.layout()->lineCount(); ++i) {
                const QTextLine line = block.layout()->lineAt(i);
                const int start = qMax(from, line.textStart()), end = qMin(to, line.textStart() + line.textLength());
                if (start >= end) continue;
                const qreal x1 = line.cursorToX(start), x2 = line.cursorToX(end);
                m_inlineCode.append(QRectF(box.left() + x1 - 3, box.top() + line.y(), x2 - x1 + 6, line.height()));
            }
        }
    }
    viewport()->update();
}

QStringList ReplyView::codeTexts() const {
    QStringList texts;
    for (const CodeCard &card : m_cards) texts << card.text;
    return texts;
}

void ReplyView::paintMarker(QPainter &painter, const Marker &marker) const {
    const QColor ink(Theme::textMuted());
    painter.save();
    if (marker.task) {
        const QRectF box(marker.at.x() - 21, marker.at.y() - 7, 14, 14);
        painter.setPen(QPen(ink, 1.3));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        if (marker.task == int(QTextBlockFormat::MarkerType::Checked))
            painter.drawPolyline(QPolygonF{box.topLeft() + QPointF(3.5, 7.2), box.topLeft() + QPointF(6, 9.7), box.topLeft() + QPointF(10.5, 4.5)});
    } else if (marker.text.isEmpty()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(marker.at - QPointF(13, 0), 2.6, 2.6);
    } else {
        painter.setFont(font());
        painter.setPen(ink);
        const QFontMetricsF metrics(font());
        painter.drawText(QPointF(marker.at.x() - 8 - metrics.horizontalAdvance(marker.text), marker.at.y() + metrics.xHeight() / 2), marker.text);
    }
    painter.restore();
}

void ReplyView::paintEvent(QPaintEvent *event) {
    {
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(Theme::fieldFill()));
        for (const QRectF &rect : std::as_const(m_inlineCode)) painter.drawRoundedRect(rect, 5, 5);
        painter.setBrush(QColor(Theme::divider()));
        for (const QRectF &rect : std::as_const(m_quotes)) painter.drawRoundedRect(rect, 1.5, 1.5);
        for (const int number : std::as_const(m_rules)) {
            const QRectF box = document()->documentLayout()->blockBoundingRect(document()->findBlockByNumber(number));
            painter.fillRect(QRectF(0, std::round(box.top()), m_width, 1), QColor(Theme::divider()));
        }
        for (const Marker &marker : std::as_const(m_markers)) paintMarker(painter, marker);
        QFont label(font());
        label.setPixelSize(12);
        for (const CodeCard &card : std::as_const(m_cards)) {
            if (!event->rect().intersects(card.rect.toAlignedRect())) continue;
            painter.setPen(QColor(Theme::surfaceBorder()));
            painter.setBrush(QColor(Theme::surfaceFill()));
            painter.drawRoundedRect(card.rect.adjusted(0.5, 0.5, -0.5, -0.5), kCardRadius, kCardRadius);
            painter.setFont(label);
            painter.setPen(QColor(Theme::textMuted()));
            painter.drawText(QRectF(card.rect.left() + kCodePadX, card.rect.top(), card.rect.width() - 120, kCodeHeader),
                             Qt::AlignVCenter | Qt::AlignLeft, languageLabel(card.language));
            painter.setPen(Qt::NoPen);
        }
    }
    QTextBrowser::paintEvent(event);
}

void ReplyView::changeEvent(QEvent *event) {
    QTextBrowser::changeEvent(event);
    if (m_building || m_reply.isEmpty() || (event->type() != QEvent::StyleChange && event->type() != QEvent::FontChange)) return;
    build();
    emit restyled();
}

void ReplyView::wheelEvent(QWheelEvent *event) { event->ignore(); }   // the transcript scrolls, not the reply
