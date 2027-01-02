#include "widgets/livereply.h"

#include "markdown_text.h"
#include "widgets/replyview.h"

#include <QRegularExpression>
#include <cmath>

namespace {
constexpr double kBehind = 260;       // ms the shown text runs behind the text that has come in
constexpr double kBehindEnding = 110;
constexpr double kSlowest = 0.03;     // characters per ms: the last few letters do not crawl
constexpr int kFadeMs = 260;
}

int ReplyPace::next(double ms, int waiting, bool ending) {
    if (waiting <= 0) { m_carry = 0; return 0; }
    ms = qBound(1.0, ms, 40.0);   // after a hitch the text goes on from where it was instead of leaping ahead
    const double wanted = qMax(kSlowest, waiting / (ending ? kBehindEnding : kBehind));
    // Speeding up is quick, slowing down slower: a pause in the stream shows as an easing, not a stop.
    m_rate += (wanted - m_rate) * (1 - std::exp(-ms / (wanted > m_rate ? 90.0 : 160.0)));
    m_carry += m_rate * ms;
    const int count = int(m_carry);
    m_carry -= count;
    return qMin(count, waiting);
}

LiveReply::LiveReply(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("liveReply"));
    m_clock.start();
    addPart();
}

ReplyView *LiveReply::addPart() {
    auto *view = new ReplyView(this);
    view->show();
    connect(view, &ReplyView::restyled, this, [this] { m_heights.clear(); });
    m_parts.append(view);
    return view;
}

int LiveReply::settledUpTo(const QString &text) {
    // A line that, after a blank one, can only start a new block. List items, quotes and tables may belong to
    // what came before, and a few first characters may still turn into one of them.
    static const QRegularExpression joins(QStringLiteral("^(\\s|[-+>|=]|\\*(?!\\*)|\\d+([.)]|$)|\\[|&)"));
    MarkdownText::detail::Fence open;
    int settled = 0;
    bool blank = false, table = false;
    for (qsizetype at = 0; at < text.size();) {
        qsizetype end = text.indexOf(QLatin1Char('\n'), at);
        if (end < 0) end = text.size();
        const QString line = text.mid(at, end - at);
        const auto mark = MarkdownText::detail::fence(line);
        if (open.length) {
            if (mark.bare && mark.mark == open.mark && mark.length >= open.length) open = {};
            blank = false;
        } else if (line.trimmed().isEmpty()) {
            blank = true;
        } else {
            if (blank && at > 0 && !table && !line.contains(QLatin1Char('|')) && !joins.match(line).hasMatch()) settled = int(at);
            table = line.contains(QLatin1Char('|'));
            if (mark.length) open = mark;
            blank = false;
        }
        at = end + 1;
    }
    return settled;
}

void LiveReply::setReply(const QString &text, bool fade) {
    if (!text.startsWith(QStringView(m_text).left(m_settled))) {   // another reply: start over
        while (m_parts.size() > 1) delete m_parts.takeLast();
        m_heights.clear();
        m_settled = m_tailLength = 0;
        m_fresh.clear();
    }
    m_text = text;
    if (const int more = settledUpTo(text.mid(m_settled)); more > 0) {
        m_parts.last()->setReply(text.mid(m_settled, more).trimmed());
        m_settled += more;
        m_tailLength = 0;
        m_fresh.clear();
        addPart();
    }
    ReplyView *tail = m_parts.last();
    tail->setReply(MarkdownText::whileWriting(text.mid(m_settled)));
    const int length = qMax(0, tail->document()->characterCount() - 1);
    if (fade && length > m_tailLength) m_fresh.append({length - m_tailLength, m_clock.elapsed()});
    m_tailLength = length;
    applyFade();
}

void LiveReply::applyFade() {
    const qint64 now = m_clock.elapsed();
    while (!m_fresh.isEmpty() && now - m_fresh.first().born >= kFadeMs) m_fresh.removeFirst();
    QList<ReplyView::Faded> spans;   // from the end backwards
    for (auto it = m_fresh.crbegin(); it != m_fresh.crend(); ++it)
        spans.append({it->length, 0.08 + 0.92 * double(now - it->born) / kFadeMs});
    m_parts.last()->fadeEnd(spans);
}

bool LiveReply::advanceFade() {
    if (m_fresh.isEmpty()) return false;
    applyFade();
    return true;
}

int LiveReply::layoutFor(int width) {
    if (width != m_width) m_heights.clear();
    m_width = width;
    qreal y = 0;
    int bottom = 0;
    for (int i = 0; i < m_parts.size(); ++i) {
        ReplyView *view = m_parts.at(i);
        const bool empty = view->document()->isEmpty();
        view->setVisible(!empty);
        if (empty) continue;
        if (i > 0) y += ReplyView::gap(*m_parts.at(i - 1), *view);
        if (i >= m_heights.size()) {   // the finished parts above keep theirs
            const int height = view->layoutFor(width);
            bottom = int(std::ceil(y + height));
            view->setGeometry(0, qRound(y), width, height);
            if (i + 1 < m_parts.size()) m_heights.append(view->flowHeight());
            y += view->flowHeight();
        } else {
            y += m_heights.at(i);
            bottom = int(std::ceil(y));
        }
    }
    return bottom;
}
